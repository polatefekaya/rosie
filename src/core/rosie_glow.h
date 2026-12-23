/* Pure Portable C17 Ambient Glow Renderer (ZERO Cairo, ZERO GTK, ZERO GLib).
 *
 * Generates a compact premultiplied BGRA8 texture (e.g. 320x80) containing Rosie's layered
 * dark contrast scrim + flowing 3-color ambient wash + rim wash.
 *
 * Every OS shell hands this tiny texture directly to its native GPU bilinear scaler:
 *   - Linux   : GTK4 Vulkan (`gdk_memory_texture_new` + `gtk_snapshot_append_scaled_texture`)
 *   - Windows : Direct2D (`ID2D1Bitmap::CopyFromMemory` + `D2D1_BITMAP_INTERPOLATION_MODE_LINEAR`)
 *   - macOS   : Metal (`MTLTexture replaceRegion` + linear sampler)
 *
 * Because smooth 250 px ambient glows contain zero high-frequency detail, 4x GPU bilinear
 * upscaling is visually indistinguishable (< 1/255 error) while cutting CPU usage ~16x at 144 Hz!
 */
#ifndef ROSIE_CORE_GLOW_H
#define ROSIE_CORE_GLOW_H

#include "rosie_config.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double r;
    double g;
    double b;
} RosieGlowRgb;

typedef enum {
    ROSIE_GLOW_HIDDEN = 0,
    ROSIE_GLOW_RECORDING,
    ROSIE_GLOW_PAUSED,
    ROSIE_GLOW_TRANSCRIBING,
    ROSIE_GLOW_DONE,
    ROSIE_GLOW_WARNING,
    ROSIE_GLOW_LANG_SWITCH,
} RosieGlowMode;

typedef struct {
    double        surf_w;         /* logical canvas width  (e.g. 1440) */
    double        surf_h;         /* logical canvas height (e.g. 320) */
    double        pill_w;
    double        pill_h;
    double        pill_cx;
    double        pill_cy;
    RosiePosition position;
    RosieGlowMode mode;
    RosieGlowRgb  palette[3];     /* resolved 3-color active palette */
    double        glow_intensity; /* 0.0 .. 1.8 */
    double        enter_progress; /* 0.0 .. 1.0 */
    double        voice_level;    /* 0.0 .. 1.0 */
    double        anim_time;      /* seconds */
    bool          edit_mode;
} RosieGlowParams;

/* Render premultiplied BGRA8 (B, G, R, A byte order) into `bgra_out` (size = tex_w * tex_h * 4).
 * Exact mathematical match for Rosie's Cairo ambient glow + dark scrim, portable across all OSes.
 */
void rosie_glow_render_bgra(uint8_t *bgra_out, int tex_w, int tex_h, const RosieGlowParams *p);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_GLOW_H */
