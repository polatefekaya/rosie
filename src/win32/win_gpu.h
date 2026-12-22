/* Shared 144 Hz GPU DirectComposition + Direct2D + DirectWrite Rendering Engine
 * for Volly on Windows 10/11 (strict C17, Per-Monitor DPI v2).
 *
 * Replaces legacy CPU pixel loops & GDI UpdateLayeredWindow across:
 *  - src/win32/win_hud.c      (Ambient-Glow Dictation HUD & Kinetic Captions)
 *  - src/win32/win_picker.c   (Depth-of-Field Blurred History Picker)
 *  - src/win32/win_settings.c (Quick-Settings HUD & Custom Theme Studio)
 */
#ifndef VOLLY_WIN_GPU_H
#define VOLLY_WIN_GPU_H

#include "core/volly_glow.h"

#include <stdbool.h>
#include <stdint.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Call once at startup in WinMain to enable Per-Monitor DPI Awareness v2. */
void  volly_win_init_dpi(void);
float volly_win_get_dpi_scale(HWND hwnd);
void  volly_win_get_monitor_work_area(HWND ref_hwnd, RECT *out_work_phys, float *out_dpi_scale);

/* Wait for the next Windows DWM hardware VSync (60/120/144/165/240 Hz locked frame pacing!). */
void  volly_win_dwm_flush(void);

/* Lightweight append-only diagnostic logger (%LOCALAPPDATA%\Volly\volly.log). */
void  volly_win_log(const char *fmt, ...);

typedef struct VollyWinGpu VollyWinGpu;

/* Create a DirectComposition + Direct2D + DirectWrite GPU surface bound to `hwnd`.
 * `hwnd` MUST be created with `WS_EX_NOREDIRECTIONBITMAP` (no legacy WS_EX_LAYERED!).
 */
VollyWinGpu *volly_gpu_create(HWND hwnd, int logical_w, int logical_h);
void         volly_gpu_destroy(VollyWinGpu *g);
bool         volly_gpu_resize(VollyWinGpu *g, int logical_w, int logical_h);
float        volly_gpu_dpi_scale(const VollyWinGpu *g);

/* Frame lifecycle (all drawing coordinates are in crisp DIPs!). */
bool volly_gpu_begin_frame(VollyWinGpu *g);
void volly_gpu_end_frame(VollyWinGpu *g, bool vsync);

/* Upload & draw pure-C17 `volly_glow_render_bgra()` buffer with GPU bilinear upscaling. */
void volly_gpu_draw_glow_bgra(
    VollyWinGpu *g, const uint8_t *bgra, int tex_w, int tex_h, float dst_w, float dst_h
);

/* Smooth GPU radial readability mist & colored light aura. */
void volly_gpu_draw_mist(VollyWinGpu *g, float cx, float cy, float rx, float ry, float alpha);
void volly_gpu_draw_aura(VollyWinGpu *g, float cx, float cy, float rx, float ry, VollyGlowRgb col, float alpha);

/* Smoked-obsidian glass pill with true GPU Gaussian drop shadow & subtle specular sheen. */
void volly_gpu_draw_frosted_pill(VollyWinGpu *g, float x, float y, float w, float h, float alpha);

/* Anti-aliased rounded-pill clip push/pop (e.g. for miniature clipped bottom-edge pill glow!). */
void volly_gpu_push_pill_clip(VollyWinGpu *g, float x, float y, float w, float h);
void volly_gpu_pop_pill_clip(VollyWinGpu *g);

/* Crisp GPU vector shapes. */
void volly_gpu_fill_rrect(VollyWinGpu *g, float x, float y, float w, float h, float r, float cr, float cg, float cb, float ca);
void volly_gpu_stroke_rrect(VollyWinGpu *g, float x, float y, float w, float h, float r, float lw, float cr, float cg, float cb, float ca);
void volly_gpu_fill_circle(VollyWinGpu *g, float cx, float cy, float r, float cr, float cg, float cb, float ca);
void volly_gpu_stroke_circle(VollyWinGpu *g, float cx, float cy, float r, float lw, float cr, float cg, float cb, float ca);
void volly_gpu_fill_rrect_3color_grad(
    VollyWinGpu *g, float x, float y, float full_w, float clip_w, float h, float r,
    const VollyGlowRgb cols[3], float alpha
);
void volly_gpu_fill_rrect_hsl_bar(
    VollyWinGpu *g, float x, float y, float w, float h, float r,
    int ch, double cur_h, double cur_s, double cur_l, float alpha
);

/* Luminous 3-color cyclic waveform bars & single feathered processing sine ribbon. */
void volly_gpu_draw_waveform(
    VollyWinGpu *g, float cx, float cy, float w, float h,
    const double *bars, int n, const VollyGlowRgb cols[3], double anim_time, float alpha
);
void volly_gpu_draw_sine_ribbon(
    VollyWinGpu *g, float x, float y, float w, float h,
    const VollyGlowRgb cols[3], double anim_time, float alpha
);

/* DirectWrite vector text measurement & rendering + continuous GPU Gaussian DoF blur (`blur_sigma` DIPs)! */
void volly_gpu_measure_text(
    VollyWinGpu *g, const char *utf8, float size_dip, int weight,
    float *out_w, float *out_h, float *out_baseline
);

void volly_gpu_draw_text(
    VollyWinGpu *g, const char *utf8,
    float x, float cy, int align, /* -1 left, 0 center, +1 right */
    float size_dip, int weight, float scale, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
);

void volly_gpu_draw_text_box(
    VollyWinGpu *g, const char *utf8,
    float x, float y, float w, float h, int align, /* -1 left, 0 center, +1 right */
    float size_dip, int weight, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
);

/* Draw text aligned to an exact typographic baseline `base_y` (left-aligned at `x`). */
void volly_gpu_draw_text_baseline(
    VollyWinGpu *g, const char *utf8,
    float x, float base_y, float size_dip, int weight, float scale,
    float r, float gg, float b, float a, bool shadow
);

/* HSL <-> RGB utility shared across Windows HUD/Settings. */
VollyGlowRgb volly_gpu_hsl_to_rgb(double h_deg, double s, double l);
void         volly_gpu_rgb_to_hsl(VollyGlowRgb c, double *out_h, double *out_s, double *out_l);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_GPU_H */
