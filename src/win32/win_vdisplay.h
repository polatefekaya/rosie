/* Native Windows Virtual / Indirect Display Adapter (`src/win32/win_vdisplay.{h,c}`).
 *
 * Implements the portable pure-C17 `RosieVirtualDisplayBackend` vtable on Windows 10/11:
 *   - Detects physical vs Indirect Display Driver (IDD / VDD / SudoVDA / Parsec VDD / MttVDD)
 *     displays via `EnumDisplayDevicesA` + `rosie_vdisplay_is_win_virtual_adapter()`.
 *   - Applies client-requested `<W>x<H>@<HZ>` modes on virtual displays without waking physical
 *     monitors via `ChangeDisplaySettingsExA` and restores the previous `DEVMODEA` on disconnect.
 */
#ifndef ROSIE_WIN32_VDISPLAY_H
#define ROSIE_WIN32_VDISPLAY_H

#include "core/rosie_vdisplay.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieWinVDisplay RosieWinVDisplay;

RosieWinVDisplay *rosie_win_vdisplay_new(void);
void              rosie_win_vdisplay_free(RosieWinVDisplay *vd);

/* Expose as portable `RosieVirtualDisplayBackend` vtable for `RosieServer`. */
const RosieVirtualDisplayBackend *rosie_win_vdisplay_backend(RosieWinVDisplay *vd);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_VDISPLAY_H */
