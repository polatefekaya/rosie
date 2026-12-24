/* Reusable Floating Optical-Blur List Component (`src/ui_list.c`).
 *
 * Pure minimal Rosie visual language:
 *   - Centered floating typography matching Rosie's dock & option wheel (ZERO boxes, ZERO lines, ZERO badges)
 *   - Mathematically bounded feathered readability mist (NEVER clips at top/bottom window edges!)
 *   - Wide, soft oval Rosie accent glow behind the focused item (never a pinched horizontal slit)
 *   - Up to 7 crisp readable rows at once (0% blur inside viewport; soft optical blur ONLY at far edges)
 *   - Always-visible pinned footer (`+ Open Folder`) separated by pure whitespace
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

    const double half_w   = 150.0;
    const double row_step = 30.0;
    int vis_rows = (l->count > 7) ? 7 : ((l->count > 0) ? l->count : 1);
    double ribbon_half_h = (double)vis_rows * row_step * 0.5;
    double slide_y = (1.0 - op) * 12.0 * (-dir);

    bool has_footer  = (l->footer_label[0] != '\0');
    double footer_y  = pill_cy + dir * 50.0 + slide_y;
    double ribbon_cy = has_footer
        ? (footer_y + dir * (28.0 + ribbon_half_h))
        : (pill_cy + dir * (52.0 + ribbon_half_h) + slide_y);

    /* Guarantee generous feather headroom above the top row so mist NEVER clips at y = 0! */
    if (above) {
        double top_row_y = ribbon_cy - ribbon_half_h;
        if (top_row_y < 68.0) ribbon_cy += (68.0 - top_row_y);
    }

    l->last_cx        = opt_cx;
    l->last_ribbon_cy = ribbon_cy;
    l->last_row_step  = row_step;
    l->last_footer_y  = footer_y;
    l->last_half_w    = half_w;
    l->last_above     = above;

    /* 1. Soft feathered readability mist — strictly clamped inside [8, pill_cy+40] so it NEVER clips! */
    double span_top = ribbon_cy + dir * (ribbon_half_h + 10.0);
    double span_bot = has_footer ? (footer_y - dir * 10.0) : (ribbon_cy - dir * (ribbon_half_h + 10.0));
    double mist_cy  = (span_top + span_bot) * 0.5;
    double want_ry  = fabs(span_top - span_bot) * 0.58 + 44.0;
    double max_ry   = above ? fmax(24.0, mist_cy - 6.0) : want_ry;
    double mist_ry  = fmin(want_ry, max_ry);
    vox_dock_paint_soft_mist(dock, cr, opt_cx, mist_cy, half_w + 130.0, mist_ry, 0.92 * ea);

    bool moving = fabs(l->scroll_spring.velocity) > 0.02 ||
                  fabs(l->open_spring.velocity) > 0.02 ||
                  fabs(l->footer_spring.velocity) > 0.02;
    double open_blur = clamp_d((1.0 - op) * 0.55, 0.0, 1.0);
    double fk = clamp_d(l->footer_spring.value, 0.0, 1.0);

    /* 2. Centered floating rows (0% blur inside viewport; soft optical blur ONLY at far edges!) */
    double cur = l->scroll_spring.value;
    if (l->count == 0) {
        vox_dock_draw_text_dof(dock, cr, "Empty", opt_cx, ribbon_cy, 0,
                               12, 500, 1.0, open_blur,
                               0.78, 0.83, 0.88, 0.60 * ea, true, moving);
    } else {
        double view_center = (l->count <= 7) ? ((double)(l->count - 1) * 0.5) : cur;

        for (int i = 0; i < l->count; i++) {
            double pos_rel = (double)i - view_center;
            double pos_d   = fabs(pos_rel);
            if (pos_d > 3.55) continue;

            double sel_d   = fabs((double)i - cur);
            double ry      = ribbon_cy + pos_rel * row_step;
            double focus_w = exp(-sel_d * sel_d * 3.2) * (1.0 - fk);

            /* Soft optical blur ONLY at the outer scroll edges (d > 2.2) when list scrolls */
            double edge_blur = (l->count > 7) ? clamp_d((pos_d - 2.20) / 1.30, 0.0, 0.80) : 0.0;
            double edge_fade = (l->count > 7) ? clamp_d(1.0 - clamp_d((pos_d - 2.40) / 1.10, 0.0, 1.0), 0.0, 1.0) : 1.0;
            double blur_mix  = clamp_d(fmax(edge_blur, open_blur), 0.0, 1.0);

            double sc   = 0.94 + 0.08 * focus_w;
            double fade = (0.68 + 0.32 * focus_w) * edge_fade * (1.0 - 0.16 * fk) * ea;

            /* Soft wide oval Rosie aura (3.2:1 aspect, matching settings.c's wheel glow — ZERO slit!) */
            if (focus_w > 0.08) {
                vox_dock_paint_soft_aura(dock, cr, opt_cx, ry, 108.0, 32.0, ac, 0.58 * focus_w * ea);
            }

            const RosieBlurListItem *it = &l->items[i];
            char row_txt[96];
            if (it->badge[0]) {
                snprintf(row_txt, sizeof(row_txt), "%s  ·  %s", it->title, it->badge);
            } else {
                rosie_strlcpy(row_txt, it->title, sizeof(row_txt));
            }

            /* Active applied item gets a gentle accent tint; focused item shines crisp white */
            double tr = it->is_active ? (ac.r + (0.99 - ac.r) * focus_w * 0.45) : (0.86 + 0.14 * focus_w);
            double tg = it->is_active ? (ac.g + (0.99 - ac.g) * focus_w * 0.45) : (0.90 + 0.10 * focus_w);
            double tb = it->is_active ? (ac.b + (1.00 - ac.b) * focus_w * 0.45) : (0.94 + 0.06 * focus_w);
            if (it->status == ROSIE_BL_MUTED && !it->is_active) {
                tr *= 0.80; tg *= 0.82; tb *= 0.86;
            }

            vox_dock_draw_text_dof(dock, cr, row_txt, opt_cx, ry, 0,
                                   13, focus_w > 0.45 ? 600 : 500, sc, blur_mix,
                                   tr, tg, tb, fade, true, moving);
        }
    }

    /* 3. Always-visible pinned footer separated by pure whitespace (ZERO line!) */
    if (has_footer) {
        if (fk > 0.08) {
            vox_dock_paint_soft_aura(dock, cr, opt_cx, footer_y, 92.0, 26.0, ac, 0.56 * fk * ea);
        }
        double fr = 0.72 + (ac.r - 0.72) * (0.25 + 0.75 * fk);
        double fg = 0.78 + (ac.g - 0.78) * (0.25 + 0.75 * fk);
        double fb = 0.85 + (ac.b - 0.85) * (0.25 + 0.75 * fk);
        vox_dock_draw_text_dof(dock, cr, l->footer_label, opt_cx, footer_y, 0,
                               11, fk > 0.45 ? 600 : 500, 0.96 + 0.06 * fk, open_blur,
                               fr, fg, fb, (0.62 + 0.38 * fk) * ea, true, moving);
    }
}

int rosie_blur_list_hit_test(const RosieBlurList *l, double x, double y) {
    if (!l || !l->active || l->open_spring.value < 0.3) return -1;
    if (fabs(x - l->last_cx) > l->last_half_w + 30.0) return -1;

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
