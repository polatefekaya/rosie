/* Pure C17 Persistent Scoped Chat Store & Cross-Chat Memory implementation.
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers beyond standard C17.
 */
#include "core/rosie_chat_store.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROSIE_MEM_MAX_ENTRIES   256u
#define ROSIE_MAX_QUERY_TERMS   32u
#define ROSIE_SEARCH_MAX_DOCS   4096u

/* ---------- 1. Identifier Safety & UTF-8 Turkish+English Folding ---------- */

static bool is_safe_id(const char *id) {
    if (!id || !*id) return false;
    size_t len = strlen(id);
    if (len == 0u || len >= 64u) return false;
    if (strcmp(id, ".") == 0 || strcmp(id, "..") == 0) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        bool ok = isalnum(c) || c == '-' || c == '_' || c == '.';
        if (!ok) return false;
        if (c == '.' && i + 1u < len && id[i + 1u] == '.') return false;
    }
    return true;
}

/* Private namespaces cannot collide with the reserved shared "everyone" namespace. */
static bool is_safe_private_id(const char *id) {
    if (!is_safe_id(id)) return false;
    if (rosie_str_ieq(id, "everyone")) return false;
    return true;
}

static bool is_safe_rel_key(const char *rel_key) {
    if (!rel_key || !*rel_key) return false;
    if (rel_key[0] == '/' || rel_key[0] == '\\') return false;
    if (strstr(rel_key, "..") != NULL) return false;
    return true;
}

/* Fold a Unicode codepoint to lowercase ASCII when it is a Turkish or Latin accented letter,
 * preserving other Unicode scripts lowercased for locale-independent matching. */
static uint32_t fold_codepoint(uint32_t cp) {
    if (cp == 0x0307u) return 0u; /* strip orphan combining dot above */
    cp = rosie_unichar_tolower(cp);
    switch (cp) {
    case 0x0131u: /* dotless ı */
    case 0x00ECu: case 0x00EDu: case 0x00EEu: case 0x00EFu:
        return 'i';
    case 0x015Fu: /* ş */
        return 's';
    case 0x011Fu: /* ğ */
        return 'g';
    case 0x00E7u: /* ç */
        return 'c';
    case 0x00F6u: /* ö */
    case 0x00F2u: case 0x00F3u: case 0x00F4u: case 0x00F5u: case 0x00F8u:
        return 'o';
    case 0x00FCu: /* ü */
    case 0x00F9u: case 0x00FAu: case 0x00FBu:
        return 'u';
    case 0x00E0u: case 0x00E1u: case 0x00E2u: case 0x00E3u: case 0x00E4u: case 0x00E5u:
        return 'a';
    case 0x00E8u: case 0x00E9u: case 0x00EAu: case 0x00EBu:
        return 'e';
    case 0x00F1u: /* ñ */
        return 'n';
    case 0x00FDu: case 0x00FFu:
        return 'y';
    default:
        return cp;
    }
}

/* Return newly allocated Turkish+English folded UTF-8 string (caller frees with `free()`). */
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

static bool folded_contains(const char *hay, const char *needle_folded) {
    if (!hay || !needle_folded || !*needle_folded) return false;
    char *hf = fold_utf8_alloc(hay);
    if (!hf) return false;
    bool hit = (strstr(hf, needle_folded) != NULL);
    free(hf);
    return hit;
}

/* UTF-8 safe copy into `dst[cap]` (never leaves truncated multi-byte sequence at tail). */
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
    /* Back up past any trailing UTF-8 continuation bytes (10xxxxxx). */
    while (n > 0u && (((unsigned char)dst[n - 1u]) & 0xC0u) == 0x80u) {
        n--;
    }
    /* If the byte before continuations is a multi-byte lead byte, check if full char fit. */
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

/* ---------- 2. Growable JSON String Extractor ---------- */

static char *json_get_str_alloc(const char *obj, const char *key) {
    const char *v = rosie_json_find_key_shallow(obj, key);
    if (!v || *v != '"') return NULL;
    const char *p = v + 1;
    RosieStr out;
    rosie_str_init(&out, 64u);
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            if (c == 'n')      rosie_str_append_char(&out, '\n');
            else if (c == 'r') rosie_str_append_char(&out, '\r');
            else if (c == 't') rosie_str_append_char(&out, '\t');
            else if (c == 'u' && p[0] && p[1] && p[2] && p[3]) {
                bool hex_ok = true;
                uint32_t cp = 0u;
                for (int i = 0; i < 4; i++) {
                    char h = p[i];
                    cp <<= 4;
                    if (h >= '0' && h <= '9')      cp |= (uint32_t)(h - '0');
                    else if (h >= 'a' && h <= 'f') cp |= (uint32_t)(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') cp |= (uint32_t)(h - 'A' + 10);
                    else { hex_ok = false; break; }
                }
                if (hex_ok) {
                    p += 4;
                    rosie_str_append_utf8(&out, cp);
                }
            } else {
                rosie_str_append_char(&out, c);
            }
        } else {
            rosie_str_append_char(&out, *p++);
        }
    }
    return rosie_str_take(&out);
}

/* ---------- 3. Default Atomic-File Backing Store (`RosieStoreOps`) ---------- */

typedef struct {
    char root_dir[512];
} FsStoreCtx;

static char *fs_resolve_path(const FsStoreCtx *fctx, const char *rel_key) {
    if (!fctx || !fctx->root_dir[0] || !is_safe_rel_key(rel_key)) return NULL;
    return rosie_fs_join(fctx->root_dir, rel_key);
}

static bool fs_read_blob(void *ctx, const char *rel_key, uint8_t **out_data, size_t *out_len) {
    if (out_data) *out_data = NULL;
    if (out_len)  *out_len  = 0u;
    const FsStoreCtx *fctx = (const FsStoreCtx *)ctx;
    char *full = fs_resolve_path(fctx, rel_key);
    if (!full) return false;

    size_t len = 0u;
    char *raw = rosie_fs_read_file(full, &len);
    free(full);
    if (!raw) return false;

    if (out_data) *out_data = (uint8_t *)raw;
    else          free(raw);
    if (out_len)  *out_len = len;
    return true;
}

static bool fs_write_blob(void *ctx, const char *rel_key, const uint8_t *data, size_t len) {
    const FsStoreCtx *fctx = (const FsStoreCtx *)ctx;
    char *full = fs_resolve_path(fctx, rel_key);
    if (!full) return false;

    char *dir = rosie_fs_dirname(full);
    if (dir) {
        (void)rosie_fs_mkdir_p(dir);
        free(dir);
    }

    const char *bytes = (data != NULL) ? (const char *)data : "";
    bool ok = rosie_fs_write_atomic(full, bytes, len);
    free(full);
    return ok;
}

static bool fs_delete_blob(void *ctx, const char *rel_key) {
    const FsStoreCtx *fctx = (const FsStoreCtx *)ctx;
    char *full = fs_resolve_path(fctx, rel_key);
    if (!full) return false;
    bool ok = !rosie_fs_exists(full) || rosie_fs_unlink(full);
    free(full);
    return ok;
}

static bool fs_exists(void *ctx, const char *rel_key) {
    const FsStoreCtx *fctx = (const FsStoreCtx *)ctx;
    char *full = fs_resolve_path(fctx, rel_key);
    if (!full) return false;
    bool ex = rosie_fs_exists(full);
    free(full);
    return ex;
}

static void fs_destroy(void *ctx) {
    free(ctx);
}

static const RosieStoreOps k_fs_store_ops = {
    .name        = "fs",
    .read_blob   = fs_read_blob,
    .write_blob  = fs_write_blob,
    .delete_blob = fs_delete_blob,
    .exists      = fs_exists,
    .destroy     = fs_destroy
};

const RosieStoreOps *rosie_store_fs_ops(void) {
    return &k_fs_store_ops;
}

/* ---------- 4. Store Lifecycle & Transparent AES-256-GCM Envelope I/O ---------- */

bool rosie_chat_store_init(RosieChatStore *st,
                           const char *root_dir,
                           const RosieStoreOps *ops_opt,
                           void *ops_ctx_opt) {
    if (!st) return false;
    memset(st, 0, sizeof(*st));

    if (root_dir && *root_dir) {
        rosie_strlcpy(st->root_dir, root_dir, sizeof(st->root_dir));
    }

    if (ops_opt) {
        if (!ops_opt->read_blob || !ops_opt->write_blob ||
            !ops_opt->delete_blob || !ops_opt->exists) {
            return false;
        }
        st->ops      = *ops_opt;
        st->ops_ctx  = ops_ctx_opt;
        st->owns_ctx = false;
    } else {
        if (!st->root_dir[0]) return false;
        FsStoreCtx *fctx = (FsStoreCtx *)calloc(1u, sizeof(*fctx));
        if (!fctx) return false;
        rosie_strlcpy(fctx->root_dir, st->root_dir, sizeof(fctx->root_dir));
        st->ops      = k_fs_store_ops;
        st->ops_ctx  = fctx;
        st->owns_ctx = true;
    }

    rosie_mutex_init(&st->mu);
    st->mu_inited = true;
    return true;
}

void rosie_chat_store_set_enc_key(RosieChatStore *st,
                                  const uint8_t enc_key_opt[ROSIE_AES256_KEY_BYTES]) {
    if (!st) return;
    if (st->mu_inited) rosie_mutex_lock(&st->mu);
    if (enc_key_opt) {
        memcpy(st->enc_key, enc_key_opt, ROSIE_AES256_KEY_BYTES);
        st->has_enc_key = true;
    } else {
        rosie_secure_zero(st->enc_key, sizeof(st->enc_key));
        st->has_enc_key = false;
    }
    if (st->mu_inited) rosie_mutex_unlock(&st->mu);
}

void rosie_chat_store_clear(RosieChatStore *st) {
    if (!st) return;
    rosie_secure_zero(st->enc_key, sizeof(st->enc_key));
    if (st->owns_ctx && st->ops.destroy && st->ops_ctx) {
        st->ops.destroy(st->ops_ctx);
    }
    if (st->mu_inited) {
        rosie_mutex_destroy(&st->mu);
    }
    memset(st, 0, sizeof(*st));
}

/* Tri-state read result so encrypted stores NEVER silently downgrade or overwrite on read error. */
typedef enum {
    STORE_READ_OK = 0,
    STORE_READ_NOT_FOUND,
    STORE_READ_ERR
} StoreReadStatus;

/* Read a text blob via `RosieStoreOps`, transparently opening `RSE1` AES-256-GCM envelopes
 * authenticated with `rel_key` as AAD. Fail-closed if encrypted blob cannot be authenticated
 * or if an existing blob is truncated/unencrypted while encryption is enabled. */
static StoreReadStatus store_read_text(RosieChatStore *st,
                                       const char *rel_key,
                                       char **out_text,
                                       size_t *out_len) {
    if (out_text) *out_text = NULL;
    if (out_len)  *out_len  = 0u;
    if (!st || !st->ops.read_blob || !is_safe_rel_key(rel_key)) return STORE_READ_ERR;

    uint8_t *raw = NULL;
    size_t raw_len = 0u;
    if (!st->ops.read_blob(st->ops_ctx, rel_key, &raw, &raw_len)) {
        if (st->ops.exists && !st->ops.exists(st->ops_ctx, rel_key)) {
            return STORE_READ_NOT_FOUND;
        }
        return STORE_READ_ERR;
    }

    bool has_rse1_magic = (raw != NULL && raw_len >= 4u && memcmp(raw, "RSE1", 4u) == 0);
    bool is_rse1 = (raw != NULL &&
                    raw_len >= ROSIE_ENV_OVERHEAD_BYTES &&
                    memcmp(raw, "RSE1", 4u) == 0);

    if (st->has_enc_key) {
        /* Fail closed: never downgrade truncated or non-RSE1 files to plaintext when key is set. */
        if (!is_rse1) {
            if (raw && raw_len > 0u) rosie_secure_zero(raw, raw_len);
            free(raw);
            return STORE_READ_ERR;
        }
        uint8_t *pt = NULL;
        size_t pt_len = 0u;
        bool ok = rosie_pqc_open_envelope(st->enc_key,
                                          (const uint8_t *)rel_key, strlen(rel_key),
                                          raw, raw_len, &pt, &pt_len);
        rosie_secure_zero(raw, raw_len);
        free(raw);
        if (!ok) {
            if (pt && pt_len > 0u) rosie_secure_zero(pt, pt_len);
            free(pt);
            return STORE_READ_ERR;
        }

        char *txt = (char *)malloc(pt_len + 1u);
        if (!txt) {
            if (pt && pt_len > 0u) rosie_secure_zero(pt, pt_len);
            free(pt);
            return STORE_READ_ERR;
        }
        if (pt_len > 0u && pt) memcpy(txt, pt, pt_len);
        txt[pt_len] = '\0';
        if (pt && pt_len > 0u) rosie_secure_zero(pt, pt_len);
        free(pt);
        if (out_text) *out_text = txt;
        else {
            if (pt_len > 0u) rosie_secure_zero(txt, pt_len);
            free(txt);
        }
        if (out_len) *out_len = pt_len;
        return STORE_READ_OK;
    }

    /* No encryption key configured: refuse to expose RSE1 ciphertext (complete or truncated). */
    if (has_rse1_magic) {
        if (raw && raw_len > 0u) rosie_secure_zero(raw, raw_len);
        free(raw);
        return STORE_READ_ERR;
    }

    char *txt = (char *)malloc(raw_len + 1u);
    if (!txt) {
        if (raw && raw_len > 0u) rosie_secure_zero(raw, raw_len);
        free(raw);
        return STORE_READ_ERR;
    }
    if (raw_len > 0u && raw) memcpy(txt, raw, raw_len);
    txt[raw_len] = '\0';
    if (raw && raw_len > 0u) rosie_secure_zero(raw, raw_len);
    free(raw);
    if (out_text) *out_text = txt;
    else {
        if (raw_len > 0u) rosie_secure_zero(txt, raw_len);
        free(txt);
    }
    if (out_len) *out_len = raw_len;
    return STORE_READ_OK;
}

/* Write a text blob via `RosieStoreOps`, sealing into an `RSE1` AES-256-GCM envelope
 * (with `rel_key` as AAD) whenever `st->has_enc_key` is enabled. */
static bool store_write_text(RosieChatStore *st,
                             const char *rel_key,
                             const char *data,
                             size_t len) {
    if (!st || !st->ops.write_blob || !is_safe_rel_key(rel_key)) return false;
    const uint8_t *pt = (data != NULL) ? (const uint8_t *)data : (const uint8_t *)"";

    if (st->has_enc_key) {
        uint8_t *env = NULL;
        size_t env_len = 0u;
        if (!rosie_pqc_seal_envelope(st->enc_key,
                                     (const uint8_t *)rel_key, strlen(rel_key),
                                     pt, len, &env, &env_len)) {
            return false;
        }
        bool ok = st->ops.write_blob(st->ops_ctx, rel_key, env, env_len);
        free(env);
        return ok;
    }

    return st->ops.write_blob(st->ops_ctx, rel_key, pt, len);
}

/* ---------- 5. Scoped Per-Identity Memory ---------- */

typedef struct {
    char    key[96];
    char    value[384];
    int64_t ts;
} MemEntry;

static bool mem_build_rel_key(const RosieAuthzCtx *authz,
                              RosieScope scope,
                              char out[128]) {
    if (!authz || !out) return false;
    if (scope == ROSIE_SCOPE_EVERYONE) {
        rosie_strlcpy(out, "memory/everyone.jsonl", 128u);
        return true;
    }
    if (!is_safe_private_id(authz->identity_id)) return false;
    int n = snprintf(out, 128u, "memory/%s.jsonl", authz->identity_id);
    return n > 0 && (size_t)n < 128u;
}

static size_t mem_parse_jsonl(const char *raw, MemEntry *entries, size_t max_entries) {
    if (!raw || !entries || max_entries == 0u) return 0u;
    size_t count = 0u;
    const char *p = raw;
    while (*p && count < max_entries) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 2u) {
            char *line = rosie_strndup(p, len);
            if (line) {
                MemEntry e;
                memset(&e, 0, sizeof(e));
                if (rosie_json_get_str(line, "k", e.key, sizeof(e.key)) &&
                    rosie_json_get_str(line, "v", e.value, sizeof(e.value)) &&
                    e.key[0] != '\0' && e.value[0] != '\0') {
                    (void)rosie_json_get_int(line, "ts", &e.ts);
                    entries[count++] = e;
                }
                free(line);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return count;
}

static bool mem_write_jsonl(RosieChatStore *st,
                            const char *rel_key,
                            RosieScope scope,
                            const MemEntry *entries,
                            size_t count) {
    const char *scope_str = (scope == ROSIE_SCOPE_EVERYONE) ? "everyone" : "private";
    RosieStr out;
    rosie_str_init(&out, count * 96u + 64u);
    bool ok = true;
    for (size_t i = 0u; i < count && ok; i++) {
        ok = rosie_str_append(&out, "{\"k\":\"") &&
             rosie_json_append_escaped(&out, entries[i].key) &&
             rosie_str_append(&out, "\",\"v\":\"") &&
             rosie_json_append_escaped(&out, entries[i].value) &&
             rosie_str_append_fmt(&out, "\",\"scope\":\"%s\",\"ts\":%lld}\n",
                                  scope_str, (long long)entries[i].ts);
    }
    bool wrote = ok && store_write_text(st, rel_key, out.data ? out.data : "", out.len);
    if (out.data && out.len > 0u) rosie_secure_zero(out.data, out.len);
    rosie_str_clear(&out);
    return wrote;
}

bool rosie_chat_store_mem_remember(RosieChatStore *st,
                                   const RosieAuthzCtx *authz,
                                   RosieScope scope,
                                   const char *key,
                                   const char *value) {
    if (!st || !authz || !key || !value) return false;

    uint32_t cap = (scope == ROSIE_SCOPE_EVERYONE)
        ? ROSIE_CAP_MEMORY_EVERYONE
        : ROSIE_CAP_MEMORY_PRIVATE;
    if (rosie_authz_check_cap(authz, cap, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }

    char rel_key[128];
    if (!mem_build_rel_key(authz, scope, rel_key)) return false;

    char clean_k[96];
    char clean_v[384];
    utf8_safe_strlcpy(clean_k, key, sizeof(clean_k));
    utf8_safe_strlcpy(clean_v, value, sizeof(clean_v));
    rosie_str_trim_inplace(clean_k);
    rosie_str_trim_inplace(clean_v);
    if (!clean_k[0] || !clean_v[0]) return false;

    /* Incognito sessions suppress all disk/store persistence. */
    if (authz->incognito) return true;

    rosie_mutex_lock(&st->mu);

    MemEntry *entries = (MemEntry *)calloc(ROSIE_MEM_MAX_ENTRIES, sizeof(MemEntry));
    if (!entries) {
        rosie_mutex_unlock(&st->mu);
        return false;
    }

    size_t count = 0u;
    char *raw = NULL;
    StoreReadStatus rstat = store_read_text(st, rel_key, &raw, NULL);
    if (rstat == STORE_READ_ERR) {
        free(entries);
        rosie_mutex_unlock(&st->mu);
        return false;
    }
    if (rstat == STORE_READ_OK && raw) {
        count = mem_parse_jsonl(raw, entries, ROSIE_MEM_MAX_ENTRIES);
        rosie_secure_zero(raw, strlen(raw));
        free(raw);
    }

    char *fk_new = fold_utf8_alloc(clean_k);
    int64_t now_s = rosie_time_wall_secs();
    bool updated = false;
    for (size_t i = 0u; i < count; i++) {
        char *fk_cur = fold_utf8_alloc(entries[i].key);
        bool same = (fk_new && fk_cur && strcmp(fk_new, fk_cur) == 0);
        free(fk_cur);
        if (same) {
            rosie_strlcpy(entries[i].key, clean_k, sizeof(entries[i].key));
            rosie_strlcpy(entries[i].value, clean_v, sizeof(entries[i].value));
            entries[i].ts = now_s;
            updated = true;
            break;
        }
    }
    free(fk_new);

    if (!updated) {
        if (count >= ROSIE_MEM_MAX_ENTRIES) {
            memmove(&entries[0], &entries[1], (ROSIE_MEM_MAX_ENTRIES - 1u) * sizeof(MemEntry));
            count = ROSIE_MEM_MAX_ENTRIES - 1u;
        }
        memset(&entries[count], 0, sizeof(entries[count]));
        rosie_strlcpy(entries[count].key, clean_k, sizeof(entries[count].key));
        rosie_strlcpy(entries[count].value, clean_v, sizeof(entries[count].value));
        entries[count].ts = now_s;
        count++;
    }

    bool ok = mem_write_jsonl(st, rel_key, scope, entries, count);
    free(entries);
    rosie_mutex_unlock(&st->mu);
    return ok;
}

size_t rosie_chat_store_mem_forget(RosieChatStore *st,
                                   const RosieAuthzCtx *authz,
                                   RosieScope scope,
                                   const char *query) {
    if (!st || !authz || !query || !*query) return 0u;

    uint32_t cap = (scope == ROSIE_SCOPE_EVERYONE)
        ? ROSIE_CAP_MEMORY_EVERYONE
        : ROSIE_CAP_MEMORY_PRIVATE;
    if (rosie_authz_check_cap(authz, cap, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return 0u;
    }
    if (authz->incognito) return 0u;

    char rel_key[128];
    if (!mem_build_rel_key(authz, scope, rel_key)) return 0u;

    char qbuf[128];
    utf8_safe_strlcpy(qbuf, query, sizeof(qbuf));
    rosie_str_trim_inplace(qbuf);
    if (!qbuf[0]) return 0u;

    char *qf = fold_utf8_alloc(qbuf);
    if (!qf || !*qf) {
        free(qf);
        return 0u;
    }

    rosie_mutex_lock(&st->mu);
    char *raw = NULL;
    if (store_read_text(st, rel_key, &raw, NULL) != STORE_READ_OK || !raw) {
        rosie_mutex_unlock(&st->mu);
        free(qf);
        return 0u;
    }

    MemEntry *entries = (MemEntry *)calloc(ROSIE_MEM_MAX_ENTRIES, sizeof(MemEntry));
    if (!entries) {
        rosie_secure_zero(raw, strlen(raw));
        free(raw);
        rosie_mutex_unlock(&st->mu);
        free(qf);
        return 0u;
    }

    size_t count = mem_parse_jsonl(raw, entries, ROSIE_MEM_MAX_ENTRIES);
    rosie_secure_zero(raw, strlen(raw));
    free(raw);

    size_t removed = 0u;
    size_t dst = 0u;
    for (size_t i = 0u; i < count; i++) {
        if (folded_contains(entries[i].key, qf) || folded_contains(entries[i].value, qf)) {
            removed++;
            continue;
        }
        if (dst != i) entries[dst] = entries[i];
        dst++;
    }

    if (removed > 0u) {
        (void)mem_write_jsonl(st, rel_key, scope, entries, dst);
    }

    free(entries);
    rosie_mutex_unlock(&st->mu);
    free(qf);
    return removed;
}

static void append_mem_section(RosieStr *buf,
                               const char *header,
                               const MemEntry *entries,
                               size_t count,
                               size_t max_bytes) {
    if (!buf || !header || !entries || count == 0u) return;
    size_t hlen = strlen(header);
    if (buf->len + hlen + 2u >= max_bytes) return;
    rosie_str_append(buf, header);
    for (size_t i = 0u; i < count; i++) {
        char line[512];
        int n = snprintf(line, sizeof(line), "  - %s: %s\n", entries[i].key, entries[i].value);
        if (n <= 0) continue;
        size_t need = (size_t)n;
        if (need >= sizeof(line)) need = sizeof(line) - 1u;
        if (buf->len + need >= max_bytes) break;
        rosie_str_append_len(buf, line, need);
    }
}

size_t rosie_chat_store_mem_format_prompt(RosieChatStore *st,
                                          const RosieAuthzCtx *authz,
                                          char *out,
                                          size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!st || !authz) return 0u;

    bool allow_priv = (rosie_authz_check_cap(authz, ROSIE_CAP_MEMORY_PRIVATE,
                                             false, NULL, 0u) == ROSIE_AUTHZ_ALLOW) &&
                      is_safe_private_id(authz->identity_id);
    bool allow_all  = (rosie_authz_check_cap(authz, ROSIE_CAP_MEMORY_EVERYONE,
                                             false, NULL, 0u) == ROSIE_AUTHZ_ALLOW);
    if (!allow_priv && !allow_all) return 0u;

    MemEntry *entries = (MemEntry *)calloc(ROSIE_MEM_MAX_ENTRIES, sizeof(MemEntry));
    if (!entries) return 0u;

    RosieStr buf;
    rosie_str_init(&buf, out_cap < 1024u ? out_cap : 1024u);

    rosie_mutex_lock(&st->mu);

    if (allow_priv) {
        char rel_key[128];
        if (mem_build_rel_key(authz, ROSIE_SCOPE_PRIVATE, rel_key)) {
            char *raw = NULL;
            if (store_read_text(st, rel_key, &raw, NULL) == STORE_READ_OK && raw) {
                size_t n = mem_parse_jsonl(raw, entries, ROSIE_MEM_MAX_ENTRIES);
                rosie_secure_zero(raw, strlen(raw));
                free(raw);
                if (n > 0u) {
                    char hdr[128];
                    snprintf(hdr, sizeof(hdr), "MEMORY (private - %s):\n", authz->identity_id);
                    append_mem_section(&buf, hdr, entries, n, out_cap);
                }
            }
        }
    }

    if (allow_all) {
        char *raw = NULL;
        if (store_read_text(st, "memory/everyone.jsonl", &raw, NULL) == STORE_READ_OK && raw) {
            size_t n = mem_parse_jsonl(raw, entries, ROSIE_MEM_MAX_ENTRIES);
            rosie_secure_zero(raw, strlen(raw));
            free(raw);
            if (n > 0u) {
                append_mem_section(&buf, "MEMORY (shared - everyone):\n", entries, n, out_cap);
            }
        }
    }

    rosie_mutex_unlock(&st->mu);
    free(entries);

    size_t written = 0u;
    if (buf.data && buf.len > 0u) {
        utf8_safe_strlcpy(out, buf.data, out_cap);
        written = strlen(out);
    }
    rosie_str_clear(&buf);
    return written;
}

/* ---------- 6. Persistent Scoped Chat Sessions & Index ---------- */

typedef struct {
    char    id[64];
    char    title[96];
    char   *summary;
    int64_t created_ts;
    int64_t updated_ts;
    size_t  msg_count;
} SessionIndexRow;

typedef struct {
    char    role[32];
    char    speaker[64];
    char   *content;
    char    tool[64];
    int64_t ts;
} ChatMsg;

typedef struct {
    char     id[64];
    char     identity[64];
    char     title[96];
    char    *summary;
    int64_t  created_ts;
    int64_t  updated_ts;
    RosieVec msgs; /* elements: ChatMsg * */
} ChatSessionDoc;

static void chat_msg_free(void *p) {
    ChatMsg *m = (ChatMsg *)p;
    if (!m) return;
    free(m->content);
    free(m);
}

static void index_row_free(void *p) {
    SessionIndexRow *r = (SessionIndexRow *)p;
    if (!r) return;
    free(r->summary);
    free(r);
}

static void session_doc_init(ChatSessionDoc *doc) {
    memset(doc, 0, sizeof(*doc));
    rosie_vec_init(&doc->msgs, chat_msg_free);
}

static void session_doc_clear(ChatSessionDoc *doc) {
    if (!doc) return;
    free(doc->summary);
    rosie_vec_clear(&doc->msgs);
    memset(doc, 0, sizeof(*doc));
}

static bool chat_index_rel_key(const char *identity_id, char out[128]) {
    if (!is_safe_private_id(identity_id)) return false;
    int n = snprintf(out, 128u, "chats/%s/index.jsonl", identity_id);
    return n > 0 && (size_t)n < 128u;
}

static bool chat_session_rel_key(const char *identity_id, const char *sid, char out[192]) {
    if (!is_safe_private_id(identity_id) || !is_safe_id(sid)) return false;
    int n = snprintf(out, 192u, "chats/%s/%s.jsonl", identity_id, sid);
    return n > 0 && (size_t)n < 192u;
}

static void generate_session_id(bool incognito, char out[64]) {
    uint8_t rnd[4] = {0};
    (void)rosie_csprng(rnd, sizeof(rnd));
    int64_t now = rosie_time_wall_secs();
    snprintf(out, 64u, "%s_%lld_%02x%02x%02x%02x",
             incognito ? "incog" : "s",
             (long long)now,
             (unsigned)rnd[0], (unsigned)rnd[1], (unsigned)rnd[2], (unsigned)rnd[3]);
}

static bool session_doc_parse(const char *raw, ChatSessionDoc *doc) {
    if (!raw || !doc) return false;
    const char *p = raw;
    bool saw_meta = false;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 2u) {
            char *line = rosie_strndup(p, len);
            if (line) {
                char type_buf[16] = {0};
                (void)rosie_json_get_str(line, "type", type_buf, sizeof(type_buf));
                if (strcmp(type_buf, "meta") == 0) {
                    char id_tmp[64] = {0};
                    char ident_tmp[64] = {0};
                    if (rosie_json_get_str(line, "id", id_tmp, sizeof(id_tmp)) && is_safe_id(id_tmp)) {
                        rosie_strlcpy(doc->id, id_tmp, sizeof(doc->id));
                    }
                    if (rosie_json_get_str(line, "identity", ident_tmp, sizeof(ident_tmp)) &&
                        is_safe_private_id(ident_tmp)) {
                        rosie_strlcpy(doc->identity, ident_tmp, sizeof(doc->identity));
                    }
                    (void)rosie_json_get_str(line, "title", doc->title, sizeof(doc->title));
                    free(doc->summary);
                    doc->summary = json_get_str_alloc(line, "summary");
                    (void)rosie_json_get_int(line, "created_ts", &doc->created_ts);
                    (void)rosie_json_get_int(line, "updated_ts", &doc->updated_ts);
                    saw_meta = true;
                } else if (strcmp(type_buf, "msg") == 0) {
                    ChatMsg *m = (ChatMsg *)calloc(1u, sizeof(*m));
                    if (m) {
                        (void)rosie_json_get_str(line, "role", m->role, sizeof(m->role));
                        (void)rosie_json_get_str(line, "speaker", m->speaker, sizeof(m->speaker));
                        m->content = json_get_str_alloc(line, "content");
                        if (!m->content) m->content = rosie_strdup("");
                        (void)rosie_json_get_str(line, "tool", m->tool, sizeof(m->tool));
                        (void)rosie_json_get_int(line, "ts", &m->ts);
                        if (!rosie_vec_push(&doc->msgs, m)) {
                            chat_msg_free(m);
                        }
                    }
                }
                free(line);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    return saw_meta || doc->msgs.len > 0u;
}

static bool session_doc_write(RosieChatStore *st,
                              const char *rel_key,
                              const ChatSessionDoc *doc) {
    RosieStr out;
    rosie_str_init(&out, 512u + doc->msgs.len * 160u);

    bool ok = rosie_str_append(&out, "{\"type\":\"meta\",\"id\":\"") &&
              rosie_json_append_escaped(&out, doc->id) &&
              rosie_str_append(&out, "\",\"identity\":\"") &&
              rosie_json_append_escaped(&out, doc->identity) &&
              rosie_str_append(&out, "\",\"title\":\"") &&
              rosie_json_append_escaped(&out, doc->title) &&
              rosie_str_append(&out, "\",\"summary\":\"") &&
              rosie_json_append_escaped(&out, doc->summary ? doc->summary : "") &&
              rosie_str_append_fmt(&out, "\",\"created_ts\":%lld,\"updated_ts\":%lld}\n",
                                   (long long)doc->created_ts, (long long)doc->updated_ts);

    for (size_t i = 0u; i < doc->msgs.len && ok; i++) {
        const ChatMsg *m = (const ChatMsg *)doc->msgs.items[i];
        ok = rosie_str_append_fmt(&out, "{\"type\":\"msg\",\"ts\":%lld,\"role\":\"",
                                  (long long)m->ts) &&
             rosie_json_append_escaped(&out, m->role) &&
             rosie_str_append(&out, "\",\"speaker\":\"") &&
             rosie_json_append_escaped(&out, m->speaker) &&
             rosie_str_append(&out, "\",\"content\":\"") &&
             rosie_json_append_escaped(&out, m->content ? m->content : "");
        if (ok && m->tool[0] != '\0') {
            ok = rosie_str_append(&out, "\",\"tool\":\"") &&
                 rosie_json_append_escaped(&out, m->tool);
        }
        if (ok) {
            ok = rosie_str_append(&out, "\"}\n");
        }
    }

    bool wrote = ok && store_write_text(st, rel_key, out.data ? out.data : "", out.len);
    if (out.data && out.len > 0u) rosie_secure_zero(out.data, out.len);
    rosie_str_clear(&out);
    return wrote;
}

static StoreReadStatus index_load(RosieChatStore *st, const char *idx_key, RosieVec *rows) {
    char *raw = NULL;
    StoreReadStatus rstat = store_read_text(st, idx_key, &raw, NULL);
    if (rstat != STORE_READ_OK || !raw) return rstat;
    const char *p = raw;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > 2u) {
            char *line = rosie_strndup(p, len);
            if (line) {
                SessionIndexRow *r = (SessionIndexRow *)calloc(1u, sizeof(*r));
                if (r) {
                    if (rosie_json_get_str(line, "id", r->id, sizeof(r->id)) && is_safe_id(r->id)) {
                        (void)rosie_json_get_str(line, "title", r->title, sizeof(r->title));
                        r->summary = json_get_str_alloc(line, "summary");
                        (void)rosie_json_get_int(line, "created_ts", &r->created_ts);
                        (void)rosie_json_get_int(line, "updated_ts", &r->updated_ts);
                        int64_t mc = 0;
                        if (rosie_json_get_int(line, "msg_count", &mc) && mc > 0) {
                            r->msg_count = (size_t)mc;
                        }
                        if (!rosie_vec_push(rows, r)) index_row_free(r);
                    } else {
                        index_row_free(r);
                    }
                }
                free(line);
            }
        }
        if (!nl) break;
        p = nl + 1;
    }
    rosie_secure_zero(raw, strlen(raw));
    free(raw);
    return STORE_READ_OK;
}

static bool index_save(RosieChatStore *st, const char *idx_key, const RosieVec *rows) {
    RosieStr out;
    rosie_str_init(&out, rows->len * 160u + 64u);
    bool ok = true;
    for (size_t i = 0u; i < rows->len && ok; i++) {
        const SessionIndexRow *r = (const SessionIndexRow *)rows->items[i];
        ok = rosie_str_append(&out, "{\"id\":\"") &&
             rosie_json_append_escaped(&out, r->id) &&
             rosie_str_append(&out, "\",\"title\":\"") &&
             rosie_json_append_escaped(&out, r->title) &&
             rosie_str_append(&out, "\",\"summary\":\"") &&
             rosie_json_append_escaped(&out, r->summary ? r->summary : "") &&
             rosie_str_append_fmt(&out, "\",\"created_ts\":%lld,\"updated_ts\":%lld,\"msg_count\":%llu}\n",
                                  (long long)r->created_ts,
                                  (long long)r->updated_ts,
                                  (unsigned long long)r->msg_count);
    }
    bool wrote = ok && store_write_text(st, idx_key, out.data ? out.data : "", out.len);
    if (out.data && out.len > 0u) rosie_secure_zero(out.data, out.len);
    rosie_str_clear(&out);
    return wrote;
}

static bool index_upsert_from_doc(RosieChatStore *st,
                                  const char *identity_id,
                                  const ChatSessionDoc *doc) {
    char idx_key[128];
    if (!chat_index_rel_key(identity_id, idx_key)) return false;

    RosieVec rows;
    rosie_vec_init(&rows, index_row_free);
    if (index_load(st, idx_key, &rows) == STORE_READ_ERR) {
        rosie_vec_clear(&rows);
        return false;
    }

    SessionIndexRow *found = NULL;
    for (size_t i = 0u; i < rows.len; i++) {
        SessionIndexRow *r = (SessionIndexRow *)rows.items[i];
        if (strcmp(r->id, doc->id) == 0) {
            found = r;
            break;
        }
    }
    if (!found) {
        found = (SessionIndexRow *)calloc(1u, sizeof(*found));
        if (!found || !rosie_vec_push(&rows, found)) {
            free(found);
            rosie_vec_clear(&rows);
            return false;
        }
        rosie_strlcpy(found->id, doc->id, sizeof(found->id));
        found->created_ts = doc->created_ts;
    }

    rosie_strlcpy(found->title, doc->title, sizeof(found->title));
    free(found->summary);
    found->summary    = doc->summary ? rosie_strdup(doc->summary) : rosie_strdup("");
    found->updated_ts = doc->updated_ts;
    found->msg_count  = doc->msgs.len;

    bool ok = index_save(st, idx_key, &rows);
    rosie_vec_clear(&rows);
    return ok;
}

bool rosie_chat_store_create_session(RosieChatStore *st,
                                     const RosieAuthzCtx *authz,
                                     const char *title,
                                     char session_id_out[64]) {
    if (session_id_out) session_id_out[0] = '\0';
    if (!st || !authz || !session_id_out) return false;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }
    if (!is_safe_private_id(authz->identity_id)) return false;

    char sid[64];
    generate_session_id(authz->incognito, sid);
    rosie_strlcpy(session_id_out, sid, 64u);

    if (authz->incognito) return true;

    char sess_key[192];
    if (!chat_session_rel_key(authz->identity_id, sid, sess_key)) return false;

    ChatSessionDoc doc;
    session_doc_init(&doc);
    rosie_strlcpy(doc.id, sid, sizeof(doc.id));
    rosie_strlcpy(doc.identity, authz->identity_id, sizeof(doc.identity));
    utf8_safe_strlcpy(doc.title, (title && *title) ? title : "Untitled Chat", sizeof(doc.title));
    doc.summary    = rosie_strdup("");
    doc.created_ts = rosie_time_wall_secs();
    doc.updated_ts = doc.created_ts;

    rosie_mutex_lock(&st->mu);
    bool ok = session_doc_write(st, sess_key, &doc) &&
              index_upsert_from_doc(st, authz->identity_id, &doc);
    rosie_mutex_unlock(&st->mu);

    session_doc_clear(&doc);
    return ok;
}

bool rosie_chat_store_append_msg(RosieChatStore *st,
                                 const RosieAuthzCtx *authz,
                                 const char *session_id,
                                 const char *role,
                                 const char *speaker,
                                 const char *content,
                                 const char *tool_opt) {
    if (!st || !authz || !session_id || !role || !*role || !content) return false;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }
    char sess_key[192];
    if (!chat_session_rel_key(authz->identity_id, session_id, sess_key)) return false;

    /* Never persist messages in incognito mode. */
    if (authz->incognito) return true;

    rosie_mutex_lock(&st->mu);

    ChatSessionDoc doc;
    session_doc_init(&doc);

    char *raw = NULL;
    StoreReadStatus rstat = store_read_text(st, sess_key, &raw, NULL);
    if (rstat == STORE_READ_ERR) {
        session_doc_clear(&doc);
        rosie_mutex_unlock(&st->mu);
        return false;
    }
    if (rstat == STORE_READ_OK && raw) {
        bool parsed = session_doc_parse(raw, &doc);
        rosie_secure_zero(raw, strlen(raw));
        free(raw);
        if (!parsed) {
            session_doc_clear(&doc);
            rosie_mutex_unlock(&st->mu);
            return false;
        }
    }

    int64_t now_s = rosie_time_wall_secs();
    if (!doc.id[0]) {
        rosie_strlcpy(doc.id, session_id, sizeof(doc.id));
        rosie_strlcpy(doc.identity, authz->identity_id, sizeof(doc.identity));
        rosie_strlcpy(doc.title, "Untitled Chat", sizeof(doc.title));
        doc.created_ts = now_s;
    }
    doc.updated_ts = now_s;

    ChatMsg *m = (ChatMsg *)calloc(1u, sizeof(*m));
    if (!m) {
        session_doc_clear(&doc);
        rosie_mutex_unlock(&st->mu);
        return false;
    }
    rosie_strlcpy(m->role, role, sizeof(m->role));
    utf8_safe_strlcpy(m->speaker, (speaker && *speaker) ? speaker : role, sizeof(m->speaker));
    m->content = rosie_strdup(content);
    if (tool_opt && *tool_opt) {
        utf8_safe_strlcpy(m->tool, tool_opt, sizeof(m->tool));
    }
    m->ts = now_s;

    bool ok = (m->content != NULL) && rosie_vec_push(&doc.msgs, m);
    if (!ok) {
        chat_msg_free(m);
    } else {
        ok = session_doc_write(st, sess_key, &doc) &&
             index_upsert_from_doc(st, authz->identity_id, &doc);
    }

    session_doc_clear(&doc);
    rosie_mutex_unlock(&st->mu);
    return ok;
}

bool rosie_chat_store_forget_last(RosieChatStore *st,
                                  const RosieAuthzCtx *authz,
                                  const char *session_id) {
    if (!st || !authz || !session_id) return false;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }
    char sess_key[192];
    if (!chat_session_rel_key(authz->identity_id, session_id, sess_key)) return false;

    if (authz->incognito) return true;

    rosie_mutex_lock(&st->mu);

    char *raw = NULL;
    if (store_read_text(st, sess_key, &raw, NULL) != STORE_READ_OK || !raw) {
        rosie_mutex_unlock(&st->mu);
        return false;
    }

    ChatSessionDoc doc;
    session_doc_init(&doc);
    (void)session_doc_parse(raw, &doc);
    rosie_secure_zero(raw, strlen(raw));
    free(raw);

    if (doc.msgs.len == 0u) {
        session_doc_clear(&doc);
        rosie_mutex_unlock(&st->mu);
        return false;
    }

    /* Pop the last complete turn:
     * - If the last entry is a user message, pop just that message.
     * - If the last entry is assistant/tool, pop trailing non-user entries plus their
     *   immediately preceding user prompt; if NO user message exists, pop at most 1 trailing
     *   message so we never wipe an entire session! */
    const ChatMsg *last = (const ChatMsg *)doc.msgs.items[doc.msgs.len - 1u];
    if (rosie_str_ieq(last->role, "user")) {
        chat_msg_free(doc.msgs.items[--doc.msgs.len]);
    } else {
        size_t user_idx = doc.msgs.len;
        for (size_t i = doc.msgs.len; i > 0u; i--) {
            const ChatMsg *cur = (const ChatMsg *)doc.msgs.items[i - 1u];
            if (rosie_str_ieq(cur->role, "user")) {
                user_idx = i - 1u;
                break;
            }
        }
        if (user_idx < doc.msgs.len) {
            while (doc.msgs.len > user_idx) {
                chat_msg_free(doc.msgs.items[--doc.msgs.len]);
            }
        } else {
            chat_msg_free(doc.msgs.items[--doc.msgs.len]);
        }
    }

    doc.updated_ts = rosie_time_wall_secs();
    bool ok = session_doc_write(st, sess_key, &doc) &&
              index_upsert_from_doc(st, authz->identity_id, &doc);

    session_doc_clear(&doc);
    rosie_mutex_unlock(&st->mu);
    return ok;
}

bool rosie_chat_store_set_summary(RosieChatStore *st,
                                  const RosieAuthzCtx *authz,
                                  const char *session_id,
                                  const char *summary) {
    if (!st || !authz || !session_id || !summary) return false;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }
    char sess_key[192];
    if (!chat_session_rel_key(authz->identity_id, session_id, sess_key)) return false;

    if (authz->incognito) return true;

    rosie_mutex_lock(&st->mu);

    char *raw = NULL;
    if (store_read_text(st, sess_key, &raw, NULL) != STORE_READ_OK || !raw) {
        rosie_mutex_unlock(&st->mu);
        return false;
    }

    ChatSessionDoc doc;
    session_doc_init(&doc);
    bool parsed = session_doc_parse(raw, &doc);
    rosie_secure_zero(raw, strlen(raw));
    free(raw);
    if (!parsed) {
        session_doc_clear(&doc);
        rosie_mutex_unlock(&st->mu);
        return false;
    }

    free(doc.summary);
    doc.summary = rosie_strdup(summary);
    if (!doc.summary) {
        session_doc_clear(&doc);
        rosie_mutex_unlock(&st->mu);
        return false;
    }
    doc.updated_ts = rosie_time_wall_secs();

    bool ok = session_doc_write(st, sess_key, &doc) &&
              index_upsert_from_doc(st, authz->identity_id, &doc);

    session_doc_clear(&doc);
    rosie_mutex_unlock(&st->mu);
    return ok;
}

/* ---------- 7. Scoped BM25 Cross-Chat Search (Turkish + English UTF-8) ---------- */

typedef struct {
    char **tokens;
    size_t len;
    size_t cap;
} TokenList;

static void token_list_clear(TokenList *tl) {
    if (!tl) return;
    for (size_t i = 0u; i < tl->len; i++) free(tl->tokens[i]);
    free(tl->tokens);
    tl->tokens = NULL;
    tl->len    = 0u;
    tl->cap    = 0u;
}

static bool token_list_push(TokenList *tl, const char *tok, size_t n) {
    if (!tl || !tok || n == 0u) return false;
    if (tl->len >= tl->cap) {
        size_t ncap = (tl->cap > 0u) ? (tl->cap * 2u) : 16u;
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

static void tokenize_folded(const char *text, TokenList *out, bool unique_only, size_t max_tokens) {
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
                (void)token_list_push(out, cur.data, cur.len);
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
        if (!dup) (void)token_list_push(out, cur.data, cur.len);
    }
    rosie_str_clear(&cur);
}

/* Compute weighted term frequency of query term `q` inside `doc_tokens`.
 * Exact match = 1.0; prefix match (for agglutinative Turkish stems len >= 4) = 0.65. */
static float compute_term_tf(const TokenList *doc_tokens, const char *q) {
    size_t qlen = strlen(q);
    float tf = 0.0f;
    for (size_t i = 0u; i < doc_tokens->len; i++) {
        const char *dt = doc_tokens->tokens[i];
        if (strcmp(dt, q) == 0) {
            tf += 1.0f;
        } else if (qlen >= 4u && strncmp(dt, q, qlen) == 0) {
            tf += 0.65f;
        }
    }
    return tf;
}

/* Build a readable single-line UTF-8 snippet centered near the first query token hit. */
static void build_snippet(const char *text, const TokenList *q_terms, char out[256]) {
    out[0] = '\0';
    if (!text || !*text) return;

    /* Collapse newlines/tabs into spaces for clean single-line excerpts. */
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
    if (flat.len > 220u && q_terms && q_terms->len > 0u) {
        char *folded = fold_utf8_alloc(flat.data);
        if (folded) {
            const char *best = NULL;
            for (size_t i = 0u; i < q_terms->len; i++) {
                const char *hit = strstr(folded, q_terms->tokens[i]);
                if (hit && (!best || hit < best)) best = hit;
            }
            if (best && best > folded) {
                size_t approx = (size_t)(best - folded);
                if (approx > 64u) start_off = approx - 64u;
                if (start_off >= flat.len) start_off = 0u;
                /* Align to UTF-8 lead byte and next word boundary. */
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

    utf8_safe_strlcpy(out, flat.data + start_off, 256u);
    rosie_str_clear(&flat);
}

typedef struct {
    char      session_id[64];
    char      title[96];
    char      speaker[64];
    char     *text;
    int64_t   ts;
    TokenList tokens;
    TokenList title_tokens;
    float     score;
} SearchDoc;

static void search_doc_free(void *p) {
    SearchDoc *d = (SearchDoc *)p;
    if (!d) return;
    free(d->text);
    token_list_clear(&d->tokens);
    token_list_clear(&d->title_tokens);
    free(d);
}

static int cmp_search_hit_desc(const void *a, const void *b) {
    const RosieChatSearchHit *ha = (const RosieChatSearchHit *)a;
    const RosieChatSearchHit *hb = (const RosieChatSearchHit *)b;
    if (hb->score > ha->score) return 1;
    if (hb->score < ha->score) return -1;
    if (hb->ts > ha->ts) return 1;
    if (hb->ts < ha->ts) return -1;
    return 0;
}

size_t rosie_chat_store_search(RosieChatStore *st,
                               const RosieAuthzCtx *authz,
                               const char *query,
                               RosieChatSearchHit *hits_out,
                               size_t max_hits) {
    if (!st || !authz || !query || !*query || !hits_out || max_hits == 0u) return 0u;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return 0u;
    }

    char idx_key[128];
    if (!chat_index_rel_key(authz->identity_id, idx_key)) return 0u;

    TokenList q_terms = {0};
    tokenize_folded(query, &q_terms, true, ROSIE_MAX_QUERY_TERMS);
    if (q_terms.len == 0u) {
        token_list_clear(&q_terms);
        return 0u;
    }

    RosieVec docs;
    rosie_vec_init(&docs, search_doc_free);

    rosie_mutex_lock(&st->mu);

    /* Read ONLY `authz->identity_id`'s index and sessions (zero cross-identity access). */
    RosieVec rows;
    rosie_vec_init(&rows, index_row_free);
    if (index_load(st, idx_key, &rows) != STORE_READ_OK) {
        rosie_vec_clear(&rows);
        rosie_mutex_unlock(&st->mu);
        rosie_vec_clear(&docs);
        token_list_clear(&q_terms);
        return 0u;
    }

    for (size_t i = 0u; i < rows.len && docs.len < ROSIE_SEARCH_MAX_DOCS; i++) {
        const SessionIndexRow *row = (const SessionIndexRow *)rows.items[i];
        char sess_key[192];
        if (!chat_session_rel_key(authz->identity_id, row->id, sess_key)) continue;

        char *raw = NULL;
        if (store_read_text(st, sess_key, &raw, NULL) != STORE_READ_OK || !raw) continue;

        ChatSessionDoc sdoc;
        session_doc_init(&sdoc);
        (void)session_doc_parse(raw, &sdoc);
        rosie_secure_zero(raw, strlen(raw));
        free(raw);

        const char *title = sdoc.title[0] ? sdoc.title : row->title;

        for (size_t m = 0u; m < sdoc.msgs.len && docs.len < ROSIE_SEARCH_MAX_DOCS; m++) {
            const ChatMsg *msg = (const ChatMsg *)sdoc.msgs.items[m];
            if (!msg->content || !msg->content[0]) continue;
            SearchDoc *sd = (SearchDoc *)calloc(1u, sizeof(*sd));
            if (!sd) continue;
            rosie_strlcpy(sd->session_id, row->id, sizeof(sd->session_id));
            rosie_strlcpy(sd->title, title, sizeof(sd->title));
            rosie_strlcpy(sd->speaker, msg->speaker, sizeof(sd->speaker));
            sd->text = rosie_strdup(msg->content);
            sd->ts   = msg->ts;
            tokenize_folded(sd->text, &sd->tokens, false, 1024u);
            tokenize_folded(sd->title, &sd->title_tokens, false, 64u);
            if (!sd->text || !rosie_vec_push(&docs, sd)) {
                search_doc_free(sd);
            }
        }

        if (sdoc.summary && sdoc.summary[0] && docs.len < ROSIE_SEARCH_MAX_DOCS) {
            SearchDoc *sd = (SearchDoc *)calloc(1u, sizeof(*sd));
            if (sd) {
                rosie_strlcpy(sd->session_id, row->id, sizeof(sd->session_id));
                rosie_strlcpy(sd->title, title, sizeof(sd->title));
                rosie_strlcpy(sd->speaker, "summary", sizeof(sd->speaker));
                sd->text = rosie_strdup(sdoc.summary);
                sd->ts   = sdoc.updated_ts;
                tokenize_folded(sd->text, &sd->tokens, false, 512u);
                tokenize_folded(sd->title, &sd->title_tokens, false, 64u);
                if (!sd->text || !rosie_vec_push(&docs, sd)) {
                    search_doc_free(sd);
                }
            }
        }

        session_doc_clear(&sdoc);
    }

    rosie_vec_clear(&rows);
    rosie_mutex_unlock(&st->mu);

    if (docs.len == 0u) {
        rosie_vec_clear(&docs);
        token_list_clear(&q_terms);
        return 0u;
    }

    /* Okapi BM25 with Lucene positive IDF (`log(1 + (N - df + 0.5) / (df + 0.5))`). */
    size_t df[ROSIE_MAX_QUERY_TERMS] = {0};
    double total_dl = 0.0;
    for (size_t i = 0u; i < docs.len; i++) {
        const SearchDoc *sd = (const SearchDoc *)docs.items[i];
        total_dl += (double)sd->tokens.len;
        for (size_t q = 0u; q < q_terms.len; q++) {
            if (compute_term_tf(&sd->tokens, q_terms.tokens[q]) > 0.0f ||
                compute_term_tf(&sd->title_tokens, q_terms.tokens[q]) > 0.0f) {
                df[q]++;
            }
        }
    }

    const float avgdl = (total_dl > 0.0) ? (float)(total_dl / (double)docs.len) : 1.0f;
    const float k1    = 1.5f;
    const float b     = 0.75f;
    const float n_f   = (float)docs.len;

    RosieChatSearchHit *all_hits = (RosieChatSearchHit *)calloc(docs.len, sizeof(RosieChatSearchHit));
    size_t hit_count = 0u;

    if (all_hits) {
        for (size_t i = 0u; i < docs.len; i++) {
            const SearchDoc *sd = (const SearchDoc *)docs.items[i];
            const float dl = (float)sd->tokens.len;
            float score = 0.0f;
            for (size_t q = 0u; q < q_terms.len; q++) {
                float tf_body  = compute_term_tf(&sd->tokens, q_terms.tokens[q]);
                float tf_title = compute_term_tf(&sd->title_tokens, q_terms.tokens[q]);
                float tf = tf_body + 0.5f * tf_title;
                if (tf <= 0.0f) continue;
                float df_f = (float)df[q];
                float idf  = logf(1.0f + (n_f - df_f + 0.5f) / (df_f + 0.5f));
                float denom = tf + k1 * (1.0f - b + b * (dl / avgdl));
                score += idf * ((tf * (k1 + 1.0f)) / (denom > 1e-6f ? denom : 1.0f));
            }
            if (score > 0.0f) {
                RosieChatSearchHit *h = &all_hits[hit_count++];
                rosie_strlcpy(h->session_id, sd->session_id, sizeof(h->session_id));
                rosie_strlcpy(h->title, sd->title, sizeof(h->title));
                rosie_strlcpy(h->speaker, sd->speaker, sizeof(h->speaker));
                build_snippet(sd->text, &q_terms, h->snippet);
                h->ts    = sd->ts;
                h->score = score;
            }
        }

        if (hit_count > 1u) {
            qsort(all_hits, hit_count, sizeof(RosieChatSearchHit), cmp_search_hit_desc);
        }
        if (hit_count > max_hits) hit_count = max_hits;
        if (hit_count > 0u) {
            memcpy(hits_out, all_hits, hit_count * sizeof(RosieChatSearchHit));
        }
        free(all_hits);
    }

    rosie_vec_clear(&docs);
    token_list_clear(&q_terms);
    return hit_count;
}

/* ---------- 8. Portable Session Export (Markdown + YAML Frontmatter or JSONL) ---------- */

static void append_yaml_escaped(RosieStr *s, const char *raw) {
    rosie_str_append_char(s, '"');
    if (raw) {
        for (const char *p = raw; *p; p++) {
            if (*p == '"' || *p == '\\') {
                rosie_str_append_char(s, '\\');
                rosie_str_append_char(s, *p);
            } else if (*p == '\n' || *p == '\r') {
                rosie_str_append_char(s, ' ');
            } else {
                rosie_str_append_char(s, *p);
            }
        }
    }
    rosie_str_append_char(s, '"');
}

bool rosie_chat_store_export(RosieChatStore *st,
                             const RosieAuthzCtx *authz,
                             const char *session_id,
                             bool markdown_format,
                             char **out_text) {
    if (out_text) *out_text = NULL;
    if (!st || !authz || !session_id || !out_text) return false;
    if (rosie_authz_check_cap(authz, ROSIE_CAP_CHAT, false, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
        return false;
    }
    char sess_key[192];
    if (!chat_session_rel_key(authz->identity_id, session_id, sess_key)) return false;

    rosie_mutex_lock(&st->mu);
    char *raw = NULL;
    StoreReadStatus rstat = store_read_text(st, sess_key, &raw, NULL);
    rosie_mutex_unlock(&st->mu);

    if (rstat != STORE_READ_OK || !raw) return false;

    if (!markdown_format) {
        *out_text = raw;
        return true;
    }

    ChatSessionDoc doc;
    session_doc_init(&doc);
    (void)session_doc_parse(raw, &doc);
    rosie_secure_zero(raw, strlen(raw));
    free(raw);

    RosieStr md;
    rosie_str_init(&md, 512u + doc.msgs.len * 160u);

    rosie_str_append(&md, "---\n");
    rosie_str_append(&md, "session_id: ");
    rosie_str_append(&md, doc.id[0] ? doc.id : session_id);
    rosie_str_append(&md, "\nidentity: ");
    rosie_str_append(&md, doc.identity[0] ? doc.identity : authz->identity_id);
    rosie_str_append(&md, "\ntitle: ");
    append_yaml_escaped(&md, doc.title[0] ? doc.title : "Untitled Chat");
    rosie_str_append_fmt(&md, "\ncreated_ts: %lld\nupdated_ts: %lld\n",
                         (long long)doc.created_ts, (long long)doc.updated_ts);
    if (doc.summary && doc.summary[0]) {
        rosie_str_append(&md, "summary: ");
        append_yaml_escaped(&md, doc.summary);
        rosie_str_append_char(&md, '\n');
    }
    rosie_str_append(&md, "---\n\n# ");
    rosie_str_append(&md, doc.title[0] ? doc.title : "Untitled Chat");
    rosie_str_append(&md, "\n\n");

    if (doc.summary && doc.summary[0]) {
        rosie_str_append(&md, "> **Summary:** ");
        rosie_str_append(&md, doc.summary);
        rosie_str_append(&md, "\n\n");
    }

    for (size_t i = 0u; i < doc.msgs.len; i++) {
        const ChatMsg *m = (const ChatMsg *)doc.msgs.items[i];
        rosie_str_append(&md, "### ");
        rosie_str_append(&md, m->speaker[0] ? m->speaker : m->role);
        rosie_str_append(&md, " (`");
        rosie_str_append(&md, m->role);
        rosie_str_append(&md, "`)\n");
        if (m->tool[0]) {
            rosie_str_append(&md, "_Tool: ");
            rosie_str_append(&md, m->tool);
            rosie_str_append(&md, "_\n\n");
        }
        rosie_str_append(&md, m->content ? m->content : "");
        rosie_str_append(&md, "\n\n");
    }

    session_doc_clear(&doc);
    *out_text = rosie_str_take(&md);
    return (*out_text != NULL);
}
