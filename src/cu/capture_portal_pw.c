/* Universal XDG Desktop Portal ScreenCast + PipeWire Video Capture implementation. */
#define _POSIX_C_SOURCE 200809L
#include "cu/capture_portal_pw.h"
#include "core/rosie_base.h"

#include <gio/gio.h>
#include <gio/gunixfdlist.h>
#include <glib.h>

#ifdef ROSIE_HAS_PIPEWIRE
#include <pipewire/pipewire.h>
#include <spa/param/buffers.h>
#include <spa/param/video/format-utils.h>
#include <spa/param/video/raw.h>
#include <spa/pod/builder.h>
#include <spa/pod/iter.h>
#ifdef ROSIE_HAS_DMABUF_VAAPI
#include <drm_fourcc.h>
#endif
#endif

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SC_PORTAL_BUS   "org.freedesktop.portal.Desktop"
#define SC_PORTAL_PATH  "/org/freedesktop/portal/desktop"
#define SC_PORTAL_IFACE "org.freedesktop.portal.ScreenCast"
#define SC_REQ_IFACE    "org.freedesktop.portal.Request"
#define SC_SESS_IFACE   "org.freedesktop.portal.Session"

bool rosie_portal_pw_available(void) {
#ifndef ROSIE_HAS_PIPEWIRE
    return false;
#else
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) return false;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus, SC_PORTAL_BUS, SC_PORTAL_PATH,
        "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", SC_PORTAL_IFACE, "version"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 250, NULL, NULL
    );
    return res != NULL;
#endif
}

bool rosie_portal_pw_supports_virtual(void) {
#ifndef ROSIE_HAS_PIPEWIRE
    return false;
#else
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) return false;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus, SC_PORTAL_BUS, SC_PORTAL_PATH,
        "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", SC_PORTAL_IFACE, "AvailableSourceTypes"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 250, NULL, NULL
    );
    if (!res) return false;
    GVariant *inner = NULL;
    g_variant_get(res, "(v)", &inner);
    bool has_virt = false;
    if (inner) {
        if (g_variant_is_of_type(inner, G_VARIANT_TYPE_UINT32)) {
            has_virt = (g_variant_get_uint32(inner) & 4u) != 0u;
        }
        g_variant_unref(inner);
    }
    return has_virt;
#endif
}

#ifndef ROSIE_HAS_PIPEWIRE

RosiePortalPwCapture *rosie_portal_pw_capture_create_ex(bool prefer_virtual, int32_t pref_w,
                                                        int32_t pref_h, int32_t pref_hz) {
    (void)prefer_virtual; (void)pref_w; (void)pref_h; (void)pref_hz;
    return NULL;
}
RosiePortalPwCapture *rosie_portal_pw_capture_create(void) { return NULL; }
bool rosie_portal_pw_capture_grab_gpu(RosiePortalPwCapture *c, uint32_t timeout_ms,
                                      RosieGpuFrame *out) {
    (void)c; (void)timeout_ms; (void)out;
    return false;
}
bool rosie_portal_pw_capture_grab(RosiePortalPwCapture *c, uint32_t timeout_ms,
                                  uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                                  int32_t *stride_out) {
    (void)c; (void)timeout_ms; (void)rgba_out; (void)w_out; (void)h_out; (void)stride_out;
    return false;
}
void rosie_portal_pw_capture_set_notify(RosiePortalPwCapture *c, void (*cb)(void *ud), void *ud) {
    (void)c; (void)cb; (void)ud;
}
void rosie_portal_pw_capture_destroy(RosiePortalPwCapture *c) { (void)c; }

#else /* ROSIE_HAS_PIPEWIRE */

typedef struct {
    GMainLoop *loop;
    bool       done;
    guint32    code;
    GVariant  *results;
} PortalSyncWait;

static void on_portal_response(GDBusConnection *conn, const char *sender,
                               const char *obj_path, const char *iface,
                               const char *sig_name, GVariant *params, gpointer ud) {
    (void)conn; (void)sender; (void)obj_path; (void)iface; (void)sig_name;
    PortalSyncWait *w = (PortalSyncWait *)ud;
    if (!w || w->done) return;
    w->done = true;
    w->code = 2u;
    if (params) {
        GVariant *res = NULL;
        g_variant_get(params, "(u@a{sv})", &w->code, &res);
        w->results = res;
    }
    if (w->loop) g_main_loop_quit(w->loop);
}

static gboolean on_portal_timeout(gpointer ud) {
    PortalSyncWait *w = (PortalSyncWait *)ud;
    if (w && !w->done) {
        w->done = true;
        w->code = 2u;
        if (w->loop) g_main_loop_quit(w->loop);
    }
    return G_SOURCE_REMOVE;
}

static void build_req_path(GDBusConnection *bus, const char *token, char *out, size_t cap) {
    const char *uniq = g_dbus_connection_get_unique_name(bus);
    char sender[128] = "";
    size_t pos = 0u;
    if (uniq && uniq[0] == ':') uniq++;
    for (; uniq && *uniq && pos + 1u < sizeof(sender); uniq++) {
        sender[pos++] = (*uniq == '.') ? '_' : *uniq;
    }
    sender[pos] = '\0';
    snprintf(out, cap, "/org/freedesktop/portal/desktop/request/%s/%s", sender, token);
}

static bool portal_call_request(GDBusConnection *bus,
                                const char      *method,
                                GVariant        *args,
                                const char      *req_token,
                                guint            timeout_ms,
                                GVariant       **results_out) {
    if (results_out) *results_out = NULL;
    char req_path[256];
    build_req_path(bus, req_token, req_path, sizeof(req_path));

    GMainContext *ctx = g_main_context_new();
    g_main_context_push_thread_default(ctx);
    GMainLoop *loop = g_main_loop_new(ctx, FALSE);

    PortalSyncWait w = { .loop = loop, .done = false, .code = 2u, .results = NULL };
    guint sub = g_dbus_connection_signal_subscribe(
        bus, SC_PORTAL_BUS, SC_REQ_IFACE, "Response", req_path,
        NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_portal_response, &w, NULL
    );
    GSource *tm = g_timeout_source_new(timeout_ms);
    g_source_set_callback(tm, on_portal_timeout, &w, NULL);
    g_source_attach(tm, ctx);

    g_autoptr(GVariant) ret = g_dbus_connection_call_sync(
        bus, SC_PORTAL_BUS, SC_PORTAL_PATH, SC_PORTAL_IFACE, method,
        args, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, NULL
    );
    if (ret) {
        if (!w.done) g_main_loop_run(loop);
    }

    g_source_destroy(tm);
    g_source_unref(tm);
    if (sub) g_dbus_connection_signal_unsubscribe(bus, sub);
    g_main_loop_unref(loop);
    g_main_context_pop_thread_default(ctx);
    g_main_context_unref(ctx);

    if (w.code == 0u && w.results) {
        if (results_out) *results_out = w.results;
        else g_variant_unref(w.results);
        return true;
    }
    if (w.results) g_variant_unref(w.results);
    return false;
}

static void token_file_path(char *out, size_t cap) {
    const char *xdg = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, cap, "%s/volly/portal_screencast.token", xdg);
    else if (home && *home) snprintf(out, cap, "%s/.local/share/volly/portal_screencast.token", home);
    else snprintf(out, cap, "/tmp/rosie_portal_screencast.token");
}

static bool load_restore_token(char *out, size_t cap) {
    if (!out || cap == 0u) return false;
    out[0] = '\0';
    char path[512];
    token_file_path(path, sizeof(path));
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    size_t n = fread(out, 1u, cap - 1u, fp);
    fclose(fp);
    out[n] = '\0';
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r' || out[n - 1u] == ' ')) {
        out[--n] = '\0';
    }
    return n > 0u;
}

static void save_restore_token(const char *tok) {
    if (!tok || !*tok) return;
    char path[512];
    token_file_path(path, sizeof(path));
    g_autofree char *dir = g_path_get_dirname(path);
    if (dir) (void)g_mkdir_with_parents(dir, 0700);
    (void)rosie_fs_write_atomic(path, tok, strlen(tok));
    (void)chmod(path, 0600);
}

struct RosiePortalPwCapture {
    GDBusConnection       *bus;
    char                  *session_handle;
    int                    pw_fd;
    uint32_t               node_id;

    struct pw_thread_loop *loop;
    struct pw_context     *pw_ctx;
    struct pw_core        *core;
    struct pw_stream      *stream;
    struct spa_hook        stream_listener;
    struct spa_video_info  vid_info;
    bool                   has_format;

    pthread_mutex_t        mu;
    pthread_cond_t         cv;
    uint8_t               *rgba;
    size_t                 rgba_cap;
    int32_t                width;
    int32_t                height;
    uint64_t               frame_seq;
    bool                   stream_closed;

    /* Zero-copy DMA-BUF latest-frame slot (owned FD, closed on overwrite or destroy) */
    int                    dmabuf_fd;
    uint32_t               dmabuf_fourcc;
    uint64_t               dmabuf_modifier;
    uint32_t               dmabuf_offset;
    uint32_t               dmabuf_stride;
    bool                   has_dmabuf_modifier;
    bool                   dmabuf_logged;
    void                 (*notify_cb)(void *ud);
    void                  *notify_ud;
};

#ifndef DRM_FORMAT_XRGB8888
#define DRM_FORMAT_XRGB8888 0x34325258u /* 'XR24' == SPA_VIDEO_FORMAT_BGRx */
#define DRM_FORMAT_ARGB8888 0x34325241u /* 'AR24' == SPA_VIDEO_FORMAT_BGRA */
#define DRM_FORMAT_XBGR8888 0x34324258u /* 'XB24' == SPA_VIDEO_FORMAT_RGBx */
#define DRM_FORMAT_ABGR8888 0x34324241u /* 'AB24' == SPA_VIDEO_FORMAT_RGBA */
#endif
#ifndef DRM_FORMAT_MOD_LINEAR
#define DRM_FORMAT_MOD_LINEAR  0ULL
#endif
#ifndef DRM_FORMAT_MOD_INVALID
#define DRM_FORMAT_MOD_INVALID 0x00ffffffffffffffULL
#endif

static uint32_t spa_format_to_drm_fourcc(uint32_t spa_fmt) {
    switch (spa_fmt) {
    case SPA_VIDEO_FORMAT_BGRx: return DRM_FORMAT_XRGB8888;
    case SPA_VIDEO_FORMAT_BGRA: return DRM_FORMAT_ARGB8888;
    case SPA_VIDEO_FORMAT_RGBx: return DRM_FORMAT_XBGR8888;
    case SPA_VIDEO_FORMAT_RGBA: return DRM_FORMAT_ABGR8888;
    default:                    return 0u;
    }
}

static void release_dmabuf_frame(RosieGpuFrame *f) {
    if (!f) return;
    if (f->dmabuf_fd >= 0) {
        close(f->dmabuf_fd);
        f->dmabuf_fd = -1;
    }
}

static bool g_pw_vid_init = false;

static void convert_pixels_to_rgba(const uint8_t *src, int32_t src_stride,
                                   uint8_t *dst, int32_t w, int32_t h,
                                   uint32_t spa_fmt) {
    bool is_bgr = (spa_fmt == SPA_VIDEO_FORMAT_BGRx || spa_fmt == SPA_VIDEO_FORMAT_BGRA);
    size_t dst_stride = (size_t)w * 4u;
    if (!is_bgr) {
        for (int32_t y = 0; y < h; y++) {
            memcpy(dst + (size_t)y * dst_stride, src + (size_t)y * (size_t)src_stride, dst_stride);
        }
        return;
    }
    for (int32_t y = 0; y < h; y++) {
        const uint8_t *s = src + (size_t)y * (size_t)src_stride;
        uint8_t       *d = dst + (size_t)y * dst_stride;
        for (int32_t x = 0; x < w; x++) {
            d[0] = s[2];
            d[1] = s[1];
            d[2] = s[0];
            d[3] = 255u;
            s += 4;
            d += 4;
        }
    }
}

static void on_pw_param_changed(void *ud, uint32_t id, const struct spa_pod *param) {
    RosiePortalPwCapture *c = (RosiePortalPwCapture *)ud;
    if (!c || !param || id != SPA_PARAM_Format) return;
    if (spa_format_parse(param, &c->vid_info.media_type, &c->vid_info.media_subtype) < 0) return;
    if (c->vid_info.media_type != SPA_MEDIA_TYPE_video ||
        c->vid_info.media_subtype != SPA_MEDIA_SUBTYPE_raw) {
        return;
    }
    if (spa_format_video_raw_parse(param, &c->vid_info.info.raw) < 0) return;
    c->has_format = true;

    const struct spa_pod_prop *mod_prop =
        spa_pod_find_prop(param, NULL, SPA_FORMAT_VIDEO_modifier);
    if (mod_prop && mod_prop->value.type == SPA_TYPE_Long) {
        int64_t m = 0;
        if (spa_pod_get_long(&mod_prop->value, &m) == 0) {
            c->dmabuf_modifier     = (uint64_t)m;
            c->has_dmabuf_modifier = true;
        }
    } else {
        c->dmabuf_modifier     = DRM_FORMAT_MOD_LINEAR;
        c->has_dmabuf_modifier = false;
    }

    /* Advertise zero-copy DMA-BUF + SHM MemFd/MemPtr buffer support to PipeWire! */
    uint8_t bbuf[512];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(bbuf, sizeof(bbuf));
    int32_t data_types = (1 << SPA_DATA_DmaBuf) | (1 << SPA_DATA_MemFd) | (1 << SPA_DATA_MemPtr);
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    const struct spa_pod *bparams[1] = {
        (const struct spa_pod *)spa_pod_builder_add_object(
            &b, SPA_TYPE_OBJECT_ParamBuffers, SPA_PARAM_Buffers,
            SPA_PARAM_BUFFERS_buffers,  SPA_POD_CHOICE_RANGE_Int(4, 2, 8),
            SPA_PARAM_BUFFERS_blocks,   SPA_POD_Int(1),
            SPA_PARAM_BUFFERS_dataType, SPA_POD_CHOICE_FLAGS_Int(data_types)
        ),
    };
#pragma GCC diagnostic pop
    (void)pw_stream_update_params(c->stream, bparams, 1);
}

static void on_pw_state_changed(void *ud, enum pw_stream_state old_s,
                                enum pw_stream_state state, const char *err) {
    (void)old_s; (void)err;
    RosiePortalPwCapture *c = (RosiePortalPwCapture *)ud;
    if (!c) return;
    if (state == PW_STREAM_STATE_ERROR || state == PW_STREAM_STATE_UNCONNECTED) {
        pthread_mutex_lock(&c->mu);
        c->stream_closed = true;
        pthread_cond_broadcast(&c->cv);
        pthread_mutex_unlock(&c->mu);
    }
}

static void on_pw_process(void *ud) {
    RosiePortalPwCapture *c = (RosiePortalPwCapture *)ud;
    if (!c || !c->stream) return;

    struct pw_buffer *b = NULL;
    /* Drain queued buffers and keep ONLY the latest frame (0 bufferbloat!) */
    for (;;) {
        struct pw_buffer *next = pw_stream_dequeue_buffer(c->stream);
        if (!next) break;
        if (b) pw_stream_queue_buffer(c->stream, b);
        b = next;
    }
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (c->has_format && buf && buf->n_datas > 0u && buf->datas[0].chunk != NULL) {
        int32_t w = (int32_t)c->vid_info.info.raw.size.width;
        int32_t h = (int32_t)c->vid_info.info.raw.size.height;
        int32_t stride = buf->datas[0].chunk->stride;
        if (stride <= 0) stride = w * 4;

        /* Fast Path 1: Zero-copy GPU DMA-BUF FD (0 CPU pixel copies!) */
        if (buf->datas[0].type == SPA_DATA_DmaBuf && buf->datas[0].fd >= 0 &&
            w > 0 && h > 0 && w <= 8192 && h <= 8192) {
            uint32_t fourcc = spa_format_to_drm_fourcc(c->vid_info.info.raw.format);
            if (fourcc != 0u) {
                int dup_fd = fcntl((int)buf->datas[0].fd, F_DUPFD_CLOEXEC, 0);
                if (dup_fd >= 0) {
                    pthread_mutex_lock(&c->mu);
                    if (c->dmabuf_fd >= 0) close(c->dmabuf_fd);
                    c->dmabuf_fd     = dup_fd;
                    c->dmabuf_fourcc = fourcc;
                    c->dmabuf_offset = buf->datas[0].chunk->offset;
                    c->dmabuf_stride = (uint32_t)stride;
                    c->width         = w;
                    c->height        = h;
                    c->frame_seq++;
                    if (!c->dmabuf_logged) {
                        c->dmabuf_logged = true;
                        fprintf(stderr, "rosie-capture: PipeWire zero-copy DMA-BUF active (%dx%d, fourcc=0x%08x, mod=0x%llx)\n",
                                w, h, fourcc, (unsigned long long)c->dmabuf_modifier);
                    }
                    pthread_cond_broadcast(&c->cv);
                    void (*ncb)(void *) = c->notify_cb;
                    void  *nud          = c->notify_ud;
                    pthread_mutex_unlock(&c->mu);
                    if (ncb) ncb(nud);
                }
            }
        } else if (buf->datas[0].data != NULL && buf->datas[0].chunk->size > 0u) {
            /* Fast Path 2: CPU SHM MemFd/MemPtr fallback */
            size_t need = (size_t)w * (size_t)h * 4u;
            if (w > 0 && h > 0 && w <= 8192 && h <= 8192 &&
                buf->datas[0].chunk->size >= (uint32_t)((size_t)stride * (size_t)h)) {
                const uint8_t *src = (const uint8_t *)buf->datas[0].data + buf->datas[0].chunk->offset;
                pthread_mutex_lock(&c->mu);
                if (c->dmabuf_fd >= 0) {
                    close(c->dmabuf_fd);
                    c->dmabuf_fd = -1;
                }
                if (need > c->rgba_cap) {
                    uint8_t *nb = (uint8_t *)realloc(c->rgba, need);
                    if (nb) {
                        c->rgba     = nb;
                        c->rgba_cap = need;
                    }
                }
                bool pushed_shm = false;
                if (c->rgba && c->rgba_cap >= need) {
                    convert_pixels_to_rgba(src, stride, c->rgba, w, h, c->vid_info.info.raw.format);
                    c->width  = w;
                    c->height = h;
                    c->frame_seq++;
                    pthread_cond_broadcast(&c->cv);
                    pushed_shm = true;
                }
                void (*ncb)(void *) = pushed_shm ? c->notify_cb : NULL;
                void  *nud          = c->notify_ud;
                pthread_mutex_unlock(&c->mu);
                if (ncb) ncb(nud);
            }
        }
    }
    pw_stream_queue_buffer(c->stream, b);
}

static const struct pw_stream_events k_pw_vid_events = {
    PW_VERSION_STREAM_EVENTS,
    .state_changed = on_pw_state_changed,
    .param_changed = on_pw_param_changed,
    .process       = on_pw_process,
};

RosiePortalPwCapture *rosie_portal_pw_capture_create(void) {
    return rosie_portal_pw_capture_create_ex(false, 0, 0, 0);
}

RosiePortalPwCapture *rosie_portal_pw_capture_create_ex(bool    prefer_virtual,
                                                        int32_t pref_w,
                                                        int32_t pref_h,
                                                        int32_t pref_hz) {
    if (!rosie_portal_pw_available()) return NULL;
    bool use_virtual = prefer_virtual && rosie_portal_pw_supports_virtual();

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return NULL;

    uint32_t salt = (uint32_t)g_random_int();
    char tok_create[64], tok_sess[64], tok_sel[64], tok_start[64];
    snprintf(tok_create, sizeof(tok_create), "rosie_sc_c_%u", salt);
    snprintf(tok_sess,   sizeof(tok_sess),   "rosie_sc_s_%u", salt);
    snprintf(tok_sel,    sizeof(tok_sel),    "rosie_sc_sel_%u", salt);
    snprintf(tok_start,  sizeof(tok_start),  "rosie_sc_go_%u", salt);

    /* Step 1: CreateSession */
    GVariantBuilder opt1;
    g_variant_builder_init(&opt1, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&opt1, "{sv}", "handle_token", g_variant_new_string(tok_create));
    g_variant_builder_add(&opt1, "{sv}", "session_handle_token", g_variant_new_string(tok_sess));
    GVariant *res1 = NULL;
    if (!portal_call_request(bus, "CreateSession", g_variant_new("(a{sv})", &opt1),
                             tok_create, 4000u, &res1)) {
        g_object_unref(bus);
        return NULL;
    }
    const char *sh_str = NULL;
    if (!g_variant_lookup(res1, "session_handle", "&s", &sh_str) || !sh_str || !*sh_str) {
        g_variant_unref(res1);
        g_object_unref(bus);
        return NULL;
    }
    char *session_handle = g_strdup(sh_str);
    g_variant_unref(res1);

    /* Step 2: SelectSources (persist_mode=2 + saved restore_token so prompt appears at most once!) */
    char saved_tok[256] = "";
    bool had_tok = load_restore_token(saved_tok, sizeof(saved_tok));

    GVariantBuilder opt2;
    g_variant_builder_init(&opt2, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&opt2, "{sv}", "handle_token", g_variant_new_string(tok_sel));
    /* SourceType: 4 = VIRTUAL (GNOME Mutter / KDE Plasma 6 headless virtual monitor), 1 = MONITOR */
    g_variant_builder_add(&opt2, "{sv}", "types", g_variant_new_uint32(use_virtual ? 4u : 1u));
    g_variant_builder_add(&opt2, "{sv}", "multiple", g_variant_new_boolean(FALSE));
    g_variant_builder_add(&opt2, "{sv}", "cursor_mode", g_variant_new_uint32(2u)); /* EMBEDDED */
    g_variant_builder_add(&opt2, "{sv}", "persist_mode", g_variant_new_uint32(2u));
    if (had_tok && !use_virtual) {
        g_variant_builder_add(&opt2, "{sv}", "restore_token", g_variant_new_string(saved_tok));
    }
    GVariant *res2 = NULL;
    /* NOTE: xdg-desktop-portal-hyprland prompts the user during SelectSources (while GNOME/KDE
     * prompt during Start), so BOTH steps need the full interactive consent timeout! */
    guint interactive_timeout = had_tok ? 8000u : 60000u;
    if (!portal_call_request(bus, "SelectSources", g_variant_new("(oa{sv})", session_handle, &opt2),
                             tok_sel, interactive_timeout, &res2)) {
        g_free(session_handle);
        g_object_unref(bus);
        return NULL;
    }
    g_variant_unref(res2);

    /* Step 3: Start (interactive once on GNOME/KDE; silent thereafter via restore_token!) */
    GVariantBuilder opt3;
    g_variant_builder_init(&opt3, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&opt3, "{sv}", "handle_token", g_variant_new_string(tok_start));
    GVariant *res3 = NULL;
    if (!portal_call_request(bus, "Start", g_variant_new("(osa{sv})", session_handle, "", &opt3),
                             tok_start, interactive_timeout, &res3)) {
        g_free(session_handle);
        g_object_unref(bus);
        return NULL;
    }

    const char *new_tok = NULL;
    if (g_variant_lookup(res3, "restore_token", "&s", &new_tok) && new_tok && *new_tok) {
        save_restore_token(new_tok);
    }

    uint32_t node_id = 0u;
    GVariantIter *streams_it = NULL;
    if (g_variant_lookup(res3, "streams", "a(ua{sv})", &streams_it) && streams_it) {
        GVariant *props = NULL;
        guint32 nid = 0u;
        if (g_variant_iter_next(streams_it, "(u@a{sv})", &nid, &props)) {
            node_id = nid;
            if (props) g_variant_unref(props);
        }
        g_variant_iter_free(streams_it);
    }
    g_variant_unref(res3);
    if (node_id == 0u) {
        g_free(session_handle);
        g_object_unref(bus);
        return NULL;
    }

    /* Step 4: OpenPipeWireRemote -> authenticated PipeWire socket FD */
    GVariantBuilder opt4;
    g_variant_builder_init(&opt4, G_VARIANT_TYPE("a{sv}"));
    GUnixFDList *fd_list = NULL;
    g_autoptr(GVariant) res4 = g_dbus_connection_call_with_unix_fd_list_sync(
        bus, SC_PORTAL_BUS, SC_PORTAL_PATH, SC_PORTAL_IFACE, "OpenPipeWireRemote",
        g_variant_new("(oa{sv})", session_handle, &opt4),
        G_VARIANT_TYPE("(h)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, &fd_list, NULL, NULL
    );
    int pw_fd = -1;
    if (res4 && fd_list) {
        gint32 fd_idx = -1;
        g_variant_get(res4, "(h)", &fd_idx);
        if (fd_idx >= 0) pw_fd = g_unix_fd_list_get(fd_list, fd_idx, NULL);
    }
    if (fd_list) g_object_unref(fd_list);
    if (pw_fd < 0) {
        g_free(session_handle);
        g_object_unref(bus);
        return NULL;
    }

    /* Step 5: Connect PipeWire push video stream */
    if (!g_pw_vid_init) {
        pw_init(NULL, NULL);
        g_pw_vid_init = true;
    }
    RosiePortalPwCapture *c = (RosiePortalPwCapture *)calloc(1u, sizeof(*c));
    if (!c) {
        close(pw_fd);
        g_free(session_handle);
        g_object_unref(bus);
        return NULL;
    }
    c->bus             = bus;
    c->session_handle  = session_handle;
    c->pw_fd           = pw_fd;
    c->node_id         = node_id;
    c->dmabuf_fd       = -1;
    c->dmabuf_modifier = DRM_FORMAT_MOD_LINEAR;
    pthread_mutex_init(&c->mu, NULL);
    pthread_condattr_t cattr;
    pthread_condattr_init(&cattr);
    pthread_condattr_setclock(&cattr, CLOCK_MONOTONIC);
    pthread_cond_init(&c->cv, &cattr);
    pthread_condattr_destroy(&cattr);

    c->loop = pw_thread_loop_new("rosie-portal-pw", NULL);
    if (!c->loop) { rosie_portal_pw_capture_destroy(c); return NULL; }
    pw_thread_loop_lock(c->loop);
    c->pw_ctx = pw_context_new(pw_thread_loop_get_loop(c->loop), NULL, 0);
    if (!c->pw_ctx) {
        pw_thread_loop_unlock(c->loop);
        rosie_portal_pw_capture_destroy(c);
        return NULL;
    }
    /* PipeWire takes ownership of `pw_fd` on success! */
    c->core = pw_context_connect_fd(c->pw_ctx, c->pw_fd, NULL, 0);
    if (!c->core) {
        pw_thread_loop_unlock(c->loop);
        rosie_portal_pw_capture_destroy(c);
        return NULL;
    }
    c->pw_fd = -1;

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,     "Video",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE,     "Screen",
        PW_KEY_APP_NAME,       "rosie",
        NULL
    );
    c->stream = pw_stream_new(c->core, "rosie-screen-portal", props);
    if (!c->stream) {
        pw_thread_loop_unlock(c->loop);
        rosie_portal_pw_capture_destroy(c);
        return NULL;
    }
    pw_stream_add_listener(c->stream, &c->stream_listener, &k_pw_vid_events, c);

    uint8_t pod_buf[1536];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    uint32_t want_w  = (pref_w >= 640 && pref_w <= 3840) ? (uint32_t)pref_w : 2560u;
    uint32_t want_h  = (pref_h >= 480 && pref_h <= 2160) ? (uint32_t)pref_h : 1440u;
    uint32_t want_hz = (pref_hz >= 30 && pref_hz <= 144) ? (uint32_t)pref_hz : 60u;
    struct spa_rectangle def_size = SPA_RECTANGLE(want_w, want_h);
    struct spa_rectangle min_size = SPA_RECTANGLE(64, 64);
    struct spa_rectangle max_size = SPA_RECTANGLE(8192, 8192);
    struct spa_fraction  def_fps  = SPA_FRACTION(want_hz, 1);
    struct spa_fraction  min_fps  = SPA_FRACTION(0, 1);
    struct spa_fraction  max_fps  = SPA_FRACTION(144, 1);

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    /* Offer Format 0 with DRM modifier (enables zero-copy GPU DMA-BUF on Hyprland/KWin/Mutter)
     * and Format 1 without modifier (universal SHM MemFd fallback if DMA-BUF isn't offered). */
    const struct spa_pod *params[2] = {
        (const struct spa_pod *)spa_pod_builder_add_object(
            &b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType,    SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
                5,
                SPA_VIDEO_FORMAT_BGRx,
                SPA_VIDEO_FORMAT_BGRx,
                SPA_VIDEO_FORMAT_BGRA,
                SPA_VIDEO_FORMAT_RGBx,
                SPA_VIDEO_FORMAT_RGBA),
            SPA_FORMAT_VIDEO_modifier, SPA_POD_CHOICE_ENUM_Long(
                2,
                (int64_t)DRM_FORMAT_MOD_LINEAR,
                (int64_t)DRM_FORMAT_MOD_LINEAR),
            SPA_FORMAT_VIDEO_size,      SPA_POD_CHOICE_RANGE_Rectangle(&def_size, &min_size, &max_size),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_fps, &min_fps, &max_fps)
        ),
        (const struct spa_pod *)spa_pod_builder_add_object(
            &b, SPA_TYPE_OBJECT_Format, SPA_PARAM_EnumFormat,
            SPA_FORMAT_mediaType,    SPA_POD_Id(SPA_MEDIA_TYPE_video),
            SPA_FORMAT_mediaSubtype, SPA_POD_Id(SPA_MEDIA_SUBTYPE_raw),
            SPA_FORMAT_VIDEO_format, SPA_POD_CHOICE_ENUM_Id(
                5,
                SPA_VIDEO_FORMAT_BGRx,
                SPA_VIDEO_FORMAT_BGRx,
                SPA_VIDEO_FORMAT_BGRA,
                SPA_VIDEO_FORMAT_RGBx,
                SPA_VIDEO_FORMAT_RGBA),
            SPA_FORMAT_VIDEO_size,      SPA_POD_CHOICE_RANGE_Rectangle(&def_size, &min_size, &max_size),
            SPA_FORMAT_VIDEO_framerate, SPA_POD_CHOICE_RANGE_Fraction(&def_fps, &min_fps, &max_fps)
        ),
    };
#pragma GCC diagnostic pop

    enum pw_stream_flags sflags =
        PW_STREAM_FLAG_AUTOCONNECT |
        PW_STREAM_FLAG_MAP_BUFFERS;

    if (pw_stream_connect(c->stream, PW_DIRECTION_INPUT, c->node_id, sflags, params, 2) < 0) {
        pw_thread_loop_unlock(c->loop);
        rosie_portal_pw_capture_destroy(c);
        return NULL;
    }
    pw_thread_loop_unlock(c->loop);

    if (pw_thread_loop_start(c->loop) < 0) {
        rosie_portal_pw_capture_destroy(c);
        return NULL;
    }
    fprintf(stderr, "rosie-capture: XDG ScreenCast Portal + PipeWire push stream active (node=%u)\n",
            (unsigned)c->node_id);
    return c;
}

bool rosie_portal_pw_capture_grab_gpu(RosiePortalPwCapture *c,
                                      uint32_t              timeout_ms,
                                      RosieGpuFrame        *out) {
    if (!c || !out) return false;
    memset(out, 0, sizeof(*out));
    out->dmabuf_fd = -1;

    pthread_mutex_lock(&c->mu);
    if (c->frame_seq == 0u && !c->stream_closed && timeout_ms > 0u) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)timeout_ms * 1000000ULL;
        ts.tv_sec  += (time_t)(ns / 1000000000ULL);
        ts.tv_nsec  = (long)(ns % 1000000000ULL);
        while (c->frame_seq == 0u && !c->stream_closed) {
            if (pthread_cond_timedwait(&c->cv, &c->mu, &ts) == ETIMEDOUT) break;
        }
    }
    bool ok = false;
    if (!c->stream_closed && c->dmabuf_fd >= 0 && c->width > 0 && c->height > 0 &&
        c->dmabuf_fourcc != 0u) {
        int dup_fd = fcntl(c->dmabuf_fd, F_DUPFD_CLOEXEC, 0);
        if (dup_fd >= 0) {
            out->kind          = ROSIE_GPU_FRAME_DMABUF;
            out->width         = c->width;
            out->height        = c->height;
            out->frame_seq     = c->frame_seq;
            out->dmabuf_fd     = dup_fd;
            out->drm_fourcc    = c->dmabuf_fourcc;
            out->drm_modifier  = c->dmabuf_modifier;
            out->dmabuf_offset = c->dmabuf_offset;
            out->dmabuf_stride = c->dmabuf_stride;
            out->release       = release_dmabuf_frame;
            ok = true;
        }
    }
    pthread_mutex_unlock(&c->mu);
    return ok;
}

bool rosie_portal_pw_capture_grab(RosiePortalPwCapture *c,
                                  uint32_t              timeout_ms,
                                  uint8_t             **rgba_out,
                                  int32_t              *w_out,
                                  int32_t              *h_out,
                                  int32_t              *stride_out) {
    if (!c || !rgba_out || !w_out || !h_out || !stride_out) return false;
    *rgba_out   = NULL;
    *w_out      = 0;
    *h_out      = 0;
    *stride_out = 0;

    pthread_mutex_lock(&c->mu);
    if (c->frame_seq == 0u && !c->stream_closed && timeout_ms > 0u) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint64_t ns = (uint64_t)ts.tv_nsec + (uint64_t)timeout_ms * 1000000ULL;
        ts.tv_sec  += (time_t)(ns / 1000000000ULL);
        ts.tv_nsec  = (long)(ns % 1000000000ULL);
        while (c->frame_seq == 0u && !c->stream_closed) {
            if (pthread_cond_timedwait(&c->cv, &c->mu, &ts) == ETIMEDOUT) break;
        }
    }
    bool ok = false;
    if (!c->stream_closed && c->rgba && c->width > 0 && c->height > 0) {
        size_t bytes = (size_t)c->width * (size_t)c->height * 4u;
        uint8_t *copy = (uint8_t *)malloc(bytes);
        if (copy) {
            memcpy(copy, c->rgba, bytes);
            *rgba_out   = copy;
            *w_out      = c->width;
            *h_out      = c->height;
            *stride_out = c->width * 4;
            ok = true;
        }
    }
    pthread_mutex_unlock(&c->mu);
    return ok;
}

void rosie_portal_pw_capture_set_notify(RosiePortalPwCapture *c,
                                        void (*cb)(void *ud),
                                        void *ud) {
    if (!c) return;
    pthread_mutex_lock(&c->mu);
    c->notify_cb = cb;
    c->notify_ud = ud;
    pthread_mutex_unlock(&c->mu);
}

void rosie_portal_pw_capture_destroy(RosiePortalPwCapture *c) {
    if (!c) return;
    rosie_portal_pw_capture_set_notify(c, NULL, NULL);
    if (c->loop) {
        pw_thread_loop_stop(c->loop);
        pw_thread_loop_lock(c->loop);
        if (c->stream) {
            spa_hook_remove(&c->stream_listener);
            pw_stream_destroy(c->stream);
            c->stream = NULL;
        }
        if (c->core) {
            pw_core_disconnect(c->core);
            c->core = NULL;
        }
        if (c->pw_ctx) {
            pw_context_destroy(c->pw_ctx);
            c->pw_ctx = NULL;
        }
        pw_thread_loop_unlock(c->loop);
        pw_thread_loop_destroy(c->loop);
        c->loop = NULL;
    }
    if (c->pw_fd >= 0) {
        close(c->pw_fd);
        c->pw_fd = -1;
    }
    if (c->bus && c->session_handle) {
        g_autoptr(GVariant) r = g_dbus_connection_call_sync(
            c->bus, SC_PORTAL_BUS, c->session_handle, SC_SESS_IFACE, "Close",
            NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL
        );
        (void)r;
    }
    g_free(c->session_handle);
    if (c->bus) g_object_unref(c->bus);
    pthread_cond_destroy(&c->cv);
    pthread_mutex_destroy(&c->mu);
    if (c->dmabuf_fd >= 0) {
        close(c->dmabuf_fd);
        c->dmabuf_fd = -1;
    }
    free(c->rgba);
    free(c);
}
#endif
