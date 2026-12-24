/* Unified Rosie Live Agent HUD Implementation (`src/agent_hud.c`). */
#include "agent_hud.h"

#include "core/rosie_base.h"
#include "core/rosie_dock.h"
#include "core/rosie_synth.h"
#include "render.h"
#include "ui_pill.h"

#include <cairo.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AGENT_PILL_FOLLOW_W 340.0
#define AGENT_PILL_INPUT_W  560.0

typedef enum {
    AGENT_UI_HIDDEN = 0,
    AGENT_UI_FOLLOW,   /* click-through live step tracker while RUNNING / WATCHING / DONE */
    AGENT_UI_CONFIRM,  /* Tier-2 Confirm Dock Rail: [Approve] [Deny] [Stop] */
    AGENT_UI_HUB,      /* Control Dock Rail: [Steer] [Pause/Resume] [Stop] */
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

    GtkWidget         *win;
    GtkWidget         *overlay;
    GtkWidget         *bg_area;
    GtkWidget         *wrapper;
    GtkWidget         *pill_box;
    GtkWidget         *pill_area;
    GtkWidget         *input_entry;
    GtkCssProvider    *css_provider;

    AgentUiMode        ui_mode;
    bool               input_is_launch; /* true when idle launcher; false when reply/steer */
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

static void hud_play_sfx(const VoxAgentHud *h, RosieSfxKind kind) {
    if (h && h->cfg && h->cfg->audio_sound_effects) {
        rosie_synth_play(kind, h->cfg->audio_sound_volume);
    }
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
        return vox_dock_measure_ideal_width(h->dock_r, labels, n, 380.0, 620.0);
    }
    return AGENT_PILL_FOLLOW_W;
}

static void hud_sync_input_mode(VoxAgentHud *h) {
    if (!h || !h->win) return;
    bool interactive = (h->ui_mode == AGENT_UI_CONFIRM ||
                        h->ui_mode == AGENT_UI_HUB ||
                        h->ui_mode == AGENT_UI_INPUT);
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

    bool text_mode = (h->ui_mode == AGENT_UI_INPUT);
    gtk_widget_set_visible(h->pill_area,   !text_mode);
    gtk_widget_set_visible(h->input_entry,  text_mode);
    if (text_mode) {
        gtk_editable_set_text(GTK_EDITABLE(h->input_entry), "");
        if (h->input_is_launch) {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Tell Rosie what to do on desktop...");
        } else if (h->snap.state == ROSIE_AGENT_ASKING) {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Reply (or speak via RCtrl+RAlt / Hey Rosie)...");
        } else {
            gtk_entry_set_placeholder_text(GTK_ENTRY(h->input_entry), "Steer live agent (e.g. pick the third one)...");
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

/* ---------- 144 Hz Vulkan GPU Glow + Floating Live Step Trail ---------- */

static void agent_glow_canvas_snapshot(GtkWidget *widget, GtkSnapshot *snap) {
    AgentGlowCanvas *self = (AgentGlowCanvas *)widget;
    VoxAgentHud *h = self->hud;
    if (!h || !h->visible) return;

    int sw = gtk_widget_get_width(widget);
    int sh = gtk_widget_get_height(widget);
    if (sw <= 1 || sh <= 1) return;

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    if (ep < 0.01) return;

    double pw = fmax(AGENT_PILL_FOLLOW_W, h->dock.pill_w_spring.value);
    double ph = VOX_DOCK_PILL_H;
    double pill_cx = (double)sw * 0.5;
    bool above = vox_dock_places_above(h->cfg ? h->cfg->position : VOX_POS_BOTTOM_CENTER);
    double margin = h->cfg ? (double)h->cfg->edge_margin_px : 18.0;
    double slide = (1.0 - ep) * 20.0;
    double pill_cy = above ? ((double)sh - margin - ph * 0.5 + slide)
                           : (margin + ph * 0.5 - slide);

    double pulse = 0.0;
    if (h->snap.state == ROSIE_AGENT_RUNNING || h->snap.state == ROSIE_AGENT_WATCHING) {
        pulse = 0.28 + 0.16 * (0.5 + 0.5 * sin(h->dock.anim_time * 3.8));
    } else if (h->snap.state == ROSIE_AGENT_CONFIRMING || h->snap.state == ROSIE_AGENT_ASKING) {
        pulse = 0.42 + 0.18 * (0.5 + 0.5 * sin(h->dock.anim_time * 5.2));
    } else {
        pulse = 0.18;
    }

    vox_dock_snapshot_glow(
        h->dock_r, snap, sw, sh, pill_cx, pill_cy, pw, ph,
        h->cfg, &h->theme, NULL, ep, pulse, h->dock.anim_time
    );

    /* Draw floating live mission banner & step trail in open space above/below the pill! */
    graphene_rect_t bounds = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)sw, (float)sh);
    cairo_t *cr = gtk_snapshot_append_cairo(snap, &bounds);
    if (!cr) return;

    double dir = above ? -1.0 : 1.0;
    double main_y = pill_cy + dir * 56.0;
    double sub_y  = pill_cy + dir * 88.0;
    double tr1_y  = pill_cy + dir * 116.0;
    double tr2_y  = pill_cy + dir * 138.0;

    VoxRgb cols[3];
    vox_render_resolve_palette(h->cfg, &h->theme, cols);

    /* Readability mist behind floating text (identical to Quick Settings!) */
    vox_dock_paint_soft_mist(h->dock_r, cr, pill_cx, (main_y + sub_y) * 0.5, 420.0, 74.0, 0.62 * ep);

    if (h->ui_mode == AGENT_UI_INPUT && h->input_is_launch) {
        vox_dock_draw_text_smooth(
            h->dock_r, cr, "Rosie Hybrid Agent", pill_cx, main_y, 0,
            13, PANGO_WEIGHT_SEMIBOLD, 1.0, cols[2].r, cols[2].g, cols[2].b, 0.96 * ep, true, false
        );
        vox_dock_draw_text_smooth(
            h->dock_r, cr, "Or say 'Hey Rosie, agent ...' anytime  ·  Esc to close", pill_cx, sub_y, 0,
            10, PANGO_WEIGHT_NORMAL, 1.0, 0.86, 0.88, 0.92, 0.72 * ep, true, false
        );
    } else if (h->snap.goal[0]) {
        /* Main live line: Question / Confirm prompt / Current Action */
        const char *primary = h->snap.prompt_text[0] ? h->snap.prompt_text : h->snap.status_line;
        double pr = 0.98, pg = 0.98, pb = 1.0;
        if (h->snap.state == ROSIE_AGENT_CONFIRMING) { pr = 1.0; pg = 0.86; pb = 0.48; }
        else if (h->snap.state == ROSIE_AGENT_DONE)  { pr = 0.58; pg = 0.96; pb = 0.72; }
        else if (h->snap.state == ROSIE_AGENT_FAILED){ pr = 1.0; pg = 0.52; pb = 0.56; }

        vox_dock_draw_text_smooth(
            h->dock_r, cr, primary, pill_cx, main_y, 0,
            13, PANGO_WEIGHT_SEMIBOLD, 1.0, pr, pg, pb, 0.98 * ep, true, false
        );

        /* Header badge line: Step + Active Channel + Active App + Hint */
        char sub[220];
        if (h->snap.state == ROSIE_AGENT_CONFIRMING) {
            snprintf(sub, sizeof(sub), "Tier-2 Safety Gate  ·  Enter to Approve  ·  Say 'approve' or 'deny'");
        } else if (h->snap.state == ROSIE_AGENT_ASKING) {
            snprintf(sub, sizeof(sub), "Rosie is waiting  ·  Type below or speak via RCtrl+RAlt / Hey Rosie");
        } else {
            snprintf(sub, sizeof(sub), "Step %u/%u  ·  %s  ·  %s",
                     h->snap.step, h->snap.max_steps,
                     h->snap.channel[0] ? h->snap.channel : "Agent",
                     h->snap.active_app[0] ? h->snap.active_app : "desktop");
        }
        vox_dock_draw_text_smooth(
            h->dock_r, cr, sub, pill_cx, sub_y, 0,
            10, PANGO_WEIGHT_MEDIUM, 1.0, cols[2].r, cols[2].g, cols[2].b, 0.84 * ep, true, false
        );

        /* Last 2 step trail lines so the user can effortlessly follow every move */
        if (h->snap.trail_count > 0u) {
            uint32_t last = h->snap.trail_count - 1u;
            const RosieAgentTrailItem *t1 = &h->snap.trail[last];
            char l1[192];
            snprintf(l1, sizeof(l1), "%s  #%u [%s] %.88s (%s)",
                     t1->ok ? "✓" : "⚠", t1->step_num, t1->channel, t1->summary, t1->outcome);
            vox_dock_draw_text_smooth(
                h->dock_r, cr, l1, pill_cx, tr1_y, 0,
                9, PANGO_WEIGHT_NORMAL, 1.0, 0.90, 0.92, 0.96, 0.64 * ep, true, false
            );
            if (h->snap.trail_count > 1u) {
                const RosieAgentTrailItem *t2 = &h->snap.trail[last - 1u];
                char l2[192];
                snprintf(l2, sizeof(l2), "%s  #%u [%s] %.88s (%s)",
                         t2->ok ? "✓" : "⚠", t2->step_num, t2->channel, t2->summary, t2->outcome);
                vox_dock_draw_text_smooth(
                    h->dock_r, cr, l2, pill_cx, tr2_y, 0,
                    9, PANGO_WEIGHT_NORMAL, 1.0, 0.85, 0.88, 0.93, 0.38 * ep, true, false
                );
            }
        }
    }

    cairo_destroy(cr);
}

static void agent_glow_canvas_class_init(AgentGlowCanvasClass *klass) {
    GTK_WIDGET_CLASS(klass)->snapshot = agent_glow_canvas_snapshot;
}
static void agent_glow_canvas_init(AgentGlowCanvas *self) { (void)self; }

/* ---------- Pill Surface Drawing (Exact `ui_pill.h` Dock Rail + Follow Strip) ---------- */

static void on_draw_pill(GtkDrawingArea *area, cairo_t *cr, int width, int height, gpointer userdata) {
    (void)area;
    VoxAgentHud *h = (VoxAgentHud *)userdata;
    if (!h || width <= 0 || height <= 0) return;

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    VoxRgb cols[3];
    vox_render_resolve_palette(h->cfg, &h->theme, cols);

    const char *labels[4];
    int n = hud_rail_items(h, labels);
    if (n > 0) {
        vox_dock_draw_rail(h->dock_r, cr, width, height, &h->dock, labels, n, cols, ep, 1.0, &h->last_layout);
        return;
    }

    /* Ambient Follow Strip inside the 46px smoked-obsidian pill */
    double cy = (double)height * 0.5;
    double pulse = 0.5 + 0.5 * sin(h->dock.anim_time * 4.2);

    /* Clipped bottom aura rising smoothly from bottom edge */
    vox_dock_paint_soft_aura(h->dock_r, cr, (double)width * 0.5, (double)height + 2.0,
                             (double)width * 0.42, 22.0, cols[0], (0.35 + 0.20 * pulse) * ep);

    /* Breathing Wild Rose status dot on left */
    double dx = 22.0;
    double dr = 4.5 + 1.2 * pulse;
    vox_dock_paint_soft_aura(h->dock_r, cr, dx, cy, 14.0, 14.0, cols[2], 0.55 * ep);
    cairo_set_source_rgba(cr, cols[2].r, cols[2].g, cols[2].b, 0.95 * ep);
    cairo_arc(cr, dx, cy, dr, 0.0, 2.0 * G_PI);
    cairo_fill(cr);

    char label[128];
    if (h->snap.state == ROSIE_AGENT_DONE) {
        snprintf(label, sizeof(label), "Rosie Agent  ·  Done (%u steps)", h->snap.step);
    } else if (h->snap.state == ROSIE_AGENT_STOPPED) {
        snprintf(label, sizeof(label), "Rosie Agent  ·  Stopped");
    } else if (h->snap.state == ROSIE_AGENT_PAUSED) {
        snprintf(label, sizeof(label), "Rosie Agent  ·  Paused (Step %u)", h->snap.step);
    } else if (h->snap.state == ROSIE_AGENT_WATCHING) {
        snprintf(label, sizeof(label), "Rosie Watching  ·  Step %u/%u", h->snap.step, h->snap.max_steps);
    } else {
        snprintf(label, sizeof(label), "Rosie Agent  ·  Step %u/%u  ·  %s",
                 h->snap.step, h->snap.max_steps,
                 h->snap.channel[0] ? h->snap.channel : "Working");
    }

    vox_dock_draw_text_smooth(
        h->dock_r, cr, label, (double)width * 0.5 + 8.0, cy, 0,
        11, PANGO_WEIGHT_SEMIBOLD, 1.0, 0.96, 0.97, 1.0, 0.95 * ep, true, false
    );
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

    double ep = CLAMP(h->dock.enter_spring.value, 0.0, 1.0);
    gtk_widget_set_opacity(h->win, ep);
    vox_dock_apply_edge_margin(h->wrapper, h->cfg, ep, &h->last_edge_margin);

    int cur_w = (int)(h->dock.pill_w_spring.value + 0.5);
    if (cur_w < 240) cur_w = 240;
    if (cur_w != h->last_pill_w) {
        h->last_pill_w = cur_w;
        gtk_widget_set_size_request(h->pill_box, cur_w, VOX_DOCK_PILL_H);
        gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->pill_area), cur_w);
    }

    gtk_widget_queue_draw(h->bg_area);
    gtk_widget_queue_draw(h->pill_area);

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

    if (h->ui_mode == AGENT_UI_INPUT) return FALSE; /* let GtkEntry handle typing */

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
    rosie_dock_init(&h->dock, AGENT_PILL_FOLLOW_W, 0, 0);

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
    gtk_widget_set_size_request(h->pill_box, (int)AGENT_PILL_FOLLOW_W, VOX_DOCK_PILL_H);

    h->pill_area = gtk_drawing_area_new();
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(h->pill_area), (int)AGENT_PILL_FOLLOW_W);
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
        }
        hud->ui_mode = AGENT_UI_FOLLOW;
        hud->auto_hide_us = g_get_monotonic_time() + 5500000LL; /* show result for 5.5s then fade */
        hud_show(hud);
        return;
    }

    /* RUNNING / WATCHING / PAUSED */
    if (prev == ROSIE_AGENT_IDLE && snap->state == ROSIE_AGENT_RUNNING) {
        hud_play_sfx(hud, ROSIE_SFX_START);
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
