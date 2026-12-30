/* Pure C17 Data-Lossless Server-Centric Drop-Vault Service implementation. */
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

#include "core/rosie_vault_store.h"
#include "core/rosie_embedder.h"

#include <sqlite3.h>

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

#define ROSIE_VAULT_MAX_UPLOAD_BYTES (128u * 1024u * 1024u) /* 128 MiB hard safety cap */
#define ROSIE_VAULT_CHUNK_WORDS      280u
#define ROSIE_VAULT_OVERLAP_WORDS    40u
#define ROSIE_VAULT_LEASE_SECS       60
#define ROSIE_VAULT_STAGE_TTL_SECS   (24 * 3600)

/* ---------- 1. Portable Crash-Safe Filesystem Primitives ---------- */

static bool is_safe_rel_path(const char *rel) {
    if (!rel || !*rel) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    size_t len = strlen(rel);
    if (len >= 240u) return false;
    const char *seg = rel;
    for (size_t i = 0u; i <= len; i++) {
        char c = rel[i];
        if (c == '\\') return false;
        if (c != '\0' && ((unsigned char)c < 0x20u || (unsigned char)c == 0x7Fu)) return false;
        if (c == '/' || c == '\0') {
            size_t slen = (size_t)(&rel[i] - seg);
            if (slen == 0u) return false;
            if ((slen == 1u && seg[0] == '.') || (slen == 2u && seg[0] == '.' && seg[1] == '.')) {
                return false;
            }
            if (seg[0] == '.') return false; /* disallow hidden dotfiles / .access.toml tampering */
            seg = &rel[i + 1u];
        }
    }
    return true;
}

static bool is_safe_id_token(const char *id) {
    if (!id || !*id) return false;
    size_t n = strlen(id);
    if (n == 0u || n >= 64u) return false;
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!(isalnum(c) || c == '_' || c == '-' || c == '.')) return false;
        if (c == '.' && i + 1u < n && id[i + 1u] == '.') return false;
    }
    return true;
}

static const char *vault_basename(const char *path) {
    if (!path) return "";
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

#ifndef _WIN32
static void fsync_parent_dir(const char *file_path) {
    char *dir = rosie_fs_dirname(file_path);
    if (!dir) return;
    int dfd = open(dir, O_RDONLY);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
    free(dir);
}
#endif

static bool durable_write_file(const char *path, const uint8_t *data, size_t len) {
    char *parent = rosie_fs_dirname(path);
    if (parent) {
        (void)rosie_fs_mkdir_p(parent);
        free(parent);
    }
#ifdef _WIN32
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t off = 0u;
    while (off < len) {
        DWORD chunk = (len - off > 0x40000000u) ? 0x40000000u : (DWORD)(len - off);
        DWORD wr = 0;
        if (!WriteFile(h, data + off, chunk, &wr, NULL) || wr == 0) {
            CloseHandle(h);
            return false;
        }
        off += (size_t)wr;
    }
    bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return false;
    size_t off = 0u;
    while (off < len) {
        ssize_t wr = write(fd, data + off, len - off);
        if (wr < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        off += (size_t)wr;
    }
    bool ok = (fsync(fd) == 0);
    if (close(fd) != 0) ok = false;
    return ok;
#endif
}

static bool durable_append_file(const char *path, const uint8_t *data, size_t len) {
    char *parent = rosie_fs_dirname(path);
    if (parent) {
        (void)rosie_fs_mkdir_p(parent);
        free(parent);
    }
#ifdef _WIN32
    HANDLE h = CreateFileA(path, FILE_APPEND_DATA, 0, NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) return false;
    size_t off = 0u;
    while (off < len) {
        DWORD chunk = (len - off > 0x40000000u) ? 0x40000000u : (DWORD)(len - off);
        DWORD wr = 0;
        if (!WriteFile(h, data + off, chunk, &wr, NULL) || wr == 0) {
            CloseHandle(h);
            return false;
        }
        off += (size_t)wr;
    }
    bool ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    return ok;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
    if (fd < 0) return false;
    size_t off = 0u;
    while (off < len) {
        ssize_t wr = write(fd, data + off, len - off);
        if (wr < 0) {
            if (errno == EINTR) continue;
            close(fd);
            return false;
        }
        off += (size_t)wr;
    }
    bool ok = (fsync(fd) == 0);
    if (close(fd) != 0) ok = false;
    return ok;
#endif
}

static bool durable_atomic_move(const char *src, const char *dst) {
    char *parent = rosie_fs_dirname(dst);
    if (parent) {
        (void)rosie_fs_mkdir_p(parent);
        free(parent);
    }
#ifdef _WIN32
    return MoveFileExA(src, dst, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
#else
    if (rename(src, dst) != 0) return false;
    fsync_parent_dir(dst);
    fsync_parent_dir(src);
    return true;
#endif
}

static void gen_random_hex_id(char out[33]) {
    uint8_t rnd[16];
    if (!rosie_csprng(rnd, sizeof(rnd))) {
        int64_t t = rosie_time_monotonic_us();
        for (size_t i = 0u; i < 16u; i++) {
            rnd[i] = (uint8_t)((t >> ((i % 8u) * 8u)) ^ (int64_t)(i * 37u + 13u));
        }
    }
    rosie_hex_encode(rnd, sizeof(rnd), out);
    out[32] = '\0';
}

/* Turkish + English UTF-8 folding for FTS5 lexical matching (mirrors rosie_vault_rag.c). */
static uint32_t fold_cp(uint32_t cp) {
    if (cp == 0x0307u) return 0u;
    cp = rosie_unichar_tolower(cp);
    switch (cp) {
    case 0x0131u: case 0x00ECu: case 0x00EDu: case 0x00EEu: case 0x00EFu: return 'i';
    case 0x015Fu: return 's';
    case 0x011Fu: return 'g';
    case 0x00E7u: return 'c';
    case 0x00F6u: case 0x00F2u: case 0x00F3u: case 0x00F4u: case 0x00F5u: case 0x00F8u: return 'o';
    case 0x00FCu: case 0x00F9u: case 0x00FAu: case 0x00FBu: return 'u';
    case 0x00E0u: case 0x00E1u: case 0x00E2u: case 0x00E3u: case 0x00E4u: case 0x00E5u: return 'a';
    case 0x00E8u: case 0x00E9u: case 0x00EAu: case 0x00EBu: return 'e';
    case 0x00F1u: return 'n';
    case 0x00FDu: case 0x00FFu: return 'y';
    default: return cp;
    }
}

static char *fold_utf8_text(const char *s) {
    if (!s || !*s) return rosie_strdup("");
    RosieStr out;
    rosie_str_init(&out, strlen(s) + 16u);
    const char *p = s;
    uint32_t cp = 0u;
    while ((cp = rosie_utf8_next(&p)) != 0u) {
        uint32_t f = fold_cp(cp);
        if (f != 0u) (void)rosie_str_append_utf8(&out, f);
    }
    return rosie_str_take(&out);
}

static const char *canonical_scope(const char *scope) {
    if (scope && rosie_str_ieq(scope, "shared")) return "shared";
    return "private";
}

static const char *resolve_owner_subdir(const RosieAuthzCtx *authz, const char *scope) {
    if (strcmp(scope, "shared") == 0) return "everyone";
    if (!authz) return "owner";
    if (authz->role == ROSIE_ROLE_OWNER) return "owner";
    const char *cid = rosie_authz_canon_identity(authz->identity_id, authz->role);
    return (cid && *cid && is_safe_id_token(cid)) ? cid : "owner";
}

static char *vault_full_disk_path(const RosieVaultStore *vs,
                                  const char *scope,
                                  const char *owner_sub,
                                  const char *rel_path,
                                  bool is_encrypted) {
    char *base = rosie_fs_join3(vs->data_dir, "files",
                                strcmp(scope, "shared") == 0 ? "everyone" : owner_sub);
    if (!base) return NULL;
    char *full = NULL;
    if (is_encrypted && !rosie_str_ends_with_ci(rel_path, ".enc")) {
        char *enc_rel = rosie_asprintf("%s.enc", rel_path);
        if (enc_rel) {
            full = rosie_fs_join(base, enc_rel);
            free(enc_rel);
        }
    } else {
        full = rosie_fs_join(base, rel_path);
    }
    free(base);
    return full;
}

static bool read_disk_file_bytes(const char *path, uint8_t **out_buf, size_t *out_len) {
    if (!path || !out_buf || !out_len) return false;
    *out_buf = NULL;
    *out_len = 0u;
    size_t sz = 0u;
    char *raw = rosie_fs_read_file(path, &sz);
    if (!raw) return false;
    *out_buf = (uint8_t *)raw;
    *out_len = sz;
    return true;
}

/* Read & authorize a vault file (transparently opening RSE2 envelope when encrypted). */
static bool vault_read_authorized_bytes(const RosieVaultStore *vs,
                                        const RosieAuthzCtx *authz,
                                        const char *scope,
                                        const char *owner_id,
                                        const char *rel_path,
                                        bool is_encrypted,
                                        uint8_t **out_bytes,
                                        size_t *out_len) {
    *out_bytes = NULL;
    *out_len   = 0u;
    if (!vs || !authz) return false;

    const char *owner_sub = (strcmp(scope, "shared") == 0) ? "everyone"
                          : (owner_id && *owner_id ? owner_id : "owner");
    char *full = vault_full_disk_path(vs, scope, owner_sub, rel_path, is_encrypted);
    if (!full) return false;

    RosieAuthzDecision dec = rosie_authz_check_path(authz, full, ROSIE_OP_READ, NULL, 0u, NULL, 0u);
    if (dec != ROSIE_AUTHZ_ALLOW) {
        free(full);
        return false;
    }

    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    bool ok = read_disk_file_bytes(full, &raw, &raw_len);
    free(full);
    if (!ok) return false;

    if (is_encrypted) {
        if (!vs->has_enc_key) {
            free(raw);
            return false;
        }
        uint8_t *pt = NULL;
        size_t pt_len = 0u;
        bool opened = rosie_vault_rag_open_rse2(vs->enc_key,
                                                (const uint8_t *)rel_path, strlen(rel_path),
                                                raw, raw_len,
                                                &pt, &pt_len);
        free(raw);
        if (!opened) return false;
        *out_bytes = pt;
        *out_len   = pt_len;
        return true;
    }

    *out_bytes = raw;
    *out_len   = raw_len;
    return true;
}

/* ---------- 2. Lifecycle & Configuration ---------- */

static inline RosieDb *vs_db(RosieVaultStore *vs) {
    return (vs && vs->db_ptr) ? vs->db_ptr : (vs ? &vs->db : NULL);
}

static void vault_ensure_dirs(const char *data_dir) {
    char *stage_dir = rosie_fs_join(data_dir, ".rosie_stage");
    char *trash_dir = rosie_fs_join(data_dir, ".rosie_trash");
    char *idx_dir   = rosie_fs_join(data_dir, ".rosie_index");
    char *own_dir   = rosie_fs_join3(data_dir, "files", "owner");
    char *shr_dir   = rosie_fs_join3(data_dir, "files", "everyone");
    if (stage_dir) (void)rosie_fs_mkdir_p(stage_dir);
    if (trash_dir) (void)rosie_fs_mkdir_p(trash_dir);
    if (idx_dir)   (void)rosie_fs_mkdir_p(idx_dir);
    if (own_dir)   (void)rosie_fs_mkdir_p(own_dir);
    if (shr_dir)   (void)rosie_fs_mkdir_p(shr_dir);
    free(stage_dir);
    free(trash_dir);
    free(idx_dir);
    free(own_dir);
    free(shr_dir);
}

bool rosie_vault_store_open(RosieVaultStore *vs, const char *data_dir, const char *db_path_opt) {
    if (!vs || !data_dir || !*data_dir) return false;
    memset(vs, 0, sizeof(*vs));
    rosie_strlcpy(vs->data_dir, data_dir, sizeof(vs->data_dir));
    rosie_doc_extractor_init(&vs->extractors);
    vs->encrypt_by_default = false; /* Explicit opt-in per design requirement */
    vault_ensure_dirs(data_dir);

    char *auto_db = NULL;
    const char *db_path = db_path_opt;
    if (!db_path || !*db_path) {
        auto_db = rosie_db_default_path(data_dir);
        db_path = auto_db;
    }

    bool ok = db_path && rosie_db_open(&vs->db, db_path);
    free(auto_db);
    if (!ok) {
        memset(vs, 0, sizeof(*vs));
        return false;
    }

    vs->db_ptr  = &vs->db;
    vs->owns_db = true;
    vs->opened  = true;
    return true;
}

bool rosie_vault_store_open_shared(RosieVaultStore *vs, const char *data_dir, RosieDb *shared_db) {
    if (!vs || !data_dir || !*data_dir || !shared_db || !shared_db->handle) return false;
    memset(vs, 0, sizeof(*vs));
    rosie_strlcpy(vs->data_dir, data_dir, sizeof(vs->data_dir));
    rosie_doc_extractor_init(&vs->extractors);
    vs->encrypt_by_default = false;
    vault_ensure_dirs(data_dir);
    vs->db_ptr  = shared_db;
    vs->owns_db = false;
    vs->opened  = true;
    return true;
}

RosieDb *rosie_vault_store_db(RosieVaultStore *vs) {
    return vs_db(vs);
}

void rosie_vault_store_close(RosieVaultStore *vs) {
    if (!vs) return;
    if (vs->owns_db) {
        rosie_db_close(&vs->db);
    }
    vs->db_ptr  = NULL;
    vs->owns_db = false;
    rosie_secure_zero(vs->enc_key, sizeof(vs->enc_key));
    vs->has_enc_key = false;
    vs->opened      = false;
}

void rosie_vault_store_set_enc_key(RosieVaultStore *vs, const uint8_t key_opt[ROSIE_AES256_KEY_BYTES]) {
    if (!vs) return;
    if (key_opt) {
        memcpy(vs->enc_key, key_opt, ROSIE_AES256_KEY_BYTES);
        vs->has_enc_key = true;
    } else {
        rosie_secure_zero(vs->enc_key, sizeof(vs->enc_key));
        vs->has_enc_key = false;
    }
}

void rosie_vault_store_set_encrypt_default(RosieVaultStore *vs, bool enabled) {
    if (!vs) return;
    vs->encrypt_by_default = enabled;
}

void rosie_vault_store_set_embedder(RosieVaultStore *vs, const RosieEmbedder *embedder_opt) {
    if (!vs) return;
    if (embedder_opt && embedder_opt->embed && embedder_opt->dim > 0u) {
        vs->embedder     = *embedder_opt;
        vs->has_embedder = true;
    } else {
        memset(&vs->embedder, 0, sizeof(vs->embedder));
        vs->has_embedder = false;
    }
}

void rosie_vault_store_set_context_summarizer(RosieVaultStore *vs,
                                              RosieContextSummarizerFn fn_opt,
                                              void *userdata) {
    if (!vs) return;
    vs->ctx_summarizer    = fn_opt;
    vs->ctx_summarizer_ud = userdata;
}

bool rosie_vault_default_context_prefix(void *userdata,
                                        const char *doc_title,
                                        const char *breadcrumb,
                                        const char *chunk_text,
                                        char *prefix_out,
                                        size_t prefix_cap) {
    (void)userdata;
    if (!prefix_out || prefix_cap < 16u) return false;
    const char *ttl = (doc_title && *doc_title) ? doc_title : "Document";
    const char *bc  = (breadcrumb && *breadcrumb) ? breadcrumb : ttl;
    char lead[96] = "";
    if (chunk_text && *chunk_text) {
        size_t w = 0u;
        for (const char *p = chunk_text; *p && w + 1u < sizeof(lead); p++) {
            if (*p == '\n' || *p == '\r') { if (w > 16u) break; lead[w++] = ' '; }
            else lead[w++] = *p;
        }
        lead[w] = '\0';
    }
    snprintf(prefix_out, prefix_cap, "From %s (%s): %s", ttl, bc, lead);
    return true;
}

/* ---------- 3. Resumable Chunked Upload Saga ---------- */

bool rosie_vault_put_init(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const char *upload_id,
                          const char *scope,
                          const char *rel_path,
                          const char *mime_opt,
                          uint64_t expected_size,
                          const char *expected_sha256_opt,
                          int encrypt_override,
                          const char *link_kind_opt,
                          const char *link_id_opt,
                          uint64_t *bytes_received_out) {
    if (!vs || !vs->opened || !authz || !is_safe_id_token(upload_id) || !is_safe_rel_path(rel_path)) {
        return false;
    }
    if (expected_size > ROSIE_VAULT_MAX_UPLOAD_BYTES) return false;

    const char *cscope = canonical_scope(scope);
    const char *owner_sub = resolve_owner_subdir(authz, cscope);
    bool do_enc = (encrypt_override > 0) ? true
                : (encrypt_override == 0 ? false : vs->encrypt_by_default);
    if (do_enc && !vs->has_enc_key) do_enc = false;

    /* Enforce authorization BEFORE staging a single byte! */
    char *target_full = vault_full_disk_path(vs, cscope, owner_sub, rel_path, do_enc);
    if (!target_full) return false;
    RosieAuthzDecision dec = rosie_authz_check_path(authz, target_full, ROSIE_OP_WRITE, NULL, 0u, NULL, 0u);
    free(target_full);
    if (dec != ROSIE_AUTHZ_ALLOW) return false;

    const char *mime = (mime_opt && *mime_opt) ? mime_opt : rosie_doc_guess_mime(rel_path);
    int64_t now = rosie_time_wall_secs();

    rosie_db_lock(vs_db(vs));

    /* Idempotent resume check: if upload_id already OPEN, return current bytes_received. */
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT bytes_received, state FROM vault_uploads WHERE upload_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, upload_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            uint64_t br = (uint64_t)sqlite3_column_int64(q, 0);
            const char *st = (const char *)sqlite3_column_text(q, 1);
            bool is_open = (st && strcmp(st, "OPEN") == 0);
            sqlite3_finalize(q);
            rosie_db_unlock(vs_db(vs));
            if (is_open) {
                if (bytes_received_out) *bytes_received_out = br;
                return true;
            }
            return false;
        }
        sqlite3_finalize(q);
    }

    char *part_name  = rosie_asprintf("%s.part", upload_id);
    char *stage_path = part_name ? rosie_fs_join3(vs->data_dir, ".rosie_stage", part_name) : NULL;
    free(part_name);
    if (!stage_path) {
        rosie_db_unlock(vs_db(vs));
        return false;
    }

    /* Create empty staging file durably */
    if (!durable_write_file(stage_path, (const uint8_t *)"", 0u)) {
        free(stage_path);
        rosie_db_unlock(vs_db(vs));
        return false;
    }

    sqlite3_stmt *ins = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "INSERT INTO vault_uploads("
            " upload_id, scope, owner_id, target_rel_path, mime, expected_size,"
            " expected_sha256, bytes_received, stage_path, encrypt_at_rest,"
            " link_kind, link_id, state, created_s, updated_s)"
            " VALUES(?,?,?,?,?,?,?,0,?,?,?,?,'OPEN',?,?);",
            -1, &ins, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ins, 1, upload_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 2, cscope, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 3, owner_sub, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 4, rel_path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 5, mime, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins, 6, (sqlite3_int64)expected_size);
        sqlite3_bind_text(ins, 7, expected_sha256_opt ? expected_sha256_opt : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 8, stage_path, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(ins, 9, do_enc ? 1 : 0);
        sqlite3_bind_text(ins, 10, link_kind_opt ? link_kind_opt : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(ins, 11, link_id_opt ? link_id_opt : "", -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(ins, 12, now);
        sqlite3_bind_int64(ins, 13, now);
        ok = (sqlite3_step(ins) == SQLITE_DONE);
        sqlite3_finalize(ins);
    }

    if (!ok) (void)rosie_fs_unlink(stage_path);
    free(stage_path);
    rosie_db_unlock(vs_db(vs));
    if (ok && bytes_received_out) *bytes_received_out = 0u;
    return ok;
}

bool rosie_vault_put_chunk(RosieVaultStore *vs,
                           const char *upload_id,
                           uint64_t offset,
                           const uint8_t *data,
                           size_t len,
                           uint64_t *bytes_received_out) {
    if (!vs || !vs->opened || !upload_id || !*upload_id) return false;
    if (len > 0u && !data) return false;

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    char stage_path[512] = {0};
    uint64_t cur_bytes = 0u;
    uint64_t exp_size  = 0u;
    bool open_ok = false;

    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT stage_path, bytes_received, expected_size, state"
            " FROM vault_uploads WHERE upload_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, upload_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *sp = (const char *)sqlite3_column_text(q, 0);
            const char *st = (const char *)sqlite3_column_text(q, 3);
            cur_bytes = (uint64_t)sqlite3_column_int64(q, 1);
            exp_size  = (uint64_t)sqlite3_column_int64(q, 2);
            if (sp && st && strcmp(st, "OPEN") == 0) {
                rosie_strlcpy(stage_path, sp, sizeof(stage_path));
                open_ok = true;
            }
        }
        sqlite3_finalize(q);
    }

    if (!open_ok) {
        rosie_db_unlock(vs_db(vs));
        return false;
    }

    /* Idempotent duplicate chunk handling: already committed to staging file! */
    if (offset + (uint64_t)len <= cur_bytes) {
        if (bytes_received_out) *bytes_received_out = cur_bytes;
        rosie_db_unlock(vs_db(vs));
        return true;
    }
    /* Reject out-of-order gaps or size overflow (caller queries PUT_STATUS to resume). */
    if (offset != cur_bytes || cur_bytes + (uint64_t)len > ROSIE_VAULT_MAX_UPLOAD_BYTES ||
        (exp_size > 0u && cur_bytes + (uint64_t)len > exp_size)) {
        rosie_db_unlock(vs_db(vs));
        return false;
    }

    if (len > 0u && !durable_append_file(stage_path, data, len)) {
        rosie_db_unlock(vs_db(vs));
        return false;
    }

    uint64_t new_bytes = cur_bytes + (uint64_t)len;
    sqlite3_stmt *upd = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "UPDATE vault_uploads SET bytes_received = ?, updated_s = ? WHERE upload_id = ?;",
            -1, &upd, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(upd, 1, (sqlite3_int64)new_bytes);
        sqlite3_bind_int64(upd, 2, rosie_time_wall_secs());
        sqlite3_bind_text(upd, 3, upload_id, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(upd) == SQLITE_DONE);
        sqlite3_finalize(upd);
    }
    rosie_db_unlock(vs_db(vs));

    if (ok && bytes_received_out) *bytes_received_out = new_bytes;
    return ok;
}

bool rosie_vault_put_status(RosieVaultStore *vs,
                            const char *upload_id,
                            uint64_t *bytes_received_out,
                            char state_out[16]) {
    if (bytes_received_out) *bytes_received_out = 0u;
    if (state_out) state_out[0] = '\0';
    if (!vs || !vs->opened || !upload_id || !*upload_id) return false;

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    bool found = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT bytes_received, state FROM vault_uploads WHERE upload_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, upload_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            if (bytes_received_out) *bytes_received_out = (uint64_t)sqlite3_column_int64(q, 0);
            const char *st = (const char *)sqlite3_column_text(q, 1);
            if (state_out && st) rosie_strlcpy(state_out, st, 16u);
            found = true;
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return found;
}

bool rosie_vault_put_abort(RosieVaultStore *vs, const char *upload_id) {
    if (!vs || !vs->opened || !upload_id || !*upload_id) return false;
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    char stage_path[512] = {0};
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT stage_path FROM vault_uploads WHERE upload_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, upload_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *sp = (const char *)sqlite3_column_text(q, 0);
            if (sp) rosie_strlcpy(stage_path, sp, sizeof(stage_path));
        }
        sqlite3_finalize(q);
    }
    if (stage_path[0]) (void)rosie_fs_unlink(stage_path);

    sqlite3_stmt *upd = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "UPDATE vault_uploads SET state = 'ABORTED', updated_s = ? WHERE upload_id = ?;",
            -1, &upd, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(upd, 1, rosie_time_wall_secs());
        sqlite3_bind_text(upd, 2, upload_id, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(upd) == SQLITE_DONE);
        sqlite3_finalize(upd);
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

bool rosie_vault_put_commit(RosieVaultStore *vs,
                            const RosieAuthzCtx *authz,
                            const char *upload_id,
                            char file_id_out[40],
                            char err_out[192]) {
    if (file_id_out) file_id_out[0] = '\0';
    if (err_out) err_out[0] = '\0';
    if (!vs || !vs->opened || !authz || !upload_id || !*upload_id) return false;

    char scope[16] = {0}, owner_id[64] = {0}, rel_path[256] = {0}, mime[96] = {0};
    char exp_sha[65] = {0}, stage_path[512] = {0}, link_kind[24] = {0}, link_id[96] = {0};
    uint64_t exp_size = 0u, bytes_rec = 0u;
    bool do_enc = false;
    bool found = false;

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT scope, owner_id, target_rel_path, mime, expected_size, expected_sha256,"
            " bytes_received, stage_path, encrypt_at_rest, link_kind, link_id, state"
            " FROM vault_uploads WHERE upload_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, upload_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *st = (const char *)sqlite3_column_text(q, 11);
            if (st && strcmp(st, "OPEN") == 0) {
                rosie_strlcpy(scope,      (const char *)sqlite3_column_text(q, 0), sizeof(scope));
                rosie_strlcpy(owner_id,   (const char *)sqlite3_column_text(q, 1), sizeof(owner_id));
                rosie_strlcpy(rel_path,   (const char *)sqlite3_column_text(q, 2), sizeof(rel_path));
                rosie_strlcpy(mime,       (const char *)sqlite3_column_text(q, 3), sizeof(mime));
                exp_size  = (uint64_t)sqlite3_column_int64(q, 4);
                rosie_strlcpy(exp_sha,    (const char *)sqlite3_column_text(q, 5), sizeof(exp_sha));
                bytes_rec = (uint64_t)sqlite3_column_int64(q, 6);
                rosie_strlcpy(stage_path, (const char *)sqlite3_column_text(q, 7), sizeof(stage_path));
                do_enc    = (sqlite3_column_int(q, 8) != 0);
                rosie_strlcpy(link_kind,  (const char *)sqlite3_column_text(q, 9), sizeof(link_kind));
                rosie_strlcpy(link_id,    (const char *)sqlite3_column_text(q, 10), sizeof(link_id));
                found = true;
            }
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));

    if (!found) {
        if (err_out) rosie_strlcpy(err_out, "Upload session not found or not open", 192u);
        return false;
    }

    /* 1. Read staged bytes & verify exact size + SHA-256 integrity! */
    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    if (!read_disk_file_bytes(stage_path, &raw, &raw_len)) {
        if (err_out) rosie_strlcpy(err_out, "Failed reading staged upload file", 192u);
        return false;
    }
    if ((uint64_t)raw_len != bytes_rec || (exp_size > 0u && (uint64_t)raw_len != exp_size)) {
        free(raw);
        if (err_out) rosie_strlcpy(err_out, "Staged file size mismatch (incomplete upload)", 192u);
        return false;
    }
    char actual_sha[65];
    rosie_sha256_hex(raw, raw_len, actual_sha);
    if (exp_sha[0] && !rosie_str_ieq(actual_sha, exp_sha)) {
        free(raw);
        if (err_out) rosie_strlcpy(err_out, "SHA-256 integrity mismatch — upload rejected", 192u);
        return false;
    }

    /* 2. Re-check write ACL on final destination and optionally seal RSE2 */
    char *final_path = vault_full_disk_path(vs, scope, owner_id, rel_path, do_enc);
    if (!final_path) {
        free(raw);
        return false;
    }
    if (rosie_authz_check_path(authz, final_path, ROSIE_OP_WRITE, NULL, 0u, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        free(raw);
        free(final_path);
        if (err_out) rosie_strlcpy(err_out, "Authorization denied on vault target path", 192u);
        return false;
    }

    char *move_src = rosie_strdup(stage_path);
    if (do_enc) {
        if (!vs->has_enc_key) {
            free(raw);
            free(final_path);
            free(move_src);
            if (err_out) rosie_strlcpy(err_out, "Encryption key unavailable", 192u);
            return false;
        }
        uint8_t *env = NULL;
        size_t env_len = 0u;
        bool sealed = rosie_vault_rag_seal_rse2(vs->enc_key,
                                                (const uint8_t *)rel_path, strlen(rel_path),
                                                raw, raw_len,
                                                &env, &env_len);
        rosie_secure_zero(raw, raw_len);
        free(raw);
        raw = NULL;
        if (!sealed) {
            free(final_path);
            free(move_src);
            if (err_out) rosie_strlcpy(err_out, "RSE2 encryption failed", 192u);
            return false;
        }
        char *enc_stage = rosie_asprintf("%s.enc.tmp", stage_path);
        bool wrote = enc_stage && durable_write_file(enc_stage, env, env_len);
        free(env);
        if (!wrote) {
            free(enc_stage);
            free(final_path);
            free(move_src);
            if (err_out) rosie_strlcpy(err_out, "Failed writing encrypted staging envelope", 192u);
            return false;
        }
        (void)rosie_fs_unlink(stage_path);
        free(move_src);
        move_src = enc_stage;
    } else {
        free(raw);
        raw = NULL;
    }

    /* 3. Atomic fsync + rename + parent-dir fsync onto final vault path */
    if (!durable_atomic_move(move_src, final_path)) {
        free(move_src);
        free(final_path);
        if (err_out) rosie_strlcpy(err_out, "Atomic move into vault failed", 192u);
        return false;
    }
    free(move_src);

    int64_t mtime_us = rosie_fs_mtime_us(final_path);
    free(final_path);

    /* 4. Single ACID SQLite transaction: upsert vault_files + entity_links + vault_outbox_jobs! */
    int64_t now = rosie_time_wall_secs();
    char file_id[40] = {0};
    const char *title = vault_basename(rel_path);

    rosie_db_lock(vs_db(vs));
    bool tx_ok = rosie_db_begin_immediate(vs_db(vs));
    if (tx_ok) {
        /* Reuse existing active file_id if overwriting same (scope, owner_id, rel_path). */
        sqlite3_stmt *ef = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "SELECT file_id FROM vault_files"
                " WHERE scope = ? AND owner_id = ? AND rel_path = ? AND deleted_at = 0;",
                -1, &ef, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ef, 1, scope, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ef, 2, owner_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ef, 3, rel_path, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(ef) == SQLITE_ROW) {
                const char *fid = (const char *)sqlite3_column_text(ef, 0);
                if (fid) rosie_strlcpy(file_id, fid, sizeof(file_id));
            }
            sqlite3_finalize(ef);
        }

        if (!file_id[0]) {
            char hex[33];
            gen_random_hex_id(hex);
            rosie_strlcpy(file_id, hex, sizeof(file_id));

            sqlite3_stmt *ins = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_files("
                    " file_id, scope, owner_id, rel_path, title, mime, size_bytes, sha256,"
                    " mtime_us, is_encrypted, index_state, index_error, extracted_md,"
                    " created_s, updated_s, deleted_at, trash_path, rev)"
                    " VALUES(?,?,?,?,?,?,?,?,?,?,0,'','',?,?,0,'',1);",
                    -1, &ins, NULL) == SQLITE_OK) {
                sqlite3_bind_text(ins, 1, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 2, scope, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 3, owner_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 4, rel_path, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 5, title, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 6, mime, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins, 7, (sqlite3_int64)raw_len);
                sqlite3_bind_text(ins, 8, actual_sha, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins, 9, mtime_us);
                sqlite3_bind_int(ins, 10, do_enc ? 1 : 0);
                sqlite3_bind_int64(ins, 11, now);
                sqlite3_bind_int64(ins, 12, now);
                tx_ok = (sqlite3_step(ins) == SQLITE_DONE);
                sqlite3_finalize(ins);
            } else {
                tx_ok = false;
            }
        } else {
            sqlite3_stmt *upd = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_files SET mime = ?, size_bytes = ?, sha256 = ?, mtime_us = ?,"
                    " is_encrypted = ?, index_state = 0, index_error = '', updated_s = ?, rev = rev + 1"
                    " WHERE file_id = ?;",
                    -1, &upd, NULL) == SQLITE_OK) {
                sqlite3_bind_text(upd, 1, mime, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(upd, 2, (sqlite3_int64)raw_len);
                sqlite3_bind_text(upd, 3, actual_sha, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(upd, 4, mtime_us);
                sqlite3_bind_int(upd, 5, do_enc ? 1 : 0);
                sqlite3_bind_int64(upd, 6, now);
                sqlite3_bind_text(upd, 7, file_id, -1, SQLITE_TRANSIENT);
                tx_ok = (sqlite3_step(upd) == SQLITE_DONE);
                sqlite3_finalize(upd);
            } else {
                tx_ok = false;
            }
        }

        /* Optional atomic link (e.g. dropped straight onto a Meeting or Chat!) */
        if (tx_ok && link_kind[0] && link_id[0]) {
            sqlite3_stmt *lk = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT OR IGNORE INTO entity_links(src_kind, src_id, dst_kind, dst_id, relation, created_s)"
                    " VALUES(?, ?, 'file', ?, 'references', ?);",
                    -1, &lk, NULL) == SQLITE_OK) {
                sqlite3_bind_text(lk, 1, link_kind, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(lk, 2, link_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(lk, 3, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(lk, 4, now);
                tx_ok = (sqlite3_step(lk) == SQLITE_DONE);
                sqlite3_finalize(lk);
            } else {
                tx_ok = false;
            }
        }

        /* Transactional Outbox Job — committed atomically with the file record! */
        if (tx_ok) {
            sqlite3_stmt *jb = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_outbox_jobs("
                    " job_type, file_id, state, attempts, max_attempts, next_run_s, lease_until_s,"
                    " last_error, created_s, updated_s)"
                    " VALUES('EXTRACT_AND_INDEX', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                    -1, &jb, NULL) == SQLITE_OK) {
                sqlite3_bind_text(jb, 1, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(jb, 2, now);
                sqlite3_bind_int64(jb, 3, now);
                sqlite3_bind_int64(jb, 4, now);
                tx_ok = (sqlite3_step(jb) == SQLITE_DONE);
                sqlite3_finalize(jb);
            } else {
                tx_ok = false;
            }
        }

        /* Mark upload Saga DONE */
        if (tx_ok) {
            sqlite3_stmt *up = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_uploads SET state = 'DONE', updated_s = ? WHERE upload_id = ?;",
                    -1, &up, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(up, 1, now);
                sqlite3_bind_text(up, 2, upload_id, -1, SQLITE_TRANSIENT);
                tx_ok = (sqlite3_step(up) == SQLITE_DONE);
                sqlite3_finalize(up);
            } else {
                tx_ok = false;
            }
        }

        if (tx_ok) tx_ok = rosie_db_commit(vs_db(vs));
        if (!tx_ok) rosie_db_rollback(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));

    if (!tx_ok) {
        if (err_out) rosie_strlcpy(err_out, "SQLite commit failed", 192u);
        return false;
    }
    if (file_id_out) rosie_strlcpy(file_id_out, file_id, 40u);
    return true;
}

bool rosie_vault_ingest_bytes(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *scope,
                              const char *rel_path,
                              const char *mime_opt,
                              const uint8_t *bytes,
                              size_t len,
                              int encrypt_override,
                              const char *link_kind_opt,
                              const char *link_id_opt,
                              char file_id_out[40],
                              char err_out[192]) {
    if (!bytes && len > 0u) return false;
    char upload_id[33];
    gen_random_hex_id(upload_id);
    char sha_hex[65];
    rosie_sha256_hex(bytes ? bytes : (const uint8_t *)"", len, sha_hex);

    uint64_t br = 0u;
    if (!rosie_vault_put_init(vs, authz, upload_id, scope, rel_path, mime_opt,
                              (uint64_t)len, sha_hex, encrypt_override,
                              link_kind_opt, link_id_opt, &br)) {
        if (err_out) rosie_strlcpy(err_out, "Upload init failed (invalid path or ACL)", 192u);
        return false;
    }
    if (len > 0u && !rosie_vault_put_chunk(vs, upload_id, 0u, bytes, len, &br)) {
        (void)rosie_vault_put_abort(vs, upload_id);
        if (err_out) rosie_strlcpy(err_out, "Chunk staging failed", 192u);
        return false;
    }
    if (!rosie_vault_put_commit(vs, authz, upload_id, file_id_out, err_out)) {
        (void)rosie_vault_put_abort(vs, upload_id);
        return false;
    }
    return true;
}

/* ---------- 4. Listing, Metadata, TOC Reader & Streaming Download ---------- */

static void fill_file_record_row(sqlite3_stmt *q, RosieVaultFileRecord *r) {
    memset(r, 0, sizeof(*r));
    const char *s0 = (const char *)sqlite3_column_text(q, 0);
    const char *s1 = (const char *)sqlite3_column_text(q, 1);
    const char *s2 = (const char *)sqlite3_column_text(q, 2);
    const char *s3 = (const char *)sqlite3_column_text(q, 3);
    const char *s4 = (const char *)sqlite3_column_text(q, 4);
    const char *s5 = (const char *)sqlite3_column_text(q, 5);
    const char *s7 = (const char *)sqlite3_column_text(q, 7);
    const char *s11 = (const char *)sqlite3_column_text(q, 11);
    if (s0) rosie_strlcpy(r->file_id, s0, sizeof(r->file_id));
    if (s1) rosie_strlcpy(r->scope, s1, sizeof(r->scope));
    if (s2) rosie_strlcpy(r->owner_id, s2, sizeof(r->owner_id));
    if (s3) rosie_strlcpy(r->rel_path, s3, sizeof(r->rel_path));
    if (s4) rosie_strlcpy(r->title, s4, sizeof(r->title));
    if (s5) rosie_strlcpy(r->mime, s5, sizeof(r->mime));
    r->size_bytes    = (uint64_t)sqlite3_column_int64(q, 6);
    if (s7) rosie_strlcpy(r->sha256, s7, sizeof(r->sha256));
    r->mtime_us      = sqlite3_column_int64(q, 8);
    r->is_encrypted  = (sqlite3_column_int(q, 9) != 0);
    r->index_state   = sqlite3_column_int(q, 10);
    if (s11) rosie_strlcpy(r->index_error, s11, sizeof(r->index_error));
    r->created_s     = sqlite3_column_int64(q, 12);
    r->updated_s     = sqlite3_column_int64(q, 13);
    r->deleted_at    = sqlite3_column_int64(q, 14);
    r->rev           = sqlite3_column_int64(q, 15);
    r->section_count = (uint32_t)sqlite3_column_int(q, 16);
    r->link_count    = (uint32_t)sqlite3_column_int(q, 17);
}

static bool authz_can_view_record(const RosieVaultStore *vs,
                                  const RosieAuthzCtx *authz,
                                  const RosieVaultFileRecord *r) {
    if (!authz) return false;
    if (authz->role == ROSIE_ROLE_SANDBOX || authz->role == ROSIE_ROLE_CONTACT) return false;
    if (strcmp(r->scope, "shared") == 0) {
        if ((authz->caps_mask & ROSIE_CAP_FILES_EVERYONE) == 0u) return false;
    } else {
        if ((authz->caps_mask & ROSIE_CAP_FILES_PRIVATE) == 0u) return false;
        const char *my_sub = resolve_owner_subdir(authz, "private");
        if (authz->role != ROSIE_ROLE_OWNER && !rosie_str_ieq(r->owner_id, my_sub)) return false;
    }
    if (r->deleted_at == 0) {
        char *full = vault_full_disk_path(vs, r->scope, r->owner_id, r->rel_path, r->is_encrypted);
        if (!full) return false;
        RosieAuthzDecision dec = rosie_authz_check_path(authz, full, ROSIE_OP_READ, NULL, 0u, NULL, 0u);
        free(full);
        if (dec != ROSIE_AUTHZ_ALLOW) return false;
    }
    return true;
}

size_t rosie_vault_list_files(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *scope_opt,
                              bool include_trashed,
                              RosieVaultFileRecord *out,
                              size_t max_out) {
    if (!vs || !vs->opened || !authz || !out || max_out == 0u) return 0u;
    bool filter_scope = (scope_opt && *scope_opt && !rosie_str_ieq(scope_opt, "all"));

    const char *sql =
        "SELECT f.file_id, f.scope, f.owner_id, f.rel_path, f.title, f.mime, f.size_bytes,"
        " f.sha256, f.mtime_us, f.is_encrypted, f.index_state, f.index_error,"
        " f.created_s, f.updated_s, f.deleted_at, f.rev,"
        " (SELECT COUNT(*) FROM vault_sections s WHERE s.file_id = f.file_id),"
        " (SELECT COUNT(*) FROM entity_links l WHERE l.dst_kind = 'file' AND l.dst_id = f.file_id)"
        " FROM vault_files f"
        " WHERE (?1 = 1 AND f.deleted_at > 0 OR ?1 = 0 AND f.deleted_at = 0)"
        "   AND (?2 = 0 OR f.scope = ?3)"
        " ORDER BY f.updated_s DESC, f.rel_path ASC;";

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    size_t count = 0u;
    if (sqlite3_prepare_v2(vs_db(vs)->handle, sql, -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_int(q, 1, include_trashed ? 1 : 0);
        sqlite3_bind_int(q, 2, filter_scope ? 1 : 0);
        sqlite3_bind_text(q, 3, filter_scope ? canonical_scope(scope_opt) : "", -1, SQLITE_TRANSIENT);
        while (count < max_out && sqlite3_step(q) == SQLITE_ROW) {
            RosieVaultFileRecord rec;
            fill_file_record_row(q, &rec);
            if (authz_can_view_record(vs, authz, &rec)) {
                out[count++] = rec;
            }
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return count;
}

bool rosie_vault_get_file(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const char *file_id,
                          RosieVaultFileRecord *out) {
    if (!vs || !vs->opened || !authz || !file_id || !*file_id || !out) return false;
    const char *sql =
        "SELECT f.file_id, f.scope, f.owner_id, f.rel_path, f.title, f.mime, f.size_bytes,"
        " f.sha256, f.mtime_us, f.is_encrypted, f.index_state, f.index_error,"
        " f.created_s, f.updated_s, f.deleted_at, f.rev,"
        " (SELECT COUNT(*) FROM vault_sections s WHERE s.file_id = f.file_id),"
        " (SELECT COUNT(*) FROM entity_links l WHERE l.dst_kind = 'file' AND l.dst_id = f.file_id)"
        " FROM vault_files f WHERE f.file_id = ?;";

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle, sql, -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            RosieVaultFileRecord rec;
            fill_file_record_row(q, &rec);
            if (authz_can_view_record(vs, authz, &rec)) {
                *out = rec;
                ok = true;
            }
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

bool rosie_vault_read_text(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           const char *file_id,
                           char **md_out,
                           RosieVaultSectionMeta **sections_out,
                           size_t *n_sections_out) {
    if (md_out) *md_out = NULL;
    if (sections_out) *sections_out = NULL;
    if (n_sections_out) *n_sections_out = 0u;
    if (!vs || !vs->opened || !authz || !file_id || !*file_id) return false;

    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec)) return false;

    rosie_db_lock(vs_db(vs));
    if (md_out) {
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "SELECT extracted_md FROM vault_files WHERE file_id = ?;",
                -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(q) == SQLITE_ROW) {
                const char *md = (const char *)sqlite3_column_text(q, 0);
                *md_out = rosie_strdup(md ? md : "");
            }
            sqlite3_finalize(q);
        }
    }

    if (sections_out && n_sections_out) {
        sqlite3_stmt *qs = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "SELECT section_id, parent_ord, ord, level, title, page_start, page_end, LENGTH(body_text)"
                " FROM vault_sections WHERE file_id = ? ORDER BY ord ASC;",
                -1, &qs, NULL) == SQLITE_OK) {
            sqlite3_bind_text(qs, 1, file_id, -1, SQLITE_TRANSIENT);
            RosieVaultSectionMeta *arr = NULL;
            size_t n = 0u, cap = 0u;
            while (sqlite3_step(qs) == SQLITE_ROW) {
                if (n >= cap) {
                    size_t nc = cap ? cap * 2u : 16u;
                    RosieVaultSectionMeta *na = (RosieVaultSectionMeta *)realloc(arr, nc * sizeof(*na));
                    if (!na) break;
                    arr = na;
                    cap = nc;
                }
                RosieVaultSectionMeta *m = &arr[n++];
                memset(m, 0, sizeof(*m));
                m->section_id = sqlite3_column_int64(qs, 0);
                m->parent_ord = sqlite3_column_int(qs, 1);
                m->ord        = sqlite3_column_int(qs, 2);
                m->level      = sqlite3_column_int(qs, 3);
                const char *t = (const char *)sqlite3_column_text(qs, 4);
                if (t) rosie_strlcpy(m->title, t, sizeof(m->title));
                m->page_start = sqlite3_column_int(qs, 5);
                m->page_end   = sqlite3_column_int(qs, 6);
                m->char_count = (uint32_t)sqlite3_column_int(qs, 7);
            }
            sqlite3_finalize(qs);
            *sections_out   = arr;
            *n_sections_out = n;
        }
    }
    rosie_db_unlock(vs_db(vs));
    return true;
}

bool rosie_vault_read_section(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *file_id,
                              int64_t section_id,
                              char **body_out) {
    if (body_out) *body_out = NULL;
    if (!vs || !vs->opened || !authz || !file_id || !*file_id || !body_out) return false;
    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec)) return false;

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT body_text FROM vault_sections WHERE file_id = ? AND section_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(q, 2, section_id);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *b = (const char *)sqlite3_column_text(q, 0);
            *body_out = rosie_strdup(b ? b : "");
            ok = (*body_out != NULL);
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

bool rosie_vault_get_chunk(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           const char *file_id,
                           uint64_t offset,
                           uint8_t *buf_out,
                           size_t buf_cap,
                           size_t *n_read_out,
                           uint64_t *total_size_out) {
    if (n_read_out) *n_read_out = 0u;
    if (total_size_out) *total_size_out = 0u;
    if (!vs || !vs->opened || !authz || !file_id || !buf_out || buf_cap == 0u) return false;

    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec) || rec.deleted_at != 0) return false;

    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    if (!vault_read_authorized_bytes(vs, authz, rec.scope, rec.owner_id, rec.rel_path,
                                     rec.is_encrypted, &raw, &raw_len)) {
        return false;
    }

    if (total_size_out) *total_size_out = (uint64_t)raw_len;
    if (offset >= (uint64_t)raw_len) {
        if (n_read_out) *n_read_out = 0u;
        rosie_secure_zero(raw, raw_len);
        free(raw);
        return true;
    }

    size_t avail = raw_len - (size_t)offset;
    size_t copy_n = avail < buf_cap ? avail : buf_cap;
    memcpy(buf_out, raw + (size_t)offset, copy_n);
    if (n_read_out) *n_read_out = copy_n;
    rosie_secure_zero(raw, raw_len);
    free(raw);
    return true;
}

/* ---------- 5. Transactional Outbox Worker, Chunking, FTS5 & Reconciler ---------- */

static void insert_section_chunks_locked(sqlite3 *h,
                                         const char *file_id,
                                         const char *file_title,
                                         int64_t section_id,
                                         const char *breadcrumb,
                                         const char *body_text,
                                         uint32_t *chunk_idx_io) {
    if (!body_text || !*body_text) return;
    /* Split body into ~280-word overlapping chunks without ever cutting UTF-8 codepoints. */
    typedef struct { size_t start; size_t end; } Span;
    Span *words = NULL;
    size_t nw = 0u, wcap = 0u;
    const char *p = body_text;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        size_t s = (size_t)(p - body_text);
        while (*p && !isspace((unsigned char)*p)) p++;
        size_t e = (size_t)(p - body_text);
        if (nw >= wcap) {
            size_t nc = wcap ? wcap * 2u : 128u;
            Span *nw_arr = (Span *)realloc(words, nc * sizeof(Span));
            if (!nw_arr) break;
            words = nw_arr;
            wcap  = nc;
        }
        words[nw].start = s;
        words[nw].end   = e;
        nw++;
    }
    if (nw == 0u) {
        free(words);
        return;
    }

    char *folded_title = fold_utf8_text(file_title);
    char *folded_bc    = fold_utf8_text(breadcrumb);

    size_t step = ROSIE_VAULT_CHUNK_WORDS - ROSIE_VAULT_OVERLAP_WORDS;
    for (size_t wi = 0u; wi < nw; ) {
        size_t end_wi = wi + ROSIE_VAULT_CHUNK_WORDS;
        if (end_wi > nw) end_wi = nw;
        size_t b0 = words[wi].start;
        size_t b1 = words[end_wi - 1u].end;
        char *raw_chunk = rosie_strndup(body_text + b0, b1 - b0);
        if (raw_chunk) {
            char *folded = fold_utf8_text(raw_chunk);
            uint32_t cidx = ++(*chunk_idx_io);

            sqlite3_stmt *ic = NULL;
            if (sqlite3_prepare_v2(h,
                    "INSERT INTO vault_chunks(file_id, section_id, chunk_idx, breadcrumb, raw_text, folded_text, context_prefix)"
                    " VALUES(?,?,?,?,?,?,'');",
                    -1, &ic, NULL) == SQLITE_OK) {
                sqlite3_bind_text(ic, 1, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ic, 2, section_id);
                sqlite3_bind_int(ic, 3, (int)cidx);
                sqlite3_bind_text(ic, 4, breadcrumb, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ic, 5, raw_chunk, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ic, 6, folded ? folded : "", -1, SQLITE_TRANSIENT);
                if (sqlite3_step(ic) == SQLITE_DONE) {
                    sqlite3_int64 cid = sqlite3_last_insert_rowid(h);
                    sqlite3_stmt *if_st = NULL;
                    if (sqlite3_prepare_v2(h,
                            "INSERT INTO vault_chunks_fts(rowid, title, breadcrumb, folded_text, context_prefix)"
                            " VALUES(?,?,?,?,'');",
                            -1, &if_st, NULL) == SQLITE_OK) {
                        sqlite3_bind_int64(if_st, 1, cid);
                        sqlite3_bind_text(if_st, 2, folded_title ? folded_title : "", -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(if_st, 3, folded_bc ? folded_bc : "", -1, SQLITE_TRANSIENT);
                        sqlite3_bind_text(if_st, 4, folded ? folded : "", -1, SQLITE_TRANSIENT);
                        (void)sqlite3_step(if_st);
                        sqlite3_finalize(if_st);
                    }
                }
                sqlite3_finalize(ic);
            }
            free(folded);
            free(raw_chunk);
        }
        if (end_wi >= nw) break;
        wi += step;
    }

    free(folded_title);
    free(folded_bc);
    free(words);
}

static void delete_file_fts_and_chunks_locked(sqlite3 *h, const char *file_id) {
    /* Contentless FTS5 requires explicit `'delete'` command with matching rowid & indexed columns. */
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(h,
            "SELECT c.chunk_id, f.title, c.breadcrumb, c.folded_text, c.context_prefix"
            " FROM vault_chunks c JOIN vault_files f ON f.file_id = c.file_id"
            " WHERE c.file_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(q) == SQLITE_ROW) {
            sqlite3_int64 cid = sqlite3_column_int64(q, 0);
            const char *t  = (const char *)sqlite3_column_text(q, 1);
            const char *bc = (const char *)sqlite3_column_text(q, 2);
            const char *ft = (const char *)sqlite3_column_text(q, 3);
            const char *cp = (const char *)sqlite3_column_text(q, 4);
            char *ftitle = fold_utf8_text(t ? t : "");
            char *fbc    = fold_utf8_text(bc ? bc : "");
            sqlite3_stmt *del = NULL;
            if (sqlite3_prepare_v2(h,
                    "INSERT INTO vault_chunks_fts(vault_chunks_fts, rowid, title, breadcrumb, folded_text, context_prefix)"
                    " VALUES('delete', ?, ?, ?, ?, ?);",
                    -1, &del, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(del, 1, cid);
                sqlite3_bind_text(del, 2, ftitle ? ftitle : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(del, 3, fbc ? fbc : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(del, 4, ft ? ft : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(del, 5, cp ? cp : "", -1, SQLITE_TRANSIENT);
                (void)sqlite3_step(del);
                sqlite3_finalize(del);
            }
            free(ftitle);
            free(fbc);
        }
        sqlite3_finalize(q);
    }

    sqlite3_stmt *dc = NULL;
    if (sqlite3_prepare_v2(h, "DELETE FROM vault_chunks WHERE file_id = ?;", -1, &dc, NULL) == SQLITE_OK) {
        sqlite3_bind_text(dc, 1, file_id, -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(dc);
        sqlite3_finalize(dc);
    }
    sqlite3_stmt *ds = NULL;
    if (sqlite3_prepare_v2(h, "DELETE FROM vault_sections WHERE file_id = ?;", -1, &ds, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ds, 1, file_id, -1, SQLITE_TRANSIENT);
        (void)sqlite3_step(ds);
        sqlite3_finalize(ds);
    }
}

uint32_t rosie_vault_reclaim_expired_leases(RosieVaultStore *vs, int64_t now_s) {
    if (!vs || !vs->opened) return 0u;
    int64_t now = (now_s > 0) ? now_s : rosie_time_wall_secs();
    uint32_t total = 0u;

    rosie_db_lock(vs_db(vs));
    if (rosie_db_begin_immediate(vs_db(vs))) {
        /* Expired leases that exhausted max_attempts move safely to DEAD_LETTER. */
        sqlite3_stmt *dl = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_outbox_jobs SET state = 'DEAD_LETTER', last_error = 'Worker lease expired (crash/timeout)', updated_s = ?"
                " WHERE state = 'RUNNING' AND lease_until_s < ? AND attempts >= max_attempts;",
                -1, &dl, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(dl, 1, now);
            sqlite3_bind_int64(dl, 2, now);
            if (sqlite3_step(dl) == SQLITE_DONE) total += (uint32_t)sqlite3_changes(vs_db(vs)->handle);
            sqlite3_finalize(dl);
        }
        /* Expired leases with retries left return to PENDING cleanly. */
        sqlite3_stmt *rq = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_outbox_jobs SET state = 'PENDING', lease_until_s = 0, next_run_s = ?, updated_s = ?"
                " WHERE state = 'RUNNING' AND lease_until_s < ? AND attempts < max_attempts;",
                -1, &rq, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(rq, 1, now);
            sqlite3_bind_int64(rq, 2, now);
            sqlite3_bind_int64(rq, 3, now);
            if (sqlite3_step(rq) == SQLITE_DONE) total += (uint32_t)sqlite3_changes(vs_db(vs)->handle);
            sqlite3_finalize(rq);
        }
        (void)rosie_db_commit(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    return total;
}

bool rosie_vault_process_next_job(RosieVaultStore *vs,
                                  const RosieAuthzCtx *authz,
                                  int64_t now_s,
                                  bool *did_work_out) {
    if (did_work_out) *did_work_out = false;
    if (!vs || !vs->opened || !authz) return false;
    int64_t now = (now_s > 0) ? now_s : rosie_time_wall_secs();

    /* 1. Claim 1 ready job under IMMEDIATE transaction lease */
    int64_t job_id = 0;
    int attempts = 0, max_attempts = 3;
    char job_type[32] = {0}, file_id[40] = {0};

    rosie_db_lock(vs_db(vs));
    if (rosie_db_begin_immediate(vs_db(vs))) {
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "SELECT job_id, job_type, file_id, attempts, max_attempts"
                " FROM vault_outbox_jobs"
                " WHERE state = 'PENDING' AND next_run_s <= ?"
                " ORDER BY job_id ASC LIMIT 1;",
                -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(q, 1, now);
            if (sqlite3_step(q) == SQLITE_ROW) {
                job_id       = sqlite3_column_int64(q, 0);
                rosie_strlcpy(job_type, (const char *)sqlite3_column_text(q, 1), sizeof(job_type));
                rosie_strlcpy(file_id,  (const char *)sqlite3_column_text(q, 2), sizeof(file_id));
                attempts     = sqlite3_column_int(q, 3) + 1;
                max_attempts = sqlite3_column_int(q, 4);
            }
            sqlite3_finalize(q);
        }
        if (job_id > 0) {
            sqlite3_stmt *cl = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_outbox_jobs SET state = 'RUNNING', attempts = ?,"
                    " lease_until_s = ?, updated_s = ? WHERE job_id = ?;",
                    -1, &cl, NULL) == SQLITE_OK) {
                sqlite3_bind_int(cl, 1, attempts);
                sqlite3_bind_int64(cl, 2, now + ROSIE_VAULT_LEASE_SECS);
                sqlite3_bind_int64(cl, 3, now);
                sqlite3_bind_int64(cl, 4, job_id);
                (void)sqlite3_step(cl);
                sqlite3_finalize(cl);
            }
        }
        (void)rosie_db_commit(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));

    if (job_id <= 0) return true; /* Queue empty — clean no-op */
    if (did_work_out) *did_work_out = true;

    /* 2. Execute extraction OUTSIDE DB lock so readers & uploads stay fast! */
    RosieVaultFileRecord rec;
    bool ok = false;
    char err_msg[192] = {0};
    RosieExtractedDoc doc;
    rosie_extracted_doc_init(&doc);

    if (!rosie_vault_get_file(vs, authz, file_id, &rec) || rec.deleted_at != 0) {
        /* File was deleted before job ran -> mark job DONE cleanly. */
        rosie_db_lock(vs_db(vs));
        sqlite3_stmt *dn = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_outbox_jobs SET state = 'DONE', updated_s = ? WHERE job_id = ?;",
                -1, &dn, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(dn, 1, now);
            sqlite3_bind_int64(dn, 2, job_id);
            (void)sqlite3_step(dn);
            sqlite3_finalize(dn);
        }
        rosie_db_unlock(vs_db(vs));
        return true;
    }

    /* Stage 2B: Contextual chunk prefix generation + FTS refresh */
    if (strcmp(job_type, "CONTEXTUALIZE") == 0) {
        typedef struct { int64_t cid; char bc[256]; char *raw; char *folded; char old_ctx[256]; char new_ctx[256]; } CtxChunk;
        CtxChunk *items = NULL;
        size_t ni = 0u, cap_i = 0u;
        rosie_db_lock(vs_db(vs));
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "SELECT chunk_id, breadcrumb, raw_text, folded_text, context_prefix FROM vault_chunks "
                "WHERE file_id = ? ORDER BY chunk_idx ASC;", -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
            while (sqlite3_step(q) == SQLITE_ROW) {
                if (ni >= cap_i) {
                    size_t nc_i = cap_i ? cap_i * 2u : 16u;
                    CtxChunk *tmp = (CtxChunk *)realloc(items, nc_i * sizeof(*tmp));
                    if (!tmp) break;
                    items = tmp;
                    cap_i = nc_i;
                }
                CtxChunk *it = &items[ni++];
                memset(it, 0, sizeof(*it));
                it->cid    = sqlite3_column_int64(q, 0);
                rosie_strlcpy(it->bc, (const char *)sqlite3_column_text(q, 1), sizeof(it->bc));
                it->raw    = rosie_strdup((const char *)sqlite3_column_text(q, 2));
                it->folded = rosie_strdup((const char *)sqlite3_column_text(q, 3));
                rosie_strlcpy(it->old_ctx, (const char *)sqlite3_column_text(q, 4), sizeof(it->old_ctx));
            }
            sqlite3_finalize(q);
        }
        rosie_db_unlock(vs_db(vs));

        bool any_ctx = false;
        if (vs->ctx_summarizer) {
            for (size_t i = 0u; i < ni; i++) {
                if (vs->ctx_summarizer(vs->ctx_summarizer_ud, rec.title, items[i].bc,
                                       items[i].raw ? items[i].raw : "",
                                       items[i].new_ctx, sizeof(items[i].new_ctx)) &&
                    items[i].new_ctx[0]) {
                    any_ctx = true;
                }
            }
        }

        rosie_db_lock(vs_db(vs));
        if (rosie_db_begin_immediate(vs_db(vs))) {
            char *ft_title = fold_utf8_text(rec.title);
            for (size_t i = 0u; i < ni; i++) {
                if (!items[i].new_ctx[0]) continue;
                char *ft_bc      = fold_utf8_text(items[i].bc);
                char *ft_old_ctx = fold_utf8_text(items[i].old_ctx);
                char *ft_new_ctx = fold_utf8_text(items[i].new_ctx);
                sqlite3_stmt *df = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "INSERT INTO vault_chunks_fts(vault_chunks_fts, rowid, title, breadcrumb, folded_text, context_prefix) "
                        "VALUES('delete', ?, ?, ?, ?, ?);", -1, &df, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(df, 1, items[i].cid);
                    sqlite3_bind_text(df, 2, ft_title ? ft_title : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(df, 3, ft_bc ? ft_bc : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(df, 4, items[i].folded ? items[i].folded : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(df, 5, ft_old_ctx ? ft_old_ctx : "", -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(df);
                    sqlite3_finalize(df);
                }
                sqlite3_stmt *uc = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_chunks SET context_prefix = ? WHERE chunk_id = ?;",
                        -1, &uc, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(uc, 1, items[i].new_ctx, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(uc, 2, items[i].cid);
                    (void)sqlite3_step(uc);
                    sqlite3_finalize(uc);
                }
                sqlite3_stmt *af = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "INSERT INTO vault_chunks_fts(rowid, title, breadcrumb, folded_text, context_prefix) "
                        "VALUES(?, ?, ?, ?, ?);", -1, &af, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(af, 1, items[i].cid);
                    sqlite3_bind_text(af, 2, ft_title ? ft_title : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(af, 3, ft_bc ? ft_bc : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(af, 4, items[i].folded ? items[i].folded : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(af, 5, ft_new_ctx ? ft_new_ctx : "", -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(af);
                    sqlite3_finalize(af);
                }
                free(ft_bc);
                free(ft_old_ctx);
                free(ft_new_ctx);
            }
            free(ft_title);
            if (any_ctx) {
                sqlite3_stmt *uf = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_files SET index_state = ?, updated_s = ? WHERE file_id = ?;",
                        -1, &uf, NULL) == SQLITE_OK) {
                    sqlite3_bind_int(uf, 1, ROSIE_VINDEX_READY_CONTEXTUAL);
                    sqlite3_bind_int64(uf, 2, now);
                    sqlite3_bind_text(uf, 3, file_id, -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(uf);
                    sqlite3_finalize(uf);
                }
                if (vs->has_embedder) {
                    sqlite3_stmt *ej = NULL;
                    if (sqlite3_prepare_v2(vs_db(vs)->handle,
                            "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                            " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                            " VALUES('EMBED_CHUNKS', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                            -1, &ej, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(ej, 1, file_id, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(ej, 2, now);
                        sqlite3_bind_int64(ej, 3, now);
                        sqlite3_bind_int64(ej, 4, now);
                        (void)sqlite3_step(ej);
                        sqlite3_finalize(ej);
                    }
                }
            }
            sqlite3_stmt *uj = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_outbox_jobs SET state = 'DONE', last_error = '', updated_s = ? WHERE job_id = ?;",
                    -1, &uj, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(uj, 1, now);
                sqlite3_bind_int64(uj, 2, job_id);
                (void)sqlite3_step(uj);
                sqlite3_finalize(uj);
            }
            (void)rosie_db_commit(vs_db(vs));
        }
        rosie_db_unlock(vs_db(vs));
        for (size_t i = 0u; i < ni; i++) { free(items[i].raw); free(items[i].folded); }
        free(items);
        return true;
    }

    /* Stage 2A: Compute L2-normalized float32 embeddings into `vault_chunk_vecs` */
    if (strcmp(job_type, "EMBED_CHUNKS") == 0) {
        typedef struct { int64_t cid; char *text; float *vec; bool ok; } EmbChunk;
        EmbChunk *items = NULL;
        size_t ni = 0u, cap_i = 0u;
        uint32_t dim = vs->has_embedder ? vs->embedder.dim : 0u;
        const char *mname = (vs->has_embedder && vs->embedder.name) ? vs->embedder.name : "embed";

        if (vs->has_embedder && dim > 0u && dim <= ROSIE_EMBED_MAX_DIM) {
            rosie_db_lock(vs_db(vs));
            sqlite3_stmt *q = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "SELECT chunk_id, breadcrumb, context_prefix, raw_text FROM vault_chunks "
                    "WHERE file_id = ? ORDER BY chunk_idx ASC;", -1, &q, NULL) == SQLITE_OK) {
                sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
                while (sqlite3_step(q) == SQLITE_ROW) {
                    if (ni >= cap_i) {
                        size_t nc_i = cap_i ? cap_i * 2u : 16u;
                        EmbChunk *tmp = (EmbChunk *)realloc(items, nc_i * sizeof(*tmp));
                        if (!tmp) break;
                        items = tmp;
                        cap_i = nc_i;
                    }
                    EmbChunk *it = &items[ni++];
                    memset(it, 0, sizeof(*it));
                    it->cid = sqlite3_column_int64(q, 0);
                    const char *bc  = (const char *)sqlite3_column_text(q, 1);
                    const char *ctx = (const char *)sqlite3_column_text(q, 2);
                    const char *raw_t = (const char *)sqlite3_column_text(q, 3);
                    RosieStr combo;
                    rosie_str_init(&combo, 512u);
                    if (ctx && *ctx) { rosie_str_append(&combo, ctx); rosie_str_append_char(&combo, '\n'); }
                    else if (bc && *bc) { rosie_str_append(&combo, bc); rosie_str_append_char(&combo, '\n'); }
                    if (raw_t && *raw_t) rosie_str_append(&combo, raw_t);
                    it->text = rosie_str_take(&combo);
                }
                sqlite3_finalize(q);
            }
            rosie_db_unlock(vs_db(vs));

            for (size_t i = 0u; i < ni; i++) {
                items[i].vec = (float *)calloc(dim, sizeof(float));
                if (items[i].vec && items[i].text &&
                    vs->embedder.embed(vs->embedder.ctx, items[i].text, items[i].vec, dim)) {
                    (void)rosie_vec_l2_normalize_f32(items[i].vec, dim);
                    items[i].ok = true;
                }
            }
        }

        size_t embedded = 0u;
        rosie_db_lock(vs_db(vs));
        if (rosie_db_begin_immediate(vs_db(vs))) {
            for (size_t i = 0u; i < ni; i++) {
                if (!items[i].ok) continue;
                sqlite3_stmt *iv = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "INSERT INTO vault_chunk_vecs(chunk_id, model, dim, vec, updated_s) VALUES(?,?,?,?,?) "
                        "ON CONFLICT(chunk_id) DO UPDATE SET model=excluded.model, dim=excluded.dim, "
                        "vec=excluded.vec, updated_s=excluded.updated_s;",
                        -1, &iv, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(iv, 1, items[i].cid);
                    sqlite3_bind_text(iv, 2, mname, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(iv, 3, (int)dim);
                    sqlite3_bind_blob(iv, 4, items[i].vec, (int)((size_t)dim * sizeof(float)), SQLITE_TRANSIENT);
                    sqlite3_bind_int64(iv, 5, now);
                    if (sqlite3_step(iv) == SQLITE_DONE) embedded++;
                    sqlite3_finalize(iv);
                }
            }
            if (embedded > 0u) {
                sqlite3_stmt *uf = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_files SET index_state = MAX(index_state, ?), updated_s = ? WHERE file_id = ?;",
                        -1, &uf, NULL) == SQLITE_OK) {
                    sqlite3_bind_int(uf, 1, ROSIE_VINDEX_READY_SEMANTIC);
                    sqlite3_bind_int64(uf, 2, now);
                    sqlite3_bind_text(uf, 3, file_id, -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(uf);
                    sqlite3_finalize(uf);
                }
            }
            sqlite3_stmt *uj = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_outbox_jobs SET state = 'DONE', last_error = '', updated_s = ? WHERE job_id = ?;",
                    -1, &uj, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(uj, 1, now);
                sqlite3_bind_int64(uj, 2, job_id);
                (void)sqlite3_step(uj);
                sqlite3_finalize(uj);
            }
            (void)rosie_db_commit(vs_db(vs));
        }
        rosie_db_unlock(vs_db(vs));
        for (size_t i = 0u; i < ni; i++) { free(items[i].text); free(items[i].vec); }
        free(items);
        return true;
    }

    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    if (!vault_read_authorized_bytes(vs, authz, rec.scope, rec.owner_id, rec.rel_path,
                                     rec.is_encrypted, &raw, &raw_len)) {
        rosie_strlcpy(err_msg, "Could not read or decrypt vault file", sizeof(err_msg));
    } else {
        ok = rosie_doc_extract(&vs->extractors, rec.rel_path, rec.mime, raw, raw_len, &doc);
        if (!ok) {
            rosie_strlcpy(err_msg, doc.error[0] ? doc.error : "Document extractor failed", sizeof(err_msg));
        }
        rosie_secure_zero(raw, raw_len);
        free(raw);
    }

    /* 3. Commit extracted TOC + chunks + FTS5 + job DONE (or backoff / DEAD_LETTER) atomically! */
    rosie_db_lock(vs_db(vs));
    if (rosie_db_begin_immediate(vs_db(vs))) {
        if (ok) {
            delete_file_fts_and_chunks_locked(vs_db(vs)->handle, file_id);

            uint32_t chunk_seq = 0u;
            for (size_t i = 0u; i < doc.n_sections; i++) {
                const RosieDocSection *s = &doc.sections[i];
                sqlite3_stmt *is = NULL;
                int64_t sec_id = 0;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "INSERT INTO vault_sections(file_id, parent_ord, ord, level, title, page_start, page_end, body_text, context_prefix)"
                        " VALUES(?,?,?,?,?,?,?,?,'');",
                        -1, &is, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(is, 1, file_id, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(is, 2, s->parent_idx);
                    sqlite3_bind_int(is, 3, (int)i);
                    sqlite3_bind_int(is, 4, s->level);
                    sqlite3_bind_text(is, 5, s->title, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int(is, 6, s->page_start);
                    sqlite3_bind_int(is, 7, s->page_end);
                    sqlite3_bind_text(is, 8, s->body ? s->body : "", -1, SQLITE_TRANSIENT);
                    if (sqlite3_step(is) == SQLITE_DONE) {
                        sec_id = sqlite3_last_insert_rowid(vs_db(vs)->handle);
                    }
                    sqlite3_finalize(is);
                }
                char bc[256];
                snprintf(bc, sizeof(bc), "%.120s > %.120s", rec.title, s->title);
                insert_section_chunks_locked(vs_db(vs)->handle, file_id, rec.title, sec_id, bc,
                                             s->body ? s->body : "", &chunk_seq);
            }

            /* Even metadata_only binaries get 1 title chunk so filename/title FTS search finds them! */
            if (chunk_seq == 0u) {
                insert_section_chunks_locked(vs_db(vs)->handle, file_id, rec.title, 0, rec.rel_path,
                                             rec.rel_path, &chunk_seq);
            }

            int next_state = doc.metadata_only ? ROSIE_VINDEX_METADATA_ONLY : ROSIE_VINDEX_READY_LEXICAL;
            sqlite3_stmt *uf = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_files SET index_state = ?, index_error = '', extracted_md = ?, updated_s = ?"
                    " WHERE file_id = ?;",
                    -1, &uf, NULL) == SQLITE_OK) {
                sqlite3_bind_int(uf, 1, next_state);
                sqlite3_bind_text(uf, 2, doc.full_markdown ? doc.full_markdown : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(uf, 3, now);
                sqlite3_bind_text(uf, 4, file_id, -1, SQLITE_TRANSIENT);
                (void)sqlite3_step(uf);
                sqlite3_finalize(uf);
            }

            sqlite3_stmt *uj = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_outbox_jobs SET state = 'DONE', last_error = '', updated_s = ? WHERE job_id = ?;",
                    -1, &uj, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(uj, 1, now);
                sqlite3_bind_int64(uj, 2, job_id);
                (void)sqlite3_step(uj);
                sqlite3_finalize(uj);
            }

            /* Enqueue Stage 2 outbox jobs (Contextualization and/or Semantic Embedding) atomically! */
            if (!doc.metadata_only) {
                if (vs->ctx_summarizer) {
                    sqlite3_stmt *cj = NULL;
                    if (sqlite3_prepare_v2(vs_db(vs)->handle,
                            "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                            " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                            " VALUES('CONTEXTUALIZE', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                            -1, &cj, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(cj, 1, file_id, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(cj, 2, now);
                        sqlite3_bind_int64(cj, 3, now);
                        sqlite3_bind_int64(cj, 4, now);
                        (void)sqlite3_step(cj);
                        sqlite3_finalize(cj);
                    }
                } else if (vs->has_embedder) {
                    sqlite3_stmt *ej = NULL;
                    if (sqlite3_prepare_v2(vs_db(vs)->handle,
                            "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                            " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                            " VALUES('EMBED_CHUNKS', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                            -1, &ej, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(ej, 1, file_id, -1, SQLITE_TRANSIENT);
                        sqlite3_bind_int64(ej, 2, now);
                        sqlite3_bind_int64(ej, 3, now);
                        sqlite3_bind_int64(ej, 4, now);
                        (void)sqlite3_step(ej);
                        sqlite3_finalize(ej);
                    }
                }
            }
        } else {
            bool dead = (attempts >= max_attempts);
            int64_t backoff = (attempts == 1) ? 10 : ((attempts == 2) ? 60 : 300);
            sqlite3_stmt *uj = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_outbox_jobs SET state = ?, next_run_s = ?, lease_until_s = 0,"
                    " last_error = ?, updated_s = ? WHERE job_id = ?;",
                    -1, &uj, NULL) == SQLITE_OK) {
                sqlite3_bind_text(uj, 1, dead ? "DEAD_LETTER" : "PENDING", -1, SQLITE_STATIC);
                sqlite3_bind_int64(uj, 2, now + backoff);
                sqlite3_bind_text(uj, 3, err_msg, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(uj, 4, now);
                sqlite3_bind_int64(uj, 5, job_id);
                (void)sqlite3_step(uj);
                sqlite3_finalize(uj);
            }
            if (dead) {
                sqlite3_stmt *uf = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_files SET index_state = ?, index_error = ?, updated_s = ? WHERE file_id = ?;",
                        -1, &uf, NULL) == SQLITE_OK) {
                    sqlite3_bind_int(uf, 1, ROSIE_VINDEX_FAILED);
                    sqlite3_bind_text(uf, 2, err_msg, -1, SQLITE_TRANSIENT);
                    sqlite3_bind_int64(uf, 3, now);
                    sqlite3_bind_text(uf, 4, file_id, -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(uf);
                    sqlite3_finalize(uf);
                }
            }
        }
        (void)rosie_db_commit(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    rosie_extracted_doc_clear(&doc);
    return true;
}

uint32_t rosie_vault_drain_jobs(RosieVaultStore *vs, const RosieAuthzCtx *authz, uint32_t max_jobs) {
    uint32_t done = 0u;
    uint32_t cap = (max_jobs == 0u) ? 256u : max_jobs;
    for (uint32_t i = 0u; i < cap; i++) {
        bool did_work = false;
        if (!rosie_vault_process_next_job(vs, authz, 0, &did_work) || !did_work) break;
        done++;
    }
    return done;
}

bool rosie_vault_retry_index(RosieVaultStore *vs, const char *file_id) {
    if (!vs || !vs->opened || !file_id || !*file_id) return false;
    int64_t now = rosie_time_wall_secs();
    rosie_db_lock(vs_db(vs));
    bool ok = rosie_db_begin_immediate(vs_db(vs));
    if (ok) {
        sqlite3_stmt *uf = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_files SET index_state = 0, index_error = '', updated_s = ? WHERE file_id = ?;",
                -1, &uf, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(uf, 1, now);
            sqlite3_bind_text(uf, 2, file_id, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(uf) == SQLITE_DONE && sqlite3_changes(vs_db(vs)->handle) > 0);
            sqlite3_finalize(uf);
        } else {
            ok = false;
        }
        if (ok) {
            sqlite3_stmt *jb = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                    " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                    " VALUES('EXTRACT_AND_INDEX', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                    -1, &jb, NULL) == SQLITE_OK) {
                sqlite3_bind_text(jb, 1, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(jb, 2, now);
                sqlite3_bind_int64(jb, 3, now);
                sqlite3_bind_int64(jb, 4, now);
                ok = (sqlite3_step(jb) == SQLITE_DONE);
                sqlite3_finalize(jb);
            } else {
                ok = false;
            }
        }
        if (ok) ok = rosie_db_commit(vs_db(vs));
        if (!ok) rosie_db_rollback(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

/* Reconciler recursive directory walker (adopts disk files missing in DB & detects external edits). */
static void reconcile_adopt_file(RosieVaultStore *vs,
                                 const RosieAuthzCtx *authz,
                                 const char *scope,
                                 const char *owner_sub,
                                 const char *full_path,
                                 const char *disk_rel,
                                 RosieVaultReconcileStats *st) {
    if (rosie_authz_check_path(authz, full_path, ROSIE_OP_READ, NULL, 0u, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return;
    }
    bool is_enc = rosie_str_ends_with_ci(disk_rel, ".enc");
    char logical_rel[256];
    rosie_strlcpy(logical_rel, disk_rel, sizeof(logical_rel));
    if (is_enc && strlen(logical_rel) > 4u) {
        logical_rel[strlen(logical_rel) - 4u] = '\0';
    }
    if (!is_safe_rel_path(logical_rel)) return;

    int64_t mtime = rosie_fs_mtime_us(full_path);
    int64_t now = rosie_time_wall_secs();

    char existing_id[40] = {0};
    int64_t existing_mtime = -1;
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT file_id, mtime_us FROM vault_files"
            " WHERE scope = ? AND owner_id = ? AND rel_path = ? AND deleted_at = 0;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, scope, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, owner_sub, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, logical_rel, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *fid = (const char *)sqlite3_column_text(q, 0);
            if (fid) rosie_strlcpy(existing_id, fid, sizeof(existing_id));
            existing_mtime = sqlite3_column_int64(q, 1);
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));

    if (existing_id[0] && existing_mtime == mtime) return; /* Already synchronized! */

    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    if (!read_disk_file_bytes(full_path, &raw, &raw_len)) return;
    char sha[65];
    rosie_sha256_hex(raw, raw_len, sha);
    free(raw);

    const char *mime  = rosie_doc_guess_mime(logical_rel);
    const char *title = vault_basename(logical_rel);

    rosie_db_lock(vs_db(vs));
    if (rosie_db_begin_immediate(vs_db(vs))) {
        char fid[40] = {0};
        bool ok = false;
        if (!existing_id[0]) {
            char hex[33];
            gen_random_hex_id(hex);
            rosie_strlcpy(fid, hex, sizeof(fid));
            sqlite3_stmt *ins = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_files("
                    " file_id, scope, owner_id, rel_path, title, mime, size_bytes, sha256,"
                    " mtime_us, is_encrypted, index_state, index_error, extracted_md,"
                    " created_s, updated_s, deleted_at, trash_path, rev)"
                    " VALUES(?,?,?,?,?,?,?,?,?,?,0,'','',?,?,0,'',1);",
                    -1, &ins, NULL) == SQLITE_OK) {
                sqlite3_bind_text(ins, 1, fid, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 2, scope, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 3, owner_sub, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 4, logical_rel, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 5, title, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ins, 6, mime, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins, 7, (sqlite3_int64)raw_len);
                sqlite3_bind_text(ins, 8, sha, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ins, 9, mtime);
                sqlite3_bind_int(ins, 10, is_enc ? 1 : 0);
                sqlite3_bind_int64(ins, 11, now);
                sqlite3_bind_int64(ins, 12, now);
                ok = (sqlite3_step(ins) == SQLITE_DONE);
                sqlite3_finalize(ins);
            }
            if (ok && st) st->adopted++;
        } else {
            rosie_strlcpy(fid, existing_id, sizeof(fid));
            sqlite3_stmt *upd = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "UPDATE vault_files SET size_bytes = ?, sha256 = ?, mtime_us = ?,"
                    " is_encrypted = ?, index_state = 0, updated_s = ?, rev = rev + 1"
                    " WHERE file_id = ?;",
                    -1, &upd, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(upd, 1, (sqlite3_int64)raw_len);
                sqlite3_bind_text(upd, 2, sha, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(upd, 3, mtime);
                sqlite3_bind_int(upd, 4, is_enc ? 1 : 0);
                sqlite3_bind_int64(upd, 5, now);
                sqlite3_bind_text(upd, 6, fid, -1, SQLITE_TRANSIENT);
                ok = (sqlite3_step(upd) == SQLITE_DONE);
                sqlite3_finalize(upd);
            }
            if (ok && st) st->updated++;
        }

        if (ok) {
            sqlite3_stmt *jb = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                    " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                    " VALUES('EXTRACT_AND_INDEX', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                    -1, &jb, NULL) == SQLITE_OK) {
                sqlite3_bind_text(jb, 1, fid, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(jb, 2, now);
                sqlite3_bind_int64(jb, 3, now);
                sqlite3_bind_int64(jb, 4, now);
                (void)sqlite3_step(jb);
                sqlite3_finalize(jb);
            }
            (void)rosie_db_commit(vs_db(vs));
        } else {
            rosie_db_rollback(vs_db(vs));
        }
    }
    rosie_db_unlock(vs_db(vs));
}

static void reconcile_walk_dir(RosieVaultStore *vs,
                               const RosieAuthzCtx *authz,
                               const char *scope,
                               const char *owner_sub,
                               const char *dir_path,
                               const char *rel_prefix,
                               uint32_t depth,
                               RosieVaultReconcileStats *st) {
    if (depth > 10u || !dir_path || !*dir_path) return;
#ifdef _WIN32
    char *pat = rosie_fs_join(dir_path, "*");
    if (!pat) return;
    WIN32_FIND_DATAA ffd;
    HANDLE h = FindFirstFileA(pat, &ffd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        const char *name = ffd.cFileName;
        if (!name[0] || name[0] == '.') continue;
        char *full = rosie_fs_join(dir_path, name);
        char *rel  = (rel_prefix && *rel_prefix) ? rosie_asprintf("%s/%s", rel_prefix, name) : rosie_strdup(name);
        if (full && rel) {
            bool is_dir = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
            bool is_rep = (ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u;
            if (is_dir && !is_rep) {
                reconcile_walk_dir(vs, authz, scope, owner_sub, full, rel, depth + 1u, st);
            } else if (!is_dir) {
                reconcile_adopt_file(vs, authz, scope, owner_sub, full, rel, st);
            }
        }
        free(full);
        free(rel);
    } while (FindNextFileA(h, &ffd));
    FindClose(h);
#else
    DIR *d = opendir(dir_path);
    if (!d) return;
    struct dirent *ent = NULL;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (!name[0] || name[0] == '.') continue;
        char *full = rosie_fs_join(dir_path, name);
        char *rel  = (rel_prefix && *rel_prefix) ? rosie_asprintf("%s/%s", rel_prefix, name) : rosie_strdup(name);
        if (full && rel) {
            struct stat lst;
            if (lstat(full, &lst) == 0) {
                if (S_ISDIR(lst.st_mode)) {
                    reconcile_walk_dir(vs, authz, scope, owner_sub, full, rel, depth + 1u, st);
                } else {
                    reconcile_adopt_file(vs, authz, scope, owner_sub, full, rel, st);
                }
            }
        }
        free(full);
        free(rel);
    }
    closedir(d);
#endif
}

bool rosie_vault_reconcile(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           RosieVaultReconcileStats *stats_out) {
    if (!vs || !vs->opened || !authz) return false;
    RosieVaultReconcileStats st;
    memset(&st, 0, sizeof(st));

    st.leases_reclaimed = rosie_vault_reclaim_expired_leases(vs, 0);

    const char *owner_sub = resolve_owner_subdir(authz, "private");
    char *priv_dir = rosie_fs_join3(vs->data_dir, "files", owner_sub);
    char *shr_dir  = rosie_fs_join3(vs->data_dir, "files", "everyone");
    if (priv_dir) {
        reconcile_walk_dir(vs, authz, "private", owner_sub, priv_dir, "", 0u, &st);
        free(priv_dir);
    }
    if (shr_dir) {
        reconcile_walk_dir(vs, authz, "shared", "everyone", shr_dir, "", 0u, &st);
        free(shr_dir);
    }

    /* Check active DB records whose backing disk files vanished & clean expired staging uploads. */
    int64_t now = rosie_time_wall_secs();
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT file_id, scope, owner_id, rel_path, is_encrypted FROM vault_files WHERE deleted_at = 0;",
            -1, &q, NULL) == SQLITE_OK) {
        while (sqlite3_step(q) == SQLITE_ROW) {
            const char *fid = (const char *)sqlite3_column_text(q, 0);
            const char *sc  = (const char *)sqlite3_column_text(q, 1);
            const char *own = (const char *)sqlite3_column_text(q, 2);
            const char *rp  = (const char *)sqlite3_column_text(q, 3);
            bool enc        = (sqlite3_column_int(q, 4) != 0);
            char *full = vault_full_disk_path(vs, sc, own, rp, enc);
            bool exists = full && rosie_fs_exists(full);
            free(full);
            if (!exists && fid) {
                st.missing++;
                sqlite3_stmt *u = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_files SET index_state = -1, index_error = 'Backing file missing on disk'"
                        " WHERE file_id = ?;",
                        -1, &u, NULL) == SQLITE_OK) {
                    sqlite3_bind_text(u, 1, fid, -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(u);
                    sqlite3_finalize(u);
                }
            }
        }
        sqlite3_finalize(q);
    }

    sqlite3_stmt *qs = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT upload_id, stage_path FROM vault_uploads WHERE state = 'OPEN' AND updated_s < ?;",
            -1, &qs, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(qs, 1, now - ROSIE_VAULT_STAGE_TTL_SECS);
        while (sqlite3_step(qs) == SQLITE_ROW) {
            const char *uid = (const char *)sqlite3_column_text(qs, 0);
            const char *sp  = (const char *)sqlite3_column_text(qs, 1);
            if (sp && *sp) (void)rosie_fs_unlink(sp);
            if (uid) {
                sqlite3_stmt *ab = NULL;
                if (sqlite3_prepare_v2(vs_db(vs)->handle,
                        "UPDATE vault_uploads SET state = 'ABORTED', updated_s = ? WHERE upload_id = ?;",
                        -1, &ab, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(ab, 1, now);
                    sqlite3_bind_text(ab, 2, uid, -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(ab);
                    sqlite3_finalize(ab);
                }
                st.stale_stages_cleaned++;
            }
        }
        sqlite3_finalize(qs);
    }
    rosie_db_unlock(vs_db(vs));

    if (stats_out) *stats_out = st;
    return true;
}

/* ---------- 6. Deterministic FTS5 + Optional RRF Hybrid Search ---------- */

static char *build_fts5_query(const char *raw_query) {
    char *folded = fold_utf8_text(raw_query);
    if (!folded) return NULL;
    RosieStr out;
    rosie_str_init(&out, strlen(folded) + 32u);
    const char *p = folded;
    size_t n_terms = 0u;
    while (*p && n_terms < 12u) {
        while (*p && !(isalnum((unsigned char)*p) || ((unsigned char)*p >= 0x80u))) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && (isalnum((unsigned char)*p) || ((unsigned char)*p >= 0x80u))) p++;
        size_t tlen = (size_t)(p - s);
        if (tlen >= 2u) {
            if (n_terms > 0u) (void)rosie_str_append(&out, " OR ");
            (void)rosie_str_append_char(&out, '"');
            (void)rosie_str_append_len(&out, s, tlen);
            (void)rosie_str_append(&out, "\"*");
            n_terms++;
        }
    }
    free(folded);
    if (n_terms == 0u) {
        rosie_str_clear(&out);
        return NULL;
    }
    return rosie_str_take(&out);
}

static float cosine_clamped(const float *a, const float *b, uint32_t dim) {
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (uint32_t i = 0u; i < dim; i++) {
        dot += (double)a[i] * (double)b[i];
        na  += (double)a[i] * (double)a[i];
        nb  += (double)b[i] * (double)b[i];
    }
    if (na <= 1e-12 || nb <= 1e-12) return 0.0f;
    float c = (float)(dot / (sqrt(na) * sqrt(nb)));
    return c < 0.0f ? 0.0f : (c > 1.0f ? 1.0f : c);
}

typedef struct {
    RosieVaultSearchHit hit;
    int                 fts_rank;
    int                 vec_rank;
    float               vec_sim;
    char               *raw_text;
} SearchCand;

static int cmp_cand_vec_desc(const void *a, const void *b) {
    const SearchCand *ca = (const SearchCand *)a;
    const SearchCand *cb = (const SearchCand *)b;
    if (cb->vec_sim > ca->vec_sim) return 1;
    if (cb->vec_sim < ca->vec_sim) return -1;
    return 0;
}

static int cmp_cand_final_desc(const void *a, const void *b) {
    const SearchCand *ca = (const SearchCand *)a;
    const SearchCand *cb = (const SearchCand *)b;
    if (cb->hit.score > ca->hit.score) return 1;
    if (cb->hit.score < ca->hit.score) return -1;
    return strcmp(ca->hit.file_id, cb->hit.file_id);
}

size_t rosie_vault_search(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const RosieEmbedder *embedder_opt,
                          const char *query,
                          const char *scope_opt,
                          const char *linked_meeting_id_opt,
                          RosieVaultSearchHit *hits_out,
                          size_t max_hits) {
    if (!vs || !vs->opened || !authz || !query || !*query || !hits_out || max_hits == 0u) {
        return 0u;
    }
    if (authz->role == ROSIE_ROLE_SANDBOX || authz->role == ROSIE_ROLE_CONTACT) return 0u;

    const RosieEmbedder *eff_emb = embedder_opt ? embedder_opt
                                 : (vs->has_embedder ? &vs->embedder : NULL);
    char *fts_q = build_fts5_query(query);
    if (!fts_q && !eff_emb) return 0u;

    bool filter_scope = (scope_opt && *scope_opt && !rosie_str_ieq(scope_opt, "all"));
    bool filter_mtg   = (linked_meeting_id_opt && *linked_meeting_id_opt);

    const char *sql =
        "SELECT f.file_id, f.scope, f.owner_id, f.rel_path, f.title, f.is_encrypted,"
        " c.section_id, c.chunk_idx, c.breadcrumb, c.raw_text, bm25(vault_chunks_fts), c.chunk_id"
        " FROM vault_chunks_fts"
        " JOIN vault_chunks c ON c.chunk_id = vault_chunks_fts.rowid"
        " JOIN vault_files  f ON f.file_id = c.file_id"
        " WHERE vault_chunks_fts MATCH ?1"
        "   AND f.deleted_at = 0"
        "   AND (?2 = 0 OR f.scope = ?3)"
        "   AND (?4 = 0 OR EXISTS("
        "        SELECT 1 FROM entity_links l"
        "        WHERE l.src_kind = 'meeting' AND l.src_id = ?5"
        "          AND l.dst_kind = 'file' AND l.dst_id = f.file_id))"
        " ORDER BY bm25(vault_chunks_fts) ASC LIMIT 48;";

    SearchCand cands[96];
    int64_t    cand_cids[96];
    memset(cands, 0, sizeof(cands));
    memset(cand_cids, 0, sizeof(cand_cids));
    size_t nc = 0u;

    rosie_db_lock(vs_db(vs));
    if (fts_q) {
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle, sql, -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, fts_q, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(q, 2, filter_scope ? 1 : 0);
            sqlite3_bind_text(q, 3, filter_scope ? canonical_scope(scope_opt) : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(q, 4, filter_mtg ? 1 : 0);
            sqlite3_bind_text(q, 5, filter_mtg ? linked_meeting_id_opt : "", -1, SQLITE_TRANSIENT);

            while (nc < 48u && sqlite3_step(q) == SQLITE_ROW) {
                RosieVaultFileRecord auth_rec;
                memset(&auth_rec, 0, sizeof(auth_rec));
                rosie_strlcpy(auth_rec.file_id,  (const char *)sqlite3_column_text(q, 0), sizeof(auth_rec.file_id));
                rosie_strlcpy(auth_rec.scope,    (const char *)sqlite3_column_text(q, 1), sizeof(auth_rec.scope));
                rosie_strlcpy(auth_rec.owner_id, (const char *)sqlite3_column_text(q, 2), sizeof(auth_rec.owner_id));
                rosie_strlcpy(auth_rec.rel_path, (const char *)sqlite3_column_text(q, 3), sizeof(auth_rec.rel_path));
                auth_rec.is_encrypted = (sqlite3_column_int(q, 5) != 0);
                if (!authz_can_view_record(vs, authz, &auth_rec)) continue;

                SearchCand *cd = &cands[nc];
                cand_cids[nc]  = sqlite3_column_int64(q, 11);
                rosie_strlcpy(cd->hit.file_id,    auth_rec.file_id, sizeof(cd->hit.file_id));
                rosie_strlcpy(cd->hit.rel_path,   auth_rec.rel_path, sizeof(cd->hit.rel_path));
                rosie_strlcpy(cd->hit.title,      (const char *)sqlite3_column_text(q, 4), sizeof(cd->hit.title));
                cd->hit.section_id = sqlite3_column_int64(q, 6);
                cd->hit.chunk_idx  = (uint32_t)sqlite3_column_int(q, 7);
                rosie_strlcpy(cd->hit.breadcrumb, (const char *)sqlite3_column_text(q, 8), sizeof(cd->hit.breadcrumb));
                const char *rt = (const char *)sqlite3_column_text(q, 9);
                cd->raw_text = rosie_strdup(rt ? rt : "");
                rosie_strlcpy(cd->hit.excerpt, rt ? rt : "", sizeof(cd->hit.excerpt));
                rosie_utf8_truncate_inplace(cd->hit.excerpt, sizeof(cd->hit.excerpt) - 1u);
                cd->hit.is_shared = (strcmp(auth_rec.scope, "shared") == 0);
                cd->fts_rank      = (int)(nc + 1u);
                cd->hit.score     = 1.0f / (60.0f + (float)cd->fts_rank);
                nc++;
            }
            sqlite3_finalize(q);
        }
    }
    rosie_db_unlock(vs_db(vs));
    free(fts_q);

    /* Channel B: Semantic Vector RRF (scans precomputed `vault_chunk_vecs` so even 0-FTS conceptual
     * / typo queries still retrieve relevant chunks with strict RBAC!) */
    if (eff_emb && eff_emb->embed && eff_emb->dim > 0u && eff_emb->dim <= ROSIE_EMBED_MAX_DIM) {
        float *qv = (float *)calloc(eff_emb->dim, sizeof(float));
        if (qv && eff_emb->embed(eff_emb->ctx, query, qv, eff_emb->dim)) {
            (void)rosie_vec_l2_normalize_f32(qv, eff_emb->dim);
            size_t vec_hits = 0u;

            const char *vsql =
                "SELECT f.file_id, f.scope, f.owner_id, f.rel_path, f.title, f.is_encrypted,"
                " c.section_id, c.chunk_idx, c.breadcrumb, c.raw_text, c.chunk_id, v.vec"
                " FROM vault_chunk_vecs v"
                " JOIN vault_chunks c ON c.chunk_id = v.chunk_id"
                " JOIN vault_files  f ON f.file_id = c.file_id"
                " WHERE v.dim = ?1 AND f.deleted_at = 0"
                "   AND (?2 = 0 OR f.scope = ?3)"
                "   AND (?4 = 0 OR EXISTS("
                "        SELECT 1 FROM entity_links l"
                "        WHERE l.src_kind = 'meeting' AND l.src_id = ?5"
                "          AND l.dst_kind = 'file' AND l.dst_id = f.file_id));";

            rosie_db_lock(vs_db(vs));
            sqlite3_stmt *vq = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle, vsql, -1, &vq, NULL) == SQLITE_OK) {
                sqlite3_bind_int(vq, 1, (int)eff_emb->dim);
                sqlite3_bind_int(vq, 2, filter_scope ? 1 : 0);
                sqlite3_bind_text(vq, 3, filter_scope ? canonical_scope(scope_opt) : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(vq, 4, filter_mtg ? 1 : 0);
                sqlite3_bind_text(vq, 5, filter_mtg ? linked_meeting_id_opt : "", -1, SQLITE_TRANSIENT);

                while (sqlite3_step(vq) == SQLITE_ROW) {
                    const void *vb = sqlite3_column_blob(vq, 11);
                    int vbytes     = sqlite3_column_bytes(vq, 11);
                    if (!vb || (size_t)vbytes < (size_t)eff_emb->dim * sizeof(float)) continue;

                    RosieVaultFileRecord auth_rec;
                    memset(&auth_rec, 0, sizeof(auth_rec));
                    rosie_strlcpy(auth_rec.file_id,  (const char *)sqlite3_column_text(vq, 0), sizeof(auth_rec.file_id));
                    rosie_strlcpy(auth_rec.scope,    (const char *)sqlite3_column_text(vq, 1), sizeof(auth_rec.scope));
                    rosie_strlcpy(auth_rec.owner_id, (const char *)sqlite3_column_text(vq, 2), sizeof(auth_rec.owner_id));
                    rosie_strlcpy(auth_rec.rel_path, (const char *)sqlite3_column_text(vq, 3), sizeof(auth_rec.rel_path));
                    auth_rec.is_encrypted = (sqlite3_column_int(vq, 5) != 0);
                    if (!authz_can_view_record(vs, authz, &auth_rec)) continue;

                    float sim = rosie_vec_cosine_f32(qv, (const float *)vb, eff_emb->dim);
                    if (sim < 0.12f) continue;
                    vec_hits++;

                    int64_t cid = sqlite3_column_int64(vq, 10);
                    size_t existing = (size_t)-1;
                    for (size_t k = 0u; k < nc; k++) {
                        if (cand_cids[k] == cid) { existing = k; break; }
                    }
                    if (existing != (size_t)-1) {
                        cands[existing].vec_sim = sim;
                    } else if (nc < 96u) {
                        SearchCand *cd = &cands[nc];
                        cand_cids[nc]  = cid;
                        rosie_strlcpy(cd->hit.file_id,    auth_rec.file_id, sizeof(cd->hit.file_id));
                        rosie_strlcpy(cd->hit.rel_path,   auth_rec.rel_path, sizeof(cd->hit.rel_path));
                        rosie_strlcpy(cd->hit.title,      (const char *)sqlite3_column_text(vq, 4), sizeof(cd->hit.title));
                        cd->hit.section_id = sqlite3_column_int64(vq, 6);
                        cd->hit.chunk_idx  = (uint32_t)sqlite3_column_int(vq, 7);
                        rosie_strlcpy(cd->hit.breadcrumb, (const char *)sqlite3_column_text(vq, 8), sizeof(cd->hit.breadcrumb));
                        const char *rt = (const char *)sqlite3_column_text(vq, 9);
                        cd->raw_text = rosie_strdup(rt ? rt : "");
                        rosie_strlcpy(cd->hit.excerpt, rt ? rt : "", sizeof(cd->hit.excerpt));
                        rosie_utf8_truncate_inplace(cd->hit.excerpt, sizeof(cd->hit.excerpt) - 1u);
                        cd->hit.is_shared = (strcmp(auth_rec.scope, "shared") == 0);
                        cd->fts_rank      = 0;
                        cd->vec_sim       = sim;
                        nc++;
                    }
                }
                sqlite3_finalize(vq);
            }
            rosie_db_unlock(vs_db(vs));

            /* Fallback: if no precomputed vectors matched (e.g. ad-hoc embedder override), score FTS cands online */
            if (vec_hits == 0u && nc > 1u) {
                float *cv = (float *)calloc(eff_emb->dim, sizeof(float));
                if (cv) {
                    for (size_t i = 0u; i < nc; i++) {
                        if (eff_emb->embed(eff_emb->ctx, cands[i].raw_text, cv, eff_emb->dim)) {
                            cands[i].vec_sim = cosine_clamped(qv, cv, eff_emb->dim);
                            vec_hits++;
                        }
                    }
                    free(cv);
                }
            }

            if (vec_hits > 0u && nc > 0u) {
                qsort(cands, nc, sizeof(SearchCand), cmp_cand_vec_desc);
                for (size_t i = 0u; i < nc; i++) {
                    cands[i].vec_rank = (cands[i].vec_sim > 0.0f) ? (int)(i + 1u) : 0;
                    float fts_s = (cands[i].fts_rank > 0) ? (1.0f / (60.0f + (float)cands[i].fts_rank)) : 0.0f;
                    float vec_s = (cands[i].vec_rank > 0) ? (1.0f / (60.0f + (float)cands[i].vec_rank)) : 0.0f;
                    cands[i].hit.score = fts_s + vec_s;
                }
                qsort(cands, nc, sizeof(SearchCand), cmp_cand_final_desc);
            }
        }
        free(qv);
    }

    size_t out_n = nc < max_hits ? nc : max_hits;
    for (size_t i = 0u; i < out_n; i++) {
        hits_out[i] = cands[i].hit;
    }
    for (size_t i = 0u; i < nc; i++) free(cands[i].raw_text);
    return out_n;
}

/* ---------- 7. Universal Cross-Entity Links (File <-> Meeting <-> Chat) ---------- */

bool rosie_vault_link(RosieVaultStore *vs,
                      const char *src_kind, const char *src_id,
                      const char *dst_kind, const char *dst_id,
                      const char *relation_opt) {
    if (!vs || !vs->opened || !src_kind || !*src_kind || !src_id || !*src_id ||
        !dst_kind || !*dst_kind || !dst_id || !*dst_id) {
        return false;
    }
    const char *rel = (relation_opt && *relation_opt) ? relation_opt : "references";
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "INSERT OR IGNORE INTO entity_links(src_kind, src_id, dst_kind, dst_id, relation, created_s)"
            " VALUES(?,?,?,?,?,?);",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, src_kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, src_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, dst_kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, dst_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 5, rel, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(st, 6, rosie_time_wall_secs());
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

bool rosie_vault_unlink(RosieVaultStore *vs,
                        const char *src_kind, const char *src_id,
                        const char *dst_kind, const char *dst_id) {
    if (!vs || !vs->opened || !src_kind || !src_id || !dst_kind || !dst_id) return false;
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "DELETE FROM entity_links WHERE src_kind = ? AND src_id = ? AND dst_kind = ? AND dst_id = ?;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, src_kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, src_id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 3, dst_kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 4, dst_id, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

size_t rosie_vault_list_linked_files(RosieVaultStore *vs,
                                     const RosieAuthzCtx *authz,
                                     const char *entity_kind,
                                     const char *entity_id,
                                     RosieVaultFileRecord *out,
                                     size_t max_out) {
    if (!vs || !vs->opened || !authz || !entity_kind || !entity_id || !out || max_out == 0u) {
        return 0u;
    }
    const char *sql =
        "SELECT f.file_id, f.scope, f.owner_id, f.rel_path, f.title, f.mime, f.size_bytes,"
        " f.sha256, f.mtime_us, f.is_encrypted, f.index_state, f.index_error,"
        " f.created_s, f.updated_s, f.deleted_at, f.rev,"
        " (SELECT COUNT(*) FROM vault_sections s WHERE s.file_id = f.file_id),"
        " (SELECT COUNT(*) FROM entity_links l2 WHERE l2.dst_kind = 'file' AND l2.dst_id = f.file_id)"
        " FROM vault_files f"
        " JOIN entity_links l ON l.dst_kind = 'file' AND l.dst_id = f.file_id"
        " WHERE l.src_kind = ? AND l.src_id = ? AND f.deleted_at = 0"
        " ORDER BY l.created_s DESC;";

    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    size_t count = 0u;
    if (sqlite3_prepare_v2(vs_db(vs)->handle, sql, -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, entity_kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, entity_id, -1, SQLITE_TRANSIENT);
        while (count < max_out && sqlite3_step(q) == SQLITE_ROW) {
            RosieVaultFileRecord rec;
            fill_file_record_row(q, &rec);
            if (authz_can_view_record(vs, authz, &rec)) {
                out[count++] = rec;
            }
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return count;
}

size_t rosie_vault_list_file_links(RosieVaultStore *vs,
                                   const char *file_id,
                                   RosieEntityLink *out,
                                   size_t max_out) {
    if (!vs || !vs->opened || !file_id || !*file_id || !out || max_out == 0u) return 0u;
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    size_t n = 0u;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT src_kind, src_id, dst_kind, dst_id, relation, created_s"
            " FROM entity_links WHERE dst_kind = 'file' AND dst_id = ? ORDER BY created_s DESC;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
        while (n < max_out && sqlite3_step(q) == SQLITE_ROW) {
            RosieEntityLink *l = &out[n++];
            memset(l, 0, sizeof(*l));
            rosie_strlcpy(l->src_kind, (const char *)sqlite3_column_text(q, 0), sizeof(l->src_kind));
            rosie_strlcpy(l->src_id,   (const char *)sqlite3_column_text(q, 1), sizeof(l->src_id));
            rosie_strlcpy(l->dst_kind, (const char *)sqlite3_column_text(q, 2), sizeof(l->dst_kind));
            rosie_strlcpy(l->dst_id,   (const char *)sqlite3_column_text(q, 3), sizeof(l->dst_id));
            rosie_strlcpy(l->relation, (const char *)sqlite3_column_text(q, 4), sizeof(l->relation));
            l->created_s = sqlite3_column_int64(q, 5);
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    return n;
}

size_t rosie_vault_format_meeting_context(RosieVaultStore *vs,
                                          const RosieAuthzCtx *authz,
                                          const char *meeting_id,
                                          char *out,
                                          size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!vs || !vs->opened || !authz || !meeting_id || !*meeting_id) return 0u;

    RosieVaultFileRecord files[8];
    size_t nf = rosie_vault_list_linked_files(vs, authz, "meeting", meeting_id, files, 8u);
    if (nf == 0u) return 0u;

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    (void)rosie_str_append(&sb, "LINKED_MEETING_FILES:\n");
    for (size_t i = 0u; i < nf && sb.len + 256u < out_cap; i++) {
        (void)rosie_str_append_fmt(&sb, "### [%s] (%s)\n", files[i].title, files[i].rel_path);
        char *md = NULL;
        RosieVaultSectionMeta *secs = NULL;
        size_t n_secs = 0u;
        if (rosie_vault_read_text(vs, authz, files[i].file_id, &md, &secs, &n_secs)) {
            if (n_secs > 1u) {
                (void)rosie_str_append(&sb, "Sections: ");
                for (size_t s = 0u; s < n_secs && s < 8u; s++) {
                    if (s > 0u) (void)rosie_str_append(&sb, " | ");
                    (void)rosie_str_append(&sb, secs[s].title);
                }
                (void)rosie_str_append_char(&sb, '\n');
            }
            if (md && md[0]) {
                char snippet[640];
                rosie_strlcpy(snippet, md, sizeof(snippet));
                rosie_utf8_truncate_inplace(snippet, sizeof(snippet) - 1u);
                (void)rosie_str_append_fmt(&sb, "%s\n\n", snippet);
            }
        }
        free(md);
        free(secs);
    }

    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    rosie_utf8_truncate_inplace(out, out_cap - 1u);
    rosie_str_clear(&sb);
    return strlen(out);
}

/* ---------- 8. Soft-Delete Trash & Restore ---------- */

bool rosie_vault_trash_file(RosieVaultStore *vs, const RosieAuthzCtx *authz, const char *file_id) {
    if (!vs || !vs->opened || !authz || !file_id || !*file_id) return false;
    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec) || rec.deleted_at != 0) return false;

    char *src = vault_full_disk_path(vs, rec.scope, rec.owner_id, rec.rel_path, rec.is_encrypted);
    if (!src) return false;
    if (rosie_authz_check_path(authz, src, ROSIE_OP_WRITE, NULL, 0u, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        free(src);
        return false;
    }

    char *tname = rosie_asprintf("%s.trash", rec.file_id);
    char *dst   = tname ? rosie_fs_join3(vs->data_dir, ".rosie_trash", tname) : NULL;
    free(tname);
    if (!dst) {
        free(src);
        return false;
    }

    if (rosie_fs_exists(src) && !durable_atomic_move(src, dst)) {
        free(src);
        free(dst);
        return false;
    }
    free(src);

    int64_t now = rosie_time_wall_secs();
    rosie_db_lock(vs_db(vs));
    bool ok = rosie_db_begin_immediate(vs_db(vs));
    if (ok) {
        delete_file_fts_and_chunks_locked(vs_db(vs)->handle, file_id);
        sqlite3_stmt *u = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_files SET deleted_at = ?, trash_path = ?, updated_s = ?, rev = rev + 1"
                " WHERE file_id = ?;",
                -1, &u, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(u, 1, now);
            sqlite3_bind_text(u, 2, dst, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(u, 3, now);
            sqlite3_bind_text(u, 4, file_id, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(u) == SQLITE_DONE);
            sqlite3_finalize(u);
        } else {
            ok = false;
        }
        if (ok) ok = rosie_db_commit(vs_db(vs));
        if (!ok) rosie_db_rollback(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    free(dst);
    return ok;
}

bool rosie_vault_restore_file(RosieVaultStore *vs, const RosieAuthzCtx *authz, const char *file_id) {
    if (!vs || !vs->opened || !authz || !file_id || !*file_id) return false;
    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec) || rec.deleted_at == 0) return false;

    char trash_path[512] = {0};
    rosie_db_lock(vs_db(vs));
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(vs_db(vs)->handle,
            "SELECT trash_path FROM vault_files WHERE file_id = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, file_id, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            const char *tp = (const char *)sqlite3_column_text(q, 0);
            if (tp) rosie_strlcpy(trash_path, tp, sizeof(trash_path));
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(vs_db(vs));
    if (!trash_path[0] || !rosie_fs_exists(trash_path)) return false;

    char *dst = vault_full_disk_path(vs, rec.scope, rec.owner_id, rec.rel_path, rec.is_encrypted);
    if (!dst) return false;
    if (rosie_authz_check_path(authz, dst, ROSIE_OP_WRITE, NULL, 0u, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        free(dst);
        return false;
    }
    if (!durable_atomic_move(trash_path, dst)) {
        free(dst);
        return false;
    }
    free(dst);

    int64_t now = rosie_time_wall_secs();
    rosie_db_lock(vs_db(vs));
    bool ok = rosie_db_begin_immediate(vs_db(vs));
    if (ok) {
        sqlite3_stmt *u = NULL;
        if (sqlite3_prepare_v2(vs_db(vs)->handle,
                "UPDATE vault_files SET deleted_at = 0, trash_path = '', index_state = 0,"
                " index_error = '', updated_s = ?, rev = rev + 1 WHERE file_id = ?;",
                -1, &u, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(u, 1, now);
            sqlite3_bind_text(u, 2, file_id, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(u) == SQLITE_DONE);
            sqlite3_finalize(u);
        } else {
            ok = false;
        }
        if (ok) {
            sqlite3_stmt *jb = NULL;
            if (sqlite3_prepare_v2(vs_db(vs)->handle,
                    "INSERT INTO vault_outbox_jobs(job_type, file_id, state, attempts, max_attempts,"
                    " next_run_s, lease_until_s, last_error, created_s, updated_s)"
                    " VALUES('EXTRACT_AND_INDEX', ?, 'PENDING', 0, 3, ?, 0, '', ?, ?);",
                    -1, &jb, NULL) == SQLITE_OK) {
                sqlite3_bind_text(jb, 1, file_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(jb, 2, now);
                sqlite3_bind_int64(jb, 3, now);
                sqlite3_bind_int64(jb, 4, now);
                ok = (sqlite3_step(jb) == SQLITE_DONE);
                sqlite3_finalize(jb);
            } else {
                ok = false;
            }
        }
        if (ok) ok = rosie_db_commit(vs_db(vs));
        if (!ok) rosie_db_rollback(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    return ok;
}

uint32_t rosie_vault_purge_trashed(RosieVaultStore *vs,
                                   const RosieAuthzCtx *authz,
                                   const char *file_id_opt,
                                   int64_t retention_secs) {
    if (!vs || !vs->opened || !authz) return 0u;
    int64_t cutoff = rosie_time_wall_secs() - retention_secs;
    uint32_t purged = 0u;

    rosie_db_lock(vs_db(vs));
    if (rosie_db_begin_immediate(vs_db(vs))) {
        sqlite3_stmt *q = NULL;
        const char *sql = (file_id_opt && *file_id_opt)
            ? "SELECT file_id, trash_path FROM vault_files WHERE deleted_at > 0 AND file_id = ?;"
            : "SELECT file_id, trash_path FROM vault_files WHERE deleted_at > 0 AND deleted_at <= ?;";
        if (sqlite3_prepare_v2(vs_db(vs)->handle, sql, -1, &q, NULL) == SQLITE_OK) {
            if (file_id_opt && *file_id_opt) sqlite3_bind_text(q, 1, file_id_opt, -1, SQLITE_TRANSIENT);
            else sqlite3_bind_int64(q, 1, cutoff);

            while (sqlite3_step(q) == SQLITE_ROW) {
                const char *fid = (const char *)sqlite3_column_text(q, 0);
                const char *tp  = (const char *)sqlite3_column_text(q, 1);
                if (tp && *tp) (void)rosie_fs_unlink(tp);
                if (fid) {
                    sqlite3_stmt *dl = NULL;
                    if (sqlite3_prepare_v2(vs_db(vs)->handle,
                            "DELETE FROM entity_links WHERE dst_kind = 'file' AND dst_id = ?;",
                            -1, &dl, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(dl, 1, fid, -1, SQLITE_TRANSIENT);
                        (void)sqlite3_step(dl);
                        sqlite3_finalize(dl);
                    }
                    sqlite3_stmt *df = NULL;
                    if (sqlite3_prepare_v2(vs_db(vs)->handle,
                            "DELETE FROM vault_files WHERE file_id = ?;",
                            -1, &df, NULL) == SQLITE_OK) {
                        sqlite3_bind_text(df, 1, fid, -1, SQLITE_TRANSIENT);
                        if (sqlite3_step(df) == SQLITE_DONE) purged++;
                        sqlite3_finalize(df);
                    }
                }
            }
            sqlite3_finalize(q);
        }
        (void)rosie_db_commit(vs_db(vs));
    }
    rosie_db_unlock(vs_db(vs));
    return purged;
}

size_t rosie_vault_format_rag_context(RosieVaultStore *vs,
                                      const RosieAuthzCtx *authz,
                                      const RosieEmbedder *embedder_opt,
                                      const char *query,
                                      const char *scope_opt,
                                      const char *linked_meeting_id_opt,
                                      char *out,
                                      size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!vs || !vs->opened || !authz || !query || !*query) return 0u;

    RosieVaultSearchHit hits[5];
    size_t n = rosie_vault_search(vs, authz, embedder_opt, query, scope_opt,
                                  linked_meeting_id_opt, hits, 5u);
    if (n == 0u) return 0u;

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append(&sb, "PERSONAL_VAULT_EXCERPTS:\n");
    for (size_t i = 0u; i < n; i++) {
        if (hits[i].breadcrumb[0]) {
            rosie_str_append_fmt(&sb, "- [%s | %s] %s\n",
                                 hits[i].rel_path, hits[i].breadcrumb, hits[i].excerpt);
        } else {
            rosie_str_append_fmt(&sb, "- [%s] %s\n",
                                 hits[i].rel_path, hits[i].excerpt);
        }
    }
    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    size_t len = strlen(out);
    rosie_str_clear(&sb);
    return len;
}
