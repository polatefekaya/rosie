/* Pure Cairo implementation of voxglow's flowing 3-color ambient glow and HUD visuals. */
#include "render.h"

#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>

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
    /* Clip strictly to the ellipse bounds so Pixman never shades pixels outside the wash. */
    cairo_rectangle(cr, ox - rx, oy - ry, rx * 2.0, ry * 2.0);
    cairo_clip(cr);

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

/* Paint a wide, ultra-soft dark ambient scrim BEHIND the colored glow so the glow, pill,
 * and floating captions stay effortlessly readable even over bright white windows or dense text.
 */
static void paint_dark_scrim(
    cairo_t *cr,
    double   ox,
    double   oy,
    double   rx,
    double   ry,
    double   peak_alpha
) {
    if (rx <= 2.0 || ry <= 2.0 || peak_alpha <= 0.002) return;

    cairo_save(cr);
    cairo_rectangle(cr, ox - rx, oy - ry, rx * 2.0, ry * 2.0);
    cairo_clip(cr);

    cairo_translate(cr, ox, oy);
    cairo_scale(cr, rx, ry);
    cairo_pattern_t *scrim = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    cairo_pattern_add_color_stop_rgba(scrim, 0.00, 0.012, 0.016, 0.028, peak_alpha);
    cairo_pattern_add_color_stop_rgba(scrim, 0.34, 0.012, 0.016, 0.028, peak_alpha * 0.78);
    cairo_pattern_add_color_stop_rgba(scrim, 0.64, 0.012, 0.016, 0.028, peak_alpha * 0.34);
    cairo_pattern_add_color_stop_rgba(scrim, 0.86, 0.012, 0.016, 0.028, peak_alpha * 0.08);
    cairo_pattern_add_color_stop_rgba(scrim, 1.00, 0.012, 0.016, 0.028, 0.00);
    cairo_set_source(cr, scrim);
    cairo_paint(cr);
    cairo_pattern_destroy(scrim);
    cairo_restore(cr);
}

void vox_render_ambient_glow(
    cairo_t            *cr,
    const VoxGlowFrame *f,
    const VoxConfig    *cfg,
    const VoxTheme     *theme
) {
    if (f->mode == VOX_MODE_HIDDEN) return;
    if (f->width <= 4.0 || f->height <= 4.0) return;

    double enter = clamp01(f->enter_progress);
    if (enter <= 0.005) return;

    double ox = f->pill_cx;
    double oy = f->pill_cy;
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
        case VOX_POS_CENTER:
        default:
            centered = true;
            break;
    }

    double span  = fmax(f->pill_w, 340.0) * (0.72 + 0.28 * enter);
    double reach = (centered ? fmax(f->pill_h * 3.1, 185.0)
                             : fmin(f->height * 0.94, 295.0))
                   * (0.38 + 0.62 * enter);

    /* Layer 1 (very back): wide dark contrast veil behind the colored glow & widget.
     * Kept <= 0.56 so combined (scrim OVER glow) stays strictly below Hyprland's
     * ignore_alpha=0.83 and never causes a blur-edge ring outside the frosted pill.
     */
    double scrim_rx = fmin(span * 1.68, f->width * 0.48);
    double scrim_ry = fmin(reach * 1.02, centered ? f->height * 0.48 : f->height * 0.96);
    paint_dark_scrim(cr, ox, oy, scrim_rx, scrim_ry, 0.56 * enter);

    if (cfg->glow_intensity <= 0.01) return;

    VoxRgb base[3];
    if (f->edit_mode) {
        /* Distinct warm gold -> rose -> violet spectrum so Voice Edit is immediately recognizable. */
        base[0] = (VoxRgb){1.00, 0.72, 0.22};
        base[1] = (VoxRgb){0.96, 0.36, 0.62};
        base[2] = (VoxRgb){0.74, 0.42, 1.00};
    } else {
        vox_render_resolve_palette(cfg, theme, base);
    }
    double k = cfg->glow_intensity * enter;

    if (f->mode == VOX_MODE_RECORDING) {
        double phase  = f->anim_time * 0.28;
        double energy = 0.88 + 0.42 * f->voice_level;
        double along  = fmin(span * (1.36 + 0.14 * f->voice_level), f->width * 0.46);
        double depth  = fmin(reach * (0.86 + 0.12 * f->voice_level), f->height * 0.92);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, base, phase, fmin(0.48, 0.38 * energy * k));

        double rim_a = fmin(span * 0.98, f->width * 0.42);
        double rim_d = reach * 0.34;
        paint_unified_wash(cr, ox, oy, rim_a, rim_d,
                           false, base, phase * 1.45 + 0.18, fmin(0.54, 0.44 * energy * k));

    } else if (f->mode == VOX_MODE_TRANSCRIBING) {
        double phase = f->anim_time * 0.62;
        double along = fmin(span * 1.40, f->width * 0.46);
        double depth = fmin(reach * 0.88, f->height * 0.92);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, base, phase, fmin(0.50, 0.42 * k));

        double rim_a = fmin(span * 1.00, f->width * 0.42);
        double rim_d = reach * 0.32;
        paint_unified_wash(cr, ox, oy, rim_a, rim_d,
                           false, base, phase * 1.35 + 0.25, fmin(0.54, 0.46 * k));

    } else if (f->mode == VOX_MODE_PAUSED) {
        VoxRgb paused[3] = {{0.30, 0.48, 1.0}, {0.56, 0.36, 1.0}, {0.24, 0.64, 0.96}};
        double breathe = 0.88 + 0.12 * sin(f->anim_time * 1.8);
        double along = fmin(span * 1.24, f->width * 0.46);
        double depth = fmin(reach * 0.78, f->height * 0.90);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, paused, f->anim_time * 0.12, fmin(0.46, 0.38 * breathe * k));

    } else if (f->mode == VOX_MODE_DONE) {
        double breathe = 0.92 + 0.08 * sin(f->anim_time * 2.0);
        double along = fmin(span * 1.28, f->width * 0.46);
        double depth = fmin(reach * 0.82, f->height * 0.90);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, base, f->anim_time * 0.20, fmin(0.48, 0.40 * breathe * k));

    } else if (f->mode == VOX_MODE_LANG_SWITCH) {
        /* Distinct luminous edge bloom for language toggle:
         *  - Primary (e.g. EN): crisp electric blue -> ice cyan -> luminous indigo
         *  - Secondary (e.g. TR): vivid crimson -> warm coral -> luminous rose
         */
        VoxRgb lang_pal[3];
        if (f->secondary_lang) {
            lang_pal[0] = (VoxRgb){0.96, 0.22, 0.34};
            lang_pal[1] = (VoxRgb){1.00, 0.44, 0.32};
            lang_pal[2] = (VoxRgb){0.92, 0.28, 0.62};
        } else {
            lang_pal[0] = (VoxRgb){0.22, 0.56, 1.00};
            lang_pal[1] = (VoxRgb){0.12, 0.86, 0.94};
            lang_pal[2] = (VoxRgb){0.46, 0.40, 1.00};
        }
        double phase = f->anim_time * 0.55;
        double along = fmin(span * 1.30, f->width * 0.46);
        double depth = fmin(reach * 0.84, f->height * 0.90);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, lang_pal, phase, fmin(0.52, 0.44 * k));

        double rim_a = fmin(span * 0.96, f->width * 0.42);
        double rim_d = reach * 0.34;
        paint_unified_wash(cr, ox, oy, rim_a, rim_d,
                           false, lang_pal, phase * 1.4 + 0.2, fmin(0.56, 0.48 * k));

    } else if (f->mode == VOX_MODE_WARNING) {
        VoxRgb warn[3] = {{1.0, 0.30, 0.36}, {1.0, 0.56, 0.22}, {0.98, 0.26, 0.52}};
        double along = fmin(span * 1.26, f->width * 0.46);
        double depth = fmin(reach * 0.84, f->height * 0.90);
        paint_unified_wash(cr, ox, oy, along, depth,
                           false, warn, f->anim_time * 0.30, fmin(0.52, 0.44 * k));
    }
}

void vox_render_waveform(
    cairo_t         *cr,
    double           w,
    double           h,
    VoxDisplayMode   mode,
    bool             edit_mode,
    double           anim_time,
    const double    *bar_values,
    size_t           bar_count,
    const VoxConfig *cfg,
    const VoxTheme  *theme
) {
    VoxRgb colors[3];
    if (edit_mode) {
        colors[0] = (VoxRgb){1.00, 0.72, 0.22};
        colors[1] = (VoxRgb){0.96, 0.36, 0.62};
        colors[2] = (VoxRgb){0.74, 0.42, 1.00};
    } else {
        vox_render_resolve_palette(cfg, theme, colors);
    }

    if (mode == VOX_MODE_TRANSCRIBING) {
        double mid_y = h * 0.5;
        double phase = anim_time * 0.52;

        /* Feathered horizontal linear gradient: fades smoothly to 0.00 alpha at both
         * left and right edges so the single ribbon melts seamlessly into the dark pill.
         */
        cairo_pattern_t *grad = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
        const double stops[] = { 0.00, 0.14, 0.34, 0.50, 0.66, 0.86, 1.00 };
        const double alphas[] = { 0.00, 0.42, 0.92, 1.00, 0.92, 0.42, 0.00 };
        for (size_t i = 0; i < 7; i++) {
            VoxRgb c = sample_cycle(colors, stops[i] * 0.88 - phase);
            cairo_pattern_add_color_stop_rgba(grad, stops[i], c.r, c.g, c.b, alphas[i]);
        }

        /* ONE single silky flowing wave (feathered halo + crisp 2.5px luminous core). */
        cairo_pattern_t *halo = cairo_pattern_create_linear(0.0, 0.0, w, 0.0);
        for (size_t i = 0; i < 7; i++) {
            VoxRgb c = sample_cycle(colors, stops[i] * 0.88 - phase);
            cairo_pattern_add_color_stop_rgba(halo, stops[i], c.r, c.g, c.b, alphas[i] * 0.22);
        }

        const int pts = 72;
        cairo_new_path(cr);
        for (int i = 0; i <= pts; i++) {
            double u   = (double)i / (double)pts;
            double x   = u * w;
            double env = sin(u * M_PI);
            double env_smooth = env * env; /* softer taper near the feathered ends */
            double y   = mid_y + sin(u * 13.5 - anim_time * 5.2) * 6.8 * (0.25 + 0.75 * env_smooth);
            if (i == 0) cairo_move_to(cr, x, y);
            else        cairo_line_to(cr, x, y);
        }

        cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
        cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
        cairo_set_source(cr, halo);
        cairo_set_line_width(cr, 7.5);
        cairo_stroke_preserve(cr);
        cairo_set_source(cr, grad);
        cairo_set_line_width(cr, 2.5);
        cairo_stroke(cr);
        cairo_pattern_destroy(halo);
        cairo_pattern_destroy(grad);

        /* Light, tight center cushion behind "Polishing"/"Transcribing" — keeps text crisp
         * without washing out or hiding the single flowing ribbon!
         */
        double rx = fmin(w * 0.28, 68.0);
        double ry = fmax(h * 0.56, 13.0);
        cairo_save(cr);
        cairo_translate(cr, w * 0.5, mid_y);
        cairo_scale(cr, rx, ry);
        cairo_pattern_t *scrim = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(scrim, 0.00, 0.03, 0.035, 0.05, 0.56);
        cairo_pattern_add_color_stop_rgba(scrim, 0.55, 0.03, 0.035, 0.05, 0.34);
        cairo_pattern_add_color_stop_rgba(scrim, 1.00, 0.03, 0.035, 0.05, 0.00);
        cairo_set_source(cr, scrim);
        cairo_paint(cr);
        cairo_pattern_destroy(scrim);
        cairo_restore(cr);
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

static void draw_centered_pango_text(
    cairo_t    *cr,
    const char *text,
    const char *font_str,
    double      x,
    double      cy,
    double      r,
    double      g,
    double      b,
    double      a,
    double     *width_out
) {
    if (!text || !*text || a <= 0.01) {
        if (width_out) *width_out = 0.0;
        return;
    }
    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *desc = pango_font_description_from_string(font_str);
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);
    pango_layout_set_text(layout, text, -1);

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    if (width_out) *width_out = (double)pw;

    cairo_move_to(cr, x, cy - (double)ph * 0.5);
    cairo_set_source_rgba(cr, r, g, b, a);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

void vox_render_lang_switch(
    cairo_t        *cr,
    double          w,
    double          h,
    const char     *from_code,
    const char     *to_code,
    const char     *to_name,
    double          progress,
    double          anim_time,
    bool            to_secondary,
    const VoxTheme *theme
) {
    (void)theme;
    double p  = clamp01(progress);
    double cy = h * 0.5;

    VoxRgb accent = to_secondary
        ? (VoxRgb){1.00, 0.36, 0.44}  /* luminous crimson-coral for TR / secondary */
        : (VoxRgb){0.34, 0.78, 1.00}; /* crisp ice-blue for EN / primary */

    /* Soft traveling horizontal sheen sweep during the transition */
    if (p < 0.98) {
        double sx = -w * 0.2 + (w * 1.4) * p;
        double sw = 56.0;
        double sa = sin(p * M_PI) * 0.22;
        cairo_save(cr);
        cairo_pattern_t *sh = cairo_pattern_create_linear(sx - sw, 0.0, sx + sw, 0.0);
        cairo_pattern_add_color_stop_rgba(sh, 0.0, accent.r, accent.g, accent.b, 0.0);
        cairo_pattern_add_color_stop_rgba(sh, 0.5, accent.r, accent.g, accent.b, sa);
        cairo_pattern_add_color_stop_rgba(sh, 1.0, accent.r, accent.g, accent.b, 0.0);
        cairo_set_source(cr, sh);
        cairo_paint(cr);
        cairo_pattern_destroy(sh);
        cairo_restore(cr);
    }

    /* Uppercase 2-letter codes for the kinetic slot roller (EN / TR) */
    g_autofree char *u_from = g_utf8_strup(from_code ? from_code : "", -1);
    g_autofree char *u_to   = g_utf8_strup(to_code   ? to_code   : "EN", -1);
    const char      *name   = (to_name && *to_name) ? to_name : u_to;

    /* Measure target width so the entire [ ● EN · English ] group stays dead-centered! */
    PangoLayout *ml = pango_cairo_create_layout(cr);
    PangoFontDescription *fd_code = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans Semi-Bold 11");
    pango_layout_set_font_description(ml, fd_code);
    pango_layout_set_text(ml, u_to, -1);
    int code_w = 0, code_h = 0;
    pango_layout_get_pixel_size(ml, &code_w, &code_h);
    pango_font_description_free(fd_code);

    PangoFontDescription *fd_name = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans Medium 11");
    pango_layout_set_font_description(ml, fd_name);
    pango_layout_set_text(ml, name, -1);
    int name_w = 0, name_h = 0;
    pango_layout_get_pixel_size(ml, &name_w, &name_h);
    pango_font_description_free(fd_name);
    g_object_unref(ml);

    double dot_w   = 10.0;
    double pill_bw = fmax(30.0, (double)code_w + 14.0);
    double sep_w   = 16.0;
    double total_w = dot_w + 10.0 + pill_bw + sep_w + (double)name_w;
    double start_x = (w - total_w) * 0.5;

    /* 1. Soft glowing language indicator dot */
    double dot_cx = start_x + dot_w * 0.5;
    double pulse  = 0.85 + 0.15 * sin(anim_time * 5.0);
    cairo_save(cr);
    cairo_pattern_t *dg = cairo_pattern_create_radial(dot_cx, cy, 0.0, dot_cx, cy, 10.0);
    cairo_pattern_add_color_stop_rgba(dg, 0.0, accent.r, accent.g, accent.b, 0.55 * pulse);
    cairo_pattern_add_color_stop_rgba(dg, 1.0, accent.r, accent.g, accent.b, 0.00);
    cairo_set_source(cr, dg);
    cairo_arc(cr, dot_cx, cy, 10.0, 0.0, 2.0 * M_PI);
    cairo_fill(cr);
    cairo_pattern_destroy(dg);
    cairo_set_source_rgba(cr, accent.r, accent.g, accent.b, 1.0);
    cairo_arc(cr, dot_cx, cy, 3.6, 0.0, 2.0 * M_PI);
    cairo_fill(cr);
    cairo_restore(cr);

    /* 2. Luminous tinted capsule + vertical drum-roll flip for EN <-> TR */
    double bx = start_x + dot_w + 10.0;
    double bh = 22.0;
    double by = cy - bh * 0.5;
    cairo_save(cr);
    draw_rounded_rect(cr, bx, by, pill_bw, bh, bh * 0.5);
    cairo_set_source_rgba(cr, accent.r, accent.g, accent.b, 0.18);
    cairo_fill(cr);

    /* Clip inside the badge so the vertical slot roller slides cleanly out & in! */
    draw_rounded_rect(cr, bx, by, pill_bw, bh, bh * 0.5);
    cairo_clip(cr);

    double code_x = bx + (pill_bw - (double)code_w) * 0.5;
    if (*u_from && g_strcmp0(u_from, u_to) != 0 && p < 0.85) {
        double out_a = clamp01(1.0 - p * 1.45);
        double out_y = cy - 16.0 * p;
        draw_centered_pango_text(
            cr, u_from, "Adwaita Sans, Fira Sans, Noto Sans Semi-Bold 11",
            code_x, out_y, 0.90, 0.94, 0.96, out_a * 0.85, NULL
        );
    }
    double in_y = cy + 16.0 * (1.0 - p);
    draw_centered_pango_text(
        cr, u_to, "Adwaita Sans, Fira Sans, Noto Sans Semi-Bold 11",
        code_x, in_y, accent.r * 0.55 + 0.45, accent.g * 0.55 + 0.45, accent.b * 0.55 + 0.45,
        clamp01(p * 1.35), NULL
    );
    cairo_restore(cr);

    /* 3. Quiet dot separator + rolling full language name (English / Türkçe) */
    double sx_dot = bx + pill_bw + sep_w * 0.5;
    cairo_set_source_rgba(cr, 0.85, 0.89, 0.90, 0.35 * clamp01(p * 1.4));
    cairo_arc(cr, sx_dot, cy, 1.5, 0.0, 2.0 * M_PI);
    cairo_fill(cr);

    double nx = bx + pill_bw + sep_w;
    double name_y = cy + 10.0 * (1.0 - p);
    draw_centered_pango_text(
        cr, name, "Adwaita Sans, Fira Sans, Noto Sans Medium 11",
        nx, name_y, 0.95, 0.97, 0.97, clamp01(p * 1.25), NULL
    );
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
    (void)anim_time;
    double clamped  = clamp01(frac);
    double mid_y    = h * 0.5;
    double active_w = w * clamped;

    /* Whisper-thin sleek hairline progress bar matching the dark smoked-glass pill. */
    cairo_set_source_rgba(cr, 1.0, 1.0, 1.0, 0.12);
    draw_rounded_rect(cr, 0.0, mid_y - 1.0, w, 2.0, 1.0);
    cairo_fill(cr);

    if (active_w > 2.0) {
        VoxRgb ac = (mode == VOX_MODE_WARNING) ? theme->error : saturate_rgb(theme->primary, 1.30);
        cairo_set_source_rgba(cr, ac.r, ac.g, ac.b, 0.85);
        draw_rounded_rect(cr, 0.0, mid_y - 1.0, active_w, 2.0, 1.0);
        cairo_fill(cr);
    }
}
