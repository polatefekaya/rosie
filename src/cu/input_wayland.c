/* Native Linux Wayland Virtual Input Backend (Block 6d — `RosieCuInputBackend`).
 *
 * 100% zero-root real desktop input across Hyprland, Sway, Niri, River, and Labwc:
 *   - Pointer : Native `zwlr_virtual_pointer_v1` (absolute motion, L/M/R click, double-click,
 *               smooth wheel scroll) with Hyprland `movecursor` precision sync on multi-monitor.
 *   - Keyboard: Full UTF-8 typing and arbitrary modifier combos (`Ctrl+Shift+V`, `Alt+Tab`,
 *               `Super+1`, `Return`, `Escape`, etc.) via `wtype`.
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_exec.h"
#include "core/rosie_base.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <glib.h>
#include <linux/input-event-codes.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

typedef struct {
    struct wl_display                      *dpy;
    struct wl_registry                     *reg;
    struct wl_seat                         *seat;
    struct zwlr_virtual_pointer_manager_v1 *mgr;
    struct zwlr_virtual_pointer_v1         *vp;
    int32_t                                 extent_w;
    int32_t                                 extent_h;
    bool                                    init_tried;
} WlVirtualPointer;

static pthread_mutex_t  g_vp_mu = PTHREAD_MUTEX_INITIALIZER;
static WlVirtualPointer g_vp = { .extent_w = 2560, .extent_h = 1440 };

static uint32_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u);
}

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

static void vp_output_mode(void *data, struct wl_output *out, uint32_t flags,
                           int32_t width, int32_t height, int32_t refresh) {
    (void)out; (void)refresh;
    WlVirtualPointer *vp = (WlVirtualPointer *)data;
    if ((flags & WL_OUTPUT_MODE_CURRENT) && width > 0 && height > 0) {
        if (width > vp->extent_w) vp->extent_w = width;
        if (height > vp->extent_h) vp->extent_h = height;
    }
}
static void vp_output_geom(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t pw, int32_t ph,
                           int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)sub; (void)mk; (void)md; (void)tr;
}
static void vp_output_done(void *d, struct wl_output *o) { (void)d; (void)o; }
static void vp_output_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void vp_output_name(void *d, struct wl_output *o, const char *n) { (void)d; (void)o; (void)n; }
static void vp_output_desc(void *d, struct wl_output *o, const char *s) { (void)d; (void)o; (void)s; }

static const struct wl_output_listener k_vp_output_listener = {
    .geometry    = vp_output_geom,
    .mode        = vp_output_mode,
    .done        = vp_output_done,
    .scale       = vp_output_scale,
    .name        = vp_output_name,
    .description = vp_output_desc,
};

static void vp_reg_global(void *data, struct wl_registry *reg, uint32_t name,
                          const char *iface, uint32_t version) {
    WlVirtualPointer *vp = (WlVirtualPointer *)data;
    if (strcmp(iface, zwlr_virtual_pointer_manager_v1_interface.name) == 0 && !vp->mgr) {
        uint32_t v = version < 2u ? version : 2u;
        vp->mgr = (struct zwlr_virtual_pointer_manager_v1 *)wl_registry_bind(
            reg, name, &zwlr_virtual_pointer_manager_v1_interface, v
        );
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !vp->seat) {
        vp->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, 1u);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        uint32_t v = version < 4u ? version : 4u;
        struct wl_output *out = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
        if (out) wl_output_add_listener(out, &k_vp_output_listener, vp);
    }
}

static void vp_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener k_vp_reg_listener = {
    .global        = vp_reg_global,
    .global_remove = vp_reg_remove,
};

static bool vp_ensure_locked(void) {
    if (g_vp.vp) return true;
    if (g_vp.init_tried) return false;
    g_vp.init_tried = true;

    g_vp.dpy = wl_display_connect(NULL);
    if (!g_vp.dpy) return false;
    g_vp.reg = wl_display_get_registry(g_vp.dpy);
    if (!g_vp.reg) {
        wl_display_disconnect(g_vp.dpy);
        g_vp.dpy = NULL;
        return false;
    }
    wl_registry_add_listener(g_vp.reg, &k_vp_reg_listener, &g_vp);
    wl_display_roundtrip(g_vp.dpy);
    wl_display_roundtrip(g_vp.dpy);

    if (!g_vp.mgr) {
        wl_registry_destroy(g_vp.reg);
        wl_display_disconnect(g_vp.dpy);
        g_vp.reg = NULL;
        g_vp.dpy = NULL;
        return false;
    }
    g_vp.vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(g_vp.mgr, g_vp.seat);
    wl_display_roundtrip(g_vp.dpy);
    return g_vp.vp != NULL;
}

static void vp_move_cursor_locked(int32_t x, int32_t y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;

    /* Prefer native zero-root `zwlr_virtual_pointer_v1_motion_absolute` (works across Hyprland 0.57
     * HyprLua, Sway, Niri, River, Labwc without HyprLua syntax issues!); fallback to `hyprctl`. */
    if (g_vp.vp) {
        uint32_t ew = (uint32_t)(g_vp.extent_w > 0 ? g_vp.extent_w : 1920);
        uint32_t eh = (uint32_t)(g_vp.extent_h > 0 ? g_vp.extent_h : 1080);
        uint32_t ux = (uint32_t)x < ew ? (uint32_t)x : (ew - 1u);
        uint32_t uy = (uint32_t)y < eh ? (uint32_t)y : (eh - 1u);
        zwlr_virtual_pointer_v1_motion_absolute(g_vp.vp, now_ms(), ux, uy, ew, eh);
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
        return;
    }
    if (getenv("HYPRLAND_INSTANCE_SIGNATURE") != NULL) {
        char sx[24], sy[24];
        snprintf(sx, sizeof(sx), "%d", x);
        snprintf(sy, sizeof(sy), "%d", y);
        const char *move_argv[] = { "hyprctl", "dispatch", "movecursor", sx, sy, NULL };
        (void)spawn_sync_quiet(move_argv);
    }
}

static bool wl_click(int32_t x, int32_t y, int button, bool double_click) {
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    vp_move_cursor_locked(x, y);

    /* button == 0 means hover-only (used by Toolbelt's `hover_probe`!) */
    if (button == 0) {
        pthread_mutex_unlock(&g_vp_mu);
        return true;
    }

    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        return false;
    }

    uint32_t code = BTN_LEFT;
    if (button == 2) code = BTN_MIDDLE;
    else if (button == 3) code = BTN_RIGHT;

    rosie_sleep_ms(12);
    int clicks = double_click ? 2 : 1;
    for (int i = 0; i < clicks; i++) {
        uint32_t t = now_ms();
        zwlr_virtual_pointer_v1_button(g_vp.vp, t, code, WL_POINTER_BUTTON_STATE_PRESSED);
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
        rosie_sleep_ms(18);
        zwlr_virtual_pointer_v1_button(g_vp.vp, now_ms(), code, WL_POINTER_BUTTON_STATE_RELEASED);
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
        if (i + 1 < clicks) rosie_sleep_ms(45);
    }
    pthread_mutex_unlock(&g_vp_mu);
    return true;
}

static bool wl_drag_ex(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                       int button, const char *modifier, uint32_t duration_ms) {
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        return false;
    }

    uint32_t btn_code = BTN_LEFT;
    if (button == 2) btn_code = BTN_MIDDLE;
    else if (button == 3) btn_code = BTN_RIGHT;

    const char *wmod = NULL;
    if (modifier && *modifier) {
        if (g_ascii_strcasecmp(modifier, "shift") == 0) wmod = "shift";
        else if (g_ascii_strcasecmp(modifier, "ctrl") == 0 || g_ascii_strcasecmp(modifier, "control") == 0) wmod = "ctrl";
        else if (g_ascii_strcasecmp(modifier, "alt") == 0) wmod = "alt";
    }

    vp_move_cursor_locked(x1, y1);
    rosie_sleep_ms(18);
    if (wmod) {
        const char *down_argv[] = { "wtype", "-M", wmod, NULL };
        (void)spawn_sync_quiet(down_argv);
        rosie_sleep_ms(14);
    }
    zwlr_virtual_pointer_v1_button(g_vp.vp, now_ms(), btn_code, WL_POINTER_BUTTON_STATE_PRESSED);
    zwlr_virtual_pointer_v1_frame(g_vp.vp);
    wl_display_flush(g_vp.dpy);
    rosie_sleep_ms(24);

    if (duration_ms < 80u) duration_ms = 240u;
    if (duration_ms > 2000u) duration_ms = 2000u;
    const int steps = 16;
    uint32_t step_ms = duration_ms / (uint32_t)steps;
    if (step_ms < 6u) step_ms = 6u;

    for (int i = 1; i <= steps; i++) {
        double t = (double)i / (double)steps;
        int32_t cx = x1 + (int32_t)((double)(x2 - x1) * t + 0.5);
        int32_t cy = y1 + (int32_t)((double)(y2 - y1) * t + 0.5);
        vp_move_cursor_locked(cx, cy);
        rosie_sleep_ms(step_ms);
    }

    rosie_sleep_ms(18);
    zwlr_virtual_pointer_v1_button(g_vp.vp, now_ms(), btn_code, WL_POINTER_BUTTON_STATE_RELEASED);
    zwlr_virtual_pointer_v1_frame(g_vp.vp);
    wl_display_flush(g_vp.dpy);
    if (wmod) {
        rosie_sleep_ms(10);
        const char *up_argv[] = { "wtype", "-m", wmod, NULL };
        (void)spawn_sync_quiet(up_argv);
    }
    pthread_mutex_unlock(&g_vp_mu);
    return true;
}

static bool wl_drag(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t duration_ms) {
    return wl_drag_ex(x1, y1, x2, y2, 1, NULL, duration_ms);
}

static bool wl_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    vp_move_cursor_locked(x, y);
    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        return false;
    }

    rosie_sleep_ms(10);
    zwlr_virtual_pointer_v1_axis_source(g_vp.vp, WL_POINTER_AXIS_SOURCE_WHEEL);
    if (dy != 0) {
        /* Positive dy = scroll down, negative dy = scroll up (15.0 surface px per wheel step) */
        int steps = dy > 0 ? dy : -dy;
        if (steps > 12) steps = 12;
        int dir = dy > 0 ? 1 : -1;
        for (int i = 0; i < steps; i++) {
            zwlr_virtual_pointer_v1_axis_discrete(
                g_vp.vp, now_ms(), WL_POINTER_AXIS_VERTICAL_SCROLL,
                wl_fixed_from_double((double)dir * 15.0), dir
            );
            zwlr_virtual_pointer_v1_frame(g_vp.vp);
            wl_display_flush(g_vp.dpy);
            rosie_sleep_ms(14);
        }
    }
    if (dx != 0) {
        int dir = dx > 0 ? 1 : -1;
        zwlr_virtual_pointer_v1_axis_discrete(
            g_vp.vp, now_ms(), WL_POINTER_AXIS_HORIZONTAL_SCROLL,
            wl_fixed_from_double((double)dir * 15.0), dir
        );
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
    }
    pthread_mutex_unlock(&g_vp_mu);
    return true;
}

static bool wl_type_utf8(const char *text) {
    if (!text || !*text) return true;
    const char *argv[] = { "wtype", "--", text, NULL };
    return spawn_sync_quiet(argv);
}

static const char *map_wtype_mod(const char *tok) {
    if (g_ascii_strcasecmp(tok, "ctrl") == 0 || g_ascii_strcasecmp(tok, "control") == 0) return "ctrl";
    if (g_ascii_strcasecmp(tok, "alt") == 0)   return "alt";
    if (g_ascii_strcasecmp(tok, "shift") == 0) return "shift";
    if (g_ascii_strcasecmp(tok, "super") == 0 || g_ascii_strcasecmp(tok, "meta") == 0 ||
        g_ascii_strcasecmp(tok, "win") == 0 || g_ascii_strcasecmp(tok, "logo") == 0) return "logo";
    return NULL;
}

static const char *map_wtype_key(const char *tok) {
    if (g_ascii_strcasecmp(tok, "enter") == 0 || g_ascii_strcasecmp(tok, "return") == 0) return "Return";
    if (g_ascii_strcasecmp(tok, "esc") == 0 || g_ascii_strcasecmp(tok, "escape") == 0)   return "Escape";
    if (g_ascii_strcasecmp(tok, "tab") == 0)       return "Tab";
    if (g_ascii_strcasecmp(tok, "space") == 0)     return "space";
    if (g_ascii_strcasecmp(tok, "backspace") == 0) return "BackSpace";
    if (g_ascii_strcasecmp(tok, "delete") == 0 || g_ascii_strcasecmp(tok, "del") == 0) return "Delete";
    if (g_ascii_strcasecmp(tok, "up") == 0)        return "Up";
    if (g_ascii_strcasecmp(tok, "down") == 0)      return "Down";
    if (g_ascii_strcasecmp(tok, "left") == 0)      return "Left";
    if (g_ascii_strcasecmp(tok, "right") == 0)     return "Right";
    if (g_ascii_strcasecmp(tok, "home") == 0)      return "Home";
    if (g_ascii_strcasecmp(tok, "end") == 0)       return "End";
    if (g_ascii_strcasecmp(tok, "pageup") == 0 || g_ascii_strcasecmp(tok, "pgup") == 0)   return "Prior";
    if (g_ascii_strcasecmp(tok, "pagedown") == 0 || g_ascii_strcasecmp(tok, "pgdn") == 0) return "Next";
    return tok;
}

static bool wl_key_combo(const char *combo) {
    if (!combo || !*combo) return false;

    /* Split combos like "Ctrl+Shift+T", "Alt+Tab", "Return", "Super+1" into wtype args. */
    char buf[128];
    rosie_strlcpy(buf, combo, sizeof(buf));
    const char *mods[6];
    int n_mods = 0;
    const char *key = NULL;

    char *saveptr = NULL;
    for (char *tok = strtok_r(buf, "+ ", &saveptr); tok; tok = strtok_r(NULL, "+ ", &saveptr)) {
        const char *m = map_wtype_mod(tok);
        if (m && n_mods < 6) {
            mods[n_mods++] = m;
        } else {
            key = map_wtype_key(tok);
        }
    }
    if (!key && n_mods == 0) return false;

    const char *argv[32];
    int argc = 0;
    argv[argc++] = "wtype";
    for (int i = 0; i < n_mods; i++) {
        argv[argc++] = "-M";
        argv[argc++] = mods[i];
    }
    if (key) {
        argv[argc++] = "-k";
        argv[argc++] = key;
    }
    for (int i = n_mods - 1; i >= 0; i--) {
        argv[argc++] = "-m";
        argv[argc++] = mods[i];
    }
    argv[argc] = NULL;
    return spawn_sync_quiet(argv);
}

static void wl_release_all(void) {
    const char *argv[] = { "wtype", "-m", "ctrl", "-m", "alt", "-m", "shift", "-m", "logo", NULL };
    spawn_sync_quiet(argv);
}

static const RosieCuInputBackend k_wl_input_backend = {
    .name        = "linux-wayland-virtual-pointer-input",
    .click       = wl_click,
    .drag        = wl_drag,
    .drag_ex     = wl_drag_ex,
    .scroll      = wl_scroll,
    .type_utf8   = wl_type_utf8,
    .key_combo   = wl_key_combo,
    .release_all = wl_release_all,
};

const RosieCuInputBackend *rosie_cu_input_backend(void) {
    return &k_wl_input_backend;
}
