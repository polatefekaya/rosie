/* Native Linux Wayland Virtual Input Backend (Block 6d — `RosieCuInputBackend`).
 *
 * 100% zero-root real desktop input across Hyprland, Sway, Niri, River, and Labwc:
 *   - Pointer : Native `zwlr_virtual_pointer_v1` (absolute motion, L/M/R click, double-click,
 *               smooth wheel scroll) with Hyprland `movecursor` precision sync on multi-monitor.
 *   - Keyboard: Full UTF-8 typing and arbitrary modifier combos (`Ctrl+Shift+V`, `Alt+Tab`,
 *               `Super+1`, `Return`, `Escape`, etc.) via `wtype`.
 */
#define _POSIX_C_SOURCE 200809L
#include "compositor/compositor.h"
#include "core/rosie_cu_exec.h"
#include "core/rosie_base.h"
#include "core/rosie_platform_parse.h"
#include "cu/input_portal.h"
#include "cu/input_x11.h"
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

#include <glib.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wayland-client.h>

#define VP_MAX_OUTPUTS 16

typedef struct {
    uint32_t          reg_name;
    struct wl_output *handle;
    char              name[64];
    int32_t           x;
    int32_t           y;
    int32_t           w;
    int32_t           h;
    bool              active;
} VpOutput;

typedef struct {
    struct wl_display                      *dpy;
    struct wl_registry                     *reg;
    struct wl_seat                         *seat;
    struct zwlr_virtual_pointer_manager_v1 *mgr;
    uint32_t                                mgr_version;
    struct zwlr_virtual_pointer_v1         *vp;
    VpOutput                                outputs[VP_MAX_OUTPUTS];
    size_t                                  n_outputs;
    char                                    target_output[64];
    uint32_t                                bound_output_reg;
    int32_t                                 extent_min_x;
    int32_t                                 extent_min_y;
    int32_t                                 extent_w;
    int32_t                                 extent_h;
    uint32_t                                held_btn_mask;
    bool                                    init_tried;
    bool                                    outputs_dirty;
} WlVirtualPointer;

static pthread_mutex_t  g_vp_mu = PTHREAD_MUTEX_INITIALIZER;
static WlVirtualPointer g_vp = { .extent_w = 0, .extent_h = 0 };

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

static void vp_recompute_extent_locked(WlVirtualPointer *vp) {
    bool any = false;
    int32_t min_x = 0, min_y = 0, max_r = 0, max_b = 0;
    for (size_t i = 0; i < vp->n_outputs; i++) {
        if (!vp->outputs[i].active || vp->outputs[i].w <= 0 || vp->outputs[i].h <= 0) continue;
        int32_t l = vp->outputs[i].x;
        int32_t t = vp->outputs[i].y;
        int32_t r = l + vp->outputs[i].w;
        int32_t b = t + vp->outputs[i].h;
        if (!any) {
            min_x = l; min_y = t; max_r = r; max_b = b;
            any = true;
        } else {
            if (l < min_x) min_x = l;
            if (t < min_y) min_y = t;
            if (r > max_r) max_r = r;
            if (b > max_b) max_b = b;
        }
    }
    vp->extent_min_x = any ? min_x : 0;
    vp->extent_min_y = any ? min_y : 0;
    vp->extent_w     = any ? (max_r - min_x) : 0;
    vp->extent_h     = any ? (max_b - min_y) : 0;
}

static const VpOutput *vp_find_target_output_locked(const WlVirtualPointer *vp) {
    if (!vp || !vp->target_output[0]) return NULL;
    for (size_t i = 0; i < vp->n_outputs; i++) {
        if (vp->outputs[i].active && vp->outputs[i].handle &&
            strcmp(vp->outputs[i].name, vp->target_output) == 0) {
            return &vp->outputs[i];
        }
    }
    return NULL;
}

static void vp_output_mode(void *data, struct wl_output *out, uint32_t flags,
                           int32_t width, int32_t height, int32_t refresh) {
    (void)out; (void)refresh;
    VpOutput *o = (VpOutput *)data;
    if (o && (flags & WL_OUTPUT_MODE_CURRENT) && width > 0 && height > 0) {
        o->w = width;
        o->h = height;
        g_vp.outputs_dirty = true;
    }
}
static void vp_output_geom(void *d, struct wl_output *out, int32_t x, int32_t y, int32_t pw, int32_t ph,
                           int32_t sub, const char *mk, const char *md, int32_t tr) {
    (void)out; (void)pw; (void)ph; (void)sub; (void)mk; (void)md; (void)tr;
    VpOutput *o = (VpOutput *)d;
    if (o) {
        /* Preserve signed layout coordinates (e.g. x = -1920 for 2nd monitor on the left!). */
        o->x = x;
        o->y = y;
        g_vp.outputs_dirty = true;
    }
}
static void vp_output_done(void *d, struct wl_output *o) { (void)d; (void)o; g_vp.outputs_dirty = true; }
static void vp_output_scale(void *d, struct wl_output *o, int32_t f) { (void)d; (void)o; (void)f; }
static void vp_output_name(void *d, struct wl_output *out, const char *n) {
    (void)out;
    VpOutput *o = (VpOutput *)d;
    if (o && n) {
        rosie_strlcpy(o->name, n, sizeof(o->name));
        g_vp.outputs_dirty = true;
    }
}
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
        vp->mgr_version = v;
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !vp->seat) {
        vp->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, 1u);
    } else if (strcmp(iface, wl_output_interface.name) == 0) {
        VpOutput *slot = NULL;
        for (size_t i = 0; i < vp->n_outputs; i++) {
            if (!vp->outputs[i].active) { slot = &vp->outputs[i]; break; }
        }
        if (!slot && vp->n_outputs < VP_MAX_OUTPUTS) slot = &vp->outputs[vp->n_outputs++];
        if (slot) {
            memset(slot, 0, sizeof(*slot));
            uint32_t v = version < 4u ? version : 4u;
            slot->reg_name = name;
            slot->handle   = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
            slot->active   = (slot->handle != NULL);
            if (slot->handle) wl_output_add_listener(slot->handle, &k_vp_output_listener, slot);
            vp->outputs_dirty = true;
        }
    }
}

static void vp_reg_remove(void *data, struct wl_registry *reg, uint32_t name) {
    WlVirtualPointer *vp = (WlVirtualPointer *)data;
    (void)reg;
    if (!vp) return;
    for (size_t i = 0; i < vp->n_outputs; i++) {
        if (vp->outputs[i].active && vp->outputs[i].reg_name == name) {
            if (vp->outputs[i].handle) wl_output_destroy(vp->outputs[i].handle);
            vp->outputs[i].handle = NULL;
            vp->outputs[i].active = false;
            if (vp->bound_output_reg == name) vp->bound_output_reg = 0u;
            vp->outputs_dirty = true;
            break;
        }
    }
}

static const struct wl_registry_listener k_vp_reg_listener = {
    .global        = vp_reg_global,
    .global_remove = vp_reg_remove,
};

static void vp_rebind_pointer_locked(void) {
    if (!g_vp.mgr) return;
    const VpOutput *target = vp_find_target_output_locked(&g_vp);
    uint32_t want_reg = target ? target->reg_name : 0u;
    if (g_vp.vp && g_vp.bound_output_reg == want_reg) return;

    if (g_vp.vp) {
        zwlr_virtual_pointer_v1_destroy(g_vp.vp);
        g_vp.vp = NULL;
    }
    if (target && target->handle && g_vp.mgr_version >= 2u) {
        g_vp.vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(
            g_vp.mgr, g_vp.seat, target->handle);
        g_vp.bound_output_reg = target->reg_name;
    } else {
        g_vp.vp = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(g_vp.mgr, g_vp.seat);
        g_vp.bound_output_reg = 0u;
    }
    wl_display_flush(g_vp.dpy);
}

static void vp_drain_events_locked(void) {
    if (!g_vp.dpy) return;
    while (wl_display_prepare_read(g_vp.dpy) != 0) {
        if (wl_display_dispatch_pending(g_vp.dpy) < 0) return;
    }
    wl_display_flush(g_vp.dpy);
    struct pollfd pfd = { .fd = wl_display_get_fd(g_vp.dpy), .events = POLLIN };
    if (poll(&pfd, 1, 0) > 0 && (pfd.revents & POLLIN)) {
        wl_display_read_events(g_vp.dpy);
        wl_display_dispatch_pending(g_vp.dpy);
    } else {
        wl_display_cancel_read(g_vp.dpy);
    }
    if (g_vp.outputs_dirty) {
        g_vp.outputs_dirty = false;
        vp_recompute_extent_locked(&g_vp);
        vp_rebind_pointer_locked();
    }
}

static bool vp_ensure_locked(void) {
    if (g_vp.vp) {
        vp_drain_events_locked();
        return g_vp.vp != NULL;
    }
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
    vp_recompute_extent_locked(&g_vp);
    g_vp.outputs_dirty = false;

    if (!g_vp.mgr) {
        wl_registry_destroy(g_vp.reg);
        wl_display_disconnect(g_vp.dpy);
        g_vp.reg = NULL;
        g_vp.dpy = NULL;
        return false;
    }
    vp_rebind_pointer_locked();
    wl_display_roundtrip(g_vp.dpy);
    return g_vp.vp != NULL;
}

static void vp_move_cursor_locked(int32_t x, int32_t y) {
    /* Prefer native zero-root `zwlr_virtual_pointer_v1_motion_absolute` (works across Hyprland,
     * Sway, Niri, River, Labwc). Preserve signed multi-monitor coordinates so 2nd-monitor Left
     * (`x < 0`) AND Right (`x >= phys_w`) both map 1:1 into output-local coords! */
    if (g_vp.vp) {
        const VpOutput *target = (g_vp.bound_output_reg != 0u) ? vp_find_target_output_locked(&g_vp) : NULL;
        uint32_t ew, eh, ux, uy;
        if (target && target->w > 0 && target->h > 0) {
            int32_t lx = x - target->x;
            int32_t ly = y - target->y;
            /* Resilience guard: if compositor reported wl_output.geometry(0,0) on one side while
             * sending output-local [0..w) coords, avoid clamping everything to 0 or w-1! */
            if (target->x != 0 && (lx < 0 || lx >= target->w) && x >= 0 && x < target->w) {
                lx = x;
            }
            if (target->y != 0 && (ly < 0 || ly >= target->h) && y >= 0 && y < target->h) {
                ly = y;
            }
            if (lx < 0) lx = 0;
            if (ly < 0) ly = 0;
            ew = (uint32_t)target->w;
            eh = (uint32_t)target->h;
            ux = (uint32_t)lx < ew ? (uint32_t)lx : (ew - 1u);
            uy = (uint32_t)ly < eh ? (uint32_t)ly : (eh - 1u);
        } else {
            int32_t rx = x - g_vp.extent_min_x;
            int32_t ry = y - g_vp.extent_min_y;
            if (rx < 0) rx = 0;
            if (ry < 0) ry = 0;
            ew = (uint32_t)(g_vp.extent_w > 0 ? g_vp.extent_w : 1920);
            eh = (uint32_t)(g_vp.extent_h > 0 ? g_vp.extent_h : 1080);
            ux = (uint32_t)rx < ew ? (uint32_t)rx : (ew - 1u);
            uy = (uint32_t)ry < eh ? (uint32_t)ry : (eh - 1u);
        }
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

/* ---------- X11 Fallback Input via `xdotool` (i3, XFCE, MATE, Cinnamon, KDE/GNOME-X11) ---------- */

static bool x11_click(int32_t x, int32_t y, int button, bool double_click) {
    char sx[24], sy[24], sbtn[8];
    snprintf(sx, sizeof(sx), "%d", x < 0 ? 0 : x);
    snprintf(sy, sizeof(sy), "%d", y < 0 ? 0 : y);
    if (button == 0) {
        const char *argv[] = { "xdotool", "mousemove", "--sync", sx, sy, NULL };
        return spawn_sync_quiet(argv);
    }
    int xb = (button == 2) ? 2 : (button == 3 ? 3 : 1);
    snprintf(sbtn, sizeof(sbtn), "%d", xb);
    if (double_click) {
        const char *argv[] = {
            "xdotool", "mousemove", "--sync", sx, sy, "click", "--repeat", "2", "--delay", "45", sbtn, NULL
        };
        return spawn_sync_quiet(argv);
    }
    const char *argv[] = { "xdotool", "mousemove", "--sync", sx, sy, "click", sbtn, NULL };
    return spawn_sync_quiet(argv);
}

static bool x11_drag_ex(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                        int button, const char *modifier, uint32_t duration_ms) {
    char sx1[24], sy1[24], sx2[24], sy2[24], sbtn[8];
    snprintf(sx1, sizeof(sx1), "%d", x1 < 0 ? 0 : x1);
    snprintf(sy1, sizeof(sy1), "%d", y1 < 0 ? 0 : y1);
    snprintf(sx2, sizeof(sx2), "%d", x2 < 0 ? 0 : x2);
    snprintf(sy2, sizeof(sy2), "%d", y2 < 0 ? 0 : y2);
    int xb = (button == 2) ? 2 : (button == 3 ? 3 : 1);
    snprintf(sbtn, sizeof(sbtn), "%d", xb);

    const char *xmod = NULL;
    if (modifier && *modifier) {
        if (g_ascii_strcasecmp(modifier, "shift") == 0) xmod = "Shift_L";
        else if (g_ascii_strcasecmp(modifier, "ctrl") == 0 || g_ascii_strcasecmp(modifier, "control") == 0) xmod = "Control_L";
        else if (g_ascii_strcasecmp(modifier, "alt") == 0) xmod = "Alt_L";
    }
    if (xmod) {
        const char *md[] = { "xdotool", "keydown", xmod, NULL };
        (void)spawn_sync_quiet(md);
    }
    const char *start_argv[] = { "xdotool", "mousemove", "--sync", sx1, sy1, "mousedown", sbtn, NULL };
    bool ok = spawn_sync_quiet(start_argv);
    if (ok) {
        uint32_t wait_ms = (duration_ms >= 40u && duration_ms <= 2000u) ? duration_ms : 160u;
        rosie_sleep_ms(wait_ms / 2u);
        const char *end_argv[] = { "xdotool", "mousemove", "--sync", sx2, sy2, "mouseup", sbtn, NULL };
        ok = spawn_sync_quiet(end_argv);
    }
    if (xmod) {
        const char *mu[] = { "xdotool", "keyup", xmod, NULL };
        (void)spawn_sync_quiet(mu);
    }
    return ok;
}

static bool x11_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    char sx[24], sy[24], scnt[16];
    snprintf(sx, sizeof(sx), "%d", x < 0 ? 0 : x);
    snprintf(sy, sizeof(sy), "%d", y < 0 ? 0 : y);
    const char *mv[] = { "xdotool", "mousemove", "--sync", sx, sy, NULL };
    (void)spawn_sync_quiet(mv);
    bool ok = true;
    if (dy != 0) {
        int steps = dy > 0 ? dy : -dy;
        if (steps > 12) steps = 12;
        snprintf(scnt, sizeof(scnt), "%d", steps);
        const char *btn = (dy > 0) ? "5" : "4";
        const char *argv[] = { "xdotool", "click", "--repeat", scnt, "--delay", "14", btn, NULL };
        ok = spawn_sync_quiet(argv);
    }
    if (dx != 0) {
        int steps = dx > 0 ? dx : -dx;
        if (steps > 12) steps = 12;
        snprintf(scnt, sizeof(scnt), "%d", steps);
        const char *btn = (dx > 0) ? "7" : "6";
        const char *argv[] = { "xdotool", "click", "--repeat", scnt, "--delay", "14", btn, NULL };
        ok = spawn_sync_quiet(argv) && ok;
    }
    return ok;
}

static bool x11_type_utf8(const char *text) {
    if (!text || !*text) return true;
    const char *argv[] = { "xdotool", "type", "--clearmodifiers", "--delay", "4", "--", text, NULL };
    return spawn_sync_quiet(argv);
}

static bool x11_key_combo(const char *combo) {
    RosiePlatformKeyCombo kc;
    char xfmt[96] = "";
    if (!rosie_platform_parse_key_combo(combo, &kc) ||
        !rosie_platform_format_xdotool_combo(&kc, xfmt, sizeof(xfmt))) {
        return false;
    }
    const char *argv[] = { "xdotool", "key", "--clearmodifiers", xfmt, NULL };
    return spawn_sync_quiet(argv);
}

static void x11_release_all(void) {
    const char *argv[] = { "xdotool", "keyup", "Control_L", "Alt_L", "Shift_L", "Super_L", NULL };
    (void)spawn_sync_quiet(argv);
}

static bool input_force_portal(void) {
    const char *env = getenv("ROSIE_INPUT_BACKEND");
    return env && strcmp(env, "portal") == 0;
}

static bool wl_click(int32_t x, int32_t y, int button, bool double_click) {
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_click(x, y, button, double_click)) return true;
        return x11_click(x, y, button, double_click);
    }
    if (input_force_portal()) {
        if (!rosie_input_portal_move_abs((double)x, (double)y)) return false;
        if (button == 0) return true;
        int n = double_click ? 2 : 1;
        for (int i = 0; i < n; i++) {
            (void)rosie_input_portal_button(button, true);
            rosie_sleep_ms(16);
            (void)rosie_input_portal_button(button, false);
            if (i + 1 < n) rosie_sleep_ms(40);
        }
        return true;
    }
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    vp_move_cursor_locked(x, y);

    /* button == 0 means hover-only (used by Toolbelt's `hover_probe`!) */
    if (button == 0) {
        bool ok_hover = has_vp;
        pthread_mutex_unlock(&g_vp_mu);
        return ok_hover ? true : rosie_input_portal_move_abs((double)x, (double)y);
    }

    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        /* GNOME / KDE Plasma 6 Wayland fallback: universal XDG RemoteDesktop Portal! */
        if (!rosie_input_portal_move_abs((double)x, (double)y)) return false;
        int n = double_click ? 2 : 1;
        for (int i = 0; i < n; i++) {
            (void)rosie_input_portal_button(button, true);
            rosie_sleep_ms(16);
            (void)rosie_input_portal_button(button, false);
            if (i + 1 < n) rosie_sleep_ms(40);
        }
        return true;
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
    if (vox_compositor_is_x11()) return x11_drag_ex(x1, y1, x2, y2, button, modifier, duration_ms);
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
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_scroll(x, y, dx, dy)) return true;
        return x11_scroll(x, y, dx, dy);
    }
    if (input_force_portal()) {
        (void)rosie_input_portal_move_abs((double)x, (double)y);
        return rosie_input_portal_scroll(dx, dy);
    }
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    vp_move_cursor_locked(x, y);
    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        (void)rosie_input_portal_move_abs((double)x, (double)y);
        return rosie_input_portal_scroll(dx, dy);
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
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_type_utf8(text)) return true;
        return x11_type_utf8(text);
    }
    if (input_force_portal()) return rosie_input_portal_type_utf8(text);
    const char *argv[] = { "wtype", "--", text, NULL };
    if (spawn_sync_quiet(argv)) return true;
    if (rosie_input_portal_type_utf8(text)) return true;
    const char *yd[] = { "ydotool", "type", "--", text, NULL };
    return spawn_sync_quiet(yd);
}

static bool wl_key_combo(const char *combo) {
    if (!combo || !*combo) return false;
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_key_combo(combo)) return true;
        return x11_key_combo(combo);
    }
    if (input_force_portal()) return rosie_input_portal_key_combo(combo);

    /* Split combos like "Ctrl+Shift+T", "Alt+Tab", "Return", "Super+1" via unified core parser. */
    RosiePlatformKeyCombo kc;
    if (!rosie_platform_parse_key_combo(combo, &kc)) return false;

    const char *mods[4];
    int n_mods = 0;
    if (kc.ctrl)      mods[n_mods++] = "ctrl";
    if (kc.alt)       mods[n_mods++] = "alt";
    if (kc.shift)     mods[n_mods++] = "shift";
    if (kc.super_key) mods[n_mods++] = "logo";

    const char *argv[24];
    int argc = 0;
    argv[argc++] = "wtype";
    for (int i = 0; i < n_mods; i++) {
        argv[argc++] = "-M";
        argv[argc++] = mods[i];
    }
    if (kc.key[0]) {
        argv[argc++] = "-k";
        argv[argc++] = kc.key;
    }
    for (int i = n_mods - 1; i >= 0; i--) {
        argv[argc++] = "-m";
        argv[argc++] = mods[i];
    }
    argv[argc] = NULL;
    if (spawn_sync_quiet(argv)) return true;
    return rosie_input_portal_key_combo(combo);
}

static bool wl_move_norm(uint16_t x_norm, uint16_t y_norm) {
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_move_norm(x_norm, y_norm)) return true;
        int32_t ew = g_vp.extent_w > 0 ? g_vp.extent_w : 1920;
        int32_t eh = g_vp.extent_h > 0 ? g_vp.extent_h : 1080;
        int32_t px = (int32_t)(((int64_t)x_norm * (int64_t)ew) / 10000LL);
        int32_t py = (int32_t)(((int64_t)y_norm * (int64_t)eh) / 10000LL);
        return x11_click(px, py, 0, false);
    }
    if (input_force_portal()) return rosie_input_portal_move_norm(x_norm, y_norm);
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    if (has_vp && g_vp.vp) {
        uint32_t ux = x_norm <= 10000u ? (uint32_t)x_norm : 10000u;
        uint32_t uy = y_norm <= 10000u ? (uint32_t)y_norm : 10000u;
        zwlr_virtual_pointer_v1_motion_absolute(g_vp.vp, now_ms(), ux, uy, 10000u, 10000u);
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
        pthread_mutex_unlock(&g_vp_mu);
        return true;
    }
    pthread_mutex_unlock(&g_vp_mu);
    return rosie_input_portal_move_norm(x_norm, y_norm);
}

static bool wl_pointer_btn(int32_t x, int32_t y, int button, bool pressed) {
    if (vox_compositor_is_x11()) {
        if (rosie_input_x11_button(x, y, button, pressed)) return true;
        char sx[24], sy[24], sbtn[8];
        snprintf(sx, sizeof(sx), "%d", x < 0 ? 0 : x);
        snprintf(sy, sizeof(sy), "%d", y < 0 ? 0 : y);
        int xb = (button == 2) ? 2 : (button == 3 ? 3 : 1);
        snprintf(sbtn, sizeof(sbtn), "%d", xb);
        const char *argv[] = { "xdotool", "mousemove", "--sync", sx, sy,
                               pressed ? "mousedown" : "mouseup", sbtn, NULL };
        return spawn_sync_quiet(argv);
    }
    if (input_force_portal()) {
        (void)rosie_input_portal_move_abs((double)x, (double)y);
        return rosie_input_portal_button(button, pressed);
    }
    pthread_mutex_lock(&g_vp_mu);
    bool has_vp = vp_ensure_locked();
    vp_move_cursor_locked(x, y);
    if (!has_vp || !g_vp.vp) {
        pthread_mutex_unlock(&g_vp_mu);
        (void)rosie_input_portal_move_abs((double)x, (double)y);
        return rosie_input_portal_button(button, pressed);
    }
    uint32_t code = BTN_LEFT;
    uint32_t bit  = 1u << 0;
    if (button == 2)      { code = BTN_MIDDLE; bit = 1u << 1; }
    else if (button == 3) { code = BTN_RIGHT;  bit = 1u << 2; }

    zwlr_virtual_pointer_v1_button(
        g_vp.vp, now_ms(), code,
        pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED
    );
    zwlr_virtual_pointer_v1_frame(g_vp.vp);
    wl_display_flush(g_vp.dpy);
    if (pressed) g_vp.held_btn_mask |= bit;
    else         g_vp.held_btn_mask &= ~bit;
    pthread_mutex_unlock(&g_vp_mu);
    return true;
}

static void wl_release_all(void) {
    if (vox_compositor_is_x11()) {
        rosie_input_x11_release_all();
        x11_release_all();
        return;
    }
    rosie_input_portal_release_all();
    pthread_mutex_lock(&g_vp_mu);
    if (g_vp.vp && g_vp.held_btn_mask != 0u) {
        static const uint32_t k_codes[3] = { BTN_LEFT, BTN_MIDDLE, BTN_RIGHT };
        for (int i = 0; i < 3; i++) {
            if (g_vp.held_btn_mask & (1u << (unsigned)i)) {
                zwlr_virtual_pointer_v1_button(g_vp.vp, now_ms(), k_codes[i],
                                               WL_POINTER_BUTTON_STATE_RELEASED);
            }
        }
        zwlr_virtual_pointer_v1_frame(g_vp.vp);
        wl_display_flush(g_vp.dpy);
        g_vp.held_btn_mask = 0u;
    }
    pthread_mutex_unlock(&g_vp_mu);
    const char *argv[] = { "wtype", "-m", "ctrl", "-m", "alt", "-m", "shift", "-m", "logo", NULL };
    spawn_sync_quiet(argv);
}

static void wl_set_target_output(const char *output_name) {
    const char *want = (output_name && *output_name) ? output_name : "";
    pthread_mutex_lock(&g_vp_mu);
    if (strcmp(g_vp.target_output, want) != 0) {
        rosie_strlcpy(g_vp.target_output, want, sizeof(g_vp.target_output));
        if (g_vp.dpy) {
            wl_display_roundtrip(g_vp.dpy);
            wl_display_roundtrip(g_vp.dpy);
            vp_recompute_extent_locked(&g_vp);
            vp_rebind_pointer_locked();
        }
    }
    pthread_mutex_unlock(&g_vp_mu);
}

static const RosieCuInputBackend k_wl_input_backend = {
    .name              = "linux-wayland-x11-input",
    .click             = wl_click,
    .drag              = wl_drag,
    .drag_ex           = wl_drag_ex,
    .scroll            = wl_scroll,
    .type_utf8         = wl_type_utf8,
    .key_combo         = wl_key_combo,
    .release_all       = wl_release_all,
    .pointer_btn       = wl_pointer_btn,
    .move_norm         = wl_move_norm,
    .set_target_output = wl_set_target_output,
};

const RosieCuInputBackend *rosie_cu_input_backend(void) {
    return &k_wl_input_backend;
}
