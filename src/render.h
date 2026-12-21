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
    VOX_MODE_LANG_SWITCH,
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
    double enter_progress; /* 0..1 smooth edge bloom (never detaches from screen bezel!) */
    bool   edit_mode;      /* distinct warm gold-rose spectrum during Voice Edit */
    const char *active_lang; /* active language code ("en"/"tr") for [language.themes] resolution */
    VoxDisplayMode mode;
} VoxGlowFrame;

/* Resolve the active 3-color luminous spectrum for the configured palette (or language theme). */
void vox_render_resolve_palette(const VoxConfig *cfg, const VoxTheme *theme, VoxRgb out[3]);
void vox_render_resolve_palette_for_lang(
    const VoxConfig *cfg,
    const VoxTheme  *theme,
    const char      *lang,
    VoxRgb           out[3]
);

/* Paint one unified, continuously flowing 3-color wash anchored to the active screen edge. */
void vox_render_ambient_glow(
    cairo_t            *cr,
    const VoxGlowFrame *frame,
    const VoxConfig    *cfg,
    const VoxTheme     *theme
);

/* Paint 26 rounded spring-animated waveform bars (or full-width ribbon + center dark scrim
 * while transcribing/polishing/editing).
 */
void vox_render_waveform(
    cairo_t          *cr,
    double            w,
    double            h,
    VoxDisplayMode    mode,
    bool              edit_mode,
    const char       *active_lang,
    double            anim_time,
    const double     *bar_values,
    size_t            bar_count,
    const VoxConfig  *cfg,
    const VoxTheme   *theme
);

/* Paint minimal 144 Hz vertical kinetic slot-roller animation for language switch. */
void vox_render_lang_switch(
    cairo_t         *cr,
    double           w,
    double           h,
    const char      *from_code,
    const char      *to_code,
    const char      *to_name,
    double           progress,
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
