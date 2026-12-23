/* Interactive 144 Hz Minimal Wild Rose Mascot Lab (`rosie mascot-lab`) on Wayland.
 *
 * Strictly zero AI slop: pure matte smoked-obsidian surface, clean architectural monoline
 * wild rose driven LIVE by PipeWire mic input, comparing Pure Monochrome vs Subtle Botanical
 * Accent side-by-side at hero scale, HUD-pill scale, and 24x24 tray-icon scale.
 */
#include "mascot_lab.h"

#include "audio/audio.h"
#include "config.h"
#include "core/rosie_mascot.h"
#include "mascot_render.h"
#include "theme.h"

#include <cairo.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define LAB_SURF_W 920
#define LAB_SURF_H 430

typedef struct {
    VoxConfig              cfg;
    RosieMascotEngine      eng;
    RosieMascotPose        pose;
    RosieMascotState       state;
    RosieMascotPersonality personality;

    /* Live PipeWire microphone capture (real 5-band vocal Goertzel + brightness) */
    VoxAudioStream        *audio;
    bool                   mic_live;
    bool                   mic_available;
    GMutex                 mic_lock;
    RosieMascotAudioFrame  mic_frame;
    int64_t                last_pcm_us;

    /* UI & animation state */
    GtkApplication   *app;
    GtkWidget        *win;
    GtkWidget        *area;
    GtkCssProvider   *css;
    guint             tick_id;
    gint64            last_frame_us;
    double            anim_time;
    RosieSpring       enter_s;
    bool              closing;
} MascotLab;

static double lclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void on_lab_pcm(const float *samples, size_t count, void *userdata) {
    MascotLab *lab = (MascotLab *)userdata;
    if (!lab || !samples || count == 0) return;

    RosieMascotAudioFrame af;
    rosie_mascot_analyze_pcm(samples, count, 16000, lab->cfg.audio_gain, &af);

    g_mutex_lock(&lab->mic_lock);
    lab->mic_frame   = af;
    lab->last_pcm_us = g_get_monotonic_time();
    g_mutex_unlock(&lab->mic_lock);
}

static void draw_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
    double mr = fmin(r, fmin(w, h) * 0.5);
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - mr, y + mr,     mr, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - mr, y + h - mr, mr,  0.0,        M_PI * 0.5);
    cairo_arc(cr, x + mr,     y + h - mr, mr,  M_PI * 0.5, M_PI);
    cairo_arc(cr, x + mr,     y + mr,     mr,  M_PI,       M_PI * 1.5);
    cairo_close_path(cr);
}

static void draw_text_centered(
    cairo_t *cr, const char *text, double cx, double cy,
    double size_pt, PangoWeight wt, double r, double g, double b, double a
) {
    PangoLayout *ly = pango_cairo_create_layout(cr);
    PangoFontDescription *fd = pango_font_description_new();
    pango_font_description_set_family(fd, "Inter, Noto Sans, Sans");
    pango_font_description_set_weight(fd, wt);
    pango_font_description_set_absolute_size(fd, size_pt * PANGO_SCALE);
    pango_layout_set_font_description(ly, fd);
    pango_layout_set_text(ly, text, -1);

    int tw = 0, th = 0;
    pango_layout_get_pixel_size(ly, &tw, &th);
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_move_to(cr, cx - (double)tw * 0.5, cy - (double)th * 0.5);
    pango_cairo_show_layout(cr, ly);

    pango_font_description_free(fd);
    g_object_unref(ly);
}

/* Realistic smoked-obsidian Rosie HUD pill showing how the Wild Rose sits cleanly inside the pill left slot! */
static void draw_hud_pill_preview(
    cairo_t *cr, double cx, double cy, double w, double h,
    const RosieMascotPose *pose, double anim_time, bool use_accent, double ep
) {
    double x0 = cx - w * 0.5;
    double y0 = cy - h * 0.5;
    double r  = h * 0.5;

    draw_rrect(cr, x0, y0, w, h, r);
    cairo_set_source_rgba(cr, 10.0 / 255.0, 12.0 / 255.0, 15.0 / 255.0, 0.92 * ep);
    cairo_fill(cr);

    /* Wild Rose nestled neatly inside the left end of the pill (real HUD proportion!) */
    vox_render_mascot_rose(cr, x0 + h * 0.56, cy, h * 0.34, pose, NULL, use_accent);

    /* Minimal monochrome / subtle status on the right side of the pill */
    double content_cx = cx + h * 0.34;
    if (pose->state == ROSIE_MASCOT_LISTENING) {
        const int nb = 16;
        double bw = 2.6, gap = 3.2;
        double tot = nb * bw + (nb - 1) * gap;
        double bx0 = content_cx - tot * 0.5;
        for (int i = 0; i < nb; i++) {
            double u   = (double)i / (double)(nb - 1);
            double env = sin(u * M_PI);
            double osc = 0.5 + 0.5 * sin(u * 8.5 - anim_time * 9.0);
            double bh  = 3.5 + (h * 0.46) * env * (0.12 + 0.88 * pose->bloom_open * (0.45 + 0.55 * osc));
            draw_rrect(cr, bx0 + i * (bw + gap), cy - bh * 0.5, bw, bh, bw * 0.5);
            cairo_set_source_rgba(cr, 0.94, 0.96, 0.98, (0.35 + 0.55 * env) * ep);
            cairo_fill(cr);
        }
    } else if (pose->state == ROSIE_MASCOT_POLISHING) {
        draw_text_centered(cr, "Polishing", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.92, 0.94, 0.96, 0.85 * ep);
    } else if (pose->state == ROSIE_MASCOT_EDITING) {
        draw_text_centered(cr, "Voice Edit", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.96, 0.82, 0.45, 0.90 * ep);
    } else if (pose->state == ROSIE_MASCOT_PAUSED) {
        draw_text_centered(cr, "Paused", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.82, 0.85, 0.90, 0.78 * ep);
    } else if (pose->state == ROSIE_MASCOT_SENT) {
        draw_text_centered(cr, "Sent", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.94, 0.96, 0.98, 0.92 * ep);
    } else if (pose->state == ROSIE_MASCOT_CANCELLED) {
        draw_text_centered(cr, "Cancelled", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.82, 0.85, 0.90, 0.72 * ep);
    } else if (pose->state == ROSIE_MASCOT_ALERT) {
        draw_text_centered(cr, "Offline", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.96, 0.64, 0.36, 0.88 * ep);
    } else {
        draw_text_centered(cr, "Ready", content_cx, cy, 12.0, PANGO_WEIGHT_MEDIUM, 0.72, 0.76, 0.82, 0.65 * ep);
    }
}

static void on_lab_draw(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area;
    MascotLab *lab = (MascotLab *)ud;
    if (!lab) return;

    double ep = lclamp(lab->enter_s.value, 0.0, 1.0);
    if (ep <= 0.01) return;

    double w = (double)width;
    double h = (double)height;

    /* Clean matte dark backdrop (zero neon glow, zero cards, zero borders!) */
    cairo_pattern_t *bg = cairo_pattern_create_radial(w * 0.5, h * 0.50, 50.0, w * 0.5, h * 0.50, w * 0.55);
    cairo_pattern_add_color_stop_rgba(bg, 0.00, 0.035, 0.038, 0.046, 0.94 * ep);
    cairo_pattern_add_color_stop_rgba(bg, 0.70, 0.035, 0.038, 0.046, 0.84 * ep);
    cairo_pattern_add_color_stop_rgba(bg, 0.92, 0.035, 0.038, 0.046, 0.25 * ep);
    cairo_pattern_add_color_stop_rgba(bg, 1.00, 0.035, 0.038, 0.046, 0.00);
    cairo_set_source(cr, bg);
    cairo_paint(cr);
    cairo_pattern_destroy(bg);

    /* Subtle hairline divider */
    cairo_pattern_t *div_g = cairo_pattern_create_linear(0.0, 74.0, 0.0, h - 78.0);
    cairo_pattern_add_color_stop_rgba(div_g, 0.0, 1.0, 1.0, 1.0, 0.0);
    cairo_pattern_add_color_stop_rgba(div_g, 0.5, 1.0, 1.0, 1.0, 0.08 * ep);
    cairo_pattern_add_color_stop_rgba(div_g, 1.0, 1.0, 1.0, 1.0, 0.0);
    cairo_set_source(cr, div_g);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, w * 0.5, 74.0);
    cairo_line_to(cr, w * 0.5, h - 78.0);
    cairo_stroke(cr);
    cairo_pattern_destroy(div_g);

    double left_cx  = w * 0.27;
    double right_cx = w * 0.73;
    double hero_cy  = 176.0;
    double hero_r   = 62.0 * (0.88 + 0.12 * ep);
    double pill_cy  = 298.0;

    /* Left: Pure Swiss Monochrome Wild Rose */
    vox_render_mascot_rose(cr, left_cx, hero_cy, hero_r, &lab->pose, NULL, false);
    draw_hud_pill_preview(cr, left_cx, pill_cy, 198.0, 42.0, &lab->pose, lab->anim_time, false, ep);
    draw_text_centered(cr, "Monochrome Ink", left_cx + 12.0, 62.0, 13.5, PANGO_WEIGHT_SEMIBOLD, 0.94, 0.96, 0.98, 0.90 * ep);
    /* Real 24x24 tray-icon scale preview */
    vox_render_mascot_rose(cr, left_cx - 72.0, 62.0, 12.0, &lab->pose, NULL, false);

    /* Right: Wild Rose Crimson */
    vox_render_mascot_rose(cr, right_cx, hero_cy, hero_r, &lab->pose, NULL, true);
    draw_hud_pill_preview(cr, right_cx, pill_cy, 198.0, 42.0, &lab->pose, lab->anim_time, true, ep);
    draw_text_centered(cr, "Wild Rose Crimson", right_cx + 14.0, 62.0, 13.5, PANGO_WEIGHT_SEMIBOLD, 0.94, 0.96, 0.98, 0.90 * ep);
    /* Real 24x24 tray-icon scale preview */
    vox_render_mascot_rose(cr, right_cx - 82.0, 62.0, 12.0, &lab->pose, NULL, true);

    const char *st_name = "Listen";
    if (lab->state == ROSIE_MASCOT_IDLE)      st_name = "Idle";
    if (lab->state == ROSIE_MASCOT_POLISHING) st_name = "Polishing";
    if (lab->state == ROSIE_MASCOT_EDITING)   st_name = "Voice Edit";
    if (lab->state == ROSIE_MASCOT_PAUSED)    st_name = "Paused";
    if (lab->state == ROSIE_MASCOT_SENT)      st_name = "Sent";
    if (lab->state == ROSIE_MASCOT_CANCELLED) st_name = "Cancelled";
    if (lab->state == ROSIE_MASCOT_ALERT)     st_name = "Alert";

    char status_line[192];
    snprintf(status_line, sizeof(status_line), "%s · %s  —  %s  ·  %s",
             st_name, rosie_mascot_mood_name(lab->pose.mood),
             lab->personality == ROSIE_PERSONALITY_PLAYFUL ? "Playful" : "Calm",
             lab->mic_live ? "Live Mic" : "Simulated Voice");
    draw_text_centered(cr, status_line, w * 0.5, 356.0, 12.2, PANGO_WEIGHT_MEDIUM, 0.92, 0.94, 0.96, 0.84 * ep);

    draw_text_centered(
        cr,
        "[1] Idle [2] Listen [3] Polish [4] Edit [5] || [6] ✓ [7] × [8] !  [Space] Wake [B] Blink [P] Playful/Calm [M] Mic [Esc]",
        w * 0.5, 388.0, 10.2, PANGO_WEIGHT_NORMAL, 0.76, 0.80, 0.86, 0.62 * ep
    );
}

static gboolean on_lab_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer ud) {
    (void)widget;
    MascotLab *lab = (MascotLab *)ud;
    if (!lab) return G_SOURCE_REMOVE;

    gint64 now = gdk_frame_clock_get_frame_time(clock);
    double dt  = (lab->last_frame_us > 0) ? (double)(now - lab->last_frame_us) / 1000000.0 : (1.0 / 60.0);
    lab->last_frame_us = now;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05)  dt = 0.05;
    lab->anim_time += dt;

    double ep = rosie_spring_step(&lab->enter_s, lab->closing ? 0.0 : 1.0, dt);
    if (lab->closing && ep <= 0.02) {
        if (lab->win) gtk_window_close(GTK_WINDOW(lab->win));
        return G_SOURCE_REMOVE;
    }

    RosieMascotInput inp;
    memset(&inp, 0, sizeof(inp));
    inp.state       = lab->state;
    inp.personality = lab->personality;

    if (lab->state == ROSIE_MASCOT_LISTENING || lab->state == ROSIE_MASCOT_EDITING) {
        if (lab->mic_live) {
            g_mutex_lock(&lab->mic_lock);
            int64_t age_us = g_get_monotonic_time() - lab->last_pcm_us;
            double decay = (age_us > 120000) ? 0.0 : 1.0;
            inp.voice_level      = lab->mic_frame.voice_level      * decay;
            inp.voice_peak       = lab->mic_frame.voice_peak       * decay;
            inp.voice_brightness = lab->mic_frame.voice_brightness * decay;
            for (size_t i = 0; i < ROSIE_ROSE_PETALS; i++) {
                inp.band_energy[i] = lab->mic_frame.band_energy[i] * decay;
            }
            g_mutex_unlock(&lab->mic_lock);
        } else {
            /* 18-second expressive vocal story loop showcasing every Playful Listening & Edit mood:
             *   0.0-3.0s : Whisper Curl
             *   3.0-6.5s : Conversational Flow (distinct warm/bright syllables + eager petals)
             *   6.5-9.5s : Playful Flow (brisk rapid dictation + musical sway)
             *   9.5-11.8s: Joyful Twirl (loud emphasis + exact 72-deg celebratory spin!)
             *  11.8-18.0s: Pause-Wait -> Aperture Blink -> Peeking Left/Right -> Delighted Resume Perk! */
            double c = fmod(lab->anim_time, 18.0);
            double lvl = 0.0, pk = 0.0, br = 0.35;
            double focus_band = 2.0;

            if (c < 3.0) {
                double syll = pow(0.5 + 0.5 * sin(c * 9.5), 2.2);
                lvl = 0.06 + 0.09 * syll;
                pk  = 0.11 + 0.14 * syll;
                br  = 0.62;
                focus_band = 2.6 + 1.1 * sin(c * 2.1);
            } else if (c < 6.5) {
                double t = c - 3.0;
                double syll = pow(0.5 + 0.5 * sin(t * 14.5 + 0.6 * sin(t * 3.1)), 2.0);
                lvl = 0.22 + 0.34 * syll;
                pk  = lclamp(lvl * 1.25 + 0.15 * pow(syll, 3.0), 0.0, 1.0);
                br  = 0.35 + 0.35 * (0.5 + 0.5 * sin(t * 5.2));
                focus_band = 1.8 + 1.6 * sin(t * 3.8);
            } else if (c < 9.5) {
                double t = c - 6.5;
                double syll = pow(0.5 + 0.5 * sin(t * 28.0), 2.4);
                lvl = 0.26 + 0.32 * syll;
                pk  = lclamp(0.24 + 0.68 * syll, 0.0, 1.0);
                br  = 0.52 + 0.28 * sin(t * 9.0);
                focus_band = fmod(t * 4.5, 5.0);
            } else if (c < 11.8) {
                double t = c - 9.5;
                double env  = sin(lclamp(t / 2.3, 0.0, 1.0) * M_PI);
                double syll = 0.65 + 0.35 * sin(t * 18.0);
                lvl = lclamp(0.45 + 0.52 * env * syll, 0.0, 1.0);
                pk  = lclamp(lvl * 1.15, 0.0, 1.0);
                br  = 0.30 + 0.40 * env;
                focus_band = 2.0 + 1.4 * cos(t * 4.2);
            } else {
                lvl = 0.0;
                pk  = 0.0;
                br  = 0.0;
            }

            inp.voice_level      = lvl;
            inp.voice_peak       = pk;
            inp.voice_brightness = br;
            for (size_t i = 0; i < ROSIE_ROSE_PETALS; i++) {
                double dist = fabs((double)i - focus_band);
                double shape = exp(-dist * dist * 0.42);
                inp.band_energy[i] = lclamp(lvl * (0.35 + 0.90 * shape), 0.0, 1.0);
            }
        }
    }

    rosie_mascot_step(&lab->eng, &inp, dt, &lab->pose);
    gtk_widget_queue_draw(lab->area);
    return G_SOURCE_CONTINUE;
}

static gboolean on_lab_key(
    GtkEventControllerKey *ctrl, guint keyval, guint keycode, GdkModifierType mods, gpointer ud
) {
    (void)ctrl; (void)keycode; (void)mods;
    MascotLab *lab = (MascotLab *)ud;
    if (!lab) return FALSE;

    switch (keyval) {
        case GDK_KEY_Escape:
        case GDK_KEY_q:
        case GDK_KEY_Q:
            lab->closing = true;
            return TRUE;
        case GDK_KEY_1: lab->state = ROSIE_MASCOT_IDLE;      return TRUE;
        case GDK_KEY_2: lab->state = ROSIE_MASCOT_LISTENING; return TRUE;
        case GDK_KEY_3: lab->state = ROSIE_MASCOT_POLISHING; return TRUE;
        case GDK_KEY_4: lab->state = ROSIE_MASCOT_EDITING;   return TRUE;
        case GDK_KEY_5: lab->state = ROSIE_MASCOT_PAUSED;    return TRUE;
        case GDK_KEY_6: lab->state = ROSIE_MASCOT_SENT;      return TRUE;
        case GDK_KEY_7: lab->state = ROSIE_MASCOT_CANCELLED; return TRUE;
        case GDK_KEY_8: lab->state = ROSIE_MASCOT_ALERT;     return TRUE;
        case GDK_KEY_space:
            rosie_mascot_trigger_wake(&lab->eng);
            return TRUE;
        case GDK_KEY_b:
        case GDK_KEY_B:
            rosie_mascot_trigger_blink(&lab->eng, true);
            return TRUE;
        case GDK_KEY_p:
        case GDK_KEY_P:
            lab->personality = (lab->personality == ROSIE_PERSONALITY_PLAYFUL)
                ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;
            return TRUE;
        case GDK_KEY_m:
        case GDK_KEY_M:
            lab->mic_live = lab->mic_available ? !lab->mic_live : false;
            return TRUE;
        default:
            return FALSE;
    }
}

static void on_lab_activate(GtkApplication *app, gpointer ud) {
    MascotLab *lab = (MascotLab *)ud;
    lab->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(lab->win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(lab->win), LAB_SURF_W, LAB_SURF_H);
    gtk_widget_add_css_class(lab->win, "rosie-lab");

    lab->css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(
        lab->css,
        "window.rosie-lab, window.rosie-lab > * { background: transparent; box-shadow: none; border: none; }"
    );
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(), GTK_STYLE_PROVIDER(lab->css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    if (gtk_layer_is_supported()) {
        gtk_layer_init_for_window(GTK_WINDOW(lab->win));
        gtk_layer_set_namespace(GTK_WINDOW(lab->win), "rosie-mascot-lab");
        gtk_layer_set_layer(GTK_WINDOW(lab->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
        gtk_layer_set_keyboard_mode(GTK_WINDOW(lab->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
        gtk_layer_set_exclusive_zone(GTK_WINDOW(lab->win), -1);
    }

    lab->area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(lab->area), LAB_SURF_W);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(lab->area), LAB_SURF_H);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(lab->area), on_lab_draw, lab, NULL);
    gtk_window_set_child(GTK_WINDOW(lab->win), lab->area);

    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_lab_key), lab);
    gtk_widget_add_controller(lab->win, kc);

    lab->tick_id = gtk_widget_add_tick_callback(lab->win, on_lab_tick, lab, NULL);
    gtk_window_present(GTK_WINDOW(lab->win));
}

int vox_mascot_lab_run(const char *config_path) {
    MascotLab lab;
    memset(&lab, 0, sizeof(lab));
    g_mutex_init(&lab.mic_lock);

    g_autofree char *resolved = config_path ? g_strdup(config_path) : vox_config_default_path();
    vox_config_load(&lab.cfg, resolved, NULL, NULL);

    rosie_mascot_init(&lab.eng, 0);
    lab.state = ROSIE_MASCOT_LISTENING;
    rosie_spring_init(&lab.enter_s, 0.0, 220.0, 22.0);

    const VoxAudioBackend *ab = vox_audio_backend();
    if (ab && ab->start && g_strcmp0(ab->name, "none") != 0) {
        lab.audio = ab->start(on_lab_pcm, &lab);
        if (lab.audio) {
            lab.mic_available = true;
            lab.mic_live      = true;
        }
    }

    lab.app = gtk_application_new("dev.rosie.mascotlab", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(lab.app, "activate", G_CALLBACK(on_lab_activate), &lab);
    int rc = g_application_run(G_APPLICATION(lab.app), 0, NULL);

    if (lab.audio && ab && ab->stop) {
        ab->stop(lab.audio);
        lab.audio = NULL;
    }
    if (lab.css) g_object_unref(lab.css);
    g_object_unref(lab.app);
    vox_config_clear(&lab.cfg);
    g_mutex_clear(&lab.mic_lock);
    return rc;
}
