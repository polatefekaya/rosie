/* Shared Rosie Frosted Smoked-Obsidian Dock Pill & Vulkan GPU Ambient Glow Component.
 *
 * ONE single Linux GTK4 + Vulkan + Cairo implementation reused by:
 *   - Quick Settings (`settings.c`)
 *   - Meeting Hub (`meeting_hud.c`)
 *   - Meeting Vault (`meeting_vault.c`)
 *
 * Uses the EXACT verbatim rendering pipeline from Quick Settings:
 *   - 1440x440 Vulkan 144 Hz GPU-upscaled 3-color ambient glow (`rosie_glow_render_bgra`)
 *   - 46px frosted smoked-obsidian pill (`rosie-hud` blur, zero border, feathered drop-shadow)
 *   - HiDPI A8 cached glyph masks (`Adwaita Sans, Fira Sans, Noto Sans`, `pt` sizing) + 1.6px
 *     pre-baked optical depth-of-field blur twin (`blur_mask`) for zero-jitter smooth motion
 *   - 4-stop clipped in-place bottom aura rising from `y = height + 2.0`
 *   - 4-stop dark readability mist (`<= 0.66` alpha) behind floating open-space text
 *   - 20px vertical `enter_spring` slide-in / slide-out + tactile `pill_kick` width bounce
 */
#ifndef ROSIE_UI_PILL_H
#define ROSIE_UI_PILL_H

#include "config.h"
#include "core/rosie_dock.h"
#include "render.h"
#include "theme.h"

#include <cairo.h>
#include <gtk/gtk.h>
#include <stdbool.h>
#include <stdint.h>

#define VOX_DOCK_SURF_W     1440
#define VOX_DOCK_SURF_H     440
#define VOX_DOCK_GLOW_TEX_W 320
#define VOX_DOCK_GLOW_TEX_H 80
#define VOX_DOCK_PILL_H     46

typedef struct VoxDockRenderer VoxDockRenderer;

VoxDockRenderer *vox_dock_renderer_new(void);
void             vox_dock_renderer_free(VoxDockRenderer *r);

/* Build the EXACT smoked-obsidian frosted glass pill CSS (caller owns string; g_free). */
char *vox_dock_build_pill_css(const VoxTheme *theme, const char *pill_class);

/* True when floating content (options, subtitles, wheel, reader) sits above the pill. */
bool vox_dock_places_above(VoxPosition pos);

/* Apply exact `settings.c` Wayland layer-shell anchoring & sizing to a 1440x440 overlay window. */
void vox_dock_apply_position(
    GtkWindow       *win,
    GtkWidget       *overlay,
    GtkWidget       *bg_area,
    GtkWidget       *wrapper,
    const VoxConfig *cfg
);

/* Smooth 20px vertical slide animation driven by `enter_spring` (identical to `settings.c`!). */
void vox_dock_apply_edge_margin(
    GtkWidget       *wrapper,
    const VoxConfig *cfg,
    double           enter_progress,
    int             *last_margin_io
);

/* Render the 144 Hz Vulkan GPU-upscaled 3-color ambient glow + feathered dark scrim. */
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
);

/* Variant accepting an explicit smoothly-blended 3-color mood palette (zero alloc). */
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
);

/* Paint exact `settings.c` 4-stop readability mist (<= 0.66 alpha -> Hyprland blurs ONLY pill!). */
void vox_dock_paint_soft_mist(
    VoxDockRenderer *r,
    cairo_t         *cr,
    double           cx,
    double           cy,
    double           rx,
    double           ry,
    double           alpha
);

/* Paint exact `settings.c` 4-stop radial soft aura (clipped bottom glow & focused item halo). */
void vox_dock_paint_soft_aura(
    VoxDockRenderer *r,
    cairo_t         *cr,
    double           cx,
    double           cy,
    double           rx,
    double           ry,
    VoxRgb           rgb,
    double           alpha
);

/* Exact `settings.c` HiDPI cached-mask text blit with optional 1.6px optical DoF blur (`blur_mix` 0..1). */
void vox_dock_draw_text_dof(
    VoxDockRenderer *r,
    cairo_t         *cr,
    const char      *text,
    double           x,
    double           cy,
    int              align,     /* -1 left, 0 center, +1 right */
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
);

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
);

/* Draw the EXACT `settings.c` macOS Dock rail (proportional gap + Gaussian wave + clipped
 * half-ellipse in-place bottom glow rising from y = height + 2.0 + cached HiDPI 12pt masks!).
 */
void vox_dock_draw_rail(
    VoxDockRenderer       *r,
    cairo_t               *cr,
    int                    width,
    int                    height,
    const RosieDockState  *dock,
    const char *const     *labels,
    int                    count,
    const VoxRgb           cols[3],
    double                 enter_progress,
    double                 focus_k,
    RosieDockLayout       *layout_out
);

/* Paint a borderless, pill-less floating activity whisper: a soft breathing glowing status dot
 * beside crisp HiDPI optical text, centered cleanly as one cohesive unit around `(cx, cy)`. */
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
);

/* Compute ideal pill width for `count` dock labels using the exact 12pt cached mask metrics. */
double vox_dock_measure_ideal_width(
    VoxDockRenderer   *r,
    const char *const *labels,
    int                count,
    double             min_w,
    double             max_w
);

/* Shared 2-pass separable A8 box blur & cached-mask blit primitives (reused by `settings.c`). */
void ui_pill_blur_a8_inplace(cairo_surface_t *surf, int radius);
void ui_pill_blit_mask_pass(
    cairo_t         *cr,
    cairo_surface_t *surf,
    double           x,
    double           cy,
    double           ox,
    double           oy,
    double           scale,
    double           r,
    double           g,
    double           b,
    double           a,
    bool             shadow,
    bool             use_bilinear
);

#endif /* ROSIE_UI_PILL_H */
