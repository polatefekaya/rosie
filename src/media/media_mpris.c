/* Native Linux D-Bus MPRIS2 implementation of volly_media.h (zero subprocesses, zero forks).
 *
 * Works with Firefox, Chrome/Chromium/Brave/Zen (YouTube, Twitch, etc.), Spotify, VLC,
 * MPV (with mpris script), Cider, Rhythmbox, and any org.mpris.MediaPlayer2.* player.
 * Never blindly toggles PlayPause — queries PlaybackStatus == "Playing" first, calls
 * explicit Pause(), remembers exact D-Bus names, and calls explicit Play() only on those!
 */
#include "core/volly_media.h"

#include <gio/gio.h>
#include <glib.h>
#include <string.h>

#define MPRIS_PREFIX     "org.mpris.MediaPlayer2."
#define MPRIS_PATH       "/org/mpris/MediaPlayer2"
#define MPRIS_PLAYER_IF  "org.mpris.MediaPlayer2.Player"
#define DBUS_PROPS_IF    "org.freedesktop.DBus.Properties"
#define DBUS_TIMEOUT_MS  250

static GPtrArray *g_paused_bus_names = NULL;

static void ensure_list(void) {
    if (!g_paused_bus_names) {
        g_paused_bus_names = g_ptr_array_new_with_free_func(g_free);
    }
}

static char *mpris_get_playback_status(GDBusConnection *bus, const char *dest) {
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus,
        dest,
        MPRIS_PATH,
        DBUS_PROPS_IF,
        "Get",
        g_variant_new("(ss)", MPRIS_PLAYER_IF, "PlaybackStatus"),
        G_VARIANT_TYPE("(v)"),
        G_DBUS_CALL_FLAGS_NONE,
        DBUS_TIMEOUT_MS,
        NULL,
        NULL
    );
    if (!res) return NULL;
    g_autoptr(GVariant) inner = NULL;
    g_variant_get(res, "(v)", &inner);
    if (!inner || !g_variant_is_of_type(inner, G_VARIANT_TYPE_STRING)) return NULL;
    return g_strdup(g_variant_get_string(inner, NULL));
}

static bool mpris_call_method(GDBusConnection *bus, const char *dest, const char *method) {
    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus,
        dest,
        MPRIS_PATH,
        MPRIS_PLAYER_IF,
        method,
        NULL,
        NULL,
        G_DBUS_CALL_FLAGS_NONE,
        DBUS_TIMEOUT_MS,
        NULL,
        NULL
    );
    return res != NULL;
}

int volly_media_pause_if_playing(void) {
    ensure_list();
    /* If already tracking paused players (e.g. pause->resume dictation), keep original list intact! */
    if (g_paused_bus_names->len > 0) {
        return (int)g_paused_bus_names->len;
    }

    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (!bus) return 0;

    g_autoptr(GVariant) res = g_dbus_connection_call_sync(
        bus,
        "org.freedesktop.DBus",
        "/org/freedesktop/DBus",
        "org.freedesktop.DBus",
        "ListNames",
        NULL,
        G_VARIANT_TYPE("(as)"),
        G_DBUS_CALL_FLAGS_NONE,
        DBUS_TIMEOUT_MS,
        NULL,
        NULL
    );
    if (!res) return 0;

    g_autoptr(GVariantIter) iter = NULL;
    g_variant_get(res, "(as)", &iter);
    const char *name = NULL;
    int paused_count = 0;

    while (g_variant_iter_next(iter, "&s", &name)) {
        if (!name || !g_str_has_prefix(name, MPRIS_PREFIX)) continue;

        g_autofree char *status = mpris_get_playback_status(bus, name);
        if (status && g_strcmp0(status, "Playing") == 0) {
            if (mpris_call_method(bus, name, "Pause")) {
                g_ptr_array_add(g_paused_bus_names, g_strdup(name));
                paused_count++;
            }
        }
    }
    return paused_count;
}

void volly_media_resume_paused(void) {
    if (!g_paused_bus_names || g_paused_bus_names->len == 0) return;

    g_autoptr(GDBusConnection) bus = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL);
    if (bus) {
        for (guint i = 0; i < g_paused_bus_names->len; i++) {
            const char *dest = (const char *)g_ptr_array_index(g_paused_bus_names, i);
            if (!dest) continue;
            /* Only resume if the player is still paused (respect if user already resumed/stopped it). */
            g_autofree char *status = mpris_get_playback_status(bus, dest);
            if (status && g_strcmp0(status, "Paused") == 0) {
                mpris_call_method(bus, dest, "Play");
            }
        }
    }
    g_ptr_array_set_size(g_paused_bus_names, 0);
}

void volly_media_reset(void) {
    if (g_paused_bus_names) {
        g_ptr_array_unref(g_paused_bus_names);
        g_paused_bus_names = NULL;
    }
}
