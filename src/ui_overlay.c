/* Cross-Display-Server GTK4 Overlay Helper Implementation. */
#include "ui_overlay.h"

bool rosie_overlay_layer_shell_supported(void) {
    static int cached = -1;
    if (cached < 0) {
        cached = gtk_layer_is_supported() ? 1 : 0;
    }
    return cached == 1;
}

void rosie_overlay_init(GtkWindow *win, const char *ns, bool exclusive_kbd) {
    if (!win) return;
    if (rosie_overlay_layer_shell_supported()) {
        gtk_layer_init_for_window(win);
        if (ns && *ns) gtk_layer_set_namespace(win, ns);
        gtk_layer_set_layer(win, GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_keyboard_mode(
            win, exclusive_kbd ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
                               : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_layer_set_exclusive_zone(win, -1);
    } else {
        /* X11 / GNOME Wayland clean floating fallback (no wlr-layer-shell protocol!) */
        gtk_window_set_decorated(win, FALSE);
        gtk_window_set_resizable(win, FALSE);
        gtk_widget_set_focusable(GTK_WIDGET(win), exclusive_kbd ? TRUE : FALSE);
    }
}

void rosie_overlay_set_keyboard_exclusive(GtkWindow *win, bool exclusive) {
    if (!win) return;
    if (rosie_overlay_layer_shell_supported()) {
        gtk_layer_set_keyboard_mode(
            win, exclusive ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
                           : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    } else {
        gtk_widget_set_focusable(GTK_WIDGET(win), exclusive ? TRUE : FALSE);
    }
}

void rosie_overlay_set_keyboard_on_demand(GtkWindow *win) {
    if (!win) return;
    if (rosie_overlay_layer_shell_supported()) {
        gtk_layer_set_keyboard_mode(win, GTK_LAYER_SHELL_KEYBOARD_MODE_ON_DEMAND);
    }
    gtk_widget_set_focusable(GTK_WIDGET(win), TRUE);
}

void rosie_overlay_set_anchor(GtkWindow *win, GtkLayerShellEdge edge, bool anchored) {
    if (!win || !rosie_overlay_layer_shell_supported()) return;
    gtk_layer_set_anchor(win, edge, anchored ? TRUE : FALSE);
}

void rosie_overlay_set_margin(GtkWindow *win, GtkLayerShellEdge edge, int margin) {
    if (!win || !rosie_overlay_layer_shell_supported()) return;
    gtk_layer_set_margin(win, edge, margin);
}
