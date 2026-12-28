/* Pure C17 Portable 3-Layer Cross-Platform OS Actions & Verified Deep-Link Registry.
 *
 * ZERO GLib / GTK / Wayland / extra link dependencies.
 * Portable across Linux GCC, Windows MinGW (`x86_64-w64-mingw32-gcc`), and macOS.
 */
#ifndef _WIN32
  #ifdef __linux__
    #ifndef _GNU_SOURCE
      #define _GNU_SOURCE
    #endif
  #endif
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

#include "core/rosie_os_actions.h"

#include <ctype.h>
#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #include <windows.h>
  #include <shellapi.h>
#else
  #include <dirent.h>
  #include <fcntl.h>
  #include <poll.h>
  #include <signal.h>
  #include <sys/stat.h>
  #ifdef __linux__
    #include <sys/syscall.h>
  #endif
  #include <sys/types.h>
  #include <sys/wait.h>
  #include <unistd.h>
#endif

#define ROSIE_OS_MAX_COPY_TIER1_BYTES (250ULL * 1024ULL * 1024ULL)
#define ROSIE_OS_COPY_CHUNK_BYTES     65536u
#define ROSIE_OS_DEFAULT_TIMEOUT_MS   15000
#define ROSIE_OS_VERIFY_POLLS         3
#define ROSIE_OS_VERIFY_POLL_MS       500u
#define ROSIE_OS_CANON_CAP            1024u

/* ---------- Small Portable String & Path Helpers ---------- */

static char ascii_tolower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (ascii_tolower_ch(*a) != ascii_tolower_ch(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool ascii_icontains(const char *haystack, const char *needle) {
    if (!haystack || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = haystack; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               ascii_tolower_ch(p[i]) == ascii_tolower_ch(needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool is_sep_ch(char c) {
    return c == '/' || c == '\\';
}

static const char *path_basename_ptr(const char *path) {
    if (!path) return "";
    const char *base = path;
    for (const char *p = path; *p; p++) {
        if (is_sep_ch(*p) && p[1] != '\0') {
            base = p + 1;
        }
    }
    return base;
}

static void strip_trailing_seps_buf(char *p) {
    if (!p || !*p) return;
    size_t len = strlen(p);
    while (len > 1u && is_sep_ch(p[len - 1u])) {
#ifdef _WIN32
        if (len == 3u && p[1] == ':') break;
#endif
        p[--len] = '\0';
    }
}

static bool paths_same_canon(const char *a, const char *b) {
    if (!a || !b) return false;
#ifdef _WIN32
    while (*a && *b) {
        char ca = (*a == '\\') ? '/' : ascii_tolower_ch(*a);
        char cb = (*b == '\\') ? '/' : ascii_tolower_ch(*b);
        if (ca != cb) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
#else
    return strcmp(a, b) == 0;
#endif
}

static void result_init(RosieOsActionResult *res) {
    if (!res) return;
    memset(res, 0, sizeof(*res));
    res->ok        = false;
    res->authz     = ROSIE_AUTHZ_DENY;
    res->exit_code = -1;
}

static void set_err(RosieOsActionResult *res, const char *msg) {
    if (!res) return;
    rosie_strlcpy(res->error, msg ? msg : "", sizeof(res->error));
}

static void host_sleep(const RosieOsActions *oa, uint32_t ms) {
    if (oa && oa->host && oa->host->sleep_ms) {
        oa->host->sleep_ms(oa->host_ctx, ms);
    } else {
        rosie_sleep_ms(ms);
    }
}

static void audit_action(const RosieOsActions *oa,
                         const RosieAuthzCtx *authz,
                         const char *action,
                         const char *target,
                         RosieAuthzDecision dec,
                         const char *detail) {
    if (!oa || oa->audit_path[0] == '\0') return;
    (void)rosie_audit_append(oa->audit_path, authz, action, target, dec, detail);
}

#ifdef _WIN32
static bool win32_to_wide(const char *utf8, wchar_t *out, int out_cap) {
    if (!utf8 || !out || out_cap <= 0) return false;
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out, out_cap);
    return n > 0 && n <= out_cap;
}

static bool win32_from_wide(const wchar_t *wide, char *out, int out_cap) {
    if (!wide || !out || out_cap <= 0) return false;
    int n = WideCharToMultiByte(CP_UTF8, 0, wide, -1, out, out_cap, NULL, NULL);
    return n > 0 && n <= out_cap;
}
#endif

/* ---------- 1. Semantic Deep-Link Enum ---------- */

typedef struct {
    RosieDeepLinkId id;
    const char     *canonical;
    const char     *alias;
} DeepLinkNameEntry;

static const DeepLinkNameEntry k_deeplink_names[] = {
    { ROSIE_DL_SETTINGS_WIFI,      "settings.wifi",      "settings.wi-fi"    },
    { ROSIE_DL_SETTINGS_BLUETOOTH, "settings.bluetooth", NULL                },
    { ROSIE_DL_SETTINGS_SOUND,     "settings.sound",     "settings.audio"    },
    { ROSIE_DL_SETTINGS_DISPLAY,   "settings.display",   "settings.displays" },
    { ROSIE_DL_SETTINGS_POWER,     "settings.power",     "settings.battery"  },
    { ROSIE_DL_SETTINGS_STORAGE,   "settings.storage",   NULL                },
    { ROSIE_DL_SETTINGS_APPS,      "settings.apps",      NULL                },
    { ROSIE_DL_SETTINGS_PRIVACY,   "settings.privacy",   NULL                },
    { ROSIE_DL_SETTINGS_UPDATES,   "settings.updates",   "settings.update"   },
    { ROSIE_DL_SETTINGS_KEYBOARD,  "settings.keyboard",  NULL                },
    { ROSIE_DL_EDITOR_OPEN_LINE,   "editor.open_line",   "editor.open-line"  }
};

RosieDeepLinkId rosie_os_parse_deeplink(const char *semantic_id) {
    if (!semantic_id || !*semantic_id) return ROSIE_DL_NONE;
    char buf[96];
    rosie_strlcpy(buf, semantic_id, sizeof(buf));
    char *trimmed = rosie_str_trim_inplace(buf);
    if (!*trimmed) return ROSIE_DL_NONE;

    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_deeplink_names); i++) {
        if (ascii_ieq(trimmed, k_deeplink_names[i].canonical) ||
            (k_deeplink_names[i].alias && ascii_ieq(trimmed, k_deeplink_names[i].alias))) {
            return k_deeplink_names[i].id;
        }
    }
    return ROSIE_DL_NONE;
}

const char *rosie_os_deeplink_name(RosieDeepLinkId id) {
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_deeplink_names); i++) {
        if (k_deeplink_names[i].id == id) {
            return k_deeplink_names[i].canonical;
        }
    }
    return "none";
}

/* ---------- 2. Localized Known Folders ---------- */

#if !defined(_WIN32) && !defined(__APPLE__)
/* Parse ~/.config/user-dirs.dirs (or $XDG_CONFIG_HOME/user-dirs.dirs) for `xdg_key`.
 * Expands leading `$HOME` or `${HOME}` and preserves UTF-8 folder names verbatim. */
static bool linux_parse_user_dirs(const char *home,
                                  const char *xdg_key,
                                  char *out,
                                  size_t cap) {
    if (!home || !*home || !xdg_key || !out || cap == 0u) return false;

    const char *xdg_cfg = rosie_env("XDG_CONFIG_HOME");
    char *dirs_path = (xdg_cfg && *xdg_cfg)
        ? rosie_fs_join(xdg_cfg, "user-dirs.dirs")
        : rosie_fs_join3(home, ".config", "user-dirs.dirs");
    if (!dirs_path) return false;

    size_t len = 0u;
    char *raw = rosie_fs_read_file(dirs_path, &len);
    free(dirs_path);
    if (!raw) return false;

    size_t key_len = strlen(xdg_key);
    bool found = false;
    char *line = raw;

    while (line && *line) {
        char *nl = strchr(line, '\n');
        if (nl) *nl = '\0';

        char *p = rosie_str_trim_inplace(line);
        if (*p != '#' && strncmp(p, xdg_key, key_len) == 0 && p[key_len] == '=') {
            char *val = p + key_len + 1;
            char unquoted[ROSIE_OS_CANON_CAP];
            size_t u = 0u;

            if (*val == '"') {
                val++;
                while (*val && *val != '"' && u + 1u < sizeof(unquoted)) {
                    if (*val == '\\' && val[1] != '\0') {
                        val++;
                    }
                    unquoted[u++] = *val++;
                }
            } else {
                while (*val && u + 1u < sizeof(unquoted)) {
                    unquoted[u++] = *val++;
                }
            }
            unquoted[u] = '\0';

            /* Expand leading $HOME or ${HOME} while preserving localized UTF-8 tail. */
            const char *rest = NULL;
            if (strncmp(unquoted, "$HOME", 5) == 0 &&
                (unquoted[5] == '\0' || unquoted[5] == '/')) {
                rest = unquoted + 5;
            } else if (strncmp(unquoted, "${HOME}", 7) == 0 &&
                       (unquoted[7] == '\0' || unquoted[7] == '/')) {
                rest = unquoted + 7;
            }

            if (rest) {
                char hbuf[ROSIE_OS_CANON_CAP];
                rosie_strlcpy(hbuf, home, sizeof(hbuf));
                strip_trailing_seps_buf(hbuf);
                int n = snprintf(out, cap, "%s%s", hbuf, rest);
                if (n > 0 && (size_t)n < cap) {
                    strip_trailing_seps_buf(out);
                    found = true;
                }
            } else if (unquoted[0] == '/') {
                if (strlen(unquoted) < cap) {
                    rosie_strlcpy(out, unquoted, cap);
                    strip_trailing_seps_buf(out);
                    found = true;
                }
            }
            if (found) break;
        }
        line = nl ? (nl + 1) : NULL;
    }

    free(raw);
    return found;
}
#endif

#ifdef _WIN32
/* Dynamic shell32/ole32 KnownFolder lookup with zero extra linker flags required. */
typedef struct {
    unsigned long  Data1;
    unsigned short Data2;
    unsigned short Data3;
    unsigned char  Data4[8];
} RosieWinGuid;

typedef HRESULT (WINAPI *RosieSHGetKnownFolderPathFn)(const RosieWinGuid *rfid,
                                                      DWORD dwFlags,
                                                      HANDLE hToken,
                                                      PWSTR *ppszPath);
typedef void (WINAPI *RosieCoTaskMemFreeFn)(void *pv);

static bool win32_known_folder(RosieKnownDir kind, char *out, size_t cap) {
    static const RosieWinGuid k_guids[] = {
        /* HOME / Profile:   {5E6C858F-0E22-4760-9AFE-EA3317B67173} */
        { 0x5E6C858Fu, 0x0E22u, 0x4760u, { 0x9Au, 0xFEu, 0xEAu, 0x33u, 0x17u, 0xB6u, 0x71u, 0x73u } },
        /* Desktop:          {B4BFCC3A-DB2C-424C-B029-7FE99A87C641} */
        { 0xB4BFCC3Au, 0xDB2Cu, 0x424Cu, { 0xB0u, 0x29u, 0x7Fu, 0xE9u, 0x9Au, 0x87u, 0xC6u, 0x41u } },
        /* Downloads:        {374DE290-123F-4565-9164-39C4925E467B} */
        { 0x374DE290u, 0x123Fu, 0x4565u, { 0x91u, 0x64u, 0x39u, 0xC4u, 0x92u, 0x5Eu, 0x46u, 0x7Bu } },
        /* Documents:        {FDD39AD0-238F-46AF-ADB4-6C85480369C7} */
        { 0xFDD39AD0u, 0x238Fu, 0x46AFu, { 0xADu, 0xB4u, 0x6Cu, 0x85u, 0x48u, 0x03u, 0x69u, 0xC7u } },
        /* Pictures:         {33E28130-4E1E-4676-835A-98395C3BC3BB} */
        { 0x33E28130u, 0x4E1Eu, 0x4676u, { 0x83u, 0x5Au, 0x98u, 0x39u, 0x5Cu, 0x3Bu, 0xC3u, 0xBBu } },
        /* Music:            {4BD8D571-6D19-48D3-BE97-422220080E43} */
        { 0x4BD8D571u, 0x6D19u, 0x48D3u, { 0xBEu, 0x97u, 0x42u, 0x22u, 0x20u, 0x08u, 0x0Eu, 0x43u } }
    };

    size_t idx = (size_t)kind;
    if (idx >= ROSIE_ARRAY_LEN(k_guids)) return false;

    HMODULE h_shell = LoadLibraryA("shell32.dll");
    HMODULE h_ole   = LoadLibraryA("ole32.dll");
    bool ok = false;

    if (h_shell && h_ole) {
        FARPROC p_get  = GetProcAddress(h_shell, "SHGetKnownFolderPath");
        FARPROC p_free = GetProcAddress(h_ole, "CoTaskMemFree");
        if (p_get && p_free) {
            RosieSHGetKnownFolderPathFn fn_get  = NULL;
            RosieCoTaskMemFreeFn        fn_free = NULL;
            memcpy(&fn_get, &p_get, sizeof(fn_get));
            memcpy(&fn_free, &p_free, sizeof(fn_free));

            PWSTR wpath = NULL;
            if (SUCCEEDED(fn_get(&k_guids[idx], 0u, NULL, &wpath)) && wpath) {
                ok = win32_from_wide(wpath, out, (int)cap);
                fn_free(wpath);
            }
        }
    }
    if (h_ole)   FreeLibrary(h_ole);
    if (h_shell) FreeLibrary(h_shell);
    return ok;
}
#endif

bool rosie_os_known_dir(RosieKnownDir kind, char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';

    static const char *const k_defaults[] = {
        "",
        "Desktop",
        "Downloads",
        "Documents",
        "Pictures",
        "Music"
    };
    size_t idx = (size_t)kind;
    if (idx >= ROSIE_ARRAY_LEN(k_defaults)) return false;

#ifdef _WIN32
    if (win32_known_folder(kind, out, cap)) {
        strip_trailing_seps_buf(out);
        return true;
    }
    const char *home = rosie_env("USERPROFILE");
    if (!home || !*home) home = rosie_env("HOME");
    if (!home || !*home) return false;
    if (kind == ROSIE_KDIR_HOME) {
        if (strlen(home) >= cap) return false;
        rosie_strlcpy(out, home, cap);
        strip_trailing_seps_buf(out);
        return true;
    }
    char *joined = rosie_fs_join(home, k_defaults[idx]);
    if (!joined) return false;
    bool fit = strlen(joined) < cap;
    if (fit) rosie_strlcpy(out, joined, cap);
    free(joined);
    return fit;
#elif defined(__APPLE__)
    const char *home = rosie_env("HOME");
    if (!home || !*home) return false;
    if (kind == ROSIE_KDIR_HOME) {
        if (strlen(home) >= cap) return false;
        rosie_strlcpy(out, home, cap);
        strip_trailing_seps_buf(out);
        return true;
    }
    char *joined = rosie_fs_join(home, k_defaults[idx]);
    if (!joined) return false;
    bool fit = strlen(joined) < cap;
    if (fit) rosie_strlcpy(out, joined, cap);
    free(joined);
    return fit;
#else
    static const char *const k_xdg_keys[] = {
        NULL,
        "XDG_DESKTOP_DIR",
        "XDG_DOWNLOAD_DIR",
        "XDG_DOCUMENTS_DIR",
        "XDG_PICTURES_DIR",
        "XDG_MUSIC_DIR"
    };
    const char *home = rosie_env("HOME");
    if (!home || !*home) return false;
    if (kind == ROSIE_KDIR_HOME) {
        if (strlen(home) >= cap) return false;
        rosie_strlcpy(out, home, cap);
        strip_trailing_seps_buf(out);
        return true;
    }
    if (k_xdg_keys[idx] && linux_parse_user_dirs(home, k_xdg_keys[idx], out, cap)) {
        return true;
    }
    char *joined = rosie_fs_join(home, k_defaults[idx]);
    if (!joined) return false;
    bool fit = strlen(joined) < cap;
    if (fit) rosie_strlcpy(out, joined, cap);
    free(joined);
    return fit;
#endif
}

/* ---------- 3. Pure-C17 Terminal Adapter (14 terminals, ZERO `sh -c`) ---------- */

static bool term_push(RosieTerminalPlan *plan, const char *arg) {
    if (!plan || !arg) return false;
    if (plan->argc >= ROSIE_ARRAY_LEN(plan->argv_storage)) return false;
    if (strlen(arg) >= sizeof(plan->argv_storage[0])) return false;

    size_t idx = plan->argc++;
    rosie_strlcpy(plan->argv_storage[idx], arg, sizeof(plan->argv_storage[idx]));
    plan->argv[idx]        = plan->argv_storage[idx];
    plan->argv[plan->argc] = NULL;
    return true;
}

static bool term_push_kv(RosieTerminalPlan *plan, const char *prefix, const char *val) {
    char buf[256];
    int n = snprintf(buf, sizeof(buf), "%s%s", prefix, val);
    if (n < 0 || (size_t)n >= sizeof(buf)) return false;
    return term_push(plan, buf);
}

static bool term_push_cmd(RosieTerminalPlan *plan,
                          const char *const *cmd_argv,
                          size_t cmd_argc) {
    for (size_t i = 0u; i < cmd_argc; i++) {
        if (!cmd_argv || !cmd_argv[i]) return false;
        if (!term_push(plan, cmd_argv[i])) return false;
    }
    return true;
}

typedef enum {
    TERM_UNKNOWN = 0,
    TERM_KITTY,
    TERM_GHOSTTY,
    TERM_ALACRITTY,
    TERM_FOOT,
    TERM_WEZTERM,
    TERM_KONSOLE,
    TERM_GNOME_TERMINAL,
    TERM_XFCE4_TERMINAL,
    TERM_XTERM,
    TERM_TILIX,
    TERM_WT,
    TERM_PWSH,
    TERM_CMD,
    TERM_MACOS_TERMINAL,
    TERM_MACOS_ITERM
} TerminalKind;

static TerminalKind identify_terminal(const char *term_name) {
    if (!term_name || !*term_name) return TERM_UNKNOWN;
    const char *base = path_basename_ptr(term_name);

    if (ascii_ieq(base, "kitty"))          return TERM_KITTY;
    if (ascii_ieq(base, "ghostty"))        return TERM_GHOSTTY;
    if (ascii_ieq(base, "alacritty"))      return TERM_ALACRITTY;
    if (ascii_ieq(base, "foot"))           return TERM_FOOT;
    if (ascii_ieq(base, "wezterm") || ascii_ieq(base, "wezterm-gui")) return TERM_WEZTERM;
    if (ascii_ieq(base, "konsole"))        return TERM_KONSOLE;
    if (ascii_ieq(base, "gnome-terminal")) return TERM_GNOME_TERMINAL;
    if (ascii_ieq(base, "xfce4-terminal")) return TERM_XFCE4_TERMINAL;
    if (ascii_ieq(base, "xterm"))          return TERM_XTERM;
    if (ascii_ieq(base, "tilix"))          return TERM_TILIX;
    if (ascii_ieq(base, "wt.exe") || ascii_ieq(base, "wt")) return TERM_WT;
    if (ascii_ieq(base, "pwsh.exe") || ascii_ieq(base, "pwsh") ||
        ascii_ieq(base, "powershell.exe") || ascii_ieq(base, "powershell")) {
        return TERM_PWSH;
    }
    if (ascii_ieq(base, "cmd.exe") || ascii_ieq(base, "cmd")) return TERM_CMD;
    if (ascii_ieq(base, "Terminal.app") || ascii_ieq(base, "Terminal") ||
        ascii_ieq(base, "open")) {
        return TERM_MACOS_TERMINAL;
    }
    if (ascii_ieq(base, "iTerm.app") || ascii_ieq(base, "iTerm2") ||
        ascii_ieq(base, "iTerm")) {
        return TERM_MACOS_ITERM;
    }
    return TERM_UNKNOWN;
}

static bool str_has_pwsh_metachars(const char *s) {
    if (!s) return true;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || *p == ';' || *p == '|' || *p == '&' || *p == '`' ||
            *p == '$' || *p == '(' || *p == ')' || *p == '{' || *p == '}' ||
            *p == '<' || *p == '>' || *p == '"' || *p == '\'') {
            return true;
        }
    }
    return false;
}

static bool str_has_cmd_metachars(const char *s) {
    if (!s) return true;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || *p == '&' || *p == '|' || *p == '<' || *p == '>' ||
            *p == '^' || *p == '%' || *p == '!' || *p == '"' || *p == '(' ||
            *p == ')' || *p == '`') {
            return true;
        }
    }
    return false;
}

static bool term_push_pwsh_cmd(RosieTerminalPlan *out, const char *const *cmd_argv, size_t cmd_argc) {
    if (!cmd_argv || cmd_argc == 0u) return false;
    for (size_t i = 0u; i < cmd_argc; i++) {
        if (!cmd_argv[i] || !cmd_argv[i][0] || str_has_pwsh_metachars(cmd_argv[i])) return false;
    }
    /* Separate executable and literal arguments via `-Command & <exe> -- <args...>` */
    if (!term_push(out, "-Command") || !term_push(out, "&") || !term_push(out, cmd_argv[0])) {
        return false;
    }
    if (cmd_argc > 1u) {
        if (!term_push(out, "--")) return false;
        for (size_t i = 1u; i < cmd_argc; i++) {
            if (!term_push(out, cmd_argv[i])) return false;
        }
    }
    return true;
}

static bool term_push_cmd_safe(RosieTerminalPlan *out, const char *const *cmd_argv, size_t cmd_argc) {
    if (!cmd_argv || cmd_argc == 0u) return false;
    /* Never splice untrusted cmd.exe metacharacters into cmd.exe /C or /K! */
    for (size_t i = 0u; i < cmd_argc; i++) {
        if (!cmd_argv[i] || !cmd_argv[i][0] || str_has_cmd_metachars(cmd_argv[i])) return false;
    }
    return term_push_cmd(out, cmd_argv, cmd_argc);
}

bool rosie_os_build_terminal_plan(const char *preferred_term_opt,
                                  const char *work_dir,
                                  const char *const *cmd_argv,
                                  size_t cmd_argc,
                                  bool keep_open,
                                  RosieTerminalPlan *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (cmd_argc > 0u && !cmd_argv) return false;

    const char *chosen = preferred_term_opt;
    if (!chosen || !*chosen) {
        const char *env_term = rosie_env("TERMINAL");
        if (env_term && *env_term && identify_terminal(env_term) != TERM_UNKNOWN) {
            chosen = env_term;
        } else {
#ifdef _WIN32
            chosen = "wt.exe";
#elif defined(__APPLE__)
            chosen = "Terminal.app";
#else
            chosen = "kitty";
#endif
        }
    }

    TerminalKind kind = identify_terminal(chosen);
    if (kind == TERM_UNKNOWN) return false;

    bool has_dir = (work_dir && *work_dir);
    bool has_cmd = (cmd_argc > 0u);
    bool ok      = true;

    switch (kind) {
    case TERM_KITTY:
        rosie_strlcpy(out->exe, "kitty", sizeof(out->exe));
        ok = term_push(out, "kitty");
        if (ok && keep_open) ok = term_push(out, "--hold");
        if (ok && has_dir)   ok = term_push(out, "--directory") && term_push(out, work_dir);
        if (ok && has_cmd)   ok = term_push(out, "--") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_GHOSTTY:
        rosie_strlcpy(out->exe, "ghostty", sizeof(out->exe));
        ok = term_push(out, "ghostty");
        if (ok && keep_open) ok = term_push(out, "--wait-after-command=true");
        if (ok && has_dir)   ok = term_push_kv(out, "--working-directory=", work_dir);
        if (ok && has_cmd)   ok = term_push(out, "-e") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_ALACRITTY:
        rosie_strlcpy(out->exe, "alacritty", sizeof(out->exe));
        ok = term_push(out, "alacritty");
        if (ok && keep_open) ok = term_push(out, "--hold");
        if (ok && has_dir)   ok = term_push(out, "--working-directory") && term_push(out, work_dir);
        if (ok && has_cmd)   ok = term_push(out, "-e") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_FOOT:
        rosie_strlcpy(out->exe, "foot", sizeof(out->exe));
        ok = term_push(out, "foot");
        if (ok && keep_open) ok = term_push(out, "--hold");
        if (ok && has_dir)   ok = term_push(out, "-D") && term_push(out, work_dir);
        if (ok && has_cmd)   ok = term_push(out, "--") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_WEZTERM:
        rosie_strlcpy(out->exe, "wezterm", sizeof(out->exe));
        ok = term_push(out, "wezterm") && term_push(out, "start");
        if (ok && has_dir) ok = term_push(out, "--cwd") && term_push(out, work_dir);
        if (ok && has_cmd) ok = term_push(out, "--") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_KONSOLE:
        rosie_strlcpy(out->exe, "konsole", sizeof(out->exe));
        ok = term_push(out, "konsole");
        if (ok && keep_open) ok = term_push(out, "--hold");
        if (ok && has_dir)   ok = term_push(out, "--workdir") && term_push(out, work_dir);
        if (ok && has_cmd)   ok = term_push(out, "-e") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_GNOME_TERMINAL:
        rosie_strlcpy(out->exe, "gnome-terminal", sizeof(out->exe));
        ok = term_push(out, "gnome-terminal");
        if (ok && has_dir) ok = term_push_kv(out, "--working-directory=", work_dir);
        if (ok && has_cmd) ok = term_push(out, "--") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_XFCE4_TERMINAL:
        rosie_strlcpy(out->exe, "xfce4-terminal", sizeof(out->exe));
        ok = term_push(out, "xfce4-terminal");
        if (ok && keep_open) ok = term_push(out, "--hold");
        if (ok && has_dir)   ok = term_push_kv(out, "--working-directory=", work_dir);
        /* Use `-x` (direct exec argv) instead of `-e` (single-string shell parse). */
        if (ok && has_cmd)   ok = term_push(out, "-x") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_XTERM:
        rosie_strlcpy(out->exe, "xterm", sizeof(out->exe));
        ok = term_push(out, "xterm");
        if (ok && keep_open) ok = term_push(out, "-hold");
        if (ok && has_cmd)   ok = term_push(out, "-e") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_TILIX:
        rosie_strlcpy(out->exe, "tilix", sizeof(out->exe));
        ok = term_push(out, "tilix");
        if (ok && has_dir) ok = term_push_kv(out, "--working-directory=", work_dir);
        if (ok && has_cmd) ok = term_push(out, "-e") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_WT:
        rosie_strlcpy(out->exe, "wt.exe", sizeof(out->exe));
        ok = term_push(out, "wt.exe");
        if (ok && has_dir) ok = term_push(out, "-d") && term_push(out, work_dir);
        if (ok && has_cmd) ok = term_push(out, "--") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;

    case TERM_PWSH: {
        const char *exe = ascii_icontains(chosen, "powershell") ? "powershell.exe" : "pwsh.exe";
        rosie_strlcpy(out->exe, exe, sizeof(out->exe));
        ok = term_push(out, exe) && term_push(out, "-NoProfile");
        if (ok && keep_open) ok = term_push(out, "-NoExit");
        if (ok && has_cmd)   ok = term_push_pwsh_cmd(out, cmd_argv, cmd_argc);
        break;
    }

    case TERM_CMD:
        rosie_strlcpy(out->exe, "cmd.exe", sizeof(out->exe));
        ok = term_push(out, "cmd.exe");
        if (ok && has_cmd) {
            ok = term_push(out, keep_open ? "/K" : "/C") &&
                 term_push_cmd_safe(out, cmd_argv, cmd_argc);
        }
        break;

    case TERM_MACOS_TERMINAL:
    case TERM_MACOS_ITERM: {
        const char *app = (kind == TERM_MACOS_ITERM) ? "iTerm" : "Terminal";
        rosie_strlcpy(out->exe, "open", sizeof(out->exe));
        ok = term_push(out, "open") && term_push(out, "-a") && term_push(out, app);
        if (ok && has_dir && !has_cmd) ok = term_push(out, work_dir);
        if (ok && has_cmd) ok = term_push(out, "--args") && term_push_cmd(out, cmd_argv, cmd_argc);
        break;
    }

    default:
        ok = false;
        break;
    }

    if (!ok) {
        memset(out, 0, sizeof(*out));
    }
    return ok;
}

/* ---------- 4. Built-In Native Platform Host Implementation ---------- */

#ifdef _WIN32

static bool win32_is_batch_exe(const char *exe_name) {
    if (!exe_name) return false;
    size_t len = strlen(exe_name);
    if (len >= 4u && (ascii_ieq(exe_name + len - 4u, ".cmd") ||
                      ascii_ieq(exe_name + len - 4u, ".bat"))) {
        return true;
    }
    return false;
}

/* Safely resolve an executable on Win32 WITHOUT searching CWD (prevents CWD DLL/EXE hijack):
 * builds an explicit search path from GetSystemDirectoryW + GetWindowsDirectoryW + PATH
 * (skipping empty / "." entries) and passes it to SearchPathW(explicit_path, ...). */
static bool win32_resolve_exe_safe(const char *exe_name, wchar_t *out_path, DWORD out_cap) {
    if (!exe_name || !*exe_name || !out_path || out_cap == 0u) return false;
    out_path[0] = L'\0';
    if (win32_is_batch_exe(exe_name)) return false;

    /* Enable safe SearchPath mode if supported by kernel32. */
    typedef BOOL (WINAPI *SetSearchPathModeFn)(DWORD);
    static volatile LONG s_safe_mode_done = 0;
    if (InterlockedCompareExchange(&s_safe_mode_done, 1, 0) == 0) {
        HMODULE hk = GetModuleHandleW(L"kernel32.dll");
        if (hk) {
            FARPROC pfn = GetProcAddress(hk, "SetSearchPathMode");
            if (pfn) {
                SetSearchPathModeFn fn = NULL;
                memcpy(&fn, &pfn, sizeof(fn));
                /* BASE_SEARCH_PATH_ENABLE_SAFE_SEARCHMODE = 0x00000001 */
                (void)fn(0x00000001u);
            }
        }
    }

    wchar_t wexe[MAX_PATH * 2];
    if (!win32_to_wide(exe_name, wexe, (int)ROSIE_ARRAY_LEN(wexe))) return false;

    /* If caller passed an absolute path, verify it exists and is a regular file (not .cmd/.bat). */
    if ((wexe[0] && wexe[1] == L':') || (wexe[0] == L'\\' && wexe[1] == L'\\')) {
        DWORD attrs = GetFileAttributesW(wexe);
        if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u) return false;
        size_t wlen = wcslen(wexe);
        if (wlen + 1u > (size_t)out_cap) return false;
        memcpy(out_path, wexe, (wlen + 1u) * sizeof(wchar_t));
        return true;
    }

    /* Search System32, Windows, then each non-CWD entry in PATH explicitly. */
    wchar_t sysdir[MAX_PATH];
    if (GetSystemDirectoryW(sysdir, (UINT)ROSIE_ARRAY_LEN(sysdir)) > 0u) {
        DWORD n = SearchPathW(sysdir, wexe, L".exe", out_cap, out_path, NULL);
        if (n > 0u && n < out_cap) return true;
    }
    wchar_t windir[MAX_PATH];
    if (GetWindowsDirectoryW(windir, (UINT)ROSIE_ARRAY_LEN(windir)) > 0u) {
        DWORD n = SearchPathW(windir, wexe, L".exe", out_cap, out_path, NULL);
        if (n > 0u && n < out_cap) return true;
    }

    DWORD plen = GetEnvironmentVariableW(L"PATH", NULL, 0u);
    if (plen > 0u && plen < 65536u) {
        wchar_t *path_env = (wchar_t *)calloc((size_t)plen + 1u, sizeof(wchar_t));
        if (path_env) {
            if (GetEnvironmentVariableW(L"PATH", path_env, plen + 1u) > 0u) {
                wchar_t *p = path_env;
                while (*p) {
                    wchar_t *semi = wcschr(p, L';');
                    if (semi) *semi = L'\0';
                    /* Skip empty entries and relative "." entries (never search CWD!). */
                    while (*p == L' ' || *p == L'\t' || *p == L'"') p++;
                    size_t dlen = wcslen(p);
                    while (dlen > 0u && (p[dlen - 1u] == L' ' || p[dlen - 1u] == L'\t' || p[dlen - 1u] == L'"')) {
                        p[--dlen] = L'\0';
                    }
                    bool is_abs_dir = (dlen >= 2u && p[1] == L':');
                    if (is_abs_dir) {
                        DWORD n = SearchPathW(p, wexe, L".exe", out_cap, out_path, NULL);
                        if (n > 0u && n < out_cap) {
                            free(path_env);
                            return true;
                        }
                    }
                    if (!semi) break;
                    p = semi + 1;
                }
            }
            free(path_env);
        }
    }
    return false;
}

static bool native_probe_exe(void *ctx, const char *exe_name) {
    (void)ctx;
    wchar_t found[MAX_PATH * 2];
    return win32_resolve_exe_safe(exe_name, found, (DWORD)ROSIE_ARRAY_LEN(found));
}

/* Append one argv token using Microsoft CommandLineToArgvW escaping (zero shell parsing). */
static bool win32_append_quoted_arg(RosieStr *cmd, const char *arg) {
    if (cmd->len > 0u && !rosie_str_append_char(cmd, ' ')) return false;
    bool need_quotes = (*arg == '\0');
    for (const char *p = arg; *p; p++) {
        if (*p == ' ' || *p == '\t' || *p == '"') {
            need_quotes = true;
            break;
        }
    }
    if (!need_quotes) return rosie_str_append(cmd, arg);
    if (!rosie_str_append_char(cmd, '"')) return false;

    size_t bs = 0u;
    for (const char *p = arg; *p; p++) {
        if (*p == '\\') {
            bs++;
        } else if (*p == '"') {
            for (size_t i = 0u; i < bs * 2u + 1u; i++) {
                if (!rosie_str_append_char(cmd, '\\')) return false;
            }
            if (!rosie_str_append_char(cmd, '"')) return false;
            bs = 0u;
        } else {
            for (size_t i = 0u; i < bs; i++) {
                if (!rosie_str_append_char(cmd, '\\')) return false;
            }
            bs = 0u;
            if (!rosie_str_append_char(cmd, *p)) return false;
        }
    }
    for (size_t i = 0u; i < bs * 2u; i++) {
        if (!rosie_str_append_char(cmd, '\\')) return false;
    }
    return rosie_str_append_char(cmd, '"');
}

static bool native_spawn_argv(void *ctx,
                              const char *work_dir,
                              const char *const *argv,
                              bool wait_exit,
                              int timeout_ms,
                              int *exit_code_out,
                              char *stdout_out,
                              size_t stdout_cap) {
    (void)ctx;
    if (exit_code_out) *exit_code_out = -1;
    if (stdout_out && stdout_cap > 0u) stdout_out[0] = '\0';
    if (!argv || !argv[0] || !argv[0][0]) return false;

    /* Never spawn .cmd/.bat scripts (CVE-2024-24576 / BatBadBut); resolve explicit lpApplicationName
     * via safe PATH scan (no CWD hijack). */
    if (win32_is_batch_exe(argv[0])) return false;
    wchar_t app_path[MAX_PATH * 2];
    if (!win32_resolve_exe_safe(argv[0], app_path, (DWORD)ROSIE_ARRAY_LEN(app_path))) {
        return false;
    }
    /* Reject spawning cmd.exe with metacharacters in arguments. */
    {
        const char *b0 = path_basename_ptr(argv[0]);
        if (ascii_ieq(b0, "cmd.exe") || ascii_ieq(b0, "cmd")) {
            for (size_t i = 1u; argv[i]; i++) {
                if (str_has_cmd_metachars(argv[i])) return false;
            }
        }
    }

    RosieStr cmd;
    rosie_str_init(&cmd, 256u);
    for (size_t i = 0u; argv[i]; i++) {
        if (!win32_append_quoted_arg(&cmd, argv[i])) {
            rosie_str_clear(&cmd);
            return false;
        }
    }

    int wlen = MultiByteToWideChar(CP_UTF8, 0, cmd.data, -1, NULL, 0);
    if (wlen <= 0) {
        rosie_str_clear(&cmd);
        return false;
    }
    wchar_t *wcmd = (wchar_t *)calloc((size_t)wlen, sizeof(wchar_t));
    if (!wcmd) {
        rosie_str_clear(&cmd);
        return false;
    }
    MultiByteToWideChar(CP_UTF8, 0, cmd.data, -1, wcmd, wlen);
    rosie_str_clear(&cmd);

    wchar_t wdir_buf[MAX_PATH * 2];
    const wchar_t *wdir = NULL;
    if (work_dir && *work_dir) {
        if (!win32_to_wide(work_dir, wdir_buf, (int)ROSIE_ARRAY_LEN(wdir_buf))) {
            free(wcmd);
            return false;
        }
        wdir = wdir_buf;
    }

    HANDLE h_rd = NULL;
    HANDLE h_wr = NULL;
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = (DWORD)sizeof(si);

    BOOL inherit = FALSE;
    if (wait_exit && stdout_out && stdout_cap > 0u) {
        SECURITY_ATTRIBUTES sa;
        sa.nLength              = (DWORD)sizeof(sa);
        sa.lpSecurityDescriptor = NULL;
        sa.bInheritHandle       = TRUE;
        if (CreatePipe(&h_rd, &h_wr, &sa, 0u)) {
            SetHandleInformation(h_rd, HANDLE_FLAG_INHERIT, 0u);
            si.dwFlags    = STARTF_USESTDHANDLES;
            si.hStdOutput = h_wr;
            si.hStdError  = GetStdHandle(STD_ERROR_HANDLE);
            si.hStdInput  = GetStdHandle(STD_INPUT_HANDLE);
            inherit       = TRUE;
        }
    }

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    DWORD flags = wait_exit ? CREATE_NO_WINDOW : CREATE_NEW_PROCESS_GROUP;
    BOOL ok = CreateProcessW(app_path, wcmd, NULL, NULL, inherit, flags, NULL, wdir, &si, &pi);
    free(wcmd);
    if (h_wr) CloseHandle(h_wr);

    if (!ok) {
        if (h_rd) CloseHandle(h_rd);
        return false;
    }

    if (!wait_exit) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        if (h_rd) CloseHandle(h_rd);
        if (exit_code_out) *exit_code_out = 0;
        return true;
    }

    int64_t deadline_us = rosie_time_monotonic_us() +
        (int64_t)(timeout_ms > 0 ? timeout_ms : ROSIE_OS_DEFAULT_TIMEOUT_MS) * 1000LL;
    size_t out_len = 0u;
    bool timed_out = false;

    for (;;) {
        if (h_rd) {
            DWORD avail = 0u;
            while (PeekNamedPipe(h_rd, NULL, 0u, NULL, &avail, NULL) && avail > 0u) {
                char chunk[512];
                DWORD want = avail < sizeof(chunk) ? avail : (DWORD)sizeof(chunk);
                DWORD got  = 0u;
                if (!ReadFile(h_rd, chunk, want, &got, NULL) || got == 0u) break;
                if (stdout_out && out_len + 1u < stdout_cap) {
                    size_t copy_n = (size_t)got;
                    if (copy_n > stdout_cap - 1u - out_len) {
                        copy_n = stdout_cap - 1u - out_len;
                    }
                    memcpy(stdout_out + out_len, chunk, copy_n);
                    out_len += copy_n;
                    stdout_out[out_len] = '\0';
                }
            }
        }
        DWORD wr = WaitForSingleObject(pi.hProcess, 20u);
        if (wr == WAIT_OBJECT_0) break;
        if (rosie_time_monotonic_us() >= deadline_us) {
            timed_out = true;
            TerminateProcess(pi.hProcess, 1u);
            WaitForSingleObject(pi.hProcess, 500u);
            break;
        }
    }

    if (h_rd) {
        DWORD avail = 0u;
        while (PeekNamedPipe(h_rd, NULL, 0u, NULL, &avail, NULL) && avail > 0u) {
            char chunk[512];
            DWORD want = avail < sizeof(chunk) ? avail : (DWORD)sizeof(chunk);
            DWORD got  = 0u;
            if (!ReadFile(h_rd, chunk, want, &got, NULL) || got == 0u) break;
            if (stdout_out && out_len + 1u < stdout_cap) {
                size_t copy_n = (size_t)got;
                if (copy_n > stdout_cap - 1u - out_len) {
                    copy_n = stdout_cap - 1u - out_len;
                }
                memcpy(stdout_out + out_len, chunk, copy_n);
                out_len += copy_n;
                stdout_out[out_len] = '\0';
            }
        }
        CloseHandle(h_rd);
    }

    DWORD code = 1u;
    if (!timed_out && GetExitCodeProcess(pi.hProcess, &code)) {
        if (exit_code_out) *exit_code_out = (int)code;
    } else if (exit_code_out) {
        *exit_code_out = -1;
    }

    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return !timed_out;
}

typedef HINSTANCE (WINAPI *RosieShellExecuteWFn)(HWND, LPCWSTR, LPCWSTR, LPCWSTR, LPCWSTR, INT);

static bool native_open_uri(void *ctx, const char *uri) {
    (void)ctx;
    if (!uri || !*uri) return false;
    wchar_t wuri[1024];
    if (!win32_to_wide(uri, wuri, (int)ROSIE_ARRAY_LEN(wuri))) return false;

    HMODULE h_shell = LoadLibraryA("shell32.dll");
    if (!h_shell) return false;
    FARPROC proc = GetProcAddress(h_shell, "ShellExecuteW");
    bool ok = false;
    if (proc) {
        RosieShellExecuteWFn fn = NULL;
        memcpy(&fn, &proc, sizeof(fn));
        HINSTANCE r = fn(NULL, L"open", wuri, NULL, NULL, SW_SHOWNORMAL);
        ok = ((INT_PTR)r > 32);
    }
    FreeLibrary(h_shell);
    return ok;
}

typedef HWND  (WINAPI *RosieGetForegroundWindowFn)(void);
typedef int   (WINAPI *RosieGetWindowTextWFn)(HWND, LPWSTR, int);
typedef DWORD (WINAPI *RosieGetWindowThreadProcessIdFn)(HWND, LPDWORD);

static bool native_get_active_window(void *ctx,
                                     char *app_out,
                                     size_t app_cap,
                                     char *title_out,
                                     size_t title_cap) {
    (void)ctx;
    if (app_out && app_cap > 0u)     app_out[0]   = '\0';
    if (title_out && title_cap > 0u) title_out[0] = '\0';

    HMODULE h_user = LoadLibraryA("user32.dll");
    if (!h_user) return false;

    FARPROC p_fg  = GetProcAddress(h_user, "GetForegroundWindow");
    FARPROC p_txt = GetProcAddress(h_user, "GetWindowTextW");
    FARPROC p_pid = GetProcAddress(h_user, "GetWindowThreadProcessId");
    if (!p_fg || !p_txt || !p_pid) {
        FreeLibrary(h_user);
        return false;
    }

    RosieGetForegroundWindowFn     fn_fg  = NULL;
    RosieGetWindowTextWFn          fn_txt = NULL;
    RosieGetWindowThreadProcessIdFn fn_pid = NULL;
    memcpy(&fn_fg,  &p_fg,  sizeof(fn_fg));
    memcpy(&fn_txt, &p_txt, sizeof(fn_txt));
    memcpy(&fn_pid, &p_pid, sizeof(fn_pid));

    HWND hwnd = fn_fg();
    if (!hwnd) {
        FreeLibrary(h_user);
        return false;
    }

    if (title_out && title_cap > 0u) {
        wchar_t wtitle[512];
        int n = fn_txt(hwnd, wtitle, (int)ROSIE_ARRAY_LEN(wtitle));
        if (n > 0) {
            win32_from_wide(wtitle, title_out, (int)title_cap);
        }
    }

    if (app_out && app_cap > 0u) {
        DWORD pid = 0u;
        fn_pid(hwnd, &pid);
        if (pid != 0u) {
            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (hp) {
                wchar_t wimg[MAX_PATH * 2];
                DWORD sz = (DWORD)ROSIE_ARRAY_LEN(wimg);
                if (QueryFullProcessImageNameW(hp, 0u, wimg, &sz)) {
                    char utf8_img[512];
                    if (win32_from_wide(wimg, utf8_img, (int)sizeof(utf8_img))) {
                        rosie_strlcpy(app_out, path_basename_ptr(utf8_img), app_cap);
                    }
                }
                CloseHandle(hp);
            }
        }
    }

    FreeLibrary(h_user);
    return true;
}

typedef int (WINAPI *RosieSHFileOperationWFn)(LPSHFILEOPSTRUCTW);

static bool native_move_to_trash(void *ctx, const char *canon_path) {
    (void)ctx;
    if (!canon_path || !*canon_path) return false;

    wchar_t wpath[MAX_PATH * 2 + 2];
    memset(wpath, 0, sizeof(wpath));
    if (!win32_to_wide(canon_path, wpath, (int)(MAX_PATH * 2))) return false;
    /* SHFileOperationW requires double-NUL terminated path list (calloc/memset guarantees it). */

    HMODULE h_shell = LoadLibraryA("shell32.dll");
    if (!h_shell) return false;
    FARPROC proc = GetProcAddress(h_shell, "SHFileOperationW");
    bool ok = false;
    if (proc) {
        RosieSHFileOperationWFn fn = NULL;
        memcpy(&fn, &proc, sizeof(fn));
        SHFILEOPSTRUCTW op;
        memset(&op, 0, sizeof(op));
        op.wFunc  = FO_DELETE;
        op.pFrom  = wpath;
        op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_NOERRORUI | FOF_SILENT;
        ok = (fn(&op) == 0 && !op.fAnyOperationsAborted);
    }
    FreeLibrary(h_shell);
    return ok;
}

static bool native_check_permissions(void *ctx, char *missing_out, size_t missing_cap) {
    (void)ctx;
    if (missing_out && missing_cap > 0u) missing_out[0] = '\0';
    return true;
}

#else /* POSIX (Linux & macOS) */

static bool posix_is_exec_file(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (!S_ISREG(st.st_mode)) return false;
    return access(path, X_OK) == 0;
}

static bool native_probe_exe(void *ctx, const char *exe_name) {
    (void)ctx;
    if (!exe_name || !*exe_name) return false;

    if (strchr(exe_name, '/') != NULL) {
        return posix_is_exec_file(exe_name);
    }

#ifdef __APPLE__
    if (rosie_str_ends_with(exe_name, ".app")) {
        static const char *const k_app_dirs[] = {
            "/System/Applications/Utilities",
            "/System/Applications",
            "/Applications"
        };
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_app_dirs); i++) {
            char *p = rosie_fs_join(k_app_dirs[i], exe_name);
            bool ex = p && rosie_fs_exists(p);
            free(p);
            if (ex) return true;
        }
    }
#endif

    const char *path_env = rosie_env("PATH");
    if (!path_env || !*path_env) return false;

    const char *p = path_env;
    while (*p) {
        const char *colon = strchr(p, ':');
        size_t dir_len    = colon ? (size_t)(colon - p) : strlen(p);
        char candidate[ROSIE_OS_CANON_CAP];
        /* Ignore empty PATH segments to prevent CWD `./<exe>` hijack. */
        if (dir_len > 0u && dir_len + 1u + strlen(exe_name) < sizeof(candidate)) {
            memcpy(candidate, p, dir_len);
            candidate[dir_len] = '/';
            rosie_strlcpy(candidate + dir_len + 1u, exe_name, sizeof(candidate) - dir_len - 1u);
            if (posix_is_exec_file(candidate)) {
                return true;
            }
        }
        if (!colon) break;
        p = colon + 1;
    }
    return false;
}

static void posix_close_fds_from(int min_fd) {
#if defined(__linux__) && defined(__NR_close_range)
    if (syscall(__NR_close_range, (unsigned int)min_fd, ~0u, 0u) == 0) {
        return;
    }
#endif
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096L) max_fd = 4096L;
    for (int fd = min_fd; fd < (int)max_fd; fd++) {
        close(fd);
    }
}

static bool native_spawn_argv(void *ctx,
                              const char *work_dir,
                              const char *const *argv,
                              bool wait_exit,
                              int timeout_ms,
                              int *exit_code_out,
                              char *stdout_out,
                              size_t stdout_cap) {
    (void)ctx;
    if (exit_code_out) *exit_code_out = -1;
    if (stdout_out && stdout_cap > 0u) stdout_out[0] = '\0';
    if (!argv || !argv[0] || !argv[0][0]) return false;

    /* Prepare exec_argv BEFORE fork() so child executes strictly async-signal-safe calls. */
    char *exec_argv[65];
    size_t argc_n = 0u;
    while (argc_n < 64u && argv[argc_n] != NULL) {
        exec_argv[argc_n] = rosie_strdup(argv[argc_n]);
        if (!exec_argv[argc_n]) {
            for (size_t k = 0u; k < argc_n; k++) free(exec_argv[k]);
            return false;
        }
        argc_n++;
    }
    exec_argv[argc_n] = NULL;

    int pipefd[2] = { -1, -1 };
    bool capture  = wait_exit && stdout_out && stdout_cap > 0u;
    if (capture) {
#ifdef __linux__
        if (pipe2(pipefd, O_CLOEXEC) != 0) {
            for (size_t k = 0u; k < argc_n; k++) free(exec_argv[k]);
            return false;
        }
#else
        if (pipe(pipefd) != 0) {
            for (size_t k = 0u; k < argc_n; k++) free(exec_argv[k]);
            return false;
        }
        (void)fcntl(pipefd[0], F_SETFD, FD_CLOEXEC);
        (void)fcntl(pipefd[1], F_SETFD, FD_CLOEXEC);
#endif
        int fl = fcntl(pipefd[0], F_GETFL, 0);
        if (fl >= 0) (void)fcntl(pipefd[0], F_SETFL, fl | O_NONBLOCK);
    }

    pid_t pid = fork();
    if (pid < 0) {
        for (size_t k = 0u; k < argc_n; k++) free(exec_argv[k]);
        if (capture) {
            close(pipefd[0]);
            close(pipefd[1]);
        }
        return false;
    }

    if (pid == 0) {
        /* Child process (strictly async-signal-safe; no malloc/strdup). */
        if (!wait_exit) {
            /* Double-fork so detached GUI apps/terminals never leave zombies. */
            (void)setsid();
            pid_t grand = fork();
            if (grand < 0) _exit(127);
            if (grand > 0) _exit(0);
        } else {
            (void)setpgid(0, 0);
        }

        if (work_dir && *work_dir) {
            if (chdir(work_dir) != 0) _exit(127);
        }

        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            (void)dup2(devnull, STDIN_FILENO);
            if (!capture) {
                (void)dup2(devnull, STDOUT_FILENO);
                (void)dup2(devnull, STDERR_FILENO);
            }
            if (devnull > STDERR_FILENO) close(devnull);
        }

        if (capture) {
            close(pipefd[0]);
            (void)dup2(pipefd[1], STDOUT_FILENO);
            close(pipefd[1]);
        }

        posix_close_fds_from(3);

        execvp(exec_argv[0], exec_argv);
        _exit(127);
    }

    /* Parent process */
    for (size_t k = 0u; k < argc_n; k++) free(exec_argv[k]);

    if (!wait_exit) {
        int st = 0;
        (void)waitpid(pid, &st, 0);
        if (exit_code_out) *exit_code_out = 0;
        return true;
    }

    (void)setpgid(pid, pid);
    if (capture) close(pipefd[1]);

    int64_t deadline_us = rosie_time_monotonic_us() +
        (int64_t)(timeout_ms > 0 ? timeout_ms : ROSIE_OS_DEFAULT_TIMEOUT_MS) * 1000LL;
    size_t out_len = 0u;
    int status     = 0;
    bool exited    = false;
    bool timed_out = false;
    bool pipe_eof  = !capture;

    while (!exited || !pipe_eof) {
        if (capture && !pipe_eof) {
            struct pollfd pfd;
            pfd.fd      = pipefd[0];
            pfd.events  = POLLIN;
            pfd.revents = 0;
            (void)poll(&pfd, 1u, 20);

            char chunk[512];
            ssize_t nr = read(pipefd[0], chunk, sizeof(chunk));
            if (nr > 0) {
                if (out_len + 1u < stdout_cap) {
                    size_t copy_n = (size_t)nr;
                    if (copy_n > stdout_cap - 1u - out_len) {
                        copy_n = stdout_cap - 1u - out_len;
                    }
                    memcpy(stdout_out + out_len, chunk, copy_n);
                    out_len += copy_n;
                    stdout_out[out_len] = '\0';
                }
            } else if (nr == 0) {
                pipe_eof = true;
            }
        } else if (!exited) {
            rosie_sleep_ms(10u);
        }

        if (!exited) {
            pid_t w = waitpid(pid, &status, WNOHANG);
            if (w == pid) {
                exited = true;
            } else if (rosie_time_monotonic_us() >= deadline_us) {
                timed_out = true;
                (void)kill(-pid, SIGKILL);
                (void)kill(pid, SIGKILL);
                (void)waitpid(pid, &status, 0);
                exited   = true;
                pipe_eof = true;
            }
        }
    }

    if (capture) close(pipefd[0]);

    if (timed_out) {
        if (exit_code_out) *exit_code_out = -1;
        return false;
    }
    if (exit_code_out) {
        *exit_code_out = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }
    return true;
}

static bool native_open_uri(void *ctx, const char *uri) {
    if (!uri || !*uri) return false;
    if (uri[0] == '/') {
        struct stat st;
        if (stat(uri, &st) == 0 && S_ISDIR(st.st_mode)) {
            return rosie_os_open_folder(uri);
        }
    }
#ifdef __APPLE__
    const char *argv[] = { "open", uri, NULL };
#else
    const char *argv[] = { "xdg-open", uri, NULL };
#endif
    int ec = 0;
    return native_spawn_argv(ctx, NULL, argv, false, 0, &ec, NULL, 0u);
}

static bool native_get_active_window(void *ctx,
                                     char *app_out,
                                     size_t app_cap,
                                     char *title_out,
                                     size_t title_cap) {
    if (app_out && app_cap > 0u)     app_out[0]   = '\0';
    if (title_out && title_cap > 0u) title_out[0] = '\0';

#ifdef __APPLE__
    const char *argv[] = {
        "osascript", "-e",
        "tell application \"System Events\" to get name of first process whose frontmost is true",
        NULL
    };
    char buf[256] = {0};
    int ec = -1;
    if (native_probe_exe(ctx, "osascript") &&
        native_spawn_argv(ctx, NULL, argv, true, 500, &ec, buf, sizeof(buf)) && ec == 0) {
        char *t = rosie_str_trim_inplace(buf);
        if (app_out && app_cap > 0u)     rosie_strlcpy(app_out, t, app_cap);
        if (title_out && title_cap > 0u) rosie_strlcpy(title_out, t, title_cap);
        return *t != '\0';
    }
    return false;
#else
    /* Hyprland fast path via `hyprctl activewindow -j`. */
    if (rosie_env("HYPRLAND_INSTANCE_SIGNATURE") && native_probe_exe(ctx, "hyprctl")) {
        const char *argv[] = { "hyprctl", "activewindow", "-j", NULL };
        char json[2048] = {0};
        int ec = -1;
        if (native_spawn_argv(ctx, NULL, argv, true, 400, &ec, json, sizeof(json)) &&
            ec == 0 && json[0] == '{') {
            bool got_a = app_out && app_cap > 0u &&
                         rosie_json_get_str(json, "class", app_out, app_cap);
            bool got_t = title_out && title_cap > 0u &&
                         rosie_json_get_str(json, "title", title_out, title_cap);
            return got_a || got_t;
        }
    }
    /* X11 fallback via `xdotool`. */
    if (rosie_env("DISPLAY") && native_probe_exe(ctx, "xdotool")) {
        const char *argv[] = { "xdotool", "getactivewindow", "getwindowname", NULL };
        char out[256] = {0};
        int ec = -1;
        if (native_spawn_argv(ctx, NULL, argv, true, 400, &ec, out, sizeof(out)) && ec == 0) {
            char *t = rosie_str_trim_inplace(out);
            if (title_out && title_cap > 0u) rosie_strlcpy(title_out, t, title_cap);
            return *t != '\0';
        }
    }
    return false;
#endif
}

static bool native_move_to_trash(void *ctx, const char *canon_path) {
    if (!canon_path || !*canon_path) return false;
#ifdef __APPLE__
    (void)ctx;
    const char *home = rosie_env("HOME");
    if (!home || !*home) return false;
    char *trash_dir = rosie_fs_join(home, ".Trash");
    if (!trash_dir) return false;
    rosie_fs_mkdir_p(trash_dir);
    const char *base = path_basename_ptr(canon_path);
    char *dst = rosie_fs_join(trash_dir, base);
    if (dst && rosie_fs_exists(dst)) {
        free(dst);
        char *stamped = rosie_asprintf("%s.%lld", base, (long long)rosie_time_wall_secs());
        dst = stamped ? rosie_fs_join(trash_dir, stamped) : NULL;
        free(stamped);
    }
    free(trash_dir);
    if (!dst) return false;
    bool ok = (rename(canon_path, dst) == 0);
    free(dst);
    return ok;
#else
    if (native_probe_exe(ctx, "gio")) {
        const char *argv[] = { "gio", "trash", canon_path, NULL };
        int ec = -1;
        if (native_spawn_argv(ctx, NULL, argv, true, 5000, &ec, NULL, 0u) && ec == 0) {
            return true;
        }
    }
    if (native_probe_exe(ctx, "trash-put")) {
        const char *argv[] = { "trash-put", canon_path, NULL };
        int ec = -1;
        if (native_spawn_argv(ctx, NULL, argv, true, 5000, &ec, NULL, 0u) && ec == 0) {
            return true;
        }
    }

    /* Pure-C17 FreeDesktop.org Trash v1.0 fallback ($XDG_DATA_HOME/Trash/{files,info}). */
    char *data_dir  = rosie_user_data_dir();
    if (!data_dir) return false;
    char *files_dir = rosie_fs_join3(data_dir, "Trash", "files");
    char *info_dir  = rosie_fs_join3(data_dir, "Trash", "info");
    free(data_dir);
    if (!files_dir || !info_dir) {
        free(files_dir);
        free(info_dir);
        return false;
    }
    (void)rosie_fs_mkdir_p(files_dir);
    (void)rosie_fs_mkdir_p(info_dir);

    const char *base = path_basename_ptr(canon_path);
    char name_buf[300];
    rosie_strlcpy(name_buf, base, sizeof(name_buf));
    char *dst_file = rosie_fs_join(files_dir, name_buf);
    if (dst_file && rosie_fs_exists(dst_file)) {
        free(dst_file);
        (void)snprintf(name_buf, sizeof(name_buf), "%s.%lld",
                       base, (long long)rosie_time_wall_secs());
        dst_file = rosie_fs_join(files_dir, name_buf);
    }

    char *info_name = rosie_asprintf("%s.trashinfo", name_buf);
    char *info_path = info_name ? rosie_fs_join(info_dir, info_name) : NULL;
    free(info_name);
    free(files_dir);
    free(info_dir);

    bool ok = false;
    if (dst_file && info_path) {
        /* Percent-encode '%', '\n', '\r', and control chars in .trashinfo Path= field. */
        RosieStr meta;
        rosie_str_init(&meta, strlen(canon_path) + 64u);
        bool built = rosie_str_append(&meta, "[Trash Info]\nPath=");
        for (const unsigned char *p = (const unsigned char *)canon_path; built && *p; p++) {
            unsigned char c = *p;
            if (c == '%' || c == '\n' || c == '\r' || c < 0x20u || c == 0x7Fu) {
                built = rosie_str_append_fmt(&meta, "%%%02X", (unsigned int)c);
            } else {
                built = rosie_str_append_char(&meta, (char)c);
            }
        }
        if (built) built = rosie_str_append_char(&meta, '\n');

        if (built && meta.data && rosie_fs_write_atomic(info_path, meta.data, meta.len)) {
            if (rename(canon_path, dst_file) == 0) {
                ok = true;
            } else {
                (void)rosie_fs_unlink(info_path);
            }
        }
        rosie_str_clear(&meta);
    }
    free(dst_file);
    free(info_path);
    return ok;
#endif
}

static bool native_check_permissions(void *ctx, char *missing_out, size_t missing_cap) {
    if (missing_out && missing_cap > 0u) missing_out[0] = '\0';

    RosieStr missing;
    rosie_str_init(&missing, 64u);

#ifdef __APPLE__
    if (!native_probe_exe(ctx, "open")) {
        rosie_str_append(&missing, "open");
    }
    /* Probe Accessibility/Automation readiness only when osascript exists. */
    if (!native_probe_exe(ctx, "osascript")) {
        if (missing.len > 0u) rosie_str_append(&missing, ",");
        rosie_str_append(&missing, "osascript");
    }
#else
    if (!rosie_env("WAYLAND_DISPLAY") && !rosie_env("DISPLAY")) {
        rosie_str_append(&missing, "display_session");
    }
    if (!native_probe_exe(ctx, "xdg-open")) {
        if (missing.len > 0u) rosie_str_append(&missing, ",");
        rosie_str_append(&missing, "xdg-open");
    }
    if (!rosie_env("DBUS_SESSION_BUS_ADDRESS")) {
        if (missing.len > 0u) rosie_str_append(&missing, ",");
        rosie_str_append(&missing, "dbus_session");
    }
#endif

    bool ready = (missing.len == 0u);
    if (!ready && missing_out && missing_cap > 0u) {
        rosie_strlcpy(missing_out, missing.data, missing_cap);
    }
    rosie_str_clear(&missing);
    return ready;
}

#endif /* _WIN32 vs POSIX */

static void native_sleep_ms(void *ctx, uint32_t ms) {
    (void)ctx;
    rosie_sleep_ms(ms);
}

static const RosieOsActionsHost k_native_host = {
#ifdef _WIN32
    .os_name           = "win32",
#elif defined(__APPLE__)
    .os_name           = "macos",
#else
    .os_name           = "linux",
#endif
    .probe_exe         = native_probe_exe,
    .spawn_argv        = native_spawn_argv,
    .open_uri          = native_open_uri,
    .get_active_window = native_get_active_window,
    .move_to_trash     = native_move_to_trash,
    .check_permissions = native_check_permissions,
    .sleep_ms          = native_sleep_ms
};

const RosieOsActionsHost *rosie_os_actions_native_host(void) {
    return &k_native_host;
}

void rosie_os_actions_init(RosieOsActions *oa,
                           const RosieOsActionsHost *host_opt,
                           void *host_ctx) {
    if (!oa) return;
    memset(oa, 0, sizeof(*oa));
    oa->host     = host_opt ? host_opt : rosie_os_actions_native_host();
    oa->host_ctx = host_opt ? host_ctx : NULL;
}

/* ---------- 5. Portable File Stat & Atomic Copy Helpers ---------- */

static bool file_stat_info(const char *path,
                           bool *exists_out,
                           bool *is_dir_out,
                           bool *is_reg_out,
                           uint64_t *size_out) {
    if (exists_out) *exists_out = false;
    if (is_dir_out) *is_dir_out = false;
    if (is_reg_out) *is_reg_out = false;
    if (size_out)   *size_out   = 0u;
    if (!path || !*path) return false;

#ifdef _WIN32
    wchar_t wpath[MAX_PATH * 2];
    if (!win32_to_wide(path, wpath, (int)ROSIE_ARRAY_LEN(wpath))) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) return false;
    if (exists_out) *exists_out = true;
    if (is_dir_out) *is_dir_out = (fad.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
    if (is_reg_out) {
        *is_reg_out = (fad.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE)) == 0u;
    }
    if (size_out) {
        *size_out = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    }
    return true;
#else
    struct stat st;
    if (stat(path, &st) != 0) return false;
    if (exists_out) *exists_out = true;
    if (is_dir_out) *is_dir_out = S_ISDIR(st.st_mode);
    if (is_reg_out) *is_reg_out = S_ISREG(st.st_mode);
    if (size_out)   *size_out   = (st.st_size >= 0) ? (uint64_t)st.st_size : 0u;
    return true;
#endif
}

static _Atomic uint64_t s_copy_tmp_seq = 0u;

#ifndef _WIN32
/* TOCTOU-hardened open: walk every component of an absolute canonical path from `/` with
 * O_NOFOLLOW + O_DIRECTORY + O_CLOEXEC, then open the final leaf with O_NOFOLLOW + O_CLOEXEC.
 * Prevents symlink-swap races at any path segment between canonicalization and open! */
static int open_nofollow_walk(const char *canon_path, int leaf_flags) {
    if (!canon_path || canon_path[0] != '/') return -1;
    int dir_flags = O_RDONLY | O_DIRECTORY;
#  ifdef O_CLOEXEC
    dir_flags |= O_CLOEXEC;
#  endif
#  ifdef O_NOFOLLOW
    dir_flags |= O_NOFOLLOW;
#  endif
    int dirfd = -1;
    do {
        dirfd = open("/", dir_flags);
    } while (dirfd < 0 && errno == EINTR);
    if (dirfd < 0) return -1;

    const char *p = canon_path + 1;
    while (*p == '/') p++;
    if (!*p) {
        close(dirfd);
        return -1;
    }

    while (*p) {
        const char *slash = strchr(p, '/');
        if (slash) {
            const char *rest = slash;
            while (*rest == '/') rest++;
            if (*rest == '\0') {
                slash = NULL; /* Trailing slashes */
            }
        }
        size_t clen = slash ? (size_t)(slash - p) : strlen(p);
        while (clen > 0u && p[clen - 1u] == '/') clen--;
        if (clen == 0u || clen >= 256u ||
            (clen == 1u && p[0] == '.') ||
            (clen == 2u && p[0] == '.' && p[1] == '.')) {
            close(dirfd);
            return -1;
        }
        char comp[256];
        memcpy(comp, p, clen);
        comp[clen] = '\0';

        if (slash) {
            int next_fd = -1;
            do {
                next_fd = openat(dirfd, comp, dir_flags);
            } while (next_fd < 0 && errno == EINTR);
            close(dirfd);
            if (next_fd < 0) return -1;
            dirfd = next_fd;
            p = slash + 1;
            while (*p == '/') p++;
        } else {
            int lflags = leaf_flags;
#  ifdef O_NOFOLLOW
            lflags |= O_NOFOLLOW;
#  endif
#  ifdef O_CLOEXEC
            lflags |= O_CLOEXEC;
#  endif
            int fd = -1;
            do {
                fd = openat(dirfd, comp, lflags);
            } while (fd < 0 && errno == EINTR);
            close(dirfd);
            return fd;
        }
    }
    close(dirfd);
    return -1;
}

/* Safe rename: when `!allow_overwrite`, uses Linux renameat2(RENAME_NOREPLACE) with POSIX
 * atomic `link + unlink` fallback so a racing destination file is NEVER silently clobbered! */
static bool posix_safe_rename(const char *src_path, const char *dst_path,
                              bool allow_overwrite, bool is_reg_file, bool *exdev_out) {
    if (exdev_out) *exdev_out = false;
    if (allow_overwrite) {
        if (rename(src_path, dst_path) == 0) return true;
        if (errno == EXDEV && exdev_out) *exdev_out = true;
        return false;
    }
#  if defined(__linux__) && defined(SYS_renameat2)
    /* RENAME_NOREPLACE = (1 << 0) */
    if (syscall(SYS_renameat2, AT_FDCWD, src_path, AT_FDCWD, dst_path, 1u) == 0) {
        return true;
    }
    if (errno == EXDEV) {
        if (exdev_out) *exdev_out = true;
        return false;
    }
    if (errno == EEXIST) return false;
    if (errno != ENOSYS && errno != EINVAL) return false;
#  endif
    if (is_reg_file) {
        /* POSIX atomic non-clobbering move for regular files: link() fails with EEXIST if dst exists! */
        if (link(src_path, dst_path) == 0) {
            (void)unlink(src_path);
            return true;
        }
        if (errno == EXDEV && exdev_out) *exdev_out = true;
        return false;
    }
    /* Directory fallback on non-Linux POSIX: check lstat before rename. */
    struct stat dst_st;
    if (lstat(dst_path, &dst_st) == 0) return false;
    if (rename(src_path, dst_path) == 0) return true;
    if (errno == EXDEV && exdev_out) *exdev_out = true;
    return false;
}
#endif

static bool copy_file_atomic(const char *canon_src,
                             const char *canon_dst,
                             uint64_t max_bytes,
                             bool allow_overwrite,
                             uint64_t *copied_bytes_out) {
    if (copied_bytes_out) *copied_bytes_out = 0u;

#ifdef _WIN32
    wchar_t wsrc[MAX_PATH * 2];
    if (!win32_to_wide(canon_src, wsrc, (int)ROSIE_ARRAY_LEN(wsrc))) return false;
    /* Open source rejecting reparse points (symlink/junction TOCTOU guard). */
    HANDLE h_in = CreateFileW(wsrc, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h_in == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION src_info;
    if (!GetFileInformationByHandle(h_in, &src_info) ||
        (src_info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0u) {
        CloseHandle(h_in);
        return false;
    }

    unsigned long pid = (unsigned long)GetCurrentProcessId();
    uint64_t seq = atomic_fetch_add_explicit(&s_copy_tmp_seq, 1u, memory_order_relaxed) + 1u;
    char *tmp = rosie_asprintf("%s.rosie_tmp.%lu.%llu", canon_dst, pid, (unsigned long long)seq);
    if (!tmp) {
        CloseHandle(h_in);
        return false;
    }
    wchar_t wtmp[MAX_PATH * 2];
    if (!win32_to_wide(tmp, wtmp, (int)ROSIE_ARRAY_LEN(wtmp))) {
        CloseHandle(h_in);
        free(tmp);
        return false;
    }
    HANDLE h_out = CreateFileW(wtmp, GENERIC_WRITE, 0u, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (h_out == INVALID_HANDLE_VALUE) {
        CloseHandle(h_in);
        free(tmp);
        return false;
    }

    uint8_t *buf = (uint8_t *)malloc(ROSIE_OS_COPY_CHUNK_BYTES);
    if (!buf) {
        CloseHandle(h_in);
        CloseHandle(h_out);
        (void)DeleteFileW(wtmp);
        free(tmp);
        return false;
    }

    uint64_t total = 0u;
    bool io_ok     = true;
    for (;;) {
        DWORD nr = 0u;
        if (!ReadFile(h_in, buf, (DWORD)ROSIE_OS_COPY_CHUNK_BYTES, &nr, NULL)) {
            io_ok = false;
            break;
        }
        if (nr == 0u) break;
        if (max_bytes > 0u && ((uint64_t)nr > max_bytes || total > max_bytes - (uint64_t)nr)) {
            io_ok = false;
            break;
        }
        DWORD written = 0u;
        while (written < nr) {
            DWORD nw = 0u;
            if (!WriteFile(h_out, buf + written, nr - written, &nw, NULL) || nw == 0u) {
                io_ok = false;
                break;
            }
            written += nw;
        }
        if (!io_ok) break;
        total += (uint64_t)nr;
    }

    free(buf);
    if (io_ok) (void)FlushFileBuffers(h_out);
    CloseHandle(h_out);
    CloseHandle(h_in);

    if (!io_ok) {
        (void)DeleteFileW(wtmp);
        free(tmp);
        return false;
    }

    bool moved = false;
    wchar_t wdst[MAX_PATH * 2];
    if (win32_to_wide(canon_dst, wdst, (int)ROSIE_ARRAY_LEN(wdst))) {
        DWORD mflags = allow_overwrite ? MOVEFILE_REPLACE_EXISTING : 0u;
        moved = MoveFileExW(wtmp, wdst, mflags) != 0;
    }

    if (!moved) {
        (void)DeleteFileW(wtmp);
        free(tmp);
        return false;
    }

    free(tmp);
    if (copied_bytes_out) *copied_bytes_out = total;
    return true;
#else
    int in_fd = open_nofollow_walk(canon_src, O_RDONLY | O_NONBLOCK);
    if (in_fd < 0) return false;
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(in_fd, F_GETFD);
        if (fl >= 0) (void)fcntl(in_fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif
    struct stat ist;
    if (fstat(in_fd, &ist) != 0 || !S_ISREG(ist.st_mode)) {
        close(in_fd);
        return false;
    }

    int out_flags = O_WRONLY | O_CREAT | O_EXCL;
#  ifdef O_NOFOLLOW
    out_flags |= O_NOFOLLOW;
#  endif
#  ifdef O_CLOEXEC
    out_flags |= O_CLOEXEC;
#  endif
    unsigned long pid = (unsigned long)getpid();
    char *tmp = NULL;
    int out_fd = -1;
    for (int attempt = 0; attempt < 16; attempt++) {
        uint64_t seq = atomic_fetch_add_explicit(&s_copy_tmp_seq, 1u, memory_order_relaxed) + 1u;
        tmp = rosie_asprintf("%s.rosie_tmp.%lu.%llu", canon_dst, pid, (unsigned long long)seq);
        if (!tmp) {
            close(in_fd);
            return false;
        }
        do {
            out_fd = open(tmp, out_flags, (mode_t)0600);
        } while (out_fd < 0 && errno == EINTR);
        if (out_fd >= 0) break;
        int err = errno;
        free(tmp);
        tmp = NULL;
        if (err != EEXIST) {
            close(in_fd);
            return false;
        }
    }
    if (out_fd < 0 || !tmp) {
        close(in_fd);
        return false;
    }
#  ifndef O_CLOEXEC
    {
        int fl = fcntl(out_fd, F_GETFD);
        if (fl >= 0) (void)fcntl(out_fd, F_SETFD, fl | FD_CLOEXEC);
    }
#  endif

    uint8_t *buf = (uint8_t *)malloc(ROSIE_OS_COPY_CHUNK_BYTES);
    if (!buf) {
        close(in_fd);
        close(out_fd);
        (void)unlink(tmp);
        free(tmp);
        return false;
    }

    uint64_t total = 0u;
    bool io_ok     = true;
    for (;;) {
        ssize_t nr = read(in_fd, buf, ROSIE_OS_COPY_CHUNK_BYTES);
        if (nr < 0) {
            if (errno == EINTR) continue;
            io_ok = false;
            break;
        }
        if (nr == 0) break;
        size_t chunk = (size_t)nr;
        if (max_bytes > 0u && ((uint64_t)chunk > max_bytes || total > max_bytes - (uint64_t)chunk)) {
            io_ok = false;
            break;
        }
        size_t written = 0u;
        while (written < chunk) {
            ssize_t nw = write(out_fd, buf + written, chunk - written);
            if (nw < 0) {
                if (errno == EINTR) continue;
                io_ok = false;
                break;
            }
            if (nw == 0) {
                io_ok = false;
                break;
            }
            written += (size_t)nw;
        }
        if (!io_ok) break;
        total += (uint64_t)chunk;
    }

    free(buf);
    if (io_ok && fsync(out_fd) != 0 && errno != EINVAL && errno != EROFS) io_ok = false;
    if (close(out_fd) != 0) io_ok = false;
    (void)close(in_fd);

    if (!io_ok) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }

    if (!posix_safe_rename(tmp, canon_dst, allow_overwrite, true, NULL)) {
        (void)unlink(tmp);
        free(tmp);
        return false;
    }

    free(tmp);
    if (copied_bytes_out) *copied_bytes_out = total;
    return true;
#endif
}

static int cmp_str_ptrs(const void *a, const void *b) {
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return strcmp(sa, sb);
}

/* ---------- 6. Authz-Enforced Filesystem Operations ---------- */

bool rosie_os_fs_list(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *dir,
                      char *out,
                      size_t out_cap,
                      RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);
    if (out && out_cap > 0u) out[0] = '\0';

    if (!oa || !oa->host || !authz || !dir || !*dir) {
        set_err(r, "invalid arguments to fs_list");
        return false;
    }

    char canon[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]               = {0};
    RosieAuthzDecision dec = rosie_authz_check_path(authz, dir, ROSIE_OP_READ,
                                                    canon, sizeof(canon),
                                                    reason, sizeof(reason));
    r->authz = dec;
    if (dec != ROSIE_AUTHZ_ALLOW) {
        set_err(r, reason);
        audit_action(oa, authz, "fs_list", dir, dec, reason);
        return false;
    }

    RosieVec entries;
    rosie_vec_init(&entries, free);

#ifdef _WIN32
    char pattern[ROSIE_OS_CANON_CAP];
    int pn = snprintf(pattern, sizeof(pattern), "%s\\*", canon);
    if (pn < 0 || (size_t)pn >= sizeof(pattern)) {
        rosie_vec_clear(&entries);
        set_err(r, "directory path too long");
        return false;
    }
    wchar_t wpat[MAX_PATH * 2];
    if (!win32_to_wide(pattern, wpat, (int)ROSIE_ARRAY_LEN(wpat))) {
        rosie_vec_clear(&entries);
        set_err(r, "utf-8 conversion failed");
        return false;
    }
    WIN32_FIND_DATAW fd;
    HANDLE hf = FindFirstFileW(wpat, &fd);
    if (hf == INVALID_HANDLE_VALUE) {
        rosie_vec_clear(&entries);
        set_err(r, "failed to open directory");
        return false;
    }
    do {
        char name[512];
        if (!win32_from_wide(fd.cFileName, name, (int)sizeof(name))) continue;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;
        char *child = rosie_fs_join(canon, name);
        bool sens = rosie_authz_is_sensitive_path(name) ||
                    (child && rosie_authz_is_sensitive_path(child));
        free(child);
        if (sens) continue;
        bool is_d = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0u;
        char *entry = is_d ? rosie_asprintf("%s/", name) : rosie_strdup(name);
        if (entry && !rosie_vec_push(&entries, entry)) free(entry);
    } while (FindNextFileW(hf, &fd));
    FindClose(hf);
#else
    DIR *dp = opendir(canon);
    if (!dp) {
        rosie_vec_clear(&entries);
        set_err(r, "failed to open directory");
        return false;
    }
    struct dirent *de = NULL;
    while ((de = readdir(dp)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char *child = rosie_fs_join(canon, de->d_name);
        if (rosie_authz_is_sensitive_path(de->d_name) ||
            (child && rosie_authz_is_sensitive_path(child))) {
            free(child);
            continue;
        }
        bool is_d   = false;
        if (child) {
            (void)file_stat_info(child, NULL, &is_d, NULL, NULL);
            free(child);
        }
        char *entry = is_d ? rosie_asprintf("%s/", de->d_name) : rosie_strdup(de->d_name);
        if (entry && !rosie_vec_push(&entries, entry)) free(entry);
    }
    closedir(dp);
#endif

    if (entries.len > 1u) {
        qsort(entries.items, entries.len, sizeof(entries.items[0]), cmp_str_ptrs);
    }

    RosieStr listing;
    rosie_str_init(&listing, 256u);
    for (size_t i = 0u; i < entries.len; i++) {
        (void)rosie_str_append(&listing, (const char *)entries.items[i]);
        (void)rosie_str_append_char(&listing, '\n');
    }
    rosie_vec_clear(&entries);

    if (out && out_cap > 0u) {
        rosie_strlcpy(out, listing.data ? listing.data : "", out_cap);
    }
    rosie_strlcpy(r->output, listing.data ? listing.data : "", sizeof(r->output));
    rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
    rosie_str_clear(&listing);

    r->ok        = true;
    r->exit_code = 0;
    audit_action(oa, authz, "fs_list", canon, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

bool rosie_os_fs_copy(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *src,
                      const char *dst,
                      bool overwrite,
                      RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !src || !*src || !dst || !*dst) {
        set_err(r, "invalid arguments to fs_copy");
        return false;
    }

    char canon_src[ROSIE_OS_CANON_CAP] = {0};
    char canon_dst[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]                   = {0};

    RosieAuthzDecision dec_src = rosie_authz_check_path(authz, src, ROSIE_OP_READ,
                                                        canon_src, sizeof(canon_src),
                                                        reason, sizeof(reason));
    if (dec_src != ROSIE_AUTHZ_ALLOW) {
        r->authz = dec_src;
        set_err(r, reason);
        audit_action(oa, authz, "fs_copy", src, dec_src, reason);
        return false;
    }

    RosieAuthzDecision dec_dst = rosie_authz_check_path(authz, dst, ROSIE_OP_WRITE,
                                                        canon_dst, sizeof(canon_dst),
                                                        reason, sizeof(reason));
    if (dec_dst != ROSIE_AUTHZ_ALLOW) {
        r->authz = dec_dst;
        set_err(r, reason);
        audit_action(oa, authz, "fs_copy", dst, dec_dst, reason);
        return false;
    }

    if (paths_same_canon(canon_src, canon_dst)) {
        r->authz = ROSIE_AUTHZ_DENY;
        set_err(r, "source and destination are identical");
        return false;
    }

    bool src_exists = false;
    bool src_is_dir = false;
    bool src_is_reg = false;
    uint64_t src_sz = 0u;
    if (!file_stat_info(canon_src, &src_exists, &src_is_dir, &src_is_reg, &src_sz) || !src_exists) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "source file does not exist");
        return false;
    }
    if (src_is_dir || !src_is_reg) {
        r->authz = ROSIE_AUTHZ_DENY;
        set_err(r, "fs_copy only supports regular files");
        return false;
    }

    if (src_sz > ROSIE_OS_MAX_COPY_TIER1_BYTES && !authz->tier2_confirmed) {
        r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
        set_err(r, "file exceeds 250 MB limit; Tier-2 confirmation required");
        audit_action(oa, authz, "fs_copy", canon_src, ROSIE_AUTHZ_NEEDS_TIER2, r->error);
        return false;
    }

    bool dst_exists = false;
    bool dst_is_dir = false;
    (void)file_stat_info(canon_dst, &dst_exists, &dst_is_dir, NULL, NULL);
    if (dst_exists) {
        if (dst_is_dir) {
            r->authz = ROSIE_AUTHZ_DENY;
            set_err(r, "destination is a directory");
            return false;
        }
        if (!overwrite) {
            r->authz = ROSIE_AUTHZ_DENY;
            set_err(r, "destination exists and overwrite is false");
            return false;
        }
        if (!authz->tier2_confirmed) {
            r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
            set_err(r, "overwriting existing file requires Tier-2 confirmation");
            audit_action(oa, authz, "fs_copy", canon_dst, ROSIE_AUTHZ_NEEDS_TIER2, r->error);
            return false;
        }
    }

    char *parent = rosie_fs_dirname(canon_dst);
    if (parent) {
        (void)rosie_fs_mkdir_p(parent);
        free(parent);
    }

    uint64_t copy_cap = authz->tier2_confirmed ? 0u : ROSIE_OS_MAX_COPY_TIER1_BYTES;
    bool allow_overwrite = overwrite && authz->tier2_confirmed;
    uint64_t copied = 0u;
    if (!copy_file_atomic(canon_src, canon_dst, copy_cap, allow_overwrite, &copied)) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "atomic file copy failed");
        return false;
    }

    rosie_strlcpy(r->resolved_target, canon_dst, sizeof(r->resolved_target));
    r->authz     = ROSIE_AUTHZ_ALLOW;
    r->ok        = true;
    r->exit_code = 0;
    audit_action(oa, authz, "fs_copy", canon_dst, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

bool rosie_os_fs_move(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *src,
                      const char *dst,
                      bool overwrite,
                      RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !src || !*src || !dst || !*dst) {
        set_err(r, "invalid arguments to fs_move");
        return false;
    }

    char canon_src[ROSIE_OS_CANON_CAP] = {0};
    char canon_dst[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]                   = {0};

    RosieAuthzDecision dec_src = rosie_authz_check_path(authz, src, ROSIE_OP_WRITE,
                                                        canon_src, sizeof(canon_src),
                                                        reason, sizeof(reason));
    if (dec_src != ROSIE_AUTHZ_ALLOW) {
        r->authz = dec_src;
        set_err(r, reason);
        audit_action(oa, authz, "fs_move", src, dec_src, reason);
        return false;
    }

    RosieAuthzDecision dec_dst = rosie_authz_check_path(authz, dst, ROSIE_OP_WRITE,
                                                        canon_dst, sizeof(canon_dst),
                                                        reason, sizeof(reason));
    if (dec_dst != ROSIE_AUTHZ_ALLOW) {
        r->authz = dec_dst;
        set_err(r, reason);
        audit_action(oa, authz, "fs_move", dst, dec_dst, reason);
        return false;
    }

    bool src_exists = false;
    bool src_is_dir = false;
    bool src_is_reg = false;
    uint64_t src_sz = 0u;
    if (!file_stat_info(canon_src, &src_exists, &src_is_dir, &src_is_reg, &src_sz) || !src_exists) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "source path does not exist");
        return false;
    }

    if (paths_same_canon(canon_src, canon_dst)) {
        rosie_strlcpy(r->resolved_target, canon_dst, sizeof(r->resolved_target));
        r->authz     = ROSIE_AUTHZ_ALLOW;
        r->ok        = true;
        r->exit_code = 0;
        return true;
    }

    bool dst_exists = false;
    (void)file_stat_info(canon_dst, &dst_exists, NULL, NULL, NULL);
    if (dst_exists) {
        if (!overwrite) {
            r->authz = ROSIE_AUTHZ_DENY;
            set_err(r, "destination exists and overwrite is false");
            return false;
        }
        if (!authz->tier2_confirmed) {
            r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
            set_err(r, "overwriting existing destination requires Tier-2 confirmation");
            audit_action(oa, authz, "fs_move", canon_dst, ROSIE_AUTHZ_NEEDS_TIER2, r->error);
            return false;
        }
    }

    char *parent = rosie_fs_dirname(canon_dst);
    if (parent) {
        (void)rosie_fs_mkdir_p(parent);
        free(parent);
    }

    bool allow_overwrite = overwrite && authz->tier2_confirmed;
    bool renamed = false;
    bool exdev   = false;
#ifdef _WIN32
    wchar_t wsrc[MAX_PATH * 2];
    wchar_t wdst[MAX_PATH * 2];
    if (win32_to_wide(canon_src, wsrc, (int)ROSIE_ARRAY_LEN(wsrc)) &&
        win32_to_wide(canon_dst, wdst, (int)ROSIE_ARRAY_LEN(wdst))) {
        DWORD flags = allow_overwrite ? MOVEFILE_REPLACE_EXISTING : 0u;
        renamed = MoveFileExW(wsrc, wdst, flags) != 0;
        if (!renamed && GetLastError() == ERROR_NOT_SAME_DEVICE) {
            exdev = true;
        }
    }
#else
    renamed = posix_safe_rename(canon_src, canon_dst, allow_overwrite, src_is_reg, &exdev);
#endif

    if (!renamed && exdev) {
        if (src_is_dir || !src_is_reg) {
            r->authz = ROSIE_AUTHZ_ALLOW;
            set_err(r, "cross-filesystem non-regular move not supported");
            return false;
        }
        if (src_sz > ROSIE_OS_MAX_COPY_TIER1_BYTES && !authz->tier2_confirmed) {
            r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
            set_err(r, "cross-filesystem move >250 MB requires Tier-2 confirmation");
            return false;
        }
        uint64_t copy_cap = authz->tier2_confirmed ? 0u : ROSIE_OS_MAX_COPY_TIER1_BYTES;
        uint64_t copied = 0u;
        if (!copy_file_atomic(canon_src, canon_dst, copy_cap, allow_overwrite, &copied)) {
            r->authz = ROSIE_AUTHZ_ALLOW;
            set_err(r, "cross-filesystem copy fallback failed");
            return false;
        }
        uint64_t dst_sz = 0u;
        bool dst_ok = file_stat_info(canon_dst, NULL, NULL, NULL, &dst_sz) &&
                      copied == src_sz && dst_sz == src_sz;
        if (!dst_ok) {
            (void)rosie_fs_unlink(canon_dst);
            r->authz = ROSIE_AUTHZ_ALLOW;
            set_err(r, "cross-filesystem copy verification mismatch");
            return false;
        }
        if (!rosie_fs_unlink(canon_src)) {
            r->authz = ROSIE_AUTHZ_ALLOW;
            set_err(r, "cross-filesystem unlink of source failed");
            return false;
        }
        renamed = true;
    }

    if (!renamed) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "file move failed");
        return false;
    }

    rosie_strlcpy(r->resolved_target, canon_dst, sizeof(r->resolved_target));
    r->authz     = ROSIE_AUTHZ_ALLOW;
    r->ok        = true;
    r->exit_code = 0;
    audit_action(oa, authz, "fs_move", canon_dst, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

bool rosie_os_fs_mkdir(RosieOsActions *oa,
                       const RosieAuthzCtx *authz,
                       const char *dir,
                       RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !dir || !*dir) {
        set_err(r, "invalid arguments to fs_mkdir");
        return false;
    }

    char canon[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]               = {0};
    RosieAuthzDecision dec = rosie_authz_check_path(authz, dir, ROSIE_OP_WRITE,
                                                    canon, sizeof(canon),
                                                    reason, sizeof(reason));
    r->authz = dec;
    if (dec != ROSIE_AUTHZ_ALLOW) {
        set_err(r, reason);
        audit_action(oa, authz, "fs_mkdir", dir, dec, reason);
        return false;
    }

    if (!rosie_fs_mkdir_p(canon)) {
        set_err(r, "failed to create directory");
        return false;
    }

    rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
    r->ok        = true;
    r->exit_code = 0;
    audit_action(oa, authz, "fs_mkdir", canon, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

bool rosie_os_fs_delete(RosieOsActions *oa,
                        const RosieAuthzCtx *authz,
                        const char *path,
                        bool to_trash,
                        RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !path || !*path) {
        set_err(r, "invalid arguments to fs_delete");
        return false;
    }

    char canon[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]               = {0};
    /* ROSIE_OP_DELETE enforces jail + sensitive deny + ALWAYS Tier-2 gate. */
    RosieAuthzDecision dec = rosie_authz_check_path(authz, path, ROSIE_OP_DELETE,
                                                    canon, sizeof(canon),
                                                    reason, sizeof(reason));
    r->authz = dec;
    if (dec != ROSIE_AUTHZ_ALLOW) {
        set_err(r, reason);
        audit_action(oa, authz, "fs_delete", path, dec, reason);
        return false;
    }
    if (!authz->tier2_confirmed) {
        r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
        set_err(r, "file deletion always requires Tier-2 confirmation");
        return false;
    }

    bool exists = false;
    bool is_dir = false;
    if (!file_stat_info(canon, &exists, &is_dir, NULL, NULL) || !exists) {
        set_err(r, "target path does not exist");
        return false;
    }

    bool removed = false;
    if (to_trash) {
        if (!oa->host->move_to_trash) {
            set_err(r, "host does not support move_to_trash");
            return false;
        }
        removed = oa->host->move_to_trash(oa->host_ctx, canon);
    } else {
#ifdef _WIN32
        wchar_t wpath[MAX_PATH * 2];
        if (win32_to_wide(canon, wpath, (int)ROSIE_ARRAY_LEN(wpath))) {
            removed = is_dir ? (RemoveDirectoryW(wpath) != 0) : (DeleteFileW(wpath) != 0);
        }
#else
        removed = is_dir ? (rmdir(canon) == 0) : (remove(canon) == 0);
#endif
    }

    if (!removed) {
        set_err(r, to_trash ? "failed to move target to trash" : "failed to delete target");
        return false;
    }

    rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
    r->ok        = true;
    r->exit_code = 0;
    audit_action(oa, authz, to_trash ? "fs_trash" : "fs_delete", canon, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

/* ---------- 7. Command Safety Classifier (Tier-3 Blocklist + Tier-1 Allowlist) ---------- */

typedef enum {
    CMD_CLASS_DENY_TIER3 = 0,
    CMD_CLASS_ALLOW_TIER1,
    CMD_CLASS_NEEDS_TIER2
} CmdSafetyClass;

/* Strip optional `.exe` suffix into `out` (lowercased basename). */
static void normalize_cmd_name(const char *argv0, char *out, size_t cap) {
    const char *base = path_basename_ptr(argv0);
    size_t o = 0u;
    for (const char *p = base; *p && o + 1u < cap; p++) {
        out[o++] = ascii_tolower_ch(*p);
    }
    out[o] = '\0';
    if (o > 4u && strcmp(out + o - 4u, ".exe") == 0) {
        out[o - 4u] = '\0';
    }
}

static bool arg_is_catastrophic_target(const char *arg) {
    if (!arg || !*arg) return false;
    char norm[256];
    size_t o = 0u;
    for (const char *p = arg; *p && o + 1u < sizeof(norm); p++) {
        char ch = (*p == '\\') ? '/' : ascii_tolower_ch(*p);
        /* Collapse redundant slashes (`//` -> `/`) */
        if (ch == '/' && o > 0u && norm[o - 1u] == '/') continue;
        norm[o++] = ch;
    }
    norm[o] = '\0';
    /* Collapse `/./` segments and trailing `/.` so `/./` and `/etc/.` cannot bypass checks! */
    for (;;) {
        char *dot = strstr(norm, "/./");
        if (!dot) break;
        memmove(dot, dot + 2, strlen(dot + 2) + 1u);
    }
    o = strlen(norm);
    while (o > 2u && norm[o - 2u] == '/' && norm[o - 1u] == '.') {
        o -= 2u;
        norm[o] = '\0';
    }
    if (strcmp(norm, "/.") == 0) rosie_strlcpy(norm, "/", sizeof(norm));
    o = strlen(norm);
    while (o > 1u && norm[o - 1u] == '/') norm[--o] = '\0';

    static const char *const k_critical[] = {
        "/", "/*", "~", "~/*", "$home", "${home}",
        "/etc", "/usr", "/boot", "/sys", "/proc", "/dev", "/var", "/bin", "/lib", "/home",
        "c:", "c:/", "c:/*", "c:/windows", "c:/users", "c:/program files"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_critical); i++) {
        if (strcmp(norm, k_critical[i]) == 0) return true;
    }
    return false;
}

static bool arg_contains_shell_rce_pattern(const char *arg) {
    if (!arg || !*arg) return false;
    if (strstr(arg, ":(){") != NULL) return true; /* fork bomb */
    if (ascii_icontains(arg, "rm -rf /") || ascii_icontains(arg, "rm -fr /") ||
        ascii_icontains(arg, "--no-preserve-root") ||
        ascii_icontains(arg, "mkfs.") ||
        ascii_icontains(arg, "of=/dev/")) {
        return true;
    }
    if ((ascii_icontains(arg, "curl") || ascii_icontains(arg, "wget")) &&
        (ascii_icontains(arg, "|sh") || ascii_icontains(arg, "| sh") ||
         ascii_icontains(arg, "|bash") || ascii_icontains(arg, "| bash") ||
         ascii_icontains(arg, "|zsh") || ascii_icontains(arg, "| zsh") ||
         ascii_icontains(arg, "| iex") || ascii_icontains(arg, "|iex") ||
         ascii_icontains(arg, "invoke-expression"))) {
        return true;
    }
    return false;
}

static bool arg_mentions_sensitive_path(const char *arg) {
    if (!arg || !*arg) return false;
    if (rosie_authz_is_sensitive_path(arg)) return true;
    static const char *const k_sens[] = {
        ".ssh", ".gnupg", ".aws", ".kube", ".azure", ".gcloud", "keyrings", "keyring",
        "/etc/shadow", "/etc/gshadow", "/etc/sudoers", "/proc/",
        "config.toml", ".env", "id_rsa", "id_ed25519", "id_ecdsa", "id_dsa",
        ".pem", ".key", ".p12", ".pfx", ".kdbx", ".ppk", ".jks", ".keystore", ".gpg",
        ".netrc", ".git-credentials", ".npmrc", ".pypirc", ".pgpass", ".vault-token",
        "audit.jsonl", "speakers.json", ".hmac.key", "server_token", "remote_token",
        "bitwarden", "1password", "keepass", "login data", "logins.json", "key4.db",
        "cert9.db", "cookies.sqlite", "local state", "credentials.json", ".password-store"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_sens); i++) {
        if (ascii_icontains(arg, k_sens[i])) return true;
    }
    return false;
}

static bool dir_has_git_marker_inside_jail(const RosieAuthzCtx *authz, const char *canon_dir) {
    if (!authz || !canon_dir || !*canon_dir) return false;
    char cur[ROSIE_OS_CANON_CAP];
    rosie_strlcpy(cur, canon_dir, sizeof(cur));
    for (int depth = 0; depth < 32; depth++) {
        /* Stop walking up if `cur` is no longer inside the path jail. */
        if (rosie_authz_check_path(authz, cur, ROSIE_OP_READ, NULL, 0u, NULL, 0u) != ROSIE_AUTHZ_ALLOW) {
            return false;
        }
        char *gitp = rosie_fs_join(cur, ".git");
        bool has_git = (gitp && rosie_fs_exists(gitp));
        free(gitp);
        if (has_git) return true;
        char *parent = rosie_fs_dirname(cur);
        if (!parent || strcmp(parent, cur) == 0) {
            free(parent);
            break;
        }
        rosie_strlcpy(cur, parent, sizeof(cur));
        free(parent);
    }
    return false;
}

static CmdSafetyClass classify_command(const RosieAuthzCtx *authz,
                                       const char *work_dir,
                                       const char *const *argv,
                                       size_t argc,
                                       char *reason_out,
                                       size_t reason_cap) {
    if (!argv || argc == 0u || !argv[0] || !argv[0][0]) {
        rosie_strlcpy(reason_out, "empty command", reason_cap);
        return CMD_CLASS_DENY_TIER3;
    }

    char cmd[64];
    normalize_cmd_name(argv[0], cmd, sizeof(cmd));

    /* 1. Hard Tier-3 Catastrophic Blocklist (ALWAYS DENY, even with Tier-2). */
    static const char *const k_tier3_cmds[] = {
        "mkfs", "fdisk", "parted", "gdisk", "sfdisk", "wipefs", "blkdiscard",
        "format", "diskpart", "bcdedit",
        "shutdown", "reboot", "poweroff", "halt", "init", "telinit",
        "insmod", "rmmod", "modprobe",
        "sudo", "su", "doas", "pkexec", "runas"
    };
    if (strncmp(cmd, "mkfs.", 5) == 0) {
        rosie_strlcpy(reason_out, "Tier-3 hard block: filesystem formatting forbidden", reason_cap);
        return CMD_CLASS_DENY_TIER3;
    }
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_tier3_cmds); i++) {
        if (strcmp(cmd, k_tier3_cmds[i]) == 0) {
            rosie_strlcpy(reason_out, "Tier-3 hard block: catastrophic/privileged command", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
    }

    /* Check `dd` targeting raw block devices. */
    if (strcmp(cmd, "dd") == 0) {
        for (size_t i = 1u; i < argc; i++) {
            if (ascii_icontains(argv[i], "of=/dev/") ||
                ascii_icontains(argv[i], "/dev/sd") ||
                ascii_icontains(argv[i], "/dev/nvme") ||
                ascii_icontains(argv[i], "/dev/vd") ||
                ascii_icontains(argv[i], "/dev/hd") ||
                ascii_icontains(argv[i], "/dev/mmcblk") ||
                ascii_icontains(argv[i], "/dev/disk") ||
                ascii_icontains(argv[i], "physicaldrive")) {
                rosie_strlcpy(reason_out, "Tier-3 hard block: dd to block device forbidden", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
        }
    }

    /* Check `rm` / `rmdir` / `del` / `shred` / recursive `chmod`/`chown` on root/system dirs. */
    bool is_rm = (strcmp(cmd, "rm") == 0 || strcmp(cmd, "rmdir") == 0 ||
                  strcmp(cmd, "del") == 0 || strcmp(cmd, "erase") == 0 ||
                  strcmp(cmd, "remove-item") == 0);
    bool is_perm = (strcmp(cmd, "chmod") == 0 || strcmp(cmd, "chown") == 0);
    bool has_recursive = false;
    for (size_t i = 1u; i < argc; i++) {
        const char *a = argv[i];
        if (!a) continue;
        if (arg_contains_shell_rce_pattern(a)) {
            rosie_strlcpy(reason_out, "Tier-3 hard block: catastrophic/RCE pattern in arguments", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
        if (a[0] == '-' && a[1] != '-' && (strchr(a, 'r') || strchr(a, 'R'))) {
            has_recursive = true;
        }
        if (strcmp(a, "--recursive") == 0 || ascii_ieq(a, "/s") || ascii_ieq(a, "-recurse")) {
            has_recursive = true;
        }
        if (is_rm && arg_is_catastrophic_target(a)) {
            rosie_strlcpy(reason_out, "Tier-3 hard block: destructive deletion on critical path", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
        if (strcmp(cmd, "shred") == 0 && (ascii_icontains(a, "/dev/") || arg_is_catastrophic_target(a))) {
            rosie_strlcpy(reason_out, "Tier-3 hard block: shred on device or critical path", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
    }
    if (is_perm && has_recursive) {
        for (size_t i = 1u; i < argc; i++) {
            if (arg_is_catastrophic_target(argv[i])) {
                rosie_strlcpy(reason_out, "Tier-3 hard block: recursive chmod/chown on critical path", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
        }
    }

    /* Reject sensitive path tokens in command args outright. */
    for (size_t i = 1u; i < argc; i++) {
        if (arg_mentions_sensitive_path(argv[i])) {
            rosie_strlcpy(reason_out, "sensitive credential path denied in command args", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
    }

    /* 2. Strict Read-Only Tier-1 Allowlist (no `cat`, no shells, no arbitrary file readers). */
    if (strcmp(cmd, "pwd") == 0 || strcmp(cmd, "uname") == 0 ||
        strcmp(cmd, "whoami") == 0 || strcmp(cmd, "hostname") == 0 ||
        strcmp(cmd, "uptime") == 0 || strcmp(cmd, "id") == 0 ||
        strcmp(cmd, "nproc") == 0 || strcmp(cmd, "arch") == 0 ||
        strcmp(cmd, "df") == 0) {
        return CMD_CLASS_ALLOW_TIER1;
    }

    if (strcmp(cmd, "date") == 0) {
        /* Block file-read (-f/--file) and clock-set (-s/--set) flags on Tier-1 `date`. */
        for (size_t i = 1u; i < argc; i++) {
            const char *a = argv[i];
            if (!a) continue;
            if (strcmp(a, "-f") == 0 || strncmp(a, "-f", 2) == 0 ||
                strcmp(a, "-s") == 0 || strncmp(a, "-s", 2) == 0 ||
                strcmp(a, "--file") == 0 || strncmp(a, "--file=", 7) == 0 ||
                strcmp(a, "--set") == 0 || strncmp(a, "--set=", 6) == 0 ||
                (a[0] == '-' && a[1] != '-' &&
                 (strchr(a + 1, 'f') != NULL || strchr(a + 1, 's') != NULL))) {
                rosie_strlcpy(reason_out, "date file/set option requires Tier-2 confirmation", reason_cap);
                return CMD_CLASS_NEEDS_TIER2;
            }
        }
        return CMD_CLASS_ALLOW_TIER1;
    }

    if (strcmp(cmd, "ls") == 0) {
        if (!authz) {
            rosie_strlcpy(reason_out, "ls requires authz context", reason_cap);
            return CMD_CLASS_DENY_TIER3;
        }
        bool end_of_flags = false;
        size_t n_path_args = 0u;
        for (size_t i = 1u; i < argc; i++) {
            const char *a = argv[i];
            if (!a || !*a) continue;
            if (strstr(a, "..") != NULL) {
                rosie_strlcpy(reason_out, "path traversal in ls denied", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            if (!end_of_flags && strcmp(a, "--") == 0) {
                end_of_flags = true;
                continue;
            }
            if (!end_of_flags && a[0] == '-') {
                /* Block -L / -H / --dereference symlink escape flags! */
                if (strcmp(a, "-L") == 0 || strcmp(a, "-H") == 0 ||
                    strcmp(a, "--dereference") == 0 ||
                    strncmp(a, "--dereference-", 14) == 0 ||
                    (a[1] != '-' && (strchr(a + 1, 'L') != NULL || strchr(a + 1, 'H') != NULL))) {
                    rosie_strlcpy(reason_out, "ls symlink dereference (-L/-H/--dereference) denied", reason_cap);
                    return CMD_CLASS_DENY_TIER3;
                }
                continue;
            }
            n_path_args++;
            /* Validate every non-flag path argument against the C17 path jail. */
            char joined_p[ROSIE_OS_CANON_CAP];
            const char *target_p = a;
            if (!rosie_fs_is_abs(a)) {
                if (!work_dir || !*work_dir) {
                    rosie_strlcpy(reason_out, "ls relative path requires explicit jailed directory", reason_cap);
                    return CMD_CLASS_DENY_TIER3;
                }
                int pn = snprintf(joined_p, sizeof(joined_p), "%s/%s", work_dir, a);
                if (pn < 0 || (size_t)pn >= sizeof(joined_p)) {
                    rosie_strlcpy(reason_out, "ls path too long", reason_cap);
                    return CMD_CLASS_DENY_TIER3;
                }
                target_p = joined_p;
            }
            char p_rsn[128] = {0};
            RosieAuthzDecision pdec = rosie_authz_check_path(authz, target_p, ROSIE_OP_READ,
                                                             NULL, 0u, p_rsn, sizeof(p_rsn));
            if (pdec == ROSIE_AUTHZ_DENY) {
                rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "ls target denied by path jail", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            if (pdec == ROSIE_AUTHZ_NEEDS_TIER2) {
                rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "ls target requires Tier-2", reason_cap);
                return CMD_CLASS_NEEDS_TIER2;
            }
        }
        /* Never allow bare `ls` against daemon CWD: require an explicit jailed directory! */
        if (n_path_args == 0u) {
            if (!work_dir || !*work_dir) {
                rosie_strlcpy(reason_out, "bare ls without jailed directory denied", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            char p_rsn[128] = {0};
            RosieAuthzDecision pdec = rosie_authz_check_path(authz, work_dir, ROSIE_OP_READ,
                                                             NULL, 0u, p_rsn, sizeof(p_rsn));
            if (pdec == ROSIE_AUTHZ_DENY) {
                rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "ls directory denied by path jail", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            if (pdec == ROSIE_AUTHZ_NEEDS_TIER2) {
                rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "ls directory requires Tier-2", reason_cap);
                return CMD_CLASS_NEEDS_TIER2;
            }
        }
        return CMD_CLASS_ALLOW_TIER1;
    }

    if (strcmp(cmd, "git") == 0 && argc >= 2u) {
        /* Reject git flags that can execute arbitrary commands, escape repo, or mutate/read files. */
        for (size_t i = 1u; i < argc; i++) {
            const char *a = argv[i];
            if (!a) continue;
            if (strcmp(a, "--no-index") == 0 || strncmp(a, "--no-index=", 11) == 0) {
                rosie_strlcpy(reason_out, "git --no-index arbitrary file read denied", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            if (strcmp(a, "-c") == 0 ||
                strncmp(a, "--config", 8) == 0 ||
                strncmp(a, "--exec", 6) == 0 ||
                strncmp(a, "--upload-pack", 13) == 0 ||
                strncmp(a, "--ext-diff", 10) == 0 ||
                strncmp(a, "--output", 8) == 0 ||
                strcmp(a, "-o") == 0 ||
                strcmp(a, "-O") == 0 || strncmp(a, "-O", 2) == 0 ||
                strcmp(a, "--edit-description") == 0 || strncmp(a, "--edit-description=", 19) == 0 ||
                strcmp(a, "-C") == 0 || strncmp(a, "-C", 2) == 0 ||
                strcmp(a, "--move") == 0 || strncmp(a, "--move=", 7) == 0 ||
                strcmp(a, "--force") == 0 ||
                strcmp(a, "--set-upstream-to") == 0 || strncmp(a, "--set-upstream-to=", 18) == 0 ||
                strcmp(a, "-D") == 0 || strcmp(a, "-d") == 0 ||
                strncmp(a, "--git-dir", 9) == 0 ||
                strncmp(a, "--work-tree", 11) == 0 ||
                strncmp(a, "--src-prefix", 12) == 0 ||
                strncmp(a, "--dst-prefix", 12) == 0) {
                rosie_strlcpy(reason_out, "git option requires Tier-2 confirmation", reason_cap);
                return CMD_CLASS_NEEDS_TIER2;
            }
        }
        const char *sub = argv[1];
        if (strcmp(sub, "status") == 0 || strcmp(sub, "log") == 0 ||
            strcmp(sub, "diff") == 0 || strcmp(sub, "rev-parse") == 0 ||
            strcmp(sub, "show") == 0 || strcmp(sub, "describe") == 0) {
            /* Require an explicit jailed working directory inside a git repo so `git diff`
             * can NEVER fall back to implicit `--no-index` arbitrary file read outside jail! */
            if (!authz || !work_dir || !*work_dir) {
                rosie_strlcpy(reason_out, "git read requires explicit jailed working directory", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            char canon_wd[ROSIE_OS_CANON_CAP] = {0};
            char wd_rsn[128] = {0};
            RosieAuthzDecision wd_dec = rosie_authz_check_path(authz, work_dir, ROSIE_OP_READ,
                                                               canon_wd, sizeof(canon_wd),
                                                               wd_rsn, sizeof(wd_rsn));
            if (wd_dec == ROSIE_AUTHZ_DENY) {
                rosie_strlcpy(reason_out, wd_rsn[0] ? wd_rsn : "git work_dir denied by path jail", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            if (wd_dec == ROSIE_AUTHZ_NEEDS_TIER2) {
                rosie_strlcpy(reason_out, wd_rsn[0] ? wd_rsn : "git work_dir requires Tier-2", reason_cap);
                return CMD_CLASS_NEEDS_TIER2;
            }
            if (strcmp(sub, "diff") == 0 && !dir_has_git_marker_inside_jail(authz, canon_wd)) {
                rosie_strlcpy(reason_out, "git diff outside a jailed git repository denied (implicit --no-index blocked)", reason_cap);
                return CMD_CLASS_DENY_TIER3;
            }
            /* Validate every non-flag argument so absolute/home/traversal paths can never escape jail. */
            bool past_dd = false;
            for (size_t i = 2u; i < argc; i++) {
                const char *a = argv[i];
                if (!a || !*a) continue;
                if (!past_dd && strcmp(a, "--") == 0) {
                    past_dd = true;
                    continue;
                }
                if (!past_dd && a[0] == '-') continue;
                /* Reject absolute paths, home expansion, drive letters, path traversal, or :(magic) pathspecs. */
                if (a[0] == '/' || a[0] == '\\' || a[0] == '~' ||
                    strstr(a, "..") != NULL ||
                    strncmp(a, ":(", 2) == 0 ||
                    (isalpha((unsigned char)a[0]) && a[1] == ':')) {
                    rosie_strlcpy(reason_out, "git path argument outside jail denied", reason_cap);
                    return CMD_CLASS_DENY_TIER3;
                }
                /* If it is a pathspec (after `--`) or resolves to an entry under `canon_wd`, jail-check it! */
                char joined_p[ROSIE_OS_CANON_CAP];
                int pn = snprintf(joined_p, sizeof(joined_p), "%s/%s", canon_wd, a);
                if (pn < 0 || (size_t)pn >= sizeof(joined_p)) {
                    rosie_strlcpy(reason_out, "git path argument too long", reason_cap);
                    return CMD_CLASS_DENY_TIER3;
                }
                if (past_dd || strchr(a, '/') != NULL || strchr(a, '\\') != NULL || rosie_fs_exists(joined_p)) {
                    char p_rsn[128] = {0};
                    RosieAuthzDecision pdec = rosie_authz_check_path(authz, joined_p, ROSIE_OP_READ,
                                                                     NULL, 0u, p_rsn, sizeof(p_rsn));
                    if (pdec == ROSIE_AUTHZ_DENY) {
                        rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "git path argument denied by jail", reason_cap);
                        return CMD_CLASS_DENY_TIER3;
                    }
                    if (pdec == ROSIE_AUTHZ_NEEDS_TIER2) {
                        rosie_strlcpy(reason_out, p_rsn[0] ? p_rsn : "git path argument requires Tier-2", reason_cap);
                        return CMD_CLASS_NEEDS_TIER2;
                    }
                }
            }
            return CMD_CLASS_ALLOW_TIER1;
        }
        if (strcmp(sub, "branch") == 0) {
            bool mutating = false;
            for (size_t i = 2u; i < argc; i++) {
                if (argv[i] && (strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "-D") == 0 ||
                                strcmp(argv[i], "-m") == 0 || strcmp(argv[i], "-M") == 0 ||
                                strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--delete") == 0 ||
                                argv[i][0] != '-')) {
                    mutating = true;
                    break;
                }
            }
            if (!mutating) return CMD_CLASS_ALLOW_TIER1;
        }
    }

    /* Everything else (`cat`, compilers, scripts, shells, curl, etc.) requires Tier-2! */
    rosie_strlcpy(reason_out, "non-allowlisted command requires Tier-2 confirmation", reason_cap);
    return CMD_CLASS_NEEDS_TIER2;
}

/* ---------- 8. Open File, Terminal & Direct Exec Operations ---------- */

static const char *const k_linux_gui_fms[] = {
    "dolphin",
    "nautilus",
    "thunar",
    "nemo",
    "pcmanfm-qt",
    "pcmanfm",
    "caja",
    "cosmic-files",
    "spacefm"
};

bool rosie_os_open_file(RosieOsActions *oa,
                        const RosieAuthzCtx *authz,
                        const char *path,
                        RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !path || !*path) {
        set_err(r, "invalid arguments to open_file");
        return false;
    }

    char canon[ROSIE_OS_CANON_CAP] = {0};
    char reason[256]               = {0};
    RosieAuthzDecision dec = rosie_authz_check_path(authz, path, ROSIE_OP_READ,
                                                    canon, sizeof(canon),
                                                    reason, sizeof(reason));
    if (dec != ROSIE_AUTHZ_ALLOW) {
        r->authz = dec;
        set_err(r, reason);
        audit_action(oa, authz, "open_file", path, dec, reason);
        return false;
    }

    bool is_exec = rosie_authz_is_executable_path(canon) ||
                   rosie_authz_is_executable_path(path);
    RosieAuthzDecision cap_dec = rosie_authz_check_cap(authz, ROSIE_CAP_DESKTOP_ACT,
                                                       is_exec, reason, sizeof(reason));
    if (cap_dec != ROSIE_AUTHZ_ALLOW) {
        r->authz = cap_dec;
        set_err(r, is_exec ? "opening executable file requires Tier-2 confirmation" : reason);
        audit_action(oa, authz, "open_file", canon, cap_dec, r->error);
        return false;
    }

    /* Delegate directories to the native graphical file manager (`rosie_os_open_folder`)
     * instead of `xdg-open` (which on Linux desktops can misfire into `kitty +open`). */
    bool is_dir = false;
#ifdef _WIN32
    {
        wchar_t wcanon[ROSIE_OS_CANON_CAP];
        if (win32_to_wide(canon, wcanon, (int)ROSIE_ARRAY_LEN(wcanon))) {
            DWORD attrs = GetFileAttributesW(wcanon);
            is_dir = (attrs != INVALID_FILE_ATTRIBUTES &&
                      (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u);
        }
    }
#else
    {
        struct stat st;
        if (stat(canon, &st) == 0 && S_ISDIR(st.st_mode)) {
            is_dir = true;
        }
    }
#endif

    if (is_dir) {
        if (oa->host == &k_native_host) {
            bool opened = rosie_os_open_folder(canon);
            rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
            r->authz     = ROSIE_AUTHZ_ALLOW;
            r->ok        = opened;
            r->exit_code = opened ? 0 : -1;
            if (!opened) set_err(r, "failed to open folder");
            audit_action(oa, authz, "open_file", canon, ROSIE_AUTHZ_ALLOW,
                         opened ? "ok_folder" : "open_folder_failed");
            return opened;
        }
        if (oa->host->os_name && ascii_ieq(oa->host->os_name, "linux") &&
            oa->host->probe_exe && oa->host->spawn_argv) {
            for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_linux_gui_fms); i++) {
                if (oa->host->probe_exe(oa->host_ctx, k_linux_gui_fms[i])) {
                    const char *fm_argv[] = { k_linux_gui_fms[i], canon, NULL };
                    int ec = -1;
                    bool opened = oa->host->spawn_argv(oa->host_ctx, NULL, fm_argv,
                                                       false, 0, &ec, NULL, 0u);
                    rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
                    r->authz     = ROSIE_AUTHZ_ALLOW;
                    r->ok        = opened;
                    r->exit_code = opened ? 0 : -1;
                    if (!opened) set_err(r, "failed to open folder");
                    audit_action(oa, authz, "open_file", canon, ROSIE_AUTHZ_ALLOW,
                                 opened ? "ok_folder" : "open_folder_failed");
                    return opened;
                }
            }
        }
    }

    if (!oa->host->open_uri) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "host does not implement open_uri");
        return false;
    }

    bool opened = oa->host->open_uri(oa->host_ctx, canon);
    rosie_strlcpy(r->resolved_target, canon, sizeof(r->resolved_target));
    r->authz     = ROSIE_AUTHZ_ALLOW;
    r->ok        = opened;
    r->exit_code = opened ? 0 : -1;
    if (!opened) set_err(r, "host failed to open file");
    audit_action(oa, authz, "open_file", canon, ROSIE_AUTHZ_ALLOW, opened ? "ok" : "open_failed");
    return opened;
}

bool rosie_os_open_terminal(RosieOsActions *oa,
                            const RosieAuthzCtx *authz,
                            const char *dir,
                            const char *const *cmd_argv,
                            size_t cmd_argc,
                            bool keep_open,
                            RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz) {
        set_err(r, "invalid arguments to open_terminal");
        return false;
    }

    char reason[256] = {0};

    /* Enforce command safety even when launching inside a terminal window. */
    if (cmd_argc > 0u) {
        CmdSafetyClass cls = classify_command(authz, dir, cmd_argv, cmd_argc, reason, sizeof(reason));
        if (cls == CMD_CLASS_DENY_TIER3) {
            r->authz = ROSIE_AUTHZ_DENY;
            set_err(r, reason);
            audit_action(oa, authz, "open_terminal", cmd_argv[0], ROSIE_AUTHZ_DENY, reason);
            return false;
        }
        if (cls == CMD_CLASS_NEEDS_TIER2 && !authz->tier2_confirmed) {
            r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
            set_err(r, reason);
            audit_action(oa, authz, "open_terminal", cmd_argv[0], ROSIE_AUTHZ_NEEDS_TIER2, reason);
            return false;
        }
    }

    RosieAuthzDecision cap_dec = rosie_authz_check_cap(authz, ROSIE_CAP_TERMINAL,
                                                       false, reason, sizeof(reason));
    if (cap_dec != ROSIE_AUTHZ_ALLOW) {
        r->authz = cap_dec;
        set_err(r, reason);
        audit_action(oa, authz, "open_terminal", dir ? dir : "", cap_dec, reason);
        return false;
    }

    char canon_dir[ROSIE_OS_CANON_CAP] = {0};
    const char *work_dir = NULL;
    if (dir && *dir) {
        RosieAuthzDecision pdec = rosie_authz_check_path(authz, dir, ROSIE_OP_READ,
                                                         canon_dir, sizeof(canon_dir),
                                                         reason, sizeof(reason));
        if (pdec != ROSIE_AUTHZ_ALLOW) {
            r->authz = pdec;
            set_err(r, reason);
            audit_action(oa, authz, "open_terminal", dir, pdec, reason);
            return false;
        }
        work_dir = canon_dir;
    }

    const char *chosen_term = NULL;
    if (oa->preferred_terminal[0] != '\0') {
        chosen_term = oa->preferred_terminal;
    } else if (oa->host->probe_exe) {
        const char *os = oa->host->os_name ? oa->host->os_name : "linux";
        if (ascii_ieq(os, "win32")) {
            static const char *const k_win_terms[] = { "wt.exe", "pwsh.exe", "cmd.exe" };
            for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_win_terms); i++) {
                if (oa->host->probe_exe(oa->host_ctx, k_win_terms[i])) {
                    chosen_term = k_win_terms[i];
                    break;
                }
            }
        } else if (ascii_ieq(os, "macos")) {
            if (oa->host->probe_exe(oa->host_ctx, "open")) {
                chosen_term = "Terminal.app";
            }
        } else {
            const char *env_term = rosie_env("TERMINAL");
            if (env_term && *env_term &&
                identify_terminal(env_term) != TERM_UNKNOWN &&
                oa->host->probe_exe(oa->host_ctx, env_term)) {
                chosen_term = env_term;
            }
            if (!chosen_term) {
                static const char *const k_linux_terms[] = {
                    "kitty", "ghostty", "alacritty", "foot", "wezterm",
                    "konsole", "gnome-terminal", "xfce4-terminal", "xterm", "tilix"
                };
                for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_linux_terms); i++) {
                    if (oa->host->probe_exe(oa->host_ctx, k_linux_terms[i])) {
                        chosen_term = k_linux_terms[i];
                        break;
                    }
                }
            }
        }
    }

    if (!chosen_term) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "no supported terminal emulator found");
        return false;
    }

    RosieTerminalPlan plan;
    if (!rosie_os_build_terminal_plan(chosen_term, work_dir, cmd_argv, cmd_argc,
                                      keep_open, &plan)) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "failed to construct terminal launch plan");
        return false;
    }

    if (!oa->host->spawn_argv) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "host does not implement spawn_argv");
        return false;
    }

    int ec = -1;
    bool spawned = oa->host->spawn_argv(oa->host_ctx, work_dir, plan.argv,
                                        false, 0, &ec, NULL, 0u);
    rosie_strlcpy(r->resolved_target, plan.exe, sizeof(r->resolved_target));
    r->authz     = ROSIE_AUTHZ_ALLOW;
    r->ok        = spawned;
    r->exit_code = spawned ? ec : -1;
    if (!spawned) set_err(r, "failed to spawn terminal emulator");
    audit_action(oa, authz, "open_terminal", plan.exe, ROSIE_AUTHZ_ALLOW,
                 spawned ? "ok" : "spawn_failed");
    return spawned;
}

bool rosie_os_run_argv(RosieOsActions *oa,
                       const RosieAuthzCtx *authz,
                       const char *dir,
                       const char *const *argv,
                       int timeout_ms,
                       RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || !argv || !argv[0] || !argv[0][0]) {
        set_err(r, "invalid arguments to run_argv");
        return false;
    }

    size_t argc = 0u;
    while (argc < 64u && argv[argc] != NULL) argc++;
    if (argc >= 64u) {
        r->authz = ROSIE_AUTHZ_DENY;
        set_err(r, "too many command arguments (max 63)");
        audit_action(oa, authz, "run_argv", argv[0], ROSIE_AUTHZ_DENY, r->error);
        return false;
    }

    char reason[256] = {0};

    /* 1. Hard Tier-3 catastrophic blocklist runs BEFORE everything (never bypassable). */
    CmdSafetyClass cls = classify_command(authz, dir, argv, argc, reason, sizeof(reason));
    if (cls == CMD_CLASS_DENY_TIER3) {
        r->authz = ROSIE_AUTHZ_DENY;
        set_err(r, reason);
        audit_action(oa, authz, "run_argv", argv[0], ROSIE_AUTHZ_DENY, reason);
        return false;
    }

    /* 2. Check TERMINAL capability + Rule-of-Two taint gate. */
    RosieAuthzDecision cap_dec = rosie_authz_check_cap(authz, ROSIE_CAP_TERMINAL,
                                                       false, reason, sizeof(reason));
    if (cap_dec != ROSIE_AUTHZ_ALLOW) {
        r->authz = cap_dec;
        set_err(r, reason);
        audit_action(oa, authz, "run_argv", argv[0], cap_dec, reason);
        return false;
    }

    /* 3. Non-allowlisted commands require Tier-2 confirmation. */
    if (cls == CMD_CLASS_NEEDS_TIER2 && !authz->tier2_confirmed) {
        r->authz = ROSIE_AUTHZ_NEEDS_TIER2;
        set_err(r, reason);
        audit_action(oa, authz, "run_argv", argv[0], ROSIE_AUTHZ_NEEDS_TIER2, reason);
        return false;
    }

    /* 4. Validate optional working directory through path jail. */
    char canon_dir[ROSIE_OS_CANON_CAP] = {0};
    const char *work_dir = NULL;
    if (dir && *dir) {
        RosieAuthzDecision pdec = rosie_authz_check_path(authz, dir, ROSIE_OP_READ,
                                                         canon_dir, sizeof(canon_dir),
                                                         reason, sizeof(reason));
        if (pdec != ROSIE_AUTHZ_ALLOW) {
            r->authz = pdec;
            set_err(r, reason);
            audit_action(oa, authz, "run_argv", dir, pdec, reason);
            return false;
        }
        work_dir = canon_dir;
    }

    if (!oa->host->spawn_argv) {
        r->authz = ROSIE_AUTHZ_ALLOW;
        set_err(r, "host does not implement spawn_argv");
        return false;
    }

    int effective_timeout = (timeout_ms > 0) ? timeout_ms : ROSIE_OS_DEFAULT_TIMEOUT_MS;
    int ec = -1;
    bool spawned = oa->host->spawn_argv(oa->host_ctx, work_dir, argv,
                                        true, effective_timeout, &ec,
                                        r->output, sizeof(r->output));

    rosie_strlcpy(r->resolved_target, argv[0], sizeof(r->resolved_target));
    r->authz     = ROSIE_AUTHZ_ALLOW;
    r->exit_code = ec;
    r->ok        = spawned && (ec == 0);
    if (!spawned) {
        set_err(r, "command execution failed or timed out");
    } else if (ec != 0) {
        set_err(r, "command exited with non-zero status");
    }
    audit_action(oa, authz, "run_argv", argv[0], ROSIE_AUTHZ_ALLOW,
                 r->ok ? "ok" : r->error);
    return r->ok;
}

/* ---------- 9. Verified Deep-Link Registry & Closed-Loop Verification ---------- */

/* Parse `path[:line[:col]]` cleanly, preserving Windows drive letters like `C:\foo.c:42`. */
static bool parse_editor_arg(const char *arg,
                             char *file_out,
                             size_t file_cap,
                             uint32_t *line_out) {
    if (file_out && file_cap > 0u) file_out[0] = '\0';
    if (line_out) *line_out = 1u;
    if (!arg || !*arg) return false;

    char buf[ROSIE_OS_CANON_CAP];
    rosie_strlcpy(buf, arg, sizeof(buf));
    char *trimmed = rosie_str_trim_inplace(buf);
    if (!*trimmed) return false;

    /* Check up to two trailing `:<digits>` segments (e.g. `:line:col` or `:line`). */
    uint32_t nums[2] = { 0u, 0u };
    size_t   n_nums  = 0u;

    for (int pass = 0; pass < 2; pass++) {
        char *colon = strrchr(trimmed, ':');
        /* Do not treat Windows drive colon `C:` (index 1) as a line separator. */
        if (!colon || colon <= trimmed + 1) break;

        const char *p = colon + 1;
        if (!*p) break;
        bool all_digits = true;
        uint32_t val    = 0u;
        while (*p) {
            if (*p < '0' || *p > '9') {
                all_digits = false;
                break;
            }
            val = val * 10u + (uint32_t)(*p - '0');
            p++;
        }
        if (!all_digits) break;
        nums[n_nums++] = val;
        *colon = '\0';
    }

    if (n_nums == 1u && nums[0] > 0u) {
        if (line_out) *line_out = nums[0];
    } else if (n_nums == 2u && nums[1] > 0u) {
        /* nums[0] was col, nums[1] was line */
        if (line_out) *line_out = nums[1];
    }

    if (strlen(trimmed) >= file_cap) return false;
    rosie_strlcpy(file_out, trimmed, file_cap);
    return file_out[0] != '\0';
}

static bool is_generic_settings_home(RosieDeepLinkId id,
                                     const char *app,
                                     const char *title) {
    if (id == ROSIE_DL_EDITOR_OPEN_LINE || id == ROSIE_DL_NONE) return false;

    char tbuf[256];
    rosie_strlcpy(tbuf, title ? title : "", sizeof(tbuf));
    char *t = rosie_str_trim_inplace(tbuf);

    if (*t == '\0') {
        /* Empty title on a settings app indicates generic or uninitialized page. */
        return !app || *app == '\0' ||
               ascii_icontains(app, "setting") ||
               ascii_icontains(app, "control-center") ||
               ascii_icontains(app, "preferences");
    }

    static const char *const k_generic_titles[] = {
        "settings",
        "system settings",
        "system preferences",
        "control panel",
        "home",
        "settings home",
        "settings - home",
        "home - settings",
        "all settings",
        "gnome-control-center",
        "ayarlar",
        "sistem ayarlari",
        "einstellungen",
        "systemeinstellungen",
        "parametres"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_generic_titles); i++) {
        if (ascii_ieq(t, k_generic_titles[i])) return true;
    }
    return false;
}

static bool window_matches_deeplink(RosieDeepLinkId id,
                                    const char *app,
                                    const char *title) {
    const char *a = app ? app : "";
    const char *t = title ? title : "";

    switch (id) {
    case ROSIE_DL_SETTINGS_WIFI:
        return ascii_icontains(t, "wi-fi") || ascii_icontains(t, "wifi") ||
               ascii_icontains(t, "network") || ascii_icontains(a, "nm-connection");
    case ROSIE_DL_SETTINGS_BLUETOOTH:
        return ascii_icontains(t, "bluetooth") || ascii_icontains(a, "blueman") ||
               ascii_icontains(a, "blueberry");
    case ROSIE_DL_SETTINGS_SOUND:
        return ascii_icontains(t, "sound") || ascii_icontains(t, "audio") ||
               ascii_icontains(t, "volume") || ascii_icontains(a, "pavucontrol") ||
               ascii_icontains(a, "pwvucontrol");
    case ROSIE_DL_SETTINGS_DISPLAY:
        return ascii_icontains(t, "display") || ascii_icontains(t, "monitor") ||
               ascii_icontains(t, "screen") || ascii_icontains(a, "arandr") ||
               ascii_icontains(a, "nwg-displays");
    case ROSIE_DL_SETTINGS_POWER:
        return ascii_icontains(t, "power") || ascii_icontains(t, "battery") ||
               ascii_icontains(t, "sleep");
    case ROSIE_DL_SETTINGS_STORAGE:
        return ascii_icontains(t, "storage") || ascii_icontains(t, "disk") ||
               ascii_icontains(a, "baobab") || ascii_icontains(a, "filelight");
    case ROSIE_DL_SETTINGS_APPS:
        return ascii_icontains(t, "app") || ascii_icontains(t, "program") ||
               ascii_icontains(a, "discover") || ascii_icontains(a, "software");
    case ROSIE_DL_SETTINGS_PRIVACY:
        return ascii_icontains(t, "privacy") || ascii_icontains(t, "security");
    case ROSIE_DL_SETTINGS_UPDATES:
        return ascii_icontains(t, "update") || ascii_icontains(a, "discover") ||
               ascii_icontains(a, "pamac");
    case ROSIE_DL_SETTINGS_KEYBOARD:
        return ascii_icontains(t, "keyboard") || ascii_icontains(t, "typing") ||
               ascii_icontains(t, "input");
    case ROSIE_DL_EDITOR_OPEN_LINE:
        return ascii_icontains(a, "code") || ascii_icontains(a, "cursor") ||
               ascii_icontains(a, "zed") || ascii_icontains(a, "subl") ||
               ascii_icontains(a, "kate") || ascii_icontains(a, "gedit") ||
               ascii_icontains(a, "notepad");
    default:
        return false;
    }
}

/* Try an ordered NULL-terminated list of URIs via `host->open_uri`. */
static bool try_uri_chain(const RosieOsActions *oa,
                          const char *const *uris,
                          char *resolved_out,
                          size_t resolved_cap) {
    if (!oa->host->open_uri) return false;
    for (size_t i = 0u; uris[i] != NULL; i++) {
        if (oa->host->open_uri(oa->host_ctx, uris[i])) {
            rosie_strlcpy(resolved_out, uris[i], resolved_cap);
            return true;
        }
    }
    return false;
}

typedef struct {
    const char *exe;
    const char *arg1;
    const char *arg2;
} LinuxDlCandidate;

static bool try_linux_cmd_chain(const RosieOsActions *oa,
                                const LinuxDlCandidate *cands,
                                size_t count,
                                char *resolved_out,
                                size_t resolved_cap) {
    if (!oa->host->probe_exe || !oa->host->spawn_argv) return false;
    for (size_t i = 0u; i < count; i++) {
        if (!oa->host->probe_exe(oa->host_ctx, cands[i].exe)) continue;
        const char *argv[4] = { cands[i].exe, cands[i].arg1, cands[i].arg2, NULL };
        int ec = 0;
        if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
            if (cands[i].arg1) {
                (void)snprintf(resolved_out, resolved_cap, "%s %s",
                               cands[i].exe, cands[i].arg1);
            } else {
                rosie_strlcpy(resolved_out, cands[i].exe, resolved_cap);
            }
            return true;
        }
    }
    return false;
}

/* Join up to 4 non-NULL pieces into `out` safely (truncates cleanly without -Wformat-truncation). */
static void format_resolved_parts(char *out,
                                  size_t cap,
                                  const char *a,
                                  const char *b,
                                  const char *c,
                                  const char *d) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    const char *parts[4] = { a, b, c, d };
    size_t pos = 0u;
    for (size_t i = 0u; i < 4u; i++) {
        if (!parts[i] || !*parts[i]) continue;
        if (pos + 1u >= cap) break;
        size_t n = rosie_strlcpy(out + pos, parts[i], cap - pos);
        pos += (n < cap - pos) ? n : (cap - pos - 1u);
    }
}

static bool launch_editor_open_line(const RosieOsActions *oa,
                                    const char *os_name,
                                    const char *canon_file,
                                    uint32_t line_no,
                                    char *resolved_out,
                                    size_t resolved_cap) {
    char file_line[ROSIE_OS_CANON_CAP + 24u];
    char line_str[20];
    char plus_line[24];
    char npp_line[24];
    (void)snprintf(file_line, sizeof(file_line), "%s:%u", canon_file, line_no);
    (void)snprintf(line_str,  sizeof(line_str),  "%u",    line_no);
    (void)snprintf(plus_line, sizeof(plus_line), "+%u",   line_no);
    (void)snprintf(npp_line,  sizeof(npp_line),  "-n%u",  line_no);

    if (oa->host->probe_exe && oa->host->spawn_argv) {
        if (ascii_ieq(os_name, "win32")) {
            /* NEVER spawn `code.cmd` (BatBadBut / CVE-2024-24576)! Resolve `Code.exe` directly. */
            char vs_candidates[4][ROSIE_OS_CANON_CAP];
            size_t n_vs = 0u;
            const char *local_app = rosie_env("LOCALAPPDATA");
            const char *prog_files = rosie_env("ProgramFiles");
            if (local_app && *local_app) {
                snprintf(vs_candidates[n_vs++], sizeof(vs_candidates[0]),
                         "%s\\Programs\\Microsoft VS Code\\Code.exe", local_app);
            }
            if (prog_files && *prog_files) {
                snprintf(vs_candidates[n_vs++], sizeof(vs_candidates[0]),
                         "%s\\Microsoft VS Code\\Code.exe", prog_files);
            }
            rosie_strlcpy(vs_candidates[n_vs++], "Code.exe", sizeof(vs_candidates[0]));
            rosie_strlcpy(vs_candidates[n_vs++], "code.exe", sizeof(vs_candidates[0]));
            for (size_t i = 0u; i < n_vs; i++) {
                if (oa->host->probe_exe(oa->host_ctx, vs_candidates[i])) {
                    const char *argv[] = { vs_candidates[i], "--goto", file_line, NULL };
                    int ec = 0;
                    if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                        format_resolved_parts(resolved_out, resolved_cap, vs_candidates[i], " --goto ", file_line, NULL);
                        return true;
                    }
                }
            }
        } else if (oa->host->probe_exe(oa->host_ctx, "code")) {
            const char *argv[] = { "code", "--goto", file_line, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "code --goto ", file_line, NULL, NULL);
                return true;
            }
        }
        if (oa->host->probe_exe(oa->host_ctx, "cursor")) {
            const char *argv[] = { "cursor", "--goto", file_line, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "cursor --goto ", file_line, NULL, NULL);
                return true;
            }
        }
        if (oa->host->probe_exe(oa->host_ctx, "zed")) {
            const char *argv[] = { "zed", file_line, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "zed ", file_line, NULL, NULL);
                return true;
            }
        }
        if (oa->host->probe_exe(oa->host_ctx, "subl")) {
            const char *argv[] = { "subl", file_line, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "subl ", file_line, NULL, NULL);
                return true;
            }
        }
        if (ascii_ieq(os_name, "win32") && oa->host->probe_exe(oa->host_ctx, "notepad++")) {
            const char *argv[] = { "notepad++", npp_line, canon_file, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "notepad++ ", npp_line, " ", canon_file);
                return true;
            }
        }
        if (oa->host->probe_exe(oa->host_ctx, "kate")) {
            const char *argv[] = { "kate", "--line", line_str, canon_file, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "kate --line ", line_str, " ", canon_file);
                return true;
            }
        }
        if (oa->host->probe_exe(oa->host_ctx, "gedit")) {
            const char *argv[] = { "gedit", plus_line, canon_file, NULL };
            int ec = 0;
            if (oa->host->spawn_argv(oa->host_ctx, NULL, argv, false, 0, &ec, NULL, 0u)) {
                format_resolved_parts(resolved_out, resolved_cap, "gedit ", plus_line, " ", canon_file);
                return true;
            }
        }
    }

    if (rosie_authz_is_executable_path(canon_file)) {
        return false;
    }
    if (oa->host->open_uri && oa->host->open_uri(oa->host_ctx, canon_file)) {
        rosie_strlcpy(resolved_out, canon_file, resolved_cap);
        return true;
    }
    return false;
}

static bool launch_win32_settings_deeplink(const RosieOsActions *oa,
                                           RosieDeepLinkId id,
                                           char *resolved_out,
                                           size_t resolved_cap) {
    static const char *const k_wifi[]      = { "ms-settings:network-wifi", "ms-settings:network-status", "ms-settings:network", NULL };
    static const char *const k_bluetooth[] = { "ms-settings:bluetooth", "ms-settings:connecteddevices", NULL };
    static const char *const k_sound[]     = { "ms-settings:sound", "ms-settings:sound-devices", NULL };
    static const char *const k_display[]   = { "ms-settings:display", "ms-settings:screenrotation", NULL };
    static const char *const k_power[]     = { "ms-settings:powersleep", "ms-settings:batterysaver", NULL };
    static const char *const k_storage[]   = { "ms-settings:storagesense", "ms-settings:storagepolicies", NULL };
    static const char *const k_apps[]      = { "ms-settings:appsfeatures", "ms-settings:defaultapps", NULL };
    static const char *const k_privacy[]   = { "ms-settings:privacy", "ms-settings:privacy-general", NULL };
    static const char *const k_updates[]   = { "ms-settings:windowsupdate", "ms-settings:windowsupdate-action", NULL };
    static const char *const k_keyboard[]  = { "ms-settings:typing", "ms-settings:easeofaccess-keyboard", NULL };

    switch (id) {
    case ROSIE_DL_SETTINGS_WIFI:      return try_uri_chain(oa, k_wifi, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_BLUETOOTH: return try_uri_chain(oa, k_bluetooth, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_SOUND:     return try_uri_chain(oa, k_sound, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_DISPLAY:   return try_uri_chain(oa, k_display, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_POWER:     return try_uri_chain(oa, k_power, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_STORAGE:   return try_uri_chain(oa, k_storage, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_APPS:      return try_uri_chain(oa, k_apps, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_PRIVACY:   return try_uri_chain(oa, k_privacy, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_UPDATES:   return try_uri_chain(oa, k_updates, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_KEYBOARD:  return try_uri_chain(oa, k_keyboard, resolved_out, resolved_cap);
    default:                          return false;
    }
}

static bool launch_macos_settings_deeplink(const RosieOsActions *oa,
                                           RosieDeepLinkId id,
                                           char *resolved_out,
                                           size_t resolved_cap) {
    /* Ventura+ `.extension` URIs first, then legacy macOS `.prefPane` fallback. */
    static const char *const k_wifi[] = {
        "x-apple.systempreferences:com.apple.wifi-settings-extension",
        "x-apple.systempreferences:com.apple.preference.network?Wi-Fi",
        NULL
    };
    static const char *const k_bluetooth[] = {
        "x-apple.systempreferences:com.apple.BluetoothSettings",
        "x-apple.systempreferences:com.apple.preferences.Bluetooth",
        NULL
    };
    static const char *const k_sound[] = {
        "x-apple.systempreferences:com.apple.Sound-Settings.extension",
        "x-apple.systempreferences:com.apple.preference.sound",
        NULL
    };
    static const char *const k_display[] = {
        "x-apple.systempreferences:com.apple.Displays-Settings.extension",
        "x-apple.systempreferences:com.apple.preference.displays",
        NULL
    };
    static const char *const k_power[] = {
        "x-apple.systempreferences:com.apple.Battery-Settings.extension",
        "x-apple.systempreferences:com.apple.preference.battery",
        NULL
    };
    static const char *const k_storage[] = {
        "x-apple.systempreferences:com.apple.settings.Storage",
        "x-apple.systempreferences:com.apple.preferences.storage",
        NULL
    };
    static const char *const k_apps[] = {
        "x-apple.systempreferences:com.apple.LoginItems-Settings.extension",
        "x-apple.systempreferences:com.apple.preference.universalaccess",
        NULL
    };
    static const char *const k_privacy[] = {
        "x-apple.systempreferences:com.apple.settings.PrivacySecurity.extension",
        "x-apple.systempreferences:com.apple.preference.security?Privacy",
        NULL
    };
    static const char *const k_updates[] = {
        "x-apple.systempreferences:com.apple.Software-Update-Settings.extension",
        "x-apple.systempreferences:com.apple.preferences.softwareupdate",
        NULL
    };
    static const char *const k_keyboard[] = {
        "x-apple.systempreferences:com.apple.Keyboard-Settings.extension",
        "x-apple.systempreferences:com.apple.preference.keyboard",
        NULL
    };

    switch (id) {
    case ROSIE_DL_SETTINGS_WIFI:      return try_uri_chain(oa, k_wifi, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_BLUETOOTH: return try_uri_chain(oa, k_bluetooth, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_SOUND:     return try_uri_chain(oa, k_sound, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_DISPLAY:   return try_uri_chain(oa, k_display, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_POWER:     return try_uri_chain(oa, k_power, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_STORAGE:   return try_uri_chain(oa, k_storage, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_APPS:      return try_uri_chain(oa, k_apps, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_PRIVACY:   return try_uri_chain(oa, k_privacy, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_UPDATES:   return try_uri_chain(oa, k_updates, resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_KEYBOARD:  return try_uri_chain(oa, k_keyboard, resolved_out, resolved_cap);
    default:                          return false;
    }
}

typedef enum {
    LINUX_DE_OTHER = 0,
    LINUX_DE_WLROOTS, /* Hyprland, Sway, Niri, River, Wayfire, wlroots */
    LINUX_DE_GNOME,
    LINUX_DE_KDE,
    LINUX_DE_XFCE
} LinuxDesktopEnv;

static LinuxDesktopEnv detect_linux_de(void) {
    const char *hypr = rosie_env("HYPRLAND_INSTANCE_SIGNATURE");
    const char *sway = rosie_env("SWAYSOCK");
    const char *niri = rosie_env("NIRI_SOCKET");
    const char *cur  = rosie_env("XDG_CURRENT_DESKTOP");
    const char *sess = rosie_env("XDG_SESSION_DESKTOP");
    const char *d    = (cur && *cur) ? cur : (sess ? sess : "");

    if ((hypr && *hypr) || (sway && *sway) || (niri && *niri) ||
        ascii_icontains(d, "hyprland") || ascii_icontains(d, "sway") ||
        ascii_icontains(d, "niri") || ascii_icontains(d, "river") ||
        ascii_icontains(d, "wayfire") || ascii_icontains(d, "wlroots")) {
        return LINUX_DE_WLROOTS;
    }
    if (ascii_icontains(d, "kde") || ascii_icontains(d, "plasma")) {
        return LINUX_DE_KDE;
    }
    if (ascii_icontains(d, "gnome") || ascii_icontains(d, "ubuntu") ||
        ascii_icontains(d, "cinnamon") || ascii_icontains(d, "pantheon")) {
        return LINUX_DE_GNOME;
    }
    if (ascii_icontains(d, "xfce")) {
        return LINUX_DE_XFCE;
    }
    return LINUX_DE_OTHER;
}

static bool launch_linux_settings_deeplink(const RosieOsActions *oa,
                                           RosieDeepLinkId id,
                                           char *resolved_out,
                                           size_t resolved_cap) {
    /* On Hyprland / Sway / Niri, NEVER let installed KDE (`kcmshell6` / `systemsettings`) or
     * GNOME (`gnome-control-center`) libraries hijack Wayland settings panes with broken KCMs! */
    LinuxDesktopEnv de = detect_linux_de();

    if (de == LINUX_DE_WLROOTS) {
        static const LinuxDlCandidate w_wifi[] = {
            { "nm-connection-editor", NULL, NULL },
            { "iwgtk", NULL, NULL },
            { "nmgui", NULL, NULL }
        };
        static const LinuxDlCandidate w_bluetooth[] = {
            { "blueman-manager", NULL, NULL },
            { "blueberry", NULL, NULL },
            { "overskride", NULL, NULL }
        };
        static const LinuxDlCandidate w_sound[] = {
            { "pwvucontrol", NULL, NULL },
            { "pavucontrol", NULL, NULL },
            { "helvum", NULL, NULL }
        };
        static const LinuxDlCandidate w_display[] = {
            { "nwg-displays", NULL, NULL },
            { "wdisplays", NULL, NULL },
            { "arandr", NULL, NULL }
        };
        static const LinuxDlCandidate w_power[] = {
            { "xfce4-power-manager-settings", NULL, NULL },
            { "tlpui", NULL, NULL },
            { "gnome-power-statistics", NULL, NULL }
        };
        static const LinuxDlCandidate w_storage[] = {
            { "baobab", NULL, NULL },
            { "gnome-disks", NULL, NULL },
            { "filelight", NULL, NULL }
        };
        static const LinuxDlCandidate w_apps[] = {
            { "nwg-look", NULL, NULL },
            { "gnome-software", NULL, NULL },
            { "plasma-discover", NULL, NULL }
        };
        static const LinuxDlCandidate w_privacy[] = {
            { "seahorse", NULL, NULL },
            { "gnome-control-center", "privacy", NULL },
            { "xfce4-settings-manager", NULL, NULL }
        };
        static const LinuxDlCandidate w_updates[] = {
            { "pamac-manager", "--updates", NULL },
            { "gnome-software", "--mode=updates", NULL },
            { "discover", "--mode", "update" }
        };
        static const LinuxDlCandidate w_keyboard[] = {
            { "nwg-look", NULL, NULL },
            { "xfce4-keyboard-settings", NULL, NULL },
            { "fcitx5-configtool", NULL, NULL }
        };
        switch (id) {
        case ROSIE_DL_SETTINGS_WIFI:      return try_linux_cmd_chain(oa, w_wifi, ROSIE_ARRAY_LEN(w_wifi), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_BLUETOOTH: return try_linux_cmd_chain(oa, w_bluetooth, ROSIE_ARRAY_LEN(w_bluetooth), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_SOUND:     return try_linux_cmd_chain(oa, w_sound, ROSIE_ARRAY_LEN(w_sound), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_DISPLAY:   return try_linux_cmd_chain(oa, w_display, ROSIE_ARRAY_LEN(w_display), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_POWER:     return try_linux_cmd_chain(oa, w_power, ROSIE_ARRAY_LEN(w_power), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_STORAGE:   return try_linux_cmd_chain(oa, w_storage, ROSIE_ARRAY_LEN(w_storage), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_APPS:      return try_linux_cmd_chain(oa, w_apps, ROSIE_ARRAY_LEN(w_apps), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_PRIVACY:   return try_linux_cmd_chain(oa, w_privacy, ROSIE_ARRAY_LEN(w_privacy), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_UPDATES:   return try_linux_cmd_chain(oa, w_updates, ROSIE_ARRAY_LEN(w_updates), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_KEYBOARD:  return try_linux_cmd_chain(oa, w_keyboard, ROSIE_ARRAY_LEN(w_keyboard), resolved_out, resolved_cap);
        default:                          return false;
        }
    }

    if (de == LINUX_DE_KDE) {
        static const LinuxDlCandidate p_wifi[]      = { { "systemsettings", "kcm_networkmanagement", NULL }, { "kcmshell6", "kcm_networkmanagement", NULL }, { "nm-connection-editor", NULL, NULL } };
        static const LinuxDlCandidate p_bluetooth[] = { { "systemsettings", "kcm_bluetooth", NULL }, { "kcmshell6", "kcm_bluetooth", NULL }, { "blueman-manager", NULL, NULL } };
        static const LinuxDlCandidate p_sound[]     = { { "systemsettings", "kcm_pulseaudio", NULL }, { "kcmshell6", "kcm_pulseaudio", NULL }, { "pavucontrol", NULL, NULL } };
        static const LinuxDlCandidate p_display[]   = { { "systemsettings", "kcm_kscreen", NULL }, { "kcmshell6", "kcm_kscreen", NULL } };
        static const LinuxDlCandidate p_power[]     = { { "systemsettings", "kcm_powerdevilprofilesconfig", NULL }, { "kcmshell6", "kcm_powerdevilprofilesconfig", NULL } };
        static const LinuxDlCandidate p_storage[]   = { { "filelight", NULL, NULL }, { "systemsettings", "kcm_disks", NULL } };
        static const LinuxDlCandidate p_apps[]      = { { "systemsettings", "kcm_componentchooser", NULL }, { "plasma-discover", NULL, NULL } };
        static const LinuxDlCandidate p_privacy[]   = { { "systemsettings", "kcm_kwallet", NULL }, { "kcmshell6", "kcm_kwallet", NULL }, { "systemsettings", "kcm_feedback", NULL } };
        static const LinuxDlCandidate p_updates[]   = { { "plasma-discover", "--mode", "update" }, { "discover", "--mode", "update" } };
        static const LinuxDlCandidate p_keyboard[]  = { { "systemsettings", "kcm_keyboard", NULL }, { "kcmshell6", "kcm_keyboard", NULL } };
        switch (id) {
        case ROSIE_DL_SETTINGS_WIFI:      return try_linux_cmd_chain(oa, p_wifi, ROSIE_ARRAY_LEN(p_wifi), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_BLUETOOTH: return try_linux_cmd_chain(oa, p_bluetooth, ROSIE_ARRAY_LEN(p_bluetooth), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_SOUND:     return try_linux_cmd_chain(oa, p_sound, ROSIE_ARRAY_LEN(p_sound), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_DISPLAY:   return try_linux_cmd_chain(oa, p_display, ROSIE_ARRAY_LEN(p_display), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_POWER:     return try_linux_cmd_chain(oa, p_power, ROSIE_ARRAY_LEN(p_power), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_STORAGE:   return try_linux_cmd_chain(oa, p_storage, ROSIE_ARRAY_LEN(p_storage), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_APPS:      return try_linux_cmd_chain(oa, p_apps, ROSIE_ARRAY_LEN(p_apps), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_PRIVACY:   return try_linux_cmd_chain(oa, p_privacy, ROSIE_ARRAY_LEN(p_privacy), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_UPDATES:   return try_linux_cmd_chain(oa, p_updates, ROSIE_ARRAY_LEN(p_updates), resolved_out, resolved_cap);
        case ROSIE_DL_SETTINGS_KEYBOARD:  return try_linux_cmd_chain(oa, p_keyboard, ROSIE_ARRAY_LEN(p_keyboard), resolved_out, resolved_cap);
        default:                          return false;
        }
    }

    static const LinuxDlCandidate k_wifi[] = {
        { "gnome-control-center", "wifi", NULL },
        { "nm-connection-editor", NULL, NULL },
        { "iwgtk", NULL, NULL },
        { "systemsettings", "kcm_networkmanagement", NULL }
    };
    static const LinuxDlCandidate k_bluetooth[] = {
        { "gnome-control-center", "bluetooth", NULL },
        { "blueman-manager", NULL, NULL },
        { "blueberry", NULL, NULL },
        { "systemsettings", "kcm_bluetooth", NULL }
    };
    static const LinuxDlCandidate k_sound[] = {
        { "gnome-control-center", "sound", NULL },
        { "pwvucontrol", NULL, NULL },
        { "pavucontrol", NULL, NULL },
        { "systemsettings", "kcm_pulseaudio", NULL }
    };
    static const LinuxDlCandidate k_display[] = {
        { "gnome-control-center", "display", NULL },
        { "nwg-displays", NULL, NULL },
        { "arandr", NULL, NULL },
        { "xfce4-display-settings", NULL, NULL },
        { "systemsettings", "kcm_kscreen", NULL }
    };
    static const LinuxDlCandidate k_power[] = {
        { "gnome-control-center", "power", NULL },
        { "xfce4-power-manager-settings", NULL, NULL },
        { "tlpui", NULL, NULL },
        { "systemsettings", "kcm_powerdevilprofilesconfig", NULL }
    };
    static const LinuxDlCandidate k_storage[] = {
        { "gnome-control-center", "system", NULL },
        { "baobab", NULL, NULL },
        { "filelight", NULL, NULL },
        { "gnome-disks", NULL, NULL }
    };
    static const LinuxDlCandidate k_apps[] = {
        { "gnome-control-center", "applications", NULL },
        { "gnome-software", NULL, NULL },
        { "plasma-discover", NULL, NULL },
        { "systemsettings", "kcm_componentchooser", NULL }
    };
    static const LinuxDlCandidate k_privacy[] = {
        { "gnome-control-center", "privacy", NULL },
        { "seahorse", NULL, NULL },
        { "xfce4-settings-manager", NULL, NULL },
        { "systemsettings", "kcm_kwallet", NULL }
    };
    static const LinuxDlCandidate k_updates[] = {
        { "gnome-software", "--mode=updates", NULL },
        { "plasma-discover", "--mode", "update" },
        { "discover", "--mode", "update" },
        { "update-manager", NULL, NULL },
        { "pamac-manager", "--updates", NULL }
    };
    static const LinuxDlCandidate k_keyboard[] = {
        { "gnome-control-center", "keyboard", NULL },
        { "xfce4-keyboard-settings", NULL, NULL },
        { "systemsettings", "kcm_keyboard", NULL }
    };

    switch (id) {
    case ROSIE_DL_SETTINGS_WIFI:
        return try_linux_cmd_chain(oa, k_wifi, ROSIE_ARRAY_LEN(k_wifi), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_BLUETOOTH:
        return try_linux_cmd_chain(oa, k_bluetooth, ROSIE_ARRAY_LEN(k_bluetooth), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_SOUND:
        return try_linux_cmd_chain(oa, k_sound, ROSIE_ARRAY_LEN(k_sound), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_DISPLAY:
        return try_linux_cmd_chain(oa, k_display, ROSIE_ARRAY_LEN(k_display), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_POWER:
        return try_linux_cmd_chain(oa, k_power, ROSIE_ARRAY_LEN(k_power), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_STORAGE:
        return try_linux_cmd_chain(oa, k_storage, ROSIE_ARRAY_LEN(k_storage), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_APPS:
        return try_linux_cmd_chain(oa, k_apps, ROSIE_ARRAY_LEN(k_apps), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_PRIVACY:
        return try_linux_cmd_chain(oa, k_privacy, ROSIE_ARRAY_LEN(k_privacy), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_UPDATES:
        return try_linux_cmd_chain(oa, k_updates, ROSIE_ARRAY_LEN(k_updates), resolved_out, resolved_cap);
    case ROSIE_DL_SETTINGS_KEYBOARD:
        return try_linux_cmd_chain(oa, k_keyboard, ROSIE_ARRAY_LEN(k_keyboard), resolved_out, resolved_cap);
    default:
        return false;
    }
}

bool rosie_os_open_deeplink(RosieOsActions *oa,
                            const RosieAuthzCtx *authz,
                            RosieDeepLinkId id,
                            const char *arg_opt,
                            RosieOsActionResult *res) {
    RosieOsActionResult local;
    RosieOsActionResult *r = res ? res : &local;
    result_init(r);

    if (!oa || !oa->host || !authz || id == ROSIE_DL_NONE) {
        set_err(r, "invalid arguments or unknown deeplink id");
        return false;
    }

    char reason[256] = {0};
    RosieAuthzDecision cap_dec = rosie_authz_check_cap(authz, ROSIE_CAP_DESKTOP_ACT,
                                                       false, reason, sizeof(reason));
    if (cap_dec != ROSIE_AUTHZ_ALLOW) {
        r->authz = cap_dec;
        set_err(r, reason);
        audit_action(oa, authz, "open_deeplink", rosie_os_deeplink_name(id), cap_dec, reason);
        return false;
    }

    char canon_file[ROSIE_OS_CANON_CAP] = {0};
    uint32_t line_no = 1u;
    if (id == ROSIE_DL_EDITOR_OPEN_LINE) {
        char raw_file[ROSIE_OS_CANON_CAP] = {0};
        if (!parse_editor_arg(arg_opt, raw_file, sizeof(raw_file), &line_no)) {
            r->authz = ROSIE_AUTHZ_DENY;
            set_err(r, "editor.open_line requires a valid path[:line] argument");
            return false;
        }
        RosieAuthzDecision pdec = rosie_authz_check_path(authz, raw_file, ROSIE_OP_READ,
                                                         canon_file, sizeof(canon_file),
                                                         reason, sizeof(reason));
        if (pdec != ROSIE_AUTHZ_ALLOW) {
            r->authz = pdec;
            set_err(r, reason);
            audit_action(oa, authz, "open_deeplink", raw_file, pdec, reason);
            return false;
        }
    }

    /* Snapshot active window before launching for closed-loop verification. */
    char before_app[128]   = {0};
    char before_title[256] = {0};
    bool has_before = false;
    if (oa->host->get_active_window) {
        has_before = oa->host->get_active_window(oa->host_ctx,
                                                 before_app, sizeof(before_app),
                                                 before_title, sizeof(before_title));
    }

    const char *os_name = oa->host->os_name ? oa->host->os_name : "linux";
    bool launched = false;
    if (id == ROSIE_DL_EDITOR_OPEN_LINE) {
        launched = launch_editor_open_line(oa, os_name, canon_file, line_no,
                                           r->resolved_target, sizeof(r->resolved_target));
    } else if (ascii_ieq(os_name, "win32")) {
        launched = launch_win32_settings_deeplink(oa, id,
                                                  r->resolved_target, sizeof(r->resolved_target));
    } else if (ascii_ieq(os_name, "macos")) {
        launched = launch_macos_settings_deeplink(oa, id,
                                                  r->resolved_target, sizeof(r->resolved_target));
    } else {
        launched = launch_linux_settings_deeplink(oa, id,
                                                  r->resolved_target, sizeof(r->resolved_target));
    }

    r->authz = ROSIE_AUTHZ_ALLOW;

    if (!launched) {
        r->ok                    = false;
        r->needs_vision_fallback = true;
        set_err(r, "no deeplink handler available; vision fallback required");
        audit_action(oa, authz, "open_deeplink", rosie_os_deeplink_name(id),
                     ROSIE_AUTHZ_ALLOW, "vision_fallback_no_handler");
        return false;
    }

    /* Closed-loop active-window verification (up to 3 polls x 500 ms = 1.5 s). */
    if (oa->host->get_active_window) {
        bool verified = false;
        for (int attempt = 0; attempt < ROSIE_OS_VERIFY_POLLS; attempt++) {
            host_sleep(oa, ROSIE_OS_VERIFY_POLL_MS);

            char cur_app[128]   = {0};
            char cur_title[256] = {0};
            if (!oa->host->get_active_window(oa->host_ctx,
                                             cur_app, sizeof(cur_app),
                                             cur_title, sizeof(cur_title))) {
                continue;
            }

            bool changed = !has_before
                ? (cur_app[0] != '\0' || cur_title[0] != '\0')
                : (strcmp(cur_app, before_app) != 0 || strcmp(cur_title, before_title) != 0);

            bool generic_home = is_generic_settings_home(id, cur_app, cur_title);
            bool matched      = window_matches_deeplink(id, cur_app, cur_title);

            if (matched || (changed && !generic_home)) {
                verified = true;
                (void)snprintf(r->output, sizeof(r->output), "%s: %s", cur_app, cur_title);
                break;
            }
        }

        if (!verified) {
            r->ok                    = false;
            r->needs_vision_fallback = true;
            set_err(r, "target window not verified (unchanged or generic home); vision fallback required");
            audit_action(oa, authz, "open_deeplink", r->resolved_target,
                         ROSIE_AUTHZ_ALLOW, "vision_fallback_unverified");
            return false;
        }
    }

    r->ok                    = true;
    r->exit_code             = 0;
    r->needs_vision_fallback = false;
    audit_action(oa, authz, "open_deeplink", r->resolved_target, ROSIE_AUTHZ_ALLOW, "ok");
    return true;
}

/* ---------- 7. Universal Portable Graphical Folder Opener ---------- */

static bool path_has_control_chars(const char *s) {
    if (!s || !*s) return true;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x20u || *p == 0x7Fu) return true;
    }
    return false;
}

#if !defined(_WIN32) && !defined(__APPLE__)
static bool is_uri_path_unreserved(unsigned char c) {
    return (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') ||
           (c >= '0' && c <= '9') ||
           c == '-' || c == '.' || c == '_' || c == '~' || c == '/';
}

/* Format a GVariant string array `['file://<RFC3986-encoded-path>']` safely for `gdbus call`.
 * Percent-encoding everything outside RFC 3986 unreserved + `/` guarantees no `'`, `\`,
 * whitespace, or control byte can ever break GVariant syntax. */
static bool format_file_manager_uri_array(const char *abs_path, char *out, size_t cap) {
    if (!abs_path || abs_path[0] != '/' || !out || cap < 24u) return false;
    size_t pos = 0u;
    const char *prefix = "['file://";
    size_t plen = strlen(prefix);
    if (plen + 4u >= cap) return false;
    memcpy(out, prefix, plen);
    pos = plen;

    for (const unsigned char *p = (const unsigned char *)abs_path; *p; p++) {
        unsigned char c = *p;
        if (is_uri_path_unreserved(c)) {
            if (pos + 4u >= cap) return false;
            out[pos++] = (char)c;
        } else {
            if (pos + 6u >= cap) return false;
            static const char kHex[] = "0123456789ABCDEF";
            out[pos++] = '%';
            out[pos++] = kHex[(c >> 4) & 0x0Fu];
            out[pos++] = kHex[c & 0x0Fu];
        }
    }
    if (pos + 3u >= cap) return false;
    out[pos++] = '\'';
    out[pos++] = ']';
    out[pos]   = '\0';
    return true;
}
#endif

bool rosie_os_open_folder(const char *dir) {
    if (!dir || !*dir || path_has_control_chars(dir)) return false;
    if (strlen(dir) >= ROSIE_OS_CANON_CAP) return false;

#ifdef _WIN32
    wchar_t wdir[ROSIE_OS_CANON_CAP];
    if (!win32_to_wide(dir, wdir, (int)ROSIE_ARRAY_LEN(wdir))) return false;
    DWORD attrs = GetFileAttributesW(wdir);
    if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u) {
        return false;
    }
    HMODULE h_shell = LoadLibraryA("shell32.dll");
    if (!h_shell) return false;
    FARPROC proc = GetProcAddress(h_shell, "ShellExecuteW");
    bool ok = false;
    if (proc) {
        RosieShellExecuteWFn fn = NULL;
        memcpy(&fn, &proc, sizeof(fn));
        HINSTANCE r = fn(NULL, L"open", wdir, NULL, NULL, SW_SHOWNORMAL);
        ok = ((INT_PTR)r > 32);
    }
    FreeLibrary(h_shell);
    return ok;
#else
    struct stat st;
    if (stat(dir, &st) != 0 || !S_ISDIR(st.st_mode)) return false;

    char canon[ROSIE_OS_CANON_CAP];
    const char *target = dir;
    char *rp = realpath(dir, NULL);
    if (rp) {
        if (strlen(rp) < sizeof(canon)) {
            rosie_strlcpy(canon, rp, sizeof(canon));
            target = canon;
        }
        free(rp);
    }

#ifdef __APPLE__
    const char *argv[] = { "open", target, NULL };
    return native_spawn_argv(NULL, NULL, argv, false, 0, NULL, NULL, 0u);
#else
    /* 1. Try freedesktop D-Bus FileManager1.ShowFolders (cleanly activates KDE/GNOME/etc. FM). */
    if (target[0] == '/' &&
        rosie_env("DBUS_SESSION_BUS_ADDRESS") &&
        native_probe_exe(NULL, "gdbus")) {
        char uri_arr[ROSIE_OS_CANON_CAP * 3u + 32u];
        if (format_file_manager_uri_array(target, uri_arr, sizeof(uri_arr))) {
            const char *gdbus_argv[] = {
                "gdbus", "call", "--session",
                "--timeout", "2",
                "--dest", "org.freedesktop.FileManager1",
                "--object-path", "/org/freedesktop/FileManager1",
                "--method", "org.freedesktop.FileManager1.ShowFolders",
                uri_arr, "",
                NULL
            };
            int ec = -1;
            if (native_spawn_argv(NULL, NULL, gdbus_argv, true, 2200, &ec, NULL, 0u) && ec == 0) {
                return true;
            }
        }
    }

    /* 2. Probe standard GUI file managers in PATH (immune to broken kitty-open.desktop xdg-mime). */
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_linux_gui_fms); i++) {
        if (native_probe_exe(NULL, k_linux_gui_fms[i])) {
            const char *fm_argv[] = { k_linux_gui_fms[i], target, NULL };
            if (native_spawn_argv(NULL, NULL, fm_argv, false, 0, NULL, NULL, 0u)) {
                return true;
            }
        }
    }

    /* 3. Fallback to gio open -> xdg-open. */
    if (native_probe_exe(NULL, "gio")) {
        const char *gio_argv[] = { "gio", "open", target, NULL };
        if (native_spawn_argv(NULL, NULL, gio_argv, false, 0, NULL, NULL, 0u)) {
            return true;
        }
    }
    if (native_probe_exe(NULL, "xdg-open")) {
        const char *xdg_argv[] = { "xdg-open", target, NULL };
        if (native_spawn_argv(NULL, NULL, xdg_argv, false, 0, NULL, NULL, 0u)) {
            return true;
        }
    }
    return false;
#endif
#endif
}

static bool app_name_is_safe(const char *name) {
    if (!name || !*name) return false;
    size_t len = strlen(name);
    if (len > 96u) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)name[i];
        if (c < 0x20u || c == 0x7fu) return false;
        if (c == '/' || c == '\\' || c == ';' || c == '|' || c == '&' ||
            c == '`' || c == '$' || c == '>' || c == '<' || c == '*' ||
            c == '?' || c == '"' || c == '\'') {
            return false;
        }
    }
    return true;
}

typedef struct {
    const char *alias;
    const char *linux_exes[4];
    const char *win_exes[4];
    const char *mac_app;
} RosieAppAlias;

static const RosieAppAlias k_app_aliases[] = {
    { "browser",    { "firefox", "chromium", "google-chrome", "brave" }, { "msedge.exe", "chrome.exe", "firefox.exe", NULL }, "Safari" },
    { "firefox",    { "firefox", "firefox-esr", NULL, NULL },            { "firefox.exe", NULL, NULL, NULL },                  "Firefox" },
    { "chrome",     { "google-chrome", "chromium", "google-chrome-stable", NULL }, { "chrome.exe", NULL, NULL, NULL },        "Google Chrome" },
    { "terminal",   { "kitty", "alacritty", "ghostty", "wezterm" },      { "wt.exe", "powershell.exe", "cmd.exe", NULL },      "Terminal" },
    { "code",       { "code", "codium", "cursor", NULL },                { "code.exe", "cursor.exe", NULL, NULL },             "Visual Studio Code" },
    { "vscode",     { "code", "codium", NULL, NULL },                    { "code.exe", NULL, NULL, NULL },                     "Visual Studio Code" },
    { "files",      { "dolphin", "nautilus", "thunar", "nemo" },         { "explorer.exe", NULL, NULL, NULL },                 "Finder" },
    { "explorer",   { "dolphin", "nautilus", "thunar", NULL },           { "explorer.exe", NULL, NULL, NULL },                 "Finder" },
    { "calculator", { "kcalc", "gnome-calculator", "qalculate-gtk", "galculator" }, { "calc.exe", NULL, NULL, NULL },          "Calculator" },
    { "notepad",    { "kate", "gedit", "gnome-text-editor", "mousepad" },{ "notepad.exe", NULL, NULL, NULL },                  "TextEdit" },
    { "spotify",    { "spotify", "spotify-launcher", NULL, NULL },       { "Spotify.exe", NULL, NULL, NULL },                  "Spotify" },
    { "discord",    { "discord", "vesktop", "webcord", NULL },           { "Discord.exe", NULL, NULL, NULL },                  "Discord" },
    { "obsidian",   { "obsidian", NULL, NULL, NULL },                    { "Obsidian.exe", NULL, NULL, NULL },                 "Obsidian" },
    { "steam",      { "steam", NULL, NULL, NULL },                       { "steam.exe", NULL, NULL, NULL },                    "Steam" },
};

bool rosie_os_launch_app(RosieOsActions *oa,
                         const RosieAuthzCtx *authz,
                         const char *app_name,
                         RosieOsActionResult *res) {
    RosieOsActionResult local;
    if (!res) res = &local;
    memset(res, 0, sizeof(*res));
    res->authz = ROSIE_AUTHZ_DENY;

    if (!oa || !oa->host || !authz || !app_name || !*app_name) {
        rosie_strlcpy(res->error, "invalid arguments", sizeof(res->error));
        return false;
    }

    char reason[128] = "";
    res->authz = rosie_authz_check_cap(authz, ROSIE_CAP_DESKTOP_ACT, false, reason, sizeof(reason));
    if (res->authz != ROSIE_AUTHZ_ALLOW) {
        rosie_strlcpy(res->error, reason[0] ? reason : "desktop action denied", sizeof(res->error));
        return false;
    }

    char clean[128];
    rosie_strlcpy(clean, app_name, sizeof(clean));
    rosie_str_trim_inplace(clean);
    if (!app_name_is_safe(clean)) {
        rosie_strlcpy(res->error, "unsafe application name", sizeof(res->error));
        return false;
    }

    const RosieOsActionsHost *h = oa->host;
    bool is_win = (h->os_name && rosie_str_ieq(h->os_name, "win32"));
    bool is_mac = (h->os_name && rosie_str_ieq(h->os_name, "macos"));

    if (is_mac) {
        const char *mac_target = clean;
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_app_aliases); i++) {
            if (rosie_str_ieq(clean, k_app_aliases[i].alias) && k_app_aliases[i].mac_app) {
                mac_target = k_app_aliases[i].mac_app;
                break;
            }
        }
        const char *argv[] = { "open", "-a", mac_target, NULL };
        if (h->spawn_argv && h->spawn_argv(oa->host_ctx, NULL, argv, false, 0, NULL, NULL, 0u)) {
            res->ok = true;
            rosie_strlcpy(res->resolved_target, mac_target, sizeof(res->resolved_target));
            snprintf(res->output, sizeof(res->output), "Launched %s", mac_target);
            return true;
        }
        rosie_strlcpy(res->error, "application not found", sizeof(res->error));
        return false;
    }

    /* 1. Try canonical cross-platform alias candidates via host->probe_exe + host->spawn_argv */
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_app_aliases); i++) {
        if (!rosie_str_ieq(clean, k_app_aliases[i].alias)) continue;
        const char *const *cands = is_win ? k_app_aliases[i].win_exes : k_app_aliases[i].linux_exes;
        for (size_t k = 0u; k < 4u && cands[k]; k++) {
            if (h->probe_exe && !h->probe_exe(oa->host_ctx, cands[k])) continue;
            const char *argv[] = { cands[k], NULL };
            if (h->spawn_argv && h->spawn_argv(oa->host_ctx, NULL, argv, false, 0, NULL, NULL, 0u)) {
                res->ok = true;
                rosie_strlcpy(res->resolved_target, cands[k], sizeof(res->resolved_target));
                snprintf(res->output, sizeof(res->output), "Launched %s", cands[k]);
                return true;
            }
        }
    }

    /* 2. Direct lowercase exe probe (on Windows also try "<name>.exe") */
    char low[128] = "";
    size_t clen = strlen(clean);
    for (size_t i = 0u; i < clen && i + 1u < sizeof(low); i++) {
        unsigned char c = (unsigned char)clean[i];
        low[i] = (c == ' ') ? '-' : (char)tolower(c);
    }
    low[clen < sizeof(low) ? clen : sizeof(low) - 1u] = '\0';

    char win_cand[140] = "";
    if (is_win && !rosie_str_ends_with_ci(low, ".exe")) {
        snprintf(win_cand, sizeof(win_cand), "%s.exe", low);
    }
    const char *direct[3] = { low, win_cand[0] ? win_cand : NULL, clean };
    for (size_t k = 0u; k < 3u; k++) {
        if (!direct[k] || !direct[k][0]) continue;
        if (h->probe_exe && !h->probe_exe(oa->host_ctx, direct[k])) continue;
        const char *argv[] = { direct[k], NULL };
        if (h->spawn_argv && h->spawn_argv(oa->host_ctx, NULL, argv, false, 0, NULL, NULL, 0u)) {
            res->ok = true;
            rosie_strlcpy(res->resolved_target, direct[k], sizeof(res->resolved_target));
            snprintf(res->output, sizeof(res->output), "Launched %s", direct[k]);
            return true;
        }
    }

    /* 3. Linux gtk-launch fallback for installed .desktop entries */
    if (!is_win && h->probe_exe && h->probe_exe(oa->host_ctx, "gtk-launch")) {
        char desk[144];
        snprintf(desk, sizeof(desk), "%s.desktop", low);
        const char *argv[] = { "gtk-launch", desk, NULL };
        int ec = -1;
        if (h->spawn_argv && h->spawn_argv(oa->host_ctx, NULL, argv, true, 1500, &ec, NULL, 0u) && ec == 0) {
            res->ok = true;
            rosie_strlcpy(res->resolved_target, desk, sizeof(res->resolved_target));
            snprintf(res->output, sizeof(res->output), "Launched %s", clean);
            return true;
        }
    }

    res->needs_vision_fallback = true;
    snprintf(res->error, sizeof(res->error), "application '%s' not found", clean);
    return false;
}
