/* First-Class 144 Hz Pill-Less Wild Rose Chat HUD (`RosieChatHud`). */
#include "chat_hud.h"

#include "core/rosie_base.h"
#include "core/rosie_dock.h"
#include "core/rosie_mascot.h"
#include "core/rosie_physics.h"
#include "core/rosie_synth.h"
#include "mascot_render.h"
#include "render.h"
#include "ui_pill.h"

#include <cairo.h>
#include <ctype.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHAT_INPUT_PILL_W 500.0
#define CHAT_SURF_H       620
#define CHAT_MAX_LINES    12
#define CHAT_LINE_STRIDE  112
#define CHAT_LINE_CHARS   84u

typedef struct _RosieChatCanvas {
    GtkWidget    parent_instance;
    RosieChatHud *hud;
} RosieChatCanvas;

typedef struct _RosieChatCanvasClass {
    GtkWidgetClass parent_class;
} RosieChatCanvasClass;

G_DEFINE_TYPE(RosieChatCanvas, rosie_chat_canvas, GTK_TYPE_WIDGET)

struct RosieChatHud {
    GtkApplication    *app;
    RosieTts          *tts;
    const VoxConfig   *cfg;
    VoxTheme           theme;
    VoxDockRenderer   *dock_r;
    RosieDockState     dock;

    RosieChatSubmitCb  on_submit;
    RosieChatCloseCb   on_close;
    void              *cb_userdata;

    /* Living 144 Hz Wild Rose Mascot rig + smooth mood & cross-dissolve springs */
    RosieMascotEngine  mascot;
    RosieMascotPose    mascot_pose;
    RosieSpring        text_xfade;   /* 0..1 liquid cross-dissolve between outgoing & incoming reply */
    RosieSpring        mood_gold;    /* 0..1 warm editorial gold while inspecting cursor */
    RosieSpring        mood_sage;    /* 0..1 subtle botanical sage tint when parallel task finishes */
    RosieSpring        task_reveal;  /* 0..1 smooth float-in for calm activity whisper */
    RosieSpring        user_echo;    /* 0..1 quiet user utterance echo while thinking/looking */
    RosieSpring        mic_spring;   /* smoothed live mic amplitude [0..1] */
    double             mic_target;
    double             idle_blink_t;

    /* Dual-generation multi-line balanced captions (up to 12 lines) with flicker-free live streaming */
    char               cur_text[1024];
    char               cur_lines[CHAT_MAX_LINES][CHAT_LINE_STRIDE];
    int                cur_n_lines;
    char               out_lines[CHAT_MAX_LINES][CHAT_LINE_STRIDE];
    int                out_n_lines;
    bool               streaming_active;
    char               prev_user_line[96];
    char               calm_task_label[80];

    RosieChatSnapshot  snap;
    RosieChatPhase     prev_phase;
    bool               prev_task_running;
    bool               was_speaking;
    bool               input_open;
    bool               visible;
    bool               want_kbd;
    int                last_edge_margin;
    guint              tick_id;
    int64_t            last_tick_us;
    int64_t            auto_hide_us;
    int64_t            task_done_until_us;
    char               last_done_task[128];

    GtkWidget         *win;
    GtkWidget         *overlay;
    GtkWidget         *bg_area;
    GtkWidget         *wrapper;
    GtkWidget         *pill_box;
    GtkWidget         *input_entry;
    GtkCssProvider    *css_provider;
};

static void chat_play_sfx(const RosieChatHud *h, RosieSfxKind kind) {
    if (h && h->cfg && h->cfg->audio_sound_effects) {
        rosie_synth_play(kind, h->cfg->audio_sound_volume);
    }
}

static VoxRgb chat_lerp_rgb(VoxRgb a, VoxRgb b, double t) {
    t = CLAMP(t, 0.0, 1.0);
    return (VoxRgb){
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t
    };
}

static void chat_resolve_mood_palette(const RosieChatHud *h, VoxRgb out[3]) {
    vox_render_resolve_palette(h->cfg, &h->theme, out);

    static const VoxRgb kGold[3] = {
        { 0.91, 0.64, 0.24 }, { 0.95, 0.76, 0.35 }, { 1.00, 0.88, 0.54 }
    };
    static const VoxRgb kSage[3] = {
        { 0.29, 0.72, 0.48 }, { 0.42, 0.84, 0.60 }, { 0.64, 0.94, 0.77 }
    };

    double g = CLAMP(h->mood_gold.value, 0.0, 1.0);
    double s = CLAMP(h->mood_sage.value, 0.0, 1.0) * 0.65;
    for (int i = 0; i < 3; i++) {
        if (g > 0.005) out[i] = chat_lerp_rgb(out[i], kGold[i], g);
        if (s > 0.005) out[i] = chat_lerp_rgb(out[i], kSage[i], s);
    }
}

static void chat_sync_display_text(RosieChatHud *h) {
    char next_clean[1024] = "";
    if (h->snap.streaming && h->snap.last_rosie[0]) {
        rosie_chat_sanitize_speech(h->snap.last_rosie, next_clean, sizeof(next_clean));
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_THINKING) {
        rosie_strlcpy(next_clean, "Thinking", sizeof(next_clean));
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) {
        rosie_strlcpy(next_clean, "Taking a look", sizeof(next_clean));
    } else if (h->snap.last_rosie[0]) {
        rosie_chat_sanitize_speech(h->snap.last_rosie, next_clean, sizeof(next_clean));
    } else if (h->snap.active) {
        rosie_strlcpy(next_clean, "Listening", sizeof(next_clean));
    }

    if (h->snap.active_task[0]) {
        rosie_chat_summarize_activity(h->snap.active_task, h->snap.task_running,
                                      h->calm_task_label, sizeof(h->calm_task_label));
    } else {
        h->calm_task_label[0] = '\0';
    }

    if (h->snap.last_user[0]) {
        char uclean[160] = "";
        rosie_chat_sanitize_speech(h->snap.last_user, uclean, sizeof(uclean));
        if (strlen(uclean) > 68u) {
            size_t cut = 66u;
            while (cut > 0 && ((unsigned char)uclean[cut] & 0xC0u) == 0x80u) cut--;
            uclean[cut] = '\0';
            if (cut + 3u < sizeof(uclean)) memcpy(uclean + cut, "\xE2\x80\xA6", 4u);
        }
        rosie_strlcpy(h->prev_user_line, uclean, sizeof(h->prev_user_line));
    } else {
        h->prev_user_line[0] = '\0';
    }

    if (strcmp(next_clean, h->cur_text) != 0) {
        /* Detect seamless streaming extension (next_clean extends cur_text, or commits the
         * streamed prefix): update lines in place with ZERO blur flicker! Only run the liquid
         * cross-dissolve when a genuinely new reply replaces an old one. */
        size_t cur_len = strlen(h->cur_text);
        size_t nxt_len = strlen(next_clean);
        bool is_stream_grow =
            (cur_len >= 2u && nxt_len >= cur_len &&
             (h->snap.streaming || h->streaming_active) &&
             strncmp(next_clean, h->cur_text, cur_len > 12u ? cur_len - 4u : cur_len) == 0);

        if (!is_stream_grow) {
            if (h->cur_n_lines > 0 && h->cur_text[0]) {
                h->out_n_lines = h->cur_n_lines;
                for (int i = 0; i < h->cur_n_lines && i < CHAT_MAX_LINES; i++) {
                    rosie_strlcpy(h->out_lines[i], h->cur_lines[i], sizeof(h->out_lines[i]));
                }
            } else {
                h->out_n_lines = 0;
            }
            rosie_spring_reset(&h->text_xfade, 0.0);
        } else {
            h->out_n_lines = 0;
            if (h->text_xfade.value < 0.85) {
                rosie_spring_reset(&h->text_xfade, 1.0);
            }
        }
        h->streaming_active = h->snap.streaming;
        rosie_strlcpy(h->cur_text, next_clean, sizeof(h->cur_text));
        h->cur_n_lines = rosie_chat_wrap_caption(
            h->cur_text, CHAT_MAX_LINES, CHAT_LINE_CHARS,
            &h->cur_lines[0][0], CHAT_LINE_STRIDE
        );
    } else {
        h->streaming_active = h->snap.streaming;
    }
}

static void chat_sync_input_mode(RosieChatHud *h) {
    if (!h || !h->win) return;
    bool interactive = h->input_open;
    if (interactive != h->want_kbd) {
        h->want_kbd = interactive;
        gtk_layer_set_keyboard_mode(
            GTK_WINDOW(h->win),
            interactive ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
                        : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE
        );
    }

    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(h->win));
    if (surf) {
        if (!interactive) {
            cairo_region_t *empty = cairo_region_create();
            gdk_surface_set_input_region(surf, empty);
            cairo_region_destroy(empty);
        } else {
            gdk_surface_set_input_region(surf, NULL);
        }
    }

    gtk_widget_set_visible(h->pill_box, interactive);
    if (interactive) {
        gtk_editable_set_text(GTK_EDITABLE(h->input_entry), "");
        gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Chat with Rosie");
        gtk_widget_grab_focus(h->input_entry);
    }
}

static gboolean on_chat_tick(GtkWidget *w, GdkFrameClock *clock, gpointer userdata);

static void chat_ensure_ticking(RosieChatHud *h) {
    if (!h || !h->win || h->tick_id != 0) return;
    h->last_tick_us = g_get_monotonic_time();
    h->tick_id = gtk_widget_add_tick_callback(h->win, on_chat_tick, h, NULL);
}

static void chat_stop_ticking(RosieChatHud *h) {
    if (!h || !h->win || h->tick_id == 0) return;
    gtk_widget_remove_tick_callback(h->win, h->tick_id);
    h->tick_id = 0;
}

static void chat_show(RosieChatHud *h) {
    if (!h || !h->win) return;
    rosie_dock_open(&h->dock);
    if (!h->visible) {
        h->last_edge_margin = -999;
        h->visible = true;
        rosie_mascot_trigger_wake(&h->mascot);
        gtk_widget_set_visible(h->win, TRUE);
        gtk_window_present(GTK_WINDOW(h->win));
    }
    chat_sync_display_text(h);
    chat_sync_input_mode(h);
    chat_ensure_ticking(h);
}

static void chat_hide(RosieChatHud *h) {
    if (!h) return;
    h->input_open = false;
    rosie_dock_close(&h->dock);
    chat_sync_input_mode(h);
    chat_ensure_ticking(h);
}

/* ---------- 144 Hz Mood-Tinted Vulkan Glow + Wild Rose Mascot + Liquid DoF Conversation ---------- */

static void rosie_chat_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    RosieChatCanvas *self = (RosieChatCanvas *)widget;
    RosieChatHud *h = self->hud;
    if (!h || !h->visible) return;

    int sw = gtk_widget_get_width(widget);
    int sh = gtk_widget_get_height(widget);
    if (sw <= 1 || sh <= 1) return;

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    if (ep < 0.01) return;

    bool speaking = (h->tts && rosie_tts_is_speaking(h->tts)) ||
                    (h->snap.phase == ROSIE_CHAT_PHASE_SPEAKING);
    bool above = vox_dock_places_above(h->cfg ? h->cfg->position : VOX_POS_BOTTOM_CENTER);
    double dir = above ? -1.0 : 1.0;
    double margin = h->cfg ? (double)h->cfg->edge_margin_px : 18.0;
    double slide = (1.0 - ep) * 20.0;

    double cx = (double)sw * 0.5;
    double anchor_cy = above ? ((double)sh - margin - 28.0 + slide)
                             : (margin + 28.0 - slide);
    double glow_w = h->input_open ? CHAT_INPUT_PILL_W : 240.0;

    double pulse = 0.24;
    if (speaking) {
        pulse = 0.36 + 0.24 * (0.5 + 0.5 * sin(h->dock.anim_time * 9.2))
                     * (0.65 + 0.35 * sin(h->dock.anim_time * 3.1));
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_LISTENING) {
        pulse = 0.28 + 0.32 * CLAMP(h->mic_spring.value, 0.0, 1.0)
                     + 0.06 * (0.5 + 0.5 * sin(h->dock.anim_time * 2.8));
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_THINKING || h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) {
        pulse = 0.32 + 0.14 * (0.5 + 0.5 * sin(h->dock.anim_time * 4.2));
    }

    VoxRgb mood_pal[3];
    chat_resolve_mood_palette(h, mood_pal);

    vox_dock_snapshot_glow_palette(
        h->dock_r, snap, sw, sh, cx, anchor_cy, glow_w, 46.0,
        h->cfg, mood_pal, ep, pulse, h->dock.anim_time
    );

    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)sw, (float)sh);
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &bounds);
    if (!cr) return;

    /* Wild Rose mascot accent matching Rosie's color setting */
    VoxMascotColorMode cm = h->cfg ? h->cfg->debug_mascot_color : VOX_MASCOT_COLOR_THEME;
    bool use_accent = (cm != VOX_MASCOT_COLOR_INK);
    VoxRgb theme_acc = mood_pal[0];
    double lum = 0.2126 * theme_acc.r + 0.7152 * theme_acc.g + 0.0722 * theme_acc.b;
    if (lum < 0.36) {
        double lift = (0.36 - lum) * 0.45;
        theme_acc.r = CLAMP(theme_acc.r + (1.0 - theme_acc.r) * lift, 0.0, 1.0);
        theme_acc.g = CLAMP(theme_acc.g + (1.0 - theme_acc.g) * lift, 0.0, 1.0);
        theme_acc.b = CLAMP(theme_acc.b + (1.0 - theme_acc.b) * lift, 0.0, 1.0);
    }
    const VoxRgb *acc_ptr = (cm == VOX_MASCOT_COLOR_THEME) ? &theme_acc : NULL;

    double mascot_cy = h->input_open ? (anchor_cy + dir * 64.0) : anchor_cy;
    double mascot_r  = (h->input_open ? 22.0 : 28.0) * (0.76 + 0.24 * ep);

    vox_dock_paint_soft_mist(h->dock_r, cr, cx, mascot_cy, 128.0, 46.0, 0.44 * ep);
    vox_render_mascot_rose(cr, cx, mascot_cy, mascot_r, &h->mascot_pose, acc_ptr, use_accent);

    /* Liquid cross-dissolve floating conversation stream (ZERO boxes or coded prefixes!) */
    double xt = CLAMP(h->text_xfade.value, 0.0, 1.0);
    bool xmoving = fabs(h->text_xfade.velocity) > 0.015 || fabs(1.0 - xt) > 0.004;

    int n_main = h->cur_n_lines > 0 ? h->cur_n_lines : 1;
    const double line_h = (n_main > 5) ? 20.5 : 22.0;
    double extra_h = (double)(n_main - 1) * line_h;

    /* Reserve a calm floating slot for the breathing activity whisper when multitasking */
    double task_a = CLAMP(h->task_reveal.value, 0.0, 1.0);
    bool has_task_whisper = (h->calm_task_label[0] != '\0' && task_a > 0.02);
    double task_y = mascot_cy + dir * 46.0;
    double base_y = has_task_whisper ? (mascot_cy + dir * (48.0 + 26.0 * task_a))
                                     : (mascot_cy + dir * 52.0);
    double top_line_y = above ? (base_y - extra_h) : base_y;
    /* Keep multi-line replies cleanly inside the 620px transparent surface */
    if (above && top_line_y < 24.0) top_line_y = 24.0;
    if (!above && top_line_y + extra_h > (double)sh - 24.0) {
        top_line_y = fmax(24.0, (double)sh - 24.0 - extra_h);
    }
    double user_y     = above ? (top_line_y - 24.0) : (top_line_y + extra_h + 24.0);

    /* Clamped atmospheric readability mist (<=0.62 alpha -> Hyprland blurs ONLY input pill!) */
    double mist_cy = top_line_y + extra_h * 0.5 + dir * 8.0;
    double mist_ry = (n_main > 1) ? (76.0 + extra_h * 0.62) : 66.0;
    double max_ry_top = mist_cy - 6.0;
    double max_ry_bot = (double)sh - mist_cy - 6.0;
    if (mist_ry > max_ry_top) mist_ry = fmax(24.0, max_ry_top);
    if (mist_ry > max_ry_bot) mist_ry = fmax(24.0, max_ry_bot);

    vox_dock_paint_soft_mist(
        h->dock_r, cr, cx, mist_cy,
        (n_main > 4) ? 560.0 : ((n_main > 1) ? 500.0 : 370.0),
        mist_ry,
        0.58 * ep
    );

    /* A) Outgoing primary lines lifting & dissolving softly into optical DoF blur */
    if (xmoving && h->out_n_lines > 0 && xt < 0.96) {
        double out_a = pow(1.0 - xt, 1.35) * 0.66 * ep;
        double out_blur = CLAMP(xt * 0.72, 0.0, 1.0);
        double out_shift = dir * (22.0 * xt);
        double out_extra = (double)(h->out_n_lines - 1) * line_h;
        double out_top = above ? (base_y - out_extra) : base_y;
        int out_pt = (h->out_n_lines > 1) ? 12 : 13;
        for (int li = 0; li < h->out_n_lines; li++) {
            vox_dock_draw_text_dof(
                h->dock_r, cr, h->out_lines[li], cx, out_top + (double)li * line_h + out_shift, 0,
                out_pt, PANGO_WEIGHT_SEMIBOLD, 1.0 - 0.05 * xt, out_blur,
                0.92, 0.94, 0.98, out_a, true, true
            );
        }
    }

    /* B) Incoming primary Rosie reply gliding smoothly into crisp focus */
    double pr = 0.98, pg = 0.99, pb = 1.00;
    if (h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) { pr = 1.00; pg = 0.90; pb = 0.62; }
    else if (h->snap.phase == ROSIE_CHAT_PHASE_THINKING) { pr = 0.92; pg = 0.94; pb = 0.98; }

    double in_a     = pow(xt, 0.80) * 0.98 * ep;
    double in_blur  = CLAMP((1.0 - xt) * 0.44, 0.0, 1.0);
    double in_shift = -dir * (12.0 * (1.0 - xt));
    double in_scale = 0.95 + 0.05 * xt;
    int main_pt     = (n_main > 1) ? 12 : 13;

    for (int li = 0; li < h->cur_n_lines; li++) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, h->cur_lines[li], cx, top_line_y + (double)li * line_h + in_shift, 0,
            main_pt, PANGO_WEIGHT_SEMIBOLD, in_scale, in_blur,
            pr, pg, pb, in_a, true, xmoving
        );
    }

    /* C) Quiet user utterance echo — visible softly while thinking/looking, then dissolves out */
    double ue_a = CLAMP(h->user_echo.value, 0.0, 1.0);
    if (ue_a > 0.02 && h->prev_user_line[0] &&
        g_ascii_strncasecmp(h->prev_user_line, h->cur_text, 20) != 0 &&
        user_y > 24.0 && user_y < (double)sh - 24.0) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, h->prev_user_line, cx, user_y, 0,
            10, PANGO_WEIGHT_NORMAL, 0.94, 0.28 + (1.0 - ue_a) * 0.45,
            0.88, 0.90, 0.95, 0.46 * ue_a * ep, true, xmoving
        );
    }

    /* D) Calm high-level activity whisper with glowing breathing status dot (no raw atomic spam!) */
    if (has_task_whisper) {
        VoxRgb dot_col = h->snap.task_running
            ? mood_pal[2]
            : (VoxRgb){ 0.46, 0.90, 0.66 };
        double dot_pulse = h->snap.task_running
            ? (0.5 + 0.5 * sin(h->dock.anim_time * 3.8))
            : 0.25;
        vox_dock_draw_status_whisper(
            h->dock_r, cr, h->calm_task_label, cx, task_y,
            dot_col, task_a * ep, (1.0 - task_a) * 0.4, dot_pulse
        );
    }

    cairo_destroy(cr);
}

static void rosie_chat_canvas_class_init(RosieChatCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = rosie_chat_canvas_snapshot;
}
static void rosie_chat_canvas_init(RosieChatCanvas *self) { (void)self; }

/* ---------- 144 Hz Frame Tick & Living Wild Rose Choreography ---------- */

static gboolean on_chat_tick(GtkWidget *w, GdkFrameClock *clock, gpointer userdata) {
    (void)w; (void)clock;
    RosieChatHud *h = (RosieChatHud *)userdata;
    if (!h) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double dt = (double)(now - h->last_tick_us) / 1000000.0;
    h->last_tick_us = now;
    if (dt <= 0.0 || dt > 0.05) dt = 1.0 / 60.0;

    bool speaking = (h->tts && rosie_tts_is_speaking(h->tts)) ||
                    (h->snap.phase == ROSIE_CHAT_PHASE_SPEAKING);
    if (speaking && !h->snap.active && h->auto_hide_us > 0) {
        h->auto_hide_us = now + 2000000LL;
    }
    if (h->was_speaking && !speaking && h->snap.active) {
        rosie_mascot_trigger_blink(&h->mascot, false);
    }
    h->was_speaking = speaking;

    if (h->auto_hide_us > 0 && now >= h->auto_hide_us && !h->snap.active && !h->input_open) {
        h->auto_hide_us = 0;
        chat_hide(h);
    }

    /* Safety auto-dismiss if hands-free voice chat sits silently idle for >= 45s with no task running. */
    if (h->snap.active && !speaking && !h->input_open && !h->snap.task_running &&
        h->snap.phase == ROSIE_CHAT_PHASE_LISTENING && h->snap.updated_us > 0 &&
        (now - h->snap.updated_us) >= 45000000LL) {
        h->snap.active = false;
        if (h->on_close) h->on_close(h->cb_userdata);
        chat_hide(h);
    }

    bool closed_settled = rosie_dock_step(&h->dock, dt, CHAT_INPUT_PILL_W);
    rosie_spring_step(&h->text_xfade, 1.0, dt);
    rosie_spring_step(&h->mic_spring, h->mic_target, dt);

    /* Celebratory sage-mint glow lasts 2.8s after a background task finishes, then fades back to rose! */
    bool task_done_pulse = (!h->snap.task_running && h->snap.active_task[0] != '\0' &&
                            h->task_done_until_us > 0 && now < h->task_done_until_us);
    double target_gold = (h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) ? 1.0 : 0.0;
    double target_sage = task_done_pulse ? 1.0 : 0.0;
    double target_task = (h->calm_task_label[0] != '\0' &&
                          (h->snap.task_running || task_done_pulse)) ? 1.0 : 0.0;
    double target_echo = (h->prev_user_line[0] != '\0' &&
                          (h->snap.phase == ROSIE_CHAT_PHASE_THINKING ||
                           h->snap.phase == ROSIE_CHAT_PHASE_LOOKING)) ? 1.0 : 0.0;
    rosie_spring_step(&h->mood_gold, target_gold, dt);
    rosie_spring_step(&h->mood_sage, target_sage, dt);
    rosie_spring_step(&h->task_reveal, target_task, dt);
    rosie_spring_step(&h->user_echo, target_echo, dt);

    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = (h->cfg && h->cfg->debug_mascot_hud == VOX_MASCOT_HUD_CALM)
        ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;
    double t = h->dock.anim_time;

    if (speaking) {
        minp.state = ROSIE_MASCOT_LISTENING;
        double syl = 0.5 + 0.5 * sin(t * 14.2) * cos(t * 5.0);
        minp.voice_level      = 0.34 + 0.34 * syl;
        minp.voice_peak       = 0.42 + 0.38 * syl;
        minp.voice_brightness = 0.52 + 0.24 * sin(t * 3.6);
        for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
            double wave = 0.5 + 0.5 * sin(t * 10.8 + (double)b * 1.25);
            minp.band_energy[b] = 0.24 + 0.50 * wave * (0.65 + 0.35 * syl);
        }
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_THINKING) {
        minp.state = ROSIE_MASCOT_POLISHING;
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) {
        minp.state = ROSIE_MASCOT_EDITING;
        minp.voice_level = 0.24 + 0.10 * (0.5 + 0.5 * sin(t * 4.2));
    } else if (h->snap.phase == ROSIE_CHAT_PHASE_LISTENING || h->input_open) {
        minp.state = ROSIE_MASCOT_LISTENING;
        double ml = CLAMP(h->mic_spring.value, 0.0, 1.0);
        minp.voice_level      = fmax(0.10 + 0.05 * (0.5 + 0.5 * sin(t * 2.4)), ml);
        minp.voice_peak       = ml;
        minp.voice_brightness = 0.42 + 0.28 * ml;
        for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
            double wv = 0.5 + 0.5 * sin(t * 4.2 + (double)b * 1.15);
            minp.band_energy[b] = CLAMP(0.12 + ml * (0.52 + 0.38 * wv), 0.0, 1.0);
        }
        if (ml < 0.08) {
            h->idle_blink_t += dt;
            if (h->idle_blink_t >= 3.8) {
                h->idle_blink_t = 0.0;
                rosie_mascot_trigger_blink(&h->mascot, false);
            }
        } else {
            h->idle_blink_t = 0.0;
        }
    } else {
        minp.state = ROSIE_MASCOT_IDLE;
    }
    rosie_mascot_step(&h->mascot, &minp, dt, &h->mascot_pose);

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(h->win, ep);
    vox_dock_apply_edge_margin(h->wrapper, h->cfg, ep, &h->last_edge_margin);
    gtk_widget_queue_draw(h->bg_area);

    if (closed_settled) {
        h->visible = false;
        h->dock.closing = false;
        h->cur_text[0] = '\0';
        h->cur_n_lines = 0;
        h->out_n_lines = 0;
        h->prev_user_line[0] = '\0';
        gtk_widget_set_visible(h->win, FALSE);
        chat_stop_ticking(h);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* ---------- Keyboard Input (ONLY active when input pill is explicitly opened!) ---------- */

static gboolean on_chat_key(GtkEventControllerKey *ctrl, guint keyval,
                            guint keycode, GdkModifierType mods, gpointer userdata) {
    (void)ctrl; (void)keycode; (void)mods;
    RosieChatHud *h = (RosieChatHud *)userdata;
    if (!h) return FALSE;

    if (keyval == GDK_KEY_Escape) {
        h->input_open = false;
        chat_sync_input_mode(h);
        if (h->tts) rosie_tts_stop(h->tts);
        if (h->on_close) h->on_close(h->cb_userdata);
        chat_hide(h);
        return TRUE;
    }
    return FALSE;
}

static void on_chat_input_activate(GtkEntry *entry, gpointer userdata) {
    RosieChatHud *h = (RosieChatHud *)userdata;
    if (!h) return;
    const char *txt = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (!txt || !*txt) return;

    char copy[512];
    rosie_strlcpy(copy, txt, sizeof(copy));
    rosie_str_trim_inplace(copy);
    if (!copy[0]) return;

    gtk_editable_set_text(GTK_EDITABLE(entry), "");
    h->input_open = false;
    chat_sync_input_mode(h);
    chat_play_sfx(h, ROSIE_SFX_START);
    if (h->on_submit) h->on_submit(copy, h->cb_userdata);
}

/* ---------- Public API ---------- */

RosieChatHud *rosie_chat_hud_new(GtkApplication    *app,
                                 const VoxConfig   *cfg,
                                 const VoxTheme    *theme,
                                 RosieChatSubmitCb  on_submit,
                                 RosieChatCloseCb   on_close,
                                 void              *userdata) {
    RosieChatHud *h = g_new0(RosieChatHud, 1);
    h->app = app;
    h->cfg = cfg;
    if (theme) h->theme = *theme;
    h->on_submit   = on_submit;
    h->on_close    = on_close;
    h->cb_userdata = userdata;
    h->dock_r      = vox_dock_renderer_new();

    rosie_dock_init(&h->dock, CHAT_INPUT_PILL_W, 0, 0);
    rosie_mascot_init(&h->mascot, 7);
    rosie_spring_init(&h->text_xfade,  1.0, 210.0, 28.5);
    rosie_spring_init(&h->mood_gold,   0.0, 120.0, 22.0);
    rosie_spring_init(&h->mood_sage,   0.0, 120.0, 22.0);
    rosie_spring_init(&h->task_reveal, 0.0, 180.0, 26.0);
    rosie_spring_init(&h->user_echo,   0.0, 160.0, 24.0);
    rosie_spring_init(&h->mic_spring,  0.0, 240.0, 22.0);

    h->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->win), FALSE);
    gtk_widget_add_css_class(h->win, "chat-win");

    gtk_layer_init_for_window(GTK_WINDOW(h->win));
    gtk_layer_set_layer(GTK_WINDOW(h->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(h->win), "rosie-hud");
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    h->overlay = gtk_overlay_new();
    RosieChatCanvas *canvas = g_object_new(rosie_chat_canvas_get_type(), NULL);
    canvas->hud = h;
    h->bg_area = GTK_WIDGET(canvas);
    gtk_widget_set_size_request(h->bg_area, VOX_DOCK_SURF_W, CHAT_SURF_H);
    gtk_overlay_set_child(GTK_OVERLAY(h->overlay), h->bg_area);

    h->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);

    h->pill_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(h->pill_box, "rosie-chat-pill");
    gtk_widget_set_size_request(h->pill_box, (int)CHAT_INPUT_PILL_W, VOX_DOCK_PILL_H);
    gtk_widget_set_visible(h->pill_box, FALSE);

    h->input_entry = gtk_entry_new();
    gtk_widget_add_css_class(h->input_entry, "rosie-chat-input");
    gtk_widget_set_hexpand(h->input_entry, TRUE);
    gtk_widget_set_valign(h->input_entry, GTK_ALIGN_CENTER);
    g_signal_connect(h->input_entry, "activate", G_CALLBACK(on_chat_input_activate), h);

    gtk_box_append(GTK_BOX(h->pill_box), h->input_entry);
    gtk_box_append(GTK_BOX(h->wrapper), h->pill_box);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->overlay), h->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(h->overlay), h->wrapper, FALSE);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_chat_key), h);
    gtk_widget_add_controller(h->win, key);

    h->css_provider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(h->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 3
    );

    rosie_chat_hud_update_theme(h, cfg, theme);
    gtk_window_set_child(GTK_WINDOW(h->win), h->overlay);
    gtk_widget_set_opacity(h->win, 0.0);
    gtk_widget_set_visible(h->win, FALSE);
    return h;
}

void rosie_chat_hud_free(RosieChatHud *hud) {
    if (!hud) return;
    chat_stop_ticking(hud);
    if (hud->css_provider) {
        gtk_style_context_remove_provider_for_display(
            gdk_display_get_default(),
            GTK_STYLE_PROVIDER(hud->css_provider)
        );
        g_clear_object(&hud->css_provider);
    }
    if (hud->win) gtk_window_destroy(GTK_WINDOW(hud->win));
    vox_dock_renderer_free(hud->dock_r);
    g_free(hud);
}

void rosie_chat_hud_set_tts(RosieChatHud *hud, RosieTts *tts) {
    if (hud) hud->tts = tts;
}

void rosie_chat_hud_update_theme(RosieChatHud *hud, const VoxConfig *cfg, const VoxTheme *theme) {
    if (!hud) return;
    hud->cfg = cfg;
    if (theme) hud->theme = *theme;

    g_autofree char *pill_css = vox_dock_build_pill_css(&hud->theme, "rosie-chat-pill");
    g_autofree char *full_css = g_strdup_printf(
        "window.chat-win { background: transparent; }\n"
        "%s\n"
        "entry.rosie-chat-input { background: transparent; border: none; box-shadow: none; outline: none; "
        "  color: rgba(248, 249, 252, 0.96); font-size: 13pt; padding: 0 18px; caret-color: #f58094; }\n",
        pill_css ? pill_css : ""
    );
    gtk_css_provider_load_from_string(hud->css_provider, full_css);
    vox_dock_apply_position(GTK_WINDOW(hud->win), hud->overlay, hud->bg_area, hud->wrapper, cfg);
    gtk_widget_set_size_request(hud->bg_area, VOX_DOCK_SURF_W, CHAT_SURF_H);
    gtk_window_set_default_size(GTK_WINDOW(hud->win), VOX_DOCK_SURF_W, CHAT_SURF_H);
}

void rosie_chat_hud_on_snapshot(RosieChatHud *hud, const RosieChatSnapshot *snap) {
    if (!hud || !snap) return;
    RosieChatPhase prev = hud->prev_phase;
    bool was_running    = hud->prev_task_running;
    hud->snap              = *snap;
    hud->prev_phase        = snap->phase;
    hud->prev_task_running = snap->task_running;

    if (snap->task_running) {
        hud->task_done_until_us = 0;
        hud->last_done_task[0]  = '\0';
    } else if (snap->active_task[0] != '\0' &&
               (was_running || strcmp(hud->last_done_task, snap->active_task) != 0)) {
        /* Pulse celebratory sage-green for 2.8s when a background task completes, never forever! */
        rosie_strlcpy(hud->last_done_task, snap->active_task, sizeof(hud->last_done_task));
        hud->task_done_until_us = g_get_monotonic_time() + 2800000LL;
    }

    if (prev == ROSIE_CHAT_PHASE_LOOKING && snap->phase != ROSIE_CHAT_PHASE_LOOKING) {
        rosie_mascot_trigger_blink(&hud->mascot, false);
    }
    if (prev == ROSIE_CHAT_PHASE_THINKING && snap->phase == ROSIE_CHAT_PHASE_SPEAKING) {
        rosie_mascot_jiggle_kick(&hud->mascot, 0.45);
    }

    if (!snap->active) {
        if (snap->last_rosie[0] && hud->visible) {
            chat_sync_display_text(hud);
            hud->auto_hide_us = g_get_monotonic_time() + 2400000LL;
            chat_ensure_ticking(hud);
        } else if (hud->visible && !hud->input_open) {
            chat_hide(hud);
        }
        return;
    }

    hud->auto_hide_us = 0;
    chat_show(hud);
}

void rosie_chat_hud_set_audio_level(RosieChatHud *hud, double level_01) {
    if (!hud) return;
    hud->mic_target = CLAMP(level_01, 0.0, 1.0);
}

void rosie_chat_hud_pulse_task_handoff(RosieChatHud *hud) {
    if (!hud) return;
    rosie_mascot_jiggle_kick(&hud->mascot, 0.78);
    chat_play_sfx(hud, ROSIE_SFX_START);
}

void rosie_chat_hud_toggle_input(RosieChatHud *hud) {
    if (!hud) return;
    if (hud->input_open) {
        hud->input_open = false;
        chat_sync_input_mode(hud);
        if (!hud->snap.active) chat_hide(hud);
        return;
    }
    hud->input_open = true;
    chat_show(hud);
}

bool rosie_chat_hud_is_visible(const RosieChatHud *hud) {
    return hud && hud->visible;
}
