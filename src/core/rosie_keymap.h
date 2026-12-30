/* Pure C17 Universal KeySym / UTF-8 / Button Keymap (`src/core/rosie_keymap.{h,c}`).
 *
 * Zero OS / X11 / Wayland headers — shared across XDG RemoteDesktop Portal, X11 XTest,
 * Wayland, and unit tests. Maps key names ("Return", "BackSpace", "Escape", "Ctrl+Shift+V",
 * "F12", "Up", ...) and arbitrary UTF-8 codepoints (including Turkish & Unicode via standard
 * X11 KeySym `0x01000000 | codepoint`) to canonical X11 KeySyms and Linux evdev button codes.
 */
#ifndef ROSIE_CORE_KEYMAP_H
#define ROSIE_CORE_KEYMAP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Canonical X11 Modifier KeySyms (matches X11/keysymdef.h & XDG RemoteDesktop Portal). */
#define ROSIE_KEYSYM_SHIFT_L   0xFFE1u
#define ROSIE_KEYSYM_CONTROL_L 0xFFE3u
#define ROSIE_KEYSYM_ALT_L     0xFFE9u
#define ROSIE_KEYSYM_SUPER_L   0xFFEBu

/* Linux evdev mouse button codes (matches linux/input-event-codes.h & XDG Portal). */
#define ROSIE_EVDEV_BTN_LEFT   0x110u
#define ROSIE_EVDEV_BTN_RIGHT  0x111u
#define ROSIE_EVDEV_BTN_MIDDLE 0x112u

/* Convert a canonical key name ("Return", "BackSpace", "Tab", "Escape", "F1".."F12", "a".."z",
 * "space", "Left", "Right", "Up", "Down", "Delete", "Home", "End", "Page_Up", "Page_Down", ...)
 * to an X11 KeySym. Returns 0 if unrecognized. */
uint32_t rosie_keymap_name_to_keysym(const char *name);

/* Convert a single Unicode codepoint to an X11 KeySym (ASCII 0x20..0x7E -> direct,
 * '\n' -> Return, '\t' -> Tab, non-ASCII Unicode -> 0x01000000 | cp). Returns 0 on invalid cp. */
uint32_t rosie_keymap_codepoint_to_keysym(uint32_t cp);

/* Decode next UTF-8 codepoint from `*p_io`, advancing `*p_io`. Returns 0 at NUL terminator. */
uint32_t rosie_keymap_next_utf8(const char **p_io);

/* Map Rosie logical mouse button (1=left, 2=middle, 3=right) to Linux evdev BTN_* code. */
uint32_t rosie_keymap_button_to_evdev(int button);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_KEYMAP_H */
