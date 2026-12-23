/* Shared 144 Hz GPU DirectComposition + Direct2D + DirectWrite Rendering Engine
 * for Rosie on Windows 10/11 (strict C17, Per-Monitor DPI v2).
 *
 * Replaces legacy CPU pixel loops & GDI UpdateLayeredWindow across:
 *  - src/win32/win_hud.c      (Ambient-Glow Dictation HUD & Kinetic Captions)
 *  - src/win32/win_picker.c   (Depth-of-Field Blurred History Picker)
 *  - src/win32/win_settings.c (Quick-Settings HUD & Custom Theme Studio)
 */
#ifndef ROSIE_WIN_GPU_H
#define ROSIE_WIN_GPU_H

#include "core/rosie_glow.h"

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call once at startup in WinMain to enable Per-Monitor DPI Awareness v2. */
void  rosie_win_init_dpi(void);
float rosie_win_get_dpi_scale(HWND hwnd);
void  rosie_win_get_monitor_work_area(HWND ref_hwnd, RECT *out_work_phys, float *out_dpi_scale);

/* Wait for the next Windows DWM hardware VSync (60/120/144/165/240 Hz locked frame pacing!). */
void  rosie_win_dwm_flush(void);

/* Lightweight append-only diagnostic logger (%LOCALAPPDATA%\Rosie\rosie.log). */
void  rosie_win_log(const char *fmt, ...);

typedef struct RosieWinGpu RosieWinGpu;

/* Create a DirectComposition + Direct2D + DirectWrite GPU surface bound to `hwnd`.
 * `hwnd` MUST be created with `WS_EX_NOREDIRECTIONBITMAP` (no legacy WS_EX_LAYERED!).
 */
RosieWinGpu *rosie_gpu_create(HWND hwnd, int logical_w, int logical_h);
void         rosie_gpu_destroy(RosieWinGpu *g);
bool         rosie_gpu_resize(RosieWinGpu *g, int logical_w, int logical_h);
float        rosie_gpu_dpi_scale(const RosieWinGpu *g);

/* Frame lifecycle (all drawing coordinates are in crisp DIPs!). */
bool rosie_gpu_begin_frame(RosieWinGpu *g);
void rosie_gpu_end_frame(RosieWinGpu *g, bool vsync);

/* Upload & draw pure-C17 `rosie_glow_render_bgra()` buffer with GPU bilinear upscaling. */
void rosie_gpu_draw_glow_bgra(
    RosieWinGpu *g, const uint8_t *bgra, int tex_w, int tex_h, float dst_w, float dst_h
);

/* Smooth GPU radial readability mist & colored light aura. */
void rosie_gpu_draw_mist(RosieWinGpu *g, float cx, float cy, float rx, float ry, float alpha);
void rosie_gpu_draw_aura(RosieWinGpu *g, float cx, float cy, float rx, float ry, RosieGlowRgb col, float alpha);

/* Smoked-obsidian glass pill with true GPU Gaussian drop shadow & subtle specular sheen. */
void rosie_gpu_draw_frosted_pill(RosieWinGpu *g, float x, float y, float w, float h, float alpha);

/* Anti-aliased rounded-pill clip push/pop (e.g. for miniature clipped bottom-edge pill glow!). */
void rosie_gpu_push_pill_clip(RosieWinGpu *g, float x, float y, float w, float h);
void rosie_gpu_pop_pill_clip(RosieWinGpu *g);

/* Crisp GPU vector shapes. */
void rosie_gpu_fill_rrect(RosieWinGpu *g, float x, float y, float w, float h, float r, float cr, float cg, float cb, float ca);
void rosie_gpu_stroke_rrect(RosieWinGpu *g, float x, float y, float w, float h, float r, float lw, float cr, float cg, float cb, float ca);
void rosie_gpu_fill_circle(RosieWinGpu *g, float cx, float cy, float r, float cr, float cg, float cb, float ca);
void rosie_gpu_stroke_circle(RosieWinGpu *g, float cx, float cy, float r, float lw, float cr, float cg, float cb, float ca);
void rosie_gpu_fill_rrect_3color_grad(
    RosieWinGpu *g, float x, float y, float full_w, float clip_w, float h, float r,
    const RosieGlowRgb cols[3], float alpha
);
void rosie_gpu_fill_rrect_hsl_bar(
    RosieWinGpu *g, float x, float y, float w, float h, float r,
    int ch, double cur_h, double cur_s, double cur_l, float alpha
);

/* Luminous 3-color cyclic waveform bars & single feathered processing sine ribbon. */
void rosie_gpu_draw_waveform(
    RosieWinGpu *g, float cx, float cy, float w, float h,
    const double *bars, int n, const RosieGlowRgb cols[3], double anim_time, float alpha
);
void rosie_gpu_draw_sine_ribbon(
    RosieWinGpu *g, float x, float y, float w, float h,
    const RosieGlowRgb cols[3], double anim_time, float alpha
);

/* DirectWrite vector text measurement & rendering + continuous GPU Gaussian DoF blur (`blur_sigma` DIPs)! */
void rosie_gpu_measure_text(
    RosieWinGpu *g, const char *utf8, float size_dip, int weight,
    float *out_w, float *out_h, float *out_baseline
);

void rosie_gpu_draw_text(
    RosieWinGpu *g, const char *utf8,
    float x, float cy, int align, /* -1 left, 0 center, +1 right */
    float size_dip, int weight, float scale, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
);

void rosie_gpu_draw_text_box(
    RosieWinGpu *g, const char *utf8,
    float x, float y, float w, float h, int align, /* -1 left, 0 center, +1 right */
    float size_dip, int weight, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
);

/* Draw text aligned to an exact typographic baseline `base_y` (left-aligned at `x`). */
void rosie_gpu_draw_text_baseline(
    RosieWinGpu *g, const char *utf8,
    float x, float base_y, float size_dip, int weight, float scale,
    float r, float gg, float b, float a, bool shadow
);

/* HSL <-> RGB utility shared across Windows HUD/Settings. */
RosieGlowRgb rosie_gpu_hsl_to_rgb(double h_deg, double s, double l);
void         rosie_gpu_rgb_to_hsl(RosieGlowRgb c, double *out_h, double *out_s, double *out_l);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_GPU_H */
