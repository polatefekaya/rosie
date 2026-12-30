/* Universal Linux Compositor Virtual Display Backend (`src/cu/vdisplay_linux.{h,c}`).
 *
 * Implements the pure-C17 `RosieVirtualDisplayBackend` vtable without hardcoding a single
 * desktop environment:
 *   - Hyprland : `hyprctl output create headless` + `hyprctl keyword monitor <name>,<W>x<H>@<HZ>,auto,1`
 *   - Sway     : `swaymsg create_output` + `swaymsg output <name> mode <W>x<H>@<HZ>Hz`
 *   - Others   : Safe no-op (`ROSIE_DISPLAY_AWAKE`), ready for GNOME/KDE/X11 extensions.
 *
 * Never wakes sleeping physical monitors (`dpms off`), tracks exact ownership so only Rosie-created
 * virtual outputs are removed on disconnect/exit, and cleans up deterministically.
 */
#ifndef ROSIE_CU_VDISPLAY_LINUX_H
#define ROSIE_CU_VDISPLAY_LINUX_H

#include "core/rosie_vdisplay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieLinuxVDisplay RosieLinuxVDisplay;

RosieLinuxVDisplay *rosie_linux_vdisplay_create(void);
void                rosie_linux_vdisplay_destroy(RosieLinuxVDisplay *vd);

/* Expose as portable `RosieVirtualDisplayBackend` vtable for `RosieServer`. */
const RosieVirtualDisplayBackend *rosie_linux_vdisplay_backend(RosieLinuxVDisplay *vd);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_VDISPLAY_LINUX_H */
