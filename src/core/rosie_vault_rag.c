/* Pure C17 Per-Identity Personal File Vault Hybrid RAG implementation.
 *
 * Portable across POSIX (Linux/macOS `opendir`/`readdir`) and Windows (MinGW `FindFirstFileA`).
 * ZERO GLib / ZERO GTK dependencies.
 */
#ifndef _WIN32
  #ifndef _XOPEN_SOURCE
    #define _XOPEN_SOURCE 700
  #endif
#else
  #ifndef _WIN32_WINNT
    #define _WIN32_WINNT 0x0600
  #endif
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
#endif

#include "core/rosie_vault_rag.h"

#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
#else
  #include <dirent.h>
  #include <fcntl.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

#define ROSIE_RAG_CHUNK_WORDS    350u
#define ROSIE_RAG_OVERLAP_WORDS  50u
#define ROSIE_RAG_MAX_DEPTH      12u
#define ROSIE_RAG_MAX_FILES      512u
#define ROSIE_RAG_MAX_FILE_BYTES (2u * 1024u * 1024u)
#define ROSIE_RAG_MAX_QUERY_TERMS 32u

/* ---------- 1. Small Utilities & UTF-8 Turkish+English Folding ---------- */

static bool is_safe_private_id(const char *id) {
    if (!id || !*id) return false;
    size_t len = strlen(id);
    if (len == 0u || len >= 64u) return false;
    if (strcmp(id, ".") == 0 || strcmp(id, "..") == 0) return false;
    if (rosie_str_ieq(id, "everyone")) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        bool ok = isalnum(c) || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
        if (c == '.' && i + 1u < len && id[i + 1u] == '.') return false;
    }
    return true;
}

static bool ascii_ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t nlen = strlen(suffix);
    if (nlen > slen) return false;
    return rosie_str_ieq(s + slen - nlen, suffix);
}

static const char *path_basename(const char *path) {
    if (!path) return "";
    const char *s1 = strrchr(path, '/');
    const char *s2 = strrchr(path, '\\');
    const char *s  = (s1 && s2) ? ((s1 > s2) ? s1 : s2) : (s1 ? s1 : s2);
    return s ? (s + 1) : path;
}

static uint32_t fold_codepoint(uint32_t cp) {
    if (cp == 0x0307u) return 0u;
    cp = rosie_unichar_tolower(cp);
    switch (cp) {
    case 0x0131u:
    case 0x00ECu: case 0x00EDu: case 0x00EEu: case 0x00EFu:
        return 'i';
    case 0x015Fu: return 's';
    case 0x011Fu: return 'g';
    case 0x00E7u: return 'c';
    case 0x00F6u:
    case 0x00F2u: case 0x00F3u: case 0x00F4u: case 0x00F5u: case 0x00F8u:
        return 'o';
    case 0x00FCu:
    case 0x00F9u: case 0x00FAu: case 0x00FBu:
        return 'u';
    case 0x00E0u: case 0x00E1u: case 0x00E2u: case 0x00E3u: case 0x00E4u: case 0x00E5u:
        return 'a';
    case 0x00E8u: case 0x00E9u: case 0x00EAu: case 0x00EBu:
        return 'e';
    case 0x00F1u: return 'n';
    case 0x00FDu: case 0x00FFu: return 'y';
    default: return cp;
    }
}

static char *fold_utf8_alloc(const char *s) {
    if (!s || !*s) return rosie_strdup("");
    RosieStr out;
    rosie_str_init(&out, strlen(s) + 8u);
    const char *p = s;
    uint32_t cp = 0u;
    while ((cp = rosie_utf8_next(&p)) != 0u) {
        uint32_t f = fold_codepoint(cp);
        if (f != 0u) rosie_str_append_utf8(&out, f);
    }
    return rosie_str_take(&out);
}

static void utf8_safe_strlcpy(char *dst, const char *src, size_t cap) {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    size_t slen = strlen(src);
    if (slen < cap) {
        memcpy(dst, src, slen + 1u);
        return;
    }
    size_t n = cap - 1u;
    memcpy(dst, src, n);
    while (n > 0u && (((unsigned char)dst[n - 1u]) & 0xC0u) == 0x80u) {
        n--;
    }
    if (n > 0u) {
        unsigned char lead = (unsigned char)dst[n - 1u];
        size_t need = 1u;
        if ((lead & 0xE0u) == 0xC0u)      need = 2u;
        else if ((lead & 0xF0u) == 0xE0u) need = 3u;
        else if ((lead & 0xF8u) == 0xF0u) need = 4u;
        if (need > 1u && (n - 1u) + need > cap - 1u) {
            n--;
        }
    }
    dst[n] = '\0';
}

static bool is_supported_plain_ext(const char *name) {
    static const char *const k_exts[] = {
        ".md", ".txt", ".json", ".toml", ".yaml", ".yml", ".csv",
        ".c", ".h", ".py", ".js", ".ts", ".rs", ".go", ".sh"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_exts); i++) {
        if (ascii_ends_with_ci(name, k_exts[i])) return true;
    }
    return false;
}

static bool is_encrypted_vault_file(const char *name) {
    return ascii_ends_with_ci(name, ".enc");
}

/* ---------- 2. Tokenization & Cosine Similarity ---------- */

typedef struct {
    char **tokens;
    size_t len;
    size_t cap;
} RagTokenList;

static void rag_tokens_clear(RagTokenList *tl) {
    if (!tl) return;
    for (size_t i = 0u; i < tl->len; i++) free(tl->tokens[i]);
    free(tl->tokens);
    tl->tokens = NULL;
    tl->len    = 0u;
    tl->cap    = 0u;
}

static bool rag_tokens_push(RagTokenList *tl, const char *tok, size_t n) {
    if (!tl || !tok || n == 0u) return false;
    if (tl->len >= tl->cap) {
        size_t ncap = (tl->cap > 0u) ? (tl->cap * 2u) : 32u;
        char **buf = (char **)realloc(tl->tokens, ncap * sizeof(char *));
        if (!buf) return false;
        tl->tokens = buf;
        tl->cap    = ncap;
    }
    char *copy = rosie_strndup(tok, n);
    if (!copy) return false;
    tl->tokens[tl->len++] = copy;
    return true;
}

static void rag_tokenize_folded(const char *text,
                                RagTokenList *out,
                                bool unique_only,
                                size_t max_tokens) {
    if (!text || !out) return;
    RosieStr cur;
    rosie_str_init(&cur, 32u);
    const char *p = text;
    uint32_t cp = 0u;
    while ((cp = rosie_utf8_next(&p)) != 0u) {
        if (cp == 0x0307u) continue;
        if (rosie_unichar_is_alnum(cp)) {
            uint32_t f = fold_codepoint(cp);
            if (f != 0u) rosie_str_append_utf8(&cur, f);
        } else if (cur.len > 0u) {
            bool dup = false;
            if (unique_only) {
                for (size_t i = 0u; i < out->len; i++) {
                    if (strcmp(out->tokens[i], cur.data) == 0) {
                        dup = true;
                        break;
                    }
                }
            }
            if (!dup && out->len < max_tokens) {
                (void)rag_tokens_push(out, cur.data, cur.len);
            }
            cur.len = 0u;
            if (cur.data) cur.data[0] = '\0';
            if (out->len >= max_tokens) break;
        }
    }
    if (cur.len > 0u && out->len < max_tokens) {
        bool dup = false;
        if (unique_only) {
            for (size_t i = 0u; i < out->len; i++) {
                if (strcmp(out->tokens[i], cur.data) == 0) {
                    dup = true;
                    break;
                }
            }
        }
        if (!dup) (void)rag_tokens_push(out, cur.data, cur.len);
    }
    rosie_str_clear(&cur);
}

static float rag_term_tf(const RagTokenList *tokens, const char *q) {
    size_t qlen = strlen(q);
    float tf = 0.0f;
    for (size_t i = 0u; i < tokens->len; i++) {
        const char *dt = tokens->tokens[i];
        if (strcmp(dt, q) == 0) {
            tf += 1.0f;
        } else if (qlen >= 4u && strncmp(dt, q, qlen) == 0) {
            tf += 0.65f;
        }
    }
    return tf;
}

static float cosine_similarity_clamped(const float *a, const float *b, uint32_t dim) {
    double dot = 0.0;
    double na  = 0.0;
    double nb  = 0.0;
    for (uint32_t i = 0u; i < dim; i++) {
        double va = (double)a[i];
        double vb = (double)b[i];
        dot += va * vb;
        na  += va * va;
        nb  += vb * vb;
    }
    if (na <= 1e-12 || nb <= 1e-12) return 0.0f;
    float cos_val = (float)(dot / (sqrt(na) * sqrt(nb)));
    if (cos_val < 0.0f) return 0.0f;
    if (cos_val > 1.0f) return 1.0f;
    return cos_val;
}

/* ---------- 3. Chunking (~350-word overlapping chunks, 50-word overlap) ---------- */

typedef struct {
    size_t start;
    size_t end;
} WordSpan;

typedef struct {
    char         rel_path[256];
    uint32_t     chunk_idx; /* 1-based (§1, §2, ...) */
    bool         is_shared;
    char        *text;
    RagTokenList tokens;
    float        bm25;
    float        score;
} RagChunk;

static void rag_chunk_free(void *p) {
    RagChunk *c = (RagChunk *)p;
    if (!c) return;
    if (c->text) {
        rosie_secure_zero(c->text, strlen(c->text));
        free(c->text);
    }
    rag_tokens_clear(&c->tokens);
    free(c);
}

static void chunk_document(const char *rel_path,
                           bool is_shared,
                           const char *text,
                           RosieVec *chunks_out) {
    if (!text || !*text || !chunks_out) return;

    /* Locate all UTF-8 whitespace-delimited word spans in a single pass. */
    WordSpan *words = NULL;
    size_t w_len = 0u;
    size_t w_cap = 0u;

    const char *p = text;
    while (*p) {
        /* Skip whitespace */
        while (*p) {
            const char *prev = p;
            uint32_t cp = rosie_utf8_next(&p);
            if (!rosie_unichar_is_space(cp)) {
                p = prev;
                break;
            }
        }
        if (!*p) break;

        size_t start = (size_t)(p - text);
        while (*p) {
            const char *prev = p;
            uint32_t cp = rosie_utf8_next(&p);
            if (rosie_unichar_is_space(cp)) {
                p = prev;
                break;
            }
        }
        size_t end = (size_t)(p - text);

        if (w_len >= w_cap) {
            size_t ncap = (w_cap > 0u) ? (w_cap * 2u) : 128u;
            WordSpan *nb = (WordSpan *)realloc(words, ncap * sizeof(WordSpan));
            if (!nb) {
                free(words);
                return;
            }
            words = nb;
            w_cap = ncap;
        }
        words[w_len].start = start;
        words[w_len].end   = end;
        w_len++;
    }

    if (w_len == 0u) {
        free(words);
        return;
    }

    const size_t stride = ROSIE_RAG_CHUNK_WORDS - ROSIE_RAG_OVERLAP_WORDS; /* 300 words */
    uint32_t chunk_no = 1u;
    for (size_t w = 0u; w < w_len; ) {
        size_t w_end = w + ROSIE_RAG_CHUNK_WORDS;
        if (w_end > w_len) w_end = w_len;

        size_t b_start = words[w].start;
        size_t b_end   = words[w_end - 1u].end;
        size_t b_len   = (b_end > b_start) ? (b_end - b_start) : 0u;

        if (b_len > 0u) {
            RagChunk *ch = (RagChunk *)calloc(1u, sizeof(*ch));
            if (ch) {
                rosie_strlcpy(ch->rel_path, rel_path, sizeof(ch->rel_path));
                ch->chunk_idx = chunk_no++;
                ch->is_shared = is_shared;
                ch->text      = rosie_strndup(text + b_start, b_len);
                if (ch->text) {
                    rag_tokenize_folded(ch->text, &ch->tokens, false, 1024u);
                }
                if (!ch->text || !rosie_vec_push(chunks_out, ch)) {
                    rag_chunk_free(ch);
                }
            }
        }

        if (w_end == w_len) break;
        w += stride;
    }

    free(words);
}

/* ---------- 4. Authorized File Reading (Plain + AES-256-GCM `.enc` Envelopes) ---------- */

static bool bytes_look_like_text(const uint8_t *buf, size_t len) {
    if (!buf) return false;
    for (size_t i = 0u; i < len; i++) {
        if (buf[i] == 0u) return false; /* Reject binary payloads with embedded NULs. */
    }
    return true;
}

static char *read_authorized_file_text(const RosieAuthzCtx *authz,
                                       const char *full_path,
                                       const char *rel_path,
                                       const uint8_t *enc_key_opt) {
    const char *base = path_basename(full_path);
    bool is_enc   = is_encrypted_vault_file(base);
    bool is_plain = is_supported_plain_ext(base);
    if (!is_plain && !(is_enc && enc_key_opt != NULL)) {
        return NULL;
    }

    /* HARD SECURITY INVARIANT: authorize EVERY SINGLE FILE via rosie_authz_check_path
     * BEFORE opening, decrypting, indexing, or returning any byte of it. */
    char canon[1024];
    RosieAuthzDecision dec = rosie_authz_check_path(authz, full_path, ROSIE_OP_READ,
                                                    canon, sizeof(canon), NULL, 0u);
    if (dec != ROSIE_AUTHZ_ALLOW || !canon[0]) {
        return NULL;
    }

    size_t raw_len = 0u;
    char *raw = NULL;
#ifdef _WIN32
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExA(canon, GetFileExInfoStandard, &fad)) return NULL;
    if ((fad.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) != 0u) {
        return NULL;
    }
    uint64_t fsz = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    if (fsz == 0u || fsz > ROSIE_RAG_MAX_FILE_BYTES) return NULL;
    raw = rosie_fs_read_file(canon, &raw_len);
    if (!raw) return NULL;
    if (raw_len == 0u || raw_len > ROSIE_RAG_MAX_FILE_BYTES) {
        free(raw);
        return NULL;
    }
#else
    /* Open non-blocking + CLOEXEC then fstat() to require S_ISREG and size <= cap
     * (prevents FIFO open-hang and oversized OOM reads). */
    int oflags = O_RDONLY | O_NONBLOCK;
#  ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#  endif
    int fd = -1;
    do {
        fd = open(canon, oflags);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return NULL;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif
    struct stat st;
    if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) ||
        st.st_size <= 0 || (uint64_t)st.st_size > ROSIE_RAG_MAX_FILE_BYTES) {
        close(fd);
        return NULL;
    }
    size_t cap = (size_t)st.st_size;
    raw = (char *)malloc(cap + 1u);
    if (!raw) {
        close(fd);
        return NULL;
    }
    while (raw_len < cap) {
        ssize_t nr = read(fd, raw + raw_len, cap - raw_len);
        if (nr < 0) {
            if (errno == EINTR) continue;
            free(raw);
            close(fd);
            return NULL;
        }
        if (nr == 0) break;
        raw_len += (size_t)nr;
    }
    close(fd);
    if (raw_len == 0u || raw_len > ROSIE_RAG_MAX_FILE_BYTES) {
        free(raw);
        return NULL;
    }
    raw[raw_len] = '\0';
#endif

    if (is_enc) {
        uint8_t *pt = NULL;
        size_t pt_len = 0u;
        /* Prefer path-bound AAD first (rel_path / basename), with legacy empty-AAD fallback
         * for envelopes sealed without explicit AAD (e.g. m65 vault .enc test contract). */
        bool opened = false;
        if (rel_path && *rel_path) {
            opened = rosie_pqc_open_envelope(enc_key_opt,
                                             (const uint8_t *)rel_path, strlen(rel_path),
                                             (const uint8_t *)raw, raw_len, &pt, &pt_len);
        }
        if (!opened && base && *base) {
            opened = rosie_pqc_open_envelope(enc_key_opt,
                                             (const uint8_t *)base, strlen(base),
                                             (const uint8_t *)raw, raw_len, &pt, &pt_len);
        }
        if (!opened) {
            opened = rosie_pqc_open_envelope(enc_key_opt, NULL, 0u,
                                             (const uint8_t *)raw, raw_len, &pt, &pt_len);
        }
        free(raw);
        if (!opened || !pt || pt_len == 0u || pt_len > ROSIE_RAG_MAX_FILE_BYTES ||
            !bytes_look_like_text(pt, pt_len)) {
            if (pt) {
                rosie_secure_zero(pt, pt_len);
                free(pt);
            }
            return NULL;
        }
        char *txt = (char *)malloc(pt_len + 1u);
        if (!txt) {
            rosie_secure_zero(pt, pt_len);
            free(pt);
            return NULL;
        }
        memcpy(txt, pt, pt_len);
        txt[pt_len] = '\0';
        rosie_secure_zero(pt, pt_len);
        free(pt);
        return txt;
    }

    if (!bytes_look_like_text((const uint8_t *)raw, raw_len)) {
        free(raw);
        return NULL;
    }
    return raw;
}

/* ---------- 5. Portable Recursive Directory Walker (POSIX + Win32) ---------- */

typedef struct {
    const RosieAuthzCtx *authz;
    const uint8_t       *enc_key_opt;
    bool                 is_shared;
    size_t               files_seen;
    RosieVec            *chunks;
} VaultScanCtx;

static void scan_dir_recursive(VaultScanCtx *sc,
                               const char *dir_path,
                               const char *rel_prefix,
                               uint32_t depth) {
    if (!sc || !dir_path || !*dir_path) return;
    if (depth > ROSIE_RAG_MAX_DEPTH || sc->files_seen >= ROSIE_RAG_MAX_FILES) return;

#ifdef _WIN32
    char *pattern = rosie_fs_join(dir_path, "*");
    if (!pattern) return;

    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(pattern, &ffd);
    free(pattern);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        const char *name = ffd.cFileName;
        if (!name[0] || name[0] == '.') continue; /* skip '.', '..', '.access.toml', dotfiles */

        char *full = rosie_fs_join(dir_path, name);
        char *rel  = (rel_prefix && *rel_prefix)
            ? rosie_asprintf("%s/%s", rel_prefix, name)
            : rosie_strdup(name);
        if (!full || !rel) {
            free(full);
            free(rel);
            continue;
        }

        bool is_dir     = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        bool is_reparse = (ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;

        if (is_dir) {
            /* Avoid symlink directory cycles; normal subdirectories are traversed recursively. */
            if (!is_reparse) {
                scan_dir_recursive(sc, full, rel, depth + 1u);
            }
        } else if (sc->files_seen < ROSIE_RAG_MAX_FILES) {
            char *txt = read_authorized_file_text(sc->authz, full, rel, sc->enc_key_opt);
            if (txt) {
                sc->files_seen++;
                chunk_document(rel, sc->is_shared, txt, sc->chunks);
                rosie_secure_zero(txt, strlen(txt));
                free(txt);
            }
        }

        free(full);
        free(rel);
    } while (sc->files_seen < ROSIE_RAG_MAX_FILES && FindNextFileA(h, &ffd));

    FindClose(h);
#else
    DIR *d = opendir(dir_path);
    if (!d) return;

    struct dirent *ent = NULL;
    while (sc->files_seen < ROSIE_RAG_MAX_FILES && (ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (!name[0] || name[0] == '.') continue; /* skip '.', '..', '.access.toml', dotfiles */

        char *full = rosie_fs_join(dir_path, name);
        char *rel  = (rel_prefix && *rel_prefix)
            ? rosie_asprintf("%s/%s", rel_prefix, name)
            : rosie_strdup(name);
        if (!full || !rel) {
            free(full);
            free(rel);
            continue;
        }

        struct stat lst;
        if (lstat(full, &lst) == 0) {
            if (S_ISDIR(lst.st_mode)) {
                /* Recurse only into real directories (never symlinked dirs). */
                scan_dir_recursive(sc, full, rel, depth + 1u);
            } else {
                /* Regular files AND file symlinks both go through rosie_authz_check_path
                 * inside read_authorized_file_text(), which enforces symlink jails! */
                char *txt = read_authorized_file_text(sc->authz, full, rel, sc->enc_key_opt);
                if (txt) {
                    sc->files_seen++;
                    chunk_document(rel, sc->is_shared, txt, sc->chunks);
                    rosie_secure_zero(txt, strlen(txt));
                    free(txt);
                }
            }
        }

        free(full);
        free(rel);
    }

    closedir(d);
#endif
}

/* ---------- 6. Excerpt Builder, Hybrid Scoring & Prompt Formatting ---------- */

static void build_rag_excerpt(const char *text, const RagTokenList *q_terms, char out[384]) {
    out[0] = '\0';
    if (!text || !*text) return;

    RosieStr flat;
    rosie_str_init(&flat, strlen(text) + 8u);
    bool prev_ws = false;
    for (const char *p = text; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t' || *p == ' ') {
            if (!prev_ws && flat.len > 0u) rosie_str_append_char(&flat, ' ');
            prev_ws = true;
        } else {
            rosie_str_append_char(&flat, *p);
            prev_ws = false;
        }
    }
    if (!flat.data || flat.len == 0u) {
        rosie_str_clear(&flat);
        return;
    }

    size_t start_off = 0u;
    if (flat.len > 340u && q_terms && q_terms->len > 0u) {
        char *folded = fold_utf8_alloc(flat.data);
        if (folded) {
            const char *best = NULL;
            for (size_t i = 0u; i < q_terms->len; i++) {
                const char *hit = strstr(folded, q_terms->tokens[i]);
                if (hit && (!best || hit < best)) best = hit;
            }
            if (best && best > folded) {
                size_t approx = (size_t)(best - folded);
                if (approx > 80u) start_off = approx - 80u;
                if (start_off >= flat.len) start_off = 0u;
                while (start_off > 0u &&
                       (((unsigned char)flat.data[start_off]) & 0xC0u) == 0x80u) {
                    start_off--;
                }
                while (start_off < flat.len && flat.data[start_off] != ' ') {
                    start_off++;
                }
                if (start_off < flat.len && flat.data[start_off] == ' ') start_off++;
            }
            free(folded);
        }
    }

    utf8_safe_strlcpy(out, flat.data + start_off, 384u);
    rosie_str_clear(&flat);
}

static int cmp_rag_hit_desc(const void *a, const void *b) {
    const RosieRagHit *ha = (const RosieRagHit *)a;
    const RosieRagHit *hb = (const RosieRagHit *)b;
    if (hb->score > ha->score) return 1;
    if (hb->score < ha->score) return -1;
    if (ha->chunk_idx < hb->chunk_idx) return -1;
    if (ha->chunk_idx > hb->chunk_idx) return 1;
    return strcmp(ha->rel_path, hb->rel_path);
}

size_t rosie_vault_rag_search(const RosieAuthzCtx *authz,
                              const RosieEmbedder *embedder_opt,
                              const uint8_t *enc_key_opt,
                              const char *query,
                              RosieRagHit *hits_out,
                              size_t max_hits) {
    if (!authz || !authz->data_dir[0] || !query || !*query || !hits_out || max_hits == 0u) {
        return 0u;
    }
    if (authz->role == ROSIE_ROLE_SANDBOX || authz->role == ROSIE_ROLE_CONTACT) {
        return 0u;
    }

    RagTokenList q_terms = {0};
    rag_tokenize_folded(query, &q_terms, true, ROSIE_RAG_MAX_QUERY_TERMS);

    bool use_embedder = (embedder_opt != NULL &&
                         embedder_opt->embed != NULL &&
                         embedder_opt->dim > 0u);
    if (q_terms.len == 0u && !use_embedder) {
        rag_tokens_clear(&q_terms);
        return 0u;
    }

    RosieVec chunks;
    rosie_vec_init(&chunks, rag_chunk_free);

    /* 1. Scan private personal vault (`files/<identity>/`) if permitted. */
    if ((authz->caps_mask & ROSIE_CAP_FILES_PRIVATE) != 0u) {
        const char *canon_id = rosie_authz_canon_identity(authz->identity_id, authz->role);
        if (is_safe_private_id(canon_id)) {
            char *priv_dir = rosie_fs_join3(authz->data_dir, "files", canon_id);
            if (priv_dir) {
                VaultScanCtx sc = {
                    .authz       = authz,
                    .enc_key_opt = enc_key_opt,
                    .is_shared   = false,
                    .files_seen  = 0u,
                    .chunks      = &chunks
                };
                scan_dir_recursive(&sc, priv_dir, "", 0u);
                free(priv_dir);
            }
        }
        if (!rosie_str_ieq(canon_id, authz->identity_id) &&
            is_safe_private_id(authz->identity_id)) {
            char *alias_dir = rosie_fs_join3(authz->data_dir, "files", authz->identity_id);
            if (alias_dir) {
                VaultScanCtx sc = {
                    .authz       = authz,
                    .enc_key_opt = enc_key_opt,
                    .is_shared   = false,
                    .files_seen  = 0u,
                    .chunks      = &chunks
                };
                scan_dir_recursive(&sc, alias_dir, "", 0u);
                free(alias_dir);
            }
        }
    }

    /* 2. Scan shared vault (`files/everyone/`) if permitted. */
    if ((authz->caps_mask & ROSIE_CAP_FILES_EVERYONE) != 0u) {
        char *shared_dir = rosie_fs_join3(authz->data_dir, "files", "everyone");
        if (shared_dir) {
            VaultScanCtx sc = {
                .authz       = authz,
                .enc_key_opt = enc_key_opt,
                .is_shared   = true,
                .files_seen  = 0u,
                .chunks      = &chunks
            };
            scan_dir_recursive(&sc, shared_dir, "", 0u);
            free(shared_dir);
        }
    }

    if (chunks.len == 0u) {
        rosie_vec_clear(&chunks);
        rag_tokens_clear(&q_terms);
        return 0u;
    }

    /* 3. Compute Okapi BM25 lexical scores (Lucene positive IDF for small vaults). */
    size_t df[ROSIE_RAG_MAX_QUERY_TERMS] = {0};
    double total_dl = 0.0;
    for (size_t i = 0u; i < chunks.len; i++) {
        const RagChunk *ch = (const RagChunk *)chunks.items[i];
        total_dl += (double)ch->tokens.len;
        for (size_t q = 0u; q < q_terms.len; q++) {
            if (rag_term_tf(&ch->tokens, q_terms.tokens[q]) > 0.0f) {
                df[q]++;
            }
        }
    }

    const float avgdl = (total_dl > 0.0) ? (float)(total_dl / (double)chunks.len) : 1.0f;
    const float k1    = 1.5f;
    const float b     = 0.75f;
    const float n_f   = (float)chunks.len;
    float max_bm25    = 0.0f;

    for (size_t i = 0u; i < chunks.len; i++) {
        RagChunk *ch = (RagChunk *)chunks.items[i];
        const float dl = (float)ch->tokens.len;
        float score = 0.0f;
        for (size_t q = 0u; q < q_terms.len; q++) {
            float tf = rag_term_tf(&ch->tokens, q_terms.tokens[q]);
            if (tf <= 0.0f) continue;
            float df_f  = (float)df[q];
            float idf   = logf(1.0f + (n_f - df_f + 0.5f) / (df_f + 0.5f));
            float denom = tf + k1 * (1.0f - b + b * (dl / avgdl));
            score += idf * ((tf * (k1 + 1.0f)) / (denom > 1e-6f ? denom : 1.0f));
        }
        ch->bm25 = score;
        if (score > max_bm25) max_bm25 = score;
    }

    /* 4. Optional hybrid semantic blend (`0.55 * BM25_norm + 0.45 * cosine(emb)`). */
    float *q_vec = NULL;
    float *c_vec = NULL;
    bool have_q_vec = false;

    if (use_embedder) {
        q_vec = (float *)calloc((size_t)embedder_opt->dim, sizeof(float));
        c_vec = (float *)calloc((size_t)embedder_opt->dim, sizeof(float));
        if (q_vec && c_vec) {
            have_q_vec = embedder_opt->embed(embedder_opt->ctx, query, q_vec, embedder_opt->dim);
        }
    }

    RosieRagHit *all_hits = (RosieRagHit *)calloc(chunks.len, sizeof(RosieRagHit));
    size_t hit_count = 0u;

    if (all_hits) {
        for (size_t i = 0u; i < chunks.len; i++) {
            RagChunk *ch = (RagChunk *)chunks.items[i];
            float final_score = 0.0f;

            if (have_q_vec) {
                float bm25_norm = (max_bm25 > 0.0f) ? (ch->bm25 / max_bm25) : 0.0f;
                float cos_sim = 0.0f;
                if (embedder_opt->embed(embedder_opt->ctx, ch->text, c_vec, embedder_opt->dim)) {
                    cos_sim = cosine_similarity_clamped(q_vec, c_vec, embedder_opt->dim);
                }
                if (bm25_norm > 0.0f || cos_sim > 0.05f) {
                    final_score = 0.55f * bm25_norm + 0.45f * cos_sim;
                }
            } else {
                final_score = ch->bm25;
            }

            if (final_score > 0.0f) {
                RosieRagHit *h = &all_hits[hit_count++];
                rosie_strlcpy(h->rel_path, ch->rel_path, sizeof(h->rel_path));
                const char *base = path_basename(ch->rel_path);
                /* Exact UTF-8 section sign `§` = "\xC2\xA7". */
                snprintf(h->citation, sizeof(h->citation), "[%s \xC2\xA7%u]",
                         base, (unsigned)ch->chunk_idx);
                h->chunk_idx = ch->chunk_idx;
                build_rag_excerpt(ch->text, &q_terms, h->excerpt);
                h->score     = final_score;
                h->is_shared = ch->is_shared;
            }
        }

        if (hit_count > 1u) {
            qsort(all_hits, hit_count, sizeof(RosieRagHit), cmp_rag_hit_desc);
        }
        if (hit_count > max_hits) hit_count = max_hits;
        if (hit_count > 0u) {
            memcpy(hits_out, all_hits, hit_count * sizeof(RosieRagHit));
        }
        free(all_hits);
    }

    free(q_vec);
    free(c_vec);
    rosie_vec_clear(&chunks);
    rag_tokens_clear(&q_terms);
    return hit_count;
}

size_t rosie_vault_rag_format_prompt(const RosieRagHit *hits,
                                     size_t n_hits,
                                     char *out,
                                     size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!hits || n_hits == 0u) return 0u;

    RosieStr buf;
    rosie_str_init(&buf, out_cap < 1024u ? out_cap : 1024u);
    static const char k_hdr[] = "VAULT_CONTEXT:\n";
    if (sizeof(k_hdr) >= out_cap) {
        utf8_safe_strlcpy(out, k_hdr, out_cap);
        rosie_str_clear(&buf);
        return strlen(out);
    }
    rosie_str_append(&buf, k_hdr);

    for (size_t i = 0u; i < n_hits; i++) {
        char cite[128];
        if (hits[i].citation[0] != '\0') {
            rosie_strlcpy(cite, hits[i].citation, sizeof(cite));
        } else {
            const char *base = path_basename(hits[i].rel_path);
            uint32_t idx = (hits[i].chunk_idx > 0u) ? hits[i].chunk_idx : 1u;
            snprintf(cite, sizeof(cite), "[%s \xC2\xA7%u]", base, (unsigned)idx);
        }

        char line[600];
        int n = snprintf(line, sizeof(line), "- %s %s\n", cite, hits[i].excerpt);
        if (n <= 0) continue;
        size_t need = (size_t)n;
        if (need >= sizeof(line)) need = sizeof(line) - 1u;
        if (buf.len + need >= out_cap) break;
        rosie_str_append_len(&buf, line, need);
    }

    size_t written = 0u;
    if (buf.data && buf.len > 0u) {
        utf8_safe_strlcpy(out, buf.data, out_cap);
        written = strlen(out);
    }
    rosie_str_clear(&buf);
    return written;
}
