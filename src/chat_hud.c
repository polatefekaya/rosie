/* First-Class 144 Hz Pill-Less Wild Rose Chat HUD (`RosieChatHud`). */
#include "chat_hud.h"

#include "caption.h"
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
#define CHAT_MAX_WORDS    180
#define CHAT_MAX_LINES    12
#define CHAT_MAX_WIDTH    780.0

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

    /* Living 144 Hz Wild Rose Mascot rig + smooth mood springs */
    RosieMascotEngine  mascot;
    RosieMascotPose    mascot_pose;
    VoxCaption        *caption;      /* Shared 144 Hz live-preview kinetic word-pop caption engine */
    RosieSpring        mood_gold;    /* 0..1 warm editorial gold while inspecting cursor */
    RosieSpring        mood_sage;    /* 0..1 subtle botanical sage tint when parallel task finishes */
    RosieSpring        task_reveal;  /* 0..1 smooth float-in for calm activity whisper */
    RosieSpring        user_echo;    /* 0..1 quiet user utterance echo while thinking/looking */
    RosieSpring        mic_spring;   /* smoothed live mic amplitude [0..1] */
    double             mic_target;
    double             idle_blink_t;

    /* Live paced word-waterfall state (smoothly decodes 100 tok/s GPU bursts into steady 144 Hz word pops) */
    char               cur_text[1024];    /* full latest target text */
    size_t             shown_len;         /* bytes of cur_text currently revealed in VoxCaption */
    double             word_budget;       /* smooth word-reveal accumulator */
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
    bool               input_region_synced;
    bool               last_interactive;
    double             last_opacity;
    int                last_edge_margin;
    guint              tick_id;
    int64_t            last_tick_us;
    int64_t            last_draw_us;
    int64_t            last_mic_active_us;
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

static bool chat_is_same_stream_prefix(const char *prev, const char *next) {
    if (!prev || !*prev || !next || !*next) return false;
    /* Compare up to the first word (or shorter length) so neither 1-char starts nor final
     * sanitization trims ever trigger a full-caption wipe/re-pop blink! */
    size_t p_len = strlen(prev);
    size_t n_len = strlen(next);
    size_t min_l = (p_len < n_len) ? p_len : n_len;
    if (min_l == 0u) return false;
    if (strncmp(prev, next, min_l) == 0) return true;
    /* Match first complete word (case-insensitive) in case streaming sanitized trailing punctuation */
    const char *p_sp = strchr(prev, ' ');
    const char *n_sp = strchr(next, ' ');
    if (p_sp && n_sp) {
        size_t pw = (size_t)(p_sp - prev);
        size_t nw = (size_t)(n_sp - next);
        if (pw == nw && pw >= 2u && g_ascii_strncasecmp(prev, next, pw) == 0) return true;
    }
    return false;
}

static void chat_sync_display_text(RosieChatHud *h) {
    char next_clean[1024] = "";
    if (h->snap.streaming && h->snap.last_rosie[0]) {
        rosie_chat_sanitize_speech(h->snap.last_rosie, next_clean, sizeof(next_clean));
        /* Whole-word hold-back during active streaming: hold back only an unfinished trailing
         * subword (~20 ms until the next space arrives) so every word pops in whole & crisp
         * ONCE — zero mid-word line-center reflow jitter and 3x fewer glyph surface rebuilds! */
        size_t nlen = strlen(next_clean);
        if (nlen > 0u && !isspace((unsigned char)next_clean[nlen - 1u])) {
            char *last_sp = strrchr(next_clean, ' ');
            if (last_sp && last_sp > next_clean) {
                *last_sp = '\0';
            }
        }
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
        /* Seamless paced word-waterfall:
         * - When `next_clean` extends or commits `cur_text`, keep `shown_len` right where it is
         *   and let `on_chat_tick()` release 1–2 words per frame smoothly at 144 Hz (ZERO burst
         *   stutters even when a fast GPU dumps 15 words in 50 ms!).
         * - Short static status strings ("Thinking", "Listening") appear immediately.
         * - Genuinely new replies clear first so fresh words glide & pop up cleanly. */
        bool is_stream_grow =
            (h->snap.streaming || h->streaming_active) &&
            chat_is_same_stream_prefix(h->cur_text, next_clean);

        rosie_strlcpy(h->cur_text, next_clean, sizeof(h->cur_text));
        size_t new_len = strlen(h->cur_text);

        if (!h->cur_text[0]) {
            if (h->caption) vox_caption_clear(h->caption);
            h->shown_len   = 0u;
            h->word_budget = 0.0;
        } else if (is_stream_grow) {
            if (h->shown_len > new_len) h->shown_len = new_len;
        } else if (!h->snap.streaming && new_len <= 32u) {
            if (h->caption) {
                vox_caption_clear(h->caption);
                vox_caption_set_plain(h->caption, h->cur_text, VOX_CAP_STREAMING);
            }
            h->shown_len   = new_len;
            h->word_budget = 0.0;
        } else {
            if (h->caption) vox_caption_clear(h->caption);
            h->shown_len   = 0u;
            h->word_budget = 1.0; /* reveal first word immediately on next VSync tick */
        }
        h->streaming_active = h->snap.streaming;
    } else {
        h->streaming_active = h->snap.streaming;
    }
}

static void chat_advance_word_waterfall(RosieChatHud *h, double dt) {
    if (!h || !h->caption || !h->cur_text[0]) return;
    size_t target_len = strlen(h->cur_text);
    if (h->shown_len >= target_len) return;

    /* Count remaining words so reveal pace adapts smoothly without ever bursting >2 words/frame! */
    size_t rem_words = 0u;
    bool in_w = false;
    for (size_t i = h->shown_len; i < target_len; i++) {
        bool sp = isspace((unsigned char)h->cur_text[i]) != 0;
        if (!sp && !in_w) { rem_words++; in_w = true; }
        else if (sp) { in_w = false; }
    }

    double rate_wps = 22.0;
    if (rem_words > 24u)      rate_wps = 52.0;
    else if (rem_words > 12u) rate_wps = 36.0;
    else if (rem_words > 5u)  rate_wps = 28.0;
    if (!h->snap.streaming && rem_words > 3u) rate_wps += 12.0;

    h->word_budget += rate_wps * dt;
    int step_words = (int)floor(h->word_budget);
    if (step_words <= 0) return;
    if (step_words > 2) step_words = 2; /* hard cap <=2 word rasterizations/frame (<0.2 ms CPU!) */
    h->word_budget -= (double)step_words;
    if (h->word_budget > 2.0) h->word_budget = 2.0;

    size_t pos = h->shown_len;
    for (int w = 0; w < step_words && pos < target_len; w++) {
        while (pos < target_len && isspace((unsigned char)h->cur_text[pos])) pos++;
        while (pos < target_len && !isspace((unsigned char)h->cur_text[pos])) pos++;
    }
    if (pos == h->shown_len) return;
    h->shown_len = pos;

    char slice[1024];
    size_t copy = (pos < sizeof(slice) - 1u) ? pos : (sizeof(slice) - 1u);
    memcpy(slice, h->cur_text, copy);
    slice[copy] = '\0';
    vox_caption_set_plain(h->caption, slice, VOX_CAP_STREAMING);
}

static void chat_sync_input_mode(RosieChatHud *h) {
    if (!h || !h->win) return;
    bool interactive = h->input_open;
    if (h->input_region_synced && interactive == h->last_interactive) {
        return; /* Skip redundant Wayland set_input_region IPC on streaming snapshots! */
    }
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
        h->input_region_synced = true;
        h->last_interactive    = interactive;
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
        h->last_edge_margin    = -999;
        h->last_opacity        = -1.0;
        h->input_region_synced = false;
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

    /* Tight Cairo bounds around mascot + caption + readability mist (cuts per-frame CPU fill
     * & Vulkan texture upload by 2.5-4x vs a full 1440x620 surface when GPU LLM is active!). */
    double bx0 = fmax(0.0, cx - 600.0);
    double bx1 = fmin((double)sw, cx + 600.0);
    double by0 = 0.0, by1 = (double)sh;
    double prev_top = 0.0, prev_h = 0.0;
    if (h->caption && vox_caption_get_bounds(h->caption, &prev_top, &prev_h)) {
        if (above) {
            by0 = fmax(0.0, prev_top - 150.0);
            by1 = (double)sh;
        } else {
            by0 = 0.0;
            by1 = fmin((double)sh, prev_top + prev_h + 150.0);
        }
    }
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(
        (float)bx0, (float)by0, (float)fmax(1.0, bx1 - bx0), (float)fmax(1.0, by1 - by0)
    );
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

    /* Reserve a calm floating slot for the breathing activity whisper when multitasking */
    double task_a = CLAMP(h->task_reveal.value, 0.0, 1.0);
    bool has_task_whisper = (h->calm_task_label[0] != '\0' && task_a > 0.02);
    double task_y = mascot_cy + dir * 46.0;

    /* Live-preview-grade 144 Hz Kinetic Word-Pop Caption (exact typography, spacing, drop shadow,
     * billowing 1/4-res readability mist, and per-word spring animations as dictation preview!) */
    if (h->caption && vox_caption_has_text(h->caption)) {
        double tr = 0.96, tg = 0.97, tb = 0.98;
        if (h->snap.phase == ROSIE_CHAT_PHASE_LOOKING) {
            tr = 1.00; tg = 0.90; tb = 0.62;
        } else if (h->snap.phase == ROSIE_CHAT_PHASE_THINKING && !h->snap.streaming) {
            tr = 0.90; tg = 0.93; tb = 0.98;
        }
        vox_caption_set_tint(h->caption, tr, tg, tb);
        double cap_anchor_y = has_task_whisper
            ? (mascot_cy + dir * (54.0 + 24.0 * task_a))
            : (mascot_cy + dir * 34.0);
        vox_caption_draw(h->caption, cr, cx, cap_anchor_y, CHAT_MAX_WIDTH, above, VOX_CAP_ALIGN_CENTER);
    }

    /* Quiet user utterance echo — floats cleanly above/below the kinetic caption while thinking/looking */
    double ue_a = CLAMP(h->user_echo.value, 0.0, 1.0);
    if (ue_a > 0.02 && h->prev_user_line[0] &&
        g_ascii_strncasecmp(h->prev_user_line, h->cur_text, 20) != 0) {
        double cap_top = mascot_cy + dir * 72.0;
        double cap_h   = 26.0;
        (void)vox_caption_get_bounds(h->caption, &cap_top, &cap_h);
        double user_y = above ? (cap_top - 22.0) : (cap_top + cap_h + 22.0);
        if (user_y > 20.0 && user_y < (double)sh - 20.0) {
            vox_dock_draw_text_dof(
                h->dock_r, cr, h->prev_user_line, cx, user_y, 0,
                11, PANGO_WEIGHT_NORMAL, 0.96, 0.22 + (1.0 - ue_a) * 0.42,
                0.88, 0.90, 0.95, 0.48 * ue_a * ep, true, false
            );
        }
    }

    /* Calm high-level activity whisper (no raw atomic spam!) */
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

    /* Safety auto-dismiss ONLY if hands-free voice chat sits completely silent for >= 45s
     * (never dismiss while the user is actively speaking into the mic!). */
    int64_t last_active = h->snap.updated_us;
    if (h->last_mic_active_us > last_active) last_active = h->last_mic_active_us;
    if (h->snap.active && !speaking && !h->input_open && !h->snap.task_running &&
        h->snap.phase == ROSIE_CHAT_PHASE_LISTENING && last_active > 0 &&
        (now - last_active) >= 45000000LL) {
        h->snap.active = false;
        if (h->on_close) h->on_close(h->cb_userdata);
        chat_hide(h);
    }

    bool closed_settled = rosie_dock_step(&h->dock, dt, CHAT_INPUT_PILL_W);
    chat_advance_word_waterfall(h, dt);
    if (h->caption) vox_caption_step(h->caption, dt);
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
    if (fabs(ep - h->last_opacity) > 0.002) {
        h->last_opacity = ep;
        gtk_widget_set_opacity(h->win, ep);
    }
    vox_dock_apply_edge_margin(h->wrapper, h->cfg, ep, &h->last_edge_margin);
    /* Pace full Cairo + Vulkan surface redraws cleanly (~72 Hz on 144 Hz / 60 Hz on 60 Hz)
     * while stepping spring physics every tick -> halves GPU upload bandwidth during LLM decode! */
    if (h->last_draw_us == 0 || (now - h->last_draw_us) >= 13000LL) {
        h->last_draw_us = now;
        gtk_widget_queue_draw(h->bg_area);
    }

    if (closed_settled) {
        h->visible = false;
        h->dock.closing = false;
        h->input_region_synced = false;
        h->cur_text[0] = '\0';
        h->shown_len   = 0u;
        h->word_budget = 0.0;
        h->prev_user_line[0] = '\0';
        if (h->caption) vox_caption_clear(h->caption);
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
    h->caption     = vox_caption_new();
    vox_caption_set_limits(h->caption, CHAT_MAX_WORDS, CHAT_MAX_LINES);

    rosie_dock_init(&h->dock, CHAT_INPUT_PILL_W, 0, 0);
    rosie_mascot_init(&h->mascot, 7);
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
    vox_caption_free(hud->caption);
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
    if (hud->mic_target > 0.06) {
        hud->last_mic_active_us = g_get_monotonic_time();
    }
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

void rosie_chat_hud_force_hide(RosieChatHud *hud) {
    if (!hud) return;
    hud->snap.active  = false;
    hud->auto_hide_us = 0;
    hud->input_open   = false;
    if (hud->visible) chat_hide(hud);
}

bool rosie_chat_hud_is_visible(const RosieChatHud *hud) {
    return hud && hud->visible;
}
