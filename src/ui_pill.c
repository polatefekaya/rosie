/* Shared Rosie Frosted Smoked-Obsidian Dock Pill & Vulkan GPU Ambient Glow Component.
 *
 * Verbatim rendering primitives extracted from `src/settings.c` so Quick Settings,
 * Meeting Hub, and Meeting Vault share literally identical typography, HiDPI glyph masks,
 * optical DoF blur, 4-stop mist, 4-stop clipped bottom aura, 20px slide, and 144 Hz GPU glow.
 */
#include "ui_pill.h"

#include "core/rosie_base.h"
#include "core/rosie_glow.h"

#include <gtk4-layer-shell.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define DOCK_TEXT_CACHE_CAP 128
#define DOCK_TEXT_CACHE_PAD 4.0

typedef struct {
    char             key[112];
    cairo_surface_t *mask;      /* CAIRO_FORMAT_A8 crisp HiDPI glyph mask */
    cairo_surface_t *blur_mask; /* CAIRO_FORMAT_A8 pre-baked 1.6px DoF blur twin */
    double           w;
    double           h;
    double           scale;
} DockCachedMask;

struct VoxDockRenderer {
    uint8_t         *glow_rgba;
    cairo_surface_t *aura_mask;
    cairo_surface_t *mist_surf;
    DockCachedMask   text_cache[DOCK_TEXT_CACHE_CAP];
    int              text_cache_count;
};

static void clear_text_cache(VoxDockRenderer *r) {
    if (!r) return;
    for (int i = 0; i < r->text_cache_count; i++) {
        g_clear_pointer(&r->text_cache[i].mask,      cairo_surface_destroy);
        g_clear_pointer(&r->text_cache[i].blur_mask, cairo_surface_destroy);
    }
    r->text_cache_count = 0;
}

VoxDockRenderer *vox_dock_renderer_new(void) {
    VoxDockRenderer *r = g_new0(VoxDockRenderer, 1);
    r->glow_rgba = g_malloc0((size_t)VOX_DOCK_GLOW_TEX_W * (size_t)VOX_DOCK_GLOW_TEX_H * 4U);
    return r;
}

void vox_dock_renderer_free(VoxDockRenderer *r) {
    if (!r) return;
    clear_text_cache(r);
    g_clear_pointer(&r->aura_mask, cairo_surface_destroy);
    g_clear_pointer(&r->mist_surf, cairo_surface_destroy);
    g_clear_pointer(&r->glow_rgba, g_free);
    g_free(r);
}

char *vox_dock_build_pill_css(const VoxTheme *theme, const char *pill_class) {
    const char *cls = (pill_class && *pill_class) ? pill_class : "rosie-dock-pill";
    int bg_r = 11, bg_g = 12, bg_b = 15;
    if (theme) {
        bg_r = (int)(theme->surface_container_high.r * 255.0 * 0.28 + 5.0);
        bg_g = (int)(theme->surface_container_high.g * 255.0 * 0.28 + 6.0);
        bg_b = (int)(theme->surface_container_high.b * 255.0 * 0.28 + 8.0);
    }
    return g_strdup_printf(
        "window, window.background { background: transparent; }\n"
        ".%s {\n"
        "  background-color: rgba(%d, %d, %d, 0.87);\n"
        "  background-image: linear-gradient(180deg,\n"
        "    rgba(255, 255, 255, 0.055) 0%%,\n"
        "    rgba(255, 255, 255, 0.010) 42%%,\n"
        "    rgba(0, 0, 0, 0.16) 100%%);\n"
        "  border: none;\n"
        "  border-radius: 999px;\n"
        "  box-shadow: 0 10px 28px rgba(0, 0, 0, 0.44);\n"
        "}\n",
        cls, bg_r, bg_g, bg_b
    );
}

bool vox_dock_places_above(VoxPosition pos) {
    return !(pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT);
}

void vox_dock_apply_position(
    GtkWindow       *win,
    GtkWidget       *overlay,
    GtkWidget       *bg_area,
    GtkWidget       *wrapper,
    const VoxConfig *cfg
) {
    if (!win || !overlay || !bg_area || !wrapper || !cfg) return;
    VoxPosition pos = cfg->position;
    int em = cfg->edge_margin_px;
    int sm = cfg->side_margin_px;

    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP,    FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,   FALSE);
    gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT,  FALSE);

    gtk_widget_set_margin_top(wrapper, 0);
    gtk_widget_set_margin_bottom(wrapper, 0);
    gtk_widget_set_margin_start(wrapper, 0);
    gtk_widget_set_margin_end(wrapper, 0);

    gtk_widget_set_size_request(overlay, VOX_DOCK_SURF_W, VOX_DOCK_SURF_H);
    gtk_widget_set_size_request(bg_area, VOX_DOCK_SURF_W, VOX_DOCK_SURF_H);
    gtk_window_set_default_size(win, VOX_DOCK_SURF_W, VOX_DOCK_SURF_H);

    if (pos == VOX_POS_BOTTOM_CENTER || pos == VOX_POS_BOTTOM_LEFT || pos == VOX_POS_BOTTOM_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_BOTTOM, TRUE);
        if (pos == VOX_POS_BOTTOM_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_BOTTOM_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(wrapper, GTK_ALIGN_END);
        gtk_widget_set_margin_bottom(wrapper, em);
        if (pos == VOX_POS_BOTTOM_LEFT) {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(wrapper, sm);
        } else if (pos == VOX_POS_BOTTOM_RIGHT) {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(wrapper, sm);
        } else {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_CENTER);
        }
    } else if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_TOP, TRUE);
        if (pos == VOX_POS_TOP_LEFT)  gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_LEFT,  TRUE);
        if (pos == VOX_POS_TOP_RIGHT) gtk_layer_set_anchor(win, GTK_LAYER_SHELL_EDGE_RIGHT, TRUE);
        gtk_widget_set_valign(wrapper, GTK_ALIGN_START);
        gtk_widget_set_margin_top(wrapper, em);
        if (pos == VOX_POS_TOP_LEFT) {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_START);
            gtk_widget_set_margin_start(wrapper, sm);
        } else if (pos == VOX_POS_TOP_RIGHT) {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_END);
            gtk_widget_set_margin_end(wrapper, sm);
        } else {
            gtk_widget_set_halign(wrapper, GTK_ALIGN_CENTER);
        }
    } else {
        gtk_widget_set_valign(wrapper, GTK_ALIGN_END);
        gtk_widget_set_halign(wrapper, GTK_ALIGN_CENTER);
        gtk_widget_set_margin_bottom(wrapper, em);
    }
}

void vox_dock_apply_edge_margin(
    GtkWidget       *wrapper,
    const VoxConfig *cfg,
    double           enter_progress,
    int             *last_margin_io
) {
    if (!wrapper || !cfg) return;
    int em = (int)lrint((double)cfg->edge_margin_px - 20.0 * (1.0 - CLAMP(enter_progress, 0.0, 1.0)));
    if (em < 4) em = 4;
    if (last_margin_io && em == *last_margin_io) return;
    if (last_margin_io) *last_margin_io = em;

    VoxPosition pos = cfg->position;
    if (pos == VOX_POS_TOP_CENTER || pos == VOX_POS_TOP_LEFT || pos == VOX_POS_TOP_RIGHT) {
        gtk_widget_set_margin_top(wrapper, em);
    } else {
        gtk_widget_set_margin_bottom(wrapper, em);
    }
}

void vox_dock_snapshot_glow_palette(
    VoxDockRenderer *r,
    GtkSnapshot     *snap,
    int              surf_w,
    int              surf_h,
    double           pill_cx,
    double           pill_cy,
    double           pill_w,
    double           pill_h,
    const VoxConfig *cfg,
    const VoxRgb     pal[3],
    double           enter_progress,
    double           voice_level,
    double           anim_time
) {
    if (!r || !r->glow_rgba || !snap || !cfg || !pal) return;
    if (surf_w <= 4 || surf_h <= 4 || enter_progress <= 0.005) return;

    RosieGlowParams gp = {
        .surf_w         = (double)surf_w,
        .surf_h         = (double)surf_h,
        .pill_w         = pill_w,
        .pill_h         = pill_h,
        .pill_cx        = pill_cx,
        .pill_cy        = pill_cy,
        .position       = cfg->position,
        .mode           = ROSIE_GLOW_RECORDING,
        .palette        = { { pal[0].r, pal[0].g, pal[0].b },
                            { pal[1].r, pal[1].g, pal[1].b },
                            { pal[2].r, pal[2].g, pal[2].b } },
        .glow_intensity = cfg->glow_intensity,
        .enter_progress = enter_progress,
        .voice_level    = CLAMP(voice_level, 0.18, 1.0),
        .anim_time      = anim_time,
        .edit_mode      = false,
    };
    rosie_glow_render_bgra(r->glow_rgba, VOX_DOCK_GLOW_TEX_W, VOX_DOCK_GLOW_TEX_H, &gp);

    GBytes *bytes = g_bytes_new_static(
        r->glow_rgba,
        (size_t)VOX_DOCK_GLOW_TEX_W * (size_t)VOX_DOCK_GLOW_TEX_H * 4U
    );
    GdkTexture *tex = gdk_memory_texture_new(
        VOX_DOCK_GLOW_TEX_W, VOX_DOCK_GLOW_TEX_H,
        GDK_MEMORY_B8G8R8A8_PREMULTIPLIED,
        bytes,
        (size_t)VOX_DOCK_GLOW_TEX_W * 4U
    );
    g_bytes_unref(bytes);
    graphene_rect_t full = GRAPHENE_RECT_INIT(0.0f, 0.0f, (float)surf_w, (float)surf_h);
    gtk_snapshot_append_scaled_texture(snap, tex, GSK_SCALING_FILTER_LINEAR, &full);
    g_object_unref(tex);
}

void vox_dock_snapshot_glow(
    VoxDockRenderer *r,
    GtkSnapshot     *snap,
    int              surf_w,
    int              surf_h,
    double           pill_cx,
    double           pill_cy,
    double           pill_w,
    double           pill_h,
    const VoxConfig *cfg,
    const VoxTheme  *theme,
    const char      *active_lang,
    double           enter_progress,
    double           voice_level,
    double           anim_time
) {
    if (!cfg || !theme) return;
    VoxRgb pal[3];
    vox_render_resolve_palette_for_lang(cfg, theme, active_lang, pal);
    vox_dock_snapshot_glow_palette(r, snap, surf_w, surf_h, pill_cx, pill_cy, pill_w, pill_h,
                                   cfg, pal, enter_progress, voice_level, anim_time);
}

/* Verbatim `settings.c` 4-stop readability mist (<= 0.66 alpha -> Hyprland blurs ONLY the pill!). */
void vox_dock_paint_soft_mist(
    VoxDockRenderer *r,
    cairo_t         *cr,
    double           cx,
    double           cy,
    double           rx,
    double           ry,
    double           alpha
) {
    if (!r || !cr || alpha <= 0.01) return;
    const int qw = 256, qh = 128;
    if (!r->mist_surf) {
        r->mist_surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, qw, qh);
        cairo_t *mcr = cairo_create(r->mist_surf);
        cairo_translate(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_scale(mcr, (double)qw * 0.5, (double)qh * 0.5);
        cairo_pattern_t *mist = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(mist, 0.00, 0.014, 0.018, 0.030, 0.66);
        cairo_pattern_add_color_stop_rgba(mist, 0.44, 0.014, 0.018, 0.030, 0.50);
        cairo_pattern_add_color_stop_rgba(mist, 0.76, 0.014, 0.018, 0.030, 0.18);
        cairo_pattern_add_color_stop_rgba(mist, 1.00, 0.014, 0.018, 0.030, 0.00);
        cairo_set_source(mcr, mist);
        cairo_paint(mcr);
        cairo_pattern_destroy(mist);
        cairo_destroy(mcr);
    }
    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)qw, (ry * 2.0) / (double)qh);
    cairo_set_source_surface(cr, r->mist_surf, 0.0, 0.0);
    cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BILINEAR);
    cairo_paint_with_alpha(cr, alpha);
    cairo_restore(cr);
}

/* Verbatim `settings.c` 4-stop soft radial aura (dreamy frosted bottom glow). */
void vox_dock_paint_soft_aura(
    VoxDockRenderer *r,
    cairo_t         *cr,
    double           cx,
    double           cy,
    double           rx,
    double           ry,
    VoxRgb           rgb,
    double           alpha
) {
    if (!r || !cr || alpha <= 0.01 || rx <= 1.0 || ry <= 1.0) return;
    const int sz = 64;
    if (!r->aura_mask) {
        r->aura_mask = cairo_image_surface_create(CAIRO_FORMAT_A8, sz, sz);
        cairo_t *acr = cairo_create(r->aura_mask);
        cairo_translate(acr, (double)sz * 0.5, (double)sz * 0.5);
        cairo_scale(acr, (double)sz * 0.5, (double)sz * 0.5);
        cairo_pattern_t *g = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
        cairo_pattern_add_color_stop_rgba(g, 0.00, 1.0, 1.0, 1.0, 0.36);
        cairo_pattern_add_color_stop_rgba(g, 0.45, 1.0, 1.0, 1.0, 0.16);
        cairo_pattern_add_color_stop_rgba(g, 0.80, 1.0, 1.0, 1.0, 0.03);
        cairo_pattern_add_color_stop_rgba(g, 1.00, 1.0, 1.0, 1.0, 0.00);
        cairo_set_source(acr, g);
        cairo_paint(acr);
        cairo_pattern_destroy(g);
        cairo_destroy(acr);
    }
    cairo_save(cr);
    cairo_translate(cr, cx - rx, cy - ry);
    cairo_scale(cr, (rx * 2.0) / (double)sz, (ry * 2.0) / (double)sz);
    cairo_pattern_t *pat = cairo_pattern_create_for_surface(r->aura_mask);
    cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
    cairo_set_source_rgba(cr, rgb.r, rgb.g, rgb.b, CLAMP(alpha, 0.0, 1.0));
    cairo_mask(cr, pat);
    cairo_pattern_destroy(pat);
    cairo_restore(cr);
}

/* Fast O(w*h) 2-pass separable box blur on 1-byte CAIRO_FORMAT_A8 alpha masks (verbatim `settings.c`). */
static void blur_a8_inplace(cairo_surface_t *surf, int radius) {
    if (!surf || radius <= 0) return;
    cairo_surface_flush(surf);
    int w = cairo_image_surface_get_width(surf);
    int h = cairo_image_surface_get_height(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint8_t *data = cairo_image_surface_get_data(surf);
    if (!data || w <= 2 || h <= 2) return;

    g_autofree uint8_t *tmp = g_malloc0((size_t)stride * (size_t)h);
    int diam = radius * 2 + 1;

    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++) {
            const uint8_t *src = data + (size_t)y * (size_t)stride;
            uint8_t       *dst = tmp  + (size_t)y * (size_t)stride;
            int sum = 0;
            for (int k = -radius; k <= radius; k++) sum += src[CLAMP(k, 0, w - 1)];
            for (int x = 0; x < w; x++) {
                dst[x] = (uint8_t)(sum / diam);
                sum += (int)src[CLAMP(x + radius + 1, 0, w - 1)] - (int)src[CLAMP(x - radius, 0, w - 1)];
            }
        }
        for (int x = 0; x < w; x++) {
            int sum = 0;
            for (int k = -radius; k <= radius; k++) sum += tmp[(size_t)CLAMP(k, 0, h - 1) * (size_t)stride + (size_t)x];
            for (int y = 0; y < h; y++) {
                data[(size_t)y * (size_t)stride + (size_t)x] = (uint8_t)(sum / diam);
                sum += (int)tmp[(size_t)CLAMP(y + radius + 1, 0, h - 1) * (size_t)stride + (size_t)x]
                     - (int)tmp[(size_t)CLAMP(y - radius,     0, h - 1) * (size_t)stride + (size_t)x];
            }
        }
    }
    cairo_surface_mark_dirty(surf);
}

static const DockCachedMask *get_cached_mask(
    VoxDockRenderer *r, const char *text, int size_pt, int weight, double dev_scale
) {
    if (!r || !text || !*text) return NULL;
    char key[112];
    snprintf(key, sizeof(key), "%d:%d:%s", size_pt, weight, text);

    for (int i = 0; i < r->text_cache_count; i++) {
        if (strcmp(r->text_cache[i].key, key) == 0 &&
            fabs(r->text_cache[i].scale - dev_scale) < 0.01) {
            return &r->text_cache[i];
        }
    }

    if (r->text_cache_count >= DOCK_TEXT_CACHE_CAP) {
        clear_text_cache(r);
    }
    DockCachedMask *cm = &r->text_cache[r->text_cache_count++];
    memset(cm, 0, sizeof(*cm));
    rosie_strlcpy(cm->key, key, sizeof(cm->key));
    cm->scale = dev_scale;

    cairo_surface_t *meas = cairo_image_surface_create(CAIRO_FORMAT_A8, 1, 1);
    cairo_t *mcr = cairo_create(meas);
    PangoLayout *ly = pango_cairo_create_layout(mcr);
    PangoFontDescription *fd = pango_font_description_from_string("Adwaita Sans, Fira Sans, Noto Sans");
    pango_font_description_set_size(fd, size_pt * PANGO_SCALE);
    pango_font_description_set_weight(fd, (PangoWeight)weight);
    pango_layout_set_font_description(ly, fd);
    pango_font_description_free(fd);
    pango_layout_set_text(ly, text, -1);

    int pw = 0, ph = 0;
    pango_layout_get_pixel_size(ly, &pw, &ph);
    cm->w = (double)MAX(1, pw);
    cm->h = (double)MAX(1, ph);

    const double pad = DOCK_TEXT_CACHE_PAD + 4.0;
    int sw = (int)ceil((cm->w + pad * 2.0) * dev_scale);
    int sh = (int)ceil((cm->h + pad * 2.0) * dev_scale);

    cm->mask = cairo_image_surface_create(CAIRO_FORMAT_A8, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(cm->mask, dev_scale, dev_scale);
    cairo_t *tcr = cairo_create(cm->mask);
    cairo_move_to(tcr, pad, pad);
    cairo_set_source_rgba(tcr, 1.0, 1.0, 1.0, 1.0);
    pango_cairo_show_layout(tcr, ly);
    cairo_destroy(tcr);

    cm->blur_mask = cairo_image_surface_create(CAIRO_FORMAT_A8, MAX(1, sw), MAX(1, sh));
    cairo_surface_set_device_scale(cm->blur_mask, dev_scale, dev_scale);
    cairo_t *bcr = cairo_create(cm->blur_mask);
    cairo_move_to(bcr, pad, pad);
    cairo_set_source_rgba(bcr, 1.0, 1.0, 1.0, 1.0);
    pango_cairo_show_layout(bcr, ly);
    cairo_destroy(bcr);
    blur_a8_inplace(cm->blur_mask, MAX(1, (int)lrint(1.6 * dev_scale)));

    g_object_unref(ly);
    cairo_destroy(mcr);
    cairo_surface_destroy(meas);
    return cm;
}

static void blit_mask_pass(
    cairo_t *cr, cairo_surface_t *surf, double x, double cy,
    double ox, double oy, double scale, double r, double g, double b, double a,
    bool shadow, bool use_bilinear
) {
    if (!surf || a <= 0.008) return;
    const double pad = DOCK_TEXT_CACHE_PAD + 4.0;
    cairo_pattern_t *pat = cairo_pattern_create_for_surface(surf);
    cairo_pattern_set_filter(pat, use_bilinear ? CAIRO_FILTER_BILINEAR : CAIRO_FILTER_NEAREST);

    if (shadow) {
        cairo_save(cr);
        if (use_bilinear) {
            cairo_translate(cr, x, cy + 1.8);
            cairo_scale(cr, scale, scale);
            cairo_translate(cr, ox - pad, oy - pad);
        } else {
            cairo_translate(cr, round(x + ox) - pad, round(cy + oy + 1.8) - pad);
        }
        cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.72 * a);
        cairo_mask(cr, pat);
        cairo_restore(cr);
    }

    cairo_save(cr);
    if (use_bilinear) {
        cairo_translate(cr, x, cy);
        cairo_scale(cr, scale, scale);
        cairo_translate(cr, ox - pad, oy - pad);
    } else {
        cairo_translate(cr, round(x + ox) - pad, round(cy + oy) - pad);
    }
    cairo_set_source_rgba(cr, r, g, b, a);
    cairo_mask(cr, pat);
    cairo_restore(cr);
    cairo_pattern_destroy(pat);
}

void vox_dock_draw_text_dof(
    VoxDockRenderer *r,
    cairo_t         *cr,
    const char      *text,
    double           x,
    double           cy,
    int              align,
    int              size_pt,
    int              weight,
    double           scale,
    double           blur_mix,
    double           cr_r,
    double           cr_g,
    double           cr_b,
    double           alpha,
    bool             with_shadow,
    bool             is_moving
) {
    if (!r || !cr || !text || !*text || alpha <= 0.01 || scale <= 0.05) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    const DockCachedMask *cm = get_cached_mask(r, text, size_pt, weight, dev_scale);
    if (!cm || !cm->mask) return;

    double bm = CLAMP(blur_mix, 0.0, 1.0);
    bool use_bilinear = is_moving || (fabs(scale - 1.0) > 0.004) || (bm > 0.01);
    double ox = (align == 0) ? (-cm->w * 0.5) : ((align > 0) ? (-cm->w) : 0.0);
    double oy = -cm->h * 0.5;

    if (bm < 0.99) {
        blit_mask_pass(cr, cm->mask, x, cy, ox, oy, scale, cr_r, cr_g, cr_b, alpha * (1.0 - bm), with_shadow, use_bilinear);
    }
    if (bm > 0.01 && cm->blur_mask) {
        blit_mask_pass(cr, cm->blur_mask, x, cy, ox, oy, scale, cr_r, cr_g, cr_b, alpha * bm, with_shadow && bm < 0.7, true);
    }
}

void vox_dock_draw_text_smooth(
    VoxDockRenderer *r,
    cairo_t         *cr,
    const char      *text,
    double           x,
    double           cy,
    int              align,
    int              size_pt,
    int              weight,
    double           scale,
    double           cr_r,
    double           cr_g,
    double           cr_b,
    double           alpha,
    bool             with_shadow,
    bool             is_moving
) {
    vox_dock_draw_text_dof(
        r, cr, text, x, cy, align, size_pt, weight, scale, 0.0,
        cr_r, cr_g, cr_b, alpha, with_shadow, is_moving
    );
}

static void rounded_rect_path(cairo_t *cr, double x, double y, double w, double h, double rad) {
    if (rad > h * 0.5) rad = h * 0.5;
    if (rad > w * 0.5) rad = w * 0.5;
    cairo_new_sub_path(cr);
    cairo_arc(cr, x + w - rad, y + rad,     rad, -M_PI * 0.5, 0.0);
    cairo_arc(cr, x + w - rad, y + h - rad, rad,  0.0,        M_PI * 0.5);
    cairo_arc(cr, x + rad,     y + h - rad, rad,  M_PI * 0.5, M_PI);
    cairo_arc(cr, x + rad,     y + rad,     rad,  M_PI,       M_PI * 1.5);
    cairo_close_path(cr);
}

double vox_dock_measure_ideal_width(
    VoxDockRenderer   *r,
    const char *const *labels,
    int                count,
    double             min_w,
    double             max_w
) {
    if (!r || !labels || count <= 0) return min_w;
    if (count > ROSIE_DOCK_MAX_ITEMS) count = ROSIE_DOCK_MAX_ITEMS;

    double sum = 0.0;
    for (int i = 0; i < count; i++) {
        const DockCachedMask *cm = get_cached_mask(r, labels[i] ? labels[i] : "", 12, 600, 1.0);
        sum += cm ? cm->w : 52.0;
    }

    double ideal = sum * 1.04 + 48.0 + (double)(count > 1 ? count - 1 : 0) * 26.0;
    if (ideal < min_w) ideal = min_w;
    if (ideal > max_w) ideal = max_w;
    return ideal;
}

void vox_dock_draw_rail(
    VoxDockRenderer      *r,
    cairo_t              *cr,
    int                   width,
    int                   height,
    const RosieDockState *dock,
    const char *const    *labels,
    int                   count,
    const VoxRgb          cols[3],
    double                enter_progress,
    double                focus_k,
    RosieDockLayout      *layout_out
) {
    if (!r || !cr || !dock || !labels || count <= 0 || enter_progress <= 0.01) return;
    if (count > ROSIE_DOCK_MAX_ITEMS) count = ROSIE_DOCK_MAX_ITEMS;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    double base_w[ROSIE_DOCK_MAX_ITEMS];
    for (int i = 0; i < count; i++) {
        const DockCachedMask *cm = get_cached_mask(r, labels[i] ? labels[i] : "", 12, 600, dev_scale);
        base_w[i] = cm ? cm->w : 50.0;
    }

    RosieDockLayout layout;
    rosie_dock_compute_layout(dock, base_w, count, (double)width, focus_k, &layout);
    if (layout_out) *layout_out = layout;

    VoxRgb ac = {
        CLAMP(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        CLAMP(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };
    double rail_hi = 0.70 + 0.30 * CLAMP(focus_k, 0.0, 1.0);
    double cy      = (double)height * 0.5;

    /* 1. Verbatim `settings.c` clipped half-ellipse in-place bottom glow rising from y = height + 2.0 */
    cairo_save(cr);
    rounded_rect_path(cr, 0.0, 0.0, (double)width, (double)height, (double)height * 0.5);
    cairo_clip(cr);
    for (int i = 0; i < count; i++) {
        double gw = CLAMP(dock->glow_springs[i].value, 0.0, 1.0);
        if (gw <= 0.01) continue;
        double ga    = gw * rail_hi * enter_progress;
        double gw_rx = fmax(34.0, layout.vis_w[i] * 0.62 + 12.0);
        vox_dock_paint_soft_aura(r, cr, layout.slot_cx[i], (double)height + 2.0, gw_rx + 14.0, 26.0, cols[0], ga * 0.95);
        vox_dock_paint_soft_aura(r, cr, layout.slot_cx[i], (double)height + 2.0, gw_rx * 0.72, 15.0, ac,      ga * 1.05);
    }
    cairo_restore(cr);

    /* 2. Verbatim `settings.c` 12pt cached HiDPI glyph blit with smooth macOS Dock lift */
    for (int i = 0; i < count; i++) {
        double gw = CLAMP(dock->glow_springs[i].value, 0.0, 1.0);
        double a  = (0.38 + 0.62 * gw) * rail_hi * enter_progress;
        double tr = 0.88 + 0.12 * gw;
        double tg = 0.91 + 0.09 * gw;
        double tb = 0.95 + 0.05 * gw;
        vox_dock_draw_text_smooth(
            r, cr, labels[i] ? labels[i] : "",
            layout.slot_cx[i], cy - 1.4 * layout.mags[i] * focus_k,
            0, 12, 600, layout.scales[i], tr, tg, tb, a, false, layout.moving
        );
    }
}

void vox_dock_draw_status_whisper(
    VoxDockRenderer *r,
    cairo_t         *cr,
    const char      *label,
    double           cx,
    double           cy,
    VoxRgb           dot_rgb,
    double           alpha,
    double           blur_mix,
    double           pulse_01
) {
    if (!r || !cr || !label || !*label || alpha <= 0.01) return;

    double sx = 1.0, sy = 1.0;
    cairo_surface_get_device_scale(cairo_get_target(cr), &sx, &sy);
    double dev_scale = fmax(1.0, fmax(sx, sy));

    const DockCachedMask *cm = get_cached_mask(r, label, 10, 500, dev_scale);
    double text_w = cm ? cm->w : (double)strlen(label) * 6.5;

    const double dot_r = 3.1;
    const double gap   = 8.5;
    double total_w = dot_r * 2.0 + gap + text_w;
    double left_x  = cx - total_w * 0.5;
    double dot_x   = left_x + dot_r;
    double text_x  = left_x + dot_r * 2.0 + gap;

    double p = CLAMP(pulse_01, 0.0, 1.0);
    /* Soft radial aura breathing behind the status dot (zero opaque box!) */
    vox_dock_paint_soft_aura(r, cr, dot_x, cy, 11.0 + 4.0 * p, 11.0 + 4.0 * p, dot_rgb, alpha * (0.48 + 0.28 * p));

    cairo_save(cr);
    cairo_arc(cr, dot_x, cy, dot_r * (0.92 + 0.16 * p), 0.0, 2.0 * M_PI);
    cairo_set_source_rgba(cr,
                          CLAMP(dot_rgb.r * 0.85 + 0.15, 0.0, 1.0),
                          CLAMP(dot_rgb.g * 0.85 + 0.15, 0.0, 1.0),
                          CLAMP(dot_rgb.b * 0.85 + 0.15, 0.0, 1.0),
                          alpha * 0.94);
    cairo_fill(cr);
    cairo_restore(cr);

    double tr = CLAMP(dot_rgb.r * 0.35 + 0.65, 0.0, 1.0);
    double tg = CLAMP(dot_rgb.g * 0.35 + 0.65, 0.0, 1.0);
    double tb = CLAMP(dot_rgb.b * 0.35 + 0.65, 0.0, 1.0);
    vox_dock_draw_text_dof(
        r, cr, label, text_x, cy, -1,
        10, 500, 0.96 + 0.04 * (1.0 - CLAMP(blur_mix, 0.0, 1.0)), blur_mix,
        tr, tg, tb, alpha * 0.88, true, false
    );
}
