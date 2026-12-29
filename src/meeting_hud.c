/* Unified Rosie Meeting Hub HUD — built directly on the shared `ui_pill` + `rosie_dock`
 * component used by Quick Settings (`settings.c`).
 *
 * ZERO separate visual design:
 *   - Identical 1440x440 Vulkan 144 Hz GPU-upscaled 3-color ambient glow (`vox_dock_snapshot_glow`)
 *   - Identical 46px frosted smoked-obsidian pill (`vox_dock_build_pill_css`, `rosie-hud` blur)
 *   - Identical macOS Dock magnification + clipped in-place bottom glow (`vox_dock_draw_rail`)
 *   - Identical smooth open/close & width-morph springs (`RosieDockState`)
 *   - Exclusive keyboard focus (`KEYBOARD_MODE_EXCLUSIVE`) while interactive so YouTube/Chrome
 *     can NEVER steal arrow keys / Enter / Esc; empty click-through region when collapsed!
 */
#include "meeting_hud.h"
#include "ui_overlay.h"

#include "core/rosie_base.h"
#include "core/rosie_dock.h"
#include "core/rosie_mascot.h"
#include "core/rosie_meeting.h"
#include "core/rosie_meeting_ui.h"
#include "core/rosie_synth.h"
#include "deliver.h"
#include "mascot_render.h"
#include "render.h"
#include "ui_pill.h"

#include <cairo.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MTG_PILL_COLLAPSED_W 236.0
#define MTG_PILL_INPUT_W     520.0
#define MTG_PILL_NUDGE_W     380.0
#define MTG_BADGE_SIZE        52

typedef struct _MeetingGlowCanvas {
    GtkWidget      parent_instance;
    VoxMeetingHud *hud;
} MeetingGlowCanvas;

typedef struct _MeetingGlowCanvasClass {
    GtkWidgetClass parent_class;
} MeetingGlowCanvasClass;

G_DEFINE_TYPE(MeetingGlowCanvas, meeting_glow_canvas, GTK_TYPE_WIDGET)

struct VoxMeetingHud {
    GtkApplication    *app;
    VoxMeetingEngine  *engine;
    const VoxConfig   *cfg;
    VoxTheme           theme;
    VoxDockRenderer   *dock_r;
    RosieDockState     dock;
    RosieDockLayout    last_layout;
    RosieMeetingHubUi  ui;

    GtkWidget         *win;
    GtkWidget         *overlay;
    GtkWidget         *bg_area;
    GtkWidget         *wrapper;
    GtkWidget         *pill_box;
    GtkWidget         *pill_area;
    GtkWidget         *input_entry;
    GtkCssProvider    *css_provider;

    bool               visible;
    bool               capture_veiled;
    bool               want_kbd;
    bool               return_to_hub;
    int                last_pill_w;
    int                last_edge_margin;
    guint              tick_id;
    int64_t            last_tick_us;

    /* Optional subtle top-right Wild Rose mascot indicator while recording (`[meeting] live_indicator`) */
    GtkWidget         *badge_win;
    GtkWidget         *badge_area;
    guint              badge_tick_id;
    int64_t            badge_last_tick_us;
    bool               badge_visible;
    double             badge_opacity;
    RosieMascotEngine  badge_mascot;
    RosieMascotPose    badge_pose;

    VoxMeetingSnapshot snap;
    char              *nudge_app;
    int64_t            nudge_until_us;
    VoxMeetingNudgeDismissCb nudge_dismiss_cb;
    void              *nudge_dismiss_ud;
    int64_t            last_seen_answer_us;
    double             answer_scroll;
    double             answer_scroll_target;
    int                last_region_x;
    int                last_region_y;
    int                last_region_w;
    int                last_region_h;
};

static bool hud_is_recording(const VoxMeetingHud *h) {
    return h->snap.active || h->snap.summarizing;
}

static bool hud_nudge_active(const VoxMeetingHud *h) {
    return h->nudge_app && h->nudge_app[0] && g_get_monotonic_time() < h->nudge_until_us;
}

static void hud_play_sfx(const VoxMeetingHud *h, RosieSfxKind kind) {
    if (h && h->cfg && h->cfg->audio_sound_effects) {
        rosie_synth_play(kind, h->cfg->audio_sound_volume);
    }
}

static void hud_sync_input_region(VoxMeetingHud *h, bool force) {
    if (!h || !h->win) return;
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(h->win));
    if (!surf) return;

    bool interactive = rosie_mhub_ui_wants_keyboard(&h->ui);
    if (interactive) {
        if (force || h->last_region_w != -1) {
            gdk_surface_set_input_region(surf, NULL);
            h->last_region_w = -1;
        }
        return;
    }

    /* Collapsed recording pill or passive Call Nudge: ONLY the pill rect accepts clicks,
     * leaving 99% of the screen completely click-through AND never stealing keyboard focus! */
    if (h->visible && (hud_is_recording(h) || hud_nudge_active(h)) && h->pill_box) {
        graphene_rect_t pb;
        if (gtk_widget_compute_bounds(h->pill_box, h->win, &pb) && pb.size.width > 8.0f && pb.size.height > 8.0f) {
            cairo_rectangle_int_t r = {
                .x = (int)floor(pb.origin.x),
                .y = (int)floor(pb.origin.y),
                .width  = (int)ceil(pb.size.width),
                .height = (int)ceil(pb.size.height),
            };
            if (force || r.x != h->last_region_x || r.y != h->last_region_y ||
                r.width != h->last_region_w || r.height != h->last_region_h) {
                cairo_region_t *reg = cairo_region_create_rectangle(&r);
                gdk_surface_set_input_region(surf, reg);
                cairo_region_destroy(reg);
                h->last_region_x = r.x;
                h->last_region_y = r.y;
                h->last_region_w = r.width;
                h->last_region_h = r.height;
            }
            return;
        }
    }

    if (force || h->last_region_w != 0) {
        cairo_region_t *empty = cairo_region_create();
        gdk_surface_set_input_region(surf, empty);
        cairo_region_destroy(empty);
        h->last_region_w = 0;
    }
}

static void hud_sync_input_mode(VoxMeetingHud *h) {
    if (!h || !h->win) return;
    /* Call Nudge is strictly passive — NEVER grab KEYBOARD_MODE_EXCLUSIVE while user is typing! */
    bool interactive = rosie_mhub_ui_wants_keyboard(&h->ui);
    if (interactive != h->want_kbd) {
        h->want_kbd = interactive;
        rosie_overlay_set_keyboard_exclusive(GTK_WINDOW(h->win), interactive);
    }

    hud_sync_input_region(h, true);

    bool text_mode = (h->ui.mode == ROSIE_MHUB_NOTE_INPUT || h->ui.mode == ROSIE_MHUB_ASK_INPUT);
    gtk_widget_set_visible(h->pill_area,   !text_mode);
    gtk_widget_set_visible(h->input_entry,  text_mode);
    if (text_mode) {
        gtk_editable_set_text(GTK_EDITABLE(h->input_entry), "");
        gtk_entry_set_placeholder_text(
            GTK_ENTRY(h->input_entry),
            h->ui.mode == ROSIE_MHUB_NOTE_INPUT ? "Add timestamped note..." : "Ask anything about this meeting..."
        );
        gtk_widget_grab_focus(h->input_entry);
    }
}

static void hud_refresh_dock_items(VoxMeetingHud *h) {
    int n = rosie_mhub_ui_item_count(&h->ui);
    if (n > 0) {
        int sel = (h->ui.mode == ROSIE_MHUB_FINISH_TPL) ? h->ui.template_idx : h->ui.selected_idx;
        rosie_dock_set_items(&h->dock, n, sel);
    } else {
        rosie_dock_set_items(&h->dock, 0, 0);
    }
}

static double hud_target_pill_width(VoxMeetingHud *h) {
    if (h->ui.mode == ROSIE_MHUB_NOTE_INPUT || h->ui.mode == ROSIE_MHUB_ASK_INPUT) {
        return MTG_PILL_INPUT_W;
    }
    int n = rosie_mhub_ui_item_count(&h->ui);
    if (n > 0) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        for (int i = 0; i < n && i < ROSIE_DOCK_MAX_ITEMS; i++) {
            labels[i] = rosie_mhub_ui_item_label(&h->ui, i, h->snap.paused);
        }
        return vox_dock_measure_ideal_width(h->dock_r, labels, n, 440.0, 740.0);
    }
    if (h->ui.mode == ROSIE_MHUB_ANSWER) return 440.0;
    if (hud_nudge_active(h)) return MTG_PILL_NUDGE_W;
    return MTG_PILL_COLLAPSED_W;
}

static void hud_reopen_rosie_hub(void) {
    char exe[512] = "";
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1u);
    if (n <= 0) return;
    exe[n] = '\0';
    const char *argv[] = { exe, "settings", NULL };
    gchar **envp = g_get_environ();
    envp = g_environ_setenv(envp, "ROSIE_HUB_PILLAR", "meeting", TRUE);
    (void)g_spawn_async(NULL, (gchar **)argv, envp, G_SPAWN_DEFAULT, NULL, NULL, NULL, NULL);
    g_strfreev(envp);
}

static bool hud_wants_corner_badge(const VoxMeetingHud *h) {
    if (!h || !hud_is_recording(h)) return false;
    bool enabled = (!h->cfg) || h->cfg->meeting_indicator;
    return enabled && (h->ui.mode == ROSIE_MHUB_COLLAPSED);
}

static bool hud_wants_main_pill(const VoxMeetingHud *h) {
    if (!h) return false;
    if (rosie_mhub_ui_wants_keyboard(&h->ui)) return true;
    if (hud_nudge_active(h)) return true;
    if (!hud_is_recording(h)) return false;
    int64_t now = g_get_monotonic_time();
    if (h->snap.subtitle_mode != ROSIE_SUB_OFF && h->snap.subtitle_text[0] &&
        (now - h->snap.subtitle_updated_us) < 8000000LL) {
        return true;
    }
    if (h->snap.flash_msg[0] && now < h->snap.flash_until_us) {
        return true;
    }
    /* When collapsed & quiet, keep the screen clean (the optional top-right mascot indicates recording). */
    return false;
}

static void on_badge_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h || width <= 4 || height <= 4) return;
    double alpha = h->capture_veiled ? 0.0 : CLAMP(h->badge_opacity, 0.0, 1.0);
    if (alpha <= 0.01) return;

    VoxRgb cols[3];
    if (h->cfg) {
        vox_render_resolve_palette_for_lang(h->cfg, &h->theme, h->cfg->primary_language, cols);
    } else {
        cols[0] = (VoxRgb){ 0.94, 0.36, 0.48 };
        cols[1] = cols[0];
        cols[2] = cols[0];
    }
    VoxRgb accent = h->snap.paused
        ? (VoxRgb){ 0.85, 0.72, 0.42 }
        : (VoxRgb){
            CLAMP(cols[0].r * 0.82 + 0.18, 0.0, 1.0),
            CLAMP(cols[0].g * 0.82 + 0.10, 0.0, 1.0),
            CLAMP(cols[0].b * 0.82 + 0.14, 0.0, 1.0),
          };

    double cx = (double)width * 0.5;
    double cy = (double)height * 0.5;
    double r  = fmin((double)width, (double)height) * 0.34;

    /* Subtle dark backing mist so the monoline rose reads crisply on bright or dark windows */
    cairo_pattern_t *pat = cairo_pattern_create_radial(cx, cy, 1.0, cx, cy, r * 1.48);
    cairo_pattern_add_color_stop_rgba(pat, 0.0, 0.05, 0.06, 0.09, 0.52 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 0.7, 0.05, 0.06, 0.09, 0.22 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 1.0, 0.05, 0.06, 0.09, 0.0);
    cairo_set_source(cr, pat);
    cairo_arc(cr, cx, cy, r * 1.48, 0.0, 2.0 * G_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(pat);

    cairo_save(cr);
    cairo_push_group(cr);
    vox_render_mascot_rose(cr, cx, cy, r, &h->badge_pose, &accent, true);
    cairo_pop_group_to_source(cr);
    cairo_paint_with_alpha(cr, (h->snap.paused ? 0.68 : 0.94) * alpha);
    cairo_restore(cr);
}

static void hud_begin_show(VoxMeetingHud *h);

static void on_badge_click(GtkGestureClick *g, int n_press, double x, double y, gpointer ud) {
    (void)g; (void)n_press; (void)x; (void)y;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return;
    h->return_to_hub = false;
    vox_meeting_hud_toggle_hub(h);
}

static gboolean on_badge_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w; (void)clk;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return G_SOURCE_REMOVE;
    int64_t now = g_get_monotonic_time();
    double dt = (h->badge_last_tick_us > 0) ? (double)(now - h->badge_last_tick_us) / 1e6 : (1.0 / 60.0);
    h->badge_last_tick_us = now;
    dt = CLAMP(dt, 0.001, 0.05);

    vox_meeting_snapshot(h->engine, &h->snap);
    if (h->snap.answer_updated_us > h->last_seen_answer_us && h->snap.last_answer[0]) {
        h->last_seen_answer_us = h->snap.answer_updated_us;
        h->answer_scroll = 0.0;
        h->answer_scroll_target = 0.0;
        h->ui.mode = ROSIE_MHUB_ANSWER;
        hud_begin_show(h);
    } else if (hud_wants_main_pill(h) && !h->visible) {
        hud_begin_show(h);
    }

    bool wb = hud_wants_corner_badge(h);
    double target_ba = wb ? 1.0 : 0.0;
    h->badge_opacity += (target_ba - h->badge_opacity) * fmin(1.0, dt * 10.0);
    if (!wb && h->badge_opacity < 0.02) {
        h->badge_opacity = 0.0;
        h->badge_visible = false;
        gtk_widget_set_visible(h->badge_win, FALSE);
        return G_SOURCE_CONTINUE;
    }

    h->dock.anim_time += dt;
    double lvl = fmax((double)h->snap.you_level, (double)h->snap.other_level);
    RosieMascotInput mi;
    memset(&mi, 0, sizeof(mi));
    mi.state = h->snap.summarizing ? ROSIE_MASCOT_POLISHING
             : (h->snap.paused     ? ROSIE_MASCOT_PAUSED : ROSIE_MASCOT_LISTENING);
    mi.voice_level = h->snap.paused ? 0.0 : CLAMP(0.10 + 0.55 * lvl, 0.0, 0.72);
    mi.voice_peak  = mi.voice_level;
    for (int bi = 0; bi < ROSIE_ROSE_PETALS; bi++) {
        mi.band_energy[bi] = mi.voice_level * (0.75 + 0.25 * sin(h->dock.anim_time * 3.0 + (double)bi));
    }
    rosie_mascot_step(&h->badge_mascot, &mi, dt, &h->badge_pose);
    if (h->badge_area) gtk_widget_queue_draw(h->badge_area);
    return G_SOURCE_CONTINUE;
}

static void hud_begin_show(VoxMeetingHud *h) {
    if (!h || !h->win) return;
    hud_refresh_dock_items(h);
    rosie_dock_open(&h->dock);
    double tw = hud_target_pill_width(h);
    if (!h->visible) {
        h->dock.pill_w_spring.value    = tw;
        h->dock.pill_w_spring.velocity = 0.0;
        h->visible = true;
        gtk_widget_set_visible(h->win, TRUE);
        gtk_window_present(GTK_WINDOW(h->win));
    }
    hud_sync_input_mode(h);
}

static void hud_begin_hide(VoxMeetingHud *h) {
    if (!h || !h->visible) return;
    h->ui.mode = ROSIE_MHUB_COLLAPSED;
    g_clear_pointer(&h->nudge_app, g_free);
    h->nudge_until_us = 0;
    rosie_dock_close(&h->dock);
    hud_sync_input_mode(h);
}

static void on_file_picked(GObject *src, GAsyncResult *res, gpointer ud) {
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    g_autoptr(GError) err = NULL;
    g_autoptr(GFile) file = gtk_file_dialog_open_finish(GTK_FILE_DIALOG(src), res, &err);
    if (!file) return;
    g_autofree char *path = g_file_get_path(file);
    if (path && *path && h && h->engine) {
        vox_meeting_transcribe_file_async(h->engine, path, NULL, NULL, NULL);
    }
}

void vox_meeting_hud_open_file_picker(VoxMeetingHud *h) {
    if (!h || !h->win) return;
    GtkFileDialog *dlg = gtk_file_dialog_new();
    gtk_file_dialog_set_title(dlg, "Rosie — Transcribe Audio or Video");

    GtkFileFilter *flt = gtk_file_filter_new();
    gtk_file_filter_set_name(flt, "Audio & Video");
    static const char *const kExts[] = {
        "*.wav", "*.mp3", "*.m4a", "*.ogg", "*.opus", "*.flac", "*.aac",
        "*.mp4", "*.mkv", "*.webm", "*.mov", "*.avi", "*.vma"
    };
    for (size_t i = 0; i < G_N_ELEMENTS(kExts); i++) {
        gtk_file_filter_add_pattern(flt, kExts[i]);
    }
    GListStore *filters = g_list_store_new(GTK_TYPE_FILE_FILTER);
    g_list_store_append(filters, flt);
    gtk_file_dialog_set_filters(dlg, G_LIST_MODEL(filters));
    g_object_unref(flt);
    g_object_unref(filters);

    gtk_file_dialog_open(dlg, GTK_WINDOW(h->win), NULL, on_file_picked, h);
    g_object_unref(dlg);
}

static void hud_execute_cmd(VoxMeetingHud *h, RosieMeetingUiCommand cmd) {
    switch (cmd) {
        case ROSIE_MACT_NONE:
            break;
        case ROSIE_MACT_START_DUAL:
            vox_meeting_start(h->engine, ROSIE_MEETING_DUAL, true);
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_START_SYSTEM:
            vox_meeting_start(h->engine, ROSIE_MEETING_SYSTEM, true);
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_START_SUBTITLES:
            vox_meeting_start_subtitles(h->engine);
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_OPEN_FILE_PICKER:
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_begin_hide(h);
            vox_meeting_hud_open_file_picker(h);
            break;
        case ROSIE_MACT_OPEN_VAULT:
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_begin_hide(h);
            g_spawn_command_line_async("rosie meeting pick", NULL);
            break;
        case ROSIE_MACT_TOGGLE_PAUSE:
            vox_meeting_toggle_pause(h->engine);
            hud_play_sfx(h, ROSIE_SFX_PAUSE);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_BOOKMARK:
            vox_meeting_trigger_bookmark(h->engine);
            hud_play_sfx(h, ROSIE_SFX_SENT);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_OPEN_NOTE:
        case ROSIE_MACT_OPEN_ASK:
            hud_play_sfx(h, ROSIE_SFX_START);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_MISS:
            vox_meeting_ask(h->engine, "Summarize what I just missed in 3 short bullets.", 120000);
            hud_play_sfx(h, ROSIE_SFX_SENT);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_CYCLE_SUBTITLES:
            vox_meeting_cycle_subtitles(h->engine);
            hud_play_sfx(h, ROSIE_SFX_PAUSE);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_OPEN_FINISH:
            hud_play_sfx(h, ROSIE_SFX_PAUSE);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_CANCEL_MEETING: {
            bool ret = h->return_to_hub;
            h->return_to_hub = false;
            vox_meeting_cancel(h->engine);
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            hud_begin_hide(h);
            if (ret) hud_reopen_rosie_hub();
            break;
        }
        case ROSIE_MACT_FINISH_TEMPLATE: {
            h->return_to_hub = false;
            size_t bc = rosie_meeting_builtin_template_count();
            const char *tpl = ((size_t)h->ui.template_idx < bc)
                ? rosie_meeting_builtin_template_name((size_t)h->ui.template_idx)
                : "raw";
            vox_meeting_finish(h->engine, tpl, NULL, NULL);
            hud_play_sfx(h, ROSIE_SFX_SENT);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        }
        case ROSIE_MACT_COPY_ANSWER:
            if (h->snap.last_answer[0]) {
                vox_deliver_copy_wayland(h->snap.last_answer);
                hud_play_sfx(h, ROSIE_SFX_SENT);
            }
            vox_meeting_clear_answer(h->engine);
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_PIN_ANSWER:
            if (h->snap.last_answer[0]) {
                vox_meeting_add_note(h->engine, h->snap.last_answer);
                hud_play_sfx(h, ROSIE_SFX_SENT);
            }
            vox_meeting_clear_answer(h->engine);
            h->ui.mode = ROSIE_MHUB_COLLAPSED;
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
            break;
        case ROSIE_MACT_DISMISS: {
            bool ret = h->return_to_hub && (h->ui.mode == ROSIE_MHUB_COLLAPSED);
            if (ret) h->return_to_hub = false;
            hud_play_sfx(h, ROSIE_SFX_HIDE);
            if (h->snap.last_answer[0]) vox_meeting_clear_answer(h->engine);
            if (hud_wants_main_pill(h)) {
                hud_refresh_dock_items(h);
                hud_sync_input_mode(h);
            } else {
                hud_begin_hide(h);
            }
            if (ret) hud_reopen_rosie_hub();
            break;
        }
    }
}

static void draw_meeting_floating_layer(
    VoxMeetingHud *h,
    cairo_t       *cr,
    int            w,
    int            h_px,
    double         pill_cx,
    double         pill_cy,
    double         pill_h,
    double         ep
) {
    (void)h_px;
    if (ep <= 0.01 || !h->cfg) return;

    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(h->cfg, &h->theme, h->cfg->primary_language, cols);
    VoxRgb ac = {
        CLAMP(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };
    bool above = vox_dock_places_above(h->cfg->position);
    double dir = above ? -1.0 : 1.0;
    double opt_cx = CLAMP(pill_cx, 280.0, (double)w - 280.0);
    double base_y = pill_cy + dir * 60.0;
    int64_t now = g_get_monotonic_time();

    /* Verbatim `settings.c` 4-stop readability mist (<= 0.66 alpha -> Hyprland blurs ONLY the pill!) */
    vox_dock_paint_soft_mist(h->dock_r, cr, opt_cx, pill_cy + dir * 64.0, 500.0, 82.0, 0.90 * ep);

    /* 1. Persistent scrollable Live Q&A Answer Card (no 15 s auto-vanish — stays until Esc/Copy/Pin!) */
    if (h->ui.mode == ROSIE_MHUB_ANSWER && h->snap.last_answer[0]) {
        double box_w = fmin((double)w - 140.0, 780.0);
        double box_h = 200.0;
        double box_x = opt_cx - box_w * 0.5;
        double box_y = above ? fmax(16.0, pill_cy - pill_h * 0.5 - 24.0 - box_h)
                             : (pill_cy + pill_h * 0.5 + 24.0);

        vox_dock_paint_soft_mist(h->dock_r, cr, opt_cx, box_y + box_h * 0.5, box_w * 0.62, box_h * 0.68, 0.94 * ep);

        const char *qhdr = h->snap.last_question[0] ? h->snap.last_question : "Ask Rosie";
        vox_dock_draw_text_smooth(h->dock_r, cr, qhdr, opt_cx, box_y + 10.0, 0,
                                  12, 600, 1.0, ac.r, ac.g, ac.b, 0.96 * ep, true, false);

        cairo_save(cr);
        cairo_rectangle(cr, box_x, box_y + 24.0, box_w, box_h - 28.0);
        cairo_clip(cr);

        PangoLayout *pl = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans");
        pango_font_description_set_size(fd, 11 * PANGO_SCALE);
        pango_font_description_set_weight(fd, PANGO_WEIGHT_MEDIUM);
        pango_layout_set_font_description(pl, fd);
        pango_layout_set_width(pl, (int)(box_w * PANGO_SCALE));
        pango_layout_set_wrap(pl, PANGO_WRAP_WORD_CHAR);
        pango_layout_set_line_spacing(pl, 1.25f);
        pango_layout_set_text(pl, h->snap.last_answer, -1);

        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.72 * ep);
        cairo_move_to(cr, box_x, box_y + 26.0 - h->answer_scroll + 1.5);
        pango_cairo_show_layout(cr, pl);
        cairo_set_source_rgba(cr, 0.97, 0.98, 1.0, 0.96 * ep);
        cairo_move_to(cr, box_x, box_y + 26.0 - h->answer_scroll);
        pango_cairo_show_layout(cr, pl);

        pango_font_description_free(fd);
        g_object_unref(pl);
        cairo_restore(cr);
        return;
    }

    /* 2. Live Subtitles floating cleanly in open space */
    if (h->snap.subtitle_mode != ROSIE_SUB_OFF && h->snap.subtitle_text[0] &&
        (now - h->snap.subtitle_updated_us) < 8000000LL) {
        vox_dock_draw_text_smooth(h->dock_r, cr, h->snap.subtitle_text, opt_cx, base_y, 0,
                                  14, 600, 1.0, 0.98, 0.99, 1.0, 0.98 * ep, true, false);
        return;
    }

    /* 3. Exact Quick-Settings floating header + subtle focus aura above the pill */
    bool moving = fabs(h->dock.enter_spring.velocity) > 0.02 || fabs(h->dock.lens_spring.velocity) > 0.01;
    if (h->ui.mode == ROSIE_MHUB_LAUNCHER) {
        vox_dock_paint_soft_aura(h->dock_r, cr, opt_cx, base_y, 76.0, 20.0, ac, 0.65 * ep);
        vox_dock_draw_text_smooth(h->dock_r, cr, "Meeting", opt_cx, base_y, 0,
                                  14, 600, 1.0, 0.98, 0.99, 1.0, 0.95 * ep, true, moving);
    } else if (h->ui.mode == ROSIE_MHUB_ACTIONS) {
        char dur[24], meta[96];
        rosie_meeting_fmt_time(h->snap.elapsed_ms, dur, sizeof(dur));
        snprintf(meta, sizeof(meta), "%s  ·  %s  ·  %zu marks",
                 dur,
                 h->snap.capture_mode == ROSIE_MEETING_SYSTEM ? "System" : "Dual",
                 h->snap.bookmark_count);
        vox_dock_paint_soft_aura(h->dock_r, cr, opt_cx, base_y, 92.0, 20.0, ac, 0.65 * ep);
        vox_dock_draw_text_smooth(h->dock_r, cr, meta, opt_cx, base_y, 0,
                                  13, 600, 1.0, ac.r, ac.g, ac.b, 0.96 * ep, true, moving);
    } else if (h->ui.mode == ROSIE_MHUB_FINISH_TPL) {
        vox_dock_paint_soft_aura(h->dock_r, cr, opt_cx, base_y, 92.0, 20.0, ac, 0.65 * ep);
        vox_dock_draw_text_smooth(h->dock_r, cr, "Summary Template", opt_cx, base_y, 0,
                                  14, 600, 1.0, 0.98, 0.99, 1.0, 0.95 * ep, true, moving);
    } else if (h->ui.mode == ROSIE_MHUB_NOTE_INPUT) {
        vox_dock_draw_text_smooth(h->dock_r, cr, "Quick Note", opt_cx, base_y, 0,
                                  14, 600, 1.0, ac.r, ac.g, ac.b, 0.95 * ep, true, moving);
    } else if (h->ui.mode == ROSIE_MHUB_ASK_INPUT) {
        vox_dock_draw_text_smooth(h->dock_r, cr, "Ask Rosie", opt_cx, base_y, 0,
                                  14, 600, 1.0, ac.r, ac.g, ac.b, 0.95 * ep, true, moving);
    } else if (h->snap.flash_msg[0] && now < h->snap.flash_until_us) {
        vox_dock_draw_text_smooth(h->dock_r, cr, h->snap.flash_msg, opt_cx, base_y, 0,
                                  13, 600, 1.0, ac.r, ac.g, ac.b, 0.94 * ep, true, moving);
    }
}

static void meeting_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    MeetingGlowCanvas *self = (MeetingGlowCanvas *)widget;
    VoxMeetingHud *h = self->hud;
    if (!h || !h->dock_r || !h->cfg) return;

    int w = gtk_widget_get_width(widget);
    int h_px = gtk_widget_get_height(widget);
    if (w <= 4 || h_px <= 4) return;
    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    if (ep <= 0.005) return;

    graphene_rect_t pb;
    bool above = vox_dock_places_above(h->cfg->position);
    double pill_cx = (double)w * 0.5;
    double pill_cy = above ? ((double)h_px - (double)h->cfg->edge_margin_px - VOX_DOCK_PILL_H * 0.5)
                           : ((double)h->cfg->edge_margin_px + VOX_DOCK_PILL_H * 0.5);
    double pill_w  = h->dock.pill_w_spring.value;
    double pill_h  = (double)VOX_DOCK_PILL_H;
    if (gtk_widget_compute_bounds(h->pill_box, widget, &pb)) {
        pill_cx = pb.origin.x + pb.size.width  * 0.5;
        pill_cy = pb.origin.y + pb.size.height * 0.5;
        pill_w  = pb.size.width;
        pill_h  = pb.size.height;
    }

    double lvl = 0.24;
    if (hud_is_recording(h)) {
        lvl = CLAMP(0.24 + 0.76 * fmax((double)h->snap.you_level, (double)h->snap.other_level), 0.24, 1.0);
    }

    vox_dock_snapshot_glow(
        h->dock_r, snap, w, h_px, pill_cx, pill_cy, pill_w, pill_h,
        h->cfg, &h->theme, h->cfg->primary_language, ep, lvl, h->dock.anim_time
    );

    float band_y0 = above ? fmaxf(0.0f, (float)(pill_cy - 220.0)) : 0.0f;
    float band_y1 = above ? (float)h_px : fminf((float)h_px, (float)(pill_cy + 220.0));
    graphene_rect_t band = GRAPHENE_RECT_INIT(0.0f, band_y0, (float)w, fmaxf(4.0f, band_y1 - band_y0));
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &band);
    draw_meeting_floating_layer(h, cr, w, h_px, pill_cx, pill_cy, pill_h, ep);
    cairo_destroy(cr);
}

static void meeting_glow_canvas_class_init(MeetingGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = meeting_glow_canvas_snapshot;
}

static void meeting_glow_canvas_init(MeetingGlowCanvas *self) {
    self->hud = NULL;
    gtk_widget_set_can_target(GTK_WIDGET(self), FALSE);
}

static GtkWidget *meeting_glow_canvas_new(VoxMeetingHud *hud) {
    MeetingGlowCanvas *c = (MeetingGlowCanvas *)g_object_new(meeting_glow_canvas_get_type(), NULL);
    c->hud = hud;
    return GTK_WIDGET(c);
}

static void on_draw_pill(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h || !h->dock_r || !h->cfg || width <= 4 || height <= 4) return;
    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    if (ep <= 0.01) return;

    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(h->cfg, &h->theme, h->cfg->primary_language, cols);

    int n = rosie_mhub_ui_item_count(&h->ui);
    if (n > 0) {
        const char *labels[ROSIE_DOCK_MAX_ITEMS];
        for (int i = 0; i < n && i < ROSIE_DOCK_MAX_ITEMS; i++) {
            labels[i] = rosie_mhub_ui_item_label(&h->ui, i, h->snap.paused);
        }
        vox_dock_draw_rail(
            h->dock_r, cr, width, height, &h->dock, labels, n,
            cols, ep, 1.0, &h->last_layout
        );
        return;
    }

    double cy = (double)height * 0.5;
    if (h->ui.mode == ROSIE_MHUB_ANSWER) {
        vox_dock_draw_text_smooth(h->dock_r, cr,
                                  "Enter: Copy   ·   N: Pin as Note   ·   ↑↓ Scroll   ·   Esc: Close",
                                  (double)width * 0.5, cy, 0, 11, 600, 1.0,
                                  0.96, 0.97, 1.0, 0.90 * ep, false, false);
        return;
    }
    if (hud_nudge_active(h)) {
        char msg[112];
        snprintf(msg, sizeof(msg), "%s active  ·  Click to Record  ·  ✕", h->nudge_app);
        vox_dock_draw_text_smooth(h->dock_r, cr, msg, (double)width * 0.5, cy, 0, 12, 600, 1.0,
                                  0.96, 0.97, 1.0, 0.92 * ep, false, false);
        return;
    }

    bool paused = h->snap.paused;
    bool finalz = h->snap.summarizing;
    double pulse = paused ? 0.45 : (0.72 + 0.28 * sin(h->dock.anim_time * 4.2));

    vox_dock_paint_soft_aura(h->dock_r, cr, 22.0, cy, 12.0, 12.0, cols[0], 0.85 * pulse * ep);
    cairo_arc(cr, 22.0, cy, 3.8, 0.0, 2.0 * G_PI);
    cairo_set_source_rgba(cr, cols[0].r * 0.5 + 0.5, cols[0].g * 0.35 + 0.25, cols[0].b * 0.35 + 0.25, pulse * ep);
    cairo_fill(cr);

    char dur[24] = "00:00";
    rosie_meeting_fmt_time(h->snap.elapsed_ms, dur, sizeof(dur));
    const char *lbl = finalz ? "Summarizing" : (paused ? "Paused" : dur);
    vox_dock_draw_text_smooth(h->dock_r, cr, lbl, 38.0, cy, -1, 12, 600, 1.0, 0.96, 0.97, 1.0, 0.95 * ep, false, false);

    double mic_l = CLAMP((double)h->snap.you_level, 0.05, 1.0);
    double sys_l = CLAMP((double)h->snap.other_level, 0.05, 1.0);
    const int nbars = 12;
    double bx0 = (double)width - 20.0 - (double)(nbars - 1) * 5.2;
    for (int i = 0; i < nbars; i++) {
        bool is_sys = (i >= nbars / 2);
        double lvl  = is_sys ? sys_l : mic_l;
        double wave = 0.5 + 0.5 * sin(h->dock.anim_time * 6.5 + (double)i * 0.72);
        double bh   = 4.0 + (18.0 * lvl * (0.45 + 0.55 * wave));
        VoxRgb c    = is_sys ? cols[2] : cols[0];
        double x    = bx0 + (double)i * 5.2;
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_width(cr, 2.4);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, (paused ? 0.35 : 0.88) * ep);
        cairo_move_to(cr, x, cy - bh * 0.5);
        cairo_line_to(cr, x, cy + bh * 0.5);
        cairo_stroke(cr);
    }
}

static gboolean on_key_pressed(
    GtkEventControllerKey *ctrl,
    guint                  keyval,
    guint                  keycode,
    GdkModifierType        state,
    gpointer               ud
) {
    (void)ctrl; (void)keycode; (void)state;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return FALSE;

    if (keyval == GDK_KEY_Escape) {
        if (hud_nudge_active(h) && h->ui.mode == ROSIE_MHUB_COLLAPSED) {
            if (h->nudge_dismiss_cb && h->nudge_app) {
                h->nudge_dismiss_cb(h->nudge_app, h->nudge_dismiss_ud);
            }
            hud_play_sfx(h, ROSIE_SFX_HIDE);
            hud_begin_hide(h);
            return TRUE;
        }
        RosieMeetingUiCommand cmd = rosie_mhub_ui_escape(&h->ui);
        hud_execute_cmd(h, cmd);
        return TRUE;
    }

    if (h->ui.mode == ROSIE_MHUB_NOTE_INPUT || h->ui.mode == ROSIE_MHUB_ASK_INPUT) {
        return FALSE;
    }

    if (h->ui.mode == ROSIE_MHUB_ANSWER) {
        if (keyval == GDK_KEY_Up)   { h->answer_scroll_target = fmax(0.0, h->answer_scroll_target - 48.0); return TRUE; }
        if (keyval == GDK_KEY_Down) { h->answer_scroll_target += 48.0; return TRUE; }
        if (keyval == GDK_KEY_n || keyval == GDK_KEY_N) {
            hud_execute_cmd(h, ROSIE_MACT_PIN_ANSWER);
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_c || keyval == GDK_KEY_C) {
            RosieMeetingUiCommand cmd = rosie_mhub_ui_confirm(&h->ui, -1, "general");
            hud_execute_cmd(h, cmd);
            return TRUE;
        }
        return TRUE;
    }

    if (hud_nudge_active(h) && h->ui.mode == ROSIE_MHUB_COLLAPSED) {
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
            g_clear_pointer(&h->nudge_app, g_free);
            h->nudge_until_us = 0;
            hud_execute_cmd(h, ROSIE_MACT_START_DUAL);
        }
        return TRUE;
    }

    if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
        rosie_mhub_ui_step(&h->ui, -1);
        hud_refresh_dock_items(h);
        hud_play_sfx(h, ROSIE_SFX_PAUSE);
        return TRUE;
    }
    if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l || keyval == GDK_KEY_Tab) {
        rosie_mhub_ui_step(&h->ui, +1);
        hud_refresh_dock_items(h);
        hud_play_sfx(h, ROSIE_SFX_PAUSE);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
        RosieMeetingUiCommand cmd = rosie_mhub_ui_confirm(
            &h->ui, -1, (h->cfg && h->cfg->meeting_template) ? h->cfg->meeting_template : "general"
        );
        hud_execute_cmd(h, cmd);
        return TRUE;
    }
    return TRUE;
}

static void on_entry_activate(GtkEntry *entry, gpointer ud) {
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return;
    const char *txt = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (txt && *txt) {
        if (h->ui.mode == ROSIE_MHUB_NOTE_INPUT) {
            vox_meeting_add_note(h->engine, txt);
        } else if (h->ui.mode == ROSIE_MHUB_ASK_INPUT) {
            vox_meeting_ask(h->engine, txt, 0);
        }
        hud_play_sfx(h, ROSIE_SFX_SENT);
    }
    h->ui.mode = ROSIE_MHUB_COLLAPSED;
    hud_refresh_dock_items(h);
    hud_sync_input_mode(h);
}

static void on_pill_click(GtkGestureClick *g, int n_press, double x, double y, gpointer ud) {
    (void)n_press; (void)y;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return;
    guint btn = gtk_gesture_single_get_current_button(GTK_GESTURE_SINGLE(g));
    if (hud_nudge_active(h) && h->ui.mode == ROSIE_MHUB_COLLAPSED) {
        double pw = (double)gtk_widget_get_width(h->pill_area);
        if (btn == 3 || (pw > 60.0 && x >= pw - 42.0)) {
            if (h->nudge_dismiss_cb && h->nudge_app) {
                h->nudge_dismiss_cb(h->nudge_app, h->nudge_dismiss_ud);
            }
            hud_play_sfx(h, ROSIE_SFX_HIDE);
            hud_begin_hide(h);
            return;
        }
        g_clear_pointer(&h->nudge_app, g_free);
        h->nudge_until_us = 0;
        hud_execute_cmd(h, ROSIE_MACT_START_DUAL);
        return;
    }
    if (h->ui.mode == ROSIE_MHUB_ANSWER) {
        double pw = (double)gtk_widget_get_width(h->pill_area);
        if (pw > 120.0 && x < pw * 0.35) {
            hud_execute_cmd(h, ROSIE_MACT_COPY_ANSWER);
        } else if (pw > 120.0 && x < pw * 0.72) {
            hud_execute_cmd(h, ROSIE_MACT_PIN_ANSWER);
        } else {
            hud_execute_cmd(h, ROSIE_MACT_DISMISS);
        }
        return;
    }
    if (h->ui.mode == ROSIE_MHUB_COLLAPSED && hud_is_recording(h)) {
        vox_meeting_hud_toggle_hub(h);
        return;
    }
    int n = rosie_mhub_ui_item_count(&h->ui);
    if (n <= 0) return;
    int idx = rosie_dock_hit_test(&h->last_layout, n, x);
    if (idx >= 0) {
        if (h->ui.mode == ROSIE_MHUB_FINISH_TPL) h->ui.template_idx = idx;
        else                                     h->ui.selected_idx = idx;
        hud_refresh_dock_items(h);
        RosieMeetingUiCommand cmd = rosie_mhub_ui_confirm(
            &h->ui, idx, (h->cfg && h->cfg->meeting_template) ? h->cfg->meeting_template : "general"
        );
        hud_execute_cmd(h, cmd);
    }
}

static gboolean on_meeting_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w; (void)clk;
    VoxMeetingHud *h = (VoxMeetingHud *)ud;
    if (!h) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double dt = (h->last_tick_us > 0) ? (double)(now - h->last_tick_us) / 1e6 : (1.0 / 60.0);
    h->last_tick_us = now;

    vox_meeting_snapshot(h->engine, &h->snap);
    /* Promote newly arrived live Q&A / "What did I miss?" answers into persistent scrollable card! */
    if (h->snap.answer_updated_us > h->last_seen_answer_us && h->snap.last_answer[0]) {
        h->last_seen_answer_us = h->snap.answer_updated_us;
        h->answer_scroll = 0.0;
        h->answer_scroll_target = 0.0;
        h->ui.mode = ROSIE_MHUB_ANSWER;
        hud_begin_show(h);
    }
    h->answer_scroll += (h->answer_scroll_target - h->answer_scroll) * fmin(1.0, dt * 14.0);

    bool want_vis   = hud_wants_main_pill(h);
    bool want_badge = hud_wants_corner_badge(h);

    /* Step optional subtle top-right Wild Rose corner indicator */
    if (h->badge_win) {
        double target_ba = want_badge ? 1.0 : 0.0;
        h->badge_opacity += (target_ba - h->badge_opacity) * fmin(1.0, dt * 10.0);
        if (want_badge && !h->badge_visible) {
            h->badge_visible = true;
            gtk_widget_set_visible(h->badge_win, TRUE);
        } else if (!want_badge && h->badge_visible && h->badge_opacity < 0.02) {
            h->badge_opacity = 0.0;
            h->badge_visible = false;
            gtk_widget_set_visible(h->badge_win, FALSE);
        }
        if (h->badge_visible) {
            double lvl = fmax((double)h->snap.you_level, (double)h->snap.other_level);
            RosieMascotInput mi;
            memset(&mi, 0, sizeof(mi));
            mi.state = h->snap.summarizing ? ROSIE_MASCOT_POLISHING
                     : (h->snap.paused     ? ROSIE_MASCOT_PAUSED : ROSIE_MASCOT_LISTENING);
            mi.voice_level = h->snap.paused ? 0.0 : CLAMP(0.10 + 0.55 * lvl, 0.0, 0.72);
            mi.voice_peak  = mi.voice_level;
            for (int bi = 0; bi < ROSIE_ROSE_PETALS; bi++) {
                mi.band_energy[bi] = mi.voice_level * (0.75 + 0.25 * sin(h->dock.anim_time * 3.0 + (double)bi));
            }
            rosie_mascot_step(&h->badge_mascot, &mi, CLAMP(dt, 0.001, 0.05), &h->badge_pose);
            if (h->badge_area) gtk_widget_queue_draw(h->badge_area);
        }
    }

    if (want_vis && !h->visible) {
        hud_begin_show(h);
    } else if (!want_vis && h->visible && !h->dock.closing) {
        rosie_dock_close(&h->dock);
        hud_sync_input_mode(h);
    }

    if (!h->visible) return G_SOURCE_CONTINUE;

    double target_w = hud_target_pill_width(h);
    if (rosie_dock_step(&h->dock, dt, target_w)) {
        h->visible = false;
        h->dock.closing = false;
        gtk_widget_set_visible(h->win, FALSE);
        return G_SOURCE_CONTINUE;
    }

    int req_w = (((int)lrint(h->dock.pill_w_spring.value + h->dock.pill_kick.value)) / 2) * 2;
    if (req_w < 180) req_w = 180;
    if (req_w != h->last_pill_w) {
        h->last_pill_w = req_w;
        gtk_widget_set_size_request(h->pill_box, req_w, VOX_DOCK_PILL_H);
    }

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(h->pill_box, ep);
    vox_dock_apply_edge_margin(h->wrapper, h->cfg, ep, &h->last_edge_margin);
    hud_sync_input_region(h, false);
    gtk_widget_queue_draw(h->bg_area);
    gtk_widget_queue_draw(h->pill_area);
    return G_SOURCE_CONTINUE;
}

static void hud_apply_css(VoxMeetingHud *h) {
    if (!h) return;
    g_autofree char *pill_css = vox_dock_build_pill_css(&h->theme, "rosie-mtg-pill");
    g_autofree char *css = g_strdup_printf(
        "%s\n"
        ".rosie-mtg-entry {\n"
        "  background: transparent;\n"
        "  border: none;\n"
        "  box-shadow: none;\n"
        "  outline: none;\n"
        "  color: rgba(245, 248, 255, 0.96);\n"
        "  caret-color: rgba(245, 160, 180, 0.95);\n"
        "  font-family: Sans;\n"
        "  font-size: 13px;\n"
        "  font-weight: 500;\n"
        "  padding: 0 22px;\n"
        "}\n",
        pill_css
    );
    if (!h->css_provider) {
        h->css_provider = gtk_css_provider_new();
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(h->css_provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
        );
    }
    gtk_css_provider_load_from_string(h->css_provider, css);
}

VoxMeetingHud *vox_meeting_hud_new(
    GtkApplication   *app,
    VoxMeetingEngine *engine,
    const VoxConfig  *cfg,
    const VoxTheme   *theme
) {
    VoxMeetingHud *h = g_new0(VoxMeetingHud, 1);
    h->app    = app;
    h->engine = engine;
    h->cfg    = cfg;
    if (theme) h->theme = *theme;
    h->dock_r = vox_dock_renderer_new();
    rosie_mhub_ui_init(&h->ui);
    rosie_dock_init(&h->dock, 560.0, 0, 0);

    hud_apply_css(h);

    h->win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(h->win), "rosie-meeting");
    gtk_window_set_decorated(GTK_WINDOW(h->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->win), FALSE);

    rosie_overlay_init(GTK_WINDOW(h->win), "rosie-hud", false);

    h->overlay = gtk_overlay_new();
    h->bg_area = meeting_glow_canvas_new(h);
    gtk_overlay_set_child(GTK_OVERLAY(h->overlay), h->bg_area);

    h->wrapper  = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    h->pill_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(h->pill_box, "rosie-mtg-pill");
    gtk_widget_set_size_request(h->pill_box, 560, VOX_DOCK_PILL_H);

    h->pill_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(h->pill_area, TRUE);
    gtk_widget_set_vexpand(h->pill_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->pill_area), on_draw_pill, h, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), 0); /* accept left + right clicks */
    g_signal_connect(click, "pressed", G_CALLBACK(on_pill_click), h);
    gtk_widget_add_controller(h->pill_area, GTK_EVENT_CONTROLLER(click));

    h->input_entry = gtk_entry_new();
    gtk_widget_add_css_class(h->input_entry, "rosie-mtg-entry");
    gtk_widget_set_hexpand(h->input_entry, TRUE);
    gtk_widget_set_visible(h->input_entry, FALSE);
    g_signal_connect(h->input_entry, "activate", G_CALLBACK(on_entry_activate), h);

    gtk_box_append(GTK_BOX(h->pill_box), h->pill_area);
    gtk_box_append(GTK_BOX(h->pill_box), h->input_entry);
    gtk_box_append(GTK_BOX(h->wrapper), h->pill_box);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->overlay), h->wrapper);
    gtk_window_set_child(GTK_WINDOW(h->win), h->overlay);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_key_pressed), h);
    gtk_widget_add_controller(h->win, key);

    if (h->cfg) {
        vox_dock_apply_position(GTK_WINDOW(h->win), h->overlay, h->bg_area, h->wrapper, h->cfg);
    }

    /* Optional subtle top-right Wild Rose mascot indicator (`[meeting] live_indicator`) */
    rosie_mascot_init(&h->badge_mascot, 0x524F5345u);
    h->badge_win = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(h->badge_win), "rosie-meeting-badge");
    gtk_window_set_decorated(GTK_WINDOW(h->badge_win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->badge_win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(h->badge_win), MTG_BADGE_SIZE, MTG_BADGE_SIZE);
    gtk_widget_add_css_class(h->badge_win, "rosie-transparent");
    gtk_layer_init_for_window(GTK_WINDOW(h->badge_win));
    gtk_layer_set_namespace(GTK_WINDOW(h->badge_win), "rosie-meeting-badge");
    gtk_layer_set_layer(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(h->badge_win), -1);
    gtk_layer_set_anchor(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_EDGE_TOP, TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
    gtk_layer_set_margin(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_EDGE_TOP, 16);
    gtk_layer_set_margin(GTK_WINDOW(h->badge_win), GTK_LAYER_SHELL_EDGE_RIGHT, 18);

    h->badge_area = gtk_drawing_area_new();
    gtk_widget_set_size_request(h->badge_area, MTG_BADGE_SIZE, MTG_BADGE_SIZE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->badge_area), on_badge_draw, h, NULL);
    GtkGesture *bclick = gtk_gesture_click_new();
    g_signal_connect(bclick, "pressed", G_CALLBACK(on_badge_click), h);
    gtk_widget_add_controller(h->badge_area, GTK_EVENT_CONTROLLER(bclick));
    gtk_window_set_child(GTK_WINDOW(h->badge_win), h->badge_area);
    h->badge_tick_id = gtk_widget_add_tick_callback(h->badge_win, on_badge_tick, h, NULL);
    gtk_widget_set_visible(h->badge_win, FALSE);

    h->tick_id = gtk_widget_add_tick_callback(h->win, on_meeting_tick, h, NULL);
    gtk_widget_set_visible(h->win, FALSE);
    return h;
}

void vox_meeting_hud_free(VoxMeetingHud *h) {
    if (!h) return;
    if (h->badge_tick_id && h->badge_win) {
        gtk_widget_remove_tick_callback(h->badge_win, h->badge_tick_id);
        h->badge_tick_id = 0;
    }
    if (h->tick_id && h->win) {
        gtk_widget_remove_tick_callback(h->win, h->tick_id);
        h->tick_id = 0;
    }
    g_clear_pointer(&h->nudge_app, g_free);
    g_clear_object(&h->css_provider);
    if (h->badge_win) {
        gtk_window_destroy(GTK_WINDOW(h->badge_win));
        h->badge_win = NULL;
    }
    if (h->win) {
        gtk_window_destroy(GTK_WINDOW(h->win));
        h->win = NULL;
    }
    vox_dock_renderer_free(h->dock_r);
    g_free(h);
}

void vox_meeting_hud_reload_theme(VoxMeetingHud *h, const VoxConfig *cfg, const VoxTheme *theme) {
    if (!h) return;
    if (cfg) {
        h->cfg = cfg;
        if (h->win) {
            vox_dock_apply_position(GTK_WINDOW(h->win), h->overlay, h->bg_area, h->wrapper, h->cfg);
        }
    }
    if (theme) {
        h->theme = *theme;
        hud_apply_css(h);
    }
    vox_meeting_hud_tick(h);
}

void vox_meeting_hud_toggle_hub(VoxMeetingHud *h) {
    if (!h) return;
    vox_meeting_snapshot(h->engine, &h->snap);
    bool rec = hud_is_recording(h);
    RosieMeetingCaptureMode cap = rec ? h->snap.capture_mode
                                      : (h->cfg ? h->cfg->meeting_capture_mode : ROSIE_MEETING_DUAL);

    bool opened = rosie_mhub_ui_toggle(&h->ui, rec, cap);
    if (opened) {
        hud_play_sfx(h, ROSIE_SFX_START);
        hud_begin_show(h);
    } else {
        h->return_to_hub = false;
        hud_play_sfx(h, ROSIE_SFX_HIDE);
        if (hud_wants_main_pill(h)) {
            hud_refresh_dock_items(h);
            hud_sync_input_mode(h);
        } else {
            hud_begin_hide(h);
        }
    }
}

void vox_meeting_hud_open_from_hub(VoxMeetingHud *h) {
    if (!h) return;
    vox_meeting_snapshot(h->engine, &h->snap);
    bool rec = hud_is_recording(h);
    RosieMeetingCaptureMode cap = rec ? h->snap.capture_mode
                                      : (h->cfg ? h->cfg->meeting_capture_mode : ROSIE_MEETING_DUAL);
    h->return_to_hub = true;
    h->ui.mode = rec ? ROSIE_MHUB_ACTIONS : ROSIE_MHUB_LAUNCHER;
    h->ui.selected_idx = 0;
    if (!rec) h->ui.selected_idx = (cap == ROSIE_MEETING_SYSTEM) ? 1 : 0;
    hud_play_sfx(h, ROSIE_SFX_START);
    hud_begin_show(h);
}

void vox_meeting_hud_open_note(VoxMeetingHud *h) {
    if (!h) return;
    h->ui.mode = ROSIE_MHUB_NOTE_INPUT;
    hud_play_sfx(h, ROSIE_SFX_START);
    hud_begin_show(h);
}

void vox_meeting_hud_open_ask(VoxMeetingHud *h) {
    if (!h) return;
    h->ui.mode = ROSIE_MHUB_ASK_INPUT;
    hud_play_sfx(h, ROSIE_SFX_START);
    hud_begin_show(h);
}

void vox_meeting_hud_open_finish(VoxMeetingHud *h) {
    if (!h) return;
    h->ui.mode = ROSIE_MHUB_FINISH_TPL;
    h->ui.template_idx = 0;
    const char *def = (h->cfg && h->cfg->meeting_template) ? h->cfg->meeting_template : "general";
    for (size_t i = 0; i < rosie_meeting_builtin_template_count(); i++) {
        if (rosie_str_ieq(rosie_meeting_builtin_template_name(i), def)) {
            h->ui.template_idx = (int)i;
            break;
        }
    }
    hud_play_sfx(h, ROSIE_SFX_START);
    hud_begin_show(h);
}

void vox_meeting_hud_set_nudge_dismiss_cb(VoxMeetingHud *h, VoxMeetingNudgeDismissCb cb, void *userdata) {
    if (!h) return;
    h->nudge_dismiss_cb = cb;
    h->nudge_dismiss_ud = userdata;
}

void vox_meeting_hud_show_call_nudge(VoxMeetingHud *h, const char *app_name) {
    if (!h || !app_name || !*app_name || hud_is_recording(h)) return;
    g_free(h->nudge_app);
    h->nudge_app = g_strdup(app_name);
    h->nudge_until_us = g_get_monotonic_time() + 10000000LL;
    hud_begin_show(h);
}

void vox_meeting_hud_tick(VoxMeetingHud *h) {
    if (!h) return;
    vox_meeting_snapshot(h->engine, &h->snap);
    if (hud_wants_main_pill(h) && !h->visible) {
        hud_begin_show(h);
    }
    if (h->badge_win) {
        bool wb = hud_wants_corner_badge(h);
        if (wb && !h->badge_visible) {
            h->badge_visible = true;
            h->badge_opacity = 0.05;
            gtk_widget_set_visible(h->badge_win, TRUE);
        }
        /* Drive corner badge animation even when main pill window is hidden (GTK tick only fires on visible windows!) */
        if (h->badge_visible && !h->visible) {
            double dt = 1.0 / 30.0;
            double target_ba = wb ? 1.0 : 0.0;
            h->badge_opacity += (target_ba - h->badge_opacity) * fmin(1.0, dt * 10.0);
            if (!wb && h->badge_opacity < 0.02) {
                h->badge_opacity = 0.0;
                h->badge_visible = false;
                gtk_widget_set_visible(h->badge_win, FALSE);
            } else {
                h->dock.anim_time += dt;
                double lvl = fmax((double)h->snap.you_level, (double)h->snap.other_level);
                RosieMascotInput mi;
                memset(&mi, 0, sizeof(mi));
                mi.state = h->snap.summarizing ? ROSIE_MASCOT_POLISHING
                         : (h->snap.paused     ? ROSIE_MASCOT_PAUSED : ROSIE_MASCOT_LISTENING);
                mi.voice_level = h->snap.paused ? 0.0 : CLAMP(0.10 + 0.55 * lvl, 0.0, 0.72);
                mi.voice_peak  = mi.voice_level;
                for (int bi = 0; bi < ROSIE_ROSE_PETALS; bi++) {
                    mi.band_energy[bi] = mi.voice_level * (0.75 + 0.25 * sin(h->dock.anim_time * 3.0 + (double)bi));
                }
                rosie_mascot_step(&h->badge_mascot, &mi, dt, &h->badge_pose);
                if (h->badge_area) gtk_widget_queue_draw(h->badge_area);
            }
        }
    }
}

bool vox_meeting_hud_set_capture_veil(VoxMeetingHud *h, bool veiled) {
    if (!h) return false;
    h->capture_veiled = veiled;
    bool touched = false;
    if (h->win && (h->visible || gtk_widget_get_visible(h->win))) {
        gtk_widget_set_opacity(h->win, veiled ? 0.0 : 1.0);
        if (h->bg_area) gtk_widget_queue_draw(h->bg_area);
        touched = true;
    }
    if (h->badge_win && (h->badge_visible || gtk_widget_get_visible(h->badge_win))) {
        gtk_widget_set_opacity(h->badge_win, veiled ? 0.0 : 1.0);
        if (h->badge_area) gtk_widget_queue_draw(h->badge_area);
        touched = true;
    }
    return touched;
}
