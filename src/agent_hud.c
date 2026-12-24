/* Unified Rosie Live Agent HUD — Pill-Less Wild Rose Mascot + Optical Blur Step Stream.
 *
 * Visual language (matches Rosie's main pill-less Wild Rose HUD & Quick Settings 1:1):
 *  - ZERO pill box during live execution (`AGENT_UI_FOLLOW`): the animated 144 Hz Wild Rose
 *    mascot floats freely over the subtle 3-color Vulkan ambient bezel glow and morphs
 *    continuously across every agent state (spinning bloom while working, gentle breathing
 *    while watching, attentive gold bloom when asking/confirming, pause bars, sage checkmark).
 *  - Clean, simple, human-readable steps floating above the mascot with soft optical
 *    depth-of-field blur (`vox_dock_draw_text_dof`) as completed steps recede upward —
 *    zero coded brackets, hashes, arrows, dots, or special symbols.
 *  - Minimal frosted interactive bar appears ONLY when user clicks/types (`CONFIRM`/`HUB`/`INPUT`).
 */
#include "agent_hud.h"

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

#define AGENT_PILL_INPUT_W  520.0

typedef enum {
    AGENT_UI_HIDDEN = 0,
    AGENT_UI_FOLLOW,   /* pill-less click-through Wild Rose mascot + blurred human step stream */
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
    const VoxConfig   *cfg;
    VoxTheme           theme;
    VoxDockRenderer   *dock_r;
    RosieDockState     dock;
    RosieDockLayout    last_layout;

    /* Living 144 Hz Wild Rose Mascot rig & step-glide spring */
    RosieMascotEngine  mascot;
    RosieMascotPose    mascot_pose;
    RosieSpring        step_slide;
    uint32_t           prev_trail_count;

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

    /* Skip common technical prefixes like "Starting: " or "Backstep: " cleanly */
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

        /* Skip multi-byte decorative symbols (middle dots, checkmarks, warning glyphs, arrows) */
        if (c >= 0xE2 && c <= 0xEF) {
            const char *next = g_utf8_find_next_char(p, NULL);
            p = next ? next : (p + 1);
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }
        if (c == 0xC2 && (unsigned char)p[1] == 0xB7) { /* UTF-8 '·' */
            p += 2;
            if (!prev_space && w + 1 < cap) { out[w++] = ' '; prev_space = true; }
            continue;
        }

        /* Replace coded punctuation with spaces; keep letters, digits, basic prose punctuation */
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

        /* Copy valid UTF-8 character verbatim (preserves Turkish/Unicode letters!) */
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

/* Word-wrap clean prose into 1..3 balanced centered lines (zero mid-word clipping!). */
static int wrap_human_lines(const char *text, char lines_out[3][76]) {
    for (int i = 0; i < 3; i++) lines_out[i][0] = '\0';
    if (!text || !*text) return 0;

    const size_t max_line = 62;
    const char *p = text;
    int n = 0;

    while (*p && n < 3) {
        while (*p == ' ') p++;
        if (!*p) break;

        size_t rem = strlen(p);
        if (rem <= max_line) {
            rosie_strlcpy(lines_out[n], p, 76);
            n++;
            break;
        }

        /* Find last space <= max_line so words never break mid-word */
        size_t cut = max_line;
        while (cut > 20 && p[cut] != ' ') cut--;
        if (p[cut] != ' ') cut = max_line;
        /* Ensure we don't split a multi-byte UTF-8 sequence */
        while (cut > 0 && ((unsigned char)p[cut] & 0xC0) == 0x80) cut--;

        if (n == 2) {
            /* Final line: trim cleanly if more text remains */
            size_t copy = cut < 71 ? cut : 71;
            memcpy(lines_out[n], p, copy);
            lines_out[n][copy] = '\0';
            while (copy > 0 && (lines_out[n][copy - 1] == ' ' || lines_out[n][copy - 1] == ',')) {
                lines_out[n][--copy] = '\0';
            }
            n++;
            break;
        }

        size_t copy = cut < 75 ? cut : 75;
        memcpy(lines_out[n], p, copy);
        lines_out[n][copy] = '\0';
        n++;
        p += cut;
    }
    return n;
}

static int hud_rail_items(const VoxAgentHud *h, const char *labels_out[4]) {
    if (h->ui_mode == AGENT_UI_CONFIRM) {
        labels_out[0] = "Approve";
        labels_out[1] = "Deny";
        labels_out[2] = "Stop";
        return 3;
    }
    if (h->ui_mode == AGENT_UI_HUB) {
        labels_out[0] = "Steer";
        labels_out[1] = (h->snap.state == ROSIE_AGENT_PAUSED) ? "Resume" : "Pause";
        labels_out[2] = "Stop";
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

    /* Pill-less by default during live agent execution: show pill_box ONLY when interactive! */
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
        if (idx == 0) {
            h->ui_mode = AGENT_UI_INPUT;
            h->input_is_launch = false;
            hud_show(h);
        } else if (idx == 1) {
            if (h->snap.state == ROSIE_AGENT_PAUSED) {
                hud_play_sfx(h, ROSIE_SFX_START);
                rosie_linux_agent_resume(h->agent);
            } else {
                hud_play_sfx(h, ROSIE_SFX_PAUSE);
                rosie_linux_agent_pause(h->agent);
            }
            h->ui_mode = AGENT_UI_FOLLOW;
            hud_sync_input_mode(h);
        } else if (idx == 2) {
            hud_play_sfx(h, ROSIE_SFX_CANCEL);
            rosie_linux_agent_stop(h->agent);
            h->ui_mode = AGENT_UI_FOLLOW;
            hud_sync_input_mode(h);
        }
    }
}

/* ---------- 144 Hz Vulkan GPU Glow + Pill-Less Wild Rose Mascot + Blurred Step Stream ---------- */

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
    bool above = vox_dock_places_above(h->cfg ? h->cfg->position : VOX_POS_BOTTOM_CENTER);
    double dir = above ? -1.0 : 1.0;
    double margin = h->cfg ? (double)h->cfg->edge_margin_px : 18.0;
    double slide = (1.0 - ep) * 20.0;

    double cx = (double)sw * 0.5;
    double anchor_cy = above ? ((double)sh - margin - 28.0 + slide)
                             : (margin + 28.0 - slide);
    double glow_w = interactive ? fmax(260.0, h->dock.pill_w_spring.value) : 220.0;

    double pulse = 0.22;
    if (h->snap.state == ROSIE_AGENT_RUNNING) {
        pulse = 0.34 + 0.16 * (0.5 + 0.5 * sin(h->dock.anim_time * 3.8));
    } else if (h->snap.state == ROSIE_AGENT_WATCHING) {
        pulse = 0.24 + 0.10 * (0.5 + 0.5 * sin(h->dock.anim_time * 2.1));
    } else if (h->snap.state == ROSIE_AGENT_CONFIRMING || h->snap.state == ROSIE_AGENT_ASKING) {
        pulse = 0.42 + 0.16 * (0.5 + 0.5 * sin(h->dock.anim_time * 4.4));
    }

    vox_dock_snapshot_glow(
        h->dock_r, snap, sw, sh, cx, anchor_cy, glow_w, 46.0,
        h->cfg, &h->theme, NULL, ep, pulse, h->dock.anim_time
    );

    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)sw, (float)sh);
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &bounds);
    if (!cr) return;

    VoxRgb cols[3];
    vox_render_resolve_palette(h->cfg, &h->theme, cols);

    /* Resolve Wild Rose mascot ink accent (matches main pill-less HUD in src/hud.c!) */
    VoxMascotColorMode cm = h->cfg ? h->cfg->debug_mascot_color : VOX_MASCOT_COLOR_THEME;
    bool use_accent = (cm != VOX_MASCOT_COLOR_INK);
    VoxRgb theme_acc = cols[0];
    double lum = 0.2126 * theme_acc.r + 0.7152 * theme_acc.g + 0.0722 * theme_acc.b;
    if (lum < 0.36) {
        double lift = (0.36 - lum) * 0.45;
        theme_acc.r = CLAMP(theme_acc.r + (1.0 - theme_acc.r) * lift, 0.0, 1.0);
        theme_acc.g = CLAMP(theme_acc.g + (1.0 - theme_acc.g) * lift, 0.0, 1.0);
        theme_acc.b = CLAMP(theme_acc.b + (1.0 - theme_acc.b) * lift, 0.0, 1.0);
    }
    const VoxRgb *acc_ptr = (cm == VOX_MASCOT_COLOR_THEME) ? &theme_acc : NULL;

    /* Position the living Wild Rose mascot:
     *  - Follow mode (pill-less): floats right at the bezel edge (`anchor_cy`)!
     *  - Interactive mode (Confirm / Hub / Input): floats gracefully above the compact control strip.
     */
    double mascot_cy = interactive ? (anchor_cy + dir * 64.0) : anchor_cy;
    double mascot_r  = (interactive ? 22.0 : 27.0) * (0.76 + 0.24 * ep);

    /* Subtle dark contrast halo + living Wild Rose Mascot */
    vox_dock_paint_soft_mist(h->dock_r, cr, cx, mascot_cy, 120.0, 44.0, 0.42 * ep);
    vox_render_mascot_rose(cr, cx, mascot_cy, mascot_r, &h->mascot_pose, acc_ptr, use_accent);

    /* Floating clean human steps with smooth upward optical depth-of-field blur! */
    double slide_t = CLAMP(h->step_slide.value, 0.0, 1.0);
    bool moving = fabs(h->step_slide.velocity) > 0.02 || fabs(1.0 - slide_t) > 0.004;
    double lift_px = (1.0 - slide_t) * 14.0;

    double cur_y  = mascot_cy + dir * (50.0 - lift_px * 0.5);
    double prev1_y = cur_y + dir * (28.0 + lift_px * 0.5);

    /* Soft atmospheric readability mist behind floating text (ZERO boxes or borders!) */
    vox_dock_paint_soft_mist(h->dock_r, cr, cx, cur_y + dir * 18.0, 360.0, 66.0, 0.58 * ep);

    if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        vox_dock_draw_text_dof(
            h->dock_r, cr, "What should Rosie do", cx, cur_y, 0,
            13, PANGO_WEIGHT_SEMIBOLD, 1.0, 0.0, 0.98, 0.99, 1.0, 0.96 * ep, true, false
        );
        vox_dock_draw_text_dof(
            h->dock_r, cr, "Or say Hey Rosie anytime", cx, prev1_y, 0,
            10, PANGO_WEIGHT_NORMAL, 0.96, 0.28, 0.86, 0.89, 0.94, 0.56 * ep, true, false
        );
    } else if (h->snap.goal[0]) {
        /* 1) Primary crisp human text wrapped cleanly up to 3 lines (ZERO symbols, ZERO clipping!) */
        char main_clean[220] = "";
        const char *raw_primary = h->snap.prompt_text[0] ? h->snap.prompt_text : h->snap.status_line;
        clean_human_text(raw_primary, main_clean, sizeof(main_clean), 200);
        if (!main_clean[0]) {
            if (h->snap.state == ROSIE_AGENT_DONE)          rosie_strlcpy(main_clean, "All done", sizeof(main_clean));
            else if (h->snap.state == ROSIE_AGENT_WATCHING) rosie_strlcpy(main_clean, "Waiting for updates", sizeof(main_clean));
            else if (h->snap.state == ROSIE_AGENT_PAUSED)   rosie_strlcpy(main_clean, "Paused", sizeof(main_clean));
            else if (h->snap.state == ROSIE_AGENT_STOPPED)  rosie_strlcpy(main_clean, "Stopped", sizeof(main_clean));
            else                                            rosie_strlcpy(main_clean, "Working", sizeof(main_clean));
        }

        char main_lines[3][76];
        int n_main = wrap_human_lines(main_clean, main_lines);
        if (n_main < 1) {
            rosie_strlcpy(main_lines[0], "Working", sizeof(main_lines[0]));
            n_main = 1;
        }

        const double line_h = 21.0;
        double extra_h = (double)(n_main - 1) * line_h;
        double top_line_y = above ? (cur_y - extra_h) : cur_y;
        double p1_y = cur_y + dir * (28.0 + extra_h + lift_px * 0.5);
        double p2_y = p1_y + dir * 24.0;

        /* Expand soft readability mist smoothly for 2-3 line replies */
        if (n_main > 1) {
            vox_dock_paint_soft_mist(h->dock_r, cr, cx, top_line_y + extra_h * 0.5,
                                     410.0, 56.0 + extra_h * 0.65, 0.44 * ep);
        }

        double pr = 0.98, pg = 0.99, pb = 1.0;
        if (h->snap.state == ROSIE_AGENT_CONFIRMING) { pr = 1.0; pg = 0.88; pb = 0.54; }
        else if (h->snap.state == ROSIE_AGENT_DONE)  { pr = 0.66; pg = 0.95; pb = 0.76; }
        else if (h->snap.state == ROSIE_AGENT_FAILED){ pr = 1.0; pg = 0.58; pb = 0.62; }

        int main_pt = (n_main > 1) ? 12 : 13;
        for (int li = 0; li < n_main; li++) {
            double ly = top_line_y + (double)li * line_h;
            vox_dock_draw_text_dof(
                h->dock_r, cr, main_lines[li], cx, ly, 0,
                main_pt, PANGO_WEIGHT_SEMIBOLD, 0.96 + 0.04 * slide_t, 0.0,
                pr, pg, pb, 0.98 * ep, true, moving
            );
        }

        /* 2) Gently blurred previous steps receding upward into optical depth-of-field! */
        if (h->snap.state == ROSIE_AGENT_CONFIRMING) {
            vox_dock_draw_text_dof(
                h->dock_r, cr, "Say approve or deny", cx, p1_y, 0,
                10, PANGO_WEIGHT_MEDIUM, 0.96, 0.18, cols[2].r, cols[2].g, cols[2].b, 0.74 * ep, true, false
            );
        } else if (h->snap.state == ROSIE_AGENT_ASKING) {
            vox_dock_draw_text_dof(
                h->dock_r, cr, "Speak or type your reply", cx, p1_y, 0,
                10, PANGO_WEIGHT_MEDIUM, 0.96, 0.18, cols[2].r, cols[2].g, cols[2].b, 0.74 * ep, true, false
            );
        } else if (h->snap.trail_count > 0u) {
            uint32_t last = h->snap.trail_count - 1u;
            char t1_clean[96] = "";
            clean_human_text(h->snap.trail[last].summary, t1_clean, sizeof(t1_clean), 64);

            /* Skip repeating identical text if the main line already says it */
            int drawn = 0;
            if (t1_clean[0] && g_ascii_strncasecmp(t1_clean, main_clean, 24) != 0) {
                vox_dock_draw_text_dof(
                    h->dock_r, cr, t1_clean, cx, p1_y, 0,
                    10, PANGO_WEIGHT_MEDIUM, 0.94, 0.36,
                    0.90, 0.92, 0.96, 0.54 * ep, true, moving
                );
                drawn = 1;
            }
            if (h->snap.trail_count > 1u && n_main <= 2) {
                char t2_clean[96] = "";
                clean_human_text(h->snap.trail[last - 1u].summary, t2_clean, sizeof(t2_clean), 64);
                if (t2_clean[0] && g_ascii_strncasecmp(t2_clean, t1_clean, 24) != 0 &&
                    g_ascii_strncasecmp(t2_clean, main_clean, 24) != 0) {
                    double y2 = drawn ? p2_y : p1_y;
                    double b2 = drawn ? 0.78 : 0.36;
                    double a2 = drawn ? 0.26 : 0.52;
                    double s2 = drawn ? 0.88 : 0.94;
                    vox_dock_draw_text_dof(
                        h->dock_r, cr, t2_clean, cx, y2, 0,
                        10, PANGO_WEIGHT_NORMAL, s2, b2,
                        0.86, 0.89, 0.94, a2 * ep, true, moving
                    );
                }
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
    vox_render_resolve_palette(h->cfg, &h->theme, cols);
    vox_dock_draw_rail(h->dock_r, cr, width, height, &h->dock, labels, n, cols, ep, 1.0, &h->last_layout);
}

/* ---------- 144 Hz Frame Tick ---------- */

static gboolean on_agent_tick(GtkWidget *w, GdkFrameClock *clock, gpointer userdata) {
    (void)w; (void)clock;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h) return G_SOURCE_REMOVE;

    int64_t now = g_get_monotonic_time();
    double dt = (double)(now - h->last_tick_us) / 1000000.0;
    h->last_tick_us = now;
    if (dt <= 0.0 || dt > 0.05) dt = 1.0 / 60.0;

    if (h->auto_hide_us > 0 && now >= h->auto_hide_us && h->ui_mode == AGENT_UI_FOLLOW) {
        h->auto_hide_us = 0;
        hud_hide(h);
    }

    double tw = hud_target_pill_width(h);
    bool closed_settled = rosie_dock_step(&h->dock, dt, tw);
    rosie_spring_step(&h->step_slide, 1.0, dt);

    /* Step the living Playful Soul v2 Wild Rose mascot rig at 144 Hz! */
    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = (h->cfg && h->cfg->debug_mascot_hud == VOX_MASCOT_HUD_CALM)
        ? ROSIE_PERSONALITY_CALM : ROSIE_PERSONALITY_PLAYFUL;
    double t = h->dock.anim_time;
    if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        minp.state = ROSIE_MASCOT_LISTENING;
        minp.voice_level = 0.16 + 0.08 * (0.5 + 0.5 * sin(t * 2.6));
    } else if (h->snap.state == ROSIE_AGENT_RUNNING) {
        minp.state = ROSIE_MASCOT_POLISHING;
    } else if (h->snap.state == ROSIE_AGENT_WATCHING) {
        minp.state = ROSIE_MASCOT_LISTENING;
        minp.voice_level = 0.12 + 0.06 * (0.5 + 0.5 * sin(t * 2.0));
        for (int b = 0; b < ROSIE_ROSE_PETALS; b++) {
            minp.band_energy[b] = 0.14 + 0.10 * (0.5 + 0.5 * sin(t * 2.2 + (double)b * 1.1));
        }
    } else if (h->snap.state == ROSIE_AGENT_ASKING || h->snap.state == ROSIE_AGENT_CONFIRMING) {
        minp.state = ROSIE_MASCOT_EDITING;
        minp.voice_level = 0.24 + 0.12 * (0.5 + 0.5 * sin(t * 3.4));
    } else if (h->snap.state == ROSIE_AGENT_PAUSED) {
        minp.state = ROSIE_MASCOT_PAUSED;
    } else if (h->snap.state == ROSIE_AGENT_DONE) {
        minp.state = ROSIE_MASCOT_SENT;
    } else if (h->snap.state == ROSIE_AGENT_FAILED) {
        minp.state = ROSIE_MASCOT_ALERT;
    } else if (h->snap.state == ROSIE_AGENT_STOPPED) {
        minp.state = ROSIE_MASCOT_CANCELLED;
    } else {
        minp.state = ROSIE_MASCOT_IDLE;
    }
    rosie_mascot_step(&h->mascot, &minp, dt, &h->mascot_pose);

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(h->win, ep);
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
            hud_activate_rail_item(h, 1); /* Esc denies Tier-2 confirm safely */
            return TRUE;
        }
        if (h->ui_mode == AGENT_UI_INPUT && h->snap.state == ROSIE_AGENT_ASKING) {
            rosie_linux_agent_stop(h->agent);
            return TRUE;
        }
        if (state_is_active(h->snap.state)) {
            h->ui_mode = AGENT_UI_FOLLOW;
            hud_sync_input_mode(h);
        } else {
            hud_hide(h);
        }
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
    rosie_spring_init(&h->step_slide, 1.0, 260.0, 32.0);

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
    gtk_widget_set_size_request(h->bg_area, VOX_DOCK_SURF_W, VOX_DOCK_SURF_H);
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

void vox_agent_hud_free(VoxAgentHud *hud) {
    if (!hud) return;
    hud_stop_ticking(hud);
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
}

void vox_agent_hud_on_snapshot(VoxAgentHud *hud, const RosieAgentSnapshot *snap) {
    if (!hud || !snap) return;
    RosieAgentState prev = hud->prev_state;
    hud->snap = *snap;
    hud->prev_state = snap->state;
    hud->auto_hide_us = 0;

    if (snap->trail_count != hud->prev_trail_count) {
        hud->prev_trail_count = snap->trail_count;
        rosie_spring_reset(&hud->step_slide, 0.0);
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

    if (snap->state == ROSIE_AGENT_DONE || snap->state == ROSIE_AGENT_STOPPED || snap->state == ROSIE_AGENT_FAILED) {
        if (prev != snap->state) {
            hud_play_sfx(hud, snap->state == ROSIE_AGENT_DONE ? ROSIE_SFX_SENT : ROSIE_SFX_CANCEL);
            rosie_mascot_jiggle_kick(&hud->mascot, 0.72);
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
        rosie_spring_reset(&hud->step_slide, 0.0);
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
