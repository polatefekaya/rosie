/* XDG Desktop Portal GlobalShortcuts GDBus client for GNOME, KDE Plasma 6, COSMIC, etc. */
#include "shortcut_portal.h"

#include "core/rosie_shortcuts.h"

#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

#define PORTAL_BUS   "org.freedesktop.portal.Desktop"
#define PORTAL_PATH  "/org/freedesktop/portal/desktop"
#define PORTAL_IFACE "org.freedesktop.portal.GlobalShortcuts"
#define REQ_IFACE    "org.freedesktop.portal.Request"
#define SESS_IFACE   "org.freedesktop.portal.Session"

typedef struct {
    GDBusConnection *bus;
    char            *session_handle;
    guint            activated_sub_id;
    guint            req_sub_id;
    char            *pending_combos[ROSIE_SC_COUNT];
    bool             active;
} PortalState;

static PortalState g_portal = {0};

static void clear_pending_combos(void) {
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        g_clear_pointer(&g_portal.pending_combos[i], g_free);
    }
}

bool rosie_shortcut_portal_available(void) {
    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return false;
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus, PORTAL_BUS, PORTAL_PATH,
        "org.freedesktop.DBus.Properties", "Get",
        g_variant_new("(ss)", PORTAL_IFACE, "version"),
        G_VARIANT_TYPE("(v)"), G_DBUS_CALL_FLAGS_NONE, 400, NULL, NULL
    );
    return res != NULL;
}

static void on_portal_activated(
    GDBusConnection *conn,
    const char      *sender,
    const char      *obj_path,
    const char      *iface,
    const char      *sig_name,
    GVariant        *params,
    gpointer         ud
) {
    (void)conn; (void)sender; (void)obj_path; (void)iface; (void)sig_name; (void)ud;
    if (!params) return;
    const char *sess = NULL;
    const char *sc_id = NULL;
    guint64 ts = 0;
    g_autoptr(GVariant) opts = NULL;
    g_variant_get(params, "(&o&st@a{sv})", &sess, &sc_id, &ts, &opts);
    if (!sc_id || !*sc_id) return;
    if (g_portal.session_handle && sess && strcmp(sess, g_portal.session_handle) != 0) return;

    RosieShortcutId id = ROSIE_SC_MEETING_HUB;
    if (rosie_shortcut_id_from_key(sc_id, &id)) {
        const RosieShortcutMeta *meta = rosie_shortcut_meta(id);
        if (meta && meta->cli_command) {
            g_spawn_command_line_async(meta->cli_command, NULL);
        }
    }
}

static void bind_portal_shortcuts(void) {
    if (!g_portal.bus || !g_portal.session_handle) return;

    GVariantBuilder list;
    g_variant_builder_init(&list, G_VARIANT_TYPE("a(sa{sv})"));
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        const RosieShortcutMeta *meta = rosie_shortcut_meta((RosieShortcutId)i);
        const char *combo = g_portal.pending_combos[i] ? g_portal.pending_combos[i] : "";
        RosieShortcutSpec sp;
        char trig[96] = "";
        if (rosie_shortcut_parse(combo, &sp)) {
            rosie_shortcut_to_xdg(&sp, trig, sizeof(trig));
        }

        GVariantBuilder props;
        g_variant_builder_init(&props, G_VARIANT_TYPE("a{sv}"));
        g_autofree char *desc = g_strdup_printf("Rosie %s", meta->label);
        g_variant_builder_add(&props, "{sv}", "description", g_variant_new_string(desc));
        if (trig[0]) {
            g_variant_builder_add(&props, "{sv}", "preferred_trigger", g_variant_new_string(trig));
        }
        g_variant_builder_add(&list, "(sa{sv})", meta->config_key, &props);
    }

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    g_autofree char *tok = g_strdup_printf("rosie_bind_%u", (unsigned)g_random_int());
    g_variant_builder_add(&opts, "{sv}", "handle_token", g_variant_new_string(tok));

    g_dbus_connection_call(
        g_portal.bus, PORTAL_BUS, PORTAL_PATH, PORTAL_IFACE, "BindShortcuts",
        g_variant_new("(oa(sa{sv})sa{sv})", g_portal.session_handle, &list, "", &opts),
        G_VARIANT_TYPE("(o)"), G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL
    );
}

static void on_create_session_response(
    GDBusConnection *conn,
    const char      *sender,
    const char      *obj_path,
    const char      *iface,
    const char      *sig_name,
    GVariant        *params,
    gpointer         ud
) {
    (void)conn; (void)sender; (void)obj_path; (void)iface; (void)sig_name; (void)ud;
    if (g_portal.req_sub_id && g_portal.bus) {
        g_dbus_connection_signal_unsubscribe(g_portal.bus, g_portal.req_sub_id);
        g_portal.req_sub_id = 0;
    }
    if (!params) return;

    guint32 code = 1;
    g_autoptr(GVariant) results = NULL;
    g_variant_get(params, "(u@a{sv})", &code, &results);
    if (code != 0 || !results) return;

    const char *handle = NULL;
    if (!g_variant_lookup(results, "session_handle", "&s", &handle) || !handle || !*handle) return;

    g_free(g_portal.session_handle);
    g_portal.session_handle = g_strdup(handle);
    g_portal.active = true;
    bind_portal_shortcuts();
}

bool rosie_shortcut_portal_start(const VoxConfig *cfg) {
    if (!cfg) return false;
    clear_pending_combos();
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        g_portal.pending_combos[i] = g_strdup(cfg->shortcuts[i] ? cfg->shortcuts[i] : "");
    }

    if (g_portal.active && g_portal.session_handle && g_portal.bus) {
        bind_portal_shortcuts();
        return true;
    }

    if (!g_portal.bus) {
        g_portal.bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
        if (!g_portal.bus) return false;
    }

    if (!g_portal.activated_sub_id) {
        g_portal.activated_sub_id = g_dbus_connection_signal_subscribe(
            g_portal.bus, PORTAL_BUS, PORTAL_IFACE, "Activated", PORTAL_PATH,
            NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_portal_activated, NULL, NULL
        );
    }

    const char *uniq = g_dbus_connection_get_unique_name(g_portal.bus);
    if (!uniq || uniq[0] != ':') return false;
    g_autofree char *sender_san = g_strdup(uniq + 1);
    for (char *p = sender_san; *p; p++) {
        if (*p == '.') *p = '_';
    }

    g_autofree char *req_tok  = g_strdup_printf("rosie_cs_%u", (unsigned)g_random_int());
    g_autofree char *sess_tok = g_strdup_printf("rosie_sess_%u", (unsigned)g_random_int());
    g_autofree char *req_path = g_strdup_printf("/org/freedesktop/portal/desktop/request/%s/%s", sender_san, req_tok);

    if (g_portal.req_sub_id) {
        g_dbus_connection_signal_unsubscribe(g_portal.bus, g_portal.req_sub_id);
        g_portal.req_sub_id = 0;
    }
    g_portal.req_sub_id = g_dbus_connection_signal_subscribe(
        g_portal.bus, PORTAL_BUS, REQ_IFACE, "Response", req_path,
        NULL, G_DBUS_SIGNAL_FLAGS_NONE, on_create_session_response, NULL, NULL
    );

    GVariantBuilder opts;
    g_variant_builder_init(&opts, G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(&opts, "{sv}", "handle_token", g_variant_new_string(req_tok));
    g_variant_builder_add(&opts, "{sv}", "session_handle_token", g_variant_new_string(sess_tok));

    g_dbus_connection_call(
        g_portal.bus, PORTAL_BUS, PORTAL_PATH, PORTAL_IFACE, "CreateSession",
        g_variant_new("(a{sv})", &opts), G_VARIANT_TYPE("(o)"),
        G_DBUS_CALL_FLAGS_NONE, 2000, NULL, NULL, NULL
    );
    return true;
}

void rosie_shortcut_portal_stop(void) {
    if (g_portal.bus) {
        if (g_portal.req_sub_id) {
            g_dbus_connection_signal_unsubscribe(g_portal.bus, g_portal.req_sub_id);
            g_portal.req_sub_id = 0;
        }
        if (g_portal.activated_sub_id) {
            g_dbus_connection_signal_unsubscribe(g_portal.bus, g_portal.activated_sub_id);
            g_portal.activated_sub_id = 0;
        }
        if (g_portal.session_handle) {
            g_dbus_connection_call_sync(
                g_portal.bus, PORTAL_BUS, g_portal.session_handle, SESS_IFACE, "Close",
                NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 300, NULL, NULL
            );
        }
        g_clear_object(&g_portal.bus);
    }
    g_clear_pointer(&g_portal.session_handle, g_free);
    clear_pending_combos();
    g_portal.active = false;
}
