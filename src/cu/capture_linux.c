/* Universal Linux Screen Capture Strategy Chain implementation.
 *
 * Tier priority (ZERO hardcoded compositor assumptions, ZERO modal dialog spam):
 *   1. Direct Wayland `ext-image-copy-capture-v1` + `zwp_linux_dmabuf_v1` (zero-copy GPU DMA-BUF,
 *      zero Portal dialogs, native headless virtual output support on Hyprland/Sway/Niri/Labwc/COSMIC)
 *   2. XDG Desktop Portal ScreenCast + PipeWire DMA-BUF (GNOME Mutter / KDE Plasma 6 fallback;
 *      uses persist_mode=2 restore_token and NEVER spam-reprompts in a retry loop!)
 *   3. Direct Wayland `ext-image-copy-capture-v1` SHM fallback (minimal/VM GPUs without GBM)
 *   4. X11 MIT-SHM via runtime dlopen (XFCE, i3, Cinnamon, MATE, KDE/GNOME X11)
 *   5. Generic `rosie_screen_backend()` last-resort fallback.
 */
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
    char                      target_output[64];

    RosiePortalPwCapture     *portal;
    bool                      portal_tried; /* NEVER spam interactive Portal dialogs on a timer! */

    RosieCuRetina            *wl_retina;
    bool                      wl_tried;
    bool                      wl_dmabuf_broken;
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

static bool ensure_wl_retina_bound_locked(RosieLinuxCapture *c, uint64_t win_id) {
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!rbe || !rbe->create || !rbe->bind_target) return false;

    if (!c->wl_tried) {
        c->wl_tried     = true;
        c->wl_retina    = rbe->create();
        c->wl_bound_win = UINT64_MAX;
        if (c->wl_retina) {
            if (rbe->set_paint_cursors)    rbe->set_paint_cursors(c->wl_retina, true);
            if (rbe->set_preferred_output) rbe->set_preferred_output(c->wl_retina, c->target_output);
        }
    }
    if (!c->wl_retina) return false;

    if (c->wl_bound_win != win_id) {
        if (!rbe->bind_target(c->wl_retina, win_id)) {
            /* Output hotplug / virtual display transition -> recreate Wayland connection once */
            if (rbe->destroy) rbe->destroy(c->wl_retina);
            c->wl_retina    = rbe->create();
            c->wl_bound_win = UINT64_MAX;
            if (!c->wl_retina) return false;
            if (rbe->set_paint_cursors)    rbe->set_paint_cursors(c->wl_retina, true);
            if (rbe->set_preferred_output) rbe->set_preferred_output(c->wl_retina, c->target_output);
            if (!rbe->bind_target(c->wl_retina, win_id)) return false;
        }
        c->wl_bound_win = win_id;
    }
    return true;
}

static bool recreate_wl_retina_locked(RosieLinuxCapture *c, uint64_t win_id) {
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!rbe || !rbe->create || !rbe->bind_target) return false;
    if (c->wl_retina && rbe->destroy) rbe->destroy(c->wl_retina);
    c->wl_retina    = rbe->create();
    c->wl_bound_win = UINT64_MAX;
    if (!c->wl_retina) return false;
    if (rbe->set_paint_cursors)    rbe->set_paint_cursors(c->wl_retina, true);
    if (rbe->set_preferred_output) rbe->set_preferred_output(c->wl_retina, c->target_output);
    if (!rbe->bind_target(c->wl_retina, win_id)) return false;
    c->wl_bound_win = win_id;
    return true;
}

static bool try_wayland_gpu_locked(RosieLinuxCapture *c,
                                   uint64_t           win_id,
                                   RosieGpuFrame     *frame_out,
                                   int32_t           *origin_x_out,
                                   int32_t           *origin_y_out) {
    if (c->wl_dmabuf_broken) return false;
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!rbe || !rbe->acquire_gpu_frame) return false;
    if (!ensure_wl_retina_bound_locked(c, win_id)) return false;

    int32_t ox = 0, oy = 0;
    bool got = rbe->acquire_gpu_frame(c->wl_retina, 25u, frame_out, &ox, &oy);
    if (!got) {
        /* Output stopped / mode changed (e.g. headless virtual output attached or resized) -> rebind once */
        if (recreate_wl_retina_locked(c, win_id)) {
            got = rbe->acquire_gpu_frame(c->wl_retina, 60u, frame_out, &ox, &oy);
        }
    }
    if (got) {
        if (origin_x_out) *origin_x_out = ox;
        if (origin_y_out) *origin_y_out = oy;
        rosie_strlcpy(c->active_name, "wayland-dmabuf", sizeof(c->active_name));
        return true;
    }
    return false;
}

static bool try_wayland_capture_locked(RosieLinuxCapture *c,
                                       uint64_t           win_id,
                                       uint8_t          **rgba_out,
                                       int32_t           *w_out,
                                       int32_t           *h_out,
                                       int32_t           *stride_out) {
    const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
    if (!rbe || !rbe->acquire_rgba_fast) return false;
    if (!ensure_wl_retina_bound_locked(c, win_id)) return false;

    const uint8_t *borrowed = NULL;
    int32_t bw = 0, bh = 0, bstride = 0;
    bool changed = false;
    bool got = rbe->acquire_rgba_fast(c->wl_retina, 25u, &borrowed, &bw, &bh, &bstride, &changed);
    if (!got) {
        if (recreate_wl_retina_locked(c, win_id)) {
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
    return false;
}

static bool try_portal_init_locked(RosieLinuxCapture *c) {
    if (c->portal) return true;
    if (c->portal_tried) return false;
    c->portal_tried = true;
    bool want_virt = (strncmp(c->target_output, "portal-virtual", 14) == 0);
    int32_t pw = 0, ph = 0, phz = 0;
    if (want_virt) {
        (void)sscanf(c->target_output, "portal-virtual:%dx%d@%d", &pw, &ph, &phz);
    }
    c->portal = rosie_portal_pw_capture_create_ex(want_virt, pw, ph, phz);
    if (c->portal && c->notify_cb) {
        rosie_portal_pw_capture_set_notify(c->portal, c->notify_cb, c->notify_ud);
    }
    return c->portal != NULL;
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
    if (!c || !frame_out) return false;
    if (origin_x_out)      *origin_x_out      = 0;
    if (origin_y_out)      *origin_y_out      = 0;
    if (has_cursor_out)    *has_cursor_out    = false;
    if (cursor_x_norm_out) *cursor_x_norm_out = 5000u;
    if (cursor_y_norm_out) *cursor_y_norm_out = 5000u;

    bool has_wl = (getenv("WAYLAND_DISPLAY") != NULL);

    pthread_mutex_lock(&c->mu);

    /* Tier 1 (Zero-Dialog Native Wayland GPU DMA-BUF): Hyprland, Sway, Niri, River, Labwc, COSMIC.
     * Supports BOTH full outputs (including headless virtual displays!) AND individual windows! */
    bool allow_wl = (c->mode == LCAP_MODE_WAYLAND) || (c->mode == LCAP_MODE_AUTO && has_wl);
    if (allow_wl) {
        if (try_wayland_gpu_locked(c, win_id, frame_out, origin_x_out, origin_y_out)) {
            pthread_mutex_unlock(&c->mu);
            return true;
        }
    }

    /* Tier 2 (GNOME / KDE Plasma 6 fallback): XDG ScreenCast Portal + PipeWire GPU DMA-BUF.
     * Only invoked when Wayland ext-image-copy-capture isn't available or explicitly requested. */
    bool allow_portal = (c->mode == LCAP_MODE_PORTAL) ||
                        (c->mode == LCAP_MODE_AUTO && has_wl && !c->wl_retina);
    if (allow_portal && win_id == 0u) {
        if (try_portal_init_locked(c)) {
            bool ok = rosie_portal_pw_capture_grab_gpu(c->portal, 500u, frame_out);
            if (ok) {
                rosie_strlcpy(c->active_name, "portal-dmabuf", sizeof(c->active_name));
                pthread_mutex_unlock(&c->mu);
                return true;
            }
        }
    }

    pthread_mutex_unlock(&c->mu);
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

    bool has_wl = (getenv("WAYLAND_DISPLAY") != NULL);

    pthread_mutex_lock(&c->mu);

    /* Tier 1 (SHM fallback on Wayland compositors with ext-image-copy-capture-v1, zero dialogs!) */
    bool allow_wl = (c->mode == LCAP_MODE_WAYLAND) || (c->mode == LCAP_MODE_AUTO && has_wl);
    if (allow_wl) {
        if (try_wayland_capture_locked(c, win_id, rgba_out, w_out, h_out, stride_out)) {
            pthread_mutex_unlock(&c->mu);
            return true;
        }
    }

    /* Tier 2 (GNOME / KDE Plasma 6): XDG ScreenCast Portal + PipeWire (tried once, never spammed!) */
    bool allow_portal = (c->mode == LCAP_MODE_PORTAL) ||
                        (c->mode == LCAP_MODE_AUTO && has_wl && !c->wl_retina);
    if (allow_portal && win_id == 0u) {
        if (try_portal_init_locked(c)) {
            if (rosie_portal_pw_capture_grab(c->portal, 500u, rgba_out, w_out, h_out, stride_out)) {
                rosie_strlcpy(c->active_name, "portal-pipewire", sizeof(c->active_name));
                pthread_mutex_unlock(&c->mu);
                return true;
            }
            rosie_portal_pw_capture_destroy(c->portal);
            c->portal = NULL;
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

static void lcap_set_frame_notify(void *ctx, void (*cb)(void *ud), void *ud) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    c->notify_cb = cb;
    c->notify_ud = ud;
    if (c->portal) rosie_portal_pw_capture_set_notify(c->portal, cb, ud);
    pthread_mutex_unlock(&c->mu);
}

static void lcap_set_target_output(void *ctx, const char *output_name) {
    RosieLinuxCapture *c = (RosieLinuxCapture *)ctx;
    if (!c) return;
    const char *want = (output_name && *output_name) ? output_name : "";
    pthread_mutex_lock(&c->mu);
    bool changed = (strcmp(c->target_output, want) != 0);
    rosie_strlcpy(c->target_output, want, sizeof(c->target_output));
    if (changed && strncmp(want, "portal-virtual", 14) == 0) {
        /* Headless GNOME/KDE Portal virtual display activated or resized -> reopen PipeWire virtual node */
        if (c->portal) {
            rosie_portal_pw_capture_destroy(c->portal);
            c->portal = NULL;
        }
        c->portal_tried = false;
    }
    if (c->wl_retina && (changed || want[0] != '\0')) {
        const RosieCuRetinaBackend *rbe = rosie_cu_retina_backend();
        if (rbe && rbe->set_preferred_output) {
            rbe->set_preferred_output(c->wl_retina, want);
        }
        /* Always force immediate rebind when switching or resizing a virtual output so
         * ext-image-copy-capture reallocates its DMA-BUF at the new mode cleanly! */
        c->wl_bound_win = UINT64_MAX;
    }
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
        if (c->wl_retina) {
            if (rbe->set_paint_cursors)    rbe->set_paint_cursors(c->wl_retina, true);
            if (rbe->set_preferred_output) rbe->set_preferred_output(c->wl_retina, c->target_output);
        }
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
    c->vtable.name              = "linux-universal-capture";
    c->vtable.capture_rgba      = lcap_capture_rgba;
    c->vtable.capture_gpu       = lcap_capture_gpu;
    c->vtable.set_frame_notify  = lcap_set_frame_notify;
    c->vtable.set_target_output = lcap_set_target_output;
    c->vtable.list_windows      = lcap_list_windows;
    c->vtable.ctx               = c;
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
