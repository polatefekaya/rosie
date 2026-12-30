/* Pure C17 Portable Virtual / Headless Display Core (`src/core/rosie_vdisplay.{h,c}`).
 *
 * ZERO GLib, ZERO GTK, ZERO Wayland, ZERO Win32 headers — compiles identically across
 * Linux, Windows (MinGW), macOS, and ASan/UBSan unit tests.
 *
 * Solves remote desktop streaming when the host's physical monitor(s) are asleep (DPMS off),
 * unplugged, or stuck on a low-resolution emergency fallback (e.g. 1080p `FALLBACK`),
 * WITHOUT waking the physical display:
 *   - Defines the narrow SOLID `RosieVirtualDisplayBackend` vtable implemented per OS/compositor
 *     (Hyprland `output create headless`, Sway `create_output`, future Win32 IDD / macOS CGVirtualDisplay).
 *   - Provides `RosieVirtualDisplayManager`: refcounted session lifecycle, deterministic resolution/Hz
 *     mode selection & clamping, and pure-C17 JSON output classifiers for unit testing.
 */
#ifndef ROSIE_CORE_VDISPLAY_H
#define ROSIE_CORE_VDISPLAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_VDISPLAY_MIN_W      640
#define ROSIE_VDISPLAY_MIN_H      480
#define ROSIE_VDISPLAY_MAX_W      3840
#define ROSIE_VDISPLAY_MAX_H      2160
#define ROSIE_VDISPLAY_DEFAULT_W  2560
#define ROSIE_VDISPLAY_DEFAULT_H  1440
#define ROSIE_VDISPLAY_MIN_HZ     30
#define ROSIE_VDISPLAY_MAX_HZ     144
#define ROSIE_VDISPLAY_DEFAULT_HZ 60

typedef enum {
    ROSIE_DISPLAY_AWAKE    = 0, /* At least one real physical display is active & awake */
    ROSIE_DISPLAY_HEADLESS = 1, /* No awake physical display (DPMS off / FALLBACK / headless) */
    ROSIE_DISPLAY_VIRTUAL  = 2  /* Rosie's own virtual display is currently active */
} RosieDisplayState;

typedef enum {
    ROSIE_DMODE_MIRROR_AUTO  = 0, /* Mirror awake physical display; auto-create virtual only when headless */
    ROSIE_DMODE_EXTEND_RIGHT = 1, /* Always create a 2nd virtual monitor positioned to the right */
    ROSIE_DMODE_EXTEND_LEFT  = 2  /* Always create a 2nd virtual monitor positioned to the left */
} RosieDisplayMode;

typedef struct {
    char    output_name[64]; /* Compositor/OS output ID, e.g. "HEADLESS-2", "VDD-1" */
    int32_t width;
    int32_t height;
    int32_t refresh_hz;
    int32_t origin_x;
    int32_t origin_y;
    bool    is_virtual;
} RosieVirtualDisplayInfo;

/* Platform-agnostic Virtual Display Vtable (Dependency Inversion Principle).
 * Implementations MUST never wake sleeping physical monitors on probe or ensure_virtual. */
typedef struct {
    const char *name;
    RosieDisplayState (*probe_state)(void *ctx, int32_t *phys_w_out, int32_t *phys_h_out);
    bool (*ensure_virtual)(void *ctx, int32_t width, int32_t height, int32_t refresh_hz,
                           RosieVirtualDisplayInfo *out);
    /* Optional position-aware virtual display creation (pos_dir: 0=auto/headless, +1=right, -1=left).
     * When pos_dir != 0, implementations create a 2nd monitor EVEN when a physical display is awake! */
    bool (*ensure_virtual_at)(void *ctx, int32_t width, int32_t height, int32_t refresh_hz,
                              int32_t pos_dir, RosieVirtualDisplayInfo *out);
    bool (*set_mode)(void *ctx, int32_t width, int32_t height, int32_t refresh_hz,
                     RosieVirtualDisplayInfo *out);
    void (*release_virtual)(void *ctx);
    void *ctx;
} RosieVirtualDisplayBackend;

/* Refcounted pure-C17 Virtual Display Session Manager.
 * Caller synchronizes concurrent access externally (e.g. under `srv->screen_mu`). */
typedef struct {
    const RosieVirtualDisplayBackend *backend;
    uint32_t                          active_sessions;
    bool                              virtual_active;
    RosieDisplayMode                  active_mode;
    RosieVirtualDisplayInfo           active_info;
    int32_t                           last_phys_w;
    int32_t                           last_phys_h;
} RosieVirtualDisplayManager;

void rosie_vdisplay_mgr_init(RosieVirtualDisplayManager       *mgr,
                             const RosieVirtualDisplayBackend *backend);
void rosie_vdisplay_mgr_clear(RosieVirtualDisplayManager *mgr);

/* Compute a clean, even-dimension virtual display mode from client SCREEN_CTRL parameters.
 * When `client_w >= 320 && client_h >= 240`, preserves the client device's native aspect ratio
 * (e.g., 2560x1600 for 16:10 tablets, 2560x1440 for 16:9, 2400x1080 for 20:9 phones) while
 * bounding dimensions safely to even integers inside [640..3840] x [480..2160]. */
void rosie_vdisplay_select_mode_for_aspect(uint16_t max_dim,
                                           bool     native_res,
                                           uint8_t  target_fps,
                                           int32_t  last_phys_w,
                                           int32_t  last_phys_h,
                                           uint16_t client_w,
                                           uint16_t client_h,
                                           int32_t *w_out,
                                           int32_t *h_out,
                                           int32_t *hz_out);

void rosie_vdisplay_select_mode(uint16_t max_dim,
                                bool     native_res,
                                uint8_t  target_fps,
                                int32_t  last_phys_w,
                                int32_t  last_phys_h,
                                int32_t *w_out,
                                int32_t *h_out,
                                int32_t *hz_out);

/* Called when a remote live stream starts or updates its resolution/FPS settings.
 * - Increments refcount only when `is_new_session == true`.
 * - If the host has an awake physical monitor, does NOT create a virtual display (returns false)
 *   and records its physical resolution for future headless sessions.
 * - If the host is headless (DPMS off / FALLBACK / no physical monitor), ensures a high-res
 *   virtual display exists at the requested mode and populates `*info_out` (returns true). */
bool rosie_vdisplay_mgr_acquire_mode(RosieVirtualDisplayManager *mgr,
                                     bool                        is_new_session,
                                     uint16_t                    max_dim,
                                     bool                        native_res,
                                     uint8_t                     target_fps,
                                     uint16_t                    client_w,
                                     uint16_t                    client_h,
                                     RosieDisplayMode            mode,
                                     RosieVirtualDisplayInfo    *info_out);

bool rosie_vdisplay_mgr_acquire_ex(RosieVirtualDisplayManager *mgr,
                                   bool                        is_new_session,
                                   uint16_t                    max_dim,
                                   bool                        native_res,
                                   uint8_t                     target_fps,
                                   uint16_t                    client_w,
                                   uint16_t                    client_h,
                                   RosieVirtualDisplayInfo    *info_out);

bool rosie_vdisplay_mgr_acquire(RosieVirtualDisplayManager *mgr,
                                bool                        is_new_session,
                                uint16_t                    max_dim,
                                bool                        native_res,
                                uint8_t                     target_fps,
                                RosieVirtualDisplayInfo    *info_out);

/* Called when a remote live stream stops or disconnects.
 * Releases the virtual display cleanly once `active_sessions` reaches 0. */
void rosie_vdisplay_mgr_release(RosieVirtualDisplayManager *mgr);

/* Query currently active virtual output name (NULL or "" if streaming a physical monitor). */
const char *rosie_vdisplay_mgr_active_output(const RosieVirtualDisplayManager *mgr);

/* ---- Pure-C17 Compositor Monitor JSON Classifiers (100% unit-testable, zero GLib!) ---- */

typedef struct {
    RosieDisplayState state;
    int32_t           phys_w;
    int32_t           phys_h;
    char              existing_headless[64]; /* First HEADLESS-* output found, if any */
    char              awake_physical[64];    /* First awake physical output found, if any */
    bool              has_fallback;
} RosieMonitorProbeResult;

/* Parse `hyprctl -j monitors all` JSON into a deterministic `RosieMonitorProbeResult`.
 * Recognizes `FALLBACK` / `backend: "headless"` / `dpmsStatus: false` / `disabled: true`. */
bool rosie_vdisplay_parse_hypr_monitors_json(const char              *json,
                                             const char              *owned_virtual_name,
                                             RosieMonitorProbeResult *out);

/* Parse `swaymsg -t get_outputs` JSON into a deterministic `RosieMonitorProbeResult`. */
bool rosie_vdisplay_parse_sway_outputs_json(const char              *json,
                                            const char              *owned_virtual_name,
                                            RosieMonitorProbeResult *out);

/* Universal Linux DRM connector state descriptor (read from `/sys/class/drm/card*-*`). */
typedef struct {
    char name[64];      /* e.g. "card1-DP-1", "card0-Virtual-1", "card0-Writeback-1" */
    bool connected;     /* status == "connected" */
    bool dpms_on;       /* dpms == "On" (false for "Off", "Standby", "Suspend") */
    bool is_virtual;    /* true for Writeback / Virtual / VKMS / EVDI connectors */
} RosieDrmConnector;

/* Classify Linux kernel DRM connectors (compositor-agnostic across GNOME, KDE, X11, wlroots). */
RosieDisplayState rosie_vdisplay_classify_drm_connectors(const RosieDrmConnector *conns,
                                                         size_t                   count);

/* Parse `xrandr --query` text output into a deterministic `RosieMonitorProbeResult`.
 * Also populates `virtual_candidate_out` with the best reusable X11 virtual/disconnected output
 * (preferring `VIRTUAL*`, then disconnected outputs) for headless X11 virtual mode creation. */
bool rosie_vdisplay_parse_xrandr_query(const char              *xrandr_text,
                                       const char              *owned_virtual_name,
                                       bool                     dpms_awake,
                                       RosieMonitorProbeResult *out,
                                       char                    *virtual_candidate_out,
                                       size_t                   candidate_cap);

/* Build a deterministic reduced-blanking CVT-style X11 modeline name + args for `xrandr --newmode`.
 * Pure C17 math (no external `cvt` binary required!). Returns false on invalid dimensions/Hz. */
bool rosie_vdisplay_build_x11_modeline(int32_t width,
                                       int32_t height,
                                       int32_t refresh_hz,
                                       char   *mode_name_out,
                                       size_t  mode_name_cap,
                                       char   *timings_out,
                                       size_t  timings_cap);

/* Classify whether a Windows display adapter description (`DISPLAY_DEVICE.DeviceString`)
 * belongs to a known Windows Indirect Display / Virtual Display Driver (VDD / SudoVDA / Parsec / IDD). */
bool rosie_vdisplay_is_win_virtual_adapter(const char *adapter_desc);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VDISPLAY_H */
