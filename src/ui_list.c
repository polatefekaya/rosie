/* Reusable Floating Depth-of-Field List Component Implementation (`src/ui_list.c`).
 *
 * Refined Rosie open-air aesthetic:
 *   - ZERO uppercase headers, ZERO verbose instruction lines, ZERO boxy card frames
 *   - Up to 7 crisp, effortlessly readable rows visible at once (0% blur on center & inner neighbors!)
 *   - Soft optical edge blur ONLY at the far top/bottom scroll edges (`d > 2.0`)
 *   - Restrained feathered glow + gossamer horizontal highlight wash behind the focused row
 *     (never washes out text contrast!)
 *   - Always-visible pinned footer (`+ Open Folder`) separated by a whisper-thin feathered hairline
 */
#include "ui_list.h"

#include "core/rosie_base.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double clamp_d(double v, double lo, double hi) {
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

void rosie_blur_list_init(RosieBlurList *l) {
    if (!l) return;
    memset(l, 0, sizeof(*l));
    vox_spring_init(&l->scroll_spring, 0.0, 250.0, 32.0);
    vox_spring_init(&l->open_spring,   0.0, 240.0, 31.0);
    vox_spring_init(&l->footer_spring, 0.0, 230.0, 30.0);
}

void rosie_blur_list_clear(RosieBlurList *l) {
    if (!l) return;
    l->count = 0;
    l->title[0] = '\0';
    l->footer_label[0] = '\0';
    l->footer_hint[0] = '\0';
}

RosieBlurListItem *rosie_blur_list_add(RosieBlurList *l,
                                       const char *id,
                                       const char *title,
                                       const char *badge,
                                       const char *sub,
                                       const char *actions_hint,
                                       RosieBlurListStatus status,
                                       bool is_active) {
    if (!l || l->count >= ROSIE_BL_MAX_ITEMS) return NULL;
    RosieBlurListItem *it = &l->items[l->count++];
    memset(it, 0, sizeof(*it));
    if (id)           rosie_strlcpy(it->id, id, sizeof(it->id));
    if (title)        rosie_strlcpy(it->title, title, sizeof(it->title));
    if (badge)        rosie_strlcpy(it->badge, badge, sizeof(it->badge));
    if (sub)          rosie_strlcpy(it->sub, sub, sizeof(it->sub));
    if (actions_hint) rosie_strlcpy(it->actions_hint, actions_hint, sizeof(it->actions_hint));
    it->status    = status;
    it->is_active = is_active;
    return it;
}

void rosie_blur_list_set_chrome(RosieBlurList *l,
                                const char *title,
                                const char *footer_label,
                                const char *footer_hint) {
    if (!l) return;
    rosie_strlcpy(l->title, title ? title : "", sizeof(l->title));
    rosie_strlcpy(l->footer_label, footer_label ? footer_label : "", sizeof(l->footer_label));
    rosie_strlcpy(l->footer_hint, footer_hint ? footer_hint : "", sizeof(l->footer_hint));
}

static int total_slots(const RosieBlurList *l) {
    if (!l) return 0;
    return l->count + (l->footer_label[0] ? 1 : 0);
}

void rosie_blur_list_open(RosieBlurList *l, int initial_sel) {
    if (!l) return;
    int tot = total_slots(l);
    if (tot <= 0) {
        l->sel_idx = 0;
    } else {
        if (initial_sel < 0) initial_sel = 0;
        if (initial_sel >= tot) initial_sel = tot - 1;
        l->sel_idx = initial_sel;
    }
    double scroll_tgt = (l->count > 0)
        ? (double)((l->sel_idx < l->count) ? l->sel_idx : (l->count - 1))
        : 0.0;
    vox_spring_reset(&l->scroll_spring, scroll_tgt);
    vox_spring_reset(&l->footer_spring, (l->footer_label[0] && l->sel_idx == l->count) ? 1.0 : 0.0);
    l->active = true;
}

void rosie_blur_list_close(RosieBlurList *l) {
    if (!l) return;
    l->active = false;
}

void rosie_blur_list_step(RosieBlurList *l, int delta) {
    if (!l) return;
    int tot = total_slots(l);
    if (tot <= 0) return;
    l->sel_idx = (l->sel_idx + delta % tot + tot) % tot;
}

bool rosie_blur_list_on_footer(const RosieBlurList *l) {
    return l && l->footer_label[0] != '\0' && l->sel_idx == l->count;
}

bool rosie_blur_list_tick(RosieBlurList *l, double dt) {
    if (!l) return false;
    double open_tgt   = l->active ? 1.0 : 0.0;
    double footer_tgt = rosie_blur_list_on_footer(l) ? 1.0 : 0.0;
    double scroll_tgt = (l->count > 0)
        ? (double)((l->sel_idx < l->count) ? l->sel_idx : (l->count - 1))
        : 0.0;

    vox_spring_step(&l->open_spring,   open_tgt,   dt);
    vox_spring_step(&l->scroll_spring, scroll_tgt, dt);
    vox_spring_step(&l->footer_spring, footer_tgt, dt);

    if (!l->active && l->open_spring.value < 0.005) {
        vox_spring_reset(&l->open_spring, 0.0);
    }

    return fabs(l->open_spring.value - open_tgt) > 0.003 ||
           fabs(l->open_spring.velocity) > 0.01 ||
           fabs(l->scroll_spring.value - scroll_tgt) > 0.003 ||
           fabs(l->scroll_spring.velocity) > 0.01 ||
           fabs(l->footer_spring.value - footer_tgt) > 0.003;
}

static void draw_status_dot(cairo_t *cr, double x, double y, RosieBlurListStatus st,
                            VoxRgb ac, double focus_w, double alpha) {
    if (st == ROSIE_BL_NONE || alpha <= 0.01) return;
    double r = 2.8 + 0.4 * focus_w;
    if (st == ROSIE_BL_ACTIVE) {
        cairo_pattern_t *g = cairo_pattern_create_radial(x, y, 0.0, x, y, r * 3.0);
        cairo_pattern_add_color_stop_rgba(g, 0.0, ac.r, ac.g, ac.b, 0.44 * alpha);
        cairo_pattern_add_color_stop_rgba(g, 1.0, ac.r, ac.g, ac.b, 0.0);
        cairo_set_source(cr, g);
        cairo_arc(cr, x, y, r * 3.0, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
        cairo_pattern_destroy(g);

        cairo_arc(cr, x, y, r, 0.0, 2.0 * M_PI);
        cairo_set_source_rgba(cr, clamp_d(ac.r * 0.65 + 0.35, 0.0, 1.0),
                              clamp_d(ac.g * 0.65 + 0.35, 0.0, 1.0),
                              clamp_d(ac.b * 0.65 + 0.35, 0.0, 1.0), 0.98 * alpha);
        cairo_fill(cr);
    } else if (st == ROSIE_BL_READY) {
        cairo_arc(cr, x, y, r * 0.78, 0.0, 2.0 * M_PI);
        cairo_set_source_rgba(cr, 0.46, 0.88, 0.68, (0.48 + 0.34 * focus_w) * alpha);
        cairo_fill(cr);
    } else {
        cairo_arc(cr, x, y, r * 0.76, 0.0, 2.0 * M_PI);
        cairo_set_source_rgba(cr, 0.76, 0.80, 0.86, (0.30 + 0.22 * focus_w) * alpha);
        cairo_set_line_width(cr, 1.15);
        cairo_stroke(cr);
    }
}

/* Pure soft feathered Rosie glow behind the selected row (ZERO hard stripes, ZERO redundant bars!). */
static void draw_focus_wash(VoxDockRenderer *dock, cairo_t *cr, double cx, double y,
                            double half_w, double row_h, VoxRgb ac, double strength) {
    (void)cr;
    if (strength <= 0.01) return;
    /* Soft, calm two-layer feathered glow matching Rosie's horizontal wheel & dock aesthetic */
    vox_dock_paint_soft_aura(dock, cr, cx, y, half_w * 0.92, row_h * 0.66, ac, 0.36 * strength);
    vox_dock_paint_soft_aura(dock, cr, cx, y, half_w * 0.48, row_h * 0.42, ac, 0.22 * strength);
}

static void draw_feathered_divider(cairo_t *cr, double cx, double y, double half_w, double alpha) {
    if (alpha <= 0.01) return;
    cairo_pattern_t *pat = cairo_pattern_create_linear(cx - half_w, y, cx + half_w, y);
    cairo_pattern_add_color_stop_rgba(pat, 0.00, 1.0, 1.0, 1.0, 0.0);
    cairo_pattern_add_color_stop_rgba(pat, 0.20, 1.0, 1.0, 1.0, 0.12 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 0.50, 1.0, 1.0, 1.0, 0.18 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 0.80, 1.0, 1.0, 1.0, 0.12 * alpha);
    cairo_pattern_add_color_stop_rgba(pat, 1.00, 1.0, 1.0, 1.0, 0.0);
    cairo_set_source(cr, pat);
    cairo_set_line_width(cr, 1.0);
    cairo_move_to(cr, cx - half_w, y);
    cairo_line_to(cr, cx + half_w, y);
    cairo_stroke(cr);
    cairo_pattern_destroy(pat);
}

void rosie_blur_list_draw(RosieBlurList   *l,
                          VoxDockRenderer *dock,
                          cairo_t         *cr,
                          double           opt_cx,
                          double           pill_cy,
                          bool             above,
                          const VoxRgb     cols[3],
                          double           parent_alpha) {
    if (!l || !dock || !cr || parent_alpha <= 0.01) return;
    double op = clamp_d(l->open_spring.value, 0.0, 1.0);
    if (op <= 0.01) return;

    double ea  = op * parent_alpha;
    double dir = above ? -1.0 : 1.0;

    VoxRgb ac = {
        clamp_d(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        clamp_d(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        clamp_d(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    const double half_w   = 216.0;
    const double row_step = 32.0;
    /* Show up to 7 rows cleanly without cramped clipping; keep inner 5 rows 100% razor-sharp! */
    int vis_rows = (l->count > 7) ? 7 : ((l->count > 0) ? l->count : 1);
    double ribbon_half_h = (double)vis_rows * row_step * 0.5;
    double slide_y = (1.0 - op) * 12.0 * (-dir);

    bool has_footer  = (l->footer_label[0] != '\0');
    double footer_y  = pill_cy + dir * 50.0 + slide_y;
    double div_y     = footer_y + dir * 16.0;
    double ribbon_cy = has_footer
        ? (div_y + dir * (16.0 + ribbon_half_h))
        : (pill_cy + dir * (52.0 + ribbon_half_h) + slide_y);

    /* Keep list comfortably inside the 440px overlay with breathing margin at top/bottom */
    if (above) {
        double top_y = ribbon_cy - ribbon_half_h;
        if (top_y < 22.0) ribbon_cy += (22.0 - top_y);
    }

    /* Save exact layout for pointer click hit-testing */
    l->last_cx        = opt_cx;
    l->last_ribbon_cy = ribbon_cy;
    l->last_row_step  = row_step;
    l->last_footer_y  = footer_y;
    l->last_half_w    = half_w;
    l->last_above     = above;

    /* 1. Soft feathered readability mist generously framing all visible rows over any wallpaper */
    double span_top = ribbon_cy + dir * (ribbon_half_h + 16.0);
    double span_bot = has_footer ? (footer_y - dir * 14.0) : (ribbon_cy - dir * (ribbon_half_h + 16.0));
    double mist_cy  = (span_top + span_bot) * 0.5;
    double mist_ry  = fabs(span_top - span_bot) * 0.66 + 48.0;
    vox_dock_paint_soft_mist(dock, cr, opt_cx, mist_cy, half_w + 104.0, mist_ry, 1.0 * ea);

    bool moving = fabs(l->scroll_spring.velocity) > 0.02 ||
                  fabs(l->open_spring.velocity) > 0.02 ||
                  fabs(l->footer_spring.velocity) > 0.02;
    double open_blur = clamp_d((1.0 - op) * 0.65, 0.0, 1.0);
    double fk = clamp_d(l->footer_spring.value, 0.0, 1.0);

    /* 2. Scrolling rows — center & inner neighbors are 100% CRISP; soft blur ONLY at outer edges! */
    double cur = l->scroll_spring.value;
    if (l->count == 0) {
        vox_dock_draw_text_dof(dock, cr, "None yet", opt_cx, ribbon_cy, 0,
                               12, 500, 1.0, open_blur,
                               0.78, 0.83, 0.88, 0.64 * ea, true, moving);
    } else {
        /* When list fits (<= 7 items), anchor scroll visually around its natural center so
         * every row stays neatly packed without awkward half-empty space!
         */
        double view_center = (l->count <= 7) ? ((double)(l->count - 1) * 0.5) : cur;

        for (int i = 0; i < l->count; i++) {
            double pos_rel = (double)i - view_center;
            double pos_d   = fabs(pos_rel);
            if (pos_d > 3.55) continue;

            double sel_d   = fabs((double)i - cur);
            double ry      = ribbon_cy + pos_rel * row_step;

            /* Focus weight tracks the actually selected row smoothly */
            double focus_w = exp(-sel_d * sel_d * 3.4) * (1.0 - fk);

            /* Optical blur STRICTLY at the far top/bottom edges (`pos_d > 2.15`)!
             * Every readable item inside the main viewport stays 100% razor-sharp (blur_mix = 0.0)!
             */
            double edge_blur = (l->count > 7) ? clamp_d((pos_d - 2.15) / 1.35, 0.0, 0.82) : 0.0;
            double edge_fade = (l->count > 7) ? clamp_d(1.0 - clamp_d((pos_d - 2.35) / 1.15, 0.0, 1.0), 0.0, 1.0) : 1.0;
            double blur_mix  = clamp_d(fmax(edge_blur, open_blur), 0.0, 1.0);

            /* High legibility across all rows: focused = 1.00, others = 0.80..0.90 */
            double sc   = 0.96 + 0.04 * focus_w;
            double fade = (0.76 + 0.24 * focus_w) * edge_fade * (1.0 - 0.14 * fk) * ea;

            if (focus_w > 0.04) {
                draw_focus_wash(dock, cr, opt_cx, ry, half_w, row_step - 2.0, ac, focus_w * ea);
            }

            const RosieBlurListItem *it = &l->items[i];
            double left_x  = opt_cx - half_w + 20.0;
            double title_x = left_x + 15.0;
            double right_x = opt_cx + half_w - 14.0;

            draw_status_dot(cr, left_x, ry, it->status, ac, focus_w, fade);

            /* Pure crisp white on selected row, clean legible silver-white on others */
            double tr = 0.88 + 0.12 * focus_w;
            double tg = 0.91 + 0.09 * focus_w;
            double tb = 0.95 + 0.05 * focus_w;
            if (it->status == ROSIE_BL_MUTED) {
                tr *= 0.82; tg *= 0.84; tb *= 0.88;
            }
            vox_dock_draw_text_dof(dock, cr, it->title, title_x, ry, -1,
                                   13, focus_w > 0.5 ? 600 : 500, sc, blur_mix,
                                   tr, tg, tb, fade, true, moving);

            if (it->badge[0]) {
                double br = it->is_active ? ac.r : (0.72 + 0.16 * focus_w);
                double bg = it->is_active ? ac.g : (0.78 + 0.14 * focus_w);
                double bb = it->is_active ? ac.b : (0.85 + 0.10 * focus_w);
                vox_dock_draw_text_dof(dock, cr, it->badge, right_x, ry, +1,
                                       10, 500, 1.0, blur_mix,
                                       br, bg, bb, fade * (0.74 + 0.24 * focus_w), true, moving);
            }
        }
    }

    /* 3. Always-visible pinned footer separated by a whisper-thin feathered hairline */
    if (has_footer) {
        draw_feathered_divider(cr, opt_cx, div_y, half_w * 0.90, ea);
        if (fk > 0.04) {
            draw_focus_wash(dock, cr, opt_cx, footer_y, half_w * 0.88, 28.0, ac, fk * ea);
        }
        double fr = 0.76 + (ac.r - 0.76) * (0.30 + 0.70 * fk);
        double fg = 0.82 + (ac.g - 0.82) * (0.30 + 0.70 * fk);
        double fb = 0.88 + (ac.b - 0.88) * (0.30 + 0.70 * fk);
        vox_dock_draw_text_dof(dock, cr, l->footer_label, opt_cx, footer_y, 0,
                               11, fk > 0.5 ? 600 : 500, 0.98 + 0.03 * fk, open_blur,
                               fr, fg, fb, (0.72 + 0.28 * fk) * ea, true, moving);
    }
}

int rosie_blur_list_hit_test(const RosieBlurList *l, double x, double y) {
    if (!l || !l->active || l->open_spring.value < 0.3) return -1;
    if (fabs(x - l->last_cx) > l->last_half_w + 24.0) return -1;

    if (l->footer_label[0] && fabs(y - l->last_footer_y) <= 16.0) {
        return l->count;
    }

    double view_center = (l->count <= 7) ? ((double)(l->count - 1) * 0.5) : l->scroll_spring.value;
    int best = -1;
    double best_d = l->last_row_step * 0.52;
    for (int i = 0; i < l->count; i++) {
        double rel = (double)i - view_center;
        if (fabs(rel) > 3.55) continue;
        double ry = l->last_ribbon_cy + rel * l->last_row_step;
        double dy = fabs(y - ry);
        if (dy < best_d) {
            best_d = dy;
            best = i;
        }
    }
    return best;
}
