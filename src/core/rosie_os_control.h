/* Pure C17 Universal OS Control Plane & Hardware Abstraction Layer (`src/core/rosie_os_control.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 GUI headers in public API.
 * Compiles cleanly on Linux GCC, Windows MinGW (`x86_64-w64-mingw32-gcc`), and macOS Clang.
 *
 * Architectural Goals:
 *   1. One portable semantic verb space (`sys.<domain>.<action>`) across all 10 OS subsystems:
 *        Audio & Routing, Display & Brightness, Connectivity (Wi-Fi/BT/IP), Power & Session,
 *        Window & Workspace Management, System Telemetry & Health (CPU/RAM/VRAM/Temp/Disk/Ports),
 *        Process Lifecycle, Background Services, Clipboard & Bounded File Search,
 *        Notifications, Do-Not-Disturb & Timers.
 *   2. Dynamic Runtime Capability Probing (`RosieOsCaps`): automatically detects what actually
 *      exists on the host (PipeWire/PulseAudio/ALSA, Hyprland/Sway/Niri/KDE/X11, NM/iwd, BlueZ,
 *      systemd/OpenRC, Win32 WASAPI/DXVA2/SCM/Toolhelp32/EnumWindows, macOS CoreAudio/launchctl)
 *      with zero distro hardcoding and clean `needs_vision_fallback` reporting when unavailable.
 *   3. Mandatory 3-Tier RBAC + Safety Enforcement:
 *        - Tier-1: Read-only & reversible controls (Owner/Trusted per capability).
 *        - Tier-2: High-impact mutations (sleep/reboot/shutdown, process kill, service stop/restart,
 *                  Wi-Fi disable, clipboard clear) REQUIRE `authz->tier2_confirmed == true`.
 *        - Tier-3: Hard-blocked always (PID <= 1, self PID, other-UID kill, critical OS processes,
 *                  shell metacharacters in any argument).
 *   4. Zero `sh -c` concatenation anywhere: direct kernel/OS C APIs first, direct `argv[]`
 *      `execvp`/`CreateProcessW` when invoking native system utilities.
 */
#ifndef ROSIE_CORE_OS_CONTROL_H
#define ROSIE_CORE_OS_CONTROL_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Dynamic Runtime Capability Bitmask ---------- */

typedef enum {
    ROSIE_OSCAP_NONE         = 0u,
    ROSIE_OSCAP_AUDIO        = (1u << 0),
    ROSIE_OSCAP_DISPLAY      = (1u << 1),
    ROSIE_OSCAP_NETWORK      = (1u << 2),
    ROSIE_OSCAP_BLUETOOTH    = (1u << 3),
    ROSIE_OSCAP_POWER        = (1u << 4),
    ROSIE_OSCAP_WINDOWS      = (1u << 5),
    ROSIE_OSCAP_TELEMETRY    = (1u << 6),
    ROSIE_OSCAP_PROCESS      = (1u << 7),
    ROSIE_OSCAP_SERVICES     = (1u << 8),
    ROSIE_OSCAP_CLIPBOARD    = (1u << 9),
    ROSIE_OSCAP_FILES_SEARCH = (1u << 10),
    ROSIE_OSCAP_NOTIFY_DND   = (1u << 11),
    ROSIE_OSCAP_ALL          = 0x0FFFu
} RosieOsCapBits;

/* ---------- 2. Structured Result & Telemetry Types ---------- */

typedef struct {
    bool               ok;
    RosieAuthzDecision authz;
    bool               needs_vision_fallback;
    char               backend[48];   /* e.g. "pipewire-wpctl", "hyprland", "procfs", "win32-wasapi" */
    char               summary[512];  /* concise natural-speech summary for Voice Chat / TTS */
    char               data[2048];    /* detailed structured/tabular output for CLI / Agent */
    char               error[256];
} RosieOsCtrlResult;

typedef struct {
    char     os_name[32];        /* "linux", "win32", "macos", "mock" */
    char     desktop_env[64];    /* "hyprland", "sway", "niri", "kde", "gnome", "x11", "win32", "macos" */
    char     audio_backend[32];  /* "wpctl", "pactl", "amixer", "win32", "osascript" */
    char     net_backend[32];    /* "nmcli", "iwctl", "netsh", "networksetup" */
    char     svc_backend[32];    /* "systemd", "openrc", "win32-scm", "launchd" */
    uint32_t caps;               /* bitmask of RosieOsCapBits */
} RosieOsEnvInfo;

/* ---------- 3. Pluggable OS Control HAL Vtable (100% Mockable!) ---------- */

typedef struct RosieOsControlHal {
    const char *name;
    uint32_t (*probe_env)(void *ctx, RosieOsEnvInfo *out);
    bool     (*exec_verb)(void *ctx,
                          const RosieOsEnvInfo *env,
                          const char *verb,
                          const char *arg1,
                          const char *arg2,
                          RosieOsCtrlResult *res);
} RosieOsControlHal;

typedef struct {
    const RosieOsControlHal *hal;
    void                    *hal_ctx;
    RosieOsEnvInfo           env;
    bool                     probed;
    char                     audit_path[512];
} RosieOsControl;

/* Return the static built-in native HAL driver for the current OS (Linux / Win32 / macOS). */
const RosieOsControlHal *rosie_os_ctrl_native_hal(void);

/* Initialize `ctrl` with `hal_opt` (or built-in native HAL when `hal_opt == NULL`). */
void rosie_os_ctrl_init(RosieOsControl *ctrl,
                        const RosieOsControlHal *hal_opt,
                        void *hal_ctx);

/* Probe and cache host OS capabilities & active desktop/audio/network/service stack. */
uint32_t rosie_os_ctrl_probe(RosieOsControl *ctrl, RosieOsEnvInfo *out_opt);

/* Format a compact human-readable capability digest for ROSIE_SELF_STATE / diagnostics. */
size_t rosie_os_ctrl_format_caps(RosieOsControl *ctrl, char *out, size_t out_cap);

/* Returns true if `verb` is a valid canonical `sys.*` verb. */
bool rosie_os_ctrl_is_valid_verb(const char *verb);

/* Returns true if `verb` requires Tier-2 confirmation (sleep/reboot/shutdown, kill, svc stop/restart, etc.). */
bool rosie_os_ctrl_requires_tier2(const char *verb, const char *arg1);

/* Returns true if `proc_name` is a protected OS-critical process that can NEVER be killed (Tier-3). */
bool rosie_os_ctrl_is_protected_process(const char *proc_name);

/* Safe argument validator (rejects shell metacharacters, NUL/control bytes, and traversal). */
bool rosie_os_ctrl_arg_is_safe(const char *arg, bool allow_spaces, bool allow_path_chars);

/* Execute a canonical `sys.<domain>.<action>` verb through full 3-tier RBAC, safety checks,
 * HAL dispatch, and hash-chained `audit.jsonl` logging. */
bool rosie_os_ctrl_exec(RosieOsControl *ctrl,
                        const RosieAuthzCtx *authz,
                        const char *verb,
                        const char *arg1_opt,
                        const char *arg2_opt,
                        RosieOsCtrlResult *res);

/* Pure-C17 bounded recursive file search in `root_dir` (max depth 5, max 20 matches, skips
 * `.git`/`node_modules`/`target`/`build`). Shared identically by Linux, Windows, and macOS! */
size_t rosie_os_ctrl_find_files(const char *root_dir,
                                const char *query,
                                char *out,
                                size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_OS_CONTROL_H */
