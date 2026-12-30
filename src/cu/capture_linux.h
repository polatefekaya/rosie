/* Universal Linux Screen Capture Strategy Chain (`src/cu/capture_linux.{h,c}`).
 *
 * ZERO hardcoded desktop environment or compositor! At runtime, probes and selects the
 * fastest, lowest-memory push capture backend available on the current Linux session:
 *   1. XDG Desktop Portal ScreenCast + PipeWire Video (GNOME, KDE, Hyprland, Sway, Niri, COSMIC)
 *   2. Direct Wayland `ext-image-copy-capture-v1`     (zero-dialog wlroots/Hyprland/Niri/Sway)
 *   3. X11 `MIT-SHM` via dynamic `dlopen`             (XFCE, i3, Cinnamon, MATE, KDE/GNOME X11)
 *   4. Generic `rosie_screen_backend()`               (grim/scrot last-resort fallback)
 *
 * Override with `ROSIE_CAPTURE_BACKEND=auto|portal|wayland|x11` for testing or preference.
 */
#ifndef ROSIE_CU_CAPTURE_LINUX_H
#define ROSIE_CU_CAPTURE_LINUX_H

#include "core/rosie_screen_stream.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieLinuxCapture RosieLinuxCapture;

RosieLinuxCapture *rosie_linux_capture_create(void);
void               rosie_linux_capture_destroy(RosieLinuxCapture *cap);

/* Active backend label ("portal-pipewire", "wayland-ext-copy", "x11-shm", "fallback", "idle"). */
const char *rosie_linux_capture_active_name(const RosieLinuxCapture *cap);

/* Expose as portable `RosieScreenCaptureBackend` vtable for `RosieServer`. */
const RosieScreenCaptureBackend *rosie_linux_capture_backend(RosieLinuxCapture *cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_CAPTURE_LINUX_H */
