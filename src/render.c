/* Pure Cairo implementation of voxglow's flowing 3-color ambient glow and HUD visuals. */
#include "render.h"

#include <math.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

static void draw_rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
    double max_r = fmin(w, h) * 0.5;
    if (r > max_r) r = max_r;
    if (r <= 0.0) {
        cairo_rectangle(cr, x, y, w, h);
        return;
    }
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - r, y + r,     r, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - r, y + h - r, r, 0.0,         M_PI * 0.5);
    cairo_arc(cr, x + r,     y + h - r, r, M_PI * 0.5,  M_PI);
    cairo_arc(cr, x + r,     y + r,     r, M_PI,        M_PI * 1.5);
    cairo_close_path(cr);
}

static VoxRgb saturate_rgb(VoxRgb c, double boost) {
    double lum = 0.299 * c.r + 0.587 * c.g + 0.114 * c.b;
    return (VoxRgb){
        .r = clamp01(lum + (c.r - lum) * boost),
        .g = clamp01(lum + (c.g - lum) * boost),
        .b = clamp01(lum + (c.b - lum) * boost),
    };
}

/* Smoothly sample a cyclic 3-color spectrum at normalized position u using cosine easing. */
static VoxRgb sample_cycle(const VoxRgb c[3], double u) {
    double wrapped = u - floor(u);
    double pos = wrapped * 3.0;
    int idx = ((int)pos) % 3;
    int nxt = (idx + 1) % 3;
    double frac = pos - floor(pos);
    double t = 0.5 - 0.5 * cos(frac * M_PI);
    return (VoxRgb){
        .r = c[idx].r + (c[nxt].r - c[idx].r) * t,
        .g = c[idx].g + (c[nxt].g - c[idx].g) * t,
        .b = c[idx].b + (c[nxt].b - c[idx].b) * t,
    };
}

void vox_render_resolve_palette(const VoxConfig *cfg, const VoxTheme *theme, VoxRgb out[3]) {
    if (cfg->palette == VOX_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) {
            const char *hex = cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1];
            if (!vox_rgb_parse_hex(hex, &out[i])) {
                out[i] = (VoxRgb){0.24, 0.52, 1.0};
            }
        }
        return;
    }

    switch (cfg->palette) {
        case VOX_PAL_MATUGEN:
            out[0] = saturate_rgb(theme->primary,   1.50);
            out[1] = saturate_rgb(theme->tertiary,  1.55);
            out[2] = saturate_rgb(theme->secondary, 1.60);
            return;
        case VOX_PAL_AURORA:
            out[0] = (VoxRgb){0.08, 0.90, 0.66}; /* emerald */
            out[1] = (VoxRgb){0.14, 0.72, 1.00}; /* sky cyan */
            out[2] = (VoxRgb){0.54, 0.34, 1.00}; /* ultraviolet */
            return;
        case VOX_PAL_SUNSET:
            out[0] = (VoxRgb){1.00, 0.32, 0.42}; /* coral */
            out[1] = (VoxRgb){0.96, 0.28, 0.68}; /* rose magenta */
            out[2] = (VoxRgb){0.56, 0.32, 0.98}; /* twilight violet */
            return;
        case VOX_PAL_GEMINI:
        default:
            out[0] = (VoxRgb){0.24, 0.52, 1.00}; /* electric blue */
            out[1] = (VoxRgb){0.60, 0.36, 1.00}; /* luminous violet */
            out[2] = (VoxRgb){0.08, 0.88, 0.84}; /* vivid cyan-teal */
            return;
    }
}

/* Paint ONE scrolling 3-color gradient masked by a single silky elliptical falloff.
 * Using cairo_mask() avoids visible separate orbs and produces one continuous sheet of light.
 */
static void paint_unified_wash(
    cairo_t      *cr,
    double        ox,
    double        oy,
    double        rx,
    double        ry,
    bool          vertical,
    const VoxRgb  colors[3],
    double        phase,
    double        peak_alpha
) {
    if (rx <= 2.0 || ry <= 2.0 || peak_alpha <= 0.002) return;

    cairo_save(cr);

    cairo_pattern_t *grad = vertical
        ? cairo_pattern_create_linear(ox, oy - ry, ox, oy + ry)
        : cairo_pattern_create_linear(ox - rx, oy, ox + rx, oy);

    for (int i = 0; i <= 6; i++) {
        double stop = (double)i / 6.0;
        VoxRgb c = sample_cycle(colors, stop * 0.95 - phase);
        cairo_pattern_add_color_stop_rgba(grad, stop, c.r, c.g, c.b, 1.0);
    }
    cairo_set_source(cr, grad);
    cairo_pattern_destroy(grad);

    /* Apply the smooth elliptical alpha mask centered on the anchored edge. */
    cairo_translate(cr, ox, oy);
    cairo_scale(cr, rx, ry);
    cairo_pattern_t *mask = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    cairo_pattern_add_color_stop_rgba(mask, 0.00, 1.0, 1.0, 1.0, peak_alpha);
    cairo_pattern_add_color_stop_rgba(mask, 0.30, 1.0, 1.0, 1.0, peak_alpha * 0.72);
    cairo_pattern_add_color_stop_rgba(mask, 0.60, 1.0, 1.0, 1.0, peak_alpha * 0.28);
    cairo_pattern_add_color_stop_rgba(mask, 0.84, 1.0, 1.0, 1.0, peak_alpha * 0.06);
    cairo_pattern_add_color_stop_rgba(mask, 1.00, 1.0, 1.0, 1.0, 0.0);
    cairo_mask(cr, mask);
    cairo_pattern_destroy(mask);

    cairo_restore(cr);
}

void vox_render_ambient_glow(
    cairo_t            *cr,
    const VoxGlowFrame *f,
    const VoxConfig    *cfg,
    const VoxTheme     *theme
) {
    if (cfg->glow_intensity <= 0.01 || f->mode == VOX_MODE_HIDDEN) return;

    double ox = f->pill_cx;
    double oy = f->pill_cy;
    bool vertical = false;
    bool centered = false;

    switch (cfg->position) {
        case VOX_POS_BOTTOM_CENTER:
        case VOX_POS_BOTTOM_LEFT:
        case VOX_POS_BOTTOM_RIGHT:
            oy = f->height;
            break;
        case VOX_POS_TOP_CENTER:
        case VOX_POS_TOP_LEFT:
        case VOX_POS_TOP_RIGHT:
            oy = 0.0;
            break;
        case VOX_POS_CENTER_LEFT:
            ox = 0.0;
            vertical = true;
            break;
        case VOX_POS_CENTER_RIGHT:
            ox = f->width;
            vertical = true;
            break;
        case VOX_POS_CENTER:
        default:
            centered = true;
            break;
    }

    VoxRgb base[3];
    vox_render_resolve_palette(cfg, theme, base);

    double span  = fmax(f->pill_w, 380.0);
    double reach = centered ? fmax(f->pill_h * 2.6, 165.0)
                            : fmax(150.0, fmin(f->height, f->width) * 0.94);
    double k = cfg->glow_intensity;

    if (f->mode == VOX_MODE_RECORDING) {
        double phase  = f->anim_time * 0.28;
        double energy = 0.88 + 0.42 * f->voice_level;
        double along  = span * (1.28 + 0.14 * f->voice_level);
        double depth  = reach * (0.90 + 0.14 * f->voice_level);
        paint_unified_wash(cr, ox, oy, vertical ? depth : along, vertical ? along : depth,
                           vertical, base, phase, fmin(0.74, 0.54 * energy * k));

        double rim_a = span * 0.92;
        double rim_d = reach * 0.34;
        paint_unified_wash(cr, ox, oy, vertical ? rim_d : rim_a, vertical ? rim_a : rim_d,
                           vertical, base, phase * 1.45 + 0.18, fmin(0.88, 0.62 * energy * k));

    } else if (f->mode == VOX_MODE_TRANSCRIBING) {
        double phase = f->anim_time * 0.62;
        double along = span * 1.32;
        double depth = reach * 0.94;
        paint_unified_wash(cr, ox, oy, vertical ? depth : along, vertical ? along : depth,
                           vertical, base, phase, fmin(0.78, 0.60 * k));

        double rim_a = span * 0.95;
        double rim_d = reach * 0.32;
        paint_unified_wash(cr, ox, oy, vertical ? rim_d : rim_a, vertical ? rim_a : rim_d,
                           vertical, base, phase * 1.35 + 0.25, fmin(0.90, 0.70 * k));

    } else if (f->mode == VOX_MODE_PAUSED) {
        VoxRgb paused[3] = {{0.30, 0.48, 1.0}, {0.56, 0.36, 1.0}, {0.24, 0.64, 0.96}};
        double breathe = 0.88 + 0.12 * sin(f->anim_time * 1.8);
        double along = span * 1.18;
        double depth = reach * 0.82;
        paint_unified_wash(cr, ox, oy, vertical ? depth : along, vertical ? along : depth,
                           vertical, paused, f->anim_time * 0.12, fmin(0.62, 0.46 * breathe * k));

    } else if (f->mode == VOX_MODE_DONE) {
        double breathe = 0.92 + 0.08 * sin(f->anim_time * 2.0);
        double along = span * 1.22;
        double depth = reach * 0.86;
        paint_unified_wash(cr, ox, oy, vertical ? depth : along, vertical ? along : depth,
                           vertical, base, f->anim_time * 0.20, fmin(0.64, 0.48 * breathe * k));

    } else if (f->mode == VOX_MODE_WARNING) {
        VoxRgb warn[3] = {{1.0, 0.30, 0.36}, {1.0, 0.56, 0.22}, {0.98, 0.26, 0.52}};
        double along = span * 1.20;
        double depth = reach * 0.88;
        paint_unified_wash(cr, ox, oy, vertical ? depth : along, vertical ? along : depth,
                           vertical, warn, f->anim_time * 0.30, fmin(0.72, 0.56 * k));
    }

    /* Ultra-soft, borderless blurry dark shadow behind the floating caption text so it
     * remains effortlessly legible over bright white pages, terminals, or bright wallpapers.
     */
    if (f->caption_visible && f->caption_w > 4.0 && f->caption_h > 4.0 && f->caption_alpha > 0.01) {
        double rx = f->caption_w * 0.72 + 58.0;
        double ry = f->caption_h * 0.95 + 30.0;
        double a  = 0.76 * f->caption_alpha;

        cairo_save(cr);
        cairo_translate(cr, f->caption_cx, f->caption_cy);
        cairo_scale(cr, rx, ry);
        cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.02, 0.03, 0.05, a);
        cairo_pattern_add_color_stop_rgba(mist, 0.40, 0.02, 0.03, 0.05, a * 0.82);
        cairo_pattern_add_color_stop_rgba(mist, 0.72, 0.02, 0.03, 0.05, a * 0.32);
        cairo_pattern_add_color_stop_rgba(mist, 0.90, 0.02, 0.03, 0.05, a * 0.06);
        cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.02, 0.03, 0.05, 0.0);
        cairo_set_source(cr, mist);
        cairo_paint(cr);
        cairo_pattern_destroy(mist);
        cairo_restore(cr);
    }
}

static double m3_shape_radius(double theta, int idx) {
    switch (idx) {
        case 0: return 0.78 + 0.22 * cos(4.0 * theta); /* 4-lobe clover */
        case 1: return 0.84 + 0.16 * cos(8.0 * theta); /* 8-scallop cookie */
        case 2: return 0.80 + 0.20 * cos(6.0 * theta); /* 6-petal flower */
        default: return 0.82 + 0.18 * cos(3.0 * theta); /* soft triangle */
    }
}

void vox_render_glyph(
    cairo_t        *cr,
    double          w,
    double          h,
    VoxDisplayMode  mode,
    double          anim_time,
    double          voice_level,
    const VoxTheme *theme
) {
    double cx = w * 0.5;
    double cy = h * 0.5;

    if (mode == VOX_MODE_RECORDING) {
        double pulse = 0.5 + 0.5 * sin(anim_time * 4.8);
        double boost = voice_level * 2.4;
        cairo_set_source_rgba(cr, 1.0, 0.24, 0.36, 0.22 + 0.16 * pulse);
        cairo_arc(cr, cx, cy, 8.2 + 1.8 * pulse + boost, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 1.0, 0.28, 0.38, 1.0);
        cairo_arc(cr, cx, cy, 5.0 + boost * 0.34, 0.0, 2.0 * M_PI);
        cairo_fill(cr);

    } else if (mode == VOX_MODE_PAUSED) {
        cairo_set_source_rgba(cr, 0.38, 0.48, 1.0, 0.28);
        cairo_arc(cr, cx, cy, 11.0, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, 0.86, 0.90, 1.0, 0.98);
        draw_rounded_rect(cr, cx - 4.4, cy - 4.8, 3.0, 9.6, 1.5);
        cairo_fill(cr);
        draw_rounded_rect(cr, cx + 1.4, cy - 4.8, 3.0, 9.6, 1.5);
        cairo_fill(cr);

    } else if (mode == VOX_MODE_TRANSCRIBING) {
        VoxRgb bg = theme->tertiary_container;
        VoxRgb fg = theme->on_tertiary_container;
        cairo_set_source_rgba(cr, bg.r, bg.g, bg.b, 0.96);
        cairo_arc(cr, cx, cy, 11.5, 0.0, 2.0 * M_PI);
        cairo_fill(cr);

        double cycle = anim_time * 1.15;
        int idx_a = ((int)cycle) % 4;
        int idx_b = (idx_a + 1) % 4;
        double raw_t = cycle - floor(cycle);
        double t = raw_t * raw_t * (3.0 - 2.0 * raw_t);
        double rot = anim_time * 1.8 + 0.22 * sin(anim_time * 3.8);

        const int steps = 64;
        cairo_new_path(cr);
        for (int s = 0; s <= steps; s++) {
            double theta = ((double)s / (double)steps) * 2.0 * M_PI;
            double rad = ((1.0 - t) * m3_shape_radius(theta, idx_a) +
                          t * m3_shape_radius(theta, idx_b)) * 7.3;
            double px = cx + rad * cos(theta + rot);
            double py = cy + rad * sin(theta + rot);
            if (s == 0) cairo_move_to(cr, px, py);
            else        cairo_line_to(cr, px, py);
        }
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 0.98);
        cairo_fill(cr);

    } else if (mode == VOX_MODE_DONE) {
        VoxRgb bg = theme->primary_container;
        VoxRgb fg = theme->on_primary_container;
        cairo_set_source_rgba(cr, bg.r, bg.g, bg.b, 1.0);
        cairo_arc(cr, cx, cy, 10.5, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 1.0);
        cairo_set_line_width(cr, 2.1);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_move_to(cr, cx - 4.2, cy + 0.4);
        cairo_line_to(cr, cx - 1.1, cy + 3.6);
        cairo_line_to(cr, cx + 4.6, cy - 3.0);
        cairo_stroke(cr);

    } else if (mode == VOX_MODE_WARNING) {
        VoxRgb er = theme->error;
        VoxRgb fg = theme->on_error_container;
        cairo_set_source_rgba(cr, er.r, er.g, er.b, 0.25);
        cairo_arc(cr, cx, cy, 10.5, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
        cairo_set_source_rgba(cr, fg.r, fg.g, fg.b, 1.0);
        cairo_set_line_width(cr, 2.2);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, cx, cy - 4.5);
        cairo_line_to(cr, cx, cy + 1.0);
        cairo_stroke(cr);
        cairo_arc(cr, cx, cy + 4.2, 1.3, 0.0, 2.0 * M_PI);
        cairo_fill(cr);
    }
}

void vox_render_waveform(
    cairo_t         *cr,
    double           w,
    double           h,
    VoxDisplayMode   mode,
    double           anim_time,
    const double    *bar_values,
    size_t           bar_count,
    const VoxConfig *cfg,
    const VoxTheme  *theme
) {
    VoxRgb colors[3];
    vox_render_resolve_palette(cfg, theme, colors);

    if (mode == VOX_MODE_TRANSCRIBING) {
        double mid_y = h * 0.5;
        double phase = anim_time * 0.55;
        cairo_pattern_t *grad = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
        for (int i = 0; i <= 4; i++) {
            double stop = (double)i / 4.0;
            VoxRgb c = sample_cycle(colors, stop * 0.85 - phase);
            cairo_pattern_add_color_stop_rgba(grad, stop, c.r, c.g, c.b, 0.96);
        }
        cairo_set_source(cr, grad);
        cairo_pattern_destroy(grad);
        cairo_set_line_width(cr, 3.2);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_new_path(cr);
        const int pts = 64;
        for (int i = 0; i <= pts; i++) {
            double u = (double)i / (double)pts;
            double x = 4.0 + (w - 8.0) * u;
            double y = mid_y + sin((double)i * 0.34 - anim_time * 7.4) * 5.8 * sin(u * M_PI);
            if (i == 0) cairo_move_to(cr, x, y);
            else        cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
        return;
    }

    if (bar_count == 0) return;
    const double gap = 3.2;
    double bar_w = fmax(2.8, (w - gap * (double)(bar_count - 1)) / (double)bar_count);
    double mid_y = h * 0.5;
    double max_h = h - 4.0;
    double phase = anim_time * 0.28;

    for (size_t i = 0; i < bar_count; i++) {
        double val = clamp01(fmax(0.08, bar_values[i]));
        double bh = fmax(4.2, val * max_h);
        double x = (double)i * (bar_w + gap);
        double y = mid_y - bh * 0.5;

        double u = (bar_count > 1) ? ((double)i / (double)(bar_count - 1)) : 0.0;
        VoxRgb c = sample_cycle(colors, u * 0.85 - phase);
        cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.50 + 0.50 * val);
        draw_rounded_rect(cr, x, y, bar_w, bh, bar_w * 0.5);
        cairo_fill(cr);
    }
}

void vox_render_volume(
    cairo_t         *cr,
    double           w,
    double           h,
    double           level,
    double           peak,
    const VoxConfig *cfg,
    const VoxTheme  *theme
) {
    VoxRgb colors[3];
    vox_render_resolve_palette(cfg, theme, colors);

    VoxRgb tr = theme->surface_container_highest;
    cairo_set_source_rgba(cr, tr.r, tr.g, tr.b, 1.0);
    draw_rounded_rect(cr, 0.0, 1.0, w, h - 2.0, (h - 2.0) * 0.5);
    cairo_fill(cr);

    double fill_w = fmax(0.0, clamp01(level) * w);
    if (fill_w > 2.0) {
        cairo_pattern_t *grad = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
        cairo_pattern_add_color_stop_rgba(grad, 0.00, colors[0].r, colors[0].g, colors[0].b, 0.98);
        cairo_pattern_add_color_stop_rgba(grad, 0.55, colors[1].r, colors[1].g, colors[1].b, 0.98);
        cairo_pattern_add_color_stop_rgba(grad, 1.00, colors[2].r, colors[2].g, colors[2].b, 1.00);
        cairo_set_source(cr, grad);
        cairo_pattern_destroy(grad);
        draw_rounded_rect(cr, 0.0, 1.0, fill_w, h - 2.0, (h - 2.0) * 0.5);
        cairo_fill(cr);
    }

    if (peak > 0.10) {
        double px = fmin(w - 3.0, clamp01(peak) * w);
        VoxRgb os = theme->on_surface;
        cairo_set_source_rgba(cr, os.r, os.g, os.b, 0.78);
        draw_rounded_rect(cr, px, 1.0, 2.5, h - 2.0, 1.25);
        cairo_fill(cr);
    }
}

void vox_render_wavy_progress(
    cairo_t        *cr,
    double          w,
    double          h,
    double          frac,
    double          anim_time,
    VoxDisplayMode  mode,
    const VoxTheme *theme
) {
    double split_x = w * clamp01(frac);
    double mid_y = h * 0.5;

    if (split_x < w - 4.0) {
        VoxRgb bg = theme->surface_container_highest;
        cairo_set_source_rgba(cr, bg.r, bg.g, bg.b, 0.88);
        cairo_set_line_width(cr, 2.4);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_move_to(cr, fmin(w - 2.0, split_x + 4.0), mid_y);
        cairo_line_to(cr, w - 2.0, mid_y);
        cairo_stroke(cr);
    }

    if (split_x > 4.0) {
        VoxRgb ac = (mode == VOX_MODE_WARNING) ? theme->error : saturate_rgb(theme->primary, 1.30);
        cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.95);
        cairo_set_line_width(cr, 2.6);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_new_path(cr);
        int steps = (int)(split_x / 3.0);
        if (steps < 8) steps = 8;
        for (int i = 0; i <= steps; i++) {
            double x = 2.0 + (split_x - 4.0) * ((double)i / (double)steps);
            double y = mid_y + sin(x * 0.24 - anim_time * 4.5) * 1.9;
            if (i == 0) cairo_move_to(cr, x, y);
            else        cairo_line_to(cr, x, y);
        }
        cairo_stroke(cr);
    }
}
