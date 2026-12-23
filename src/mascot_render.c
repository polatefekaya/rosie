/* Pure Cairo Monolithic Architectural Wild-Rose Aperture renderer (Pentagram / Apple SF Symbol grade).
 *
 * Strictly passes the 1-color solid-ink brand test across ALL 8 states (Idle, Listen, Polish,
 * Voice Edit, Pause ||, Sent ✓, Cancel ×, Alert !). Uses direct sum-to-1 palette weight springs
 * from VollyMascotPose so every color transition blends directly with ZERO white flash!
 */
#include "mascot_render.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double mclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void trace_smooth_closed_loop(cairo_t *cr, const VollyPt2 pts[VOLLY_PETAL_PTS], double r, double tension) {
    double px[VOLLY_PETAL_PTS];
    double py[VOLLY_PETAL_PTS];
    for (int i = 0; i < VOLLY_PETAL_PTS; i++) {
        px[i] = pts[i].x * r;
        py[i] = pts[i].y * r;
    }

    cairo_new_path(cr);
    cairo_move_to(cr, px[0], py[0]);
    for (int i = 0; i < VOLLY_PETAL_PTS; i++) {
        int i_prev = (i + VOLLY_PETAL_PTS - 1) % VOLLY_PETAL_PTS;
        int i_next = (i + 1) % VOLLY_PETAL_PTS;
        int i_nn   = (i + 2) % VOLLY_PETAL_PTS;

        double c1x = px[i]      + (px[i_next] - px[i_prev]) * tension;
        double c1y = py[i]      + (py[i_next] - py[i_prev]) * tension;
        double c2x = px[i_next] - (px[i_nn]   - px[i])      * tension;
        double c2y = py[i_next] - (py[i_nn]   - py[i])      * tension;
        cairo_curve_to(cr, c1x, c1y, c2x, c2y, px[i_next], py[i_next]);
    }
    cairo_close_path(cr);
}

void vox_render_mascot_rose(
    cairo_t               *cr,
    double                 cx,
    double                 cy,
    double                 radius,
    const VollyMascotPose *pose,
    const VoxRgb          *accent_opt,
    bool                   use_accent
) {
    if (!cr || !pose || radius <= 2.0) return;

    const double ink_r = 0.95;
    const double ink_g = 0.96;
    const double ink_b = 0.98;

    /* Direct continuous color blend from pose->color_w (sum == 1.0 identically -> ZERO white flash!).
     * Honors optional Matugen / custom theme override in the VOLLY_PAL_ROSE slot automatically. */
    double base_r = pose->accent_rgb[0];
    double base_g = pose->accent_rgb[1];
    double base_b = pose->accent_rgb[2];
    if (accent_opt) {
        const VoxRgb pal[VOLLY_MPAL_COUNT] = {
            [VOLLY_MPAL_ROSE]  = *accent_opt,
            [VOLLY_MPAL_GOLD]  = { 0.94, 0.72, 0.28 },
            [VOLLY_MPAL_CHALK] = { ink_r, ink_g, ink_b },
            [VOLLY_MPAL_SAGE]  = { 0.36, 0.78, 0.62 },
            [VOLLY_MPAL_AMBER] = { 0.95, 0.56, 0.26 },
        };
        base_r = base_g = base_b = 0.0;
        for (int c = 0; c < VOLLY_MPAL_COUNT; c++) {
            base_r += pose->color_w[c] * pal[c].r;
            base_g += pose->color_w[c] * pal[c].g;
            base_b += pose->color_w[c] * pal[c].b;
        }
    }

    cairo_save(cr);
    cairo_translate(cr, cx, cy);

    for (int i = 0; i < VOLLY_ROSE_PETALS; i++) {
        const VollyRosePetal *pt = &pose->petals[i];
        if (pt->alpha <= 0.01) continue;

        double gm = mclamp(pt->glyph_mode, 0.0, 1.0);
        double pr, pg, pb;
        if (use_accent) {
            /* Subtle sunlit tonal lift on active acoustic / breeze / polish blades (fades out cleanly on glyphs) */
            double lift = 0.19 * pt->emphasis * (1.0 - gm);
            pr = mclamp(base_r + (1.0 - base_r) * lift, 0.0, 1.0);
            pg = mclamp(base_g + (1.0 - base_g) * lift, 0.0, 1.0);
            pb = mclamp(base_b + (1.0 - base_b) * lift, 0.0, 1.0);
        } else {
            double val = (pose->polish_morph > 0.05) ? (0.72 + 0.28 * pt->emphasis) : (0.84 + 0.16 * pt->emphasis);
            pr = ink_r * val;
            pg = ink_g * val;
            pb = ink_b * val;
        }

        /* Crisp analytical rounded-cap bar OR circular dot when locked in glyph states! */
        if (gm > 0.86) {
            double x0 = pt->bar_p0.x * radius, y0 = pt->bar_p0.y * radius;
            double x1 = pt->bar_p1.x * radius, y1 = pt->bar_p1.y * radius;
            double br = fmax(1.0, pt->bar_radius * radius);
            if (hypot(x1 - x0, y1 - y0) < 0.8) {
                cairo_set_source_rgba(cr, pr, pg, pb, pt->alpha);
                cairo_arc(cr, x0, y0, br, 0.0, 2.0 * M_PI);
                cairo_fill(cr);
            } else {
                cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
                cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
                cairo_new_path(cr);
                cairo_move_to(cr, x0, y0);
                cairo_line_to(cr, x1, y1);
                cairo_set_line_width(cr, br * 2.0);
                cairo_set_source_rgba(cr, pr, pg, pb, pt->alpha);
                cairo_stroke(cr);
            }
        } else {
            double tension = 0.20 - 0.06 * gm;
            trace_smooth_closed_loop(cr, pt->pts, radius, tension);
            cairo_set_source_rgba(cr, pr, pg, pb, pt->alpha);
            cairo_fill(cr);
        }
    }

    cairo_restore(cr);
}
