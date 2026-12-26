/* Unified Rosie Live Agent HUD — Ambitious 5-Pillar Pill-Less Wild Rose Experience.
 *
 * Designed as one cohesive, living surface matching Rosie's main Wild Rose HUD & Quick Settings:
 *   1. Liquid Cross-Dissolve Step Stream: incoming steps glide up & sharpen from optical DoF blur
 *      while outgoing steps lift & dissolve softly above (zero snapping, up to 3 balanced lines).
 *   2. Pure Human Micro-Copy: zero brackets, hashes, arrows, dots, or coded symbols anywhere.
 *   3. Playful Soul v2 Choreography + Live TTS Speaking Sync: every agent phase (planning,
 *      looking, acting, watching, speaking, asking, done) drives distinct Wild Rose body language;
 *      while Supertonic-3 speaks aloud, all 5 petals dance gently in speech cadence and auto-hide
 *      pauses until the final syllable finishes.
 *   4. Smooth Mood-Tinted 3-Color Vulkan Bezel Glow: spring-blends between your active theme
 *      (working), Voice-Edit Gold (asking/confirming), and Sage Mint (done exhale) at 144 Hz.
 *   5. Weightless Tactile Click Ripple: a dedicated 100% click-through 0.42s expanding rose ring
 *      pulses cleanly at the exact desktop coordinate whenever Rosie clicks (0.00% idle CPU).
 */
#include "agent_hud.h"

#include "core/rosie_base.h"
#include "core/rosie_chat.h"
#include "core/rosie_cu_presence.h"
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

#define AGENT_PILL_INPUT_W 520.0
#define RIPPLE_SIZE_PX     120
#define RIPPLE_DURATION_S  0.42

#define AGENT_MAX_LINES   4
#define AGENT_LINE_STRIDE 96
#define AGENT_SURF_H      500

typedef enum {
    AGENT_UI_HIDDEN = 0,
    AGENT_UI_FOLLOW,   /* pill-less click-through Wild Rose mascot + liquid blurred step stream */
    AGENT_UI_CONFIRM,  /* Tier-2 Confirm controls: Approve / Deny / Stop */
    AGENT_UI_HUB,      /* Control strip: Steer / Pause / Stop */
    AGENT_UI_INPUT     /* Inline text entry for ASK reply, Steer, or Launch goal */
} AgentUiMode;

typedef struct _AgentGlowCanvas {
    GtkWidget   parent_instance;
    VoxAgentHud *hud;
} AgentGlowCanvas;

typedef struct _AgentGlowCanvasClass {
    GtkWidgetClass parent_class;
} AgentGlowCanvasClass;

G_DEFINE_TYPE(AgentGlowCanvas, agent_glow_canvas, GTK_TYPE_WIDGET)

struct VoxAgentHud {
    GtkApplication    *app;
    RosieLinuxAgent   *agent;
    RosieTts          *tts;          /* borrowed pointer for live speaking sync (NULL-safe) */
    const VoxConfig   *cfg;
    VoxTheme           theme;
    VoxDockRenderer   *dock_r;
    RosieDockState     dock;
    RosieDockLayout    last_layout;

    /* Living 144 Hz Wild Rose Mascot rig + smooth mood & cross-dissolve springs */
    RosieMascotEngine  mascot;
    RosieMascotPose    mascot_pose;
    RosieSpring        text_xfade;   /* 0..1 liquid cross-dissolve between outgoing & incoming text */
    RosieSpring        mood_gold;    /* 0..1 smooth glow shift to Voice-Edit Gold on ASK/CONFIRM */
    RosieSpring        mood_sage;    /* 0..1 smooth glow exhale to Sage Mint on DONE */
    double             watch_blink_t;

    /* Dual-generation 4-line balanced captions for zero-snap liquid cross-dissolve */
    char               cur_text[512];
    char               cur_lines[AGENT_MAX_LINES][AGENT_LINE_STRIDE];
    int                cur_n_lines;
    char               out_lines[AGENT_MAX_LINES][AGENT_LINE_STRIDE];
    int                out_n_lines;

    uint32_t           prev_trail_count;
    RosieAgentPhase    prev_phase;
    bool               was_speaking;

    /* Dedicated weightless click-through tactile ripple overlay (0% idle CPU!) */
    GtkWidget         *ripple_win;
    GtkWidget         *ripple_area;
    guint              ripple_tick_id;
    int64_t            ripple_start_us;
    double             ripple_t;
    uint32_t           last_click_seq;

    /* Native 144 Hz click-through visual coach highlight overlay (0% idle CPU!) */
    GtkWidget         *guide_win;
    GtkWidget         *guide_area;
    guint              guide_tick_id;
    RosieGuideState    guide_state;
    uint32_t           last_guide_seq;
    int                guide_pad_x;
    int                guide_pad_top;
    int                guide_box_w;
    int                guide_box_h;

    GtkWidget         *win;
    GtkWidget         *overlay;
    GtkWidget         *bg_area;
    GtkWidget         *wrapper;
    GtkWidget         *pill_box;
    GtkWidget         *pill_area;
    GtkWidget         *input_entry;
    GtkCssProvider    *css_provider;

    AgentUiMode        ui_mode;
    bool               input_is_launch;
    bool               visible;
    bool               capture_veiled;
    bool               want_kbd;
    int                last_pill_w;
    int                last_edge_margin;
    guint              tick_id;
    int64_t            last_tick_us;
    int64_t            auto_hide_us;

    RosieAgentSnapshot snap;
    RosieAgentState    prev_state;
};

static bool state_is_active(RosieAgentState st) {
    return st == ROSIE_AGENT_RUNNING || st == ROSIE_AGENT_WATCHING ||
           st == ROSIE_AGENT_PAUSED  || st == ROSIE_AGENT_CONFIRMING ||
           st == ROSIE_AGENT_ASKING;
}

static bool mode_is_interactive(AgentUiMode m) {
    return m == AGENT_UI_CONFIRM || m == AGENT_UI_HUB || m == AGENT_UI_INPUT;
}

static void hud_play_sfx(const VoxAgentHud *h, RosieSfxKind kind) {
    if (h && h->cfg && h->cfg->audio_sound_effects) {
        rosie_synth_play(kind, h->cfg->audio_sound_volume);
    }
}

/* Strip coded symbols, brackets, hashes, underscores, and technical suffixes so every line
 * displayed on the Agent HUD reads like calm, plain human language.
 */
static void clean_human_text(const char *raw, char *out, size_t cap, size_t max_chars) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!raw || !*raw) return;

    const char *p = raw;
    if (g_ascii_strncasecmp(p, "Starting: ", 10) == 0) p += 10;
    else if (g_ascii_strncasecmp(p, "Backstep: ", 10) == 0) p += 10;

    size_t w = 0;
    bool prev_space = true;
    int paren_depth = 0;
    int bracket_depth = 0;

    while (*p && w + 1 < cap && w < max_chars) {
        unsigned char c = (unsigned char)*p;
        if (c == '[') { bracket_depth++; p++; continue; }
        if (c == ']') { if (bracket_depth > 0) bracket_depth--; p++; continue; }
        if (c == '(') { paren_depth++; p++; continue; }
        if (c == ')') { if (paren_depth > 0) paren_depth--; p++; continue; }
        if (bracket_depth > 0 || paren_depth > 0) { p++; continue; }

        if (c >= 0xE2 && c <= 0xEF) {
            const char *next = g_utf8_find_next_char(p, NULL);
            p = next ? next : (p + 1);
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }
        if (c == 0xC2 && (unsigned char)p[1] == 0xB7) {
            p += 2;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }

        if (c == '_' || c == '|' || c == '#' || c == '"' || c == '\'' ||
            c == '<' || c == '>' || c == '{' || c == '}' || c == '~' ||
            c == '`' || c == '\\' || c == '*' || c == '=' || c == '+') {
            p++;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }
        if (c == ':' && p[1] == ' ') {
            p += 2;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }
        if (c == '-' && p[1] == '>') {
            p += 2;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }
        if (isspace(c)) {
            p++;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }

        if (c >= 0x80) {
            const char *next = g_utf8_find_next_char(p, NULL);
            size_t clen = next ? (size_t)(next - p) : 1u;
            if (w + clen < cap) {
                memcpy(out + w, p, clen);
                w += clen;
                prev_space = false;
            }
            p += clen;
        } else {
            out[w++] = (char)c;
            prev_space = false;
            p++;
        }
    }

    while (w > 0 && (out[w - 1] == ' ' || out[w - 1] == '.' || out[w - 1] == ':' || out[w - 1] == '-')) {
        w--;
    }
    out[w] = '\0';

    if (out[0] >= 'a' && out[0] <= 'z') {
        out[0] = (char)(out[0] - 'a' + 'A');
    }
}

/* Resolve the human-facing primary text for the current snapshot & cross-dissolve if changed.
 * While running/watching, distills raw atomic substeps into calm phase labels (middle ground:
 * informative without noisy internal plumbing); on DONE/ASK/CONFIRM, displays the full answer! */
static void hud_sync_primary_text(VoxAgentHud *h) {
    char next_clean[512] = "";
    if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        rosie_strlcpy(next_clean, "What should Rosie do", sizeof(next_clean));
    } else if (h->snap.goal[0]) {
        bool is_active_work = (h->snap.state == ROSIE_AGENT_RUNNING ||
                               h->snap.state == ROSIE_AGENT_WATCHING) &&
                              !h->snap.prompt_text[0];
        if (is_active_work) {
            char calm[96] = "";
            rosie_chat_summarize_activity(h->snap.status_line, true, calm, sizeof(calm));
            if (h->snap.phase_total > 1u && h->snap.phase_idx >= 1u) {
                snprintf(next_clean, sizeof(next_clean), "%s · %u/%u",
                         calm, h->snap.phase_idx, h->snap.phase_total);
            } else {
                rosie_strlcpy(next_clean, calm, sizeof(next_clean));
            }
        } else {
            const char *raw = h->snap.prompt_text[0] ? h->snap.prompt_text : h->snap.status_line;
            if (h->snap.state == ROSIE_AGENT_DONE) {
                rosie_chat_sanitize_speech(raw, next_clean, sizeof(next_clean));
            } else {
                clean_human_text(raw, next_clean, sizeof(next_clean), 360);
            }
        }
        if (!next_clean[0]) {
            if (h->snap.state == ROSIE_AGENT_DONE)          rosie_strlcpy(next_clean, "All done", sizeof(next_clean));
            else if (h->snap.state == ROSIE_AGENT_WATCHING) rosie_strlcpy(next_clean, "Waiting for a reply", sizeof(next_clean));
            else if (h->snap.state == ROSIE_AGENT_PAUSED)   rosie_strlcpy(next_clean, "Paused", sizeof(next_clean));
            else if (h->snap.state == ROSIE_AGENT_STOPPED)  rosie_strlcpy(next_clean, "Stopped", sizeof(next_clean));
            else                                            rosie_strlcpy(next_clean, "Working", sizeof(next_clean));
        }
    }

    if (strcmp(next_clean, h->cur_text) != 0) {
        if (h->cur_n_lines > 0 && h->cur_text[0]) {
            h->out_n_lines = h->cur_n_lines;
            for (int i = 0; i < h->cur_n_lines && i < AGENT_MAX_LINES; i++) {
                rosie_strlcpy(h->out_lines[i], h->cur_lines[i], sizeof(h->out_lines[i]));
            }
        } else {
            h->out_n_lines = 0;
        }
        rosie_strlcpy(h->cur_text, next_clean, sizeof(h->cur_text));
        h->cur_n_lines = rosie_chat_wrap_caption(
            h->cur_text, AGENT_MAX_LINES, 72u,
            &h->cur_lines[0][0], AGENT_LINE_STRIDE
        );
        rosie_spring_reset(&h->text_xfade, 0.0);
    }
}

/* ---------- Pillar 5: Weightless Tactile Click Ripple Overlay ---------- */

static void on_draw_ripple(GtkDrawingArea *area, cairo_t *cr, int w, int h, gpointer ud) {
    (void)area;
    VoxAgentHud *hud = (VoxAgentHud *)ud;
    if (!hud || hud->ripple_t < 0.0 || hud->ripple_t >= 1.0) return;

    double t = CLAMP(hud->ripple_t, 0.0, 1.0);
    double ease = 1.0 - pow(1.0 - t, 3.0); /* silky ease-out cubic */
    double cx = (double)w * 0.5;
    double cy = (double)h * 0.5;

    VoxRgb cols[3];
    vox_render_resolve_palette(hud->cfg, &hud->theme, cols);

    /* Expanding ultra-thin translucent Wild Rose ring */
    double r = 7.0 + 38.0 * ease;
    double ring_a = (1.0 - t) * (1.0 - 0.35 * t) * 0.86;
    cairo_set_source_rgba(cr, cols[2].r, cols[2].g, cols[2].b, ring_a * 0.22);
    cairo_set_line_width(cr, 6.0 * (1.0 - 0.5 * t));
    cairo_arc(cr, cx, cy, r, 0.0, 2.0 * G_PI);
    cairo_stroke(cr);

    cairo_set_source_rgba(cr, cols[2].r * 0.6 + 0.4, cols[2].g * 0.6 + 0.4, cols[2].b * 0.6 + 0.4, ring_a);
    cairo_set_line_width(cr, 2.0 - 1.1 * t);
    cairo_arc(cr, cx, cy, r, 0.0, 2.0 * G_PI);
    cairo_stroke(cr);

    /* Tiny vanishing center droplet in the first 0.18s */
    if (t < 0.45) {
        double dt = 1.0 - (t / 0.45);
        double dr = 4.5 * dt;
        cairo_set_source_rgba(cr, cols[0].r * 0.5 + 0.5, cols[0].g * 0.5 + 0.5, cols[0].b * 0.5 + 0.5, dt * 0.82);
        cairo_arc(cr, cx, cy, dr, 0.0, 2.0 * G_PI);
        cairo_fill(cr);
    }
}

static gboolean on_ripple_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w; (void)clk;
    VoxAgentHud *h = (VoxAgentHud *)ud;
    if (!h || !h->ripple_win) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double elapsed_s = (double)(now - h->ripple_start_us) / 1000000.0;
    h->ripple_t = elapsed_s / RIPPLE_DURATION_S;

    if (h->ripple_t >= 1.0) {
        h->ripple_t = 1.0;
        h->ripple_tick_id = 0;
        gtk_widget_set_visible(h->ripple_win, FALSE);
        return G_SOURCE_REMOVE;
    }
    gtk_widget_queue_draw(h->ripple_area);
    return G_SOURCE_CONTINUE;
}

static void hud_trigger_click_ripple(VoxAgentHud *h, int32_t x, int32_t y) {
    if (!h || !h->ripple_win || x <= 0 || y <= 0) return;

    int mx = x - (RIPPLE_SIZE_PX / 2);
    int my = y - (RIPPLE_SIZE_PX / 2);
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;
    gtk_layer_set_margin(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_EDGE_LEFT, mx);
    gtk_layer_set_margin(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_EDGE_TOP,  my);

    h->ripple_start_us = g_get_monotonic_time();
    h->ripple_t = 0.0;
    gtk_widget_set_visible(h->ripple_win, TRUE);
    gtk_window_present(GTK_WINDOW(h->ripple_win));

    /* Guarantee 100% click-through empty Wayland input region every show */
    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(h->ripple_win));
    if (surf) {
        cairo_region_t *empty = cairo_region_create();
        gdk_surface_set_input_region(surf, empty);
        cairo_region_destroy(empty);
    }

    if (h->ripple_tick_id == 0) {
        h->ripple_tick_id = gtk_widget_add_tick_callback(h->ripple_win, on_ripple_tick, h, NULL);
    }
    gtk_widget_queue_draw(h->ripple_area);
}

/* ---------- Native 144 Hz Click-Through Visual Guide Overlay (GUIDE action) ---------- */

static void draw_rounded_box(cairo_t *cr, double x, double y, double w, double h, double r) {
    if (r > w * 0.5) r = w * 0.5;
    if (r > h * 0.5) r = h * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -G_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r,  0.0,        G_PI * 0.5);
    cairo_arc(cr, x + r,     y + h - r, r,  G_PI * 0.5, G_PI);
    cairo_arc(cr, x + r,     y + r,     r,  G_PI,       G_PI * 1.5);
    cairo_close_path(cr);
}

static void on_draw_guide(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer ud) {
    (void)area; (void)width; (void)height;
    VoxAgentHud *h = (VoxAgentHud *)ud;
    if (!h) return;

    RosieGuideFrame gf = rosie_guide_eval(&h->guide_state, g_get_monotonic_time());
    if (!gf.visible || gf.alpha <= 0.01f) return;

    VoxRgb cols[3];
    vox_render_resolve_palette(h->cfg, &h->theme, cols);

    double bx = (double)h->guide_pad_x;
    double by = (double)h->guide_pad_top;
    double bw = (double)h->guide_box_w;
    double bh = (double)h->guide_box_h;
    double cx = bx + bw * 0.5;
    double cy = by + bh * 0.5;
    double sw = bw * (double)gf.scale;
    double sh = bh * (double)gf.scale;
    double rx = cx - sw * 0.5;
    double ry = cy - sh * 0.5;
    double a  = (double)gf.alpha;
    double pulse = (double)gf.pulse;

    /* 1. Soft breathing outer Wild Rose luminous halo */
    draw_rounded_box(cr, rx - 5.0, ry - 5.0, sw + 10.0, sh + 10.0, 14.0);
    cairo_set_source_rgba(cr, cols[2].r, cols[2].g, cols[2].b, a * (0.20 + 0.14 * pulse));
    cairo_set_line_width(cr, 7.0 + 2.0 * pulse);
    cairo_stroke(cr);

    /* 2. Crisp glowing target border */
    draw_rounded_box(cr, rx - 2.0, ry - 2.0, sw + 4.0, sh + 4.0, 11.0);
    cairo_set_source_rgba(cr, cols[0].r * 0.35 + 0.65, cols[0].g * 0.35 + 0.65,
                          cols[0].b * 0.35 + 0.65, a * 0.94);
    cairo_set_line_width(cr, 2.2);
    cairo_stroke(cr);

    /* 3. Floating smoked-obsidian callout pill right above the highlighted control */
    if (h->guide_state.label[0]) {
        PangoLayout *ly = pango_cairo_create_layout(cr);
        PangoFontDescription *fd = pango_font_description_from_string("Sans Bold 10.5");
        pango_layout_set_font_description(ly, fd);
        pango_layout_set_text(ly, h->guide_state.label, -1);
        int tw = 0, th = 0;
        pango_layout_get_pixel_size(ly, &tw, &th);
        pango_font_description_free(fd);

        double pw = (double)tw + 24.0;
        double ph = (double)th + 12.0;
        double px = cx - pw * 0.5;
        if (px < 6.0) px = 6.0;
        if (px + pw > (double)width - 6.0) px = (double)width - pw - 6.0;
        double py = ry - ph - 12.0;
        if (py < 4.0) py = ry + sh + 12.0;

        draw_rounded_box(cr, px, py, pw, ph, ph * 0.5);
        cairo_set_source_rgba(cr, 0.07, 0.07, 0.09, a * 0.90);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, cols[2].r, cols[2].g, cols[2].b, a * 0.65);
        cairo_set_line_width(cr, 1.2);
        cairo_stroke(cr);

        cairo_set_source_rgba(cr, 0.97, 0.97, 0.99, a * 0.96);
        cairo_move_to(cr, px + 12.0, py + (ph - (double)th) * 0.5);
        pango_cairo_show_layout(cr, ly);
        g_object_unref(ly);
    }
}

static gboolean on_guide_tick(GtkWidget *w, GdkFrameClock *clk, gpointer ud) {
    (void)w; (void)clk;
    VoxAgentHud *h = (VoxAgentHud *)ud;
    if (!h || !h->guide_win) return G_SOURCE_REMOVE;
    RosieGuideFrame gf = rosie_guide_eval(&h->guide_state, g_get_monotonic_time());
    if (!gf.visible) {
        h->guide_tick_id = 0;
        rosie_guide_clear(&h->guide_state);
        gtk_widget_set_visible(h->guide_win, FALSE);
        return G_SOURCE_REMOVE;
    }
    gtk_widget_queue_draw(h->guide_area);
    return G_SOURCE_CONTINUE;
}

static void hud_trigger_guide_overlay(VoxAgentHud *h, RosieCuRect target, const char *label, uint32_t dur_ms) {
    if (!h || !h->guide_win || target.w <= 2 || target.h <= 2) return;
    rosie_guide_show(&h->guide_state, target, label, dur_ms, g_get_monotonic_time());

    const int pad_x = 96;
    const int pad_top = 56;
    const int pad_bot = 56;
    int win_w = target.w + pad_x * 2;
    int win_h = target.h + pad_top + pad_bot;
    if (win_w < 260) win_w = 260;
    if (win_h < 140) win_h = 140;

    int mx = target.x - (win_w - target.w) / 2;
    int my = target.y - pad_top;
    if (mx < 0) mx = 0;
    if (my < 0) my = 0;

    h->guide_pad_x   = target.x - mx;
    h->guide_pad_top = target.y - my;
    h->guide_box_w   = target.w;
    h->guide_box_h   = target.h;

    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->guide_area), win_w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->guide_area), win_h);
    gtk_window_set_default_size(GTK_WINDOW(h->guide_win), win_w, win_h);
    gtk_layer_set_margin(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_EDGE_LEFT, mx);
    gtk_layer_set_margin(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_EDGE_TOP,  my);

    gtk_widget_set_visible(h->guide_win, TRUE);
    gtk_window_present(GTK_WINDOW(h->guide_win));

    GdkSurface *surf = gtk_native_get_surface(GTK_NATIVE(h->guide_win));
    if (surf) {
        cairo_region_t *empty = cairo_region_create();
        gdk_surface_set_input_region(surf, empty);
        cairo_region_destroy(empty);
    }

    if (h->guide_tick_id == 0) {
        h->guide_tick_id = gtk_widget_add_tick_callback(h->guide_win, on_guide_tick, h, NULL);
    }
    gtk_widget_queue_draw(h->guide_area);
}

/* ---------- Rail & Input Helpers ---------- */

static int hud_rail_items(const VoxAgentHud *h, const char *labels_out[4]) {
    if (h->ui_mode == AGENT_UI_CONFIRM) {
        labels_out[0] = "Approve";
        labels_out[1] = "Deny";
        labels_out[2] = "Stop";
        return 3;
    }
    if (h->ui_mode == AGENT_UI_HUB) {
        if (h->snap.state == ROSIE_AGENT_PAUSED) {
            labels_out[0] = "Resume";
            labels_out[1] = "Steer";
            labels_out[2] = "Stop";
        } else {
            labels_out[0] = "Steer";
            labels_out[1] = "Pause";
            labels_out[2] = "Stop";
        }
        return 3;
    }
    return 0;
}

static double hud_target_pill_width(VoxAgentHud *h) {
    if (h->ui_mode == AGENT_UI_INPUT) return AGENT_PILL_INPUT_W;
    const char *labels[4];
    int n = hud_rail_items(h, labels);
    if (n > 0) {
        return vox_dock_measure_ideal_width(h->dock_r, labels, n, 340.0, 560.0);
    }
    return 180.0;
}

static void hud_sync_input_mode(VoxAgentHud *h) {
    if (!h || !h->win) return;
    bool interactive = mode_is_interactive(h->ui_mode);
    if (interactive != h->want_kbd) {
        h->want_kbd = interactive;
        gtk_layer_set_keyboard_mode(
            GTK_WINDOW(h->win),
            interactive ? GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE
                        : GTK_LAYER_SHELL_KEYBOARD_MODE_NONE
        );
        if (interactive && h->visible) {
            gtk_window_present(GTK_WINDOW(h->win));
        }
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

    bool text_mode = (h->ui_mode == AGENT_UI_INPUT);
    gtk_widget_set_visible(h->pill_box,    interactive);
    gtk_widget_set_visible(h->pill_area,   interactive && !text_mode);
    gtk_widget_set_visible(h->input_entry, text_mode);
    if (text_mode) {
        gtk_editable_set_text(GTK_EDITABLE(h->input_entry), "");
        if (h->input_is_launch) {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Tell Rosie what to do");
        } else if (h->snap.state == ROSIE_AGENT_ASKING) {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Speak or type your reply");
        } else {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Guide Rosie");
        }
        gtk_widget_grab_focus(h->input_entry);
    }
}

static gboolean on_agent_tick(GtkWidget *w, GdkFrameClock *clock, gpointer userdata);

static void hud_ensure_ticking(VoxAgentHud *h) {
    if (!h || !h->win || h->tick_id != 0) return;
    h->last_tick_us = g_get_monotonic_time();
    h->tick_id = gtk_widget_add_tick_callback(h->win, on_agent_tick, h, NULL);
}

static void hud_stop_ticking(VoxAgentHud *h) {
    if (!h || !h->win || h->tick_id == 0) return;
    gtk_widget_remove_tick_callback(h->win, h->tick_id);
    h->tick_id = 0;
}

static void hud_show(VoxAgentHud *h) {
    if (!h || !h->win) return;
    const char *labels[4];
    int n = hud_rail_items(h, labels);
    rosie_dock_set_items(&h->dock, n, 0);
    rosie_dock_open(&h->dock);
    double tw = hud_target_pill_width(h);
    if (!h->visible) {
        h->dock.pill_w_spring.value = tw;
        h->dock.pill_w_spring.velocity = 0.0;
        h->last_pill_w = -1;
        h->last_edge_margin = -999;
        h->visible = true;
        rosie_mascot_trigger_wake(&h->mascot);
        gtk_widget_set_visible(h->win, TRUE);
        gtk_window_present(GTK_WINDOW(h->win));
    } else {
        h->dock.pill_kick.velocity += 22.0;
    }
    hud_sync_primary_text(h);
    hud_sync_input_mode(h);
    hud_ensure_ticking(h);
}

static void hud_hide(VoxAgentHud *h) {
    if (!h) return;
    h->ui_mode = AGENT_UI_HIDDEN;
    rosie_dock_close(&h->dock);
    hud_sync_input_mode(h);
    hud_ensure_ticking(h);
}

static void hud_activate_rail_item(VoxAgentHud *h, int idx) {
    if (!h || !h->agent) return;
    if (h->ui_mode == AGENT_UI_CONFIRM) {
        if (idx == 0) {
            hud_play_sfx(h, ROSIE_SFX_START);
            rosie_linux_agent_approve(h->agent);
            h->ui_mode = AGENT_UI_FOLLOW;
        } else if (idx == 1) {
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            rosie_linux_agent_deny(h->agent);
            h->ui_mode = AGENT_UI_FOLLOW;
        } else if (idx == 2) {
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            rosie_linux_agent_stop(h->agent);
            h->ui_mode = AGENT_UI_FOLLOW;
        }
        hud_sync_input_mode(h);
        return;
    }

    if (h->ui_mode == AGENT_UI_HUB) {
        bool paused = (h->snap.state == ROSIE_AGENT_PAUSED);
        if ((paused && idx == 0) || (!paused && idx == 1)) {
            if (paused) {
                hud_play_sfx(h, ROSIE_SFX_START);
                rosie_linux_agent_resume(h->agent);
            } else {
                hud_play_sfx(h, ROSIE_SFX_PAUSE);
                rosie_linux_agent_pause(h->agent);
            }
            h->ui_mode = AGENT_UI_FOLLOW;
            hud_sync_input_mode(h);
        } else if ((paused && idx == 1) || (!paused && idx == 0)) {
            h->ui_mode = AGENT_UI_INPUT;
            h->input_is_launch = false;
            hud_show(h);
        } else if (idx == 2) {
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            rosie_linux_agent_stop(h->agent);
            hud_hide(h);
        }
    }
}

/* ---------- 144 Hz Mood-Tinted Vulkan Glow + Wild Rose Mascot + Liquid Blurred Stream ---------- */

static VoxRgb lerp_rgb(VoxRgb a, VoxRgb b, double t) {
    t = CLAMP(t, 0.0, 1.0);
    return (VoxRgb){
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t
    };
}

static void hud_resolve_mood_palette(const VoxAgentHud *h, VoxRgb out[3]) {
    vox_render_resolve_palette(h->cfg, &h->theme, out);

    static const VoxRgb kGold[3] = {
        { 0.91, 0.64, 0.24 }, { 0.95, 0.76, 0.35 }, { 1.00, 0.88, 0.54 }
    };
    static const VoxRgb kSage[3] = {
        { 0.29, 0.72, 0.48 }, { 0.42, 0.84, 0.60 }, { 0.64, 0.94, 0.77 }
    };

    double g = CLAMP(h->mood_gold.value, 0.0, 1.0);
    double s = CLAMP(h->mood_sage.value, 0.0, 1.0);
    for (int i = 0; i < 3; i++) {
        if (g > 0.005) out[i] = lerp_rgb(out[i], kGold[i], g);
        if (s > 0.005) out[i] = lerp_rgb(out[i], kSage[i], s);
    }
}

static void agent_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    AgentGlowCanvas *self = (AgentGlowCanvas *)widget;
    VoxAgentHud *h = self->hud;
    if (!h || !h->visible) return;

    int sw = gtk_widget_get_width(widget);
    int sh = gtk_widget_get_height(widget);
    if (sw <= 1 || sh <= 1) return;

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    if (ep < 0.01) return;

    bool interactive = mode_is_interactive(h->ui_mode);
    bool speaking = (h->tts && rosie_tts_is_speaking(h->tts));
    bool above = vox_dock_places_above(h->cfg ? h->cfg->position : VOX_POS_BOTTOM_CENTER);
    double dir = above ? -1.0 : 1.0;
    double margin = h->cfg ? (double)h->cfg->edge_margin_px : 18.0;
    double slide = (1.0 - ep) * 20.0;

    double cx = (double)sw * 0.5;
    double anchor_cy = above ? ((double)sh - margin - 28.0 + slide)
                             : (margin + 28.0 - slide);
    double glow_w = interactive ? fmax(260.0, h->dock.pill_w_spring.value) : 230.0;

    double pulse = 0.22;
    if (speaking) {
        pulse = 0.36 + 0.24 * (0.5 + 0.5 * sin(h->dock.anim_time * 9.5))
                     * (0.65 + 0.35 * sin(h->dock.anim_time * 3.1));
    } else if (h->snap.state == ROSIE_AGENT_RUNNING) {
        pulse = 0.30 + 0.14 * (0.5 + 0.5 * sin(h->dock.anim_time * 3.6));
    } else if (h->snap.state == ROSIE_AGENT_WATCHING) {
        pulse = 0.20 + 0.08 * (0.5 + 0.5 * sin(h->dock.anim_time * 1.6));
    } else if (h->snap.state == ROSIE_AGENT_CONFIRMING || h->snap.state == ROSIE_AGENT_ASKING) {
        pulse = 0.40 + 0.14 * (0.5 + 0.5 * sin(h->dock.anim_time * 4.2));
    } else if (h->snap.state == ROSIE_AGENT_DONE) {
        pulse = 0.28 + 0.08 * (0.5 + 0.5 * sin(h->dock.anim_time * 2.2));
    }

    VoxRgb mood_pal[3];
    hud_resolve_mood_palette(h, mood_pal);

    vox_dock_snapshot_glow_palette(
        h->dock_r, snap, sw, sh, cx, anchor_cy, glow_w, 46.0,
        h->cfg, mood_pal, ep, pulse, h->dock.anim_time
    );

    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)sw, (float)sh);
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &bounds);
    if (!cr) return;

    /* Wild Rose mascot ink accent (respects Theme / Wild Rose / Chalk Ink cleanly!) */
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

    double mascot_cy = interactive ? (anchor_cy + dir * 64.0) : anchor_cy;
    double mascot_r  = (interactive ? 22.0 : 27.0) * (0.76 + 0.24 * ep);

    /* Subtle dark halo + living 144 Hz Wild Rose Mascot */
    vox_dock_paint_soft_mist(h->dock_r, cr, cx, mascot_cy, 120.0, 44.0, 0.42 * ep);
    vox_render_mascot_rose(cr, cx, mascot_cy, mascot_r, &h->mascot_pose, acc_ptr, use_accent);

    /* Pillar 1: Liquid Cross-Dissolve Step Stream (incoming sharpens, outgoing lifts & blurs!) */
    double xt = CLAMP(h->text_xfade.value, 0.0, 1.0);
    bool xmoving = fabs(h->text_xfade.velocity) > 0.015 || fabs(1.0 - xt) > 0.004;

    int n_main = h->cur_n_lines > 0 ? h->cur_n_lines : 1;
    const double line_h = 22.0;
    double extra_h = (double)(n_main - 1) * line_h;
    double base_y = mascot_cy + dir * 50.0;
    double top_line_y = above ? (base_y - extra_h) : base_y;
    double p1_y = base_y + dir * (28.0 + extra_h);

    /* Clamped atmospheric readability mist behind floating text (ZERO boxes or borders!) */
    double mist_cy = top_line_y + extra_h * 0.5 + dir * 10.0;
    double mist_ry = (n_main > 1) ? (74.0 + extra_h * 0.62) : 64.0;
    double max_ry_top = mist_cy - 6.0;
    double max_ry_bot = (double)sh - mist_cy - 6.0;
    if (mist_ry > max_ry_top) mist_ry = fmax(24.0, max_ry_top);
    if (mist_ry > max_ry_bot) mist_ry = fmax(24.0, max_ry_bot);

    vox_dock_paint_soft_mist(
        h->dock_r, cr, cx, mist_cy,
        (n_main > 1) ? 490.0 : 350.0,
        mist_ry,
        0.58 * ep
    );

    /* A) Outgoing primary lines smoothly lifting & dissolving into optical blur */
    if (xmoving && h->out_n_lines > 0 && xt < 0.96) {
        double out_a = pow(1.0 - xt, 1.35) * 0.68 * ep;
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

    /* B) Incoming primary lines (or calm breathing status whisper while actively working) */
    bool calm_working = (h->ui_mode == AGENT_UI_FOLLOW &&
                         (h->snap.state == ROSIE_AGENT_RUNNING || h->snap.state == ROSIE_AGENT_WATCHING) &&
                         !h->snap.prompt_text[0] && h->cur_n_lines == 1);
    double in_a     = pow(xt, 0.80) * 0.98 * ep;
    double in_blur  = CLAMP((1.0 - xt) * 0.44, 0.0, 1.0);
    double in_shift = -dir * (12.0 * (1.0 - xt));

    if (calm_working) {
        double dot_pulse = 0.5 + 0.5 * sin(h->dock.anim_time * 3.8);
        vox_dock_draw_status_whisper(
            h->dock_r, cr, h->cur_lines[0], cx, top_line_y + in_shift,
            mood_pal[2], in_a, in_blur, dot_pulse
        );
    } else {
        double pr = 0.98, pg = 0.99, pb = 1.0;
        if (h->snap.state == ROSIE_AGENT_CONFIRMING) { pr = 1.00; pg = 0.88; pb = 0.54; }
        else if (h->snap.state == ROSIE_AGENT_DONE)  { pr = 0.68; pg = 0.96; pb = 0.78; }
        else if (h->snap.state == ROSIE_AGENT_FAILED){ pr = 1.00; pg = 0.58; pb = 0.62; }

        double in_scale = 0.95 + 0.05 * xt;
        int main_pt     = (n_main > 1) ? 12 : 13;
        for (int li = 0; li < h->cur_n_lines; li++) {
            vox_dock_draw_text_dof(
                h->dock_r, cr, h->cur_lines[li], cx, top_line_y + (double)li * line_h + in_shift, 0,
                main_pt, PANGO_WEIGHT_SEMIBOLD, in_scale, in_blur,
                pr, pg, pb, in_a, true, xmoving
            );
        }
    }

    /* C) Gently blurred whisper hint OR at most ONE clean receding milestone (zero atomic spam!) */
    if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, "Or say Hey Rosie anytime", cx, p1_y, 0,
            10, PANGO_WEIGHT_NORMAL, 0.96, 0.28, 0.86, 0.89, 0.94, 0.56 * ep, true, false
        );
    } else if (h->snap.state == ROSIE_AGENT_CONFIRMING) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, "Say approve or deny", cx, p1_y, 0,
            10, PANGO_WEIGHT_MEDIUM, 0.96, 0.16, mood_pal[2].r, mood_pal[2].g, mood_pal[2].b, 0.78 * ep, true, false
        );
    } else if (h->snap.state == ROSIE_AGENT_ASKING) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, "Speak or type your reply", cx, p1_y, 0,
            10, PANGO_WEIGHT_MEDIUM, 0.96, 0.16, mood_pal[2].r, mood_pal[2].g, mood_pal[2].b, 0.78 * ep, true, false
        );
    } else if (h->snap.trail_count > 0u && h->snap.state != ROSIE_AGENT_DONE &&
               p1_y > 24.0 && p1_y < (double)sh - 24.0) {
        /* Find most recent user-meaningful step (skip internal Guard/Contract/Start plumbing!) */
        for (int idx = (int)h->snap.trail_count - 1; idx >= 0; idx--) {
            const RosieAgentTrailItem *ti = &h->snap.trail[idx];
            if (g_ascii_strcasecmp(ti->channel, "Guard") == 0 ||
                g_ascii_strcasecmp(ti->channel, "Contract") == 0 ||
                g_ascii_strcasecmp(ti->channel, "Start") == 0) {
                continue;
            }
            char t1_clean[80] = "";
            rosie_chat_summarize_activity(ti->summary, true, t1_clean, sizeof(t1_clean));
            if (t1_clean[0] && g_ascii_strncasecmp(t1_clean, h->cur_text, 16) != 0) {
                vox_dock_draw_text_dof(
                    h->dock_r, cr, t1_clean, cx, p1_y, 0,
                    10, PANGO_WEIGHT_NORMAL, 0.94, 0.36,
                    0.88, 0.90, 0.95, 0.46 * ep, true, xmoving
                );
                break;
            }
        }
    }

    cairo_destroy(cr);
}

static void agent_glow_canvas_class_init(AgentGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = agent_glow_canvas_snapshot;
}
static void agent_glow_canvas_init(AgentGlowCanvas *self) { (void)self; }

/* ---------- Interactive Control Rail (ONLY visible in CONFIRM / HUB modes!) ---------- */

static void on_draw_pill(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer userdata) {
    (void)area;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h || width <= 0 || height <= 0) return;

    const char *labels[4];
    int n = hud_rail_items(h, labels);
    if (n <= 0) return;

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    VoxRgb cols[3];
    hud_resolve_mood_palette(h, cols);
    vox_dock_draw_rail(h->dock_r, cr, width, height, &h->dock, labels, n, cols, ep, 1.0, &h->last_layout);
}

/* ---------- 144 Hz Frame Tick & Living Playful Soul v2 Choreography ---------- */

static gboolean on_agent_tick(GtkWidget *w, GdkFrameClock *clock, gpointer userdata) {
    (void)w; (void)clock;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double dt = (double)(now - h->last_tick_us) / 1000000.0;
    h->last_tick_us = now;
    if (dt <= 0.0 || dt > 0.05) dt = 1.0 / 60.0;

    bool speaking = (h->tts && rosie_tts_is_speaking(h->tts));
    /* Hold completion answer visibly while Rosie is speaking aloud, then add 2.6s reading tail! */
    if (speaking && h->snap.state == ROSIE_AGENT_DONE) {
        h->auto_hide_us = now + 2600000LL;
    }
    if (h->was_speaking && !speaking && h->snap.state == ROSIE_AGENT_DONE) {
        rosie_mascot_jiggle_kick(&h->mascot, 0.55); /* gentle proud bloom into checkmark! */
    }
    h->was_speaking = speaking;

    if (h->auto_hide_us > 0 && now >= h->auto_hide_us && h->ui_mode == AGENT_UI_FOLLOW) {
        h->auto_hide_us = 0;
        hud_hide(h);
    }

    double tw = hud_target_pill_width(h);
    bool closed_settled = rosie_dock_step(&h->dock, dt, tw);
    rosie_spring_step(&h->text_xfade, 1.0, dt);

    /* Smooth mood glow springs (Voice-Edit Gold on ASK/CONFIRM, Sage Mint on DONE) */
    double target_gold = (h->snap.state == ROSIE_AGENT_ASKING || h->snap.state == ROSIE_AGENT_CONFIRMING) ? 1.0 : 0.0;
    double target_sage = (h->snap.state == ROSIE_AGENT_DONE && !speaking) ? 1.0 : 0.0;
    rosie_spring_step(&h->mood_gold, target_gold, dt);
    rosie_spring_step(&h->mood_sage, target_sage, dt);

    /* Pillar 3: Living Playful Soul v2 Choreography synced to phase + live TTS speech! */
    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = (h->cfg && h->cfg->debug_mascot_hud == VOX_MASCOT_HUD_CALM)
        ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;
    double t = h->dock.anim_time;

    if (speaking) {
        /* Live speech cadence: all 5 Wild Rose petals dance organically while Rosie speaks! */
        minp.state = ROSIE_MASCOT_LISTENING;
        double syl = 0.5 + 0.5 * sin(t * 14.5) * cos(t * 5.2);
        minp.voice_level      = 0.34 + 0.32 * syl;
        minp.voice_peak       = 0.42 + 0.38 * syl;
        minp.voice_brightness = 0.50 + 0.25 * sin(t * 3.7);
        for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
            double wave = 0.5 + 0.5 * sin(t * 11.0 + (double)b * 1.25);
            minp.band_energy[b] = 0.22 + 0.52 * wave * (0.65 + 0.35 * syl);
        }
    } else if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        minp.state = ROSIE_MASCOT_LISTENING;
        minp.voice_level = 0.16 + 0.08 * (0.5 + 0.5 * sin(t * 2.6));
    } else if (h->snap.state == ROSIE_AGENT_ASKING || h->snap.state == ROSIE_AGENT_CONFIRMING) {
        minp.state = ROSIE_MASCOT_EDITING;
        minp.voice_level = 0.22 + 0.10 * (0.5 + 0.5 * sin(t * 3.2));
    } else if (h->snap.state == ROSIE_AGENT_PAUSED) {
        minp.state = ROSIE_MASCOT_PAUSED;
    } else if (h->snap.state == ROSIE_AGENT_DONE) {
        minp.state = ROSIE_MASCOT_SENT;
    } else if (h->snap.state == ROSIE_AGENT_FAILED) {
        minp.state = ROSIE_MASCOT_ALERT;
    } else if (h->snap.state == ROSIE_AGENT_STOPPED) {
        minp.state = ROSIE_MASCOT_CANCELLED;
    } else if (h->snap.state == ROSIE_AGENT_WATCHING || h->snap.phase == ROSIE_APHASE_WATCHING) {
        /* Patient, peaceful idle breathing + occasional natural aperture blink while watching! */
        minp.state = ROSIE_MASCOT_IDLE;
        h->watch_blink_t += dt;
        if (h->watch_blink_t >= 3.4) {
            h->watch_blink_t = 0.0;
            rosie_mascot_trigger_blink(&h->mascot, false);
        }
    } else if (h->snap.phase == ROSIE_APHASE_LOOKING) {
        /* Attentive forward peek while scanning the screen / reading pixels */
        minp.state = ROSIE_MASCOT_LISTENING;
        minp.voice_level = 0.24 + 0.08 * (0.5 + 0.5 * sin(t * 4.4));
        for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
            minp.band_energy[b] = 0.20 + 0.18 * (0.5 + 0.5 * sin(t * 4.0 + (double)b * 0.9));
        }
    } else {
        /* Planning / Thinking / Acting: lively architectural bloom */
        minp.state = ROSIE_MASCOT_POLISHING;
    }
    rosie_mascot_step(&h->mascot, &minp, dt, &h->mascot_pose);

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(h->win, h->capture_veiled ? 0.0 : ep);
    vox_dock_apply_edge_margin(h->wrapper, h->cfg, ep, &h->last_edge_margin);

    if (mode_is_interactive(h->ui_mode)) {
        int cur_w = (int)(h->dock.pill_w_spring.value + 0.5);
        if (cur_w < 240) cur_w = 240;
        if (cur_w != h->last_pill_w) {
            h->last_pill_w = cur_w;
            gtk_widget_set_size_request(h->pill_box, cur_w, VOX_DOCK_PILL_H);
            gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->pill_area), cur_w);
        }
        gtk_widget_queue_draw(h->pill_area);
    }
    gtk_widget_queue_draw(h->bg_area);

    if (closed_settled) {
        h->visible = false;
        h->dock.closing = false;
        h->cur_text[0] = '\0';
        h->cur_n_lines = 0;
        h->out_n_lines = 0;
        gtk_widget_set_visible(h->win, FALSE);
        hud_stop_ticking(h);
        return G_SOURCE_REMOVE;
    }
    return G_SOURCE_CONTINUE;
}

/* ---------- Keyboard & Pointer Input ---------- */

static gboolean on_agent_key(GtkEventControllerKey *ctrl, guint keyval,
                             guint keycode, GdkModifierType mods, gpointer userdata) {
    (void)ctrl; (void)keycode; (void)mods;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h) return FALSE;

    if (keyval == GDK_KEY_Escape) {
        if (h->ui_mode == AGENT_UI_CONFIRM) {
            hud_activate_rail_item(h, 2); /* Stop cleanly on Esc */
            return TRUE;
        }
        if (h->ui_mode == AGENT_UI_HUB ||
            (h->ui_mode == AGENT_UI_INPUT && !h->input_is_launch && state_is_active(h->snap.state))) {
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            rosie_linux_agent_stop(h->agent);
            hud_hide(h);
            return TRUE;
        }
        hud_hide(h);
        return TRUE;
    }

    if (h->ui_mode == AGENT_UI_INPUT) return FALSE;

    const char *labels[4];
    int n = hud_rail_items(h, labels);
    if (n > 0) {
        if (keyval == GDK_KEY_Left || keyval == GDK_KEY_h) {
            int next = (h->dock.selected_idx > 0) ? (h->dock.selected_idx - 1) : (n - 1);
            rosie_dock_set_items(&h->dock, n, next);
            h->dock.pill_kick.velocity += 20.0;
            return TRUE;
        }
        if (keyval == GDK_KEY_Right || keyval == GDK_KEY_l) {
            int next = (h->dock.selected_idx + 1 < n) ? (h->dock.selected_idx + 1) : 0;
            rosie_dock_set_items(&h->dock, n, next);
            h->dock.pill_kick.velocity += 20.0;
            return TRUE;
        }
        if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter || keyval == GDK_KEY_space) {
            hud_activate_rail_item(h, h->dock.selected_idx);
            return TRUE;
        }
    }
    return FALSE;
}

static void on_pill_click(GtkGestureClick *g, int n_press, double x, double y, gpointer userdata) {
    (void)g; (void)n_press; (void)y;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h) return;
    const char *labels[4];
    int n = hud_rail_items(h, labels);
    int hit = rosie_dock_hit_test(&h->last_layout, n, x);
    if (hit >= 0) {
        rosie_dock_set_items(&h->dock, n, hit);
        hud_activate_rail_item(h, hit);
    }
}

static void on_pill_motion(GtkEventControllerMotion *m, double x, double y, gpointer userdata) {
    (void)m; (void)y;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h) return;
    const char *labels[4];
    int n = hud_rail_items(h, labels);
    int hit = rosie_dock_hit_test(&h->last_layout, n, x);
    if (hit >= 0 && hit != h->dock.selected_idx) {
        rosie_dock_set_items(&h->dock, n, hit);
    }
}

static void on_input_activate(GtkEntry *entry, gpointer userdata) {
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h || !h->agent) return;
    const char *txt = gtk_editable_get_text(GTK_EDITABLE(entry));
    if (!txt || !*txt) return;

    if (h->input_is_launch) {
        hud_play_sfx(h, ROSIE_SFX_START);
        h->ui_mode = AGENT_UI_FOLLOW;
        hud_sync_input_mode(h);
        rosie_linux_agent_start(h->agent, txt);
    } else {
        hud_play_sfx(h, ROSIE_SFX_START);
        h->ui_mode = AGENT_UI_FOLLOW;
        hud_sync_input_mode(h);
        rosie_linux_agent_reply(h->agent, txt);
    }
}

/* ---------- Public API ---------- */

VoxAgentHud *vox_agent_hud_new(GtkApplication  *app,
                               RosieLinuxAgent *agent,
                               const VoxConfig *cfg,
                               const VoxTheme  *theme) {
    VoxAgentHud *h = g_new0(VoxAgentHud, 1);
    h->app = app;
    h->agent = agent;
    h->cfg = cfg;
    if (theme) h->theme = *theme;
    h->dock_r = vox_dock_renderer_new();
    rosie_dock_init(&h->dock, 340.0, 0, 0);
    rosie_mascot_init(&h->mascot, 0);
    rosie_spring_init(&h->text_xfade, 1.0, 210.0, 28.5);
    rosie_spring_init(&h->mood_gold,  0.0, 120.0, 22.0);
    rosie_spring_init(&h->mood_sage,  0.0, 120.0, 22.0);

    h->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->win), FALSE);
    gtk_widget_add_css_class(h->win, "agent-win");

    gtk_layer_init_for_window(GTK_WINDOW(h->win));
    gtk_layer_set_layer(GTK_WINDOW(h->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(h->win), "rosie-hud");
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);

    h->overlay = gtk_overlay_new();
    AgentGlowCanvas *canvas = g_object_new(agent_glow_canvas_get_type(), NULL);
    canvas->hud = h;
    h->bg_area = GTK_WIDGET(canvas);
    gtk_widget_set_size_request(h->bg_area, VOX_DOCK_SURF_W, AGENT_SURF_H);
    gtk_overlay_set_child(GTK_OVERLAY(h->overlay), h->bg_area);

    h->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_widget_set_halign(h->wrapper, GTK_ALIGN_CENTER);

    h->pill_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(h->pill_box, "agent-pill");
    gtk_widget_set_size_request(h->pill_box, 340, VOX_DOCK_PILL_H);
    gtk_widget_set_visible(h->pill_box, FALSE);

    h->pill_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->pill_area), 340);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->pill_area), VOX_DOCK_PILL_H);
    gtk_widget_set_hexpand(h->pill_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->pill_area), on_draw_pill, h, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(on_pill_click), h);
    gtk_widget_add_controller(h->pill_area, GTK_EVENT_CONTROLLER(click));

    GtkEventController *mot = gtk_event_controller_motion_new();
    g_signal_connect(mot, "motion", G_CALLBACK(on_pill_motion), h);
    gtk_widget_add_controller(h->pill_area, mot);

    h->input_entry = gtk_entry_new();
    gtk_widget_add_css_class(h->input_entry, "agent-input");
    gtk_widget_set_hexpand(h->input_entry, TRUE);
    gtk_widget_set_valign(h->input_entry, GTK_ALIGN_CENTER);
    gtk_widget_set_visible(h->input_entry, FALSE);
    g_signal_connect(h->input_entry, "activate", G_CALLBACK(on_input_activate), h);

    gtk_box_append(GTK_BOX(h->pill_box), h->pill_area);
    gtk_box_append(GTK_BOX(h->pill_box), h->input_entry);
    gtk_box_append(GTK_BOX(h->wrapper), h->pill_box);
    gtk_overlay_add_overlay(GTK_OVERLAY(h->overlay), h->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(h->overlay), h->wrapper, FALSE);

    GtkEventController *key = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key, GTK_PHASE_CAPTURE);
    g_signal_connect(key, "key-pressed", G_CALLBACK(on_agent_key), h);
    gtk_widget_add_controller(h->win, key);

    /* Dedicated weightless 120x120 click-through ripple window (0% idle CPU!) */
    h->ripple_win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->ripple_win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->ripple_win), FALSE);
    gtk_widget_add_css_class(h->ripple_win, "agent-win");
    gtk_window_set_default_size(GTK_WINDOW(h->ripple_win), RIPPLE_SIZE_PX, RIPPLE_SIZE_PX);

    gtk_layer_init_for_window(GTK_WINDOW(h->ripple_win));
    gtk_layer_set_layer(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(h->ripple_win), "rosie-ripple");
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(h->ripple_win), -1);
    gtk_layer_set_anchor(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_EDGE_TOP,  TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(h->ripple_win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);

    h->ripple_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->ripple_area), RIPPLE_SIZE_PX);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(h->ripple_area), RIPPLE_SIZE_PX);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->ripple_area), on_draw_ripple, h, NULL);
    gtk_window_set_child(GTK_WINDOW(h->ripple_win), h->ripple_area);
    gtk_widget_set_visible(h->ripple_win, FALSE);

    /* Dedicated native click-through visual guide overlay (0% idle CPU!) */
    rosie_guide_init(&h->guide_state);
    h->guide_win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(h->guide_win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(h->guide_win), FALSE);
    gtk_widget_add_css_class(h->guide_win, "agent-win");
    gtk_layer_init_for_window(GTK_WINDOW(h->guide_win));
    gtk_layer_set_layer(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_namespace(GTK_WINDOW(h->guide_win), "rosie-guide");
    gtk_layer_set_keyboard_mode(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(h->guide_win), -1);
    gtk_layer_set_anchor(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_EDGE_TOP,  TRUE);
    gtk_layer_set_anchor(GTK_WINDOW(h->guide_win), GTK_LAYER_SHELL_EDGE_LEFT, TRUE);
    h->guide_area = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(h->guide_area), on_draw_guide, h, NULL);
    gtk_window_set_child(GTK_WINDOW(h->guide_win), h->guide_area);
    gtk_widget_set_visible(h->guide_win, FALSE);

    h->css_provider = gtk_css_provider_new();
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(h->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION + 2
    );

    vox_agent_hud_update_theme(h, cfg, theme);
    gtk_window_set_child(GTK_WINDOW(h->win), h->overlay);
    gtk_widget_set_opacity(h->win, 0.0);
    gtk_widget_set_visible(h->win, FALSE);
    return h;
}

void vox_agent_hud_set_tts(VoxAgentHud *hud, RosieTts *tts) {
    if (hud) hud->tts = tts;
}

void vox_agent_hud_free(VoxAgentHud *hud) {
    if (!hud) return;
    hud_stop_ticking(hud);
    if (hud->ripple_tick_id && hud->ripple_win) {
        gtk_widget_remove_tick_callback(hud->ripple_win, hud->ripple_tick_id);
        hud->ripple_tick_id = 0;
    }
    if (hud->ripple_win) gtk_window_destroy(GTK_WINDOW(hud->ripple_win));
    if (hud->guide_tick_id && hud->guide_win) {
        gtk_widget_remove_tick_callback(hud->guide_win, hud->guide_tick_id);
        hud->guide_tick_id = 0;
    }
    if (hud->guide_win) gtk_window_destroy(GTK_WINDOW(hud->guide_win));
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

void vox_agent_hud_update_theme(VoxAgentHud *hud, const VoxConfig *cfg, const VoxTheme *theme) {
    if (!hud) return;
    hud->cfg = cfg;
    if (theme) hud->theme = *theme;

    g_autofree char *pill_css = vox_dock_build_pill_css(&hud->theme, "agent-pill");
    g_autofree char *full_css = g_strdup_printf(
        "window.agent-win { background: transparent; }\n"
        "%s\n"
        "entry.agent-input { background: transparent; border: none; box-shadow: none; outline: none; "
        "  color: rgba(248, 249, 252, 0.96); font-size: 13pt; padding: 0 18px; caret-color: #f58094; }\n",
        pill_css ? pill_css : ""
    );
    gtk_css_provider_load_from_string(hud->css_provider, full_css);
    vox_dock_apply_position(GTK_WINDOW(hud->win), hud->overlay, hud->bg_area, hud->wrapper, cfg);
    gtk_widget_set_size_request(hud->bg_area, VOX_DOCK_SURF_W, AGENT_SURF_H);
    gtk_window_set_default_size(GTK_WINDOW(hud->win), VOX_DOCK_SURF_W, AGENT_SURF_H);
}

void vox_agent_hud_on_snapshot(VoxAgentHud *hud, const RosieAgentSnapshot *snap) {
    if (!hud || !snap) return;
    RosieAgentState prev = hud->prev_state;
    RosieAgentPhase prev_ph = hud->prev_phase;
    hud->snap = *snap;
    hud->prev_state = snap->state;
    hud->prev_phase = snap->phase;
    hud->auto_hide_us = 0;

    /* Pillar 5: Spawn weightless tactile click ripple on every real OS click! */
    if (snap->click_seq != hud->last_click_seq) {
        hud->last_click_seq = snap->click_seq;
        if (snap->last_click_x > 0 && snap->last_click_y > 0) {
            hud_trigger_click_ripple(hud, snap->last_click_x, snap->last_click_y);
        }
        rosie_mascot_jiggle_kick(&hud->mascot, 0.72);
    }

    /* Native Visual Coach Highlight: draw glowing click-through target ring on GUIDE! */
    if (snap->guide_seq != hud->last_guide_seq) {
        hud->last_guide_seq = snap->guide_seq;
        if (snap->guide_rect.w > 2 && snap->guide_rect.h > 2) {
            hud_trigger_guide_overlay(hud, snap->guide_rect, snap->guide_label, snap->guide_duration_ms);
            hud_play_sfx(hud, ROSIE_SFX_WAKE);
        }
    }

    /* Pillar 3: Expressive phase micro-reactions (blink when spotting target, hop on action!) */
    if (prev_ph == ROSIE_APHASE_LOOKING && snap->phase != ROSIE_APHASE_LOOKING) {
        rosie_mascot_trigger_blink(&hud->mascot, false);
    }
    if (snap->trail_count != hud->prev_trail_count) {
        hud->prev_trail_count = snap->trail_count;
        rosie_mascot_jiggle_kick(&hud->mascot, 0.48);
    }

    if (snap->state == ROSIE_AGENT_IDLE) {
        if (hud->visible && hud->ui_mode != AGENT_UI_INPUT) hud_hide(hud);
        return;
    }

    if (snap->state == ROSIE_AGENT_CONFIRMING) {
        if (prev != ROSIE_AGENT_CONFIRMING) hud_play_sfx(hud, ROSIE_SFX_PAUSE);
        hud->ui_mode = AGENT_UI_CONFIRM;
        hud_show(hud);
        return;
    }

    if (snap->state == ROSIE_AGENT_ASKING) {
        if (prev != ROSIE_AGENT_ASKING) hud_play_sfx(hud, ROSIE_SFX_WAKE);
        hud->ui_mode = AGENT_UI_INPUT;
        hud->input_is_launch = false;
        hud_show(hud);
        return;
    }

    if (snap->state == ROSIE_AGENT_PAUSED) {
        if (prev != ROSIE_AGENT_PAUSED) hud_play_sfx(hud, ROSIE_SFX_PAUSE);
        if (hud->ui_mode != AGENT_UI_INPUT) {
            hud->ui_mode = AGENT_UI_HUB;
        }
        hud_show(hud);
        return;
    }

    if (snap->state == ROSIE_AGENT_DONE || snap->state == ROSIE_AGENT_STOPPED || snap->state == ROSIE_AGENT_FAILED) {
        if (prev != snap->state) {
            hud_play_sfx(hud, snap->state == ROSIE_AGENT_DONE ? ROSIE_SFX_SENT : ROSIE_SFX_CANCEL);
            rosie_mascot_jiggle_kick(&hud->mascot, 0.78);
        }
        hud->ui_mode = AGENT_UI_FOLLOW;
        int64_t hold_us = (strlen(snap->status_line) > 70) ? 6800000LL : 4500000LL;
        hud->auto_hide_us = g_get_monotonic_time() + hold_us;
        hud_show(hud);
        return;
    }

    if (prev == ROSIE_AGENT_IDLE && snap->state == ROSIE_AGENT_RUNNING) {
        hud_play_sfx(hud, ROSIE_SFX_START);
        hud->prev_trail_count = 0;
        hud->watch_blink_t = 0.0;
        hud->cur_text[0] = '\0';
        hud->cur_n_lines = 0;
        hud->out_n_lines = 0;
    }
    if (hud->ui_mode != AGENT_UI_HUB && hud->ui_mode != AGENT_UI_INPUT) {
        hud->ui_mode = AGENT_UI_FOLLOW;
    }
    hud_show(hud);
}

void vox_agent_hud_toggle_hub(VoxAgentHud *hud) {
    if (!hud) return;
    if (hud->visible && (hud->ui_mode == AGENT_UI_HUB || hud->ui_mode == AGENT_UI_INPUT)) {
        if (state_is_active(hud->snap.state)) {
            hud->ui_mode = AGENT_UI_FOLLOW;
            hud_sync_input_mode(hud);
        } else {
            hud_hide(hud);
        }
        return;
    }

    if (state_is_active(hud->snap.state)) {
        hud->ui_mode = AGENT_UI_HUB;
        hud->input_is_launch = false;
    } else {
        hud->ui_mode = AGENT_UI_INPUT;
        hud->input_is_launch = true;
    }
    hud_show(hud);
}

bool vox_agent_hud_set_capture_veil(VoxAgentHud *hud, bool veiled) {
    if (!hud) return false;
    hud->capture_veiled = veiled;
    bool any_vis = false;
    if (hud->win && (hud->visible || gtk_widget_get_visible(hud->win))) {
        double vis_op = veiled ? 0.0 : CLAMP(hud->dock.enter_spring.value, 0.0, 1.0);
        gtk_widget_set_opacity(hud->win, vis_op);
        if (hud->bg_area) gtk_widget_queue_draw(hud->bg_area);
        any_vis = true;
    }
    if (hud->ripple_win && gtk_widget_get_visible(hud->ripple_win)) {
        gtk_widget_set_opacity(hud->ripple_win, veiled ? 0.0 : 1.0);
        any_vis = true;
    }
    if (hud->guide_win && gtk_widget_get_visible(hud->guide_win)) {
        gtk_widget_set_opacity(hud->guide_win, veiled ? 0.0 : 1.0);
        any_vis = true;
    }
    return any_vis;
}
