/* Live Visual Tracker & Scene Graph Debug Overlay ("CU Radar · Dev") Implementation. */
#include "cu/cu_radar.h"

#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_cu_scene.h"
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

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);
extern const RosieCuA11yBackend   *rosie_cu_a11y_backend(void);

struct RosieCuRadar {
    GtkApplication *app;
    GtkWidget      *win;
    GtkWidget      *area;
    bool            enabled;
    bool            standalone;

    pthread_t       worker;
    bool            worker_started;
    atomic_bool     stop_req;

    pthread_mutex_t   mu;
    RosieCuDebugFrame latest;
    RosieSceneGraph   scene;
    bool              has_frame;
    bool              retina_ok;
    char              backend_name[48];
    bool              zero_copy_gpu;

    guint             redraw_timer_id;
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

/* Shared pixel-exact Cairo renderer used by BOTH the live Wayland HUD and PNG debug snapshots. */
static void radar_render_layers(cairo_t *cr, int w, int h,
                                const RosieCuDebugFrame *f,
                                const RosieSceneGraph *scene,
                                bool has_f, bool ok, bool gpu, const char *bname) {
    if (has_f && f && f->width > 0 && f->height > 0 && f->cols > 0 && f->rows > 0) {
        double sx = (double)w / (double)f->width;
        double sy = (double)h / (double)f->height;
        double ts_x = (double)f->tile_size * sx;
        double ts_y = (double)f->tile_size * sy;

        /* 1. Tile Classification Grid Overlay */
        size_t n = (size_t)f->cols * (size_t)f->rows;
        if (n > ROSIE_CU_DEBUG_MAX_TILES) n = ROSIE_CU_DEBUG_MAX_TILES;
        for (size_t i = 0; i < n; i++) {
            RosieTileClass cls = (RosieTileClass)f->tile_classes[i];
            if (cls == ROSIE_TILE_STATIC) continue;
            int tx = (int)(i % (size_t)f->cols);
            int ty = (int)(i / (size_t)f->cols);
            double rx = (double)tx * ts_x;
            double ry = (double)ty * ts_y;

            switch (cls) {
                case ROSIE_TILE_CYCLIC_ANIM:
                    cairo_set_source_rgba(cr, 0.68, 0.42, 0.96, 0.22);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    cairo_set_source_rgba(cr, 0.74, 0.50, 1.0, 0.65);
                    cairo_set_line_width(cr, 1.2);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                case ROSIE_TILE_MEDIA_STREAM:
                    cairo_set_source_rgba(cr, 0.96, 0.66, 0.22, 0.18);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    cairo_set_source_rgba(cr, 0.98, 0.70, 0.26, 0.42);
                    cairo_set_line_width(cr, 1.0);
                    cairo_move_to(cr, rx + 2.0, ry + ts_y - 2.0);
                    cairo_line_to(cr, rx + ts_x - 2.0, ry + 2.0);
                    cairo_stroke(cr);
                    break;
                case ROSIE_TILE_SCROLL_SHIFT:
                    cairo_set_source_rgba(cr, 0.20, 0.85, 0.96, 0.14);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    break;
                case ROSIE_TILE_SEMANTIC_EVENT:
                    cairo_set_source_rgba(cr, 0.18, 0.92, 0.58, 0.26);
                    cairo_rectangle(cr, rx + 1.0, ry + 1.0, ts_x - 2.0, ts_y - 2.0);
                    cairo_fill(cr);
                    cairo_set_source_rgba(cr, 0.22, 0.98, 0.64, 0.88);
                    cairo_set_line_width(cr, 1.6);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                case ROSIE_TILE_TRANSIENT:
                    cairo_set_source_rgba(cr, 0.94, 0.36, 0.48, 0.42);
                    cairo_set_line_width(cr, 1.1);
                    cairo_rectangle(cr, rx + 1.5, ry + 1.5, ts_x - 3.0, ts_y - 3.0);
                    cairo_stroke(cr);
                    break;
                default:
                    break;
            }
        }

        /* 2. Universal Scene Graph Set-of-Mark Nodes (`[1]..[N]`) */
        if (scene && scene->n_nodes > 0u) {
            cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
            cairo_set_font_size(cr, 11.0);
            for (uint32_t i = 0; i < scene->n_nodes; i++) {
                const RosieSceneNode *sn = &scene->nodes[i];
                if (sn->role == ROSIE_ROLE_VISUAL_BLOB && sn->label[0] == '\0') continue;
                double bx = sn->rect.x * sx, by = sn->rect.y * sy;
                double bw = sn->rect.w * sx, bh = sn->rect.h * sy;
                bool is_sel = (sn->state_flags & ROSIE_UI_STATE_SELECTED) != 0u;

                if (is_sel) cairo_set_source_rgba(cr, 0.96, 0.40, 0.54, 0.92);
                else        cairo_set_source_rgba(cr, 0.30, 0.78, 0.98, 0.72);
                cairo_set_line_width(cr, is_sel ? 2.2 : 1.3);
                draw_rounded_rect(cr, bx, by, bw, bh, 5.0);
                cairo_stroke(cr);

                char tag[96];
                snprintf(tag, sizeof(tag), "[%u] %s%s%s", sn->som_id,
                         sn->label[0] ? sn->label : rosie_ui_role_name(sn->role),
                         is_sel ? " ★SEL" : "",
                         (sn->source_mask == (ROSIE_SRC_A11Y | ROSIE_SRC_OCR)) ? " (A11y+OCR)" : "");
                cairo_text_extents_t ext;
                cairo_text_extents(cr, tag, &ext);
                double lx = bx;
                double ly = (by > 20.0) ? (by - 18.0) : (by + 2.0);
                draw_rounded_rect(cr, lx, ly, ext.width + 10.0, 16.0, 4.0);
                cairo_set_source_rgba(cr, 0.05, 0.08, 0.14, 0.86);
                cairo_fill(cr);
                cairo_set_source_rgba(cr, is_sel ? 1.0 : 0.75, is_sel ? 0.65 : 0.94, 1.0, 0.98);
                cairo_move_to(cr, lx + 5.0, ly + 12.0);
                cairo_show_text(cr, tag);
            }
        }

        /* 3. Tracked Moving Objects (OC-SORT + Velocity Arrows + Tier-3 Occlusion Status) */
        cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
        cairo_set_font_size(cr, 11.5);
        for (uint32_t i = 0; i < f->n_tracks; i++) {
            const RosieCuTrack *t = &f->tracks[i];
            if (t->state == ROSIE_TRACK_TENTATIVE && t->hits < 2u) continue;
            double bx = (t->cx - t->w * 0.5) * sx;
            double by = (t->cy - t->h * 0.5) * sy;
            double bw = t->w * sx;
            double bh = t->h * sy;

            if (t->state == ROSIE_TRACK_OCCLUDED) {
                cairo_set_source_rgba(cr, 1.0, 0.58, 0.14, 0.95);
            } else if (t->tier == ROSIE_TIER_REID) {
                cairo_set_source_rgba(cr, 0.98, 0.84, 0.24, 0.96);
            } else if (t->tier == ROSIE_TIER_HASHME) {
                cairo_set_source_rgba(cr, 0.22, 0.88, 0.98, 0.94);
            } else {
                cairo_set_source_rgba(cr, 0.22, 0.94, 0.62, 0.94);
            }

            cairo_set_line_width(cr, t->pinned ? 2.6 : 1.8);
            draw_rounded_rect(cr, bx, by, bw, bh, 6.0);
            cairo_stroke(cr);

            double speed = hypot((double)t->vx, (double)t->vy);
            if (speed > 12.0) {
                double cx = t->cx * sx, cy = t->cy * sy;
                double ex = cx + t->vx * 0.28 * sx;
                double ey = cy + t->vy * 0.28 * sy;
                cairo_set_line_width(cr, 2.2);
                cairo_move_to(cr, cx, cy);
                cairo_line_to(cr, ex, ey);
                cairo_stroke(cr);
                cairo_arc(cr, ex, ey, 3.8, 0.0, 2.0 * G_PI);
                cairo_fill(cr);
            }

            char tag[64];
            if (t->state == ROSIE_TRACK_OCCLUDED) {
                snprintf(tag, sizeof(tag), "#%u · OCCLUDED (T3 Wait)", t->track_id);
            } else if (t->tier == ROSIE_TIER_REID) {
                snprintf(tag, sizeof(tag), "#%u · T3 Re-ID · %.0fpx/s", t->track_id, speed);
            } else {
                snprintf(tag, sizeof(tag), "#%u · T%d · %.0fpx/s", t->track_id, (int)t->tier, speed);
            }
            cairo_text_extents_t ext;
            cairo_text_extents(cr, tag, &ext);
            double lx = bx;
            double ly = (by > 24.0) ? (by - 21.0) : (by + 4.0);
            draw_rounded_rect(cr, lx, ly, ext.width + 12.0, 18.0, 5.0);
            cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.88);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.96, 0.97, 1.0, 0.98);
            cairo_move_to(cr, lx + 6.0, ly + 13.0);
            cairo_show_text(cr, tag);
        }

        /* 4. Chronotope EODA Live Pending-Click Retargeting Vector (orig -> predicted) */
        if (f->has_retarget) {
            double ox = f->retarget_orig_x * sx, oy = f->retarget_orig_y * sy;
            double nx = f->retarget_new_x * sx,  ny = f->retarget_new_y * sy;
            double dashes[2] = { 6.0, 4.0 };
            cairo_set_dash(cr, dashes, 2, 0.0);
            cairo_set_source_rgba(cr, 0.95, 0.38, 0.52, 0.92);
            cairo_set_line_width(cr, 2.2);
            cairo_move_to(cr, ox, oy);
            cairo_line_to(cr, nx, ny);
            cairo_stroke(cr);
            cairo_set_dash(cr, NULL, 0, 0.0);

            /* Original stale target (X) */
            cairo_set_source_rgba(cr, 0.96, 0.35, 0.42, 0.92);
            cairo_arc(cr, ox, oy, 6.0, 0.0, 2.0 * G_PI);
            cairo_stroke(cr);

            /* Live retargeted crosshair (emerald) */
            cairo_set_source_rgba(cr, 0.22, 0.98, 0.62, 0.98);
            cairo_set_line_width(cr, 2.2);
            cairo_arc(cr, nx, ny, 9.0, 0.0, 2.0 * G_PI);
            cairo_stroke(cr);
            cairo_move_to(cr, nx - 14.0, ny); cairo_line_to(cr, nx + 14.0, ny);
            cairo_move_to(cr, nx, ny - 14.0); cairo_line_to(cr, nx, ny + 14.0);
            cairo_stroke(cr);

            const char *lbl = "Chronotope EODA: UPDATE (800ms retarget)";
            cairo_text_extents_t ext;
            cairo_text_extents(cr, lbl, &ext);
            double mx = (ox + nx) * 0.5 - ext.width * 0.5;
            double my = (oy + ny) * 0.5 - 24.0;
            draw_rounded_rect(cr, mx - 6.0, my - 13.0, ext.width + 12.0, 18.0, 5.0);
            cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.88);
            cairo_fill(cr);
            cairo_set_source_rgba(cr, 0.28, 0.98, 0.66, 0.98);
            cairo_move_to(cr, mx, my);
            cairo_show_text(cr, lbl);
        }
    }

    /* 5. Smoked-Obsidian Telemetry Pill (Top-Left, Rosie visual language) */
    char hud_txt[280];
    uint32_t snodes = scene ? scene->n_nodes : 0u;
    if (!ok) {
        snprintf(hud_txt, sizeof(hud_txt), "CU Radar · Dev  |  Retina unavailable (%s)", bname ? bname : "none");
    } else if (!has_f || !f) {
        snprintf(hud_txt, sizeof(hud_txt), "CU Radar · Dev  |  Waiting for compositor damage (%s)...", bname ? bname : "");
    } else {
        snprintf(hud_txt, sizeof(hud_txt),
                 "CU Radar · Dev  |  %s %.2fms · Tiles %.2fms · Track %.2fms  |  Tracks %u · Scene %u · Anim %u · Media %u · Sem %u%s",
                 gpu ? "Vulkan" : "SHM-Dirty",
                 f->gpu_us / 1000.0, f->tiles_us / 1000.0, f->track_us / 1000.0,
                 f->n_tracks, snodes, f->n_cyclic, f->n_media, f->n_semantic,
                 f->scroll_detected ? " · SCROLL" : "");
    }

    cairo_select_font_face(cr, "Adwaita Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, 12.0);
    cairo_text_extents_t te;
    cairo_text_extents(cr, hud_txt, &te);
    double pw = te.width + 28.0, ph = 32.0, px = 16.0, py = 16.0;

    draw_rounded_rect(cr, px, py, pw, ph, 16.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.86);
    cairo_fill_preserve(cr);
    cairo_set_source_rgba(cr, 0.89, 0.34, 0.43, 0.62);
    cairo_set_line_width(cr, 1.3);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, 0.96, 0.97, 0.99, 0.97);
    cairo_move_to(cr, px + 14.0, py + 20.5);
    cairo_show_text(cr, hud_txt);

    /* Legend pill bottom-left */
    const char *leg = "Violet: Cyclic Anim (Muted)  ·  Amber: Media (Masked)  ·  Emerald: Semantic/T2  ·  Gold: T3 Re-ID  ·  Orange: Occluded  ·  Cyan: Scene SoM";
    cairo_set_font_size(cr, 10.5);
    cairo_text_extents(cr, leg, &te);
    double lpw = te.width + 24.0, lph = 24.0, lpx = 16.0, lpy = (double)h - 40.0;
    draw_rounded_rect(cr, lpx, lpy, lpw, lph, 12.0);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.82);
    cairo_fill(cr);
    cairo_set_source_rgba(cr, 0.86, 0.88, 0.94, 0.92);
    cairo_move_to(cr, lpx + 12.0, lpy + 15.5);
    cairo_show_text(cr, leg);
}

static void *radar_worker_fn(void *arg) {
    RosieCuRadar *rad = (RosieCuRadar *)arg;
    const RosieCuRetinaBackend *be = rosie_cu_retina_backend();
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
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
    uint64_t last_a11y_us = 0u;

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

        RosieSceneGraph sg;
        bool update_scene = (last_a11y_us == 0u || rosie_cu_tiles_has_semantic_event(&tiles) ||
                             (meta.timestamp_us > last_a11y_us + 750000ULL));
        if (update_scene) {
            rosie_scene_init(&sg, meta.win_id, meta.width, meta.height, "", "", meta.timestamp_us);
            if (a11y && a11y->snapshot_focused) a11y->snapshot_focused(&sg, 48u);
            rosie_scene_finalize(&sg, &tiles, &tracker);
            last_a11y_us = meta.timestamp_us;
        }

        RosieCuDebugFrame snap;
        rosie_cu_debug_snapshot(&tiles, &tracker, &meta, NULL, NULL, &snap);

        pthread_mutex_lock(&rad->mu);
        rad->latest = snap;
        if (update_scene) rad->scene = sg;
        rad->has_frame = true;
        rad->zero_copy_gpu = meta.zero_copy_gpu;
        pthread_mutex_unlock(&rad->mu);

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

    cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
    cairo_paint(cr);
    cairo_set_operator(cr, CAIRO_OPERATOR_OVER);

    RosieCuDebugFrame f;
    RosieSceneGraph sg;
    bool has_f = false, ok = false, gpu = false;
    char bname[48];
    pthread_mutex_lock(&rad->mu);
    f = rad->latest;
    sg = rad->scene;
    has_f = rad->has_frame;
    ok = rad->retina_ok;
    gpu = rad->zero_copy_gpu;
    memcpy(bname, rad->backend_name, sizeof(bname));
    pthread_mutex_unlock(&rad->mu);

    radar_render_layers(cr, w, h, &f, &sg, has_f, ok, gpu, bname);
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

/* Save a PNG snapshot of the LIVE desktop with CU Radar + Vulkan Tiles + AT-SPI2 Scene Graph! */
static int radar_snapshot_live_png(const char *out_path) {
    const RosieCuRetinaBackend *be = rosie_cu_retina_backend();
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    if (!be || !be->create) return 1;
    RosieCuRetina *ret = be->create();
    if (!ret || !be->bind_target(ret, 0u)) {
        if (ret) be->destroy(ret);
        return 1;
    }

    RosieCuTileHash *th = (RosieCuTileHash *)calloc(ROSIE_CU_DEBUG_MAX_TILES, sizeof(RosieCuTileHash));
    RosieCuTileEngine tiles;
    memset(&tiles, 0, sizeof(tiles));
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);
    RosieCuFrameMeta meta;
    memset(&meta, 0, sizeof(meta));
    bool tiles_ready = false;

    /* Capture 12 live frames (~400ms) so animations/cursors/moving elements populate cleanly */
    for (int f = 0; f < 12; f++) {
        if (!be->acquire_tiles(ret, 120u, &meta, th, ROSIE_CU_DEBUG_MAX_TILES)) break;
        if (!tiles_ready) tiles_ready = rosie_cu_tiles_init(&tiles, meta.width, meta.height);
        if (!tiles_ready) break;
        rosie_cu_tiles_update(&tiles, &meta, th, (size_t)meta.grid_cols * (size_t)meta.grid_rows);
        rosie_cu_tracker_step(&trk, &tiles, NULL, NULL, 0, meta.timestamp_us);
        g_usleep(30000u);
    }

    RosieCuRoiImage bg;
    memset(&bg, 0, sizeof(bg));
    bool got_bg = tiles_ready && be->read_roi_rgba(ret, (RosieCuRect){ 0, 0, meta.width, meta.height }, &bg);
    RosieSceneGraph sg;
    rosie_scene_init(&sg, 0, meta.width, meta.height, "", "", meta.timestamp_us);
    if (a11y && a11y->snapshot_focused) a11y->snapshot_focused(&sg, 64u);
    rosie_scene_finalize(&sg, &tiles, &trk);

    RosieCuDebugFrame df;
    rosie_cu_debug_snapshot(&tiles, &trk, &meta, NULL, NULL, &df);

    int rc = 1;
    if (got_bg && bg.rgba) {
        cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, bg.width, bg.height);
        unsigned char *dst = cairo_image_surface_get_data(surf);
        int dstride = cairo_image_surface_get_stride(surf);
        for (int y = 0; y < bg.height; y++) {
            const uint8_t *srow = bg.rgba + (size_t)y * (size_t)bg.stride;
            uint8_t *drow = dst + (size_t)y * (size_t)dstride;
            for (int x = 0; x < bg.width; x++) {
                drow[x * 4 + 0] = srow[x * 4 + 2]; /* B */
                drow[x * 4 + 1] = srow[x * 4 + 1]; /* G */
                drow[x * 4 + 2] = srow[x * 4 + 0]; /* R */
                drow[x * 4 + 3] = 255u;
            }
        }
        cairo_surface_mark_dirty(surf);
        cairo_t *cr = cairo_create(surf);
        radar_render_layers(cr, bg.width, bg.height, &df, &sg, true, true,
                            meta.zero_copy_gpu, be->name);
        cairo_destroy(cr);
        rc = (cairo_surface_write_to_png(surf, out_path) == CAIRO_STATUS_SUCCESS) ? 0 : 1;
        cairo_surface_destroy(surf);
        rosie_cu_roi_clear(&bg);
    }

    rosie_cu_tiles_free(&tiles);
    free(th);
    be->destroy(ret);
    return rc;
}

/* Render a rich multi-state CU Radar visual showcase PNG exercising EVERY engine state at once! */
static int radar_snapshot_demo_png(const char *out_path) {
    const int32_t W = 1280, H = 720, stride = W * 4;
    const int32_t cols = W / 32, rows = (H + 31) / 32;
    const size_t nt = (size_t)cols * (size_t)rows;

    uint8_t *rgba = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    uint8_t *prev = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(nt, sizeof(RosieCuTileHash));

    RosieCuTileEngine tiles;
    rosie_cu_tiles_init(&tiles, W, H);
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);

    /* Paint realistic dark desktop IDE + terminal + video player + moving dialog scene */
    cairo_surface_t *bg_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, W, H);
    cairo_t *bcr = cairo_create(bg_surf);
    cairo_set_source_rgb(bcr, 0.08, 0.09, 0.12);
    cairo_paint(bcr);
    /* Window 1: Terminal card */
    draw_rounded_rect(bcr, 48, 80, 520, 540, 12);
    cairo_set_source_rgb(bcr, 0.11, 0.12, 0.16);
    cairo_fill_preserve(bcr);
    cairo_set_source_rgb(bcr, 0.22, 0.24, 0.30);
    cairo_set_line_width(bcr, 1.5);
    cairo_stroke(bcr);
    /* Highlighted row #3 in terminal list */
    draw_rounded_rect(bcr, 68, 256, 480, 42, 6);
    cairo_set_source_rgb(bcr, 0.42, 0.18, 0.28);
    cairo_fill(bcr);
    /* Window 2: Browser / Dev App card */
    draw_rounded_rect(bcr, 620, 80, 610, 540, 12);
    cairo_set_source_rgb(bcr, 0.12, 0.13, 0.18);
    cairo_fill_preserve(bcr);
    cairo_set_source_rgb(bcr, 0.24, 0.26, 0.34);
    cairo_stroke(bcr);
    /* Embedded video player region inside browser */
    draw_rounded_rect(bcr, 650, 128, 280, 160, 8);
    cairo_set_source_rgb(bcr, 0.18, 0.15, 0.22);
    cairo_fill(bcr);
    /* Moving primary CTA button */
    draw_rounded_rect(bcr, 960, 390, 140, 46, 10);
    cairo_set_source_rgb(bcr, 0.86, 0.30, 0.42);
    cairo_fill(bcr);
    /* Real settled notification toast */
    draw_rounded_rect(bcr, 960, 544, 240, 56, 10);
    cairo_set_source_rgb(bcr, 0.12, 0.28, 0.22);
    cairo_fill(bcr);
    cairo_destroy(bcr);

    /* Convert surface to RGBA for tile hashing + populate rich engine state */
    const uint8_t *sdata = cairo_image_surface_get_data(bg_surf);
    int sstride = cairo_image_surface_get_stride(bg_surf);
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            const uint8_t *sp = sdata + (size_t)y * (size_t)sstride + (size_t)x * 4u;
            uint8_t *dp = rgba + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            dp[0] = sp[2]; dp[1] = sp[1]; dp[2] = sp[0]; dp[3] = 255;
        }
    }

    RosieCuFrameMeta meta = { .frame_seq = 42, .timestamp_us = 2500000ULL,
                              .width = W, .height = H, .grid_cols = cols, .grid_rows = rows,
                              .zero_copy_gpu = true, .gpu_hash_us = 410.0 };
    rosie_cu_tiles_hash_rgba(rgba, W, H, stride, NULL, 0u, th, nt);
    rosie_cu_tiles_update(&tiles, &meta, th, nt);

    /* Annotate realistic live engine classifications directly on their respective regions */
    for (int ty = 4; ty <= 8; ty++)
        for (int tx = 20; tx <= 28; tx++) {
            tiles.cells[ty * cols + tx].cls = ROSIE_TILE_MEDIA_STREAM;
            tiles.n_media++;
        }
    tiles.cells[4 * cols + 3].cls = ROSIE_TILE_CYCLIC_ANIM;   /* spinner */
    tiles.cells[14 * cols + 3].cls = ROSIE_TILE_CYCLIC_ANIM;  /* 1 Hz cursor */
    tiles.n_cyclic = 2;
    for (int ty = 17; ty <= 18; ty++)
        for (int tx = 30; tx <= 37; tx++) {
            tiles.cells[ty * cols + tx].cls = ROSIE_TILE_SEMANTIC_EVENT;
            tiles.n_semantic++;
        }

    /* Populate live OC-SORT active moving track, Tier-3 Re-ID recovered track, & OCCLUDED track */
    uint32_t t1 = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ 960, 390, 140, 46 }, rgba, W, H, stride, meta.timestamp_us, 0);
    trk.tracks[0].vx = 340.0f; trk.tracks[0].vy = -48.0f; trk.tracks[0].tier = ROSIE_TIER_OCSORT;
    rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ 660, 450, 128, 44 }, rgba, W, H, stride, meta.timestamp_us, 0);
    trk.tracks[1].vx = 180.0f; trk.tracks[1].vy = 60.0f; trk.tracks[1].tier = ROSIE_TIER_REID;
    rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ 810, 320, 110, 40 }, rgba, W, H, stride, meta.timestamp_us, 0);
    trk.tracks[2].state = ROSIE_TRACK_OCCLUDED; trk.tracks[2].tier = ROSIE_TIER_REID;

    RosieCuPendingAction pa;
    memset(&pa, 0, sizeof(pa));
    pa.track_id = t1; pa.orig_x = 770.0f; pa.orig_y = 432.0f;
    RosieCuRetargetResult rr = {
        .decision = ROSIE_RETARGET_UPDATE, .out_x = 1030.0f, .out_y = 413.0f,
        .shift_px = 260.7f, .confidence = 0.99f, .reason = "retargeted-live-motion"
    };

    RosieSceneGraph sg;
    rosie_scene_init(&sg, 1u, W, H, "desktop", "Live Multi-Window Session", meta.timestamp_us);
    const char *items[4] = { "1. Audio DSP Cleanup", "2. Windows GPU Parity",
                             "3. Universal CU Engine", "4. Meeting Vault Search" };
    for (int i = 0; i < 4; i++) {
        RosieSceneNode it;
        memset(&it, 0, sizeof(it));
        it.role = ROSIE_ROLE_LIST_ITEM;
        it.rect = (RosieCuRect){ 68, 160 + i * 48, 480, 40 };
        it.source_mask = ROSIE_SRC_OCR;
        if (i == 2) it.state_flags = ROSIE_UI_STATE_SELECTED;
        snprintf(it.label, sizeof(it.label), "%s", items[i]);
        rosie_scene_upsert_node(&sg, &it, 0.55f);
    }
    RosieSceneNode btn = { .role = ROSIE_ROLE_BUTTON, .rect = { 960, 390, 140, 46 },
                           .source_mask = ROSIE_SRC_A11Y | ROSIE_SRC_OCR,
                           .state_flags = ROSIE_UI_STATE_ENABLED, .label = "Deploy Build" };
    RosieSceneNode toast = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 960, 544, 240, 56 },
                             .source_mask = ROSIE_SRC_OCR, .label = "Build Succeeded (0 err)" };
    rosie_scene_upsert_node(&sg, &btn, 0.55f);
    rosie_scene_upsert_node(&sg, &toast, 0.55f);
    rosie_scene_finalize(&sg, &tiles, NULL);

    RosieCuDebugFrame df;
    rosie_cu_debug_snapshot(&tiles, &trk, &meta, &pa, &rr, &df);
    df.tiles_us = 141.0; df.track_us = 290.0;

    cairo_t *cr = cairo_create(bg_surf);
    radar_render_layers(cr, W, H, &df, &sg, true, true, true, "wayland-ext-copy-capture");
    cairo_destroy(cr);

    int rc = (cairo_surface_write_to_png(bg_surf, out_path) == CAIRO_STATUS_SUCCESS) ? 0 : 1;
    cairo_surface_destroy(bg_surf);
    rosie_cu_tiles_free(&tiles);
    free(th); free(prev); free(rgba);
    return rc;
}

static void on_standalone_activate(GtkApplication *app, gpointer userdata) {
    RosieCuRadar **slot = (RosieCuRadar **)userdata;
    RosieCuRadar *rad = rosie_cu_radar_create(app);
    rad->standalone = true;
    *slot = rad;
    rosie_cu_radar_set_enabled(rad, true);
}

int rosie_cu_radar_run_cli(const char *mode, const char *out_path) {
    if (mode && strcmp(mode, "snapshot") == 0) {
        return radar_snapshot_live_png(out_path ? out_path : "/tmp/rosie_cu_live.png");
    }
    if (mode && strcmp(mode, "demo") == 0) {
        return radar_snapshot_demo_png(out_path ? out_path : "/tmp/rosie_cu_demo.png");
    }
    GtkApplication *app = gtk_application_new("dev.rosie.cu.radar", G_APPLICATION_NON_UNIQUE);
    RosieCuRadar *rad = NULL;
    g_signal_connect(app, "activate", G_CALLBACK(on_standalone_activate), &rad);
    int rc = g_application_run(G_APPLICATION(app), 0, NULL);
    rosie_cu_radar_destroy(rad);
    g_object_unref(app);
    return rc;
}
