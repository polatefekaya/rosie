/* Event-driven GTK4 + gtk4-layer-shell HUD for voxglow.
 *
 * Performance design:
 *  - Uses Linux inotify (GFileMonitor) on $XDG_RUNTIME_DIR/voxtype/ instead of polling.
 *  - Uses a non-blocking GIOChannel on audio.sock inside the main GLib loop (zero threads).
 *  - Detaches the 60 FPS frame timer completely whenever the HUD is hidden (0.0% idle CPU).
 */
#include "hud.h"

#include "asr/asr.h"
#include "config.h"
#include "llm/llm.h"
#include "physics.h"
#include "preview/preview.h"
#include "render.h"
#include "state.h"
#include "theme.h"

#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <gio/gio.h>
#include <glib/gstdio.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <json-glib/json-glib.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define NUM_BARS             26
#define HORIZ_STRIP_HEIGHT   240
#define VERT_STRIP_WIDTH     640
#define CAPTION_WIDTH_MULT   1.50

typedef struct {
    /* Options & config */
    char      *config_path;
    char      *position_override;
    char      *palette_override;
    char      *colors_path;
    bool       preview_mode;

    VoxConfig  cfg;
    VoxTheme   theme;
    VoxPaths   paths;
    int64_t    config_mtime;
    int64_t    colors_mtime;
    int        max_duration_secs;

    /* GTK widgets */
    GtkCssProvider *css_provider;
    GtkWidget      *win;
    GtkWidget      *overlay;
    GtkWidget      *glow_area;
    GtkWidget      *wrapper;
    GtkWidget      *shell;
    GtkWidget      *glyph_area;
    GtkWidget      *timer_label;
    GtkWidget      *status_label;
    GtkWidget      *wave_area;
    GtkWidget      *vol_area;
    GtkWidget      *chip_label;
    GtkWidget      *msg_label;
    GtkWidget      *warn_label;
    GtkWidget      *progress_area;

    /* Event sources (all cleaned up on exit; tick_id == 0 when idle -> 0% CPU!) */
    VoxPreviewEngine *preview;
    GFileMonitor     *dir_monitor;
    GIOChannel   *audio_chan;
    guint         audio_watch_id;
    guint         audio_reconnect_id;
    guint         tick_id;
    guint         preview_timer_id;
    int           preview_step;

    /* State machine */
    VoxAsrState    asr_state;
    VoxDisplayMode mode;
    bool           edit_mode;
    bool           submit_mode;
    bool           has_live_text;
    bool           streaming_llm;
    int64_t        mode_started_us;
    int64_t        record_started_us;
    double         accumulated_secs;
    double         auto_hide_secs;
    int64_t        transcribe_start_mtime;
    int64_t        last_notice_mtime;
    int64_t        last_pause_buf_mtime;
    int64_t        last_warmup_us;

    /* Animation & audio springs */
    VoxSpring opacity_spring;
    double    target_opacity;
    double    anim_time;

    double    raw_levels[NUM_BARS];
    VoxSpring bar_springs[NUM_BARS];
    double    current_db;
    VoxSpring vol_spring;
    double    peak_vol;
    uint8_t   sock_buf[64];
    size_t    sock_buf_len;
} HudApp;

/* Forward declarations */
static void hud_ensure_ticking(HudApp *h);
static void hud_stop_ticking(HudApp *h);
static void hud_schedule_audio_reconnect(HudApp *h);

static void hud_apply_click_through(GtkWidget *win, gpointer userdata) {
    (void)userdata;
    GdkSurface *surface = gtk_native_get_surface(GTK_NATIVE(win));
    if (!surface) return;
    /* Empty cairo_region tells the Wayland compositor to pass all pointer clicks through. */
    cairo_region_t *empty = cairo_region_create();
    gdk_surface_set_input_region(surface, empty);
    cairo_region_destroy(empty);
}

static void hud_set_msg_style(HudApp *h, const char *cls, bool visible) {
    gtk_widget_remove_css_class(h->msg_label, "preview-live");
    gtk_widget_remove_css_class(h->msg_label, "preview-settling");
    gtk_widget_remove_css_class(h->msg_label, "preview-streaming");
    if (cls) {
        gtk_widget_add_css_class(h->msg_label, cls);
    }
    /* Always show newest spoken/streamed words centered over the voice card. */
    gtk_label_set_ellipsize(GTK_LABEL(h->msg_label), PANGO_ELLIPSIZE_START);

    /* Size caption width to ~1.5x the compact voice pill so text can overflow wider than the card. */
    int pill_w = gtk_widget_get_width(h->shell);
    if (pill_w < 340) pill_w = 380;
    int target_w = (int)((double)pill_w * CAPTION_WIDTH_MULT);
    gtk_widget_set_size_request(h->msg_label, visible ? target_w : -1, -1);
    gtk_widget_set_visible(h->msg_label, visible);
}

static void hud_set_mode_css(HudApp *h, VoxDisplayMode mode) {
    static const char *const kClasses[] = {"recording", "paused", "transcribing", "done", "warning"};
    for (size_t i = 0; i < G_N_ELEMENTS(kClasses); i++) {
        gtk_widget_remove_css_class(h->shell, kClasses[i]);
        gtk_widget_remove_css_class(h->status_label, kClasses[i]);
    }
    const char *cls = NULL;
    switch (mode) {
        case VOX_MODE_RECORDING:    cls = "recording";    break;
        case VOX_MODE_PAUSED:       cls = "paused";       break;
        case VOX_MODE_TRANSCRIBING: cls = "transcribing"; break;
        case VOX_MODE_DONE:         cls = "done";         break;
        case VOX_MODE_WARNING:      cls = "warning";      break;
        case VOX_MODE_HIDDEN:
        default: break;
    }
    if (cls) {
        gtk_widget_add_css_class(h->shell, cls);
        gtk_widget_add_css_class(h->status_label, cls);
    }
}

static void hud_apply_position(HudApp *h) {
    GtkWindow *win = GTK_WINDOW(h->win);
    VoxPosition pos = h->cfg.position;
    int em = h->cfg.edge_margin_px;
    int sm = h->cfg.side_margin_px;

    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  FALSE);
    gtk_layer_set_margin(win, GTK_LAYER_SHELL_EDGE_TOP,    0);
    gtk_layer_set_margin(win, GTK_LAYER_SHELL_EDGE_BOTTOM, 0);
    gtk_layer_set_margin(win, GTK_LAYER_SHELL_EDGE_LEFT,   0);
    gtk_layer_set_margin(win, GTK_LAYER_SHELL_EDGE_RIGHT,  0);

    gtk_widget_set_margin_top(h->wrapper, 0);
    gtk_widget_set_margin_bottom(h->wrapper, 0);
    gtk_widget_set_margin_start(h->wrapper, 0);
    gtk_widget_set_margin_end(h->wrapper, 0);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  TRUE);
        gtk_widget_set_size_request(h->overlay, -1, HORIZ_STRIP_HEIGHT);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->glow_area), 0);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->glow_area), HORIZ_STRIP_HEIGHT);
        gtk_window_set_default_size(win, -1, HORIZ_STRIP_HEIGHT);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(h->wrapper, em);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(h->wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(h->wrapper, sm);
        } else {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        }

    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,   TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_size_request(h->overlay, -1, HORIZ_STRIP_HEIGHT);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->glow_area), 0);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->glow_area), HORIZ_STRIP_HEIGHT);
        gtk_window_set_default_size(win, -1, HORIZ_STRIP_HEIGHT);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_START);
        gtk_widget_set_margin_top(h->wrapper, em);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(h->wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(h->wrapper, sm);
        } else {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        }

    } else if (pos == VOX_POS_CENTER_LEFT || pos == VOX_POS_CENTER_RIGHT) {
        gtk_layer_set_anchor(win, pos == VOX_POS_CENTER_LEFT ? GTK_LAYER_SHELL_EDGE_LEFT : GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_widget_set_size_request(h->overlay, VERT_STRIP_WIDTH, -1);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->glow_area), VERT_STRIP_WIDTH);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->glow_area), 0);
        gtk_window_set_default_size(win, VERT_STRIP_WIDTH, -1);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_CENTER);
        if (pos == VOX_POS_CENTER_LEFT) {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(h->wrapper, em);
        } else {
            gtk_widget_set_halign(h->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(h->wrapper, em);
        }

    } else {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   TRUE);
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  TRUE);
        gtk_widget_set_size_request(h->overlay, -1, -1);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->glow_area), 0);
        gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->glow_area), 0);
        gtk_window_set_default_size(win, -1, -1);
        gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(h->wrapper, GTK_ALIGN_CENTER);
    }

    /* Place floating caption ABOVE the pill by default, or BELOW when anchored to top edge. */
    bool is_top = (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
    if (is_top) {
        gtk_box_reorder_child_after(GTK_BOX(h->wrapper), h->msg_label, h->shell);
        gtk_widget_set_margin_top(h->msg_label, 12);
        gtk_widget_set_margin_bottom(h->msg_label, 0);
    } else {
        gtk_box_reorder_child_after(GTK_BOX(h->wrapper), h->shell, h->msg_label);
        gtk_widget_set_margin_top(h->msg_label, 0);
        gtk_widget_set_margin_bottom(h->msg_label, 12);
    }
}

static void hud_reload_configs_if_changed(HudApp *h) {
    int64_t mt_colors = vox_file_mtime_us(h->colors_path);
    if (mt_colors > h->colors_mtime) {
        h->colors_mtime = mt_colors;
        vox_theme_load(&h->theme, h->colors_path);
        g_autofree char *css = vox_theme_build_css(&h->theme);
        gtk_css_provider_load_from_string(h->css_provider, css);
    }
    int64_t mt_cfg = vox_file_mtime_us(h->config_path);
    if (mt_cfg > h->config_mtime) {
        h->config_mtime = mt_cfg;
        VoxPosition old_pos = h->cfg.position;
        vox_config_load(&h->cfg, h->config_path, h->position_override, h->palette_override);
        if (h->cfg.position != old_pos) {
            hud_apply_position(h);
        }
    }
}

static void hud_show_window(HudApp *h) {
    h->target_opacity = 1.0;
    if (!gtk_widget_get_visible(h->win)) {
        gtk_widget_set_visible(h->win, TRUE);
    }
    hud_apply_click_through(h->win, NULL);
    hud_ensure_ticking(h);
}

static void hud_enter_paused(HudApp *h) {
    int64_t now = g_get_monotonic_time();
    if (h->mode == VOX_MODE_RECORDING) {
        h->accumulated_secs += fmax(0.0, (double)(now - h->record_started_us) / 1e6);
    }
    h->mode = VOX_MODE_PAUSED;
    h->mode_started_us = now;
    h->auto_hide_secs = 0.0;
    hud_set_mode_css(h, VOX_MODE_PAUSED);

    char tbuf[16];
    int total = (int)h->accumulated_secs;
    snprintf(tbuf, sizeof(tbuf), "%d:%02d", total / 60, total % 60);
    gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);
    gtk_widget_remove_css_class(h->timer_label, "warn-near");
    gtk_widget_set_visible(h->timer_label, TRUE);

    gtk_label_set_text(GTK_LABEL(h->status_label), "Paused");
    gtk_widget_set_visible(h->status_label, TRUE);
    gtk_widget_set_visible(h->wave_area, FALSE);
    gtk_widget_set_visible(h->vol_area, FALSE);
    gtk_label_set_text(GTK_LABEL(h->chip_label), "2× RCtrl resume");
    gtk_widget_set_visible(h->chip_label, TRUE);
    gtk_widget_set_visible(h->warn_label, FALSE);
    gtk_widget_set_visible(h->progress_area, FALSE);

    g_autofree char *buf = vox_read_trimmed(h->paths.pause_buffer);
    if (buf) {
        g_autofree char *safe = g_utf8_make_valid(buf, -1);
        gtk_label_set_text(GTK_LABEL(h->msg_label), safe);
        hud_set_msg_style(h, "preview-settling", true);
    } else {
        hud_set_msg_style(h, NULL, false);
    }
    hud_show_window(h);
}

static void hud_show_warning(HudApp *h, const char *title, const char *detail) {
    h->mode = VOX_MODE_WARNING;
    h->mode_started_us = g_get_monotonic_time();
    h->auto_hide_secs = 4.2;
    hud_set_mode_css(h, VOX_MODE_WARNING);
    gtk_widget_set_visible(h->timer_label, FALSE);
    gtk_label_set_text(GTK_LABEL(h->status_label), (title && *title) ? title : "Notice");
    gtk_widget_set_visible(h->status_label, TRUE);
    gtk_widget_set_visible(h->wave_area, FALSE);
    gtk_widget_set_visible(h->vol_area, FALSE);
    gtk_widget_set_visible(h->chip_label, FALSE);
    hud_set_msg_style(h, NULL, false);
    if (detail && *detail) {
        gtk_label_set_text(GTK_LABEL(h->warn_label), detail);
        gtk_widget_set_visible(h->warn_label, TRUE);
    } else {
        gtk_widget_set_visible(h->warn_label, FALSE);
    }
    gtk_widget_set_visible(h->progress_area, TRUE);
    hud_show_window(h);
}

static void hud_check_routed_notice(HudApp *h) {
    int64_t mt = vox_file_mtime_us(h->paths.last_notice);
    if (mt <= h->last_notice_mtime) return;
    h->last_notice_mtime = mt;

    g_autofree char *raw = vox_read_trimmed(h->paths.last_notice);
    if (!raw) return;

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, raw, -1, NULL)) return;
    JsonNode *root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root)) return;
    JsonObject *obj = json_node_get_object(root);

    const char *summary = json_object_has_member(obj, "summary") ? json_object_get_string_member(obj, "summary") : "";
    const char *body    = json_object_has_member(obj, "body")    ? json_object_get_string_member(obj, "body")    : "";
    if ((!summary || !*summary) && (!body || !*body)) return;

    /* Trim verbose CLI hint from Voxtype limit messages for a crisp HUD banner. */
    g_autofree char *clean_body = g_strdup(body ? body : "");
    char *hint = strstr(clean_body, "To record longer:");
    if (hint) *hint = '\0';
    g_strstrip(clean_body);

    if (h->mode == VOX_MODE_RECORDING || h->mode == VOX_MODE_TRANSCRIBING) {
        gtk_label_set_text(GTK_LABEL(h->warn_label), *clean_body ? clean_body : summary);
        gtk_widget_set_visible(h->warn_label, TRUE);
    } else {
        hud_show_warning(h, summary, clean_body);
    }
}

static void hud_on_asr_state(HudApp *h, VoxAsrState next) {
    h->asr_state = next;
    int64_t now = g_get_monotonic_time();
    hud_reload_configs_if_changed(h);

    if (next == VOX_ASR_RECORDING) {
        /* Async warm-up ping on a background thread (rate-limited to every 30s) so the
         * LLM is already hot in VRAM by the time the user finishes speaking.
         */
        if (!h->preview_mode && (now - h->last_warmup_us) >= 30LL * 1000000LL) {
            h->last_warmup_us = now;
            vox_llm_backend()->warmup(&h->cfg);
        }
        g_unlink(h->paths.live_preview);
        g_unlink(h->paths.live_preview_markup);
        g_unlink(h->paths.stream_text);
        g_unlink(h->paths.auto_submit);
        h->submit_mode   = false;
        h->has_live_text = false;
        h->streaming_llm = false;

        g_autofree char *pbuf = vox_read_trimmed(h->paths.pause_buffer);
        if (h->mode != VOX_MODE_PAUSED && !pbuf) {
            h->accumulated_secs = 0.0;
        }
        h->max_duration_secs = vox_asr_backend()->max_duration_secs();
        h->mode = VOX_MODE_RECORDING;
        h->edit_mode = g_file_test(h->paths.edit_selection, G_FILE_TEST_EXISTS);
        h->record_started_us = now;
        h->mode_started_us = now;
        h->auto_hide_secs = 0.0;
        h->transcribe_start_mtime = vox_file_mtime_us(h->paths.last_text);

        memset(h->raw_levels, 0, sizeof(h->raw_levels));
        for (size_t i = 0; i < NUM_BARS; i++) vox_spring_reset(&h->bar_springs[i], 0.08);
        vox_spring_reset(&h->vol_spring, 0.0);
        h->current_db = -90.0;
        h->peak_vol = 0.0;

        hud_set_mode_css(h, VOX_MODE_RECORDING);
        char tbuf[16];
        int total = (int)h->accumulated_secs;
        snprintf(tbuf, sizeof(tbuf), "%d:%02d", total / 60, total % 60);
        gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);
        gtk_widget_remove_css_class(h->timer_label, "warn-near");
        gtk_widget_set_visible(h->timer_label, TRUE);
        if (h->edit_mode) {
            gtk_label_set_text(GTK_LABEL(h->status_label), "Edit");
            gtk_widget_set_visible(h->status_label, TRUE);
        } else {
            gtk_widget_set_visible(h->status_label, FALSE);
        }
        gtk_widget_set_visible(h->wave_area, TRUE);
        gtk_widget_set_visible(h->vol_area, TRUE);
        gtk_label_set_text(GTK_LABEL(h->chip_label), "F12");
        gtk_widget_set_visible(h->chip_label, TRUE);
        hud_set_msg_style(h, NULL, false);
        gtk_widget_set_visible(h->warn_label, FALSE);
        gtk_widget_set_visible(h->progress_area, FALSE);
        hud_show_window(h);

        /* Start passive live-caption preview tap (PipeWire/Pulse -> whisper.cpp) if enabled. */
        if (!h->preview_mode && h->preview) {
            vox_preview_backend()->start(h->preview, &h->cfg, &h->paths);
        }

    } else if (next == VOX_ASR_TRANSCRIBING) {
        /* Release mic immediately, keeping the last live preview visible until LLM tokens stream! */
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        if (vox_is_paused(&h->paths)) {
            hud_enter_paused(h);
            return;
        }
        h->mode = VOX_MODE_TRANSCRIBING;
        h->mode_started_us = now;
        h->auto_hide_secs = 0.0;
        h->streaming_llm = false;
        h->submit_mode = g_file_test(h->paths.auto_submit, G_FILE_TEST_EXISTS);
        hud_set_mode_css(h, VOX_MODE_TRANSCRIBING);
        gtk_widget_set_visible(h->timer_label, FALSE);
        gtk_label_set_text(GTK_LABEL(h->status_label),
                           h->edit_mode ? "Editing" : (h->submit_mode ? "Sending" : "Transcribing"));
        gtk_widget_set_visible(h->status_label, TRUE);
        gtk_widget_set_visible(h->wave_area, TRUE);
        gtk_widget_set_visible(h->vol_area, FALSE);
        gtk_widget_set_visible(h->chip_label, FALSE);
        /* Zero-flicker handoff: keep last live preview subtly dimmed until 1st LLM token arrives. */
        if (h->has_live_text) {
            hud_set_msg_style(h, "preview-settling", true);
        } else {
            g_autofree char *live = vox_read_trimmed(h->paths.live_preview);
            if (live) {
                gtk_label_set_text(GTK_LABEL(h->msg_label), live);
                h->has_live_text = true;
                hud_set_msg_style(h, "preview-settling", true);
            } else {
                hud_set_msg_style(h, NULL, false);
            }
        }
        gtk_widget_set_visible(h->progress_area, FALSE);
        hud_show_window(h);

    } else if (next == VOX_ASR_IDLE) {
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        if (vox_is_paused(&h->paths)) {
            hud_enter_paused(h);
            return;
        }
        h->edit_mode     = false;
        h->submit_mode   = false;
        h->has_live_text = false;
        h->streaming_llm = false;
        h->accumulated_secs = 0.0;
        /* Once transcription/paste finishes, dismiss cleanly — no post-session notification box! */
        if (h->mode != VOX_MODE_WARNING) {
            h->target_opacity = 0.0;
        }
    } else {
        if (h->preview) {
            vox_preview_backend()->stop(h->preview);
        }
        h->target_opacity = 0.0;
    }
}

/* Kernel inotify callback whenever any file in $XDG_RUNTIME_DIR/voxtype/ changes. */
static void on_runtime_dir_changed(
    GFileMonitor     *monitor,
    GFile            *file,
    GFile            *other_file,
    GFileMonitorEvent event_type,
    gpointer          userdata
) {
    (void)monitor;
    (void)other_file;
    if (event_type != G_FILE_MONITOR_EVENT_CHANGED &&
        event_type != G_FILE_MONITOR_EVENT_CREATED &&
        event_type != G_FILE_MONITOR_EVENT_MOVED_IN &&
        event_type != G_FILE_MONITOR_EVENT_DELETED) {
        return;
    }
    HudApp *h = (HudApp *)userdata;
    g_autofree char *name = g_file_get_basename(file);
    if (!name) return;

    if (g_strcmp0(name, "state") == 0) {
        VoxAsrState st = vox_asr_backend()->get_state(&h->paths);
        if (st != h->asr_state) {
            hud_on_asr_state(h, st);
        }
    } else if (g_strcmp0(name, "last_notice.json") == 0) {
        hud_check_routed_notice(h);
    } else if (g_strcmp0(name, "paused") == 0) {
        if (!vox_is_paused(&h->paths) && h->mode == VOX_MODE_PAUSED && h->asr_state == VOX_ASR_IDLE) {
            h->accumulated_secs = 0.0;
            h->target_opacity = 0.0;
        }
    } else if (g_strcmp0(name, "pause_buffer.txt") == 0 && h->mode == VOX_MODE_PAUSED) {
        g_autofree char *buf = vox_read_trimmed(h->paths.pause_buffer);
        if (buf) {
            gtk_label_set_text(GTK_LABEL(h->msg_label), buf);
            gtk_widget_set_visible(h->msg_label, TRUE);
        }
    } else if (g_strcmp0(name, "live_preview.pango") == 0 && h->mode == VOX_MODE_RECORDING) {
        /* Volume-expressive kinetic Pango markup (validated before rendering so GTK never warns). */
        g_autofree char *markup = vox_read_trimmed(h->paths.live_preview_markup);
        if (markup && pango_parse_markup(markup, -1, 0, NULL, NULL, NULL, NULL)) {
            gtk_label_set_markup(GTK_LABEL(h->msg_label), markup);
            h->has_live_text = true;
            hud_set_msg_style(h, "preview-live", true);
        }
    } else if (g_strcmp0(name, "live_preview.txt") == 0 && h->mode == VOX_MODE_RECORDING) {
        /* Plain-text live caption fallback (used when expressive_text = "off" or external source). */
        if (h->cfg.preview_expressive == VOX_EXPR_OFF ||
            !g_file_test(h->paths.live_preview_markup, G_FILE_TEST_EXISTS)) {
            g_autofree char *live = vox_read_trimmed(h->paths.live_preview);
            if (live) {
                g_autofree char *safe = g_utf8_make_valid(live, -1);
                gtk_label_set_text(GTK_LABEL(h->msg_label), safe);
                h->has_live_text = true;
                hud_set_msg_style(h, "preview-live", true);
            }
        }
    } else if (g_strcmp0(name, "stream_text.txt") == 0 && h->mode == VOX_MODE_TRANSCRIBING) {
        /* Seamless handoff: replace live preview the instant the 1st LLM token streams in! */
        g_autofree char *streamed = vox_read_trimmed(h->paths.stream_text);
        if (streamed) {
            g_autofree char *safe = g_utf8_make_valid(streamed, -1);
            if (!h->streaming_llm) {
                h->streaming_llm = true;
                gtk_label_set_text(GTK_LABEL(h->status_label), h->edit_mode ? "Editing" : "Polishing");
            }
            gtk_label_set_text(GTK_LABEL(h->msg_label), safe);
            h->has_live_text = true;
            hud_set_msg_style(h, "preview-streaming", true);
        }
    } else if (g_strcmp0(name, "audio.sock") == 0 && !h->audio_chan) {
        hud_schedule_audio_reconnect(h);
    }
}

/* Non-blocking audio.sock reader: parses 16-byte `<Ifff` (seq, min, max, dB) frames. */
static void hud_close_audio_socket(HudApp *h) {
    if (h->audio_watch_id) {
        g_source_remove(h->audio_watch_id);
        h->audio_watch_id = 0;
    }
    if (h->audio_chan) {
        g_io_channel_shutdown(h->audio_chan, FALSE, NULL);
        g_io_channel_unref(h->audio_chan);
        h->audio_chan = NULL;
    }
    h->sock_buf_len = 0;
}

static gboolean on_audio_sock_event(GIOChannel *src, GIOCondition cond, gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    if (cond & (G_IO_HUP | G_IO_ERR | G_IO_NVAL)) {
        hud_close_audio_socket(h);
        hud_schedule_audio_reconnect(h);
        return G_SOURCE_REMOVE;
    }

    int fd = g_io_channel_unix_get_fd(src);
    for (;;) {
        uint8_t tmp[512];
        ssize_t n = read(fd, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) break;
            hud_close_audio_socket(h);
            hud_schedule_audio_reconnect(h);
            return G_SOURCE_REMOVE;
        }
        if (n == 0) {
            hud_close_audio_socket(h);
            hud_schedule_audio_reconnect(h);
            return G_SOURCE_REMOVE;
        }
        for (ssize_t i = 0; i < n; i++) {
            h->sock_buf[h->sock_buf_len++] = tmp[i];
            if (h->sock_buf_len == 16) {
                float lo = 0.0f, hi = 0.0f, db = -90.0f;
                memcpy(&lo, h->sock_buf + 4, 4);
                memcpy(&hi, h->sock_buf + 8, 4);
                memcpy(&db, h->sock_buf + 12, 4);
                h->sock_buf_len = 0;

                double gate_db = h->cfg.audio_noise_gate_db;
                double ceil_db = fmax(gate_db + 6.0, h->cfg.audio_ceiling_db);
                double gain    = h->cfg.audio_gain;

                /* Hard noise gate: room/fan noise below gate_db stays cleanly flat at 0.0. */
                double level = 0.0;
                if ((double)db > gate_db) {
                    double db_norm  = CLAMP(((double)db - gate_db) / (ceil_db - gate_db), 0.0, 1.0);
                    double gate_amp = pow(10.0, gate_db / 20.0);
                    double amp      = fmax(fabs((double)lo), fabs((double)hi));
                    double amp_norm = (amp > gate_amp)
                        ? CLAMP(pow((amp - gate_amp) * 3.8 * gain, 0.72), 0.0, 1.0)
                        : 0.0;
                    level = CLAMP(fmax(db_norm * gain, amp_norm * 0.85), 0.0, 1.0);
                }

                memmove(&h->raw_levels[0], &h->raw_levels[1], (NUM_BARS - 1) * sizeof(double));
                h->raw_levels[NUM_BARS - 1] = level;
                h->current_db = (double)db;
            }
        }
    }
    return G_SOURCE_CONTINUE;
}

static gboolean try_connect_audio_sock(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    h->audio_reconnect_id = 0;
    if (h->audio_chan || h->preview_mode) return G_SOURCE_REMOVE;

    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return G_SOURCE_REMOVE;

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, h->paths.audio_sock, sizeof(addr.sun_path));

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0 && errno != EINPROGRESS) {
        close(fd);
        /* Retry quietly every 3s only while socket is unavailable. */
        h->audio_reconnect_id = g_timeout_add_seconds(3, try_connect_audio_sock, h);
        return G_SOURCE_REMOVE;
    }

    h->audio_chan = g_io_channel_unix_new(fd);
    g_io_channel_set_close_on_unref(h->audio_chan, TRUE);
    g_io_channel_set_encoding(h->audio_chan, NULL, NULL);
    g_io_channel_set_buffered(h->audio_chan, FALSE);
    h->audio_watch_id = g_io_add_watch(
        h->audio_chan, G_IO_IN | G_IO_HUP | G_IO_ERR, on_audio_sock_event, h
    );
    return G_SOURCE_REMOVE;
}

static void hud_schedule_audio_reconnect(HudApp *h) {
    if (h->audio_reconnect_id || h->preview_mode) return;
    h->audio_reconnect_id = g_timeout_add_seconds(2, try_connect_audio_sock, h);
}

/* 60 FPS frame tick — ONLY active while HUD is visible/fading, detached at idle! */
static gboolean on_frame_tick(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    const double dt = 0.016;
    h->anim_time += dt;
    int64_t now = g_get_monotonic_time();

    if ((h->mode == VOX_MODE_DONE || h->mode == VOX_MODE_WARNING) && h->auto_hide_secs > 0.0) {
        if ((double)(now - h->mode_started_us) / 1e6 >= h->auto_hide_secs) {
            h->target_opacity = 0.0;
        }
    }

    double op = vox_spring_step(&h->opacity_spring, h->target_opacity, dt);
    double clamped = CLAMP(op, 0.0, 1.0);
    if (h->target_opacity == 0.0 && clamped <= 0.015 && fabs(h->opacity_spring.velocity) < 0.2) {
        vox_spring_reset(&h->opacity_spring, 0.0);
        gtk_widget_set_opacity(h->win, 0.0);
        gtk_widget_set_visible(h->win, FALSE);
        h->mode = VOX_MODE_HIDDEN;
        /* Detach timer so idle CPU usage drops to literally 0.00%! */
        h->tick_id = 0;
        return G_SOURCE_REMOVE;
    }

    gtk_widget_set_opacity(h->win, clamped);
    gtk_widget_queue_draw(h->glow_area);

    if (h->mode == VOX_MODE_RECORDING) {
        double seg = fmax(0.0, (double)(now - h->record_started_us) / 1e6);
        double total = h->accumulated_secs + seg;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%d:%02d", (int)total / 60, (int)total % 60);
        gtk_label_set_text(GTK_LABEL(h->timer_label), tbuf);

        if (!h->preview_mode) {
            double rem = (double)h->max_duration_secs - seg;
            if (rem > 0.0 && rem <= 15.0) {
                char wbuf[64];
                snprintf(wbuf, sizeof(wbuf), "Recording limit in %ds", (int)ceil(rem));
                gtk_widget_add_css_class(h->timer_label, "warn-near");
                gtk_label_set_text(GTK_LABEL(h->warn_label), wbuf);
                gtk_widget_set_visible(h->warn_label, TRUE);
            } else if (rem <= 0.0) {
                gtk_widget_add_css_class(h->timer_label, "warn-near");
                gtk_label_set_text(GTK_LABEL(h->warn_label), "Recording limit reached — transcribing");
                gtk_widget_set_visible(h->warn_label, TRUE);
            }
        } else {
            /* Synthetic organic voice wave for `voxglow preview`. */
            double synth = 0.42 + 0.38 * sin(h->anim_time * 5.2) * cos(h->anim_time * 2.1);
            memmove(&h->raw_levels[0], &h->raw_levels[1], (NUM_BARS - 1) * sizeof(double));
            h->raw_levels[NUM_BARS - 1] = CLAMP(fabs(synth), 0.10, 0.96);
            h->current_db = -42.0 + 30.0 * h->raw_levels[NUM_BARS - 1];
        }

        for (size_t i = 0; i < NUM_BARS; i++) {
            double pos = ((double)i / (double)(NUM_BARS - 1)) * 2.0 - 1.0;
            double env = 0.58 + 0.42 * cos(pos * G_PI * 0.48);
            double target = CLAMP(fmax(0.08, h->raw_levels[i] * env), 0.08, 1.0);
            double v = vox_spring_step(&h->bar_springs[i], target, dt);
            h->bar_springs[i].value = CLAMP(v, 0.06, 1.05);
        }

        double gate_db = h->cfg.audio_noise_gate_db;
        double ceil_db = fmax(gate_db + 6.0, h->cfg.audio_ceiling_db);
        double vt = (h->current_db > gate_db)
            ? CLAMP(((h->current_db - gate_db) / (ceil_db - gate_db)) * h->cfg.audio_gain, 0.0, 1.0)
            : 0.0;
        double v = CLAMP(vox_spring_step(&h->vol_spring, vt, dt), 0.0, 1.0);
        h->vol_spring.value = v;
        h->peak_vol = (v > h->peak_vol) ? v : fmax(v, h->peak_vol - 0.009);

        gtk_widget_queue_draw(h->glyph_area);
        gtk_widget_queue_draw(h->wave_area);
        gtk_widget_queue_draw(h->vol_area);

    } else if (h->mode == VOX_MODE_TRANSCRIBING || h->mode == VOX_MODE_PAUSED) {
        gtk_widget_queue_draw(h->glyph_area);
        if (h->mode == VOX_MODE_TRANSCRIBING) {
            gtk_widget_queue_draw(h->wave_area);
        }
    } else if (h->mode == VOX_MODE_DONE || h->mode == VOX_MODE_WARNING) {
        gtk_widget_queue_draw(h->glyph_area);
        gtk_widget_queue_draw(h->progress_area);
    }

    return G_SOURCE_CONTINUE;
}

static void hud_ensure_ticking(HudApp *h) {
    if (!h->tick_id) {
        h->tick_id = g_timeout_add(16, on_frame_tick, h);
    }
}

static void hud_stop_ticking(HudApp *h) {
    if (h->tick_id) {
        g_source_remove(h->tick_id);
        h->tick_id = 0;
    }
}

/* Cairo draw callbacks */
static void on_draw_glow(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;

    double pw = (double)gtk_widget_get_width(h->shell);
    double ph = (double)gtk_widget_get_height(h->shell);
    if (pw < 10.0) pw = 420.0;
    if (ph < 10.0) ph = 52.0;

    double cx = (double)w * 0.5;
    double cy = (double)h_px * 0.5;
    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(h->shell, h->glow_area, &bounds) && bounds.size.width > 1.0f) {
        cx = (double)bounds.origin.x + (double)bounds.size.width * 0.5;
        cy = (double)bounds.origin.y + (double)bounds.size.height * 0.5;
        pw = (double)bounds.size.width;
        ph = (double)bounds.size.height;
    }

    VoxGlowFrame frame = {
        .width       = (double)w,
        .height      = (double)h_px,
        .pill_w      = pw,
        .pill_h      = ph,
        .pill_cx     = cx,
        .pill_cy     = cy,
        .anim_time   = h->anim_time,
        .voice_level = h->vol_spring.value,
        .mode        = h->mode,
    };

    /* Compute floating caption bounds so Cairo paints a soft blurry readability mist behind it. */
    if (gtk_widget_get_visible(h->msg_label)) {
        graphene_rect_t cb;
        if (gtk_widget_compute_bounds(h->msg_label, h->glow_area, &cb) && cb.size.width > 4.0f) {
            frame.caption_visible = true;
            frame.caption_cx      = (double)cb.origin.x + (double)cb.size.width * 0.5;
            frame.caption_cy      = (double)cb.origin.y + (double)cb.size.height * 0.5;
            frame.caption_w       = (double)cb.size.width;
            frame.caption_h       = (double)cb.size.height;
            frame.caption_alpha   = gtk_widget_has_css_class(h->msg_label, "preview-settling") ? 0.78 : 1.0;
        }
    }
    vox_render_ambient_glow(cr, &frame, &h->cfg, &h->theme);
}

static void on_draw_glyph(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    vox_render_glyph(cr, (double)w, (double)h_px, h->mode, h->anim_time, h->vol_spring.value, &h->theme);
}

static void on_draw_wave(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    double vals[NUM_BARS];
    for (size_t i = 0; i < NUM_BARS; i++) vals[i] = h->bar_springs[i].value;
    vox_render_waveform(cr, (double)w, (double)h_px, h->mode, h->anim_time, vals, NUM_BARS, &h->cfg, &h->theme);
}

static void on_draw_vol(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    vox_render_volume(cr, (double)w, (double)h_px, h->vol_spring.value, h->peak_vol, &h->cfg, &h->theme);
}

static void on_draw_progress(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    HudApp *h = (HudApp *)userdata;
    if (h->auto_hide_secs <= 0.0) return;
    double elapsed = (double)(g_get_monotonic_time() - h->mode_started_us) / 1e6;
    double frac = 1.0 - (elapsed / h->auto_hide_secs);
    vox_render_wavy_progress(cr, (double)w, (double)h_px, frac, h->anim_time, h->mode, &h->theme);
}

/* Built-in visual showcase for `voxglow preview`. */
static gboolean on_preview_step(gpointer userdata) {
    HudApp *h = (HudApp *)userdata;
    switch (h->preview_step++) {
        case 0:
            hud_on_asr_state(h, VOX_ASR_RECORDING);
            gtk_label_set_markup(
                GTK_LABEL(h->msg_label),
                "<span size=\"12288\" weight=\"400\">softly </span>"
                "<span size=\"14848\" weight=\"500\">speaking, then </span>"
                "<span size=\"17408\" weight=\"600\">em</span>"
                "<span size=\"19968\" weight=\"700\">pha</span>"
                "<span size=\"20992\" weight=\"700\">si</span>"
                "<span size=\"18432\" weight=\"600\">zing</span>"
                "<span size=\"14848\" weight=\"500\"> key words live</span>"
            );
            h->has_live_text = true;
            hud_set_msg_style(h, "preview-live", true);
            return G_SOURCE_CONTINUE;
        case 1:
            hud_enter_paused(h);
            gtk_label_set_text(GTK_LABEL(h->msg_label), "Buffered segment while paused...");
            hud_set_msg_style(h, "preview-settling", true);
            return G_SOURCE_CONTINUE;
        case 2:
            hud_on_asr_state(h, VOX_ASR_TRANSCRIBING);
            gtk_label_set_text(GTK_LABEL(h->status_label), "Polishing");
            gtk_label_set_text(GTK_LABEL(h->msg_label),
                               "Live caption floating cleanly above the voice pill — readable over any window.");
            hud_set_msg_style(h, "preview-streaming", true);
            return G_SOURCE_CONTINUE;
        default:
            g_application_quit(G_APPLICATION(gtk_window_get_application(GTK_WINDOW(h->win))));
            return G_SOURCE_REMOVE;
    }
}

static void on_activate(GtkApplication *app, gpointer userdata) {
    HudApp *h = (HudApp *)userdata;

    h->css_provider = gtk_css_provider_new();
    g_autofree char *css = vox_theme_build_css(&h->theme);
    gtk_css_provider_load_from_string(h->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(h->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    h->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->win), TRUE);
    gtk_widget_set_focusable(h->win, FALSE);
    g_signal_connect(h->win, "map",     G_CALLBACK(hud_apply_click_through), NULL);
    g_signal_connect(h->win, "realize", G_CALLBACK(hud_apply_click_through), NULL);

    gtk_layer_init_for_window(GTK_WINDOW(h->win));
    gtk_layer_set_namespace(GTK_WINDOW(h->win), "voxtype-hud");
    gtk_layer_set_layer(GTK_WINDOW(h->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(h->win), -1);

    h->overlay = gtk_overlay_new();

    h->glow_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(h->glow_area, TRUE);
    gtk_widget_set_vexpand(h->glow_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->glow_area), on_draw_glow, h, NULL);
    gtk_overlay_set_child(GTK_OVERLAY(h->overlay), h->glow_area);

    h->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    h->shell   = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_add_css_class(h->shell, "hud-shell");
    gtk_widget_set_halign(h->shell, GTK_ALIGN_CENTER);

    GtkWidget *top_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
    gtk_widget_set_valign(top_row, GTK_ALIGN_CENTER);

    h->glyph_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->glyph_area), 24);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->glyph_area), 24);
    gtk_widget_set_valign(h->glyph_area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->glyph_area), on_draw_glyph, h, NULL);

    h->timer_label = gtk_label_new("0:00");
    gtk_widget_add_css_class(h->timer_label, "hud-timer");
    gtk_widget_set_valign(h->timer_label, GTK_ALIGN_CENTER);

    h->status_label = gtk_label_new("");
    gtk_widget_add_css_class(h->status_label, "hud-status");
    gtk_widget_set_valign(h->status_label, GTK_ALIGN_CENTER);
    gtk_widget_set_visible(h->status_label, FALSE);

    h->wave_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->wave_area), 184);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->wave_area), 30);
    gtk_widget_set_valign(h->wave_area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->wave_area), on_draw_wave, h, NULL);

    h->vol_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->vol_area), 54);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->vol_area), 10);
    gtk_widget_set_valign(h->vol_area, GTK_ALIGN_CENTER);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->vol_area), on_draw_vol, h, NULL);

    h->chip_label = gtk_label_new("F12");
    gtk_widget_add_css_class(h->chip_label, "hud-chip");
    gtk_widget_set_valign(h->chip_label, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(top_row), h->glyph_area);
    gtk_box_append(GTK_BOX(top_row), h->timer_label);
    gtk_box_append(GTK_BOX(top_row), h->status_label);
    gtk_box_append(GTK_BOX(top_row), h->wave_area);
    gtk_box_append(GTK_BOX(top_row), h->vol_area);
    gtk_box_append(GTK_BOX(top_row), h->chip_label);

    /* Floating caption label — lives OUTSIDE the voice card, centered at 1.5x card width. */
    h->msg_label = gtk_label_new("");
    gtk_widget_add_css_class(h->msg_label, "hud-caption");
    gtk_widget_set_halign(h->msg_label, GTK_ALIGN_CENTER);
    gtk_label_set_wrap(GTK_LABEL(h->msg_label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(h->msg_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(h->msg_label), 54);
    gtk_label_set_lines(GTK_LABEL(h->msg_label), 3);
    gtk_label_set_ellipsize(GTK_LABEL(h->msg_label), PANGO_ELLIPSIZE_START);
    gtk_label_set_justify(GTK_LABEL(h->msg_label), GTK_JUSTIFY_CENTER);
    gtk_label_set_xalign(GTK_LABEL(h->msg_label), 0.5f);
    gtk_widget_set_visible(h->msg_label, FALSE);

    h->warn_label = gtk_label_new("");
    gtk_widget_add_css_class(h->warn_label, "hud-warning-banner");
    gtk_label_set_wrap(GTK_LABEL(h->warn_label), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(h->warn_label), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(h->warn_label), 56);
    gtk_label_set_xalign(GTK_LABEL(h->warn_label), 0.0f);
    gtk_widget_set_visible(h->warn_label, FALSE);

    h->progress_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->progress_area), 8);
    gtk_widget_set_hexpand(h->progress_area, TRUE);
    gtk_widget_set_margin_top(h->progress_area, 8);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->progress_area), on_draw_progress, h, NULL);
    gtk_widget_set_visible(h->progress_area, FALSE);

    gtk_box_append(GTK_BOX(h->shell), top_row);
    gtk_box_append(GTK_BOX(h->shell), h->warn_label);
    gtk_box_append(GTK_BOX(h->shell), h->progress_area);

    gtk_box_append(GTK_BOX(h->wrapper), h->msg_label);
    gtk_box_append(GTK_BOX(h->wrapper), h->shell);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->overlay), h->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(h->overlay), h->wrapper, FALSE);

    hud_apply_position(h);

    gtk_window_set_child(GTK_WINDOW(h->win), h->overlay);
    gtk_widget_set_opacity(h->win, 0.0);
    gtk_widget_set_visible(h->win, FALSE);

    if (h->preview_mode) {
        on_preview_step(h);
        h->preview_timer_id = g_timeout_add_seconds(3, on_preview_step, h);
    } else {
        /* Watch $XDG_RUNTIME_DIR/voxtype/ via kernel inotify -> zero polling CPU! */
        g_autoptr(GFile) dir = g_file_new_for_path(h->paths.dir);
        h->dir_monitor = g_file_monitor_directory(dir, G_FILE_MONITOR_NONE, NULL, NULL);
        if (h->dir_monitor) {
            g_signal_connect(h->dir_monitor, "changed", G_CALLBACK(on_runtime_dir_changed), h);
        }
        try_connect_audio_sock(h);

        /* Sync initial state if ASR daemon is already recording when HUD starts. */
        VoxAsrState st = vox_asr_backend()->get_state(&h->paths);
        if (st != VOX_ASR_IDLE) {
            hud_on_asr_state(h, st);
        }
    }
}

int vox_hud_run(const VoxHudOptions *opts) {
    HudApp h = {0};
    h.config_path       = opts->config_path ? g_strdup(opts->config_path) : vox_config_default_path();
    h.position_override = g_strdup(opts->position_override);
    h.palette_override  = g_strdup(opts->palette_override);
    h.colors_path       = vox_theme_colors_path();
    h.preview_mode      = opts->preview_mode;

    vox_paths_init(&h.paths);
    vox_config_load(&h.cfg, h.config_path, h.position_override, h.palette_override);
    vox_theme_load(&h.theme, h.colors_path);

    h.config_mtime         = vox_file_mtime_us(h.config_path);
    h.colors_mtime         = vox_file_mtime_us(h.colors_path);
    h.last_notice_mtime    = vox_file_mtime_us(h.paths.last_notice);
    h.last_pause_buf_mtime = vox_file_mtime_us(h.paths.pause_buffer);
    h.max_duration_secs    = vox_asr_backend()->max_duration_secs();
    h.preview              = opts->preview_mode ? NULL : vox_preview_backend()->create();

    vox_spring_init(&h.opacity_spring, 0.0, 210.0, 24.0);
    vox_spring_init(&h.vol_spring,     0.0, 250.0, 21.0);
    for (size_t i = 0; i < NUM_BARS; i++) {
        vox_spring_init(&h.bar_springs[i], 0.08, 330.0, 22.0);
    }

    const char *app_id = opts->preview_mode ? "io.github.voxglow.Preview" : "io.github.voxglow.Hud";
    GApplicationFlags flags = opts->preview_mode ? G_APPLICATION_NON_UNIQUE : G_APPLICATION_DEFAULT_FLAGS;
    GtkApplication *app = gtk_application_new(app_id, flags);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), &h);

    /* Pass 0 args so GTK does not reject voxglow CLI flags like --position. */
    int rc = g_application_run(G_APPLICATION(app), 0, NULL);

    hud_stop_ticking(&h);
    hud_close_audio_socket(&h);
    if (h.preview) {
        vox_preview_backend()->destroy(h.preview);
        h.preview = NULL;
    }
    if (h.audio_reconnect_id) g_source_remove(h.audio_reconnect_id);
    if (h.preview_timer_id)   g_source_remove(h.preview_timer_id);
    g_clear_object(&h.dir_monitor);
    g_clear_object(&h.css_provider);
    g_object_unref(app);

    vox_config_clear(&h.cfg);
    vox_paths_clear(&h.paths);
    g_free(h.config_path);
    g_free(h.position_override);
    g_free(h.palette_override);
    g_free(h.colors_path);
    return rc;
}
