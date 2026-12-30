/* Universal XDG Desktop Portal RemoteDesktop Input implementation (GDBus). */
#define _POSIX_C_SOURCE 200809L
#include "cu/input_portal.h"
#include "core/rosie_base.h"
#include "core/rosie_keymap.h"
#include "core/rosie_platform_parse.h"

#include <gio/gio.h>
#include <glib.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define RD_PORTAL_BUS   "org.freedesktop.portal.Desktop"
#define RD_PORTAL_PATH  "/org/freedesktop/portal/desktop"
#define RD_PORTAL_IFACE "org.freedesktop.portal.RemoteDesktop"
#define RD_SC_IFACE     "org.freedesktop.portal.ScreenCast"
#define RD_REQ_IFACE    "org.freedesktop.portal.Request"

typedef struct {
    GMainLoop *loop;
    bool       done;
    guint32    code;
    GVariant  *results;
} RdWait;

static void on_rd_resp(GDBusConnection *conn, const char *sender, const char *path,
                       const char *iface, const char *sig, GVariant *params, gpointer ud) {
    (void)conn; (void)sender; (void)path; (void)iface; (void)sig;
    RdWait *w = (RdWait *)ud;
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

static gboolean on_rd_timeout(gpointer ud) {
    RdWait *w = (RdWait *)ud;
    if (w && !w->done) {
        w->done = true;
        w->code = 2u;
        if (w->loop) g_main_loop_quit(w->loop);
    }
    return G_SOURCE_REMOVE;
}

static bool rd_call_request(GDBusConnection *bus, const char *iface, const char *method,
                            GVariant *args, const char *req_tok, guint timeout_ms,
                            GVariant **res_out) {
    if (res_out) *res_out = NULL;
    const char *uniq = g_dbus_connection_get_unique_name(bus);
    char sender[128] = "";
    size_t pos = 0u;
    if (uniq && uniq[0] == ':') uniq++;
    for (; uniq && *uniq && pos + 1u < sizeof(sender); uniq++) {
        sender[pos++] = (*uniq == '.') ? '_' : *uniq;
    }
    sender[pos] = '\0';
    char req_path[256];
    snprintf(req_path, sizeof(req_path), "/org/freedesktop/portal/desktop/request/%s/%s",
             sender, req_tok);

    GMainContext *ctx = g_main_context_new();
    g_main_context_push_thread_default(ctx);
    GMainLoop *loop = g_main_loop_new(ctx, FALSE);
    RdWait w = { .loop = loop, .done = false, .code = 2u, .results = NULL };
    guint sub = g_dbus_connection_signal_subscribe(
        bus, RD_PORTAL_BUS, RD_REQ_IFACE, "Response", req_path,
        NULL, G_DBUS_SIGNAL_FLAGS_NO_MATCH_RULE, on_rd_resp, &w, NULL
    );
    GSource *tm = g_timeout_source_new(timeout_ms);
    g_source_set_callback(tm, on_rd_timeout, &w, NULL);
    g_source_attach(tm, ctx);

    g_autoptr(GVariant) ret = g_dbus_connection_call_sync(
        bus, RD_PORTAL_BUS, RD_PORTAL_PATH, iface, method,
        args, G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 4000, NULL, NULL
    );
    if (ret && !w.done) g_main_loop_run(loop);

    g_source_destroy(tm);
    g_source_unref(tm);
    if (sub) g_dbus_connection_signal_unsubscribe(bus, sub);
    g_main_loop_unref(loop);
    g_main_context_pop_thread_default(ctx);
    g_main_context_unref(ctx);

    if (w.code == 0u && w.results) {
        if (res_out) *res_out = w.results;
        else g_variant_unref(w.results);
        return true;
    }
    if (w.results) g_variant_unref(w.results);
    return false;
}

static void rd_token_path(char *out, size_t cap) {
    const char *xdg  = getenv("XDG_DATA_HOME");
    const char *home = getenv("HOME");
    if (xdg && *xdg) snprintf(out, cap, "%s/volly/portal_remotedesktop.token", xdg);
    else if (home && *home) snprintf(out, cap, "%s/.local/share/volly/portal_remotedesktop.token", home);
    else snprintf(out, cap, "/tmp/rosie_portal_remotedesktop.token");
}

static bool rd_load_token(char *out, size_t cap) {
    out[0] = '\0';
    char path[512];
    rd_token_path(path, sizeof(path));
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    size_t n = fread(out, 1u, cap - 1u, fp);
    fclose(fp);
    out[n] = '\0';
    while (n > 0u && (out[n - 1u] == '\n' || out[n - 1u] == '\r')) out[--n] = '\0';
    return n > 0u;
}

static void rd_save_token(const char *tok) {
    if (!tok || !*tok) return;
    char path[512];
    rd_token_path(path, sizeof(path));
    g_autofree char *dir = g_path_get_dirname(path);
    if (dir) (void)g_mkdir_with_parents(dir, 0700);
    (void)rosie_fs_write_atomic(path, tok, strlen(tok));
    (void)chmod(path, 0600);
}

typedef struct {
    pthread_mutex_t  mu;
    GDBusConnection *bus;
    char            *session_handle;
    uint32_t         stream_node_id;
    int32_t          stream_w;
    int32_t          stream_h;
    uint32_t         held_btn_mask;
    bool             init_tried;
    bool             ready;
} RdState;

static RdState g_rd = { .mu = PTHREAD_MUTEX_INITIALIZER, .stream_w = 1920, .stream_h = 1080 };

bool rosie_input_portal_available(void) {
    if (!getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY")) return false;
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus, RD_PORTAL_BUS, RD_PORTAL_PATH,
        "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", RD_PORTAL_IFACE, "version"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 250, NULL, NULL
    );
    return res != NULL;
}

static bool rd_ensure_locked(void) {
    if (g_rd.ready && g_rd.bus && g_rd.session_handle) return true;
    if (g_rd.init_tried) return false;
    g_rd.init_tried = true;

    GDBusConnection *bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;

    uint32_t salt = (uint32_t)g_random_int();
    char t1[64], ts[64], t2[64], t3[64], t4[64];
    snprintf(t1, sizeof(t1), "rosie_rd_c_%u", salt);
    snprintf(ts, sizeof(ts), "rosie_rd_s_%u", salt);
    snprintf(t2, sizeof(t2), "rosie_rd_d_%u", salt);
    snprintf(t3, sizeof(t3), "rosie_rd_sc_%u", salt);
    snprintf(t4, sizeof(t4), "rosie_rd_go_%u", salt);

    GVariantBuilder o1;
    g_variant_builder_init(&o1, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o1, "{sv}", "handle_token", g_variant_new_string(t1));
    g_variant_builder_add(&o1, "{sv}", "session_handle_token", g_variant_new_string(ts));
    GVariant *r1 = NULL;
    if (!rd_call_request(bus, RD_PORTAL_IFACE, "CreateSession", g_variant_new("(a{sv})", &o1),
                         t1, 4000u, &r1)) {
        g_object_unref(bus);
        return false;
    }
    const char *sh = NULL;
    if (!g_variant_lookup(r1, "session_handle", "&s", &sh) || !sh || !*sh) {
        g_variant_unref(r1);
        g_object_unref(bus);
        return false;
    }
    char *sess = g_strdup(sh);
    g_variant_unref(r1);

    char saved_tok[256] = "";
    bool had_tok = rd_load_token(saved_tok, sizeof(saved_tok));

    /* SelectDevices: KEYBOARD (1) | POINTER (2) with persist_mode = 2 */
    GVariantBuilder o2;
    g_variant_builder_init(&o2, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o2, "{sv}", "handle_token", g_variant_new_string(t2));
    g_variant_builder_add(&o2, "{sv}", "types", g_variant_new_uint32(1u | 2u));
    g_variant_builder_add(&o2, "{sv}", "persist_mode", g_variant_new_uint32(2u));
    if (had_tok) {
        g_variant_builder_add(&o2, "{sv}", "restore_token", g_variant_new_string(saved_tok));
    }
    GVariant *r2 = NULL;
    if (!rd_call_request(bus, RD_PORTAL_IFACE, "SelectDevices",
                         g_variant_new("(oa{sv})", sess, &o2), t2, 4000u, &r2)) {
        g_free(sess);
        g_object_unref(bus);
        return false;
    }
    g_variant_unref(r2);

    /* Optional ScreenCast stream binding inside RemoteDesktop session enables NotifyPointerMotionAbsolute */
    GVariantBuilder o3;
    g_variant_builder_init(&o3, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o3, "{sv}", "handle_token", g_variant_new_string(t3));
    g_variant_builder_add(&o3, "{sv}", "types", g_variant_new_uint32(1u));
    GVariant *r3 = NULL;
    if (rd_call_request(bus, RD_SC_IFACE, "SelectSources",
                        g_variant_new("(oa{sv})", sess, &o3), t3, 3000u, &r3)) {
        g_variant_unref(r3);
    }

    GVariantBuilder o4;
    g_variant_builder_init(&o4, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&o4, "{sv}", "handle_token", g_variant_new_string(t4));
    GVariant *r4 = NULL;
    if (!rd_call_request(bus, RD_PORTAL_IFACE, "Start",
                         g_variant_new("(osa{sv})", sess, "", &o4),
                         t4, had_tok ? 8000u : 25000u, &r4)) {
        g_free(sess);
        g_object_unref(bus);
        return false;
    }

    const char *new_tok = NULL;
    if (g_variant_lookup(r4, "restore_token", "&s", &new_tok) && new_tok && *new_tok) {
        rd_save_token(new_tok);
    }
    GVariantIter *sit = NULL;
    if (g_variant_lookup(r4, "streams", "a(ua{sv})", &sit) && sit) {
        guint32 nid = 0u;
        GVariant *props = NULL;
        if (g_variant_iter_next(sit, "(u@a{sv})", &nid, &props)) {
            g_rd.stream_node_id = nid;
            if (props) {
                gint32 sw = 0, shh = 0;
                if (g_variant_lookup(props, "size", "(ii)", &sw, &shh) && sw > 0 && shh > 0) {
                    g_rd.stream_w = sw;
                    g_rd.stream_h = shh;
                }
                g_variant_unref(props);
            }
        }
        g_variant_iter_free(sit);
    }
    g_variant_unref(r4);

    g_rd.bus            = bus;
    g_rd.session_handle = sess;
    g_rd.ready          = true;
    fprintf(stderr, "rosie-input: XDG RemoteDesktop Portal active (stream=%u, %dx%d)\n",
            (unsigned)g_rd.stream_node_id, (int)g_rd.stream_w, (int)g_rd.stream_h);
    return true;
}

bool rosie_input_portal_ensure(void) {
    pthread_mutex_lock(&g_rd.mu);
    bool ok = rd_ensure_locked();
    pthread_mutex_unlock(&g_rd.mu);
    return ok;
}

static void rd_notify_async(const char *method, GVariant *args) {
    g_dbus_connection_call(
        g_rd.bus, RD_PORTAL_BUS, RD_PORTAL_PATH, RD_PORTAL_IFACE, method,
        args, NULL, G_DBUS_CALL_FLAGS_NONE, 1000, NULL, NULL, NULL
    );
}

bool rosie_input_portal_move_abs(double x, double y) {
    pthread_mutex_lock(&g_rd.mu);
    if (!rd_ensure_locked()) { pthread_mutex_unlock(&g_rd.mu); return false; }
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    rd_notify_async("NotifyPointerMotionAbsolute",
                    g_variant_new("(oa{sv}udd)", g_rd.session_handle, &opts,
                                  (guint32)g_rd.stream_node_id, x, y));
    pthread_mutex_unlock(&g_rd.mu);
    return true;
}

bool rosie_input_portal_move_norm(uint16_t x_norm, uint16_t y_norm) {
    pthread_mutex_lock(&g_rd.mu);
    if (!rd_ensure_locked()) { pthread_mutex_unlock(&g_rd.mu); return false; }
    double x = ((double)(x_norm <= 10000u ? x_norm : 10000u) / 10000.0) * (double)g_rd.stream_w;
    double y = ((double)(y_norm <= 10000u ? y_norm : 10000u) / 10000.0) * (double)g_rd.stream_h;
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    rd_notify_async("NotifyPointerMotionAbsolute",
                    g_variant_new("(oa{sv}udd)", g_rd.session_handle, &opts,
                                  (guint32)g_rd.stream_node_id, x, y));
    pthread_mutex_unlock(&g_rd.mu);
    return true;
}

bool rosie_input_portal_button(int button, bool pressed) {
    pthread_mutex_lock(&g_rd.mu);
    if (!rd_ensure_locked()) { pthread_mutex_unlock(&g_rd.mu); return false; }
    uint32_t code = rosie_keymap_button_to_evdev(button);
    uint32_t bit  = (button == 2) ? 2u : (button == 3 ? 4u : 1u);
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    rd_notify_async("NotifyPointerButton",
                    g_variant_new("(oa{sv}iu)", g_rd.session_handle, &opts,
                                  (gint32)code, pressed ? 1u : 0u));
    if (pressed) g_rd.held_btn_mask |= bit;
    else         g_rd.held_btn_mask &= ~bit;
    pthread_mutex_unlock(&g_rd.mu);
    return true;
}

bool rosie_input_portal_scroll(int32_t dx, int32_t dy) {
    pthread_mutex_lock(&g_rd.mu);
    if (!rd_ensure_locked()) { pthread_mutex_unlock(&g_rd.mu); return false; }
    if (dy != 0) {
        GVariantBuilder opts;
        g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
        rd_notify_async("NotifyPointerAxisDiscrete",
                        g_variant_new("(oa{sv}ui)", g_rd.session_handle, &opts, 0u, (gint32)dy));
    }
    if (dx != 0) {
        GVariantBuilder opts;
        g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
        rd_notify_async("NotifyPointerAxisDiscrete",
                        g_variant_new("(oa{sv}ui)", g_rd.session_handle, &opts, 1u, (gint32)dx));
    }
    pthread_mutex_unlock(&g_rd.mu);
    return true;
}

bool rosie_input_portal_keysym(uint32_t keysym, bool pressed) {
    if (keysym == 0u) return false;
    pthread_mutex_lock(&g_rd.mu);
    if (!rd_ensure_locked()) { pthread_mutex_unlock(&g_rd.mu); return false; }
    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    rd_notify_async("NotifyKeyboardKeysym",
                    g_variant_new("(oa{sv}iu)", g_rd.session_handle, &opts,
                                  (gint32)keysym, pressed ? 1u : 0u));
    pthread_mutex_unlock(&g_rd.mu);
    return true;
}

bool rosie_input_portal_type_utf8(const char *text) {
    if (!text || !*text) return true;
    if (!rosie_input_portal_ensure()) return false;
    const char *p = text;
    while (*p) {
        uint32_t cp = rosie_keymap_next_utf8(&p);
        uint32_t ks = rosie_keymap_codepoint_to_keysym(cp);
        if (ks != 0u) {
            (void)rosie_input_portal_keysym(ks, true);
            (void)rosie_input_portal_keysym(ks, false);
        }
    }
    return true;
}

bool rosie_input_portal_key_combo(const char *combo) {
    RosiePlatformKeyCombo kc;
    if (!rosie_platform_parse_key_combo(combo, &kc)) return false;
    if (!rosie_input_portal_ensure()) return false;

    uint32_t mods[4];
    int n_mods = 0;
    if (kc.ctrl)      mods[n_mods++] = ROSIE_KEYSYM_CONTROL_L;
    if (kc.alt)       mods[n_mods++] = ROSIE_KEYSYM_ALT_L;
    if (kc.shift)     mods[n_mods++] = ROSIE_KEYSYM_SHIFT_L;
    if (kc.super_key) mods[n_mods++] = ROSIE_KEYSYM_SUPER_L;

    for (int i = 0; i < n_mods; i++) (void)rosie_input_portal_keysym(mods[i], true);
    if (kc.key[0]) {
        uint32_t ks = rosie_keymap_name_to_keysym(kc.key);
        if (ks != 0u) {
            (void)rosie_input_portal_keysym(ks, true);
            (void)rosie_input_portal_keysym(ks, false);
        }
    }
    for (int i = n_mods - 1; i >= 0; i--) (void)rosie_input_portal_keysym(mods[i], false);
    return true;
}

void rosie_input_portal_release_all(void) {
    pthread_mutex_lock(&g_rd.mu);
    if (!g_rd.ready || !g_rd.bus || !g_rd.session_handle) {
        pthread_mutex_unlock(&g_rd.mu);
        return;
    }
    uint32_t held = g_rd.held_btn_mask;
    g_rd.held_btn_mask = 0u;
    pthread_mutex_unlock(&g_rd.mu);

    if (held & 1u) (void)rosie_input_portal_button(1, false);
    if (held & 2u) (void)rosie_input_portal_button(2, false);
    if (held & 4u) (void)rosie_input_portal_button(3, false);
    (void)rosie_input_portal_keysym(ROSIE_KEYSYM_CONTROL_L, false);
    (void)rosie_input_portal_keysym(ROSIE_KEYSYM_ALT_L, false);
    (void)rosie_input_portal_keysym(ROSIE_KEYSYM_SHIFT_L, false);
    (void)rosie_input_portal_keysym(ROSIE_KEYSYM_SUPER_L, false);
}
