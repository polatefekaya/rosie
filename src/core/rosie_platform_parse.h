/* Pure C17 Portable Platform Parsers & Cross-OS Key Combo Normalizer (`src/core/rosie_platform_parse.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO X11 / ZERO Win32 dependencies — 100% portable C17
 * compiled & tested on both Linux and Windows (and fuzzed under Clang libFuzzer + ASan/UBSan).
 *
 * Single Responsibility (SRP):
 *   1. Parse human/agent key combos (`"Ctrl+Shift+V"`, `"Super+1"`, `"Alt+Tab"`, `"Enter"`) once
 *      and map cleanly to X11 `xdotool`, Wayland `wtype`, or Windows `VK_*` virtual-key codes.
 *   2. Parse X11 EWMH inspection outputs (`xdotool getwindowgeometry --shell`, `xprop`, `wmctrl -lpGx`)
 *      deterministically without linking libX11, working across i3, bspwm, XFCE, MATE, Cinnamon,
 *      Openbox, Awesome, dwm, KDE-X11, and GNOME-X11.
 */
#ifndef ROSIE_CORE_PLATFORM_PARSE_H
#define ROSIE_CORE_PLATFORM_PARSE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool ctrl;
    bool alt;
    bool shift;
    bool super_key;
    char key[32];       /* Canonical key token (e.g. "Return", "Escape", "v", "F5") */
} RosiePlatformKeyCombo;

typedef struct {
    char    win_id[32];    /* Hex XID (e.g. "0x02400007") or decimal */
    int32_t workspace;     /* 0-based desktop/workspace index (-1 if sticky/unknown) */
    char    app_class[96]; /* WM_CLASS instance/class */
    char    title[192];    /* _NET_WM_NAME / WM_NAME */
    bool    has_rect;
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
    bool    fullscreen;    /* _NET_WM_STATE_FULLSCREEN */
} RosiePlatformWindowInfo;

/* Parse portable key combo string into normalized modifiers + canonical key token. */
bool rosie_platform_parse_key_combo(const char *combo, RosiePlatformKeyCombo *out);

/* Format normalized combo for X11 `xdotool key --clearmodifiers <out>`. */
bool rosie_platform_format_xdotool_combo(const RosiePlatformKeyCombo *kc, char *out, size_t out_cap);

/* Map canonical key token to Win32 Virtual-Key code (`VK_*`, e.g. 0x0D for Return, 'A'..'Z', etc.).
 * Returns 0 if unrecognized. */
uint16_t rosie_platform_key_to_vk(const char *key);

/* Parse `xdotool getwindowgeometry --shell` output into rect `(x, y, w, h)`. */
bool rosie_platform_parse_x11_geometry(const char *shell_out,
                                       int32_t *x_out, int32_t *y_out,
                                       int32_t *w_out, int32_t *h_out);

/* Parse `xprop -id <wid> WM_CLASS _NET_WM_NAME WM_NAME _NET_WM_STATE` output. */
bool rosie_platform_parse_x11_xprop(const char *xprop_out, RosiePlatformWindowInfo *io);

/* Parse `wmctrl -lpGx` multi-line window list into `out[max_out]`; returns number of windows parsed. */
uint32_t rosie_platform_parse_wmctrl_list(const char *wmctrl_out,
                                          RosiePlatformWindowInfo *out,
                                          uint32_t max_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PLATFORM_PARSE_H */
