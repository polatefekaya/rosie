/* Cross-Display-Server Linux active-window screen capture backend (Wayland + X11 + KDE/GNOME).
 *
 * Used strictly on-demand when opt-in `[llm] screen_context = true` is enabled so Gemma 4 E4B's
 * already-loaded vision encoder sees exact variable names, filenames, and contacts with 0 extra VRAM.
 */
#include "compositor/compositor.h"
#include "core/rosie_screen.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool spawn_capture_tool(char **argv) {
    int status = 0;
    return g_spawn_sync(
        NULL, argv, NULL,
        G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
        NULL, NULL, NULL, NULL, &status, NULL
    ) && (status == 0);
}

static bool wayland_capture_active_window(int max_dim, RosieScreenImage *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (max_dim < 64) max_dim = 448;

    VoxWindowContext wctx = {0};
    vox_compositor_query_active(&wctx);
    bool has_geom = (wctx.has_rect && wctx.w >= 32 && wctx.h >= 32);
    char wl_geom[64] = "";
    char x11_geom[64] = "";
    if (has_geom) {
        snprintf(wl_geom, sizeof(wl_geom), "%d,%d %dx%d", wctx.x, wctx.y, wctx.w, wctx.h);
        snprintf(x11_geom, sizeof(x11_geom), "%dx%d+%d+%d", wctx.w, wctx.h, wctx.x, wctx.y);
    }
    vox_compositor_clear(&wctx);

    g_autofree char *tmp_png = g_build_filename(g_get_user_runtime_dir(), "rosie-screen-ctx.png", NULL);
    bool ok = false;

    if (vox_compositor_is_x11()) {
        char *maim_g[]   = { "maim", "-g", x11_geom, tmp_png, NULL };
        char *maim_f[]   = { "maim", tmp_png, NULL };
        char *scrot_f[]  = { "scrot", "-o", tmp_png, NULL };
        char *import_f[] = { "import", "-window", "root", tmp_png, NULL };
        ok = (has_geom && spawn_capture_tool(maim_g)) ||
             spawn_capture_tool(maim_f) ||
             spawn_capture_tool(scrot_f) ||
             spawn_capture_tool(import_f);
    } else {
        char *grim_g[]  = { "grim", "-t", "png", "-l", "0", "-g", wl_geom, tmp_png, NULL };
        char *grim_f[]  = { "grim", "-t", "png", "-l", "0", tmp_png, NULL };
        char *spec_f[]  = { "spectacle", "-b", "-n", "-o", tmp_png, NULL };
        char *gnome_f[] = { "gnome-screenshot", "-f", tmp_png, NULL };
        ok = (has_geom && spawn_capture_tool(grim_g)) ||
             spawn_capture_tool(grim_f) ||
             spawn_capture_tool(spec_f) ||
             spawn_capture_tool(gnome_f);
    }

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
