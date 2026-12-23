/* Native Linux Wayland Virtual Input Backend (Block 6d — `RosieCuInputBackend`).
 *
 * Zero-root Unicode-safe typing via `wtype` + Hyprland/Wayland compositor pointer dispatch.
 */
#include "core/rosie_cu_exec.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool spawn_sync_quiet(const char *const *argv) {
    GError *err = NULL;
    gint status = 0;
    gboolean ok = g_spawn_sync(NULL, (char **)argv, NULL,
                               G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL |
                               G_SPAWN_STDERR_TO_DEV_NULL,
                               NULL, NULL, NULL, NULL, &status, &err);
    if (err) g_error_free(err);
    return ok == TRUE && status == 0;
}

static bool wl_click(int32_t x, int32_t y, int button, bool double_click) {
    (void)button; (void)double_click;
    char sx[24], sy[24];
    snprintf(sx, sizeof(sx), "%d", x);
    snprintf(sy, sizeof(sy), "%d", y);
    const char *move_argv[] = { "hyprctl", "dispatch", "movecursor", sx, sy, NULL };
    return spawn_sync_quiet(move_argv);
}

static bool wl_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    (void)dx; (void)dy;
    return wl_click(x, y, 0, false);
}

static bool wl_type_utf8(const char *text) {
    if (!text || !*text) return true;
    const char *argv[] = { "wtype", "--", text, NULL };
    return spawn_sync_quiet(argv);
}

static bool wl_key_combo(const char *combo) {
    if (!combo || !*combo) return false;
    if (g_ascii_strcasecmp(combo, "Return") == 0 || g_ascii_strcasecmp(combo, "Enter") == 0) {
        const char *argv[] = { "wtype", "-k", "Return", NULL };
        return spawn_sync_quiet(argv);
    }
    if (g_ascii_strcasecmp(combo, "Escape") == 0 || g_ascii_strcasecmp(combo, "Esc") == 0) {
        const char *argv[] = { "wtype", "-k", "Escape", NULL };
        return spawn_sync_quiet(argv);
    }
    const char *argv[] = { "wtype", "-k", combo, NULL };
    return spawn_sync_quiet(argv);
}

static void wl_release_all(void) {
    /* Release any stuck virtual modifiers cleanly on hardware Escape kill-switch */
    const char *argv[] = { "wtype", "-m", "ctrl", "-m", "alt", "-m", "shift", NULL };
    spawn_sync_quiet(argv);
}

static const RosieCuInputBackend k_wl_input_backend = {
    .name = "linux-wayland-virtual-input",
    .click = wl_click,
    .scroll = wl_scroll,
    .type_utf8 = wl_type_utf8,
    .key_combo = wl_key_combo,
    .release_all = wl_release_all,
};

const RosieCuInputBackend *rosie_cu_input_backend(void) {
    return &k_wl_input_backend;
}
