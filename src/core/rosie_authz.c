/* Pure C17 Role-Based Access Control, Path Jail & Hash-Chained Audit Log implementation.
 *
 * Portable across POSIX (Linux/macOS) and Windows (MinGW).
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

#include "core/rosie_authz.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
#else
  #include <fcntl.h>
  #include <sys/file.h>
  #include <sys/stat.h>
  #include <unistd.h>
#endif

#define ROSIE_GENESIS_HASH \
    "0000000000000000000000000000000000000000000000000000000000000000"

#define ROSIE_CANON_MAX      1024u
#define ROSIE_TAIL_MAX_DEPTH 64u

/* Owner-only host/system capabilities stripped during co-presence. */
#define ROSIE_CAPS_OWNER_ONLY \
    (ROSIE_CAP_OS_READ | ROSIE_CAP_OS_WRITE | ROSIE_CAP_TERMINAL | \
     ROSIE_CAP_DESKTOP_ACT | ROSIE_CAP_WORKFLOW | ROSIE_CAP_IOT | ROSIE_CAP_ADMIN)

/* Side-effecting / privileged capabilities elevated to Tier-2 when context is tainted. */
#define ROSIE_CAPS_TAINT_ELEVATED \
    (ROSIE_CAP_OS_WRITE | ROSIE_CAP_TERMINAL | ROSIE_CAP_DESKTOP_ACT | \
     ROSIE_CAP_WORKFLOW | ROSIE_CAP_IOT | ROSIE_CAP_ADMIN)

/* ---------- Small Internal Utilities ---------- */

static void set_reason(char *out, size_t cap, const char *msg) {
    if (!out || cap == 0u) return;
    rosie_strlcpy(out, msg ? msg : "", cap);
}

static bool is_path_sep(char c) {
    return c == '/' || c == '\\';
}

static char ascii_tolower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (ascii_tolower(*a) != ascii_tolower(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool ascii_ends_with_ci(const char *s, const char *suffix) {
    if (!s || !suffix) return false;
    size_t slen = strlen(s);
    size_t nlen = strlen(suffix);
    if (nlen > slen) return false;
    return ascii_ieq(s + slen - nlen, suffix);
}

static bool is_valid_hex64(const char *s) {
    if (!s) return false;
    for (size_t i = 0u; i < 64u; i++) {
        char c = s[i];
        bool ok = (c >= '0' && c <= '9') ||
                  (c >= 'a' && c <= 'f') ||
                  (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

static bool identity_id_is_safe(const char *id) {
    if (!id || !*id) return false;
    if (strcmp(id, ".") == 0 || strcmp(id, "..") == 0) return false;
    if (rosie_str_ieq(id, "everyone")) return false;
    for (const char *p = id; *p; p++) {
        if (*p == '/' || *p == '\\') return false;
        if (p[0] == '.' && p[1] == '.') return false;
    }
    return true;
}

const char *rosie_authz_canon_identity(const char *identity_id, RosieRole role) {
    if (!identity_id || !*identity_id) {
        return (role == ROSIE_ROLE_OWNER) ? "owner" : "";
    }
    if (role == ROSIE_ROLE_OWNER &&
        (rosie_str_ieq(identity_id, "you") || rosie_str_ieq(identity_id, "owner"))) {
        return "owner";
    }
    return identity_id;
}

/* Strip trailing separators while preserving root ("/" or "C:/"). */
static void strip_trailing_seps(char *p) {
    if (!p || !*p) return;
    size_t len = strlen(p);
    while (len > 1u && is_path_sep(p[len - 1u])) {
#ifdef _WIN32
        if (len == 3u && p[1] == ':') break;
#endif
        p[--len] = '\0';
    }
}

/* Normalize backslashes to '/' into `out` and lowercase ASCII letters when `fold_case` is true. */
static void normalize_slashes(const char *in, char *out, size_t out_cap, bool fold_case) {
    if (!out || out_cap == 0u) return;
    size_t o = 0u;
    if (in) {
        for (const char *p = in; *p && o + 1u < out_cap; p++) {
            char c = (*p == '\\') ? '/' : *p;
            out[o++] = fold_case ? ascii_tolower(c) : c;
        }
    }
    out[o] = '\0';
    strip_trailing_seps(out);
}

/* ---------- 1. RBAC Roles & Capability Helpers ---------- */

uint32_t rosie_role_default_caps(RosieRole role) {
    switch (role) {
    case ROSIE_ROLE_SANDBOX:
        return ROSIE_CAP_CHAT;
    case ROSIE_ROLE_CONTACT:
        /* Meeting transcript-only speaker: zero action/vault capabilities. */
        return 0u;
    case ROSIE_ROLE_TRUSTED:
        return ROSIE_CAP_CHAT |
               ROSIE_CAP_MEMORY_PRIVATE |
               ROSIE_CAP_MEMORY_EVERYONE |
               ROSIE_CAP_FILES_PRIVATE |
               ROSIE_CAP_FILES_EVERYONE |
               ROSIE_CAP_MEETINGS;
    case ROSIE_ROLE_OWNER:
        return ROSIE_CAP_CHAT |
               ROSIE_CAP_MEMORY_PRIVATE |
               ROSIE_CAP_MEMORY_EVERYONE |
               ROSIE_CAP_FILES_PRIVATE |
               ROSIE_CAP_FILES_EVERYONE |
               ROSIE_CAP_MEETINGS |
               ROSIE_CAPS_OWNER_ONLY;
    default:
        return 0u;
    }
}

const char *rosie_role_name(RosieRole role) {
    switch (role) {
    case ROSIE_ROLE_SANDBOX: return "sandbox";
    case ROSIE_ROLE_CONTACT: return "contact";
    case ROSIE_ROLE_TRUSTED: return "trusted";
    case ROSIE_ROLE_OWNER:   return "owner";
    default:                 return "sandbox";
    }
}

RosieRole rosie_role_parse(const char *s) {
    if (!s || !*s) return ROSIE_ROLE_SANDBOX;
    if (ascii_ieq(s, "owner"))   return ROSIE_ROLE_OWNER;
    if (ascii_ieq(s, "trusted")) return ROSIE_ROLE_TRUSTED;
    if (ascii_ieq(s, "contact")) return ROSIE_ROLE_CONTACT;
    if (ascii_ieq(s, "sandbox")) return ROSIE_ROLE_SANDBOX;
    return ROSIE_ROLE_SANDBOX;
}

void rosie_authz_ctx_init(RosieAuthzCtx *ctx,
                          const char *identity_id,
                          RosieRole role,
                          const char *data_dir) {
    if (!ctx) return;
    memset(ctx, 0, sizeof(*ctx));
    if (identity_id) {
        rosie_strlcpy(ctx->identity_id, identity_id, sizeof(ctx->identity_id));
    }
    ctx->role      = role;
    ctx->caps_mask = rosie_role_default_caps(role);
    if (data_dir) {
        rosie_strlcpy(ctx->data_dir, data_dir, sizeof(ctx->data_dir));
    }
}

void rosie_authz_apply_copresence_cap(RosieAuthzCtx *ctx, RosieRole co_speaker_role) {
    if (!ctx) return;

    /* Intersect effective capabilities with the co-speaker's default capabilities. */
    ctx->caps_mask &= rosie_role_default_caps(co_speaker_role);

    /* Always strip PRIVATE, MEETINGS, and OWNER-only capabilities whenever another speaker is co-present. */
    const uint32_t strip_mask = ROSIE_CAP_MEMORY_PRIVATE |
                                ROSIE_CAP_FILES_PRIVATE |
                                ROSIE_CAP_MEETINGS |
                                ROSIE_CAPS_OWNER_ONLY;
    ctx->caps_mask &= ~strip_mask;

    /* CONTACT has zero caps and dominates; otherwise cap role at min(session, co_speaker, TRUSTED). */
    if (ctx->role == ROSIE_ROLE_CONTACT || co_speaker_role == ROSIE_ROLE_CONTACT) {
        ctx->role      = ROSIE_ROLE_CONTACT;
        ctx->caps_mask = 0u;
    } else {
        if (co_speaker_role < ctx->role) {
            ctx->role = co_speaker_role;
        }
        if (ctx->role > ROSIE_ROLE_TRUSTED) {
            ctx->role = ROSIE_ROLE_TRUSTED;
        }
    }
}

RosieAuthzDecision rosie_authz_check_cap(const RosieAuthzCtx *ctx,
                                         uint32_t needed_cap,
                                         bool is_destructive,
                                         char *reason_out,
                                         size_t reason_cap) {
    if (!ctx) {
        set_reason(reason_out, reason_cap, "missing authz context");
        return ROSIE_AUTHZ_DENY;
    }
    if (ctx->role == ROSIE_ROLE_CONTACT) {
        set_reason(reason_out, reason_cap, "contact role is transcript-only");
        return ROSIE_AUTHZ_DENY;
    }
    if ((ctx->caps_mask & needed_cap) != needed_cap) {
        set_reason(reason_out, reason_cap, "capability denied for role");
        return ROSIE_AUTHZ_DENY;
    }

    /* Rule-of-Two: untrusted content in context elevates privileged side-effects to Tier-2. */
    if (ctx->taint_untrusted && (needed_cap & ROSIE_CAPS_TAINT_ELEVATED) != 0u) {
        if (!ctx->tier2_confirmed) {
            set_reason(reason_out, reason_cap, "untrusted taint requires Tier-2 confirmation");
            return ROSIE_AUTHZ_NEEDS_TIER2;
        }
    }

    if (is_destructive && !ctx->tier2_confirmed) {
        set_reason(reason_out, reason_cap, "destructive operation requires Tier-2 confirmation");
        return ROSIE_AUTHZ_NEEDS_TIER2;
    }

    set_reason(reason_out, reason_cap, "allowed");
    return ROSIE_AUTHZ_ALLOW;
}

/* ---------- 2. Cross-Platform Path Canonicalization (Symlink & Traversal Safe) ---------- */

#ifdef _WIN32

static bool win32_utf8_to_wide(const char *utf8, wchar_t *out, int out_cap) {
    if (!utf8 || !out || out_cap <= 0) return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, out_cap);
    return n > 0 && n <= out_cap;
}

static bool win32_wide_to_utf8(const wchar_t *wide, char *out, int out_cap) {
    if (!wide || !out || out_cap <= 0) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, out_cap, NULL, NULL);
    return n > 0 && n <= out_cap;
}

static bool win32_resolve_existing(const char *path, char *out, size_t out_cap, bool *is_dangling_out) {
    if (is_dangling_out) *is_dangling_out = false;
    wchar_t wpath[MAX_PATH * 2];
    if (!win32_utf8_to_wide(path, wpath, (int)ROSIE_ARRAY_LEN(wpath))) return false;

    DWORD attrs = GetFileAttributesW(wpath);
    HANDLE h = CreateFileW(wpath,
                           0u,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           NULL,
                           OPEN_EXISTING,
                           FILE_FLAG_BACKUP_SEMANTICS,
                           NULL);
    if (h == INVALID_HANDLE_VALUE) {
        /* Reparse point exists on disk, but target cannot be opened -> dangling symlink/junction. */
        if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) {
            if (is_dangling_out) *is_dangling_out = true;
        }
        return false;
    }

    wchar_t wfinal[MAX_PATH * 2];
    DWORD len = GetFinalPathNameByHandleW(h, wfinal, (DWORD)ROSIE_ARRAY_LEN(wfinal), VOLUME_NAME_DOS);
    CloseHandle(h);
    if (len == 0u || len >= (DWORD)ROSIE_ARRAY_LEN(wfinal)) return false;

    const wchar_t *clean = wfinal;
    if (wcsncmp(clean, L"\\\\?\\UNC\\", 8) == 0) {
        /* Convert \\?\UNC\server\share -> \\server\share */
        wfinal[6] = L'\\';
        clean = wfinal + 6;
    } else if (wcsncmp(clean, L"\\\\?\\", 4) == 0) {
        clean = wfinal + 4;
    }

    if (!win32_wide_to_utf8(clean, out, (int)out_cap)) return false;
    strip_trailing_seps(out);
    return true;
}

static bool canonicalize_path(const char *input, char *out, size_t out_cap) {
    if (!input || !*input || !out || out_cap == 0u) return false;
    out[0] = '\0';

    /* Reject raw '..' segments in non-existent tails by scanning parent walk cleanly. */
    char abs_buf[ROSIE_CANON_MAX];
    if (!_fullpath(abs_buf, input, sizeof(abs_buf))) return false;
    strip_trailing_seps(abs_buf);

    /* Also check if raw input contained '..' attempting traversal on non-existent components. */
    bool dangling = false;
    if (win32_resolve_existing(abs_buf, out, out_cap, &dangling)) {
        return true;
    }
    if (dangling) return false;

    /* Walk up to nearest existing parent; reject '..' in raw non-existent tail components. */
    char work[ROSIE_CANON_MAX];
    rosie_strlcpy(work, input, sizeof(work));
    if (!rosie_fs_is_abs(work)) {
        /* Anchor relative path against CWD before popping components. */
        char cwd[ROSIE_CANON_MAX];
        if (!_fullpath(cwd, ".", sizeof(cwd))) return false;
        strip_trailing_seps(cwd);
        int wrote = snprintf(work, sizeof(work), "%s\\%s", cwd, input);
        if (wrote < 0 || (size_t)wrote >= sizeof(work)) return false;
    }
    strip_trailing_seps(work);

    char tail[ROSIE_TAIL_MAX_DEPTH][256];
    size_t tail_count = 0u;
    char base[ROSIE_CANON_MAX] = {0};

    for (;;) {
        if (win32_resolve_existing(work, base, sizeof(base), &dangling)) {
            break;
        }
        if (dangling) return false;

        char *sep = NULL;
        for (char *q = work; *q; q++) {
            if (is_path_sep(*q)) sep = q;
        }
        if (!sep) {
            /* Reached drive/root without existing ancestor -> fall back to _fullpath. */
            rosie_strlcpy(base, abs_buf, sizeof(base));
            tail_count = 0u;
            break;
        }

        const char *comp = sep + 1;
        if (strcmp(comp, "..") == 0) return false;
        if (comp[0] != '\0' && strcmp(comp, ".") != 0) {
            if (tail_count >= ROSIE_TAIL_MAX_DEPTH) return false;
            rosie_strlcpy(tail[tail_count++], comp, sizeof(tail[0]));
        }

        if (sep == work || (sep == work + 2 && work[1] == ':')) {
            sep[1] = '\0';
            if (win32_resolve_existing(work, base, sizeof(base), &dangling)) break;
            if (dangling) return false;
            rosie_strlcpy(base, work, sizeof(base));
            break;
        }
        *sep = '\0';
        strip_trailing_seps(work);
    }

    RosieStr joined;
    rosie_str_init(&joined, 256u);
    rosie_str_append(&joined, base);
    for (size_t i = tail_count; i > 0u; i--) {
        if (joined.len > 0u && !is_path_sep(joined.data[joined.len - 1u])) {
            rosie_str_append_char(&joined, '\\');
        }
        rosie_str_append(&joined, tail[i - 1u]);
    }
    bool ok = joined.data && joined.len < out_cap;
    if (ok) {
        rosie_strlcpy(out, joined.data, out_cap);
        strip_trailing_seps(out);
    }
    rosie_str_clear(&joined);
    return ok;
}

static bool path_is_dir(const char *path) {
    wchar_t wpath[MAX_PATH * 2];
    if (!win32_utf8_to_wide(path, wpath, (int)ROSIE_ARRAY_LEN(wpath))) return false;
    DWORD attrs = GetFileAttributesW(wpath);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u;
}

#else /* POSIX */

static bool posix_is_symlink(const char *path) {
    struct stat st;
    if (lstat(path, &st) != 0) return false;
    return S_ISLNK(st.st_mode);
}

static bool canonicalize_path(const char *input, char *out, size_t out_cap) {
    if (!input || !*input || !out || out_cap == 0u) return false;
    out[0] = '\0';

    char work[ROSIE_CANON_MAX];
    if (input[0] == '/') {
        if (strlen(input) >= sizeof(work)) return false;
        rosie_strlcpy(work, input, sizeof(work));
    } else {
        char cwd[ROSIE_CANON_MAX];
        if (!getcwd(cwd, sizeof(cwd))) return false;
        int n = snprintf(work, sizeof(work), "%s/%s", cwd, input);
        if (n < 0 || (size_t)n >= sizeof(work)) return false;
    }
    strip_trailing_seps(work);

    /* Fast path: full path exists on disk -> kernel realpath() resolves all symlinks & '..'. */
    char resolved[PATH_MAX];
    if (realpath(work, resolved) != NULL) {
        if (strlen(resolved) >= out_cap) return false;
        rosie_strlcpy(out, resolved, out_cap);
        strip_trailing_seps(out);
        return true;
    }

    /* If target itself is a dangling symlink, reject immediately. */
    if (posix_is_symlink(work)) return false;

    /* Walk up to nearest existing parent; reject '..' traversal or dangling symlinks along tail. */
    char tail[ROSIE_TAIL_MAX_DEPTH][256];
    size_t tail_count = 0u;
    char base[PATH_MAX] = {0};

    for (;;) {
        char *slash = strrchr(work, '/');
        if (!slash) return false;

        const char *comp = slash + 1;
        if (strcmp(comp, "..") == 0) {
            return false; /* Reject '..' traversal in non-existent components. */
        }
        if (comp[0] != '\0' && strcmp(comp, ".") != 0) {
            if (tail_count >= ROSIE_TAIL_MAX_DEPTH) return false;
            if (strlen(comp) >= sizeof(tail[0])) return false;
            rosie_strlcpy(tail[tail_count++], comp, sizeof(tail[0]));
        }

        if (slash == work) {
            work[1] = '\0';
        } else {
            *slash = '\0';
            strip_trailing_seps(work);
        }

        if (realpath(work, base) != NULL) {
            break;
        }
        /* Dangling symlink ancestor -> reject symlink escape. */
        if (posix_is_symlink(work)) return false;
        if (strcmp(work, "/") == 0) return false;
    }

    RosieStr joined;
    rosie_str_init(&joined, 256u);
    rosie_str_append(&joined, base);
    for (size_t i = tail_count; i > 0u; i--) {
        if (joined.len == 0u || joined.data[joined.len - 1u] != '/') {
            rosie_str_append_char(&joined, '/');
        }
        rosie_str_append(&joined, tail[i - 1u]);
    }
    bool ok = joined.data && joined.len < out_cap;
    if (ok) {
        rosie_strlcpy(out, joined.data, out_cap);
        strip_trailing_seps(out);
    }
    rosie_str_clear(&joined);
    return ok;
}

static bool path_is_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    return S_ISDIR(st.st_mode);
}

#endif

/* Check whether `canon_path` is equal to or strictly inside `canon_root` (no prefix collision). */
static bool path_is_within_root(const char *canon_path, const char *canon_root) {
    if (!canon_path || !*canon_path || !canon_root || !*canon_root) return false;
    char np[ROSIE_CANON_MAX];
    char nr[ROSIE_CANON_MAX];
#ifdef _WIN32
    bool fold = true;
#else
    bool fold = false;
#endif
    normalize_slashes(canon_path, np, sizeof(np), fold);
    normalize_slashes(canon_root, nr, sizeof(nr), fold);

    size_t rlen = strlen(nr);
    if (rlen == 1u && nr[0] == '/') return np[0] == '/';
    if (strncmp(np, nr, rlen) != 0) return false;
    return np[rlen] == '\0' || np[rlen] == '/';
}

static bool paths_equal(const char *a, const char *b) {
    char na[ROSIE_CANON_MAX];
    char nb[ROSIE_CANON_MAX];
#ifdef _WIN32
    bool fold = true;
#else
    bool fold = false;
#endif
    normalize_slashes(a, na, sizeof(na), fold);
    normalize_slashes(b, nb, sizeof(nb), fold);
    return strcmp(na, nb) == 0;
}

/* ---------- 3. Hard Global Sensitive-Path Deny-List ---------- */

/* Check if `norm_lc` (slash-normalized, lowercase) contains a full path segment `/seg` or `/seg/`. */
static bool has_path_segment(const char *norm_lc, const char *seg) {
    size_t slen = strlen(seg);
    const char *p = norm_lc;
    while ((p = strstr(p, seg)) != NULL) {
        bool left_ok  = (p == norm_lc) || (p[-1] == '/');
        bool right_ok = (p[slen] == '\0') || (p[slen] == '/');
        if (left_ok && right_ok) return true;
        p += 1;
    }
    return false;
}

bool rosie_authz_is_sensitive_path(const char *path) {
    if (!path || !*path) return false;
    size_t plen = strlen(path);
    char stack_norm[ROSIE_CANON_MAX];
    char *heap_norm = NULL;
    char *norm = stack_norm;
    size_t norm_cap = sizeof(stack_norm);
    if (plen >= sizeof(stack_norm)) {
        heap_norm = (char *)malloc(plen + 1u);
        if (!heap_norm) return true; /* Fail closed on OOM */
        norm = heap_norm;
        norm_cap = plen + 1u;
    }
    normalize_slashes(path, norm, norm_cap, true);

    bool sensitive = false;

    /* Directory / exact system path segments (never accessible even by owner). */
    static const char *const k_deny_segments[] = {
        ".ssh",
        ".gnupg",
        ".aws",
        ".kube",
        "keyrings"
    };
    for (size_t i = 0u; !sensitive && i < ROSIE_ARRAY_LEN(k_deny_segments); i++) {
        if (has_path_segment(norm, k_deny_segments[i])) sensitive = true;
    }

    /* Multi-segment / absolute system credential paths. */
    if (!sensitive &&
        (strstr(norm, "/.docker/config.json") != NULL ||
         strcmp(norm, "/etc/shadow") == 0 ||
         rosie_str_starts_with(norm, "/etc/shadow-") ||
         strcmp(norm, "/etc/gshadow") == 0 ||
         rosie_str_starts_with(norm, "/etc/gshadow-") ||
         strcmp(norm, "/etc/sudoers") == 0 ||
         rosie_str_starts_with(norm, "/etc/sudoers.") ||
         strcmp(norm, "/proc/self/environ") == 0 ||
         (rosie_str_starts_with(norm, "/proc/") && rosie_str_ends_with(norm, "/environ")))) {
        sensitive = true;
    }

    /* Password manager / browser credential stores anywhere in path. */
    static const char *const k_deny_substrings[] = {
        "bitwarden",
        "1password",
        "keepass"
    };
    for (size_t i = 0u; !sensitive && i < ROSIE_ARRAY_LEN(k_deny_substrings); i++) {
        if (strstr(norm, k_deny_substrings[i]) != NULL) sensitive = true;
    }

    /* Basename and suffix matches. */
    if (!sensitive) {
        const char *slash = strrchr(norm, '/');
        const char *base  = slash ? (slash + 1) : norm;

        if (strcmp(base, "login data") == 0 ||
            strcmp(base, "logins.json") == 0 ||
            strcmp(base, "key4.db") == 0 ||
            strcmp(base, "credentials.json") == 0 ||
            strcmp(base, ".env") == 0 ||
            rosie_str_starts_with(base, ".env.") ||
            strcmp(base, "id_rsa") == 0 ||
            rosie_str_starts_with(base, "id_rsa.") ||
            strcmp(base, "id_ed25519") == 0 ||
            rosie_str_starts_with(base, "id_ed25519.") ||
            strcmp(base, "id_ecdsa") == 0 ||
            rosie_str_starts_with(base, "id_ecdsa.") ||
            strcmp(base, "id_dsa") == 0 ||
            rosie_str_starts_with(base, "id_dsa.") ||
            strcmp(base, ".netrc") == 0 ||
            strcmp(base, ".git-credentials") == 0 ||
            strcmp(base, ".npmrc") == 0 ||
            strcmp(base, ".pypirc") == 0 ||
            strcmp(base, ".pgpass") == 0 ||
            strcmp(base, ".my.cnf") == 0 ||
            strcmp(base, "hosts.yml") == 0 ||
            strcmp(base, "audit.jsonl") == 0 ||
            strcmp(base, "speakers.json") == 0) {
            sensitive = true;
        }

        if (!sensitive &&
            (ascii_ends_with_ci(base, ".pem") ||
             ascii_ends_with_ci(base, ".key") ||
             ascii_ends_with_ci(base, ".p12") ||
             ascii_ends_with_ci(base, ".pfx") ||
             ascii_ends_with_ci(base, ".kdbx"))) {
            sensitive = true;
        }
    }

    free(heap_norm);
    return sensitive;
}

static bool is_sensitive_path(const char *path) {
    return rosie_authz_is_sensitive_path(path);
}

/* ---------- 4. `.access.toml` Directory Policy Walker ---------- */

static void parse_access_toml(const char *toml_path,
                              bool *deny_agent_out,
                              bool *locked_out,
                              bool *vis_private_out) {
    size_t len = 0u;
    char *raw = rosie_fs_read_file(toml_path, &len);
    if (!raw) return;

    char *line = raw;
    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char *p = rosie_str_trim_inplace(line);
        if (*p != '\0' && *p != '#' && *p != '[') {
            char *eq = strchr(p, '=');
            if (eq) {
                *eq = '\0';
                char *key = rosie_str_trim_inplace(p);
                char *val = rosie_str_trim_inplace(eq + 1);

                /* Strip quotes or inline `#` comment from value. */
                if (*val == '"' || *val == '\'') {
                    char q = *val++;
                    char *endq = strchr(val, q);
                    if (endq) *endq = '\0';
                } else {
                    char *hash = strchr(val, '#');
                    if (hash) *hash = '\0';
                    val = rosie_str_trim_inplace(val);
                }

                if (ascii_ieq(key, "deny_agent") &&
                    (ascii_ieq(val, "true") || strcmp(val, "1") == 0)) {
                    *deny_agent_out = true;
                } else if (ascii_ieq(key, "locked") &&
                           (ascii_ieq(val, "true") || strcmp(val, "1") == 0)) {
                    *locked_out = true;
                } else if (ascii_ieq(key, "visibility") && ascii_ieq(val, "private")) {
                    *vis_private_out = true;
                }
            }
        }
        line = nl ? (nl + 1) : NULL;
    }

    free(raw);
}

static RosieAuthzDecision walk_access_toml(const RosieAuthzCtx *ctx,
                                           const char *canon_target,
                                           const char *matched_root,
                                           bool in_everyone_root,
                                           bool *locked_hit_out,
                                           char *reason_out,
                                           size_t reason_cap) {
    char dir[ROSIE_CANON_MAX];
    if (path_is_dir(canon_target)) {
        rosie_strlcpy(dir, canon_target, sizeof(dir));
    } else {
        char *parent = rosie_fs_dirname(canon_target);
        if (!parent) {
            set_reason(reason_out, reason_cap, "failed to determine parent directory");
            return ROSIE_AUTHZ_DENY;
        }
        rosie_strlcpy(dir, parent, sizeof(dir));
        free(parent);
    }

    while (path_is_within_root(dir, matched_root)) {
        char *toml = rosie_fs_join(dir, ".access.toml");
        if (toml) {
            if (rosie_fs_exists(toml)) {
                bool deny_agent  = false;
                bool locked      = false;
                bool vis_private = false;
                parse_access_toml(toml, &deny_agent, &locked, &vis_private);
                if (deny_agent) {
                    free(toml);
                    set_reason(reason_out, reason_cap, "denied by .access.toml (deny_agent)");
                    return ROSIE_AUTHZ_DENY;
                }
                if (vis_private && in_everyone_root && ctx->role != ROSIE_ROLE_OWNER) {
                    free(toml);
                    set_reason(reason_out, reason_cap,
                               "denied by .access.toml (visibility=private in everyone/)");
                    return ROSIE_AUTHZ_DENY;
                }
                if (locked) {
                    *locked_hit_out = true;
                }
            }
            free(toml);
        }

        if (paths_equal(dir, matched_root)) break;
        char *next = rosie_fs_dirname(dir);
        if (!next || paths_equal(next, dir)) {
            free(next);
            break;
        }
        rosie_strlcpy(dir, next, sizeof(dir));
        free(next);
    }

    return ROSIE_AUTHZ_ALLOW;
}

/* ---------- 5. Hard C17 Path Jail Entrypoint ---------- */

typedef struct {
    char     root[ROSIE_CANON_MAX];
    uint32_t needed_cap;
    bool     is_everyone;
    bool     is_extra;
} AllowedRoot;

static void add_vault_subroot(AllowedRoot *roots,
                              size_t *count,
                              size_t max_roots,
                              const char *canon_data_dir,
                              const char *sub1,
                              const char *sub2,
                              uint32_t needed_cap,
                              bool is_everyone) {
    if (*count >= max_roots) return;
    char *joined = sub2
        ? rosie_fs_join3(canon_data_dir, sub1, sub2)
        : rosie_fs_join(canon_data_dir, sub1);
    if (!joined) return;

    char canon[ROSIE_CANON_MAX];
    if (canonicalize_path(joined, canon, sizeof(canon)) &&
        path_is_within_root(canon, canon_data_dir)) {
        rosie_strlcpy(roots[*count].root, canon, sizeof(roots[*count].root));
        roots[*count].needed_cap  = needed_cap;
        roots[*count].is_everyone = is_everyone;
        roots[*count].is_extra    = false;
        (*count)++;
    }
    free(joined);
}

RosieAuthzDecision rosie_authz_check_path(const RosieAuthzCtx *ctx,
                                          const char *path,
                                          RosieAuthzOp op,
                                          char *canon_out,
                                          size_t canon_cap,
                                          char *reason_out,
                                          size_t reason_cap) {
    if (canon_out && canon_cap > 0u) canon_out[0] = '\0';

    if (!ctx || !path || !*path) {
        set_reason(reason_out, reason_cap, "invalid authz context or empty path");
        return ROSIE_AUTHZ_DENY;
    }

    /* 1. Sandbox and Contact roles have zero filesystem access. */
    if (ctx->role == ROSIE_ROLE_SANDBOX || ctx->role == ROSIE_ROLE_CONTACT) {
        set_reason(reason_out, reason_cap, "role has no filesystem access");
        return ROSIE_AUTHZ_DENY;
    }

    /* 2. Canonicalize target (resolves symlinks, rejects dangling symlinks & '..' tail). */
    char canon[ROSIE_CANON_MAX];
    if (!canonicalize_path(path, canon, sizeof(canon))) {
        set_reason(reason_out, reason_cap, "path canonicalization failed or traversal/symlink rejected");
        return ROSIE_AUTHZ_DENY;
    }

    /* 3. Hard global sensitive-path deny-list (ALWAYS DENY, even for owner). */
    if (is_sensitive_path(canon) || is_sensitive_path(path)) {
        set_reason(reason_out, reason_cap, "sensitive path hard-denied");
        return ROSIE_AUTHZ_DENY;
    }

    /* 4. Canonicalize vault root and build role-authorized root list. */
    if (ctx->data_dir[0] == '\0') {
        set_reason(reason_out, reason_cap, "missing data_dir in authz context");
        return ROSIE_AUTHZ_DENY;
    }
    char canon_data[ROSIE_CANON_MAX];
    if (!canonicalize_path(ctx->data_dir, canon_data, sizeof(canon_data))) {
        set_reason(reason_out, reason_cap, "invalid data_dir");
        return ROSIE_AUTHZ_DENY;
    }

    AllowedRoot roots[12];
    size_t root_count = 0u;

    if (identity_id_is_safe(ctx->identity_id)) {
        add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                          canon_data, "files", ctx->identity_id,
                          ROSIE_CAP_FILES_PRIVATE, false);
        /* Map owner alias ("You" <-> "owner") cleanly for owner-role contexts. */
        const char *canon_id = rosie_authz_canon_identity(ctx->identity_id, ctx->role);
        if (canon_id[0] && !rosie_str_ieq(canon_id, ctx->identity_id) &&
            identity_id_is_safe(canon_id)) {
            add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                              canon_data, "files", canon_id,
                              ROSIE_CAP_FILES_PRIVATE, false);
        } else if (ctx->role == ROSIE_ROLE_OWNER && rosie_str_ieq(ctx->identity_id, "owner")) {
            add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                              canon_data, "files", "You",
                              ROSIE_CAP_FILES_PRIVATE, false);
        }
    }
    add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                      canon_data, "files", "everyone",
                      ROSIE_CAP_FILES_EVERYONE, true);

    if (ctx->role == ROSIE_ROLE_OWNER) {
        add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                          canon_data, "meetings", NULL,
                          ROSIE_CAP_MEETINGS, false);
        add_vault_subroot(roots, &root_count, ROSIE_ARRAY_LEN(roots),
                          canon_data, "chats", NULL,
                          ROSIE_CAP_CHAT, false);

        size_t extra_n = ctx->extra_root_count;
        if (extra_n > ROSIE_ARRAY_LEN(ctx->extra_allowed_roots)) {
            extra_n = ROSIE_ARRAY_LEN(ctx->extra_allowed_roots);
        }
        for (size_t i = 0u; i < extra_n && root_count < ROSIE_ARRAY_LEN(roots); i++) {
            if (ctx->extra_allowed_roots[i][0] == '\0') continue;
            char extra_canon[ROSIE_CANON_MAX];
            if (canonicalize_path(ctx->extra_allowed_roots[i], extra_canon, sizeof(extra_canon))) {
                rosie_strlcpy(roots[root_count].root, extra_canon, sizeof(roots[root_count].root));
                roots[root_count].needed_cap  = (op == ROSIE_OP_READ) ? ROSIE_CAP_OS_READ : ROSIE_CAP_OS_WRITE;
                roots[root_count].is_everyone = false;
                roots[root_count].is_extra    = true;
                root_count++;
            }
        }
    }

    /* 5. Match target against authorized roots (prefer longest matching root). */
    const AllowedRoot *matched = NULL;
    size_t best_len = 0u;
    for (size_t i = 0u; i < root_count; i++) {
        if (path_is_within_root(canon, roots[i].root)) {
            size_t rlen = strlen(roots[i].root);
            if (!matched || rlen > best_len) {
                matched  = &roots[i];
                best_len = rlen;
            }
        }
    }
    if (!matched) {
        set_reason(reason_out, reason_cap, "path outside authorized vault roots");
        return ROSIE_AUTHZ_DENY;
    }

    /* 6. Verify required capability bits for matched root and operation. */
    uint32_t req_cap = matched->needed_cap;
    if (op == ROSIE_OP_EXEC) req_cap |= ROSIE_CAP_TERMINAL;
    if ((ctx->caps_mask & req_cap) != req_cap) {
        set_reason(reason_out, reason_cap, "missing capability for path operation");
        return ROSIE_AUTHZ_DENY;
    }

    /* Prevent non-owner tampering with `.access.toml` policy files. */
    {
        char norm[ROSIE_CANON_MAX];
        normalize_slashes(canon, norm, sizeof(norm), true);
        const char *slash = strrchr(norm, '/');
        const char *base  = slash ? (slash + 1) : norm;
        if (strcmp(base, ".access.toml") == 0 && op != ROSIE_OP_READ && ctx->role != ROSIE_ROLE_OWNER) {
            set_reason(reason_out, reason_cap, "non-owner cannot modify .access.toml");
            return ROSIE_AUTHZ_DENY;
        }
    }

    /* 7. Walk `.access.toml` files from target up to matched root. */
    bool locked_hit = false;
    RosieAuthzDecision toml_dec = walk_access_toml(ctx, canon, matched->root,
                                                   matched->is_everyone, &locked_hit,
                                                   reason_out, reason_cap);
    if (toml_dec == ROSIE_AUTHZ_DENY) {
        return ROSIE_AUTHZ_DENY;
    }

    /* Write canonicalized path out now that hard denies have all passed. */
    if (canon_out && canon_cap > 0u) {
        rosie_strlcpy(canon_out, canon, canon_cap);
    }

    /* 8. Tier-2 elevation gates: locked folder, DELETE, or tainted non-read. */
    if (locked_hit && !ctx->tier2_confirmed) {
        set_reason(reason_out, reason_cap, "locked by .access.toml; Tier-2 confirmation required");
        return ROSIE_AUTHZ_NEEDS_TIER2;
    }
    if (op == ROSIE_OP_DELETE && !ctx->tier2_confirmed) {
        set_reason(reason_out, reason_cap, "file deletion requires Tier-2 confirmation");
        return ROSIE_AUTHZ_NEEDS_TIER2;
    }
    if (ctx->taint_untrusted && op != ROSIE_OP_READ && !ctx->tier2_confirmed) {
        set_reason(reason_out, reason_cap, "tainted non-read operation requires Tier-2 confirmation");
        return ROSIE_AUTHZ_NEEDS_TIER2;
    }

    set_reason(reason_out, reason_cap, "allowed");
    return ROSIE_AUTHZ_ALLOW;
}

/* ---------- 6. Executable Path Detection ---------- */

bool rosie_authz_is_executable_path(const char *path) {
    if (!path || !*path) return false;

    /* Inspect basename directly from the end of `path` (immune to path-length truncation). */
    size_t end = strlen(path);
    while (end > 0u && is_path_sep(path[end - 1u])) {
        end--;
    }
    if (end == 0u) return false;

    size_t start = end;
    while (start > 0u && !is_path_sep(path[start - 1u])) {
        start--;
    }
    const char *base = path + start;
    size_t base_len  = end - start;
    if (base_len == 0u) return false;

    static const char *const k_exec_exts[] = {
        ".exe", ".bat", ".cmd", ".ps1", ".vbs", ".msi",
        ".sh", ".appimage", ".desktop", ".command", ".app",
        ".lnk", ".hta", ".wsf", ".wsh", ".js", ".jse",
        ".scr", ".com", ".jar", ".reg", ".url", ".py"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_exec_exts); i++) {
        size_t elen = strlen(k_exec_exts[i]);
        /* Reject dotfiles that are literally just the extension (e.g. ".sh"). */
        if (base_len > elen) {
            const char *tail = base + (base_len - elen);
            bool match = true;
            for (size_t j = 0u; j < elen; j++) {
                if (ascii_tolower(tail[j]) != k_exec_exts[i][j]) {
                    match = false;
                    break;
                }
            }
            if (match) return true;
        }
    }
    return false;
}

/* ---------- 7. SHA-256 Hash-Chained Tamper-Evident Audit Log ---------- */

static const char *decision_name(RosieAuthzDecision d) {
    switch (d) {
    case ROSIE_AUTHZ_ALLOW:       return "allow";
    case ROSIE_AUTHZ_NEEDS_TIER2: return "needs_tier2";
    case ROSIE_AUTHZ_DENY:        return "deny";
    default:                      return "deny";
    }
}

/* Parse a canonical audit line:
 *   {"prev_hash":"<64hex>","hash":"<64hex>","payload":{...}}
 * Extracts pointers/lengths without allocating; returns false on any structural tamper. */
static bool parse_audit_line(const char *line,
                             size_t line_len,
                             char prev_hash_out[65],
                             char hash_out[65],
                             const char **payload_ptr_out,
                             size_t *payload_len_out) {
    static const char k_p1[] = "{\"prev_hash\":\"";
    static const char k_p2[] = "\",\"hash\":\"";
    static const char k_p3[] = "\",\"payload\":";
    const size_t n1 = sizeof(k_p1) - 1u;
    const size_t n2 = sizeof(k_p2) - 1u;
    const size_t n3 = sizeof(k_p3) - 1u;
    const size_t min_len = n1 + 64u + n2 + 64u + n3 + 2u + 1u; /* payload "{}" + outer '}' */

    if (!line || line_len < min_len) return false;
    if (memcmp(line, k_p1, n1) != 0) return false;

    const char *p_prev = line + n1;
    if (!is_valid_hex64(p_prev)) return false;
    if (memcmp(p_prev + 64u, k_p2, n2) != 0) return false;

    const char *p_hash = p_prev + 64u + n2;
    if (!is_valid_hex64(p_hash)) return false;
    if (memcmp(p_hash + 64u, k_p3, n3) != 0) return false;

    const char *p_payload = p_hash + 64u + n3;
    if (line[line_len - 1u] != '}') return false;
    size_t payload_len = (size_t)((line + line_len - 1u) - p_payload);
    if (payload_len < 2u || p_payload[0] != '{' || p_payload[payload_len - 1u] != '}') {
        return false;
    }

    memcpy(prev_hash_out, p_prev, 64u);
    prev_hash_out[64] = '\0';
    memcpy(hash_out, p_hash, 64u);
    hash_out[64] = '\0';
    *payload_ptr_out = p_payload;
    *payload_len_out = payload_len;
    return true;
}

static bool compute_entry_hash(const char prev_hash[65],
                               const char *payload,
                               size_t payload_len,
                               char hash_out[65]) {
    RosieStr msg;
    rosie_str_init(&msg, 65u + payload_len);
    bool ok = rosie_str_append_len(&msg, prev_hash, 64u) &&
              rosie_str_append_char(&msg, '|') &&
              rosie_str_append_len(&msg, payload, payload_len);
    if (ok) {
        rosie_sha256_hex((const uint8_t *)msg.data, msg.len, hash_out);
    }
    rosie_str_clear(&msg);
    return ok;
}

bool rosie_audit_append(const char *audit_path,
                        const RosieAuthzCtx *ctx,
                        const char *action,
                        const char *target,
                        RosieAuthzDecision decision,
                        const char *detail) {
    /* Incognito sessions suppress all audit disk writes. */
    if (ctx && ctx->incognito) return true;
    if (!audit_path || !*audit_path) return false;

    /* Ensure parent directory exists. */
    char *dir = rosie_fs_dirname(audit_path);
    if (dir) {
        rosie_fs_mkdir_p(dir);
        free(dir);
    }

    char prev_hash[65];
    rosie_strlcpy(prev_hash, ROSIE_GENESIS_HASH, sizeof(prev_hash));

#ifndef _WIN32
    int oflags = O_RDWR | O_CREAT | O_APPEND;
#  ifdef O_CLOEXEC
    oflags |= O_CLOEXEC;
#  endif
#  ifdef O_NOFOLLOW
    oflags |= O_NOFOLLOW;
#  endif
    int fd = -1;
    do {
        fd = open(audit_path, oflags, (mode_t)0600);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(fd, F_GETFD);
        if (fl >= 0) (void)fcntl(fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif

    while (flock(fd, LOCK_EX) != 0) {
        if (errno == EINTR) continue;
        close(fd);
        return false;
    }

    RosieStr existing_buf;
    rosie_str_init(&existing_buf, 1024u);
    bool read_ok = true;
    if (lseek(fd, 0, SEEK_SET) != (off_t)-1) {
        char chunk[4096];
        for (;;) {
            ssize_t nr = read(fd, chunk, sizeof(chunk));
            if (nr < 0) {
                if (errno == EINTR) continue;
                read_ok = false;
                break;
            }
            if (nr == 0) break;
            if (!rosie_str_append_len(&existing_buf, chunk, (size_t)nr)) {
                read_ok = false;
                break;
            }
        }
    } else {
        read_ok = false;
    }

    if (!read_ok) {
        rosie_str_clear(&existing_buf);
        (void)flock(fd, LOCK_UN);
        close(fd);
        return false;
    }

    const char *existing = existing_buf.data;
    size_t existing_len  = existing_buf.len;
    if (existing && existing_len > 0u) {
        /* Find last non-empty line to extract its `hash`. */
        size_t end = existing_len;
        while (end > 0u && (existing[end - 1u] == '\n' || existing[end - 1u] == '\r')) {
            end--;
        }
        if (end > 0u) {
            size_t start = end;
            while (start > 0u && existing[start - 1u] != '\n') {
                start--;
            }
            char dummy_prev[65];
            char last_hash[65];
            const char *dummy_pl = NULL;
            size_t dummy_pl_len  = 0u;
            if (!parse_audit_line(existing + start, end - start,
                                  dummy_prev, last_hash, &dummy_pl, &dummy_pl_len)) {
                rosie_str_clear(&existing_buf);
                (void)flock(fd, LOCK_UN);
                close(fd);
                return false; /* Refuse to chain onto a corrupted log tail. */
            }
            rosie_strlcpy(prev_hash, last_hash, sizeof(prev_hash));
        }
    }

    /* Build deterministic JSON payload. */
    RosieStr payload;
    rosie_str_init(&payload, 256u);
    int64_t ts = rosie_time_wall_secs();
    const char *id_str   = (ctx && ctx->identity_id[0]) ? ctx->identity_id : "anonymous";
    const char *role_str = ctx ? rosie_role_name(ctx->role) : "sandbox";

    bool ok = rosie_str_append_fmt(&payload, "{\"ts\":%lld,\"id\":\"", (long long)ts) &&
              rosie_json_append_escaped(&payload, id_str) &&
              rosie_str_append(&payload, "\",\"role\":\"") &&
              rosie_json_append_escaped(&payload, role_str) &&
              rosie_str_append(&payload, "\",\"action\":\"") &&
              rosie_json_append_escaped(&payload, action ? action : "") &&
              rosie_str_append(&payload, "\",\"target\":\"") &&
              rosie_json_append_escaped(&payload, target ? target : "") &&
              rosie_str_append(&payload, "\",\"decision\":\"") &&
              rosie_json_append_escaped(&payload, decision_name(decision)) &&
              rosie_str_append(&payload, "\",\"detail\":\"") &&
              rosie_json_append_escaped(&payload, detail ? detail : "") &&
              rosie_str_append(&payload, "\"}");

    char entry_hash[65] = {0};
    if (ok) {
        ok = compute_entry_hash(prev_hash, payload.data, payload.len, entry_hash);
    }

    RosieStr line;
    rosie_str_init(&line, payload.len + 200u);
    if (ok && existing && existing_len > 0u && existing[existing_len - 1u] != '\n') {
        ok = rosie_str_append_char(&line, '\n');
    }
    if (ok) {
        ok = rosie_str_append(&line, "{\"prev_hash\":\"") &&
             rosie_str_append_len(&line, prev_hash, 64u) &&
             rosie_str_append(&line, "\",\"hash\":\"") &&
             rosie_str_append_len(&line, entry_hash, 64u) &&
             rosie_str_append(&line, "\",\"payload\":") &&
             rosie_str_append_len(&line, payload.data, payload.len) &&
             rosie_str_append(&line, "}\n");
    }

    bool wrote = ok;
    if (wrote) {
        size_t sent = 0u;
        while (sent < line.len) {
            ssize_t nw = write(fd, line.data + sent, line.len - sent);
            if (nw < 0) {
                if (errno == EINTR) continue;
                wrote = false;
                break;
            }
            if (nw == 0) {
                wrote = false;
                break;
            }
            sent += (size_t)nw;
        }
        if (wrote && fsync(fd) != 0 && errno != EINVAL && errno != EROFS) {
            wrote = false;
        }
    }

    rosie_str_clear(&line);
    rosie_str_clear(&payload);
    rosie_str_clear(&existing_buf);
    (void)flock(fd, LOCK_UN);
    if (close(fd) != 0) wrote = false;
    return wrote;
#else
    size_t existing_len = 0u;
    char *existing = rosie_fs_read_file(audit_path, &existing_len);
    if (existing && existing_len > 0u) {
        /* Find last non-empty line to extract its `hash`. */
        size_t end = existing_len;
        while (end > 0u && (existing[end - 1u] == '\n' || existing[end - 1u] == '\r')) {
            end--;
        }
        if (end > 0u) {
            size_t start = end;
            while (start > 0u && existing[start - 1u] != '\n') {
                start--;
            }
            char dummy_prev[65];
            char last_hash[65];
            const char *dummy_pl = NULL;
            size_t dummy_pl_len  = 0u;
            if (!parse_audit_line(existing + start, end - start,
                                  dummy_prev, last_hash, &dummy_pl, &dummy_pl_len)) {
                free(existing);
                return false; /* Refuse to chain onto a corrupted log tail. */
            }
            rosie_strlcpy(prev_hash, last_hash, sizeof(prev_hash));
        }
    }

    /* Build deterministic JSON payload. */
    RosieStr payload;
    rosie_str_init(&payload, 256u);
    int64_t ts = rosie_time_wall_secs();
    const char *id_str   = (ctx && ctx->identity_id[0]) ? ctx->identity_id : "anonymous";
    const char *role_str = ctx ? rosie_role_name(ctx->role) : "sandbox";

    bool ok = rosie_str_append_fmt(&payload, "{\"ts\":%lld,\"id\":\"", (long long)ts) &&
              rosie_json_append_escaped(&payload, id_str) &&
              rosie_str_append(&payload, "\",\"role\":\"") &&
              rosie_json_append_escaped(&payload, role_str) &&
              rosie_str_append(&payload, "\",\"action\":\"") &&
              rosie_json_append_escaped(&payload, action ? action : "") &&
              rosie_str_append(&payload, "\",\"target\":\"") &&
              rosie_json_append_escaped(&payload, target ? target : "") &&
              rosie_str_append(&payload, "\",\"decision\":\"") &&
              rosie_json_append_escaped(&payload, decision_name(decision)) &&
              rosie_str_append(&payload, "\",\"detail\":\"") &&
              rosie_json_append_escaped(&payload, detail ? detail : "") &&
              rosie_str_append(&payload, "\"}");

    char entry_hash[65] = {0};
    if (ok) {
        ok = compute_entry_hash(prev_hash, payload.data, payload.len, entry_hash);
    }

    RosieStr out;
    rosie_str_init(&out, existing_len + payload.len + 200u);
    if (ok && existing && existing_len > 0u) {
        ok = rosie_str_append_len(&out, existing, existing_len);
        if (ok && existing[existing_len - 1u] != '\n') {
            ok = rosie_str_append_char(&out, '\n');
        }
    }
    if (ok) {
        ok = rosie_str_append(&out, "{\"prev_hash\":\"") &&
             rosie_str_append_len(&out, prev_hash, 64u) &&
             rosie_str_append(&out, "\",\"hash\":\"") &&
             rosie_str_append_len(&out, entry_hash, 64u) &&
             rosie_str_append(&out, "\",\"payload\":") &&
             rosie_str_append_len(&out, payload.data, payload.len) &&
             rosie_str_append(&out, "}\n");
    }

    bool wrote = ok && rosie_fs_write_atomic(audit_path, out.data, out.len);

    rosie_str_clear(&out);
    rosie_str_clear(&payload);
    free(existing);
    return wrote;
#endif
}

bool rosie_audit_verify_file(const char *audit_path,
                             size_t *entries_out,
                             size_t *bad_line_out) {
    if (entries_out)  *entries_out  = 0u;
    if (bad_line_out) *bad_line_out = 0u;
    if (!audit_path || !*audit_path) return false;

    size_t len = 0u;
    char *raw = rosie_fs_read_file(audit_path, &len);
    if (!raw) return false;

    char expected_prev[65];
    rosie_strlcpy(expected_prev, ROSIE_GENESIS_HASH, sizeof(expected_prev));

    size_t line_no = 0u;
    size_t pos     = 0u;
    bool   ok      = true;

    while (pos < len) {
        size_t start = pos;
        while (pos < len && raw[pos] != '\n') pos++;
        size_t line_end = pos;
        if (pos < len && raw[pos] == '\n') pos++;

        /* Strip optional '\r' from CRLF line endings. */
        if (line_end > start && raw[line_end - 1u] == '\r') {
            line_end--;
        }

        line_no++;
        size_t line_len = line_end - start;

        char line_prev[65];
        char line_hash[65];
        const char *payload_ptr = NULL;
        size_t payload_len      = 0u;

        if (!parse_audit_line(raw + start, line_len,
                              line_prev, line_hash, &payload_ptr, &payload_len)) {
            ok = false;
            if (bad_line_out) *bad_line_out = line_no;
            break;
        }

        if (!rosie_ct_memeq(line_prev, expected_prev, 64u)) {
            ok = false;
            if (bad_line_out) *bad_line_out = line_no;
            break;
        }

        char computed[65];
        if (!compute_entry_hash(line_prev, payload_ptr, payload_len, computed) ||
            !rosie_ct_memeq(computed, line_hash, 64u)) {
            ok = false;
            if (bad_line_out) *bad_line_out = line_no;
            break;
        }

        rosie_strlcpy(expected_prev, line_hash, sizeof(expected_prev));
        if (entries_out) *entries_out = line_no;
    }

    free(raw);
    return ok;
}
