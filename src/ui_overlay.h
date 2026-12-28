/* Cross-Display-Server GTK4 Overlay Helper (`src/ui_overlay.{h,c}`).
 *
 * Single Responsibility (SRP):
 *   Guards all `gtk4-layer-shell` calls behind runtime `gtk_layer_is_supported()` so Rosie's
 *   HUDs, pickers, and popups run cleanly across BOTH:
 *     - Wayland `wlr-layer-shell` compositors (Hyprland, Sway, Niri, KDE Plasma, Labwc, River)
 *     - Linux X11 & GNOME Wayland (clean undecorated transparent GTK4 floating window fallback,
 *       ZERO crashes and ZERO GTK critical warnings!)
 */
#ifndef ROSIE_UI_OVERLAY_H
#define ROSIE_UI_OVERLAY_H

#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <stdbool.h>

bool rosie_overlay_layer_shell_supported(void);
void rosie_overlay_init(GtkWindow *win, const char *ns, bool exclusive_kbd);
void rosie_overlay_set_keyboard_exclusive(GtkWindow *win, bool exclusive);
void rosie_overlay_set_keyboard_on_demand(GtkWindow *win);
void rosie_overlay_set_anchor(GtkWindow *win, GtkLayerShellEdge edge, bool anchored);
void rosie_overlay_set_margin(GtkWindow *win, GtkLayerShellEdge edge, int margin);

#endif /* ROSIE_UI_OVERLAY_H */
