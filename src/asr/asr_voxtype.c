/* Voxtype ASR backend (selected when ASR_BACKEND=voxtype in build.conf). */
#include "asr.h"

#include <gio/gio.h>
#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VoxAsrState vox_asr_parse_state(const char *s) {
    if (!s) return VOX_ASR_IDLE;
    if (g_ascii_strcasecmp(s, "recording") == 0)    return VOX_ASR_RECORDING;
    if (g_ascii_strcasecmp(s, "transcribing") == 0) return VOX_ASR_TRANSCRIBING;
    if (g_ascii_strcasecmp(s, "stopped") == 0)      return VOX_ASR_STOPPED;
    return VOX_ASR_IDLE;
}

static bool run_voxtype_cmd(const char *arg1, const char *arg2) {
    const char *argv[] = {"voxtype", arg1, arg2, NULL};
    int exit_status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL, &exit_status, NULL)) {
        return false;
    }
    return exit_status == 0;
}

static VoxAsrState voxtype_get_state(const VoxPaths *paths) {
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool voxtype_start(void)  { return run_voxtype_cmd("record", "start"); }
static bool voxtype_stop(void)   { return run_voxtype_cmd("record", "stop"); }
static bool voxtype_toggle(void) { return run_voxtype_cmd("record", "toggle"); }
static bool voxtype_cancel(void) { return run_voxtype_cmd("record", "cancel"); }

static int voxtype_max_duration(void) {
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "voxtype", "config.toml", NULL);
    g_autofree char *raw = NULL;
    if (!g_file_get_contents(path, &raw, NULL, NULL)) return 180;

    g_auto(GStrv) lines = g_strsplit(raw, "\n", -1);
    for (size_t i = 0; lines && lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (g_str_has_prefix(l, "max_duration_secs")) {
            char *eq = strchr(l, '=');
            if (eq) {
                int v = (int)strtol(eq + 1, NULL, 10);
                if (v > 0) return v;
            }
        }
    }
    return 180;
}

/* Recursively locate Voxtype's DBusMenu radio item whose label ends with "(<code>)",
 * e.g. "turkish (tr)", "english (en)", or "Auto (auto)". Returns item ID or -1.
 */
static gint32 find_dbusmenu_lang_id(GVariant *node, const char *suffix) {
    if (!node || !suffix || !*suffix) return -1;
    if (!g_variant_is_of_type(node, G_VARIANT_TYPE("(ia{sv}av)"))) return -1;

    gint32 item_id = -1;
    g_autoptr(GVariant) props    = NULL;
    g_autoptr(GVariant) children = NULL;
    g_variant_get(node, "(i@a{sv}@av)", &item_id, &props, &children);

    const char *label = NULL;
    if (props && g_variant_lookup(props, "label", "&s", &label) && label) {
        size_t llen = strlen(label);
        size_t slen = strlen(suffix);
        if (llen >= slen && g_ascii_strcasecmp(label + (llen - slen), suffix) == 0) {
            return item_id;
        }
    }

    if (children) {
        GVariantIter iter;
        GVariant *boxed = NULL;
        g_variant_iter_init(&iter, children);
        while (g_variant_iter_next(&iter, "v", &boxed)) {
            gint32 found = find_dbusmenu_lang_id(boxed, suffix);
            g_variant_unref(boxed);
            if (found >= 0) return found;
        }
    }
    return -1;
}

/* Switch Voxtype's whisper.language LIVE via its StatusNotifierItem DBusMenu (~3 ms, zero daemon
 * restart, zero Vulkan model reload, zero systemd start-limit-hit!). Falls back to config set +
 * reset-failed restart only if Voxtype was launched with --tray=false.
 */
static bool voxtype_set_language(const VoxPaths *paths, const char *lang) {
    if (!paths || !lang || !*lang) return false;

    g_autofree char *pid_path = g_build_filename(paths->dir, "pid", NULL);
    g_autofree char *pid_str  = vox_read_trimmed(pid_path);

    if (pid_str && *pid_str) {
        g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
        if (bus) {
            g_autofree char *bus_name = g_strdup_printf("org.kde.StatusNotifierItem-%s-1", pid_str);
            const char *prop_names[] = {"label", NULL};
            g_autoptr(GVariant) layout = g_dbus_connection_call_sync(
                bus,
                bus_name,
                "/MenuBar",
                "com.canonical.dbusmenu",
                "GetLayout",
                g_variant_new("(ii^as)", (gint32)0, (gint32)-1, prop_names),
                G_VARIANT_TYPE("(u(ia{sv}av))"),
                G_DBUS_CALL_FLAGS_NONE,
                1500,
                NULL,
                NULL
            );
            if (layout) {
                g_autoptr(GVariant) root_node = g_variant_get_child_value(layout, 1);
                g_autofree char *suffix = g_strdup_printf("(%s)", lang);
                gint32 item_id = find_dbusmenu_lang_id(root_node, suffix);
                if (item_id >= 0) {
                    g_autoptr(GVariant) ev_reply = g_dbus_connection_call_sync(
                        bus,
                        bus_name,
                        "/MenuBar",
                        "com.canonical.dbusmenu",
                        "Event",
                        g_variant_new("(isvu)", item_id, "clicked", g_variant_new_string(""), (guint32)0),
                        NULL,
                        G_DBUS_CALL_FLAGS_NONE,
                        1500,
                        NULL,
                        NULL
                    );
                    if (ev_reply) {
                        return true;
                    }
                }
            }
        }
    }

    /* Fallback when Voxtype runs without --tray: update config & safely revive/restart daemon. */
    g_autofree char *qlang = g_shell_quote(lang);
    g_autofree char *shell_cmd = g_strdup_printf(
        "voxtype config set whisper.language %s >/dev/null 2>&1 && "
        "systemctl --user reset-failed voxtype.service >/dev/null 2>&1; "
        "systemctl --user restart voxtype.service >/dev/null 2>&1",
        qlang
    );
    char *argv[] = {"sh", "-c", shell_cmd, NULL};
    return g_spawn_async(
        NULL, argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL
    ) == TRUE;
}

static bool voxtype_check_health(char *detail_out, size_t detail_cap) {
    g_autofree char *bin = g_find_program_in_path("voxtype");
    if (!bin) {
        snprintf(detail_out, detail_cap, "voxtype binary not found on PATH");
        return false;
    }
    g_autofree char *stdout_str = NULL;
    int status = 0;
    const char *argv[] = {"voxtype", "status", "--format", "json", NULL};
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &stdout_str, NULL, &status, NULL) || status != 0) {
        snprintf(detail_out, detail_cap, "voxtype installed (%s), daemon not responding", bin);
        return false;
    }
    snprintf(detail_out, detail_cap, "voxtype daemon reachable (%s)", bin);
    return true;
}

static const VoxAsrBackend kVoxtypeBackend = {
    .name              = "voxtype",
    .get_state         = voxtype_get_state,
    .start_recording   = voxtype_start,
    .stop_recording    = voxtype_stop,
    .toggle_recording  = voxtype_toggle,
    .cancel_recording  = voxtype_cancel,
    .max_duration_secs = voxtype_max_duration,
    .set_language      = voxtype_set_language,
    .check_health      = voxtype_check_health,
    .daemon_start      = NULL,
    .daemon_reload     = NULL,
    .daemon_stop       = NULL,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kVoxtypeBackend;
}
