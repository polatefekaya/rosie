/* Pure Cairo renderers for voxglow (unified 3-color glow, M3 shapes, waveform, progress).
 *
 * Notice this module has zero GTK widget dependencies: it draws directly onto a
 * cairo_t given plain state structs, keeping rendering testable and modular.
 */
#ifndef VOXGLOW_RENDER_H
#define VOXGLOW_RENDER_H

#include "config.h"
#include "theme.h"

#include <cairo.h>
#include <stddef.h>

typedef enum {
    VOX_MODE_HIDDEN = 0,
    VOX_MODE_RECORDING,
    VOX_MODE_PAUSED,
    VOX_MODE_TRANSCRIBING,
    VOX_MODE_DONE,
    VOX_MODE_WARNING,
} VoxDisplayMode;

typedef struct {
    double width;
    double height;
    double pill_w;
    double pill_h;
    double pill_cx;
    double pill_cy;
    double anim_time;
    double voice_level;
    VoxDisplayMode mode;

    /* Floating caption bounds (relative to glow_area) for painting the soft readability shadow. */
    bool   caption_visible;
    double caption_cx;
    double caption_cy;
    double caption_w;
    double caption_h;
    double caption_alpha;
} VoxGlowFrame;

/* Resolve the active 3-color luminous spectrum for the configured palette. */
void vox_render_resolve_palette(const VoxConfig *cfg, const VoxTheme *theme, VoxRgb out[3]);

/* Paint one unified, continuously flowing 3-color wash anchored to the active screen edge. */
void vox_render_ambient_glow(
    cairo_t          *cr,
    const VoxGlowFrame *frame,
    const VoxConfig  *cfg,
    const VoxTheme   *theme
);

/* Paint left status glyph (recording pulse, pause bars, M3 morphing loader, check, warning). */
void vox_render_glyph(
    cairo_t        *cr,
    double          w,
    double          h,
    VoxDisplayMode  mode,
    double          anim_time,
    double          voice_level,
    const VoxTheme *theme
);

/* Paint 26 rounded spring-animated waveform bars (or flowing ribbon while transcribing). */
void vox_render_waveform(
    cairo_t          *cr,
    double            w,
    double            h,
    VoxDisplayMode    mode,
    double            anim_time,
    const double     *bar_values,
    size_t            bar_count,
    const VoxConfig  *cfg,
    const VoxTheme   *theme
);

/* Paint clean borderless audio volume level bar with peak indicator. */
void vox_render_volume(
    cairo_t         *cr,
    double           w,
    double           h,
    double           level,
    double           peak,
    const VoxConfig *cfg,
    const VoxTheme  *theme
);

/* Paint Material 3 Expressive wavy active track + flat remaining track for auto-hide cards. */
void vox_render_wavy_progress(
    cairo_t        *cr,
    double          w,
    double          h,
    double          frac,
    double          anim_time,
    VoxDisplayMode  mode,
    const VoxTheme *theme
);

#endif /* VOXGLOW_RENDER_H */
