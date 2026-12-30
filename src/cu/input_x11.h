/* Universal X11 XTest Input Backend via dynamic `dlopen` (zero link dep, zero subprocesses!).
 *
 * Works natively across XFCE, i3, Cinnamon, MATE, Openbox, KDE X11, and GNOME X11 using
 * `libX11.so.6` + `libXtst.so.6` directly in-process (<0.2 ms per mouse/key event).
 */
#ifndef ROSIE_CU_INPUT_X11_H
#define ROSIE_CU_INPUT_X11_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool rosie_input_x11_available(void);
bool rosie_input_x11_move(int32_t x, int32_t y);
bool rosie_input_x11_move_norm(uint16_t x_norm, uint16_t y_norm);
bool rosie_input_x11_button(int32_t x, int32_t y, int button, bool pressed);
bool rosie_input_x11_click(int32_t x, int32_t y, int button, bool dbl);
bool rosie_input_x11_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy);
bool rosie_input_x11_key_combo(const char *combo);
bool rosie_input_x11_type_utf8(const char *text);
void rosie_input_x11_release_all(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_INPUT_X11_H */
