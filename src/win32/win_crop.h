/* Native Windows Screenshot Crop-Anchor Picker (`src/win32/win_crop.{h,c}`).
 *
 * Captures the unobstructed virtual desktop via Win32 GDI BitBlt (Rosie's own HUD overlays are
 * natively excluded by `WDA_EXCLUDEFROMCAPTURE`!), lets the user drag a crisp Wild-Rose selection
 * rectangle over ANY native application, and delegates directly to the shared pure-C17
 * `rosie_wf_visual_build_anchor()` core for resolution-independent normalized coords + dHash64.
 */
#ifndef ROSIE_WIN32_CROP_H
#define ROSIE_WIN32_CROP_H

#include "core/rosie_workflow_anchor.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Capture the primary screen into a newly allocated RGB888 buffer (caller frees via free()). */
bool rosie_win_capture_screen_rgb(uint8_t **rgb_out, int32_t *w_out, int32_t *h_out);

/* Interactive fullscreen rubber-band crop picker on Windows.
 * Blocks until user drags a rectangle (returning true and populating `anchor_out`) or presses Esc. */
bool rosie_win_pick_native_crop(HINSTANCE hinst,
                                const char *intent,
                                RosieVisualAnchor *anchor_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_CROP_H */
