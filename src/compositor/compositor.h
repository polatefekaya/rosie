/* Cross-compositor active window detection (Hyprland, Sway, Niri, generic fallback). */
#ifndef ROSIE_COMPOSITOR_H
#define ROSIE_COMPOSITOR_H

#include "config.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char       *app_class;  /* e.g. "kitty", "code", "discord" (heap owned) */
    char       *title;      /* focused window title (heap owned) */
    const char *profile;    /* static string: "code" | "terminal" | "chat" | "prose" */
    bool        has_rect;   /* true when compositor reported focused window geometry */
    int32_t     x;
    int32_t     y;
    int32_t     w;
    int32_t     h;
    bool        fullscreen; /* true when focused window is fullscreen (Game-Guard) */
} VoxWindowContext;

/* Query the active Wayland compositor for the focused window & classify its profile. */
void vox_compositor_query_active(VoxWindowContext *ctx);
void vox_compositor_clear(VoxWindowContext *ctx);

/* Enter or reset a compositor submap (Hyprland no-op on other compositors). */
void vox_compositor_set_submap(const char *submap);
void vox_compositor_reset_submap(void);

/* Dynamically bind/unbind `,Escape -> rosie pause cancel` while Chat HUD is visible on screen
 * (supports Hyprlua `hyprctl eval` + standard Hyprland `hyprctl keyword`; returns true when
 * global compositor ESC binding is live, false when HUD should handle ESC via keyboard mode). */
bool vox_compositor_set_chat_esc_bind(bool active);

/* Return detected compositor/session name ("hyprland", "sway", "niri", "x11", or "wayland"). */
const char *vox_compositor_name(void);

/* True when running inside an X11 session (DISPLAY set without WAYLAND_DISPLAY). */
bool vox_compositor_is_x11(void);

/* Return active global shortcut backend ("hyprland-lua", "hyprland-conf", "sway", "niri", "xdg-portal", "none"). */
const char *vox_compositor_shortcuts_backend(void);

/* Live-sync `[shortcuts]` from cfg to the active desktop shortcut backend. */
void vox_compositor_sync_shortcuts(const VoxConfig *cfg);

/* Start/stop persistent shortcut listener (used by XDG Desktop Portal GlobalShortcuts on GNOME/KDE/COSMIC). */
void vox_compositor_shortcuts_daemon_start(const VoxConfig *cfg);
void vox_compositor_shortcuts_daemon_stop(void);

#endif /* ROSIE_COMPOSITOR_H */
