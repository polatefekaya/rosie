/* Wayland active-window screen capture backend (grim + Hyprland/Sway geometry + GdkPixbuf downscale).
 *
 * Used strictly on-demand when opt-in `[llm] screen_context = true` is enabled so Gemma 4 E4B's
 * already-loaded vision encoder sees exact variable names, filenames, and contacts with 0 extra VRAM.
 */
#include "core/rosie_screen.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool query_hyprland_active_geom(char *geom_out, size_t cap) {
    if (!g_getenv("HYPRLAND_INSTANCE_SIGNATURE")) return false;
    g_autofree char *hyprctl = g_find_program_in_path("hyprctl");
    if (!hyprctl) return false;

    char *argv[] = { hyprctl, "activewindow", "-j", NULL };
    g_autofree char *out = NULL;
    int status = 0;
    if (!g_spawn_sync(NULL, argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, &status, NULL) ||
        status != 0 || !out || !*out) {
        return false;
    }

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, out, -1, NULL)) return false;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return false;
    JsonObject *obj = json_node_get_object(root);
    if (!json_object_has_member(obj, "at") || !json_object_has_member(obj, "size")) return false;

    JsonArray *at = json_object_get_array_member(obj, "at");
    JsonArray *sz = json_object_get_array_member(obj, "size");
    if (!at || !sz || json_array_get_length(at) < 2 || json_array_get_length(sz) < 2) return false;

    int x = (int)json_array_get_int_element(at, 0);
    int y = (int)json_array_get_int_element(at, 1);
    int w = (int)json_array_get_int_element(sz, 0);
    int h = (int)json_array_get_int_element(sz, 1);
    if (w < 32 || h < 32) return false;
    snprintf(geom_out, cap, "%d,%d %dx%d", x, y, w, h);
    return true;
}

static bool wayland_capture_active_window(int max_dim, RosieScreenImage *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (max_dim < 64) max_dim = 448;

    g_autofree char *grim = g_find_program_in_path("grim");
    if (!grim) return false;

    char geom[64] = "";
    bool has_geom = query_hyprland_active_geom(geom, sizeof(geom));

    g_autofree char *tmp_png = g_build_filename(g_get_user_runtime_dir(), "rosie-screen-ctx.png", NULL);
    char *argv_geom[] = { grim, "-t", "png", "-l", "0", "-g", geom, tmp_png, NULL };
    char *argv_full[] = { grim, "-t", "png", "-l", "0", tmp_png, NULL };
    int status = 0;
    bool ok = g_spawn_sync(
        NULL, has_geom ? argv_geom : argv_full, NULL,
        G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, &status, NULL
    ) && (status == 0);

    if (!ok) {
        g_unlink(tmp_png);
        return false;
    }

    g_autoptr(GdkPixbuf) pb = gdk_pixbuf_new_from_file_at_scale(tmp_png, max_dim, max_dim, TRUE, NULL);
    g_unlink(tmp_png);
    if (!pb) return false;

    int w = gdk_pixbuf_get_width(pb);
    int h = gdk_pixbuf_get_height(pb);
    int ch = gdk_pixbuf_get_n_channels(pb);
    int stride = gdk_pixbuf_get_rowstride(pb);
    const guchar *src = gdk_pixbuf_get_pixels(pb);
    if (w <= 0 || h <= 0 || ch < 3 || !src) return false;

    uint8_t *rgb = (uint8_t *)malloc((size_t)w * (size_t)h * 3U);
    if (!rgb) return false;

    for (int y = 0; y < h; y++) {
        const guchar *row = src + (size_t)y * (size_t)stride;
        uint8_t *dst = rgb + (size_t)y * (size_t)w * 3U;
        if (ch == 3) {
            memcpy(dst, row, (size_t)w * 3U);
        } else {
            for (int x = 0; x < w; x++) {
                dst[x * 3 + 0] = row[x * ch + 0];
                dst[x * 3 + 1] = row[x * ch + 1];
                dst[x * 3 + 2] = row[x * ch + 2];
            }
        }
    }

    out->rgb    = rgb;
    out->width  = w;
    out->height = h;
    return true;
}

static const RosieScreenBackend kWaylandScreenBackend = {
    .name                  = "wayland",
    .capture_active_window = wayland_capture_active_window,
};

const RosieScreenBackend *rosie_screen_backend(void) {
    return &kWaylandScreenBackend;
}
