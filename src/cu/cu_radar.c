/* Live Visual Tracker Debug Overlay ("CU Radar · Dev") Implementation. */
#include "cu/cu_radar.h"

#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_os_services.h"

#include <cairo.h>
#include <gdk/gdk.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);

struct RosieCuRadar {
    GtkApplication *app;
    GtkWidget      *win;
    GtkWidget      *area;
    bool            enabled;
    bool            standalone;

    pthread_t       worker;
    bool            worker_started;
    atomic_bool     stop_req;

    pthread_mutex_t mu;
    RosieCuDebugFrame latest;
    bool              has_frame;
    bool              retina_ok;
    char              backend_name[48];
    bool              zero_copy_gpu;

    guint           redraw_timer_id;
};

static void draw_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r, r, -G_PI_2, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0, G_PI_2);
    cairo_arc(cr, x + r, y + h - r, r, G_PI_2, G_PI);
    cairo_arc(cr, x + r, y + r, r, G_PI, 1.5 * G_PI);
    cairo_close_path(cr);
}

static void *radar_worker_fn(void *arg) {
    RosieCuRadar *rad = (RosieCuRadar *)arg;
    const RosieCuRetinaBackend *be = rosie_cu_retina_backend();
    if (!be || !be->create) return NULL;

    RosieCuRetina *ret = be->create();
    pthread_mutex_lock(&rad->mu);
    snprintf(rad->backend_name, sizeof(rad->backend_name), "%s", be->name ? be->name : "none");
    rad->retina_ok = (ret != NULL);
    pthread_mutex_unlock(&rad->mu);
    if (!ret) return NULL;

    if (!be->bind_target(ret, 0u)) {
        be->destroy(ret);
        pthread_mutex_lock(&rad->mu);
        rad->retina_ok = false;
        pthread_mutex_unlock(&rad->mu);
        return NULL;
    }

    RosieCuTileHash *tile_buf = (RosieCuTileHash *)calloc(ROSIE_CU_DEBUG_MAX_TILES, sizeof(RosieCuTileHash));
    RosieCuTileEngine tiles;
    memset(&tiles, 0, sizeof(tiles));
    RosieCuTracker tracker;
    rosie_cu_tracker_init(&tracker);
    bool tiles_ready = false;

    while (!atomic_load(&rad->stop_req)) {
        RosieCuFrameMeta meta;
        if (!be->acquire_tiles(ret, 66u, &meta, tile_buf, ROSIE_CU_DEBUG_MAX_TILES)) {
            g_usleep(12000u);
            continue;
        }
        if (!tiles_ready || tiles.width != meta.width || tiles.height != meta.height) {
            rosie_cu_tiles_free(&tiles);
            tiles_ready = rosie_cu_tiles_init(&tiles, meta.width, meta.height);
            rosie_cu_tracker_reset(&tracker);
        }
        if (!tiles_ready) continue;

        size_t n_tiles = (size_t)meta.grid_cols * (size_t)meta.grid_rows;
        rosie_cu_tiles_update(&tiles, &meta, tile_buf, n_tiles);
        rosie_cu_tracker_step(&tracker, &tiles, NULL, NULL, 0, meta.timestamp_us);

        RosieCuDebugFrame snap;
        rosie_cu_debug_snapshot(&tiles, &tracker, &meta, NULL, NULL, &snap);

        pthread_mutex_lock(&rad->mu);
        rad->latest = snap;
        rad->has_frame = true;
        rad->zero_copy_gpu = meta.zero_copy_gpu;
        pthread_mutex_unlock(&rad->mu);

        /* Cap capture pacing gently to ~30 Hz for low debug overhead */
        g_usleep(28000u);
    }

    rosie_cu_tiles_free(&tiles);
    free(tile_buf);
    be->destroy(ret);
    return NULL;
}

static void radar_draw(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer userdata) {
    (void)area;
    RosieCuRadar *rad = (RosieCuRadar *)userdata;
    if (!rad) return;

    /* Fully transparent base so desktop stays 100% visible underneath */
    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    RosieCuDebugFrame f;
    bool has_f = false, ok = false, gpu = false;
    char bname[48];
    pthread_mutex_lock(&rad->mu);
    f = rad->latest;
    has_f = rad->has_frame;
    ok = rad->retina_ok;
    gpu = rad->zero_copy_gpu;
    memcpy(bname, rad->backend_name, sizeof(bname));
    pthread_mutex_unlock(&rad->mu);

    if (has_f && f.width > 0 && f.height > 0 && f.cols > 0 && f.rows > 0) {
        double sx = (double)w / (double)f.width;
        double sy = (double)h / (double)f.height;
        double ts_x = (double)f.tile_size * sx;
        double ts_y = (double)f.tile_size * sy;

        /* 1. Tile Classification Grid Overlay */
        size_t n = (size_t)f.cols * (size_t)f.rows;
        if (n > ROSIE_CU_DEBUG_MAX_TILES) n = ROSIE_CU_DEBUG_MAX_TILES;
        for (size_t i = 0; i < n; i++) {
            RosieTileClass cls = (RosieTileClass)f.tile_classes[i];
            if (cls == ROSIE_TILE_STATIC) continue;
            int tx = (int)(i % (size_t)f.cols);
            int ty = (int)(i / (size_t)f.cols);
            double rx = (double)tx * ts_x;
            double ry = (double)ty * ts_y;

            switch (cls) {
                case ROSIE_TILE_CYCLIC_ANIM:
                    /* Auto-muted blinking cursors / spinners -> subtle violet */
                    cairo_set_source_rgba(cr, 0.68, 0.42, 0.96, 0.16);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    cairo_set_source_rgba(cr, 0.72, 0.48, 1.0, 0.48);
                    cairo_set_line_width(cr, 1.0);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                case ROSIE_TILE_MEDIA_STREAM:
                    /* Auto-masked videos / waveforms -> muted amber */
                    cairo_set_source_rgba(cr, 0.96, 0.66, 0.22, 0.14);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    break;
                case ROSIE_TILE_SCROLL_SHIFT:
                    /* HashME O(1) scroll match -> crisp cyan edge */
                    cairo_set_source_rgba(cr, 0.20, 0.85, 0.96, 0.12);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    break;
                case ROSIE_TILE_SEMANTIC_EVENT:
                    /* Settled real UI change -> bright emerald */
                    cairo_set_source_rgba(cr, 0.18, 0.92, 0.58, 0.22);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    cairo_set_source_rgba(cr, 0.22, 0.96, 0.64, 0.80);
                    cairo_set_line_width(cr, 1.5);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                case ROSIE_TILE_TRANSIENT:
                    /* Active motion / transient -> soft wild-rose outline */
                    cairo_set_source_rgba(cr, 0.94, 0.36, 0.48, 0.38);
                    cairo_set_line_width(cr, 1.0);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                default:
                    break;
            }
        }

        /* 2. Tracked Moving Objects (OC-SORT + Velocity Arrows + Tier-3 Occlusion Status) */
        cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        for (uint32_t i = 0; i < f.n_tracks; i++) {
            const RosieCuTrack *t = &f.tracks[i];
            if (t->state == ROSIE_TRACK_TENTATIVE && t->hits < 2u) continue;
            double bx = (t->cx - t->w * 0.5) * sx;
            double by = (t->cy - t->h * 0.5) * sy;
            double bw = t->w * sx;
            double bh = t->h * sy;

            if (t->state == ROSIE_TRACK_OCCLUDED) {
                cairo_set_source_rgba(cr, 1.0, 0.58, 0.14, 0.90);
            } else if (t->tier == ROSIE_TIER_REID) {
                cairo_set_source_rgba(cr, 0.98, 0.84, 0.24, 0.95);
            } else if (t->tier == ROSIE_TIER_HASHME) {
                cairo_set_source_rgba(cr, 0.22, 0.88, 0.98, 0.92);
            } else {
                cairo_set_source_rgba(cr, 0.22, 0.94, 0.62, 0.92);
            }

            cairo_set_line_width(cr, t->pinned ? 2.6 : 1.8);
            draw_rounded_rect(cr, bx, by, bw, bh, 6.0);
            cairo_stroke(cr);

            /* Velocity vector arrow (projected 250ms forward) */
            double speed = hypot((double)t->vx, (double)t->vy);
            if (speed > 12.0) {
                double cx = t->cx * sx;
                double cy = t->cy * sy;
                double ex = cx + t->vx * 0.25 * sx;
                double ey = cy + t->vy * 0.25 * sy;
                cairo_set_line_width(cr, 2.0);
                cairo_move_to(cr, cx, cy);
                cairo_line_to(cr, ex, ey);
                cairo_stroke(cr);
                cairo_arc(cr, ex, ey, 3.2, 0.0, 2.0 * G_PI);
                cairo_fill(cr);
            }

            /* Crisp dark label tag */
            char tag[64];
            if (t->state == ROSIE_TRACK_OCCLUDED) {
                snprintf(tag, sizeof(tag), "#%u · OCCLUDED (T3)", t->track_id);
            } else {
                snprintf(tag, sizeof(tag), "#%u · T%d · %.0fpx/s", t->track_id, (int)t->tier, speed);
            }
            cairo_text_extents_t ext;
            cairo_text_extents(cr, tag, &ext);
            double lx = bx;
            double ly = (by > 24.0) ? (by - 20.0) : (by + 4.0);
            draw_rounded_rect(cr, lx, ly, ext.width + 12.0, 17.0, 5.0);
            cairo_set_source_rgba(cr, 0.06, 0.07, 0.10, 0.84);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.95, 0.96, 0.99, 0.96);
            cairo_move_to(cr, lx + 6.0, ly + 12.5);
            cairo_show_text(cr, tag);
        }
    }

    /* 3. Smoked-Obsidian Telemetry Pill (Top-Left, Rosie visual language) */
    char hud_txt[256];
    if (!ok) {
        snprintf(hud_txt, sizeof(hud_txt), "CU Radar · Dev  |  Retina unavailable (%s)", bname);
    } else if (!has_f) {
        snprintf(hud_txt, sizeof(hud_txt), "CU Radar · Dev  |  Waiting for compositor damage (%s)...", bname);
    } else {
        snprintf(hud_txt, sizeof(hud_txt),
                 "CU Radar · Dev  |  %s %.2fms · Tiles %.2fms · Track %.2fms  |  Tracks %u · Anim %u · Media %u · Sem %u%s",
                 gpu ? "Vulkan" : "SHM-Dirty",
                 f.gpu_us / 1000.0, f.tiles_us / 1000.0, f.track_us / 1000.0,
                 f.n_tracks, f.n_cyclic, f.n_media, f.n_semantic,
                 f.scroll_detected ? " · SCROLL" : "");
    }

    cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_text_extents_t te;
    cairo_text_extents(cr, hud_txt, &te);
    double pw = te.width + 28.0;
    double ph = 32.0;
    double px = 16.0;
    double py = 16.0;

    draw_rounded_rect(cr, px, py, pw, ph, 16.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.82);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.89, 0.34, 0.43, 0.55); /* Wild Rose accent hairline */
    cairo_set_line_width(cr, 1.2);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.96, 0.97, 0.99, 0.95);
    cairo_move_to(cr, px + 14.0, py + 20.5);
    cairo_show_text(cr, hud_txt);
}

static gboolean on_radar_tick(gpointer userdata) {
    RosieCuRadar *rad = (RosieCuRadar *)userdata;
    if (!rad || !rad->enabled || !rad->area) return G_SOURCE_REMOVE;
    gtk_widget_queue_draw(rad->area);
    return G_SOURCE_CONTINUE;
}

static void apply_click_through(GtkWidget *win) {
    GtkNative *nat = GTK_NATIVE(win);
    if (!nat) return;
    GdkSurface *surf = gtk_native_get_surface(nat);
    if (!surf) return;
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surf, empty);
    cairo_region_destroy(empty);
}

static void on_radar_map(GtkWidget *win, gpointer userdata) {
    (void)userdata;
    apply_click_through(win);
}

static void radar_ensure_window(RosieCuRadar *rad) {
    if (rad->win) return;
    rad->win = rad->app ? gtk_application_window_new(rad->app) : gtk_window_new();
    gtk_window_set_decorated(GTK_WINDOW(rad->win), FALSE);
    gtk_widget_add_css_class(rad->win, "rosie-cu-radar-win");

    static bool css_loaded = false;
    if (!css_loaded) {
        GtkCssProvider *css = gtk_css_provider_new();
        gtk_css_provider_load_from_string(css,
            "window.rosie-cu-radar-win { background: transparent; box-shadow: none; }");
        gtk_style_context_add_provider_for_display(gdk_display_get_default(),
            GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        g_object_unref(css);
        css_loaded = true;
    }

    gtk_layer_init_for_window(GTK_WINDOW(rad->win));
    gtk_layer_set_namespace(GTK_WINDOW(rad->win), "rosie-cu-radar");
    gtk_layer_set_layer(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(rad->win), -1);
    gtk_layer_set_anchor(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(rad->win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);

    rad->area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(rad->area, TRUE);
    gtk_widget_set_vexpand(rad->area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(rad->area), radar_draw, rad, NULL);
    gtk_window_set_child(GTK_WINDOW(rad->win), rad->area);
    g_signal_connect(rad->win, "map", G_CALLBACK(on_radar_map), rad);
}

RosieCuRadar *rosie_cu_radar_create(void *gtk_app) {
    RosieCuRadar *rad = (RosieCuRadar *)calloc(1u, sizeof(*rad));
    if (!rad) return NULL;
    rad->app = (GtkApplication *)gtk_app;
    pthread_mutex_init(&rad->mu, NULL);
    atomic_init(&rad->stop_req, false);
    return rad;
}

void rosie_cu_radar_set_enabled(RosieCuRadar *rad, bool enabled) {
    if (!rad || rad->enabled == enabled) return;
    rad->enabled = enabled;
    if (enabled) {
        radar_ensure_window(rad);
        atomic_store(&rad->stop_req, false);
        if (!rad->worker_started) {
            if (pthread_create(&rad->worker, NULL, radar_worker_fn, rad) == 0) {
                rad->worker_started = true;
            }
        }
        gtk_widget_set_visible(rad->win, TRUE);
        apply_click_through(rad->win);
        if (rad->redraw_timer_id == 0u) {
            rad->redraw_timer_id = g_timeout_add(33u, on_radar_tick, rad);
        }
    } else {
        if (rad->redraw_timer_id) {
            g_source_remove(rad->redraw_timer_id);
            rad->redraw_timer_id = 0u;
        }
        if (rad->worker_started) {
            atomic_store(&rad->stop_req, true);
            pthread_join(rad->worker, NULL);
            rad->worker_started = false;
        }
        if (rad->win) {
            gtk_widget_set_visible(rad->win, FALSE);
        }
    }
}

void rosie_cu_radar_destroy(RosieCuRadar *rad) {
    if (!rad) return;
    rosie_cu_radar_set_enabled(rad, false);
    if (rad->win) {
        gtk_window_destroy(GTK_WINDOW(rad->win));
        rad->win = NULL;
    }
    pthread_mutex_destroy(&rad->mu);
    free(rad);
}

static void on_standalone_activate(GtkApplication *app, gpointer userdata) {
    RosieCuRadar **slot = (RosieCuRadar **)userdata;
    RosieCuRadar *rad = rosie_cu_radar_create(app);
    rad->standalone = true;
    *slot = rad;
    rosie_cu_radar_set_enabled(rad, true);
}

int rosie_cu_radar_run_standalone(void) {
    GtkApplication *app = gtk_application_new("dev.rosie.cu.radar", G_APPLICATION_NON_UNIQUE);
    RosieCuRadar *rad = NULL;
    g_signal_connect(app, "activate", G_CALLBACK(on_standalone_activate), &rad);
    int rc = g_application_run(G_APPLICATION(app), 0, NULL);
    rosie_cu_radar_destroy(rad);
    g_object_unref(app);
    return rc;
}
