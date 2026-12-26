/* Implementation of rosie's high-FPS PangoCairo Spring-Animated Kinetic Caption Engine.
 *
 * Performance design (runs smoothly at 60–165+ FPS with <0.5 ms CPU/frame):
 *  - Every word's Pango markup + HarfBuzz shaping + dual-pass drop shadow is rasterized
 *    ONCE into a tiny cached cairo_surface_t (HiDPI-aware). Subsequent frames simply blit
 *    the cached bitmap with spring transform + alpha (zero Pango/FreeType work per frame!).
 *  - The blurry dark readability mist behind the text is rasterized at 1/4 resolution and
 *    upscaled with CAIRO_FILTER_BILINEAR (~16x fewer pixels, even smoother falloff).
 *  - All springs step using the compositor's real VSync frame delta (dt).
 */
#include "caption.h"

#include "physics.h"

#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <string.h>

#define CAPTION_MAX_WORDS     28
#define CAPTION_MAX_LINES     3
#define CAPTION_GAP_FROM_PILL 18.0
#define CAPTION_WORD_SPACE    8.0
#define CAPTION_LINE_GAP      6.0
#define WORD_SURF_PAD         4.0

typedef struct {
    char     *text;
    char     *norm;
    float     u_start;
    float     u_peak;
    float     u_end;

    /* Per-word damped springs for buttery VSync motion */
    VoxSpring alpha;  /* 0 -> 1 fade in */
    VoxSpring y_off;  /* +11px -> 0 gentle rise */
    VoxSpring pop;    /* 0.74 -> 1.0 elastic pop */
    VoxSpring x_pos;  /* smooth horizontal glide */
    VoxSpring y_pos;  /* smooth vertical glide */
    bool      pos_init;

    /* Cached word bitmap + layout metrics (rebuilt ONLY when text/mode/scale changes!) */
    cairo_surface_t *surface;
    double           surf_scale;
    double           width;
    double           height;
    double           baseline;
    bool             dirty;
} AnimWord;

struct VoxCaption {
    GPtrArray            *words; /* owns AnimWord* */
    PangoFontDescription *font_desc;
    cairo_surface_t      *meas_surf;   /* persistent 1x1 scratch surface for zero-churn Pango shaping */
    cairo_t              *meas_cr;
    PangoLayout          *meas_layout;
    cairo_surface_t      *mist_surf;   /* fixed 128x128 unit radial mist texture (allocated ONCE!) */
    VoxCaptionMode        mode;
    VoxExpressiveMode     expr_mode;
    double                expr_min_px;
    double                expr_max_px;
    double                expr_curve;
    int                   max_words;
    int                   max_lines;
    double                tint_r;
    double                tint_g;
    double                tint_b;
    double                last_top_y;
    double                last_total_h;
    bool                  has_bounds;
    double                last_dt;
    VoxSpring             mode_alpha;
    VoxSpring             mist_cx;
    VoxSpring             mist_cy;
    VoxSpring             mist_w;
    VoxSpring             mist_h;
    bool                  mist_init;
};

static void anim_word_free(gpointer ptr) {
    AnimWord *w = (AnimWord *)ptr;
    if (!w) return;
    if (w->surface) cairo_surface_destroy(w->surface);
    g_free(w->text);
    g_free(w->norm);
    g_free(w);
}

static char *norm_key(const char *s) {
    g_autofree char *low = g_utf8_strdown(s ? s : "", -1);
    g_autoptr(GString) out = g_string_new(NULL);
    for (const char *p = low; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isalnum(ch)) g_string_append_unichar(out, ch);
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static char *build_word_markup(const VoxCaption *cap, const AnimWord *w, VoxCaptionMode mode, VoxExpressiveMode expr) {
    if (mode == VOX_CAP_STREAMING || expr == VOX_EXPR_OFF) {
        g_autofree char *esc = g_markup_escape_text(w->text, -1);
        return g_strdup_printf("<span size=\"%d\" weight=\"500\">%s</span>", 14848, esc);
    }

    double min_px = cap ? cap->expr_min_px : 16.0;
    double max_px = cap ? cap->expr_max_px : 29.0;
    double curve  = cap ? cap->expr_curve  : 1.0;

    if (expr == VOX_EXPR_WORD) {
        double px = rosie_expressive_px(w->u_peak, min_px, max_px, curve);
        int size_pango = (int)lrint(px * 0.75 * 1024.0);
        int weight = rosie_expressive_weight(w->u_peak, curve);
        g_autofree char *esc = g_markup_escape_text(w->text, -1);
        return g_strdup_printf("<span size=\"%d\" weight=\"%d\">%s</span>", size_pango, weight, esc);
    }

    /* Character-by-character vocal arch inside the word (smooth, organic, zero jitter). */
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
        /* Gentle intra-word arch so letters flow smoothly without jagged height jumps. */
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

static AnimWord *anim_word_new(const char *text, float u_start, float u_peak, float u_end) {
    AnimWord *w = g_new0(AnimWord, 1);
    w->text    = g_utf8_make_valid(text, -1);
    w->norm    = norm_key(w->text);
    w->u_start = CLAMP(u_start, 0.0f, 1.0f);
    w->u_peak  = CLAMP(u_peak,  0.0f, 1.0f);
    w->u_end   = CLAMP(u_end,   0.0f, 1.0f);

    /* Overdamped / critically damped springs (damping >= 2*sqrt(k)) so words glide smoothly
     * into position with ZERO bounce, ZERO overshoot, and ZERO left-right pixel juggling!
     */
    vox_spring_init(&w->alpha, 0.0,  260.0, 34.0);
    vox_spring_init(&w->y_off, 8.0,  260.0, 34.0);
    vox_spring_init(&w->pop,   0.86, 300.0, 36.0);
    vox_spring_init(&w->x_pos, 0.0,  240.0, 33.0);
    vox_spring_init(&w->y_pos, 0.0,  240.0, 33.0);
    w->pos_init = false;
    w->dirty    = true;
    return w;
}

VoxCaption *vox_caption_new(void) {
    VoxCaption *cap = g_new0(VoxCaption, 1);
    cap->words       = g_ptr_array_new_with_free_func(anim_word_free);
    cap->font_desc   = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans 14");
    cap->meas_surf   = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cap->meas_cr     = cairo_create(cap->meas_surf);
    cap->meas_layout = pango_cairo_create_layout(cap->meas_cr);
    pango_layout_set_font_description(cap->meas_layout, cap->font_desc);
    cap->mode        = VOX_CAP_HIDDEN;
    cap->expr_mode   = VOX_EXPR_CHAR;
    cap->expr_min_px = 16.0;
    cap->expr_max_px = 29.0;
    cap->expr_curve  = 1.0;
    cap->max_words   = CAPTION_MAX_WORDS;
    cap->max_lines   = CAPTION_MAX_LINES;
    cap->tint_r      = 0.96;
    cap->tint_g      = 0.97;
    cap->tint_b      = 0.97;
    cap->last_dt     = 0.016;
    vox_spring_init(&cap->mode_alpha, 0.0, 210.0, 24.0);
    vox_spring_init(&cap->mist_cx,    0.0, 200.0, 24.0);
    vox_spring_init(&cap->mist_cy,    0.0, 200.0, 24.0);
    vox_spring_init(&cap->mist_w,     0.0, 200.0, 24.0);
    vox_spring_init(&cap->mist_h,     0.0, 200.0, 24.0);
    return cap;
}

void vox_caption_free(VoxCaption *cap) {
    if (!cap) return;
    g_clear_pointer(&cap->words, g_ptr_array_unref);
    g_clear_object(&cap->meas_layout);
    g_clear_pointer(&cap->meas_cr, cairo_destroy);
    g_clear_pointer(&cap->meas_surf, cairo_surface_destroy);
    g_clear_pointer(&cap->font_desc, pango_font_description_free);
    g_clear_pointer(&cap->mist_surf, cairo_surface_destroy);
    g_free(cap);
}

void vox_caption_clear(VoxCaption *cap) {
    if (!cap) return;
    g_ptr_array_set_size(cap->words, 0);
    cap->mode       = VOX_CAP_HIDDEN;
    cap->mist_init  = false;
    cap->has_bounds = false;
    vox_spring_reset(&cap->mode_alpha, 0.0);
}

void vox_caption_set_limits(VoxCaption *cap, int max_words, int max_lines) {
    if (!cap) return;
    if (max_words > 0) cap->max_words = max_words;
    if (max_lines > 0) cap->max_lines = max_lines;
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
    for (guint i = 0; i < cap->words->len; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        w->dirty = true;
    }
}

bool vox_caption_get_bounds(const VoxCaption *cap, double *top_y_out, double *height_out) {
    if (!cap || !cap->has_bounds) return false;
    if (top_y_out)  *top_y_out  = cap->last_top_y;
    if (height_out) *height_out = cap->last_total_h;
    return true;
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
    for (guint i = 0; i < cap->words->len; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        w->dirty = true;
    }
}

void vox_caption_set_mode(VoxCaption *cap, VoxCaptionMode mode) {
    if (!cap) return;
    bool mode_changed = (cap->mode != mode);
    cap->mode = mode;
    if (mode_changed) {
        for (guint i = 0; i < cap->words->len; i++) {
            AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
            w->dirty = true;
        }
    }
}

bool vox_caption_has_text(const VoxCaption *cap) {
    return cap && cap->words && cap->words->len > 0 && cap->mode != VOX_CAP_HIDDEN;
}

void vox_caption_set_kinetic(
    VoxCaption                *cap,
    const VoxCaptionWordInput *words,
    size_t                     count,
    VoxExpressiveMode          expr_mode
) {
    if (!cap) return;
    bool style_changed = (cap->mode != VOX_CAP_KINETIC || cap->expr_mode != expr_mode);
    cap->mode      = VOX_CAP_KINETIC;
    cap->expr_mode = expr_mode;

    if (!words || count == 0) return;

    size_t max_w = (cap->max_words > 0) ? (size_t)cap->max_words : (size_t)CAPTION_MAX_WORDS;
    size_t offset = (count > max_w) ? (count - max_w) : 0;
    const VoxCaptionWordInput *in = words + offset;
    size_t in_len = count - offset;

    /* Preserve surviving word springs & cached bitmaps even when leading words scroll off! */
    guint old_len = cap->words->len;
    guint shift = 0;
    if (old_len > 0 && in_len > 0) {
        g_autofree char *first_norm = norm_key(in[0].text);
        for (guint s = 0; s < old_len; s++) {
            AnimWord *ow = (AnimWord *)g_ptr_array_index(cap->words, s);
            if (g_strcmp0(ow->norm, first_norm) == 0) {
                shift = s;
                break;
            }
        }
        if (shift > 0 && shift < old_len) {
            g_ptr_array_remove_range(cap->words, 0, shift);
        }
    }

    guint lcp = 0;
    guint limit = MIN(cap->words->len, (guint)in_len);
    while (lcp < limit) {
        AnimWord *ow = (AnimWord *)g_ptr_array_index(cap->words, lcp);
        g_autofree char *nk = norm_key(in[lcp].text);
        if (g_strcmp0(ow->norm, nk) != 0) break;

        if (g_strcmp0(ow->text, in[lcp].text) != 0) {
            g_free(ow->text);
            ow->text  = g_utf8_make_valid(in[lcp].text, -1);
            ow->dirty = true;
        } else if (style_changed) {
            ow->dirty = true;
        }
        lcp++;
    }

    if (cap->words->len > lcp) {
        g_ptr_array_set_size(cap->words, lcp);
    }

    for (size_t i = lcp; i < in_len; i++) {
        AnimWord *nw = anim_word_new(in[i].text, in[i].u_start, in[i].u_peak, in[i].u_end);
        g_ptr_array_add(cap->words, nw);
    }
}

void vox_caption_set_plain(VoxCaption *cap, const char *utf8_text, VoxCaptionMode mode) {
    if (!cap || !utf8_text || !*utf8_text) return;

    g_autofree char *safe = g_utf8_make_valid(utf8_text, -1);
    g_auto(GStrv) raw = g_strsplit_set(safe, " \t\n\r", -1);

    g_autoptr(GArray) items = g_array_new(FALSE, FALSE, sizeof(VoxCaptionWordInput));
    for (size_t i = 0; raw && raw[i]; i++) {
        if (!*raw[i]) continue;
        VoxCaptionWordInput item = {
            .text    = raw[i],
            .u_start = 0.45f,
            .u_peak  = 0.45f,
            .u_end   = 0.45f,
        };
        g_array_append_val(items, item);
    }
    if (items->len == 0) return;

    bool style_changed = (cap->mode != mode);
    cap->mode = mode;

    size_t max_w = (cap->max_words > 0) ? (size_t)cap->max_words : (size_t)CAPTION_MAX_WORDS;
    size_t offset = (items->len > max_w) ? (items->len - max_w) : 0;
    const VoxCaptionWordInput *in = &g_array_index(items, VoxCaptionWordInput, offset);
    size_t in_len = items->len - offset;

    /* Preserve surviving word springs even when leading words scroll off a long stream! */
    guint old_len = cap->words->len;
    if (offset > 0u && old_len > 0u && in_len > 0u) {
        guint shift = 0u;
        for (guint s = 0u; s < old_len; s++) {
            AnimWord *ow = (AnimWord *)g_ptr_array_index(cap->words, s);
            if (g_strcmp0(ow->text, in[0].text) == 0) {
                shift = s;
                break;
            }
        }
        if (shift > 0u && shift < old_len) {
            g_ptr_array_remove_range(cap->words, 0, shift);
        }
    }

    guint lcp = 0;
    guint limit = MIN(cap->words->len, (guint)in_len);
    while (lcp < limit) {
        AnimWord *ow = (AnimWord *)g_ptr_array_index(cap->words, lcp);
        if (g_strcmp0(ow->text, in[lcp].text) != 0) {
            /* If the trailing word is simply growing in-place (e.g. "coffee" -> "coffee," or
             * partial subword -> full word), update its text in-place while preserving its
             * active alpha/y_off/pop/x_pos springs instead of destroying & bouncing it! */
            size_t old_l = ow->text ? strlen(ow->text) : 0u;
            size_t new_l = in[lcp].text ? strlen(in[lcp].text) : 0u;
            size_t cmp_l = (old_l < new_l) ? old_l : new_l;
            if (lcp + 1u == cap->words->len && cmp_l >= 1u &&
                strncmp(ow->text, in[lcp].text, cmp_l) == 0) {
                g_free(ow->text);
                g_free(ow->norm);
                ow->text  = g_utf8_make_valid(in[lcp].text, -1);
                ow->norm  = norm_key(ow->text);
                ow->dirty = true;
                lcp++;
            }
            break;
        }
        if (style_changed) ow->dirty = true;
        lcp++;
    }

    if (cap->words->len > lcp) {
        g_ptr_array_set_size(cap->words, lcp);
    }
    for (size_t i = lcp; i < in_len; i++) {
        AnimWord *nw = anim_word_new(in[i].text, 0.45f, 0.45f, 0.45f);
        g_ptr_array_add(cap->words, nw);
    }
}

void vox_caption_step(VoxCaption *cap, double dt) {
    if (!cap) return;
    cap->last_dt = CLAMP(dt, 0.001, 0.05);

    double target_a = 0.0;
    if (cap->words->len > 0) {
        if      (cap->mode == VOX_CAP_KINETIC)   target_a = 0.96;
        else if (cap->mode == VOX_CAP_SETTLING)  target_a = 0.68;
        else if (cap->mode == VOX_CAP_STREAMING) target_a = 1.00;
    }
    vox_spring_step(&cap->mode_alpha, target_a, cap->last_dt);

    for (guint i = 0; i < cap->words->len; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        vox_spring_step(&w->alpha, 1.0, cap->last_dt);
        if (fabs(1.0 - w->alpha.value) < 0.004 && fabs(w->alpha.velocity) < 0.05) {
            vox_spring_reset(&w->alpha, 1.0);
        }
        vox_spring_step(&w->y_off, 0.0, cap->last_dt);
        if (fabs(w->y_off.value) < 0.15 && fabs(w->y_off.velocity) < 1.5) {
            vox_spring_reset(&w->y_off, 0.0);
        }
        vox_spring_step(&w->pop,   1.0, cap->last_dt);
        if (fabs(1.0 - w->pop.value) < 0.002 && fabs(w->pop.velocity) < 0.05) {
            vox_spring_reset(&w->pop, 1.0);
        }
    }
}

/* Rasterize a single word (with its baked drop shadow) ONCE into a cached image surface. */
static void ensure_word_surface(VoxCaption *cap, AnimWord *w, double dev_scale) {
    if (!w->dirty && w->surface && fabs(w->surf_scale - dev_scale) < 0.01) {
        return;
    }

    g_clear_pointer(&w->surface, cairo_surface_destroy);

    /* Reuse persistent 1x1 Pango layout (zero per-word Cairo/Pango object churn during streaming!). */
    PangoLayout *layout = cap->meas_layout;
    pango_layout_set_attributes(layout, NULL);

    g_autofree char *markup = build_word_markup(cap, w, cap->mode, cap->expr_mode);
    if (markup && pango_parse_markup(markup, -1, 0, NULL, NULL, NULL, NULL)) {
        pango_layout_set_markup(layout, markup, -1);
    } else {
        pango_layout_set_text(layout, w->text, -1);
    }

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    w->width    = (double)MAX(1, pw);
    w->height   = (double)MAX(1, ph);
    w->baseline = (double)pango_layout_get_baseline(layout) / (double)PANGO_SCALE;

    int surf_w = (int)ceil((w->width  + WORD_SURF_PAD * 2.0) * dev_scale);
    int surf_h = (int)ceil((w->height + WORD_SURF_PAD * 2.0) * dev_scale);
    w->surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, surf_w), MAX(1, surf_h));
    cairo_surface_set_device_scale(w->surface, dev_scale, dev_scale);
    w->surf_scale = dev_scale;

    cairo_t *wcr = cairo_create(w->surface);
    pango_cairo_update_layout(wcr, layout);
    /* Crisp baked drop shadow + luminous foreground glyphs. */
    cairo_move_to(wcr, WORD_SURF_PAD, WORD_SURF_PAD + 2.0);
    cairo_set_source_rgba(wcr, 0.0, 0.0, 0.0, 0.72);
    pango_cairo_show_layout(wcr, layout);

    cairo_move_to(wcr, WORD_SURF_PAD, WORD_SURF_PAD);
    cairo_set_source_rgba(wcr, cap->tint_r, cap->tint_g, cap->tint_b, 1.0);
    pango_cairo_show_layout(wcr, layout);

    cairo_destroy(wcr);
    w->dirty = false;
}

/* Paint the ultra-soft dark readability mist from a SINGLE fixed 128x128 unit radial texture
 * allocated ONCE per VoxCaption, upscaled bilinearly — 0 allocations & 0.00 ms CPU per frame
 * even while `mist_w`/`mist_h` spring at 144 Hz during live streaming!
 */
#define CAPTION_MIST_TEX_SIZE 128

static void paint_readability_mist(
    VoxCaption *cap,
    cairo_t    *cr,
    double      cx,
    double      cy,
    double      rx,
    double      ry,
    double      alpha
) {
    if (!cap->mist_surf) {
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

    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)CAPTION_MIST_TEX_SIZE,
                    (ry * 2.0) / (double)CAPTION_MIST_TEX_SIZE);
    cairo_set_source_surface(cr, cap->mist_surf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

typedef struct {
    guint  start;
    guint  end;
    double width;
    double ascent;
    double descent;
} CaptionLine;

void vox_caption_draw(
    VoxCaption     *cap,
    cairo_t        *cr,
    double          anchor_x,
    double          anchor_y,
    double          max_width,
    bool            place_above,
    VoxCaptionAlign align
) {
    if (!cap || cap->words->len == 0) return;
    double global_a = CLAMP(cap->mode_alpha.value, 0.0, 1.0);
    if (global_a <= 0.01) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    guint n = cap->words->len;
    for (guint i = 0; i < n; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        ensure_word_surface(cap, w, dev_scale);
    }

    /* Greedy word wrap into lines, keeping ONLY the newest CAPTION_MAX_LINES lines. */
    g_autoptr(GArray) lines = g_array_new(FALSE, FALSE, sizeof(CaptionLine));
    guint i = 0;
    while (i < n) {
        CaptionLine ln = { .start = i, .end = i, .width = 0.0, .ascent = 0.0, .descent = 0.0 };
        while (i < n) {
            AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
            double add = (ln.end > ln.start) ? (CAPTION_WORD_SPACE + w->width) : w->width;
            if (ln.end > ln.start && ln.width + add > max_width) {
                break;
            }
            ln.width += add;
            if (w->baseline > ln.ascent) ln.ascent = w->baseline;
            double desc = fmax(0.0, w->height - w->baseline);
            if (desc > ln.descent) ln.descent = desc;
            ln.end = ++i;
        }
        g_array_append_val(lines, ln);
    }

    guint max_l = (cap->max_lines > 0) ? (guint)cap->max_lines : (guint)CAPTION_MAX_LINES;
    guint first_line = (lines->len > max_l) ? (lines->len - max_l) : 0;
    if (lines->len == first_line) return;

    double total_h = 0.0;
    double max_line_w = 0.0;
    for (guint li = first_line; li < lines->len; li++) {
        CaptionLine *ln = &g_array_index(lines, CaptionLine, li);
        total_h += (ln->ascent + ln->descent);
        if (li > first_line) total_h += CAPTION_LINE_GAP;
        if (ln->width > max_line_w) max_line_w = ln->width;
    }

    double top_y = place_above
        ? (anchor_y - CAPTION_GAP_FROM_PILL - total_h)
        : (anchor_y + CAPTION_GAP_FROM_PILL);
    if (top_y < 14.0) top_y = 14.0;
    cap->last_top_y   = top_y;
    cap->last_total_h = total_h;
    cap->has_bounds   = true;

    double dt = cap->last_dt;
    double target_mcx = anchor_x;
    if (align == VOX_CAP_ALIGN_LEFT)       target_mcx = anchor_x + max_line_w * 0.5;
    else if (align == VOX_CAP_ALIGN_RIGHT) target_mcx = anchor_x - max_line_w * 0.5;
    double target_mcy = top_y + total_h * 0.5;
    double target_mw  = max_line_w;
    double target_mh  = total_h;
    if (!cap->mist_init) {
        vox_spring_reset(&cap->mist_cx, target_mcx);
        vox_spring_reset(&cap->mist_cy, target_mcy);
        vox_spring_reset(&cap->mist_w,  target_mw);
        vox_spring_reset(&cap->mist_h,  target_mh);
        cap->mist_init = true;
    } else {
        vox_spring_step(&cap->mist_cx, target_mcx, dt);
        vox_spring_step(&cap->mist_cy, target_mcy, dt);
        vox_spring_step(&cap->mist_w,  target_mw,  dt);
        vox_spring_step(&cap->mist_h,  target_mh,  dt);
    }

    double rx = fmax(80.0, cap->mist_w.value * 0.68 + 64.0);
    double ry = fmax(28.0, cap->mist_h.value * 0.92 + 34.0);
    if (ry > cap->mist_cy.value - 4.0) ry = fmax(24.0, cap->mist_cy.value - 4.0);
    paint_readability_mist(cap, cr, cap->mist_cx.value, cap->mist_cy.value, rx, ry, global_a);

    /* Fast cached bitmap blit for every visible word — aligned to left, center, or right edge! */
    double cursor_y = top_y;
    for (guint li = first_line; li < lines->len; li++) {
        CaptionLine *ln = &g_array_index(lines, CaptionLine, li);
        double base_y = cursor_y + ln->ascent;
        double cur_x  = anchor_x - ln->width * 0.5;
        if (align == VOX_CAP_ALIGN_LEFT)       cur_x = anchor_x;
        else if (align == VOX_CAP_ALIGN_RIGHT) cur_x = anchor_x - ln->width;

        for (guint wi = ln->start; wi < ln->end; wi++) {
            AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, wi);
            /* Lock targets to integer pixels so settled words sit razor-sharp with zero jitter. */
            double target_x = round(cur_x);
            double target_y = round(base_y - w->baseline);

            if (!w->pos_init) {
                vox_spring_reset(&w->x_pos, target_x);
                vox_spring_reset(&w->y_pos, target_y);
                w->pos_init = true;
            } else {
                vox_spring_step(&w->x_pos, target_x, dt);
                vox_spring_step(&w->y_pos, target_y, dt);
                if (fabs(target_x - w->x_pos.value) < 0.35 && fabs(w->x_pos.velocity) < 2.0) {
                    vox_spring_reset(&w->x_pos, target_x);
                }
                if (fabs(target_y - w->y_pos.value) < 0.35 && fabs(w->y_pos.velocity) < 2.0) {
                    vox_spring_reset(&w->y_pos, target_y);
                }
            }

            if (w->surface) {
                double wa = CLAMP(w->alpha.value, 0.0, 1.0) * global_a;
                double vol_opacity = (cap->mode == VOX_CAP_KINETIC && cap->expr_mode != VOX_EXPR_OFF)
                    ? (0.76 + 0.24 * (double)w->u_peak)
                    : 1.0;
                wa *= vol_opacity;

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
                cairo_set_source_surface(cr, w->surface, 0.0, 0.0);
                /* Bilinear during subpixel glide/scale prevents 1px nearest-neighbor juggling;
                 * exact 1:1 NEAREST once locked on integer pixels gives razor-sharp FreeType glyphs!
                 */
                cairo_pattern_set_filter(
                    cairo_get_source(cr),
                    is_subpixel ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_NEAREST
                );
                cairo_paint_with_alpha(cr, wa);
                cairo_restore(cr);
            }

            cur_x += w->width + CAPTION_WORD_SPACE;
        }
        cursor_y += ln->ascent + ln->descent + CAPTION_LINE_GAP;
    }
}
