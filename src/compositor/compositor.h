/* Cross-compositor active window detection (Hyprland, Sway, Niri, generic fallback). */
#ifndef VOLLY_COMPOSITOR_H
#define VOLLY_COMPOSITOR_H

#include <stdbool.h>

typedef struct {
    char *app_class;   /* e.g. "kitty", "code", "discord" (heap owned) */
    char *title;       /* focused window title (heap owned) */
    const char *profile; /* static string: "code" | "terminal" | "chat" | "prose" */
} VoxWindowContext;

/* Query the active Wayland compositor for the focused window & classify its profile. */
void vox_compositor_query_active(VoxWindowContext *ctx);
void vox_compositor_clear(VoxWindowContext *ctx);

/* Enter or reset a compositor submap (Hyprland no-op on other compositors). */
void vox_compositor_set_submap(const char *submap);
void vox_compositor_reset_submap(void);

/* Return detected compositor name ("hyprland", "sway", "niri", or "wayland"). */
const char *vox_compositor_name(void);

#endif /* VOLLY_COMPOSITOR_H */
