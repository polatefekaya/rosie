/* Linux PangoCairo Shelf-Packed Glyph Atlas Adapter for `RosieCaptionEngine`.
 *
 * Real-time DSP zero-allocation discipline on the 144 Hz animation hot path:
 *  - All word pools, spring physics, line wrapping, and paced word-waterfall live in the
 *    pure-C17 portable core (`src/core/rosie_caption.{h,c}`) with ZERO `malloc`/`free`.
 *  - All rasterized word glyphs pack into a SINGLE pre-allocated shelf atlas surface
 *    (`1024x768` logical px) allocated ONCE at startup — zero per-word surface alloc/free!
 *  - Uniform streaming mode (`VOX_CAP_STREAMING`) uses a pre-built `PangoFontDescription`
 *    directly (`pango_layout_set_text`) — zero markup escaping, zero `g_strdup_printf`,
 *    zero `pango_parse_markup`!
 *  - The readability mist uses a single pre-allocated `128x128` unit radial texture.
 */
#include "caption.h"

#include "core/rosie_caption.h"
#include "physics.h"

#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <string.h>

#define CAPTION_GAP_FROM_PILL 18.0
#define CAPTION_WORD_SPACE    8.0
#define CAPTION_LINE_GAP      6.0
#define WORD_SURF_PAD         4.0
#define ATLAS_LOGICAL_W       1024
#define ATLAS_LOGICAL_H       768
#define ATLAS_GUTTER          2
#define CAPTION_MIST_TEX_SIZE 128

typedef struct {
    uint32_t gen;
    double   ax;
    double   ay;
    double   aw;
    double   ah;
} AtlasSlot;

struct VoxCaption {
    RosieCaptionEngine    eng;

    /* Pre-allocated Pango & Cairo resources (0 heap allocs during streaming!) */
    PangoFontDescription *font_desc;
    PangoFontDescription *stream_font_desc;
    cairo_surface_t      *atlas_surf;
    cairo_t              *atlas_cr;
    PangoLayout          *layout;
    double                atlas_scale;
    int                   atlas_pen_x;
    int                   atlas_pen_y;
    int                   atlas_row_h;
    AtlasSlot             slots[ROSIE_CAP_POOL_WORDS];

    cairo_surface_t      *mist_surf;
    VoxExpressiveMode     expr_mode;
    double                expr_min_px;
    double                expr_max_px;
    double                expr_curve;
    double                tint_r;
    double                tint_g;
    double                tint_b;
};

static RosieCaptionMode to_core_mode(VoxCaptionMode m) {
    switch (m) {
        case VOX_CAP_KINETIC:   return ROSIE_CAP_KINETIC;
        case VOX_CAP_SETTLING:  return ROSIE_CAP_SETTLING;
        case VOX_CAP_STREAMING: return ROSIE_CAP_STREAMING;
        case VOX_CAP_HIDDEN:
        default:                return ROSIE_CAP_HIDDEN;
    }
}

static RosieCaptionAlign to_core_align(VoxCaptionAlign a) {
    switch (a) {
        case VOX_CAP_ALIGN_LEFT:  return ROSIE_CAP_ALIGN_LEFT;
        case VOX_CAP_ALIGN_RIGHT: return ROSIE_CAP_ALIGN_RIGHT;
        case VOX_CAP_ALIGN_CENTER:
        default:                  return ROSIE_CAP_ALIGN_CENTER;
    }
}

static void atlas_reset_cursor(VoxCaption *cap) {
    cap->atlas_pen_x = ATLAS_GUTTER;
    cap->atlas_pen_y = ATLAS_GUTTER;
    cap->atlas_row_h = 0;
    memset(cap->slots, 0, sizeof(cap->slots));
}

static void ensure_atlas_surface(VoxCaption *cap, double dev_scale) {
    if (cap->atlas_surf && fabs(cap->atlas_scale - dev_scale) < 0.01) {
        return;
    }
    g_clear_object(&cap->layout);
    g_clear_pointer(&cap->atlas_cr, cairo_destroy);
    g_clear_pointer(&cap->atlas_surf, cairo_surface_destroy);

    int pw = (int)ceil((double)ATLAS_LOGICAL_W * dev_scale);
    int ph = (int)ceil((double)ATLAS_LOGICAL_H * dev_scale);
    cap->atlas_surf  = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, pw), MAX(1, ph));
    cairo_surface_set_device_scale(cap->atlas_surf, dev_scale, dev_scale);
    cap->atlas_cr    = cairo_create(cap->atlas_surf);
    cap->layout      = pango_cairo_create_layout(cap->atlas_cr);
    cap->atlas_scale = dev_scale;
    atlas_reset_cursor(cap);
    rosie_caption_mark_all_dirty(&cap->eng);
}

static void ensure_mist_surface(VoxCaption *cap) {
    if (cap->mist_surf) return;
    const int sz = CAPTION_MIST_TEX_SIZE;
    cap->mist_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, sz, sz);
    cairo_t *mcr = cairo_create(cap->mist_surf);
    cairo_translate(mcr, (double)sz * 0.5, (double)sz * 0.5);
    cairo_scale(mcr, (double)sz * 0.5, (double)sz * 0.5);
    cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
    /* Keep peak alpha <= 0.68 so Hyprland's frosted pill blur (ignore_alpha=0.72) never blurs the mist. */
    cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.02, 0.03, 0.05, 0.68);
    cairo_pattern_add_color_stop_rgba(mist, 0.38, 0.02, 0.03, 0.05, 0.56);
    cairo_pattern_add_color_stop_rgba(mist, 0.70, 0.02, 0.03, 0.05, 0.24);
    cairo_pattern_add_color_stop_rgba(mist, 0.90, 0.02, 0.03, 0.05, 0.05);
    cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.02, 0.03, 0.05, 0.00);
    cairo_set_source(mcr, mist);
    cairo_paint(mcr);
    cairo_pattern_destroy(mist);
    cairo_destroy(mcr);
}

/* Expressive dictation markup builder (ONLY used in VOX_CAP_KINETIC when expressive != OFF). */
static char *build_kinetic_markup(const VoxCaption *cap, const RosieCapWord *w) {
    double min_px = cap ? cap->expr_min_px : 16.0;
    double max_px = cap ? cap->expr_max_px : 29.0;
    double curve  = cap ? cap->expr_curve  : 1.0;

    if (cap->expr_mode == VOX_EXPR_WORD) {
        double px = rosie_expressive_px(w->u_peak, min_px, max_px, curve);
        int size_pango = (int)lrint(px * 0.75 * 1024.0);
        int weight = rosie_expressive_weight(w->u_peak, curve);
        g_autofree char *esc = g_markup_escape_text(w->text, -1);
        return g_strdup_printf("<span size=\"%d\" weight=\"%d\">%s</span>", size_pango, weight, esc);
    }

    long nchars = g_utf8_strlen(w->text, -1);
    if (nchars <= 0) return g_strdup("");

    g_autoptr(GString) out = g_string_new(NULL);
    int cur_size = -1;
    int cur_weight = -1;
    long idx = 0;

    for (const char *p = w->text; *p; p = g_utf8_next_char(p), idx++) {
        const char *next = g_utf8_next_char(p);
        double t    = (nchars > 1) ? ((double)idx / (double)(nchars - 1)) : 0.5;
        double arch = sin(t * G_PI);
        double edge = (double)w->u_start * (1.0 - t) + (double)w->u_end * t;
        double u    = CLAMP(edge * (1.0 - 0.42 * arch) + (double)w->u_peak * (0.42 * arch), 0.0, 1.0);

        double px = rosie_expressive_px(u, min_px, max_px, curve);
        int size_pango = ((int)lrint(px * 0.75 * 2.0)) * 512;
        int weight = rosie_expressive_weight(u, curve);

        if (size_pango != cur_size || weight != cur_weight) {
            if (cur_size != -1) g_string_append(out, "</span>");
            g_string_append_printf(out, "<span size=\"%d\" weight=\"%d\">", size_pango, weight);
            cur_size   = size_pango;
            cur_weight = weight;
        }
        g_autofree char *esc = g_markup_escape_text(p, (gssize)(next - p));
        g_string_append(out, esc);
    }
    if (cur_size != -1) g_string_append(out, "</span>");
    return g_string_free(g_steal_pointer(&out), FALSE);
}

VoxCaption *vox_caption_new(void) {
    VoxCaption *cap = g_new0(VoxCaption, 1);
    rosie_caption_init(&cap->eng);
    cap->font_desc = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans 14");
    cap->stream_font_desc = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans 14");
    pango_font_description_set_size(cap->stream_font_desc, 14848); /* exact 14.5pt */
    pango_font_description_set_weight(cap->stream_font_desc, PANGO_WEIGHT_MEDIUM);
    cap->expr_mode   = VOX_EXPR_CHAR;
    cap->expr_min_px = 16.0;
    cap->expr_max_px = 29.0;
    cap->expr_curve  = 1.0;
    cap->tint_r      = 0.96;
    cap->tint_g      = 0.97;
    cap->tint_b      = 0.97;

    /* Pre-allocate atlas & mist ONCE at startup + warm Fontconfig/FreeType Medium face
     * so the very first streamed word renders with ZERO cold-font stall and ZERO mallocs! */
    ensure_atlas_surface(cap, 1.0);
    ensure_mist_surface(cap);
    pango_layout_set_font_description(cap->layout, cap->stream_font_desc);
    pango_layout_set_text(cap->layout, "Rosie", -1);
    int warm_w = 0, warm_h = 0;
    pango_layout_get_pixel_size(cap->layout, &warm_w, &warm_h);
    return cap;
}

void vox_caption_free(VoxCaption *cap) {
    if (!cap) return;
    g_clear_object(&cap->layout);
    g_clear_pointer(&cap->atlas_cr, cairo_destroy);
    g_clear_pointer(&cap->atlas_surf, cairo_surface_destroy);
    g_clear_pointer(&cap->font_desc, pango_font_description_free);
    g_clear_pointer(&cap->stream_font_desc, pango_font_description_free);
    g_clear_pointer(&cap->mist_surf, cairo_surface_destroy);
    g_free(cap);
}

void vox_caption_clear(VoxCaption *cap) {
    if (!cap) return;
    rosie_caption_clear(&cap->eng);
    /* O(1) shelf pointer reset (ZERO memory clear, ZERO free!) */
    atlas_reset_cursor(cap);
}

void vox_caption_set_limits(VoxCaption *cap, int max_words, int max_lines) {
    if (!cap) return;
    rosie_caption_set_limits(
        &cap->eng,
        (max_words > 0) ? (size_t)max_words : 0u,
        (max_lines > 0) ? (size_t)max_lines : 0u
    );
}

void vox_caption_set_tint(VoxCaption *cap, double r, double g, double b) {
    if (!cap) return;
    r = CLAMP(r, 0.0, 1.0);
    g = CLAMP(g, 0.0, 1.0);
    b = CLAMP(b, 0.0, 1.0);
    if (fabs(cap->tint_r - r) < 0.01 &&
        fabs(cap->tint_g - g) < 0.01 &&
        fabs(cap->tint_b - b) < 0.01) {
        return;
    }
    cap->tint_r = r;
    cap->tint_g = g;
    cap->tint_b = b;
    atlas_reset_cursor(cap);
    rosie_caption_mark_all_dirty(&cap->eng);
}

bool vox_caption_get_bounds(const VoxCaption *cap, double *top_y_out, double *height_out) {
    return cap && rosie_caption_get_bounds(&cap->eng, top_y_out, height_out);
}

void vox_caption_set_mapping(VoxCaption *cap, double min_px, double max_px, double curve) {
    if (!cap) return;
    if (fabs(cap->expr_min_px - min_px) < 0.01 &&
        fabs(cap->expr_max_px - max_px) < 0.01 &&
        fabs(cap->expr_curve  - curve)  < 0.01) {
        return;
    }
    cap->expr_min_px = min_px;
    cap->expr_max_px = max_px;
    cap->expr_curve  = curve;
    atlas_reset_cursor(cap);
    rosie_caption_mark_all_dirty(&cap->eng);
}

void vox_caption_set_mode(VoxCaption *cap, VoxCaptionMode mode) {
    if (!cap) return;
    RosieCaptionMode cm = to_core_mode(mode);
    if (cap->eng.mode != cm) {
        atlas_reset_cursor(cap);
    }
    rosie_caption_set_mode(&cap->eng, cm);
}

bool vox_caption_has_text(const VoxCaption *cap) {
    return cap && rosie_caption_has_text(&cap->eng);
}

void vox_caption_set_kinetic(
    VoxCaption                *cap,
    const VoxCaptionWordInput *words,
    size_t                     count,
    VoxExpressiveMode          expr_mode
) {
    if (!cap) return;
    bool style_changed = (cap->expr_mode != expr_mode || cap->eng.mode != ROSIE_CAP_KINETIC);
    cap->expr_mode = expr_mode;
    if (style_changed) atlas_reset_cursor(cap);

    RosieCaptionWordIn stack_in[ROSIE_CAP_POOL_WORDS];
    size_t offset = (count > ROSIE_CAP_POOL_WORDS) ? (count - ROSIE_CAP_POOL_WORDS) : 0u;
    size_t n = count - offset;
    for (size_t i = 0u; i < n; i++) {
        stack_in[i].text    = words[offset + i].text;
        stack_in[i].u_start = words[offset + i].u_start;
        stack_in[i].u_peak  = words[offset + i].u_peak;
        stack_in[i].u_end   = words[offset + i].u_end;
    }
    rosie_caption_set_kinetic(&cap->eng, stack_in, n, style_changed);
}

void vox_caption_set_plain(VoxCaption *cap, const char *utf8_text, VoxCaptionMode mode) {
    if (!cap || !utf8_text || !*utf8_text) return;
    RosieCaptionMode cm = to_core_mode(mode);
    if (cap->eng.mode != cm) atlas_reset_cursor(cap);
    rosie_caption_set_plain(&cap->eng, utf8_text, cm);
}

void vox_caption_waterfall_set(VoxCaption *cap, const char *utf8_text, bool streaming) {
    if (!cap) return;
    size_t prev_count = cap->eng.word_count;
    rosie_caption_waterfall_set(&cap->eng, utf8_text, streaming);
    if (cap->eng.word_count == 0u && prev_count > 0u) {
        atlas_reset_cursor(cap);
    }
}

bool vox_caption_waterfall_step(VoxCaption *cap, double dt) {
    return cap && rosie_caption_waterfall_step(&cap->eng, dt);
}

const char *vox_caption_waterfall_target(const VoxCaption *cap) {
    return cap ? cap->eng.wf_target : "";
}

void vox_caption_step(VoxCaption *cap, double dt) {
    if (!cap) return;
    rosie_caption_step(&cap->eng, dt);
}

/* Pack & rasterize a dirty word into the pre-allocated shelf atlas (ZERO surface malloc/free!). */
static bool rasterize_word_into_atlas(VoxCaption *cap, size_t idx) {
    RosieCapWord *w = &cap->eng.words[idx];
    AtlasSlot    *s = &cap->slots[idx];

    if (!w->dirty && s->gen == w->content_gen && s->aw > 0.0) {
        return true;
    }

    PangoLayout *layout = cap->layout;
    pango_layout_set_attributes(layout, NULL);

    if (cap->eng.mode == ROSIE_CAP_STREAMING || cap->expr_mode == VOX_EXPR_OFF) {
        /* ZERO-ALLOC streaming path: direct font desc + raw text (NO markup parsing!) */
        pango_layout_set_font_description(layout, cap->stream_font_desc);
        pango_layout_set_text(layout, w->text, -1);
    } else {
        pango_layout_set_font_description(layout, cap->font_desc);
        g_autofree char *markup = build_kinetic_markup(cap, w);
        if (markup && pango_parse_markup(markup, -1, 0, NULL, NULL, NULL, NULL)) {
            pango_layout_set_markup(layout, markup, -1);
        } else {
            pango_layout_set_text(layout, w->text, -1);
        }
    }

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    w->width    = (double)MAX(1, pw);
    w->height   = (double)MAX(1, ph);
    w->baseline = (double)pango_layout_get_baseline(layout) / (double)PANGO_SCALE;

    int aw = (int)ceil(w->width  + WORD_SURF_PAD * 2.0);
    int ah = (int)ceil(w->height + WORD_SURF_PAD * 2.0);
    if (aw > ATLAS_LOGICAL_W - ATLAS_GUTTER * 2) aw = ATLAS_LOGICAL_W - ATLAS_GUTTER * 2;
    if (ah > ATLAS_LOGICAL_H - ATLAS_GUTTER * 2) ah = ATLAS_LOGICAL_H - ATLAS_GUTTER * 2;

    if (cap->atlas_pen_x + aw + ATLAS_GUTTER > ATLAS_LOGICAL_W) {
        cap->atlas_pen_x = ATLAS_GUTTER;
        cap->atlas_pen_y += cap->atlas_row_h + ATLAS_GUTTER;
        cap->atlas_row_h = 0;
    }
    if (cap->atlas_pen_y + ah + ATLAS_GUTTER > ATLAS_LOGICAL_H) {
        /* Atlas shelf wrapped (after ~250+ unique words): caller will repack active words cleanly */
        return false;
    }

    int ax = cap->atlas_pen_x;
    int ay = cap->atlas_pen_y;
    cap->atlas_pen_x += aw + ATLAS_GUTTER;
    if (ah > cap->atlas_row_h) cap->atlas_row_h = ah;

    /* Clear ONLY this slot's exact rectangle in the atlas, then paint drop shadow + glyphs. */
    cairo_t *acr = cap->atlas_cr;
    cairo_save(acr);
    cairo_set_operator(acr, CAIRO_OPERATOR_CLEAR);
    cairo_rectangle(acr, (double)(ax - 1), (double)(ay - 1), (double)(aw + 2), (double)(ah + 2));
    cairo_fill(acr);

    cairo_set_operator(acr, CAIRO_OPERATOR_OVER);
    cairo_rectangle(acr, (double)ax, (double)ay, (double)aw, (double)ah);
    cairo_clip(acr);

    cairo_move_to(acr, (double)ax + WORD_SURF_PAD, (double)ay + WORD_SURF_PAD + 2.0);
    cairo_set_source_rgba(acr, 0.0, 0.0, 0.0, 0.72);
    pango_cairo_show_layout(acr, layout);

    cairo_move_to(acr, (double)ax + WORD_SURF_PAD, (double)ay + WORD_SURF_PAD);
    cairo_set_source_rgba(acr, cap->tint_r, cap->tint_g, cap->tint_b, 1.0);
    pango_cairo_show_layout(acr, layout);
    cairo_restore(acr);

    s->gen = w->content_gen;
    s->ax  = (double)ax;
    s->ay  = (double)ay;
    s->aw  = (double)aw;
    s->ah  = (double)ah;
    w->dirty = false;
    return true;
}

static void paint_readability_mist(
    VoxCaption *cap,
    cairo_t    *cr,
    double      cx,
    double      cy,
    double      rx,
    double      ry,
    double      alpha
) {
    ensure_mist_surface(cap);
    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)CAPTION_MIST_TEX_SIZE,
                    (ry * 2.0) / (double)CAPTION_MIST_TEX_SIZE);
    cairo_set_source_surface(cr, cap->mist_surf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

void vox_caption_draw(
    VoxCaption     *cap,
    cairo_t        *cr,
    double          anchor_x,
    double          anchor_y,
    double          max_width,
    bool            place_above,
    VoxCaptionAlign align
) {
    if (!cap || cap->eng.word_count == 0u) return;
    double global_a = CLAMP(cap->eng.mode_alpha.value, 0.0, 1.0);
    if (global_a <= 0.01) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));
    ensure_atlas_surface(cap, dev_scale);

    size_t n = cap->eng.word_count;
    bool need_repack = false;
    for (size_t i = 0u; i < n; i++) {
        if (!rasterize_word_into_atlas(cap, i)) {
            need_repack = true;
            break;
        }
    }
    if (need_repack) {
        atlas_reset_cursor(cap);
        for (size_t i = 0u; i < n; i++) {
            cap->eng.words[i].dirty = true;
            (void)rasterize_word_into_atlas(cap, i);
        }
    }

    /* Run portable pure-C17 zero-alloc line wrap, mist, and x/y glide physics */
    rosie_caption_layout(
        &cap->eng, anchor_x, anchor_y, max_width,
        CAPTION_WORD_SPACE, CAPTION_LINE_GAP, CAPTION_GAP_FROM_PILL,
        place_above, to_core_align(align)
    );
    if (cap->eng.line_count <= cap->eng.first_line) return;

    double rx = fmax(80.0, cap->eng.mist_w.value * 0.68 + 64.0);
    double ry = fmax(28.0, cap->eng.mist_h.value * 0.92 + 34.0);
    if (ry > cap->eng.mist_cy.value - 4.0) ry = fmax(24.0, cap->eng.mist_cy.value - 4.0);
    paint_readability_mist(cap, cr, cap->eng.mist_cx.value, cap->eng.mist_cy.value, rx, ry, global_a);

    /* Fast single-atlas sub-rect blit for every visible word — ZERO per-word surface objects! */
    for (size_t li = cap->eng.first_line; li < cap->eng.line_count; li++) {
        const RosieCapLine *ln = &cap->eng.lines[li];
        for (size_t wi = ln->start; wi < ln->end; wi++) {
            const RosieCapWord *w = &cap->eng.words[wi];
            const AtlasSlot    *s = &cap->slots[wi];
            if (s->aw <= 0.0 || s->ah <= 0.0) continue;

            double wa = CLAMP(w->alpha.value, 0.0, 1.0) * global_a;
            double vol_opacity = (cap->eng.mode == ROSIE_CAP_KINETIC && cap->expr_mode != VOX_EXPR_OFF)
                ? (0.76 + 0.24 * (double)w->u_peak)
                : 1.0;
            wa *= vol_opacity;
            if (wa <= 0.005) continue;

            double sc = CLAMP(w->pop.value, 0.5, 1.15);
            double draw_x = w->x_pos.value;
            double draw_y = w->y_pos.value + w->y_off.value;
            bool is_scaling = (fabs(sc - 1.0) > 0.002);
            bool is_subpixel = is_scaling ||
                               fabs(draw_x - round(draw_x)) > 0.01 ||
                               fabs(draw_y - round(draw_y)) > 0.01;

            cairo_save(cr);
            if (is_scaling) {
                double piv_x = draw_x + w->width * 0.5;
                double piv_y = draw_y + w->baseline;
                cairo_translate(cr, piv_x, piv_y);
                cairo_scale(cr, sc, sc);
                cairo_translate(cr, -w->width * 0.5 - WORD_SURF_PAD, -w->baseline - WORD_SURF_PAD);
            } else {
                cairo_translate(cr, draw_x - WORD_SURF_PAD, draw_y - WORD_SURF_PAD);
            }
            cairo_rectangle(cr, 0.0, 0.0, s->aw, s->ah);
            cairo_clip(cr);
            cairo_set_source_surface(cr, cap->atlas_surf, -s->ax, -s->ay);
            cairo_pattern_set_filter(
                cairo_get_source(cr),
                is_subpixel ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_NEAREST
            );
            cairo_paint_with_alpha(cr, wa);
            cairo_restore(cr);
        }
    }
}
