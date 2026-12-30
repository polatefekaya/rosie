/* Universal XDG Desktop Portal RemoteDesktop Input Backend (GNOME, KDE Plasma 6, Hyprland, Sway).
 *
 * Uses official freedesktop `org.freedesktop.portal.RemoteDesktop` over GDBus with
 * `persist_mode = 2` and a saved `restore_token` (0600) — zero subprocess forks, zero root!
 */
#ifndef ROSIE_CU_INPUT_PORTAL_H
#define ROSIE_CU_INPUT_PORTAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

bool rosie_input_portal_available(void);
bool rosie_input_portal_ensure(void);

bool rosie_input_portal_move_abs(double x, double y);
bool rosie_input_portal_move_norm(uint16_t x_norm, uint16_t y_norm);
bool rosie_input_portal_button(int button, bool pressed);
bool rosie_input_portal_scroll(int32_t dx, int32_t dy);
bool rosie_input_portal_keysym(uint32_t keysym, bool pressed);
bool rosie_input_portal_type_utf8(const char *text);
bool rosie_input_portal_key_combo(const char *combo);
void rosie_input_portal_release_all(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CU_INPUT_PORTAL_H */
