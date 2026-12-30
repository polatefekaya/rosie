/* Universal XDG Desktop Portal ScreenCast + PipeWire Push Video Capture (Linux).
 *
 * Works across GNOME Wayland, KDE Plasma 6 Wayland, Hyprland, Sway, Niri, COSMIC, and LXQt:
 *   - Negotiates `org.freedesktop.portal.ScreenCast` via GDBus with `persist_mode = 2`
 *     and persists `restore_token` (0600) so the OS consent dialog appears at most once.
 *   - Streams damage-pushed video frames from PipeWire (`SPA_VIDEO_FORMAT_BGRx/BGRA/RGBx/RGBA`)
 *     on a dedicated `pw_thread_loop` with zero polling overhead.
 */
#ifndef ROSIE_CU_CAPTURE_PORTAL_PW_H
#define ROSIE_CU_CAPTURE_PORTAL_PW_H

#include "core/rosie_video_enc.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosiePortalPwCapture RosiePortalPwCapture;

/* Fast (<200 ms) D-Bus probe for `org.freedesktop.portal.ScreenCast` availability. */
bool rosie_portal_pw_available(void);

/* Probe whether the active desktop portal (GNOME Mutter / KDE Plasma 6 KWin) advertises
 * ScreenCast `AvailableSourceTypes & 4` (native headless `VIRTUAL` monitor creation). */
bool rosie_portal_pw_supports_virtual(void);

/* Create and start a Portal + PipeWire capture session. Returns NULL if unavailable or cancelled. */
RosiePortalPwCapture *rosie_portal_pw_capture_create(void);

/* Extended creator allowing headless GNOME/KDE `SourceType = VIRTUAL (4)` with preferred WxH@Hz. */
RosiePortalPwCapture *rosie_portal_pw_capture_create_ex(bool    prefer_virtual,
                                                        int32_t pref_w,
                                                        int32_t pref_h,
                                                        int32_t pref_hz);

/* Zero-copy GPU DMA-BUF grab when compositor delivers `SPA_DATA_DmaBuf`.
 * Caller releases `*out` with `rosie_gpu_frame_release(out)`. Returns false if the compositor
 * is delivering CPU SHM frames (caller should use `rosie_portal_pw_capture_grab()`). */
bool rosie_portal_pw_capture_grab_gpu(RosiePortalPwCapture *c,
                                      uint32_t              timeout_ms,
                                      RosieGpuFrame        *out);

/* Copy the latest compositor-pushed RGBA8 frame (blocks up to `timeout_ms` only for the very first
 * frame). Caller frees `*rgba_out` with `free()`. Returns false if the portal stream closed. */
bool rosie_portal_pw_capture_grab(RosiePortalPwCapture *c,
                                  uint32_t              timeout_ms,
                                  uint8_t             **rgba_out,
                                  int32_t              *w_out,
                                  int32_t              *h_out,
                                  int32_t              *stride_out);

/* Optional event-driven push callback invoked on PipeWire RT thread whenever a new frame lands. */
void rosie_portal_pw_capture_set_notify(RosiePortalPwCapture *c,
                                        void (*cb)(void *ud),
                                        void *ud);

void rosie_portal_pw_capture_destroy(RosiePortalPwCapture *c);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_CAPTURE_PORTAL_PW_H */
