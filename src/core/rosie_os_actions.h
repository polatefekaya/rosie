/* Pure C17 Portable 3-Layer Cross-Platform OS Actions & Verified Deep-Link Registry
 * (`src/core/rosie_os_actions.{h,c}`).
 *
 * ZERO GLib / GTK / Wayland / OS-only headers in public API.
 * Compiles cleanly on Linux GCC, Windows MinGW (`x86_64-w64-mingw32-gcc`), and macOS.
 *
 * Architecture:
 *   1. Semantic Deep-Link Registry (`RosieDeepLinkId`): LLM never guesses raw OS URIs;
 *      walks platform-specific fallback chains and verifies active-window landing.
 *   2. Localized Known Folders (`RosieKnownDir`): XDG `user-dirs.dirs` on Linux,
 *      `SHGetKnownFolderPath` on Windows, standard user folders on macOS.
 *   3. Pure-C17 Terminal Adapter (`RosieTerminalPlan`): 14 terminals across Linux/Win/macOS
 *      with ZERO `sh -c` string concatenation (literal `argv[]` slots only).
 *   4. Mockable Platform Host Vtable (`RosieOsActionsHost`) + Authz-Enforced High-Level
 *      OS Operations (`RosieOsActions`) sharing one policy/authz/verification core.
 */
#ifndef ROSIE_CORE_OS_ACTIONS_H
#define ROSIE_CORE_OS_ACTIONS_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Semantic Deep-Link Enum (LLM never guesses raw URIs) ---------- */

typedef enum {
    ROSIE_DL_NONE = 0,
    ROSIE_DL_SETTINGS_WIFI,
    ROSIE_DL_SETTINGS_BLUETOOTH,
    ROSIE_DL_SETTINGS_SOUND,
    ROSIE_DL_SETTINGS_DISPLAY,
    ROSIE_DL_SETTINGS_POWER,
    ROSIE_DL_SETTINGS_STORAGE,
    ROSIE_DL_SETTINGS_APPS,
    ROSIE_DL_SETTINGS_PRIVACY,
    ROSIE_DL_SETTINGS_UPDATES,
    ROSIE_DL_SETTINGS_KEYBOARD,
    ROSIE_DL_EDITOR_OPEN_LINE
} RosieDeepLinkId;

/* Parse semantic identifier (e.g. "settings.bluetooth") case-insensitively;
 * returns ROSIE_DL_NONE if unknown. */
RosieDeepLinkId rosie_os_parse_deeplink(const char *semantic_id);

/* Return canonical static semantic name for `id` (caller does not free). */
const char *rosie_os_deeplink_name(RosieDeepLinkId id);

/* ---------- 2. Localized Known Folders ---------- */

typedef enum {
    ROSIE_KDIR_HOME = 0,
    ROSIE_KDIR_DESKTOP,
    ROSIE_KDIR_DOWNLOADS,
    ROSIE_KDIR_DOCUMENTS,
    ROSIE_KDIR_PICTURES,
    ROSIE_KDIR_MUSIC
} RosieKnownDir;

/* Resolve localized user directory into `out` (UTF-8, NUL-terminated).
 * Linux: parses `~/.config/user-dirs.dirs` with `$HOME` expansion and fallback.
 * Win32: dynamically calls `SHGetKnownFolderPath` with `USERPROFILE` fallback.
 * macOS: resolves `~/Desktop`, `~/Downloads`, etc. */
bool rosie_os_known_dir(RosieKnownDir kind, char *out, size_t cap);

/* Open an existing local directory in the user's native graphical file manager.
 * Rejects NULL, empty strings, control characters, and non-existent or non-directory paths.
 * Linux: tries freedesktop D-Bus `FileManager1.ShowFolders` (2s timeout), then probes standard
 * GUI file managers in PATH (dolphin, nautilus, thunar, nemo, pcmanfm-qt, pcmanfm, caja,
 * cosmic-files, spacefm), then falls back to `gio open` -> `xdg-open`.
 * Win32: UTF-16 `ShellExecuteW(NULL, L"open", wdir, NULL, NULL, SW_SHOWNORMAL)`.
 * macOS: detached `open <dir>`. */
bool rosie_os_open_folder(const char *dir);

/* ---------- 3. Pure-C17 Terminal Adapter (14 terminals, ZERO `sh -c`) ---------- */

typedef struct {
    char        exe[64];
    char        argv_storage[12][256];
    const char *argv[13]; /* argv[0..argc-1] point into argv_storage; argv[argc] == NULL */
    size_t      argc;
} RosieTerminalPlan;

/* Build a direct-exec terminal launch plan without any shell string concatenation.
 * `preferred_term_opt`: optional terminal name/path (e.g. "kitty", "ghostty", "wt.exe",
 * "Terminal.app"); NULL/empty uses `$TERMINAL` or platform default.
 * NOTE: `out->argv[]` entries point into `out->argv_storage[]`; do not shallow-copy `out`. */
bool rosie_os_build_terminal_plan(const char *preferred_term_opt,
                                  const char *work_dir,
                                  const char *const *cmd_argv,
                                  size_t cmd_argc,
                                  bool keep_open,
                                  RosieTerminalPlan *out);

/* ---------- 4. Platform Host Vtable & Authz-Enforced OS Actions ---------- */

typedef struct {
    bool               ok;
    RosieAuthzDecision authz;
    int                exit_code;
    bool               needs_vision_fallback;
    char               resolved_target[256];
    char               output[1024];
    char               error[256];
} RosieOsActionResult;

typedef struct {
    const char *os_name; /* "linux", "win32", "macos", "mock" */
    bool (*probe_exe)(void *ctx, const char *exe_name);
    bool (*spawn_argv)(void *ctx,
                       const char *work_dir,
                       const char *const *argv,
                       bool wait_exit,
                       int timeout_ms,
                       int *exit_code_out,
                       char *stdout_out,
                       size_t stdout_cap);
    bool (*open_uri)(void *ctx, const char *uri);
    bool (*get_active_window)(void *ctx,
                              char *app_out,
                              size_t app_cap,
                              char *title_out,
                              size_t title_cap);
    bool (*move_to_trash)(void *ctx, const char *canon_path);
    bool (*check_permissions)(void *ctx, char *missing_out, size_t missing_cap);
    void (*sleep_ms)(void *ctx, uint32_t ms);
} RosieOsActionsHost;

typedef struct {
    const RosieOsActionsHost *host;
    void                     *host_ctx;
    char                      preferred_terminal[64];
    char                      audit_path[512];
} RosieOsActions;

/* Return static built-in native host vtable for the current OS (caller does not free). */
const RosieOsActionsHost *rosie_os_actions_native_host(void);

/* Initialize `oa` with `host_opt` (or built-in native host when `host_opt == NULL`). */
void rosie_os_actions_init(RosieOsActions *oa,
                           const RosieOsActionsHost *host_opt,
                           void *host_ctx);

/* List directory entries inside an authorized vault/extra root. */
bool rosie_os_fs_list(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *dir,
                      char *out,
                      size_t out_cap,
                      RosieOsActionResult *res);

/* Atomically copy a file (authz on BOTH `src` and `dst`, refuses >250 MB without Tier-2,
 * refuses overwriting existing `dst` without `overwrite && tier2_confirmed`). */
bool rosie_os_fs_copy(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *src,
                      const char *dst,
                      bool overwrite,
                      RosieOsActionResult *res);

/* Move/rename a file (authz on BOTH `src` and `dst`, overwrite-gated, with EXDEV
 * cross-filesystem fallback via atomic copy + size verification + unlink). */
bool rosie_os_fs_move(RosieOsActions *oa,
                      const RosieAuthzCtx *authz,
                      const char *src,
                      const char *dst,
                      bool overwrite,
                      RosieOsActionResult *res);

/* Create a directory (and missing parents) inside an authorized root. */
bool rosie_os_fs_mkdir(RosieOsActions *oa,
                       const RosieAuthzCtx *authz,
                       const char *dir,
                       RosieOsActionResult *res);

/* Delete a file or empty directory (ALWAYS requires Tier-2; moves to OS Trash when
 * `to_trash == true`, permanent unlink when `to_trash == false`). */
bool rosie_os_fs_delete(RosieOsActions *oa,
                        const RosieAuthzCtx *authz,
                        const char *path,
                        bool to_trash,
                        RosieOsActionResult *res);

/* Open a file with the default desktop handler. Blocks executable/launcher extensions
 * (`rosie_authz_is_executable_path`) unless `authz->tier2_confirmed == true`. */
bool rosie_os_open_file(RosieOsActions *oa,
                        const RosieAuthzCtx *authz,
                        const char *path,
                        RosieOsActionResult *res);

/* Launch an interactive terminal window in `dir` optionally running `cmd_argv[0..cmd_argc-1]`
 * with zero shell string concatenation. */
bool rosie_os_open_terminal(RosieOsActions *oa,
                            const RosieAuthzCtx *authz,
                            const char *dir,
                            const char *const *cmd_argv,
                            size_t cmd_argc,
                            bool keep_open,
                            RosieOsActionResult *res);

/* Run a direct `argv[]` command with timeout, hard Tier-3 catastrophic blocklist, and
 * strict read-only Tier-1 allowlist (non-allowlisted or tainted commands require Tier-2). */
bool rosie_os_run_argv(RosieOsActions *oa,
                       const RosieAuthzCtx *authz,
                       const char *dir,
                       const char *const *argv,
                       int timeout_ms,
                       RosieOsActionResult *res);

/* Open a verified semantic deep-link across platform fallback chains and verify landing
 * via closed-loop active-window polling (up to 3x / 1.5 s). Sets `res->needs_vision_fallback`
 * when no handler exists, window does not change, or OS bounces to generic Settings home. */
bool rosie_os_open_deeplink(RosieOsActions *oa,
                            const RosieAuthzCtx *authz,
                            RosieDeepLinkId id,
                            const char *arg_opt,
                            RosieOsActionResult *res);

/* Portable direct-exec application launcher (zero shell concatenation, authz-enforced on
 * `ROSIE_CAP_DESKTOP_ACT`). Resolves friendly names (e.g. "firefox", "code", "notepad",
 * "calculator", "terminal") across Linux `.desktop`/PATH, Windows exe/AppPaths, and macOS `open -a`. */
bool rosie_os_launch_app(RosieOsActions *oa,
                         const RosieAuthzCtx *authz,
                         const char *app_name,
                         RosieOsActionResult *res);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_OS_ACTIONS_H */
