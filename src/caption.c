/* Implementation of voxglow's 60 FPS PangoCairo Spring-Animated Kinetic Caption Engine. */
#include "caption.h"

#include "physics.h"

#include <glib.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <string.h>

#define CAPTION_MAX_WORDS   28
#define CAPTION_MAX_LINES   3
#define CAPTION_GAP_FROM_PILL 18.0
#define CAPTION_WORD_SPACE    8.0
#define CAPTION_LINE_GAP      6.0

typedef struct {
    char     *text;
    char     *norm;
    float     u_start;
    float     u_peak;
    float     u_end;

    /* Per-word damped springs for buttery 60 FPS motion */
    VoxSpring alpha;  /* 0 -> 1 fade in */
    VoxSpring y_off;  /* +11px -> 0 gentle rise */
    VoxSpring pop;    /* 0.72 -> 1.0 elastic pop */
    VoxSpring x_pos;  /* smooth horizontal glide */
    VoxSpring y_pos;  /* smooth vertical glide */
    bool      pos_init;

    /* Cached Pango layout & metrics (rebuilt only if word/mode changes) */
    char     *markup;
    double    width;
    double    height;
    double    baseline;
    bool      metrics_dirty;
} AnimWord;

struct VoxCaption {
    GPtrArray        *words; /* owns AnimWord* */
    VoxCaptionMode    mode;
    VoxExpressiveMode expr_mode;
    VoxSpring         mode_alpha;
    VoxSpring         mist_cx;
    VoxSpring         mist_cy;
    VoxSpring         mist_w;
    VoxSpring         mist_h;
    bool              mist_init;
};

static void anim_word_free(gpointer ptr) {
    AnimWord *w = (AnimWord *)ptr;
    if (!w) return;
    g_free(w->text);
    g_free(w->norm);
    g_free(w->markup);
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

/* Map vocal intensity [0.0..1.0] to a dramatic, expressive pixel size:
 *   0.00 (whisper)  -> 12.5 px (light 300)
 *   0.45 (normal)   -> 19.0 px (medium 500)
 *   0.78 (emphasis) -> 27.5 px (bold 700)
 *   1.00 (YELL!)    -> 38.0 px (extra-bold 800)
 */
static double intensity_to_px(double u) {
    double c = CLAMP(u, 0.0, 1.0);
    /* Mildly convex curve so normal speech sits neatly at ~19px while yelling explodes to 38px. */
    return 12.5 + 14.0 * c + 11.5 * (c * c);
}

static int intensity_to_weight(double u) {
    if (u >= 0.88) return 800;
    if (u >= 0.68) return 700;
    if (u >= 0.48) return 600;
    if (u >= 0.22) return 500;
    return 300;
}

static char *build_word_markup(const AnimWord *w, VoxCaptionMode mode, VoxExpressiveMode expr) {
    if (mode == VOX_CAP_STREAMING || expr == VOX_EXPR_OFF) {
        g_autofree char *esc = g_markup_escape_text(w->text, -1);
        /* 19px (~14.5pt at 96dpi) crisp uniform typography */
        return g_strdup_printf("<span size=\"%d\" weight=\"500\">%s</span>", 14848, esc);
    }

    if (expr == VOX_EXPR_WORD) {
        double px = intensity_to_px(w->u_peak);
        int size_pango = (int)lrint(px * 0.75 * 1024.0);
        int weight = intensity_to_weight(w->u_peak);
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
        double u    = CLAMP(edge * (1.0 - 0.65 * arch) + (double)w->u_peak * (0.65 * arch), 0.0, 1.0);

        double px = intensity_to_px(u);
        int size_pango = ((int)lrint(px * 0.75 * 2.0)) * 512; /* 0.5pt steps */
        int weight = intensity_to_weight(u);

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

    /* Silky springs: fast crisp entrance with slight organic pop overshoot */
    vox_spring_init(&w->alpha, 0.0,  260.0, 26.0);
    vox_spring_init(&w->y_off, 11.0, 290.0, 23.0);
    vox_spring_init(&w->pop,   0.74, 340.0, 20.0);
    vox_spring_init(&w->x_pos, 0.0,  220.0, 25.0);
    vox_spring_init(&w->y_pos, 0.0,  220.0, 25.0);
    w->pos_init      = false;
    w->metrics_dirty = true;
    return w;
}

VoxCaption *vox_caption_new(void) {
    VoxCaption *cap = g_new0(VoxCaption, 1);
    cap->words     = g_ptr_array_new_with_free_func(anim_word_free);
    cap->mode      = VOX_CAP_HIDDEN;
    cap->expr_mode = VOX_EXPR_CHAR;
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
    g_free(cap);
}

void vox_caption_clear(VoxCaption *cap) {
    if (!cap) return;
    g_ptr_array_set_size(cap->words, 0);
    cap->mode      = VOX_CAP_HIDDEN;
    cap->mist_init = false;
    vox_spring_reset(&cap->mode_alpha, 0.0);
}

void vox_caption_set_mode(VoxCaption *cap, VoxCaptionMode mode) {
    if (!cap) return;
    bool mode_changed = (cap->mode != mode);
    cap->mode = mode;
    if (mode_changed) {
        for (guint i = 0; i < cap->words->len; i++) {
            AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
            w->metrics_dirty = true;
        }
    }
}

bool vox_caption_has_text(const VoxCaption *cap) {
    return cap && cap->words && cap->words->len > 0 && cap->mode != VOX_CAP_HIDDEN;
}

/* Reconcile incoming words against existing AnimWords by Longest Common Prefix so
 * already-visible words keep their exact live spring state and glide smoothly!
 */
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

    /* Trim to newest CAPTION_MAX_WORDS */
    size_t offset = (count > CAPTION_MAX_WORDS) ? (count - CAPTION_MAX_WORDS) : 0;
    const VoxCaptionWordInput *in = words + offset;
    size_t in_len = count - offset;

    /* Find longest matching prefix (even if oldest words scrolled off the front!). */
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
        /* Remove scrolled-off leading words while preserving remaining AnimWords! */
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

        /* Update exact text punctuation if revised, keep locked springs & envelope! */
        if (g_strcmp0(ow->text, in[lcp].text) != 0) {
            g_free(ow->text);
            ow->text = g_utf8_make_valid(in[lcp].text, -1);
            ow->metrics_dirty = true;
        } else if (style_changed) {
            ow->metrics_dirty = true;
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

    size_t offset = (items->len > CAPTION_MAX_WORDS) ? (items->len - CAPTION_MAX_WORDS) : 0;
    const VoxCaptionWordInput *in = &g_array_index(items, VoxCaptionWordInput, offset);
    size_t in_len = items->len - offset;

    guint lcp = 0;
    guint limit = MIN(cap->words->len, (guint)in_len);
    while (lcp < limit) {
        AnimWord *ow = (AnimWord *)g_ptr_array_index(cap->words, lcp);
        if (g_strcmp0(ow->text, in[lcp].text) != 0) break;
        if (style_changed) ow->metrics_dirty = true;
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
    double target_a = 0.0;
    if (cap->words->len > 0) {
        if      (cap->mode == VOX_CAP_KINETIC)   target_a = 0.96;
        else if (cap->mode == VOX_CAP_SETTLING)  target_a = 0.68;
        else if (cap->mode == VOX_CAP_STREAMING) target_a = 1.00;
    }
    vox_spring_step(&cap->mode_alpha, target_a, dt);

    for (guint i = 0; i < cap->words->len; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        vox_spring_step(&w->alpha, 1.0, dt);
        vox_spring_step(&w->y_off, 0.0, dt);
        vox_spring_step(&w->pop,   1.0, dt);
    }
}

static PangoLayout *create_word_layout(cairo_t *cr, AnimWord *w, VoxCaptionMode mode, VoxExpressiveMode expr) {
    if (w->metrics_dirty || !w->markup) {
        g_free(w->markup);
        w->markup = build_word_markup(w, mode, expr);
    }

    PangoLayout *layout = pango_cairo_create_layout(cr);
    PangoFontDescription *desc = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans 14");
    pango_layout_set_font_description(layout, desc);
    pango_font_description_free(desc);

    if (pango_parse_markup(w->markup, -1, 0, NULL, NULL, NULL, NULL)) {
        pango_layout_set_markup(layout, w->markup, -1);
    } else {
        pango_layout_set_text(layout, w->text, -1);
    }

    if (w->metrics_dirty) {
        int pw = 0, ph = 0;
        pango_layout_get_pixel_size(layout, &pw, &ph);
        w->width    = (double)pw;
        w->height   = (double)ph;
        w->baseline = (double)pango_layout_get_baseline(layout) / (double)PANGO_SCALE;
        w->metrics_dirty = false;
    }
    return layout;
}

typedef struct {
    guint  start;
    guint  end;
    double width;
    double ascent;
    double descent;
} CaptionLine;

void vox_caption_draw(
    VoxCaption *cap,
    cairo_t    *cr,
    double      center_x,
    double      anchor_y,
    double      max_width,
    bool        place_above
) {
    if (!cap || cap->words->len == 0) return;
    double global_a = CLAMP(cap->mode_alpha.value, 0.0, 1.0);
    if (global_a <= 0.01) return;

    guint n = cap->words->len;
    g_autoptr(GPtrArray) layouts = g_ptr_array_new_with_free_func(g_object_unref);

    /* Measure all active words (PangoLayout cached per draw pass). */
    for (guint i = 0; i < n; i++) {
        AnimWord *w = (AnimWord *)g_ptr_array_index(cap->words, i);
        g_ptr_array_add(layouts, create_word_layout(cr, w, cap->mode, cap->expr_mode));
    }

    /* Greedy word wrap into lines, then keep ONLY the newest CAPTION_MAX_LINES lines! */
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

    guint first_line = (lines->len > CAPTION_MAX_LINES) ? (lines->len - CAPTION_MAX_LINES) : 0;
    guint vis_lines  = lines->len - first_line;
    if (vis_lines == 0) return;

    /* Compute total block height and bounding box for the blurry readability shadow. */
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
    if (top_y < 10.0) top_y = 10.0;

    /* Smoothly spring the blurry dark readability shadow behind the caption block. */
    double target_mcx = center_x;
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
        vox_spring_step(&cap->mist_cx, target_mcx, 0.016);
        vox_spring_step(&cap->mist_cy, target_mcy, 0.016);
        vox_spring_step(&cap->mist_w,  target_mw,  0.016);
        vox_spring_step(&cap->mist_h,  target_mh,  0.016);
    }

    {
        double rx = fmax(80.0, cap->mist_w.value * 0.68 + 64.0);
        double ry = fmax(28.0, cap->mist_h.value * 0.92 + 34.0);
        double a  = 0.78 * global_a;

        cairo_save(cr);
        cairo_translate(cr, cap->mist_cx.value, cap->mist_cy.value);
        cairo_scale(cr, rx, ry);
        cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.02, 0.03, 0.05, a);
        cairo_pattern_add_color_stop_rgba(mist, 0.38, 0.02, 0.03, 0.05, a * 0.84);
        cairo_pattern_add_color_stop_rgba(mist, 0.70, 0.02, 0.03, 0.05, a * 0.34);
        cairo_pattern_add_color_stop_rgba(mist, 0.90, 0.02, 0.03, 0.05, a * 0.06);
        cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.02, 0.03, 0.05, 0.0);
        cairo_set_source(cr, mist);
        cairo_paint(cr);
        cairo_pattern_destroy(mist);
        cairo_restore(cr);
    }

    /* Draw each visible line centered symmetrically, baseline-aligned, with smooth spring glide! */
    double cursor_y = top_y;
    for (guint li = first_line; li < lines->len; li++) {
        CaptionLine *ln = &g_array_index(lines, CaptionLine, li);
        double base_y = cursor_y + ln->ascent;
        double cur_x  = center_x - ln->width * 0.5;

        for (guint wi = ln->start; wi < ln->end; wi++) {
            AnimWord    *w      = (AnimWord *)g_ptr_array_index(cap->words, wi);
            PangoLayout *layout = (PangoLayout *)g_ptr_array_index(layouts, wi);

            double target_x = cur_x;
            double target_y = base_y - w->baseline;

            if (!w->pos_init) {
                vox_spring_reset(&w->x_pos, target_x);
                vox_spring_reset(&w->y_pos, target_y);
                w->pos_init = true;
            } else {
                vox_spring_step(&w->x_pos, target_x, 0.016);
                vox_spring_step(&w->y_pos, target_y, 0.016);
            }

            double wa = CLAMP(w->alpha.value, 0.0, 1.0) * global_a;
            /* Quiet whispers also dim subtly for extra depth; yelled words shine crisp white. */
            double vol_opacity = (cap->mode == VOX_CAP_KINETIC && cap->expr_mode != VOX_EXPR_OFF)
                ? (0.76 + 0.24 * (double)w->u_peak)
                : 1.0;
            wa *= vol_opacity;

            double sc = CLAMP(w->pop.value, 0.5, 1.25);
            double draw_x = w->x_pos.value;
            double draw_y = w->y_pos.value + w->y_off.value;

            cairo_save(cr);
            /* Scale smoothly around the word's baseline center so pop-in feels grounded. */
            double piv_x = draw_x + w->width * 0.5;
            double piv_y = draw_y + w->baseline;
            cairo_translate(cr, piv_x, piv_y);
            cairo_scale(cr, sc, sc);
            cairo_translate(cr, -w->width * 0.5, -w->baseline);

            /* Crisp dual-pass text shadow for universal readability over white/dark windows. */
            cairo_move_to(cr, 0.0, 2.0);
            cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.72 * wa);
            pango_cairo_show_layout(cr, layout);

            cairo_move_to(cr, 0.0, 0.0);
            cairo_set_source_rgba(cr, 0.96, 0.97, 0.97, wa);
            pango_cairo_show_layout(cr, layout);
            cairo_restore(cr);

            cur_x += w->width + CAPTION_WORD_SPACE;
        }
        cursor_y += ln->ascent + ln->descent + CAPTION_LINE_GAP;
    }
}
