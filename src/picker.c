/* Native 144 Hz PangoCairo History Picker for rosie — 1st-class companion to the HUD.
 *
 * Design philosophy (zero nested cards, 100% unified with the voice pill):
 *  - Renders ONE single pure borderless smoked-obsidian search pill anchored to `cfg->position`,
 *    blooming smoothly out of the bezel-welded dark contrast scrim + 3-color ambient glow.
 *  - History items float DIRECTLY in open space above the pill (for bottom/center) or below
 *    the pill (for top-*), mirroring the exact edge-aware alignment (left / center / right).
 *  - Chronology mirrors the edge: the MOST RECENT dictation sits closest to the search pill.
 *  - Depth-of-field kinetic typography at 144 Hz: the focused item is largest, boldest, and
 *    razor-sharp; items further away smoothly shrink, thin out, dim, and optically blur out
 *    via a cached premultiplied-alpha separable box blur (zero per-frame blur CPU cost).
 */
#include "picker.h"

#include "physics.h"
#include "core/rosie_synth.h"
#include "render.h"
#include "theme.h"

#include <cairo.h>
#include <glib.h>
#include <gtk/gtk.h>
#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PICKER_SURF_W        1440
#define PICKER_SURF_H        440
#define PICKER_CENTER_W      1160
#define PICKER_CENTER_H      460
#define PICKER_PILL_W        344
#define PICKER_MAX_ITEM_W    560.0
#define PICKER_GAP_FROM_PILL 24.0
#define PICKER_ROW_STEP      35.0
#define PICKER_VIS_RADIUS    4
#define ITEM_SURF_PAD        10.0

typedef struct {
    const VoxHistoryEntry *entry;
    char                  *preview;
    char                  *time_str;

    /* Cached HiDPI bitmaps: crisp focused render + subtly blurred depth-of-field render. */
    cairo_surface_t       *sharp_surf;
    cairo_surface_t       *blur_surf;
    double                 surf_scale;
    double                 width;
    double                 height;

    /* Last drawn hit rectangle on glow_area (for direct pointer clicks). */
    double                 hit_x;
    double                 hit_y;
    double                 hit_w;
    double                 hit_h;
    bool                   hit_valid;
} PickerItem;

typedef struct {
    const VoxConfig      *cfg;
    const GPtrArray      *entries; /* borrowed VoxHistoryEntry* (newest-first) */
    VoxTheme              theme;
    char                 *active_lang;

    GPtrArray            *filtered; /* owns PickerItem* */
    char                 *active_query;
    PangoFontDescription *font_desc;
    cairo_surface_t      *mist_surf;
    int                   mist_qw;
    int                   mist_qh;

    GtkApplication       *app;
    GtkWidget            *win;
    GtkWidget            *overlay;
    GtkWidget            *glow_area;
    GtkWidget            *wrapper;
    GtkWidget            *pill;
    GtkWidget            *search_entry;
    GtkWidget            *count_label;
    GtkCssProvider       *css_provider;

    guint                 tick_id;
    gint64                last_frame_us;
    double                anim_time;
    double                last_dt;
    VoxSpring             enter_spring;
    VoxSpring             scroll_spring;
    VoxSpring             mist_cx_s;
    VoxSpring             mist_cy_s;
    VoxSpring             mist_rx_s;
    VoxSpring             mist_ry_s;
    bool                  mist_init;
    int                   selected_idx;
    int                   last_edge_margin;

    char                 *selected_text;
    bool                  copy_only;
    bool                  switch_to_meetings;
    bool                  allow_meetings_tab;
} PickerApp;

static void picker_item_free(gpointer ptr) {
    PickerItem *it = (PickerItem *)ptr;
    if (!it) return;
    if (it->sharp_surf) cairo_surface_destroy(it->sharp_surf);
    if (it->blur_surf)  cairo_surface_destroy(it->blur_surf);
    g_free(it->preview);
    g_free(it->time_str);
    g_free(it);
}

static char *format_entry_time(int64_t ts) {
    if (ts <= 0) return g_strdup("");
    g_autoptr(GDateTime) dt = g_date_time_new_from_unix_local(ts);
    if (!dt) return g_strdup("");
    return g_date_time_format(dt, "%H:%M");
}

static bool word_matches_token(const char *word_start, gsize byte_len, const char *qtok);

/* Collapse whitespace to single line; if `query` matches deeper inside a long dictation,
 * slide the preview window cleanly onto a word boundary around the first matching word so
 * the highlighted match is ALWAYS visible!
 */
static char *make_preview_for_query(const char *text, const char *query, size_t max_chars) {
    g_autoptr(GString) flat = g_string_new(NULL);
    bool prev_sp = false;
    for (const char *p = text; p && *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (ch == '\n' || ch == '\r' || ch == '\t' || ch == ' ') {
            if (!prev_sp && flat->len > 0) g_string_append_c(flat, ' ');
            prev_sp = true;
        } else {
            g_string_append_unichar(flat, ch);
            prev_sp = false;
        }
    }

    long total_chars = g_utf8_strlen(flat->str, -1);
    if ((size_t)total_chars <= max_chars) {
        return g_string_free(g_steal_pointer(&flat), FALSE);
    }

    /* Locate first matching word offset if a query is active. */
    long match_char = -1;
    if (query && *query) {
        g_autofree char *qlow = g_utf8_strdown(query, -1);
        g_auto(GStrv) tokens  = g_strsplit_set(qlow, " \t", -1);
        const char *p = flat->str;
        long cidx = 0;
        while (*p && match_char < 0) {
            while (*p && !g_unichar_isalnum(g_utf8_get_char(p))) {
                p = g_utf8_next_char(p);
                cidx++;
            }
            const char *ws = p;
            long ws_char = cidx;
            while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
                p = g_utf8_next_char(p);
                cidx++;
            }
            if (p > ws) {
                for (size_t i = 0; tokens && tokens[i]; i++) {
                    if (*tokens[i] && word_matches_token(ws, (gsize)(p - ws), tokens[i])) {
                        match_char = ws_char;
                        break;
                    }
                }
            }
        }
    }

    long start_char = 0;
    if (match_char > (long)(max_chars / 2)) {
        start_char = MAX(0L, match_char - 22L);
        /* Snap forward to next space so we don't chop a word in half on the left. */
        const char *sp = g_utf8_offset_to_pointer(flat->str, start_char);
        while (*sp && *sp != ' ') {
            sp = g_utf8_next_char(sp);
            start_char++;
        }
        if (*sp == ' ') start_char++;
        if (start_char >= match_char) start_char = MAX(0L, match_char - 18L);
    }

    const char *slice_start = g_utf8_offset_to_pointer(flat->str, start_char);
    long rem = g_utf8_strlen(slice_start, -1);
    bool clip_left  = (start_char > 0);
    bool clip_right = ((size_t)rem > max_chars);
    size_t take = clip_right ? max_chars : (size_t)rem;
    const char *slice_end = g_utf8_offset_to_pointer(slice_start, (glong)take);

    g_autoptr(GString) out = g_string_new(clip_left ? "…" : "");
    g_string_append_len(out, slice_start, (gssize)(slice_end - slice_start));
    if (clip_right) g_string_append(out, "…");
    return g_string_free(g_steal_pointer(&out), FALSE);
}

/* Check whether a single UTF-8 word (length byte_len) starts with lowercase token `qtok`. */
static bool word_matches_token(const char *word_start, gsize byte_len, const char *qtok) {
    if (!qtok || !*qtok || byte_len == 0) return false;
    g_autofree char *w    = g_strndup(word_start, byte_len);
    g_autofree char *wlow = g_utf8_strdown(w, -1);
    return g_str_has_prefix(wlow, qtok);
}

/* Check whether any word in `text` starts with `qtok` (word-boundary prefix matching, so
 * typing "why" matches "why"/"Why" and never random substrings inside unrelated words).
 */
static bool text_has_word_match(const char *text, const char *qtok) {
    if (!text || !*text || !qtok || !*qtok) return false;
    const char *p = text;
    while (*p) {
        while (*p && !g_unichar_isalnum(g_utf8_get_char(p))) {
            p = g_utf8_next_char(p);
        }
        const char *ws = p;
        while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
            p = g_utf8_next_char(p);
        }
        if (p > ws && word_matches_token(ws, (gsize)(p - ws), qtok)) {
            return true;
        }
    }
    return false;
}

static bool entry_matches_query(const VoxHistoryEntry *e, const char *query) {
    if (!query || !*query) return true;
    g_autofree char *qlow = g_utf8_strdown(query, -1);
    g_auto(GStrv) tokens  = g_strsplit_set(qlow, " \t", -1);
    bool any_tok = false;
    for (size_t i = 0; tokens && tokens[i]; i++) {
        if (!*tokens[i]) continue;
        any_tok = true;
        if (!text_has_word_match(e->text, tokens[i]) &&
            !text_has_word_match(e->profile, tokens[i])) {
            return false;
        }
    }
    return any_tok ? true : true;
}

/* Build Pango markup tinting every matched word in the palette's luminous accent (same clean
 * weight, NO underline, NO yellow box). Records byte ranges of matched words in `match_ranges`
 * (pairs of [start, end] plain-text byte offsets) so we can paint a soft luminous glow aura
 * directly behind each matched word using pango_layout_index_to_pos()!
 */
typedef struct {
    int byte_start;
    int byte_end;
} MatchRange;

static char *build_highlighted_markup(
    const char      *preview,
    const char      *query,
    const char      *accent_hex,
    int              base_weight,
    GArray          *match_ranges_out
) {
    bool has_query = false;
    g_autofree char *qlow = NULL;
    g_auto(GStrv) tokens  = NULL;

    if (query && *query) {
        qlow   = g_utf8_strdown(query, -1);
        tokens = g_strsplit_set(qlow, " \t", -1);
        for (size_t i = 0; tokens && tokens[i]; i++) {
            if (*tokens[i]) {
                has_query = true;
                break;
            }
        }
    }

    if (!has_query) {
        g_autofree char *esc = g_markup_escape_text(preview, -1);
        return g_strdup_printf("<span size=\"14336\" weight=\"%d\">%s</span>", base_weight, esc);
    }

    g_autoptr(GString) out = g_string_new(NULL);
    const char *p = preview;
    while (*p) {
        const char *sep_start = p;
        while (*p && !g_unichar_isalnum(g_utf8_get_char(p))) {
            p = g_utf8_next_char(p);
        }
        if (p > sep_start) {
            g_autofree char *esc = g_markup_escape_text(sep_start, (gssize)(p - sep_start));
            g_string_append_printf(out, "<span size=\"14336\" weight=\"%d\" alpha=\"74%%\">%s</span>", base_weight, esc);
        }

        const char *ws = p;
        while (*p && g_unichar_isalnum(g_utf8_get_char(p))) {
            p = g_utf8_next_char(p);
        }
        if (p > ws) {
            bool matched = false;
            for (size_t i = 0; tokens && tokens[i]; i++) {
                if (*tokens[i] && word_matches_token(ws, (gsize)(p - ws), tokens[i])) {
                    matched = true;
                    break;
                }
            }
            g_autofree char *esc = g_markup_escape_text(ws, (gssize)(p - ws));
            if (matched) {
                if (match_ranges_out) {
                    MatchRange mr = {
                        .byte_start = (int)(ws - preview),
                        .byte_end   = (int)(p  - preview),
                    };
                    g_array_append_val(match_ranges_out, mr);
                }
                g_string_append_printf(
                    out,
                    "<span size=\"14336\" weight=\"%d\" foreground=\"%s\">%s</span>",
                    base_weight, accent_hex, esc
                );
            } else {
                g_string_append_printf(
                    out,
                    "<span size=\"14336\" weight=\"%d\" alpha=\"74%%\">%s</span>",
                    base_weight, esc
                );
            }
        }
    }
    return g_string_free(g_steal_pointer(&out), FALSE);
}

static VoxRgb resolve_picker_accent_rgb(
    const VoxConfig *cfg,
    const VoxTheme  *theme,
    const char      *active_lang,
    char             hex_out[8]
) {
    VoxRgb cols[3];
    vox_render_resolve_palette_for_lang(cfg, theme, active_lang, cols);
    VoxRgb c = cols[2];
    VoxRgb lifted = {
        .r = CLAMP(c.r * 0.72 + 0.28, 0.0, 1.0),
        .g = CLAMP(c.g * 0.72 + 0.28, 0.0, 1.0),
        .b = CLAMP(c.b * 0.72 + 0.28, 0.0, 1.0),
    };
    if (hex_out) {
        snprintf(hex_out, 8, "#%02x%02x%02x",
                 (int)lrint(lifted.r * 255.0),
                 (int)lrint(lifted.g * 255.0),
                 (int)lrint(lifted.b * 255.0));
    }
    return lifted;
}

/* Paint a soft, feathered luminous aura directly underneath each matched word in `layout`. */
static void paint_match_glows(
    cairo_t       *cr,
    PangoLayout   *layout,
    const GArray  *ranges,
    VoxRgb         accent
) {
    if (!ranges || ranges->len == 0) return;
    const char *plain = pango_layout_get_text(layout);
    int plain_len = plain ? (int)strlen(plain) : 0;

    for (guint i = 0; i < ranges->len; i++) {
        MatchRange mr = g_array_index(ranges, MatchRange, i);
        if (mr.byte_start < 0 || mr.byte_end > plain_len || mr.byte_end <= mr.byte_start) continue;

        PangoRectangle r0 = {0}, r1 = {0};
        pango_layout_index_to_pos(layout, mr.byte_start, &r0);
        pango_layout_index_to_pos(layout, mr.byte_end,   &r1);

        double x0 = ITEM_SURF_PAD + (double)r0.x / (double)PANGO_SCALE;
        double x1 = ITEM_SURF_PAD + (double)r1.x / (double)PANGO_SCALE;
        if (x1 <= x0 + 2.0) continue;

        double y0 = ITEM_SURF_PAD + (double)r0.y / (double)PANGO_SCALE;
        double h  = (double)r0.height / (double)PANGO_SCALE;
        double cx = (x0 + x1) * 0.5;
        double cy = y0 + h * 0.62;
        double rx = (x1 - x0) * 0.62 + 12.0;
        double ry = h * 0.56 + 4.0;

        cairo_save(cr);
        cairo_translate(cr, cx, cy);
        cairo_scale(cr, rx, ry);
        cairo_pattern_t *glow = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(glow, 0.00, accent.r, accent.g, accent.b, 0.36);
        cairo_pattern_add_color_stop_rgba(glow, 0.45, accent.r, accent.g, accent.b, 0.18);
        cairo_pattern_add_color_stop_rgba(glow, 0.80, accent.r, accent.g, accent.b, 0.04);
        cairo_pattern_add_color_stop_rgba(glow, 1.00, accent.r, accent.g, accent.b, 0.00);
        cairo_set_source(cr, glow);
        cairo_paint(cr);
        cairo_pattern_destroy(glow);
        cairo_restore(cr);
    }
}

static bool picker_places_above(const PickerApp *p) {
    VoxPosition pos = p->cfg->position;
    return !(pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
}

/* Fast O(w*h) 2-pass separable box blur on premultiplied ARGB32 image surfaces.
 * Run ONCE per cached row bitmap so 144 Hz scrolling pays zero blur CPU cost!
 */
static void blur_surface_inplace(cairo_surface_t *surf, int radius) {
    if (!surf || radius <= 0) return;
    cairo_surface_flush(surf);

    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint8_t *data = cairo_image_surface_get_data(surf);
    if (!data || w <= 0 || h <= 0) return;

    g_autofree uint8_t *tmp = g_malloc0((size_t)stride * (size_t)h);
    int diam = radius * 2 + 1;

    for (int pass = 0; pass < 2; pass++) {
        /* Horizontal pass: data -> tmp */
        for (int y = 0; y < h; y++) {
            const uint8_t *src = data + (size_t)y * (size_t)stride;
            uint8_t       *dst = tmp  + (size_t)y * (size_t)stride;
            int sum[4] = {0, 0, 0, 0};
            for (int k = -radius; k <= radius; k++) {
                int x = CLAMP(k, 0, w - 1);
                for (int c = 0; c < 4; c++) sum[c] += src[x * 4 + c];
            }
            for (int x = 0; x < w; x++) {
                for (int c = 0; c < 4; c++) dst[x * 4 + c] = (uint8_t)(sum[c] / diam);
                int x_out = CLAMP(x - radius,     0, w - 1);
                int x_in  = CLAMP(x + radius + 1, 0, w - 1);
                for (int c = 0; c < 4; c++) sum[c] += (int)src[x_in * 4 + c] - (int)src[x_out * 4 + c];
            }
        }
        /* Vertical pass: tmp -> data */
        for (int x = 0; x < w; x++) {
            int sum[4] = {0, 0, 0, 0};
            for (int k = -radius; k <= radius; k++) {
                int y = CLAMP(k, 0, h - 1);
                const uint8_t *px = tmp + (size_t)y * (size_t)stride + (size_t)x * 4;
                for (int c = 0; c < 4; c++) sum[c] += px[c];
            }
            for (int y = 0; y < h; y++) {
                uint8_t *out_px = data + (size_t)y * (size_t)stride + (size_t)x * 4;
                for (int c = 0; c < 4; c++) out_px[c] = (uint8_t)(sum[c] / diam);
                int y_out = CLAMP(y - radius,     0, h - 1);
                int y_in  = CLAMP(y + radius + 1, 0, h - 1);
                const uint8_t *p_out = tmp + (size_t)y_out * (size_t)stride + (size_t)x * 4;
                const uint8_t *p_in  = tmp + (size_t)y_in  * (size_t)stride + (size_t)x * 4;
                for (int c = 0; c < 4; c++) sum[c] += (int)p_in[c] - (int)p_out[c];
            }
        }
    }

    cairo_surface_mark_dirty(surf);
}

/* Render both the crisp focused surface (600-weight) and the softly blurred distant surface
 * (400-weight + optical box blur) ONCE per visible item so 144 Hz focus transitions are liquid!
 */
static void ensure_item_surfaces(PickerApp *p, PickerItem *it, double dev_scale) {
    if (it->sharp_surf && it->blur_surf && fabs(it->surf_scale - dev_scale) < 0.01) return;

    g_clear_pointer(&it->sharp_surf, cairo_surface_destroy);
    g_clear_pointer(&it->blur_surf,  cairo_surface_destroy);

    cairo_surface_t *meas = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
    cairo_t *mcr = cairo_create(meas);
    PangoLayout *layout = pango_cairo_create_layout(mcr);
    pango_layout_set_font_description(layout, p->font_desc);
    pango_layout_set_width(layout, (int)lrint(PICKER_MAX_ITEM_W * PANGO_SCALE));
    pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
    pango_layout_set_single_paragraph_mode(layout, TRUE);
    pango_layout_set_height(layout, -1);

    char accent_hex[8];
    VoxRgb accent_rgb = resolve_picker_accent_rgb(p->cfg, &p->theme, p->active_lang, accent_hex);
    g_autoptr(GArray) match_ranges = g_array_new(FALSE, FALSE, sizeof(MatchRange));

    g_autofree char *body_sharp = build_highlighted_markup(it->preview, p->active_query, accent_hex, 600, match_ranges);
    g_autofree char *body_soft  = build_highlighted_markup(it->preview, p->active_query, accent_hex, 400, NULL);
    g_autofree char *esc_time   = g_markup_escape_text(it->time_str, -1);

    g_autofree char *mk_sharp = *esc_time
        ? g_strdup_printf("%s<span size=\"10240\" weight=\"400\" alpha=\"55%%\">   %s</span>",
                          body_sharp, esc_time)
        : g_strdup(body_sharp);

    g_autofree char *mk_soft = *esc_time
        ? g_strdup_printf("%s<span size=\"10240\" weight=\"400\" alpha=\"45%%\">   %s</span>",
                          body_soft, esc_time)
        : g_strdup(body_soft);

    pango_layout_set_markup(layout, mk_sharp, -1);
    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(layout, &pw, &ph);
    it->width  = (double)MAX(1, pw);
    it->height = (double)MAX(1, ph);

    int sw = (int)ceil((it->width  + ITEM_SURF_PAD * 2.0) * dev_scale);
    int sh = (int)ceil((it->height + ITEM_SURF_PAD * 2.0) * dev_scale);

    /* 1. Crisp focused surface (soft luminous glow under matched words + drop shadow + glyphs) */
    it->sharp_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(it->sharp_surf, dev_scale, dev_scale);
    cairo_t *scr = cairo_create(it->sharp_surf);
    paint_match_glows(scr, layout, match_ranges, accent_rgb);
    cairo_move_to(scr, ITEM_SURF_PAD, ITEM_SURF_PAD + 1.8);
    cairo_set_source_rgba(scr, 0.0, 0.0, 0.0, 0.72);
    pango_cairo_show_layout(scr, layout);
    cairo_move_to(scr, ITEM_SURF_PAD, ITEM_SURF_PAD);
    cairo_set_source_rgba(scr, 0.98, 0.99, 0.99, 1.0);
    pango_cairo_show_layout(scr, layout);
    cairo_destroy(scr);

    /* 2. Softly blurred distant surface (thinner 400 weight + subtle match glow + optical blur) */
    pango_layout_set_markup(layout, mk_soft, -1);
    it->blur_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(it->blur_surf, dev_scale, dev_scale);
    cairo_t *bcr = cairo_create(it->blur_surf);
    paint_match_glows(bcr, layout, match_ranges, accent_rgb);
    cairo_move_to(bcr, ITEM_SURF_PAD, ITEM_SURF_PAD + 1.5);
    cairo_set_source_rgba(bcr, 0.0, 0.0, 0.0, 0.55);
    pango_cairo_show_layout(bcr, layout);
    cairo_move_to(bcr, ITEM_SURF_PAD, ITEM_SURF_PAD);
    cairo_set_source_rgba(bcr, 0.92, 0.95, 0.95, 1.0);
    pango_cairo_show_layout(bcr, layout);
    cairo_destroy(bcr);
    blur_surface_inplace(it->blur_surf, MAX(2, (int)lrint(2.2 * dev_scale)));

    it->surf_scale = dev_scale;
    g_object_unref(layout);
    cairo_destroy(mcr);
    cairo_surface_destroy(meas);
}

static void paint_list_mist(
    PickerApp *p,
    cairo_t   *cr,
    double     cx,
    double     cy,
    double     rx,
    double     ry,
    double     alpha
) {
    /* Build ONE fixed 256x128 radial gradient surface ONCE and scale bilinearly —
     * zero reallocation and zero popping while scrolling!
     */
    const int qw = 256, qh = 128;
    if (!p->mist_surf) {
        p->mist_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, qw, qh);
        p->mist_qw   = qw;
        p->mist_qh   = qh;

        cairo_t *mcr = cairo_create(p->mist_surf);
        cairo_translate(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_scale(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        /* Stays <= 0.64 so Hyprland blurs ONLY the frosted search pill, never the mist. */
        cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.015, 0.020, 0.032, 0.64);
        cairo_pattern_add_color_stop_rgba(mist, 0.42, 0.015, 0.020, 0.032, 0.48);
        cairo_pattern_add_color_stop_rgba(mist, 0.74, 0.015, 0.020, 0.032, 0.18);
        cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.015, 0.020, 0.032, 0.00);
        cairo_set_source(mcr, mist);
        cairo_paint(mcr);
        cairo_pattern_destroy(mist);
        cairo_destroy(mcr);
    }

    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)qw, (ry * 2.0) / (double)qh);
    cairo_set_source_surface(cr, p->mist_surf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

static void picker_apply_edge_margin(PickerApp *p, int margin_px) {
    if (margin_px == p->last_edge_margin) return;
    p->last_edge_margin = margin_px;
    VoxPosition pos = p->cfg->position;
    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_widget_set_margin_bottom(p->wrapper, margin_px);
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_widget_set_margin_top(p->wrapper, margin_px);
    }
}

static void picker_apply_position(PickerApp *p) {
    GtkWindow *win = GTK_WINDOW(p->win);
    VoxPosition pos = p->cfg->position;
    int sm = p->cfg->side_margin_px;

    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  FALSE);

    int surf_w = (pos == VOX_POS_CENTER) ? PICKER_CENTER_W : PICKER_SURF_W;
    int surf_h = (pos == VOX_POS_CENTER) ? PICKER_CENTER_H : PICKER_SURF_H;

    gtk_widget_set_size_request(p->overlay, surf_w, surf_h);
    gtk_drawing_area_set_content_width(GTK_DRAWING_AREA(p->glow_area), surf_w);
    gtk_drawing_area_set_content_height(GTK_DRAWING_AREA(p->glow_area), surf_h);
    gtk_window_set_default_size(win, surf_w, surf_h);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        if (pos == VOX_POS_BOTTOM_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_BOTTOM_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_END);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(p->wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(p->wrapper, sm);
        } else {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        }
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        if (pos == VOX_POS_TOP_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_TOP_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_START);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(p->wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(p->wrapper, sm);
        } else {
            gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        }
    } else {
        gtk_widget_set_halign(p->wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_valign(p->wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(p->wrapper, 90);
    }

    p->last_edge_margin = -1;
    picker_apply_edge_margin(p, MAX(4, p->cfg->edge_margin_px - 20));
}

static void picker_rebuild_filtered(PickerApp *p, const char *query) {
    g_free(p->active_query);
    p->active_query = g_strdup(query ? query : "");
    g_ptr_array_set_size(p->filtered, 0);

    for (guint i = 0; i < p->entries->len; i++) {
        const VoxHistoryEntry *e = (const VoxHistoryEntry *)g_ptr_array_index(p->entries, i);
        if (!entry_matches_query(e, query)) continue;

        PickerItem *it = g_new0(PickerItem, 1);
        it->entry    = e;
        it->preview  = make_preview_for_query(e->text, p->active_query, 82);
        it->time_str = format_entry_time(e->ts);
        g_ptr_array_add(p->filtered, it);
    }

    p->selected_idx = 0;
    vox_spring_reset(&p->scroll_spring, 0.0);

    char cbuf[24];
    snprintf(cbuf, sizeof(cbuf), "%u", p->filtered->len);
    gtk_label_set_text(GTK_LABEL(p->count_label), cbuf);
    gtk_widget_queue_draw(p->glow_area);
}

static void picker_teardown_window(PickerApp *p) {
    if (p->tick_id && p->win) {
        gtk_widget_remove_tick_callback(p->win, p->tick_id);
        p->tick_id = 0;
    }
    if (p->win) {
        /* Release Wayland EXCLUSIVE keyboard grab & destroy layer surface BEFORE returning
         * so Hyprland immediately restores keyboard focus to the user's app before wtype pastes!
         */
        gtk_layer_set_keyboard_mode(GTK_WINDOW(p->win), GTK_LAYER_SHELL_KEYBOARD_MODE_NONE);
        gtk_widget_set_visible(p->win, FALSE);
        gtk_window_destroy(GTK_WINDOW(p->win));
        p->win = NULL;
    }
}

static void picker_confirm_index(PickerApp *p, int idx, bool copy_only) {
    if (idx < 0 || (guint)idx >= p->filtered->len) return;
    PickerItem *it = (PickerItem *)g_ptr_array_index(p->filtered, (guint)idx);
    g_free(p->selected_text);
    p->selected_text = g_strdup(it->entry->text);
    p->copy_only     = copy_only;
    picker_teardown_window(p);
    g_application_quit(G_APPLICATION(p->app));
}

static void picker_step_selection(PickerApp *p, int visual_delta) {
    if (p->filtered->len == 0) return;
    /* Pressing Up (-1 visual) moves INTO older history (+1 index) when floating ABOVE the pill,
     * and back toward newest (-1 index) when cascading BELOW the pill!
     */
    int idx_delta = picker_places_above(p) ? -visual_delta : visual_delta;
    int next = CLAMP(p->selected_idx + idx_delta, 0, (int)p->filtered->len - 1);
    p->selected_idx = next;
}

static void on_search_changed(GtkEditable *editable, gpointer userdata) {
    PickerApp *p = (PickerApp *)userdata;
    picker_rebuild_filtered(p, gtk_editable_get_text(editable));
}

static gboolean on_key_pressed(
    GtkEventControllerKey *ctrl,
    guint                  keyval,
    guint                  keycode,
    GdkModifierType        state,
    gpointer               userdata
) {
    (void)ctrl;
    (void)keycode;
    PickerApp *p = (PickerApp *)userdata;

    bool ctrl_held  = (state & GDK_CONTROL_MASK) != 0;
    bool shift_held = (state & GDK_SHIFT_MASK)   != 0;

    if (keyval == GDK_KEY_Escape) {
        if (p->cfg && p->cfg->audio_sound_effects) {
            rosie_synth_play(ROSIE_SFX_HIDE, p->cfg->audio_sound_volume);
        }
        picker_teardown_window(p);
        g_application_quit(G_APPLICATION(p->app));
        return TRUE;
    }
    if (p->allow_meetings_tab && (keyval == GDK_KEY_Tab || keyval == GDK_KEY_ISO_Left_Tab)) {
        p->switch_to_meetings = true;
        picker_teardown_window(p);
        g_application_quit(G_APPLICATION(p->app));
        return TRUE;
    }
    if (keyval == GDK_KEY_Up || (ctrl_held && (keyval == GDK_KEY_p || keyval == GDK_KEY_k))) {
        picker_step_selection(p, -1);
        return TRUE;
    }
    if (keyval == GDK_KEY_Down || (ctrl_held && (keyval == GDK_KEY_n || keyval == GDK_KEY_j))) {
        picker_step_selection(p, +1);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter) {
        picker_confirm_index(p, p->selected_idx, shift_held);
        return TRUE;
    }
    if (ctrl_held && keyval == GDK_KEY_c) {
        picker_confirm_index(p, p->selected_idx, true);
        return TRUE;
    }
    return FALSE;
}

static gboolean on_scroll(GtkEventControllerScroll *ctrl, double dx, double dy, gpointer userdata) {
    (void)ctrl;
    (void)dx;
    PickerApp *p = (PickerApp *)userdata;
    if (dy < -0.1)      picker_step_selection(p, -1);
    else if (dy > 0.1)  picker_step_selection(p, +1);
    return TRUE;
}

static void on_click_pressed(GtkGestureClick *gesture, int n_press, double x, double y, gpointer userdata) {
    (void)gesture;
    (void)n_press;
    PickerApp *p = (PickerApp *)userdata;

    for (guint i = 0; i < p->filtered->len; i++) {
        PickerItem *it = (PickerItem *)g_ptr_array_index(p->filtered, i);
        if (!it->hit_valid) continue;
        if (x >= it->hit_x - 10.0 && x <= it->hit_x + it->hit_w + 10.0 &&
            y >= it->hit_y - 6.0  && y <= it->hit_y + it->hit_h + 6.0) {
            picker_confirm_index(p, (int)i, false);
            return;
        }
    }
}

static gboolean on_picker_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer userdata) {
    (void)widget;
    PickerApp *p = (PickerApp *)userdata;

    gint64 frame_us = clock ? gdk_frame_clock_get_frame_time(clock) : g_get_monotonic_time();
    double dt = 0.016;
    if (p->last_frame_us > 0 && frame_us > p->last_frame_us) {
        dt = CLAMP((double)(frame_us - p->last_frame_us) / 1e6, 0.001, 0.05);
    }
    p->last_frame_us = frame_us;
    p->last_dt   = dt;
    p->anim_time += dt;

    double enter = CLAMP(vox_spring_step(&p->enter_spring, 1.0, dt), 0.0, 1.0);
    if (fabs(1.0 - enter) < 0.003 && fabs(p->enter_spring.velocity) < 0.05) {
        vox_spring_reset(&p->enter_spring, 1.0);
        enter = 1.0;
    }

    vox_spring_step(&p->scroll_spring, (double)p->selected_idx, dt);
    if (fabs((double)p->selected_idx - p->scroll_spring.value) < 0.003 &&
        fabs(p->scroll_spring.velocity) < 0.05) {
        vox_spring_reset(&p->scroll_spring, (double)p->selected_idx);
    }

    int m = (int)lrint((double)p->cfg->edge_margin_px - 20.0 * (1.0 - enter));
    picker_apply_edge_margin(p, MAX(4, m));
    gtk_widget_set_opacity(p->win, enter);
    gtk_widget_queue_draw(p->glow_area);
    return G_SOURCE_CONTINUE;
}

/* Paint bezel-welded dark scrim + 3-color ambient glow + floating depth-of-field history wheel! */
static void on_draw_picker(GtkDrawingArea *area, cairo_t *cr, int w, int h_px, gpointer userdata) {
    (void)area;
    PickerApp *p = (PickerApp *)userdata;

    double pw = (double)PICKER_PILL_W;
    double ph = 46.0;
    double cx = (double)w * 0.5;
    double cy = (double)h_px * 0.5;
    double pill_left  = cx - pw * 0.5;
    double pill_right = cx + pw * 0.5;
    double pill_top   = cy - ph * 0.5;
    double pill_bot   = cy + ph * 0.5;

    graphene_rect_t bounds;
    if (gtk_widget_compute_bounds(p->pill, p->glow_area, &bounds) && bounds.size.width > 1.0f) {
        pill_left  = (double)bounds.origin.x;
        pill_right = pill_left + (double)bounds.size.width;
        cx         = pill_left + (double)bounds.size.width * 0.5;
        cy         = (double)bounds.origin.y + (double)bounds.size.height * 0.5;
        pw         = (double)bounds.size.width;
        ph         = (double)bounds.size.height;
        pill_top   = (double)bounds.origin.y;
        pill_bot   = pill_top + ph;
    }

    double enter = CLAMP(p->enter_spring.value, 0.0, 1.0);

    /* 1. Signature bezel-welded dark contrast veil + 3-color ambient glow */
    RosieFrame frame = {
        .width          = (double)w,
        .height         = (double)h_px,
        .pill_w         = pw,
        .pill_h         = ph,
        .pill_cx        = cx,
        .pill_cy        = cy,
        .anim_time      = p->anim_time,
        .voice_level    = 0.30,
        .enter_progress = enter,
        .edit_mode      = false,
        .active_lang    = p->active_lang,
        .mode           = VOX_MODE_RECORDING,
    };
    vox_render_ambient_glow(cr, &frame, p->cfg, &p->theme);

    /* Clear hit boxes first */
    for (guint i = 0; i < p->filtered->len; i++) {
        ((PickerItem *)g_ptr_array_index(p->filtered, i))->hit_valid = false;
    }
    if (p->filtered->len == 0 || enter <= 0.02) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    bool place_above = picker_places_above(p);
    VoxPosition pos = p->cfg->position;
    int align = 0; /* 0=center, -1=left, +1=right */
    double anchor_x = round(cx);
    if (pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_TOP_LEFT) {
        align    = -1;
        anchor_x = round(pill_left);
    } else if (pos == VOX_POS_BOTTOM_RIGHT || pos == VOX_POS_TOP_RIGHT) {
        align    = +1;
        anchor_x = round(pill_right);
    }

    /* Smooth continuous wheel index:
     * When selected == 0 (newest), slot 0 sits right next to the pill (no empty gap!).
     * As you scroll into older items (>= 1), 1 newer context item stays visible between
     * the focused item and the search pill while older items float & blur away!
     */
    double s_pos      = p->scroll_spring.value;
    double focus_slot = fmin(s_pos, 1.0); /* smoothly glides 0.0 -> 1.0 */
    int i_min = MAX(0, (int)floor(s_pos) - 2);
    int i_max = MIN((int)p->filtered->len - 1, (int)ceil(s_pos) + PICKER_VIS_RADIUS);

    /* Ensure bitmaps for visible window and compute a CONTINUOUS, non-popping mist envelope
     * (weighted smoothly by item visibility instead of hard integer threshold cutoffs!).
     */
    double weighted_w_num = 0.0, weighted_w_den = 0.0;
    for (int i = i_min; i <= i_max; i++) {
        PickerItem *it = (PickerItem *)g_ptr_array_index(p->filtered, (guint)i);
        ensure_item_surfaces(p, it, dev_scale);
        double d = fabs((double)i - s_pos);
        double wgt = exp(-0.7 * d * d);
        weighted_w_num += it->width * wgt;
        weighted_w_den += wgt;
    }

    double smooth_w = (weighted_w_den > 1e-4) ? fmax(220.0, weighted_w_num / weighted_w_den) : 320.0;
    double vis_rows = fmin((double)p->filtered->len, 4.2);
    double span_h   = vis_rows * PICKER_ROW_STEP;
    double target_mcx = anchor_x;
    if (align < 0)      target_mcx = anchor_x + smooth_w * 0.5;
    else if (align > 0) target_mcx = anchor_x - smooth_w * 0.5;
    double target_mcy = place_above
        ? (pill_top - PICKER_GAP_FROM_PILL - span_h * 0.48)
        : (pill_bot + PICKER_GAP_FROM_PILL + span_h * 0.48);
    double target_mrx = fmax(180.0, smooth_w * 0.68 + 86.0);
    double target_mry = fmax(68.0,  span_h * 0.72 + 54.0);

    double mdt = (p->last_dt > 0.0) ? p->last_dt : 0.016;
    if (!p->mist_init) {
        vox_spring_reset(&p->mist_cx_s, target_mcx);
        vox_spring_reset(&p->mist_cy_s, target_mcy);
        vox_spring_reset(&p->mist_rx_s, target_mrx);
        vox_spring_reset(&p->mist_ry_s, target_mry);
        p->mist_init = true;
    } else {
        vox_spring_step(&p->mist_cx_s, target_mcx, mdt);
        vox_spring_step(&p->mist_cy_s, target_mcy, mdt);
        vox_spring_step(&p->mist_rx_s, target_mrx, mdt);
        vox_spring_step(&p->mist_ry_s, target_mry, mdt);
    }

    /* 2. Ultra-soft, completely steady readability mist floating behind the history wheel. */
    paint_list_mist(
        p, cr,
        p->mist_cx_s.value, p->mist_cy_s.value,
        p->mist_rx_s.value, p->mist_ry_s.value,
        enter
    );

    /* 3. Paint floating items with smooth depth-of-field scale, opacity, and optical blur! */
    for (int i = i_min; i <= i_max; i++) {
        PickerItem *it = (PickerItem *)g_ptr_array_index(p->filtered, (guint)i);
        double rel  = (double)i - s_pos;
        double d    = fabs(rel);
        double slot = rel + focus_slot;
        if (d > 4.1 || slot < -0.45) continue;

        /* Tasteful, readable focal hierarchy:
         *   d=0 (selected) : scale 1.00 (18.5px bold), alpha 1.00, 100% sharp
         *   d=1            : scale 0.87 (16px),        alpha 0.68, slight optical soften
         *   d=2            : scale 0.78 (14.4px),      alpha 0.42, soft blur
         *   d=3            : scale 0.72 (13.3px),      alpha 0.22, blended blur
         *   d=4            : scale 0.68,               alpha 0.05, fades out
         */
        double sc    = 0.68 + 0.32 * exp(-0.55 * d);
        double alpha = exp(-0.46 * d * d) * (1.0 - CLAMP((d - 2.8) / 1.3, 0.0, 1.0)) * enter;
        if (slot < 0.0) alpha *= CLAMP(1.0 + slot * 2.2, 0.0, 1.0);
        if (alpha <= 0.015) continue;

        /* Subtle extra vertical breathing room around the focused item */
        double spread = (rel > 0.0) ? (5.0 * fmin(1.0, rel)) : (5.0 * fmax(-1.0, rel));
        double y_center = place_above
            ? (pill_top - PICKER_GAP_FROM_PILL - 13.0 - slot * PICKER_ROW_STEP - spread)
            : (pill_bot + PICKER_GAP_FROM_PILL + 13.0 + slot * PICKER_ROW_STEP + spread);

        if (y_center < 16.0 || y_center > (double)h_px - 16.0) continue;

        double vis_w = it->width  * sc;
        double vis_h = it->height * sc;
        double draw_x = anchor_x - vis_w * 0.5;
        if (align < 0)      draw_x = anchor_x;
        else if (align > 0) draw_x = anchor_x - vis_w;
        double draw_y = y_center - vis_h * 0.5;

        it->hit_x     = draw_x;
        it->hit_y     = draw_y;
        it->hit_w     = vis_w;
        it->hit_h     = vis_h;
        it->hit_valid = true;

        /* Smoothly crossfade from razor-sharp bold surface -> optically blurred thinner surface! */
        double blur_mix = CLAMP((d - 0.55) / 1.75, 0.0, 1.0);
        double sharp_a  = alpha * (1.0 - blur_mix);
        double blur_a   = alpha * blur_mix;

        bool is_exact = (fabs(sc - 1.0) < 0.002 && blur_mix < 0.002);
        cairo_filter_t filt = is_exact ? CAIRO_FILTER_NEAREST : CAIRO_FILTER_BILINEAR;

        cairo_save(cr);
        cairo_translate(cr, is_exact ? round(draw_x) : draw_x, is_exact ? round(draw_y) : draw_y);
        if (!is_exact) cairo_scale(cr, sc, sc);
        cairo_translate(cr, -ITEM_SURF_PAD, -ITEM_SURF_PAD);

        if (blur_a > 0.01 && it->blur_surf) {
            cairo_set_source_surface(cr, it->blur_surf, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
            cairo_paint_with_alpha(cr, blur_a);
        }
        if (sharp_a > 0.01 && it->sharp_surf) {
            cairo_set_source_surface(cr, it->sharp_surf, 0.0, 0.0);
            cairo_pattern_set_filter(cairo_get_source(cr), filt);
            cairo_paint_with_alpha(cr, sharp_a);
        }
        cairo_restore(cr);
    }
}

static char *build_picker_css(const VoxTheme *t) {
    const char *sans = "\"Adwaita Sans\", \"Fira Sans\", \"Noto Sans\", sans-serif";
    int bg_r = (int)(t->surface_container_high.r * 255.0 * 0.28 + 5.0);
    int bg_g = (int)(t->surface_container_high.g * 255.0 * 0.28 + 6.0);
    int bg_b = (int)(t->surface_container_high.b * 255.0 * 0.28 + 8.0);

    /* Exact same pure borderless smoked-obsidian glass pill as the live dictation HUD! */
    return g_strdup_printf(
        "window { background-color: transparent; }\n"
        ".picker-pill {\n"
        "  background-color: rgba(%d, %d, %d, 0.87);\n"
        "  background-image: linear-gradient(180deg, rgba(255,255,255,0.055) 0%%, rgba(255,255,255,0.01) 42%%, rgba(0,0,0,0.16) 100%%);\n"
        "  border: none;\n"
        "  border-radius: 999px;\n"
        "  padding: 6px 18px 6px 18px;\n"
        "  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.44);\n"
        "}\n"
        ".picker-search {\n"
        "  background: transparent;\n"
        "  color: %s;\n"
        "  caret-color: %s;\n"
        "  border: none;\n"
        "  outline: none;\n"
        "  box-shadow: none;\n"
        "  padding: 4px 2px;\n"
        "  font-family: %s;\n"
        "  font-size: 14px;\n"
        "  font-weight: 500;\n"
        "}\n"
        ".picker-search placeholder { color: rgba(225, 232, 229, 0.42); }\n"
        ".picker-count {\n"
        "  color: rgba(225, 232, 229, 0.44);\n"
        "  font-family: %s;\n"
        "  font-size: 12px;\n"
        "  font-weight: 500;\n"
        "  font-feature-settings: \"tnum\";\n"
        "}\n",
        bg_r, bg_g, bg_b,
        t->hex_on_surface, t->hex_primary, sans,
        sans
    );
}

static void on_picker_activate(GtkApplication *app, gpointer userdata) {
    PickerApp *p = (PickerApp *)userdata;

    p->css_provider = gtk_css_provider_new();
    g_autofree char *css = build_picker_css(&p->theme);
    gtk_css_provider_load_from_string(p->css_provider, css);
    gtk_style_context_add_provider_for_display(
        gdk_display_get_default(),
        GTK_STYLE_PROVIDER(p->css_provider),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION
    );

    p->win = gtk_application_window_new(app);
    gtk_window_set_decorated(GTK_WINDOW(p->win), FALSE);
    gtk_window_set_resizable(GTK_WINDOW(p->win), FALSE);

    gtk_layer_init_for_window(GTK_WINDOW(p->win));
    gtk_layer_set_namespace(GTK_WINDOW(p->win), "rosie-hud");
    gtk_layer_set_layer(GTK_WINDOW(p->win), GTK_LAYER_SHELL_LAYER_OVERLAY);
    gtk_layer_set_keyboard_mode(GTK_WINDOW(p->win), GTK_LAYER_SHELL_KEYBOARD_MODE_EXCLUSIVE);
    gtk_layer_set_exclusive_zone(GTK_WINDOW(p->win), -1);

    GtkEventController *key_ctrl = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(key_ctrl, GTK_PHASE_CAPTURE);
    g_signal_connect(key_ctrl, "key-pressed", G_CALLBACK(on_key_pressed), p);
    gtk_widget_add_controller(p->win, key_ctrl);

    GtkEventController *scroll_ctrl = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
    g_signal_connect(scroll_ctrl, "scroll", G_CALLBACK(on_scroll), p);
    gtk_widget_add_controller(p->win, scroll_ctrl);

    p->overlay = gtk_overlay_new();

    p->glow_area = gtk_drawing_area_new();
    gtk_widget_set_hexpand(p->glow_area, TRUE);
    gtk_widget_set_vexpand(p->glow_area, TRUE);
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(p->glow_area), on_draw_picker, p, NULL);

    GtkGesture *click = gtk_gesture_click_new();
    g_signal_connect(click, "pressed", G_CALLBACK(on_click_pressed), p);
    gtk_widget_add_controller(p->glow_area, GTK_EVENT_CONTROLLER(click));

    gtk_overlay_set_child(GTK_OVERLAY(p->overlay), p->glow_area);

    /* Single sleek borderless smoked-obsidian search pill (NO nested cards!). */
    p->wrapper = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    p->pill    = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(p->pill, "picker-pill");
    gtk_widget_set_size_request(p->pill, PICKER_PILL_W, -1);

    p->search_entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(p->search_entry),
        p->allow_meetings_tab ? "Search history…  (Tab: Meetings)" : "Search history…");
    gtk_widget_add_css_class(p->search_entry, "picker-search");
    gtk_widget_set_hexpand(p->search_entry, TRUE);
    g_signal_connect(p->search_entry, "changed", G_CALLBACK(on_search_changed), p);

    p->count_label = gtk_label_new("");
    gtk_widget_add_css_class(p->count_label, "picker-count");
    gtk_widget_set_valign(p->count_label, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(p->pill), p->search_entry);
    gtk_box_append(GTK_BOX(p->pill), p->count_label);

    gtk_box_append(GTK_BOX(p->wrapper), p->pill);
    gtk_overlay_add_overlay(GTK_OVERLAY(p->overlay), p->wrapper);
    gtk_overlay_set_clip_overlay(GTK_OVERLAY(p->overlay), p->wrapper, FALSE);

    picker_apply_position(p);

    gtk_window_set_child(GTK_WINDOW(p->win), p->overlay);
    gtk_widget_set_opacity(p->win, 0.0);

    picker_rebuild_filtered(p, "");
    gtk_window_present(GTK_WINDOW(p->win));
    gtk_widget_grab_focus(p->search_entry);

    vox_spring_init(&p->enter_spring,  0.0, 220.0, 31.0);
    vox_spring_init(&p->scroll_spring, 0.0, 250.0, 33.0);
    vox_spring_init(&p->mist_cx_s,     0.0, 140.0, 26.0);
    vox_spring_init(&p->mist_cy_s,     0.0, 140.0, 26.0);
    vox_spring_init(&p->mist_rx_s,     0.0, 140.0, 26.0);
    vox_spring_init(&p->mist_ry_s,     0.0, 140.0, 26.0);
    p->last_dt = 0.016;
    p->tick_id = gtk_widget_add_tick_callback(p->win, on_picker_tick, p, NULL);
}

char *vox_picker_select_ex(
    const VoxConfig *cfg,
    const GPtrArray *entries,
    bool            *copy_only_out,
    bool            *switch_to_meetings_out
) {
    if (switch_to_meetings_out) *switch_to_meetings_out = false;
    if (!cfg || !entries) return NULL;
    if (entries->len == 0 && !switch_to_meetings_out) return NULL;

    VoxPaths paths = {0};
    vox_paths_init(&paths);
    PickerApp p = {
        .cfg                = cfg,
        .entries            = entries,
        .active_lang        = vox_active_language(&paths, cfg),
        .filtered           = g_ptr_array_new_with_free_func(picker_item_free),
        .font_desc          = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans 14"),
        .last_edge_margin   = -1,
        .allow_meetings_tab = (switch_to_meetings_out != NULL),
    };
    vox_paths_clear(&paths);
    g_autofree char *colors_path = vox_theme_colors_path();
    vox_theme_load(&p.theme, colors_path);

    p.app = gtk_application_new("io.github.rosie.Picker", G_APPLICATION_NON_UNIQUE);
    g_signal_connect(p.app, "activate", G_CALLBACK(on_picker_activate), &p);
    g_application_run(G_APPLICATION(p.app), 0, NULL);

    picker_teardown_window(&p);
    GdkDisplay *disp = gdk_display_get_default();
    if (disp) gdk_display_sync(disp);
    g_clear_pointer(&p.filtered, g_ptr_array_unref);
    g_clear_pointer(&p.active_lang, g_free);
    g_clear_pointer(&p.active_query, g_free);
    g_clear_pointer(&p.font_desc, pango_font_description_free);
    g_clear_pointer(&p.mist_surf, cairo_surface_destroy);
    g_clear_object(&p.css_provider);
    g_object_unref(p.app);

    if (copy_only_out)          *copy_only_out          = p.copy_only;
    if (switch_to_meetings_out) *switch_to_meetings_out = p.switch_to_meetings;
    return p.selected_text;
}

char *vox_picker_select(
    const VoxConfig *cfg,
    const GPtrArray *entries,
    bool            *copy_only_out
) {
    return vox_picker_select_ex(cfg, entries, copy_only_out, NULL);
}
