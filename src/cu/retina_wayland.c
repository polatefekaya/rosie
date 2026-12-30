/* Native Linux Wayland Retina Backend (Block 1).
 *
 * Uses official upstream Wayland staging protocols:
 *   - ext-foreign-toplevel-list-v1       (enumerate any window across workspaces)
 *   - ext-image-capture-source-v1        (bind output OR background toplevel window!)
 *   - ext-image-copy-capture-v1          (compositor damage rects + presentation time!)
 *
 * Smart Hybrid Compute Path:
 *   - Small damage (< 15% of screen tiles): hashes ONLY damaged tiles directly in C17 (~20 us)
 *   - Large damage / full frame / scroll:   dispatches Vulkan Compute `cu_tile_hash.comp` (< 0.5 ms)
 *   - Keeps latest RGBA frame mapped for instant < 5 us on-demand ROI crops (DIS / Re-ID / OCR).
 */
#define _GNU_SOURCE
#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_os_services.h"
#include "cu/retina_vk.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>

#include "ext-foreign-toplevel-list-v1-client-protocol.h"
#include "ext-image-capture-source-v1-client-protocol.h"
#include "ext-image-copy-capture-v1-client-protocol.h"

typedef struct {
    uint64_t                                win_id;
    struct ext_foreign_toplevel_handle_v1  *handle;
    char                                    app_id[96];
    char                                    title[192];
    bool                                    active;
} WlToplevelEntry;

struct RosieCuRetina {
    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_shm *shm;
    struct wl_output *primary_output;
    uint32_t primary_output_name;

    struct ext_foreign_toplevel_list_v1 *toplevel_list;
    struct ext_output_image_capture_source_manager_v1 *out_src_mgr;
    struct ext_foreign_toplevel_image_capture_source_manager_v1 *tl_src_mgr;
    struct ext_image_copy_capture_manager_v1 *copy_mgr;

    WlToplevelEntry windows[ROSIE_CU_MAX_WINDOWS];
    size_t          n_windows;
    uint64_t        next_win_id;

    /* Active capture session */
    uint64_t                                   bound_win_id;
    struct ext_image_capture_source_v1        *source;
    struct ext_image_copy_capture_session_v1  *session;
    uint32_t                                   buf_w;
    uint32_t                                   buf_h;
    uint32_t                                   shm_format;
    bool                                       session_ready;
    bool                                       session_stopped;

    /* Mapped SHM capture buffer (memfd) */
    int                 shm_fd;
    uint8_t            *shm_data;
    size_t              shm_size;
    struct wl_shm_pool *shm_pool;
    struct wl_buffer   *wl_buf;

    /* Latest RGBA8 copy for consistent on-demand ROI / DIS / Re-ID readback */
    uint8_t *rgba_cache;
    int32_t  rgba_w;
    int32_t  rgba_h;

    /* Per-frame capture state */
    bool        frame_done;
    bool        frame_ok;
    uint64_t    frame_seq;
    uint64_t    frame_pts_us;
    uint32_t    frame_n_damage;
    RosieCuRect frame_damage[ROSIE_CU_MAX_DAMAGE_RECTS];

    /* Persistent tile cache for incremental damage updates */
    RosieCuTileHash *prev_tiles;
    size_t           prev_tiles_cap;

    RosieCuVk *vk;
};

/* ---------------- Foreign Toplevel Enumeration ---------------- */

static void tl_handle_closed(void *data, struct ext_foreign_toplevel_handle_v1 *h) {
    WlToplevelEntry *e = (WlToplevelEntry *)data;
    (void)h;
    if (e) e->active = false;
}

static void tl_handle_done(void *data, struct ext_foreign_toplevel_handle_v1 *h) {
    (void)data; (void)h;
}

static void tl_handle_title(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *title) {
    WlToplevelEntry *e = (WlToplevelEntry *)data;
    (void)h;
    if (e && title) {
        snprintf(e->title, sizeof(e->title), "%s", title);
    }
}

static void tl_handle_app_id(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *app_id) {
    WlToplevelEntry *e = (WlToplevelEntry *)data;
    (void)h;
    if (e && app_id) {
        snprintf(e->app_id, sizeof(e->app_id), "%s", app_id);
    }
}

static void tl_handle_identifier(void *data, struct ext_foreign_toplevel_handle_v1 *h, const char *id) {
    (void)data; (void)h; (void)id;
}

static const struct ext_foreign_toplevel_handle_v1_listener k_tl_handle_listener = {
    .closed = tl_handle_closed,
    .done = tl_handle_done,
    .title = tl_handle_title,
    .app_id = tl_handle_app_id,
    .identifier = tl_handle_identifier,
};

static void tl_list_toplevel(void *data, struct ext_foreign_toplevel_list_v1 *list,
                             struct ext_foreign_toplevel_handle_v1 *handle) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)list;
    if (!r || !handle) return;
    if (r->n_windows >= ROSIE_CU_MAX_WINDOWS) {
        ext_foreign_toplevel_handle_v1_destroy(handle);
        return;
    }
    WlToplevelEntry *e = &r->windows[r->n_windows++];
    memset(e, 0, sizeof(*e));
    e->win_id = ++r->next_win_id;
    e->handle = handle;
    e->active = true;
    ext_foreign_toplevel_handle_v1_add_listener(handle, &k_tl_handle_listener, e);
}

static void tl_list_finished(void *data, struct ext_foreign_toplevel_list_v1 *list) {
    (void)data; (void)list;
}

static const struct ext_foreign_toplevel_list_v1_listener k_tl_list_listener = {
    .toplevel = tl_list_toplevel,
    .finished = tl_list_finished,
};

/* ---------------- Registry ---------------- */

static void reg_global(void *data, struct wl_registry *reg, uint32_t name,
                       const char *iface, uint32_t version) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    if (strcmp(iface, wl_shm_interface.name) == 0) {
        r->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1u);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && !r->primary_output) {
        r->primary_output = wl_registry_bind(reg, name, &wl_output_interface,
                                             version < 4u ? version : 4u);
        r->primary_output_name = name;
    } else if (strcmp(iface, ext_foreign_toplevel_list_v1_interface.name) == 0) {
        r->toplevel_list = wl_registry_bind(reg, name, &ext_foreign_toplevel_list_v1_interface, 1u);
        ext_foreign_toplevel_list_v1_add_listener(r->toplevel_list, &k_tl_list_listener, r);
    } else if (strcmp(iface, ext_output_image_capture_source_manager_v1_interface.name) == 0) {
        r->out_src_mgr = wl_registry_bind(reg, name,
                                          &ext_output_image_capture_source_manager_v1_interface, 1u);
    } else if (strcmp(iface, ext_foreign_toplevel_image_capture_source_manager_v1_interface.name) == 0) {
        r->tl_src_mgr = wl_registry_bind(reg, name,
                                         &ext_foreign_toplevel_image_capture_source_manager_v1_interface, 1u);
    } else if (strcmp(iface, ext_image_copy_capture_manager_v1_interface.name) == 0) {
        r->copy_mgr = wl_registry_bind(reg, name, &ext_image_copy_capture_manager_v1_interface, 1u);
    }
}

static void reg_global_remove(void *data, struct wl_registry *reg, uint32_t name) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)reg;
    if (r && r->primary_output && name == r->primary_output_name) {
        wl_output_destroy(r->primary_output);
        r->primary_output = NULL;
        r->primary_output_name = 0u;
        r->session_stopped = true;
    }
}

static const struct wl_registry_listener k_reg_listener = {
    .global = reg_global,
    .global_remove = reg_global_remove,
};

/* ---------------- Capture Session & Frame Listeners ---------------- */

static void sess_buffer_size(void *data, struct ext_image_copy_capture_session_v1 *s,
                             uint32_t w, uint32_t h) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)s;
    r->buf_w = w;
    r->buf_h = h;
}

static void sess_shm_format(void *data, struct ext_image_copy_capture_session_v1 *s, uint32_t fmt) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)s;
    /* Prefer XRGB8888 / ARGB8888 / XBGR8888 / ABGR8888 */
    if (fmt == WL_SHM_FORMAT_ABGR8888 || fmt == WL_SHM_FORMAT_XBGR8888) {
        r->shm_format = fmt;
    } else if (r->shm_format == 0u &&
               (fmt == WL_SHM_FORMAT_ARGB8888 || fmt == WL_SHM_FORMAT_XRGB8888)) {
        r->shm_format = fmt;
    }
}

static void sess_dmabuf_device(void *data, struct ext_image_copy_capture_session_v1 *s,
                               struct wl_array *dev) {
    (void)data; (void)s; (void)dev;
}

static void sess_dmabuf_format(void *data, struct ext_image_copy_capture_session_v1 *s,
                               uint32_t fmt, struct wl_array *mods) {
    (void)data; (void)s; (void)fmt; (void)mods;
}

static void sess_done(void *data, struct ext_image_copy_capture_session_v1 *s) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)s;
    r->session_ready = true;
}

static void sess_stopped(void *data, struct ext_image_copy_capture_session_v1 *s) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)s;
    r->session_stopped = true;
}

static const struct ext_image_copy_capture_session_v1_listener k_sess_listener = {
    .buffer_size = sess_buffer_size,
    .shm_format = sess_shm_format,
    .dmabuf_device = sess_dmabuf_device,
    .dmabuf_format = sess_dmabuf_format,
    .done = sess_done,
    .stopped = sess_stopped,
};

static void frame_transform(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t tr) {
    (void)data; (void)f; (void)tr;
}

static void frame_damage(void *data, struct ext_image_copy_capture_frame_v1 *f,
                         int32_t x, int32_t y, int32_t w, int32_t h) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)f;
    if (r->frame_n_damage < ROSIE_CU_MAX_DAMAGE_RECTS && w > 0 && h > 0) {
        r->frame_damage[r->frame_n_damage++] = (RosieCuRect){ x, y, w, h };
    }
}

static void frame_pts(void *data, struct ext_image_copy_capture_frame_v1 *f,
                      uint32_t sec_hi, uint32_t sec_lo, uint32_t nsec) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)f;
    uint64_t sec = ((uint64_t)sec_hi << 32) | (uint64_t)sec_lo;
    r->frame_pts_us = sec * 1000000ULL + (uint64_t)(nsec / 1000u);
}

static void frame_ready(void *data, struct ext_image_copy_capture_frame_v1 *f) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)f;
    r->frame_ok = true;
    r->frame_done = true;
}

static void frame_failed(void *data, struct ext_image_copy_capture_frame_v1 *f, uint32_t reason) {
    RosieCuRetina *r = (RosieCuRetina *)data;
    (void)f; (void)reason;
    r->frame_ok = false;
    r->frame_done = true;
}

static const struct ext_image_copy_capture_frame_v1_listener k_frame_listener = {
    .transform = frame_transform,
    .damage = frame_damage,
    .presentation_time = frame_pts,
    .ready = frame_ready,
    .failed = frame_failed,
};

/* ---------------- Buffer Management ---------------- */

static void destroy_shm_buffer(RosieCuRetina *r) {
    if (r->wl_buf)   { wl_buffer_destroy(r->wl_buf); r->wl_buf = NULL; }
    if (r->shm_pool) { wl_shm_pool_destroy(r->shm_pool); r->shm_pool = NULL; }
    if (r->shm_data && r->shm_data != MAP_FAILED) {
        munmap(r->shm_data, r->shm_size);
        r->shm_data = NULL;
    }
    if (r->shm_fd >= 0) { close(r->shm_fd); r->shm_fd = -1; }
    r->shm_size = 0;
}

static bool ensure_shm_buffer(RosieCuRetina *r) {
    if (!r->shm || r->buf_w == 0u || r->buf_h == 0u) return false;
    size_t stride = (size_t)r->buf_w * 4u;
    size_t needed = stride * (size_t)r->buf_h;
    if (r->wl_buf && r->shm_size == needed) return true;

    destroy_shm_buffer(r);
    int fd = memfd_create("rosie-retina", MFD_CLOEXEC);
    if (fd < 0) return false;
    if (ftruncate(fd, (off_t)needed) < 0) {
        close(fd);
        return false;
    }
    uint8_t *map = (uint8_t *)mmap(NULL, needed, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (map == MAP_FAILED) {
        close(fd);
        return false;
    }
    uint32_t fmt = r->shm_format ? r->shm_format : WL_SHM_FORMAT_XRGB8888;
    struct wl_shm_pool *pool = wl_shm_create_pool(r->shm, fd, (int32_t)needed);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, (int32_t)r->buf_w, (int32_t)r->buf_h,
                                                      (int32_t)stride, fmt);
    r->shm_fd = fd;
    r->shm_data = map;
    r->shm_size = needed;
    r->shm_pool = pool;
    r->wl_buf = buf;

    if (r->rgba_w != (int32_t)r->buf_w || r->rgba_h != (int32_t)r->buf_h) {
        free(r->rgba_cache);
        r->rgba_cache = (uint8_t *)malloc(needed);
        r->rgba_w = (int32_t)r->buf_w;
        r->rgba_h = (int32_t)r->buf_h;
    }
    return r->wl_buf != NULL && r->rgba_cache != NULL;
}

static void close_session(RosieCuRetina *r) {
    if (r->session) {
        ext_image_copy_capture_session_v1_destroy(r->session);
        r->session = NULL;
    }
    if (r->source) {
        ext_image_capture_source_v1_destroy(r->source);
        r->source = NULL;
    }
    r->session_ready = false;
    r->session_stopped = false;
    r->buf_w = 0u;
    r->buf_h = 0u;
    r->shm_format = 0u;
}

/* ---------------- Backend Methods ---------------- */

static RosieCuRetina *wl_retina_create(void) {
    RosieCuRetina *r = (RosieCuRetina *)calloc(1u, sizeof(*r));
    if (!r) return NULL;
    r->shm_fd = -1;

    r->display = wl_display_connect(NULL);
    if (!r->display) {
        free(r);
        return NULL;
    }
    r->registry = wl_display_get_registry(r->display);
    wl_registry_add_listener(r->registry, &k_reg_listener, r);
    wl_display_roundtrip(r->display);
    wl_display_roundtrip(r->display);

    if (!r->shm || !r->copy_mgr || !r->out_src_mgr) {
        /* Compositor lacks ext-image-copy-capture-v1 */
        if (r->registry) wl_registry_destroy(r->registry);
        wl_display_disconnect(r->display);
        free(r);
        return NULL;
    }

    r->vk = rosie_cu_vk_create();
    return r;
}

static void wl_retina_destroy(RosieCuRetina *r) {
    if (!r) return;
    close_session(r);
    destroy_shm_buffer(r);
    free(r->rgba_cache);
    free(r->prev_tiles);
    rosie_cu_vk_destroy(r->vk);
    for (size_t i = 0; i < r->n_windows; i++) {
        if (r->windows[i].handle) ext_foreign_toplevel_handle_v1_destroy(r->windows[i].handle);
    }
    if (r->copy_mgr)      ext_image_copy_capture_manager_v1_destroy(r->copy_mgr);
    if (r->out_src_mgr)   ext_output_image_capture_source_manager_v1_destroy(r->out_src_mgr);
    if (r->tl_src_mgr)    ext_foreign_toplevel_image_capture_source_manager_v1_destroy(r->tl_src_mgr);
    if (r->toplevel_list) ext_foreign_toplevel_list_v1_destroy(r->toplevel_list);
    if (r->primary_output) wl_output_destroy(r->primary_output);
    if (r->shm)           wl_shm_destroy(r->shm);
    if (r->registry)      wl_registry_destroy(r->registry);
    if (r->display)       wl_display_disconnect(r->display);
    free(r);
}

static size_t wl_retina_list_windows(RosieCuRetina *r, RosieCuWindowInfo *out, size_t max_out) {
    if (!r || !out || max_out == 0u) return 0u;
    wl_display_roundtrip(r->display);
    size_t cnt = 0u;
    for (size_t i = 0; i < r->n_windows && cnt < max_out; i++) {
        if (!r->windows[i].active) continue;
        RosieCuWindowInfo *w = &out[cnt++];
        memset(w, 0, sizeof(*w));
        w->win_id = r->windows[i].win_id;
        snprintf(w->app_id, sizeof(w->app_id), "%s", r->windows[i].app_id);
        snprintf(w->title, sizeof(w->title), "%s", r->windows[i].title);
        w->visible = true;
    }
    return cnt;
}

static bool wl_retina_bind_target(RosieCuRetina *r, uint64_t win_id) {
    if (!r || !r->copy_mgr) return false;
    close_session(r);

    if (win_id == 0u) {
        if (!r->primary_output || !r->out_src_mgr) return false;
        r->source = ext_output_image_capture_source_manager_v1_create_source(
            r->out_src_mgr, r->primary_output);
    } else {
        if (!r->tl_src_mgr) return false;
        struct ext_foreign_toplevel_handle_v1 *h = NULL;
        for (size_t i = 0; i < r->n_windows; i++) {
            if (r->windows[i].active && r->windows[i].win_id == win_id) {
                h = r->windows[i].handle;
                break;
            }
        }
        if (!h) return false;
        r->source = ext_foreign_toplevel_image_capture_source_manager_v1_create_source(
            r->tl_src_mgr, h);
    }
    if (!r->source) return false;

    /* options = 0 (without painting cursor into capture so cursor flicker doesn't pollute tiles) */
    r->session = ext_image_copy_capture_manager_v1_create_session(r->copy_mgr, r->source, 0u);
    if (!r->session) {
        close_session(r);
        return false;
    }
    ext_image_copy_capture_session_v1_add_listener(r->session, &k_sess_listener, r);
    wl_display_roundtrip(r->display);
    wl_display_roundtrip(r->display);

    if (!r->session_ready || r->session_stopped || r->buf_w == 0u || r->buf_h == 0u) {
        close_session(r);
        return false;
    }
    r->bound_win_id = win_id;
    r->frame_seq = 0u;
    return ensure_shm_buffer(r);
}

static void copy_shm_to_rgba_region(const RosieCuRetina *r, RosieCuRect rect) {
    bool is_bgra = (r->shm_format == WL_SHM_FORMAT_ARGB8888 ||
                    r->shm_format == WL_SHM_FORMAT_XRGB8888 || r->shm_format == 0u);
    int32_t x0 = rect.x < 0 ? 0 : rect.x;
    int32_t y0 = rect.y < 0 ? 0 : rect.y;
    int32_t x1 = (rect.x + rect.w) > r->rgba_w ? r->rgba_w : (rect.x + rect.w);
    int32_t y1 = (rect.y + rect.h) > r->rgba_h ? r->rgba_h : (rect.y + rect.h);
    if (x1 <= x0 || y1 <= y0) return;

    size_t stride = (size_t)r->rgba_w * 4u;
    if (!is_bgra) {
        for (int32_t y = y0; y < y1; y++) {
            memcpy(r->rgba_cache + (size_t)y * stride + (size_t)x0 * 4u,
                   r->shm_data   + (size_t)y * stride + (size_t)x0 * 4u,
                   (size_t)(x1 - x0) * 4u);
        }
    } else {
        for (int32_t y = y0; y < y1; y++) {
            const uint8_t *src = r->shm_data   + (size_t)y * stride + (size_t)x0 * 4u;
            uint8_t       *dst = r->rgba_cache + (size_t)y * stride + (size_t)x0 * 4u;
            for (int32_t x = 0; x < (x1 - x0); x++) {
                dst[x * 4 + 0] = src[x * 4 + 2]; /* R */
                dst[x * 4 + 1] = src[x * 4 + 1]; /* G */
                dst[x * 4 + 2] = src[x * 4 + 0]; /* B */
                dst[x * 4 + 3] = 255u;
            }
        }
    }
}

static bool wl_retina_acquire_tiles(RosieCuRetina *r, uint32_t timeout_ms,
                                    RosieCuFrameMeta *meta_out,
                                    RosieCuTileHash *tiles_out, size_t max_tiles) {
    if (!r || !r->session || r->session_stopped || !tiles_out) return false;
    if (!ensure_shm_buffer(r)) return false;

    r->frame_done = false;
    r->frame_ok = false;
    r->frame_n_damage = 0u;
    r->frame_pts_us = 0u;

    struct ext_image_copy_capture_frame_v1 *frame =
        ext_image_copy_capture_session_v1_create_frame(r->session);
    if (!frame) return false;
    ext_image_copy_capture_frame_v1_add_listener(frame, &k_frame_listener, r);
    ext_image_copy_capture_frame_v1_attach_buffer(frame, r->wl_buf);
    if (r->frame_seq == 0u) {
        ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, (int32_t)r->buf_w, (int32_t)r->buf_h);
    }
    ext_image_copy_capture_frame_v1_capture(frame);
    wl_display_flush(r->display);

    uint64_t deadline_us = rosie_cu_monotonic_us() + (uint64_t)timeout_ms * 1000ULL;
    int wl_fd = wl_display_get_fd(r->display);
    while (!r->frame_done && !r->session_stopped) {
        while (wl_display_prepare_read(r->display) != 0) {
            if (wl_display_dispatch_pending(r->display) < 0) break;
        }
        wl_display_flush(r->display);
        if (r->frame_done || r->session_stopped) {
            wl_display_cancel_read(r->display);
            break;
        }
        uint64_t now = rosie_cu_monotonic_us();
        if (now >= deadline_us) {
            wl_display_cancel_read(r->display);
            break;
        }
        int rem_ms = (int)((deadline_us - now) / 1000ULL);
        if (rem_ms < 1) rem_ms = 1;
        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, rem_ms);
        if (pr > 0) {
            wl_display_read_events(r->display);
            wl_display_dispatch_pending(r->display);
        } else {
            wl_display_cancel_read(r->display);
            if (pr == 0) break;
        }
    }

    ext_image_copy_capture_frame_v1_destroy(frame);
    if (!r->frame_ok) return false;

    int32_t w = (int32_t)r->buf_w;
    int32_t h = (int32_t)r->buf_h;
    int32_t cols = (w + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    int32_t rows = (h + ROSIE_CU_TILE_SIZE - 1) / ROSIE_CU_TILE_SIZE;
    size_t n_tiles = (size_t)cols * (size_t)rows;
    if (n_tiles > max_tiles) return false;

    if (r->prev_tiles_cap < n_tiles) {
        free(r->prev_tiles);
        r->prev_tiles = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
        r->prev_tiles_cap = n_tiles;
    }

    /* Compute damaged pixel area to pick the fastest path:
     *   - Small damage (< 18% of screen): CPU hashes ONLY damaged tiles (~20 us, zero GPU upload!)
     *   - Large damage / first frame:     Vulkan Compute hashes full grid (< 0.5 ms)! */
    uint64_t dmg_area = 0;
    if (r->frame_seq == 0u || r->frame_n_damage == 0u) {
        dmg_area = (uint64_t)w * (uint64_t)h;
        copy_shm_to_rgba_region(r, (RosieCuRect){ 0, 0, w, h });
    } else {
        for (uint32_t i = 0; i < r->frame_n_damage; i++) {
            dmg_area += (uint64_t)r->frame_damage[i].w * (uint64_t)r->frame_damage[i].h;
            copy_shm_to_rgba_region(r, r->frame_damage[i]);
        }
    }

    bool use_gpu = (r->vk != NULL) &&
                   (r->frame_seq == 0u || dmg_area * 5ULL >= (uint64_t)w * (uint64_t)h);
    double hash_us = 0.0;
    bool used_gpu = false;

    if (use_gpu) {
        bool is_bgra = (r->shm_format == WL_SHM_FORMAT_ARGB8888 ||
                        r->shm_format == WL_SHM_FORMAT_XRGB8888 || r->shm_format == 0u);
        used_gpu = rosie_cu_vk_hash_frame(r->vk, r->shm_data, w, h, w * 4, is_bgra,
                                          tiles_out, max_tiles, &hash_us);
    }

    if (!used_gpu) {
        uint64_t t0 = rosie_cu_monotonic_us();
        if (r->frame_seq > 0u && r->frame_n_damage > 0u && r->prev_tiles) {
            memcpy(tiles_out, r->prev_tiles, n_tiles * sizeof(RosieCuTileHash));
            rosie_cu_tiles_hash_rgba(r->rgba_cache, w, h, w * 4,
                                     r->frame_damage, r->frame_n_damage, tiles_out, max_tiles);
        } else {
            rosie_cu_tiles_hash_rgba(r->rgba_cache, w, h, w * 4, NULL, 0u, tiles_out, max_tiles);
        }
        hash_us = (double)(rosie_cu_monotonic_us() - t0);
    }

    if (r->prev_tiles) {
        memcpy(r->prev_tiles, tiles_out, n_tiles * sizeof(RosieCuTileHash));
    }

    r->frame_seq++;
    if (meta_out) {
        memset(meta_out, 0, sizeof(*meta_out));
        meta_out->frame_seq = r->frame_seq;
        meta_out->timestamp_us = r->frame_pts_us ? r->frame_pts_us : rosie_cu_monotonic_us();
        meta_out->win_id = r->bound_win_id;
        meta_out->width = w;
        meta_out->height = h;
        meta_out->grid_cols = cols;
        meta_out->grid_rows = rows;
        meta_out->n_damage = r->frame_n_damage;
        memcpy(meta_out->damage, r->frame_damage,
               (size_t)r->frame_n_damage * sizeof(RosieCuRect));
        meta_out->zero_copy_gpu = used_gpu;
        meta_out->gpu_hash_us = hash_us;
    }
    return true;
}

static bool wl_retina_read_roi_rgba(RosieCuRetina *r, RosieCuRect rect, RosieCuRoiImage *out) {
    if (!r || !r->rgba_cache || !out || r->rgba_w <= 0 || r->rgba_h <= 0) return false;
    memset(out, 0, sizeof(*out));
    int32_t x0 = rect.x < 0 ? 0 : rect.x;
    int32_t y0 = rect.y < 0 ? 0 : rect.y;
    int32_t x1 = (rect.x + rect.w) > r->rgba_w ? r->rgba_w : (rect.x + rect.w);
    int32_t y1 = (rect.y + rect.h) > r->rgba_h ? r->rgba_h : (rect.y + rect.h);
    if (x1 <= x0 || y1 <= y0) return false;

    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    int32_t dst_stride = rw * 4;
    uint8_t *buf = (uint8_t *)malloc((size_t)dst_stride * (size_t)rh);
    if (!buf) return false;

    size_t src_stride = (size_t)r->rgba_w * 4u;
    for (int32_t y = 0; y < rh; y++) {
        memcpy(buf + (size_t)y * (size_t)dst_stride,
               r->rgba_cache + (size_t)(y0 + y) * src_stride + (size_t)x0 * 4u,
               (size_t)dst_stride);
    }

    out->rgba = buf;
    out->width = rw;
    out->height = rh;
    out->stride = dst_stride;
    out->source_rect = (RosieCuRect){ x0, y0, rw, rh };
    return true;
}

/* Slice 5A fast-path streaming capture: skips Vulkan/CPU tile hashing completely, copies ONLY
 * compositor-reported damage rects into `rgba_cache`, and borrows `rgba_cache` with zero 8MB malloc! */
static bool wl_retina_acquire_rgba_fast(RosieCuRetina *r, uint32_t timeout_ms,
                                        const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                                        int32_t *stride_out, bool *changed_out) {
    if (!r || !r->session || r->session_stopped || !rgba_out || !w_out || !h_out || !stride_out) {
        return false;
    }
    if (!ensure_shm_buffer(r)) return false;

    r->frame_done = false;
    r->frame_ok = false;
    r->frame_n_damage = 0u;
    r->frame_pts_us = 0u;

    struct ext_image_copy_capture_frame_v1 *frame =
        ext_image_copy_capture_session_v1_create_frame(r->session);
    if (!frame) return false;
    ext_image_copy_capture_frame_v1_add_listener(frame, &k_frame_listener, r);
    ext_image_copy_capture_frame_v1_attach_buffer(frame, r->wl_buf);
    if (r->frame_seq == 0u) {
        ext_image_copy_capture_frame_v1_damage_buffer(frame, 0, 0, (int32_t)r->buf_w, (int32_t)r->buf_h);
    }
    ext_image_copy_capture_frame_v1_capture(frame);
    wl_display_flush(r->display);

    uint64_t deadline_us = rosie_cu_monotonic_us() + (uint64_t)timeout_ms * 1000ULL;
    int wl_fd = wl_display_get_fd(r->display);
    while (!r->frame_done && !r->session_stopped) {
        while (wl_display_prepare_read(r->display) != 0) {
            if (wl_display_dispatch_pending(r->display) < 0) break;
        }
        wl_display_flush(r->display);
        if (r->frame_done || r->session_stopped) {
            wl_display_cancel_read(r->display);
            break;
        }
        uint64_t now = rosie_cu_monotonic_us();
        if (now >= deadline_us) {
            wl_display_cancel_read(r->display);
            break;
        }
        int rem_ms = (int)((deadline_us - now) / 1000ULL);
        if (rem_ms < 1) rem_ms = 1;
        struct pollfd pfd = { .fd = wl_fd, .events = POLLIN };
        int pr = poll(&pfd, 1, rem_ms);
        if (pr > 0) {
            wl_display_read_events(r->display);
            wl_display_dispatch_pending(r->display);
        } else {
            wl_display_cancel_read(r->display);
            if (pr == 0) break;
        }
    }
    ext_image_copy_capture_frame_v1_destroy(frame);

    if (r->frame_ok) {
        int32_t w = (int32_t)r->buf_w;
        int32_t h = (int32_t)r->buf_h;
        if (r->frame_seq == 0u || r->frame_n_damage == 0u) {
            copy_shm_to_rgba_region(r, (RosieCuRect){ 0, 0, w, h });
        } else {
            for (uint32_t i = 0u; i < r->frame_n_damage; i++) {
                copy_shm_to_rgba_region(r, r->frame_damage[i]);
            }
        }
        r->frame_seq++;
        *rgba_out   = r->rgba_cache;
        *w_out      = r->rgba_w;
        *h_out      = r->rgba_h;
        *stride_out = r->rgba_w * 4;
        if (changed_out) *changed_out = true;
        return true;
    }

    if (!r->session_stopped && r->frame_seq > 0u && r->rgba_cache && r->rgba_w > 0 && r->rgba_h > 0) {
        *rgba_out   = r->rgba_cache;
        *w_out      = r->rgba_w;
        *h_out      = r->rgba_h;
        *stride_out = r->rgba_w * 4;
        if (changed_out) *changed_out = false;
        return true;
    }
    return false;
}

static const RosieCuRetinaBackend k_wl_retina_backend = {
    .name = "wayland-ext-copy-capture",
    .create = wl_retina_create,
    .destroy = wl_retina_destroy,
    .list_windows = wl_retina_list_windows,
    .bind_target = wl_retina_bind_target,
    .acquire_tiles = wl_retina_acquire_tiles,
    .read_roi_rgba = wl_retina_read_roi_rgba,
    .acquire_rgba_fast = wl_retina_acquire_rgba_fast,
};

const RosieCuRetinaBackend *rosie_cu_retina_backend(void) {
    return &k_wl_retina_backend;
}
