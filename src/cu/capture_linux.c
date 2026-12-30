/* Universal Linux Screen Capture Strategy Chain implementation. */
#define _POSIX_C_SOURCE 200809L
#include "cu/capture_linux.h"
#include "cu/capture_portal_pw.h"
#include "cu/capture_x11.h"
#include "core/rosie_cu_retina.h"
#include "core/rosie_os_services.h"
#include "core/rosie_screen.h"
#include "core/rosie_base.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum {
    LCAP_MODE_AUTO = 0,
    LCAP_MODE_PORTAL,
    LCAP_MODE_WAYLAND,
    LCAP_MODE_X11,
} LCapMode;

struct RosieLinuxCapture {
    pthread_mutex_t           mu;
    LCapMode                  mode;
    char                      active_name[32];

    RosiePortalPwCapture     *portal;
    int64_t                   portal_retry_after_us;

    RosieCuRetina            *wl_retina;
    bool                      wl_tried;
    uint64_t                  wl_bound_win;

    RosieX11Capture          *x11;
    bool                      x11_tried;

    void                    (*notify_cb)(void *ud);
    void                     *notify_ud;

    RosieScreenCaptureBackend vtable;
};

static LCapMode parse_capture_mode(void) {
    const char *env = getenv("ROSIE_CAPTURE_BACKEND");
    if (!env || !*env || strcmp(env, "auto") == 0) return LCAP_MODE_AUTO;
    if (strcmp(env, "portal") == 0 || strcmp(env, "pipewire") == 0) return LCAP_MODE_PORTAL;
    if (strcmp(env, "wayland") == 0) return LCAP_MODE_WAYLAND;
    if (strcmp(env, "x11") == 0) return LCAP_MODE_X11;
    return LCAP_MODE_AUTO;
}

static bool try_wayland_capture_locked(RosieLinuxCapture *c,
                                       uint64_t           win_id,
                                       uint8_t          **rgba_out,
                                       int32_t           *w_out,
                                       int32_t           *h_out,
                                       int32_t           *stride_out) {
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!rbe || !rbe->create) return false;
    if (!c->wl_tried) {
        c->wl_tried     = true;
        c->wl_retina    = rbe->create();
        c->wl_bound_win = UINT64_MAX;
    }
    if (!c->wl_retina) return false;

    if (c->wl_bound_win != win_id) {
        if (!rbe->bind_target(c->wl_retina, win_id)) {
            /* Monitor hotplug / DPMS wake can invalidate old output handle -> recreate once cleanly! */
            if (rbe->destroy) rbe->destroy(c->wl_retina);
            c->wl_retina    = rbe->create();
            c->wl_bound_win = UINT64_MAX;
            if (!c->wl_retina || !rbe->bind_target(c->wl_retina, win_id)) return false;
        }
        c->wl_bound_win = win_id;
    }

    if (rbe->acquire_rgba_fast) {
        const uint8_t *borrowed = NULL;
        int32_t bw = 0, bh = 0, bstride = 0;
        bool changed = false;
        bool got = rbe->acquire_rgba_fast(c->wl_retina, 25u, &borrowed, &bw, &bh, &bstride, &changed);
        if (!got && rbe->destroy) {
            /* Output session stopped (e.g. DPMS off/on or monitor unplug) -> rebind live output once! */
            rbe->destroy(c->wl_retina);
            c->wl_retina    = rbe->create();
            c->wl_bound_win = UINT64_MAX;
            if (c->wl_retina && rbe->bind_target(c->wl_retina, win_id)) {
                c->wl_bound_win = win_id;
                got = rbe->acquire_rgba_fast(c->wl_retina, 50u, &borrowed, &bw, &bh, &bstride, &changed);
            }
        }
        if (got && borrowed && bw > 0 && bh > 0 && bstride >= bw * 4) {
            size_t bytes = (size_t)bstride * (size_t)bh;
            uint8_t *copy = (uint8_t *)malloc(bytes);
            if (copy) {
                memcpy(copy, borrowed, bytes);
                *rgba_out   = copy;
                *w_out      = bw;
                *h_out      = bh;
                *stride_out = bstride;
                rosie_strlcpy(c->active_name, "wayland-ext-copy", sizeof(c->active_name));
                return true;
            }
        }
    }
    return false;
}

static bool lcap_capture_rgba(void     *ctx,
                              uint64_t  win_id,
                              uint8_t **rgba_out,
                              int32_t  *w_out,
                              int32_t  *h_out,
                              int32_t  *stride_out,
                              int32_t  *origin_x_out,
                              int32_t  *origin_y_out,
                              bool     *has_cursor_out,
                              uint16_t *cursor_x_norm_out,
                              uint16_t *cursor_y_norm_out) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c || !rgba_out || !w_out || !h_out || !stride_out) return false;
    *rgba_out   = NULL;
    *w_out      = 0;
    *h_out      = 0;
    *stride_out = 0;
    if (origin_x_out)      *origin_x_out      = 0;
    if (origin_y_out)      *origin_y_out      = 0;
    if (has_cursor_out)    *has_cursor_out    = false;
    if (cursor_x_norm_out) *cursor_x_norm_out = 5000u;
    if (cursor_y_norm_out) *cursor_y_norm_out = 5000u;

    pthread_mutex_lock(&c->mu);

    /* Individual background window capture uses direct Wayland foreign-toplevel capture when available */
    if (win_id != 0u && c->mode != LCAP_MODE_X11) {
        if (try_wayland_capture_locked(c, win_id, rgba_out, w_out, h_out, stride_out)) {
            pthread_mutex_unlock(&c->mu);
            return true;
        }
    }

    /* Tier 1 (Fastest & Universal Push Stream): XDG ScreenCast Portal + PipeWire Video
     * Works across GNOME Wayland, KDE Plasma 6, Hyprland, Sway, Niri, COSMIC, LXQt! */
    bool allow_portal = (c->mode == LCAP_MODE_PORTAL) ||
                        (c->mode == LCAP_MODE_AUTO && getenv("WAYLAND_DISPLAY") != NULL);
    if (allow_portal && win_id == 0u) {
        int64_t now_us = rosie_time_monotonic_us();
        if (!c->portal && now_us >= c->portal_retry_after_us) {
            c->portal = rosie_portal_pw_capture_create();
            if (c->portal && c->notify_cb) {
                rosie_portal_pw_capture_set_notify(c->portal, c->notify_cb, c->notify_ud);
            }
            if (!c->portal) {
                c->portal_retry_after_us = rosie_time_monotonic_us() + 15000000LL; /* retry after 15s (e.g. monitor wake) */
            }
        }
        if (c->portal) {
            if (rosie_portal_pw_capture_grab(c->portal, 500u, rgba_out, w_out, h_out, stride_out)) {
                rosie_strlcpy(c->active_name, "portal-pipewire", sizeof(c->active_name));
                pthread_mutex_unlock(&c->mu);
                return true;
            }
            /* Portal stream closed (e.g. monitor sleep / user stopped sharing) -> cleanly drop & schedule retry */
            rosie_portal_pw_capture_destroy(c->portal);
            c->portal = NULL;
            c->portal_retry_after_us = rosie_time_monotonic_us() + 15000000LL;
        }
    }

    /* Tier 2: Direct Wayland ext-image-copy-capture-v1 (zero-dialog wlroots/Hyprland/Niri/Sway) */
    bool allow_wl = (c->mode == LCAP_MODE_WAYLAND) ||
                    (c->mode == LCAP_MODE_AUTO && getenv("WAYLAND_DISPLAY") != NULL);
    if (allow_wl) {
        if (try_wayland_capture_locked(c, win_id, rgba_out, w_out, h_out, stride_out)) {
            pthread_mutex_unlock(&c->mu);
            return true;
        }
    }

    /* Tier 3: Universal X11 MIT-SHM via runtime dlopen (XFCE, i3, Cinnamon, MATE, KDE/GNOME X11) */
    bool allow_x11 = (c->mode == LCAP_MODE_X11) || (c->mode == LCAP_MODE_AUTO);
    if (allow_x11 && rosie_x11_capture_available()) {
        if (!c->x11_tried) {
            c->x11_tried = true;
            c->x11 = rosie_x11_capture_create();
        }
        if (c->x11) {
            bool hc = false;
            int32_t cx = 0, cy = 0;
            if (rosie_x11_capture_grab(c->x11, rgba_out, w_out, h_out, stride_out, &hc, &cx, &cy)) {
                rosie_strlcpy(c->active_name, "x11-shm", sizeof(c->active_name));
                if (hc && has_cursor_out && cursor_x_norm_out && cursor_y_norm_out) {
                    *has_cursor_out    = true;
                    *cursor_x_norm_out = rosie_remote_px_to_norm(cx, 0, *w_out);
                    *cursor_y_norm_out = rosie_remote_px_to_norm(cy, 0, *h_out);
                }
                pthread_mutex_unlock(&c->mu);
                return true;
            }
        }
    }

    pthread_mutex_unlock(&c->mu);

    /* Tier 4: Last-resort generic screenshot tool fallback (grim/scrot) */
    const RosieScreenBackend *sbe = rosie_screen_backend();
    if (sbe && sbe->capture_active_window) {
        RosieScreenImage simg;
        memset(&simg, 0, sizeof(simg));
        if (sbe->capture_active_window(1280, &simg) && simg.rgb && simg.width > 0 && simg.height > 0) {
            size_t npix = (size_t)simg.width * (size_t)simg.height;
            uint8_t *rgba = (uint8_t *)malloc(npix * 4u);
            if (rgba) {
                for (size_t i = 0u; i < npix; i++) {
                    rgba[i * 4u + 0u] = simg.rgb[i * 3u + 0u];
                    rgba[i * 4u + 1u] = simg.rgb[i * 3u + 1u];
                    rgba[i * 4u + 2u] = simg.rgb[i * 3u + 2u];
                    rgba[i * 4u + 3u] = 255u;
                }
                *rgba_out   = rgba;
                *w_out      = simg.width;
                *h_out      = simg.height;
                *stride_out = simg.width * 4;
                free(simg.rgb);
                return true;
            }
            free(simg.rgb);
        }
    }
    return false;
}

static bool lcap_capture_gpu(void          *ctx,
                             uint64_t       win_id,
                             RosieGpuFrame *frame_out,
                             int32_t       *origin_x_out,
                             int32_t       *origin_y_out,
                             bool          *has_cursor_out,
                             uint16_t      *cursor_x_norm_out,
                             uint16_t      *cursor_y_norm_out) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c || !frame_out || win_id != 0u) return false;
    if (origin_x_out)      *origin_x_out      = 0;
    if (origin_y_out)      *origin_y_out      = 0;
    if (has_cursor_out)    *has_cursor_out    = false;
    if (cursor_x_norm_out) *cursor_x_norm_out = 5000u;
    if (cursor_y_norm_out) *cursor_y_norm_out = 5000u;

    bool allow_portal = (c->mode == LCAP_MODE_PORTAL) ||
                        (c->mode == LCAP_MODE_AUTO && getenv("WAYLAND_DISPLAY") != NULL);
    if (!allow_portal) return false;

    pthread_mutex_lock(&c->mu);
    int64_t now_us = rosie_time_monotonic_us();
    if (!c->portal && now_us >= c->portal_retry_after_us) {
        c->portal = rosie_portal_pw_capture_create();
        if (c->portal && c->notify_cb) {
            rosie_portal_pw_capture_set_notify(c->portal, c->notify_cb, c->notify_ud);
        }
        if (!c->portal) {
            c->portal_retry_after_us = rosie_time_monotonic_us() + 15000000LL;
        }
    }
    bool ok = false;
    if (c->portal) {
        ok = rosie_portal_pw_capture_grab_gpu(c->portal, 500u, frame_out);
        if (ok) {
            rosie_strlcpy(c->active_name, "portal-dmabuf", sizeof(c->active_name));
        }
    }
    pthread_mutex_unlock(&c->mu);
    return ok;
}

static void lcap_set_frame_notify(void *ctx, void (*cb)(void *ud), void *ud) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    c->notify_cb = cb;
    c->notify_ud = ud;
    if (c->portal) rosie_portal_pw_capture_set_notify(c->portal, cb, ud);
    pthread_mutex_unlock(&c->mu);
}

static bool lcap_list_windows(void *ctx, VwpScreenWindowsMsg *out) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c || !out) return false;
    memset(out, 0, sizeof(*out));

    pthread_mutex_lock(&c->mu);
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!c->wl_tried && rbe && rbe->create && getenv("WAYLAND_DISPLAY") != NULL) {
        c->wl_tried     = true;
        c->wl_retina    = rbe->create();
        c->wl_bound_win = UINT64_MAX;
    }
    if (c->wl_retina && rbe && rbe->list_windows) {
        RosieCuWindowInfo wbuf[VWP_SCREEN_MAX_WINDOWS];
        size_t n = rbe->list_windows(c->wl_retina, wbuf, VWP_SCREEN_MAX_WINDOWS);
        if (n > VWP_SCREEN_MAX_WINDOWS) n = VWP_SCREEN_MAX_WINDOWS;
        out->count = (uint16_t)n;
        for (size_t i = 0u; i < n; i++) {
            VwpScreenWindowItem *it = &out->items[i];
            it->win_id  = wbuf[i].win_id;
            it->focused = wbuf[i].focused;
            it->x       = (int16_t)wbuf[i].bounds.x;
            it->y       = (int16_t)wbuf[i].bounds.y;
            it->w       = (uint16_t)(wbuf[i].bounds.w > 0 ? wbuf[i].bounds.w : 0);
            it->h       = (uint16_t)(wbuf[i].bounds.h > 0 ? wbuf[i].bounds.h : 0);
            rosie_strlcpy(it->app_id, wbuf[i].app_id, sizeof(it->app_id));
            rosie_strlcpy(it->title,  wbuf[i].title,  sizeof(it->title));
        }
    }
    pthread_mutex_unlock(&c->mu);
    return true;
}

RosieLinuxCapture *rosie_linux_capture_create(void) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)calloc(1u, sizeof(*c));
    if (!c) return NULL;
    pthread_mutex_init(&c->mu, NULL);
    c->mode = parse_capture_mode();
    c->wl_bound_win = UINT64_MAX;
    rosie_strlcpy(c->active_name, "idle", sizeof(c->active_name));
    c->vtable.name             = "linux-universal-capture";
    c->vtable.capture_rgba     = lcap_capture_rgba;
    c->vtable.capture_gpu      = lcap_capture_gpu;
    c->vtable.set_frame_notify = lcap_set_frame_notify;
    c->vtable.list_windows     = lcap_list_windows;
    c->vtable.ctx          = c;
    return c;
}

void rosie_linux_capture_destroy(RosieLinuxCapture *c) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    if (c->portal) {
        rosie_portal_pw_capture_destroy(c->portal);
        c->portal = NULL;
    }
    if (c->wl_retina) {
        const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
        if (rbe && rbe->destroy) rbe->destroy(c->wl_retina);
        c->wl_retina = NULL;
    }
    if (c->x11) {
        rosie_x11_capture_destroy(c->x11);
        c->x11 = NULL;
    }
    pthread_mutex_unlock(&c->mu);
    pthread_mutex_destroy(&c->mu);
    free(c);
}

const char *rosie_linux_capture_active_name(const RosieLinuxCapture *c) {
    return (c && c->active_name[0]) ? c->active_name : "idle";
}

const RosieScreenCaptureBackend *rosie_linux_capture_backend(RosieLinuxCapture *c) {
    return c ? &c->vtable : NULL;
}
