/* Universal X11 MIT-SHM Screen Capture Backend via dynamic `dlopen` (zero compile-time X11 dep).
 *
 * Works across XFCE, i3, Cinnamon, MATE, Openbox, KDE X11, and GNOME X11 without requiring
 * `libx11-dev` on Wayland-only distros. Reuses one shared-memory image across frames!
 */
#ifndef ROSIE_CU_CAPTURE_X11_H
#define ROSIE_CU_CAPTURE_X11_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieX11Capture RosieX11Capture;

bool rosie_x11_capture_available(void);
RosieX11Capture *rosie_x11_capture_create(void);

bool rosie_x11_capture_grab(RosieX11Capture *c,
                            uint8_t        **rgba_out,
                            int32_t         *w_out,
                            int32_t         *h_out,
                            int32_t         *stride_out,
                            bool            *has_cursor_out,
                            int32_t         *cursor_x_out,
                            int32_t         *cursor_y_out);

void rosie_x11_capture_destroy(RosieX11Capture *c);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_CAPTURE_X11_H */
