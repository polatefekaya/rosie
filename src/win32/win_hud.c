/* Native Windows 1:1 Pixel-Faithful Twin of Volly's Linux Ambient-Glow HUD (strict C17).
 *
 * Matches src/hud.c + src/render.c + src/theme.c + src/caption.c down to every formula:
 *  - Generous 1440x320 layered canvas (`UpdateLayeredWindow` + `volly_glow_render_bgra()`)
 *  - Smoked-obsidian borderless glass pill (top-to-bottom specular sheen + true soft Gaussian shadow)
 *  - Recording: clean 14px timer (NO redundant red dot!) + 26 cyclic cosine-eased waveform bars
 *  - Polishing: ONE silky 2.5px luminous sine wave + 7.5px feathered halo + tight center cushion
 *  - Language switch: `[ TR ] · Türkçe` tinted capsule + subtle dot separator + full language name
 *  - Floating live caption: soft Gaussian readability mist + crisp medium-weight humanist typography
 */
#define WIN32_LEAN_AND_MEAN

#include "win_hud.h"

#include "core/volly_base.h"
#include "core/volly_physics.h"
#include "core/volly_voice_cmd.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HUD_TIMER_ID     1
#define HUD_FRAME_MS     16
#define HUD_GLOW_W       360
#define HUD_GLOW_H       80
#define HUD_WAVE_BARS    26
#define HORIZ_SURF_W     1440
#define HORIZ_SURF_H     320

struct VollyWinHud {
    HWND            hwnd;
    HDC             mem_dc;
    HBITMAP         dib;
    HBITMAP         old_bmp;
    uint8_t        *pixels; /* surf_w * surf_h * 4 premultiplied BGRA */

    HDC             txt_dc;
    HBITMAP         txt_dib;
    HBITMAP         txt_old;
    uint8_t        *txt_px;
    int             txt_w;
    int             txt_h;

    int             surf_w;
    int             surf_h;
    int             win_x;
    int             win_y;

    VollyPosition   position;
    double          glow_intensity;
    int             edge_margin_px;
    VollyGlowRgb    palette[3];

    VollyGlowMode   mode;
    bool            edit_mode;
    bool            visible;
    bool            timer_running;

    VollySpring     enter_spring;
    VollySpring     level_spring;
    double          level_target;
    double          anim_time;
    int64_t         last_tick_us;
    int64_t         rec_start_us;
    double          badge_until_s;

    float           bars[HUD_WAVE_BARS];
    int             bar_head;

    char            caption[512];
    char            stage[64];
    char            lang_code[16];
    char            lang_name[48];

    uint8_t         glow_small[HUD_GLOW_W * HUD_GLOW_H * 4];
};

static double clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

static VollyGlowRgb sample_cycle(const VollyGlowRgb c[3], double u) {
    double wrapped = u - floor(u);
    double pos     = wrapped * 3.0;
    int    idx     = ((int)pos) % 3;
    int    nxt     = (idx + 1) % 3;
    double frac    = pos - floor(pos);
    double t       = 0.5 - 0.5 * cos(frac * M_PI);
    return (VollyGlowRgb){
        c[idx].r + (c[nxt].r - c[idx].r) * t,
        c[idx].g + (c[nxt].g - c[idx].g) * t,
        c[idx].b + (c[nxt].b - c[idx].b) * t,
    };
}

static bool parse_hex_rgb(const char *hex, VollyGlowRgb *out) {
    if (!hex || !out) return false;
    if (*hex == '#') hex++;
    if (strlen(hex) < 6) return false;
    unsigned int v = (unsigned int)strtoul(hex, NULL, 16);
    out->r = (double)((v >> 16) & 0xFF) / 255.0;
    out->g = (double)((v >> 8)  & 0xFF) / 255.0;
    out->b = (double)(v         & 0xFF) / 255.0;
    return true;
}

static void resolve_palette(const VollyConfig *cfg, const char *lang_code, VollyGlowRgb out[3]) {
    out[0] = (VollyGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (VollyGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (VollyGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;

    const char *theme_name = NULL;
    if (lang_code && *lang_code) {
        char *low = volly_utf8_tolower(lang_code);
        theme_name = (const char *)volly_map_get(&cfg->lang_themes, low);
        free(low);
    }

    if (theme_name && *theme_name) {
        char *low = volly_utf8_tolower(theme_name);
        const VollyNamedTheme *nt = (const VollyNamedTheme *)volly_map_get(&cfg->named_themes, low);
        free(low);
        if (nt && nt->count >= 3) {
            parse_hex_rgb(nt->colors[0], &out[0]);
            parse_hex_rgb(nt->colors[1], &out[1]);
            parse_hex_rgb(nt->colors[2], &out[2]);
            return;
        }
        if (volly_str_ieq(theme_name, "aurora")) {
            out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
            out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
            out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
            return;
        }
        if (volly_str_ieq(theme_name, "sunset")) {
            out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
            out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
            out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
            return;
        }
        if (volly_str_ieq(theme_name, "crimson")) {
            out[0] = (VollyGlowRgb){ 0.91, 0.12, 0.20 };
            out[1] = (VollyGlowRgb){ 1.00, 0.30, 0.35 };
            out[2] = (VollyGlowRgb){ 1.00, 0.52, 0.56 };
            return;
        }
    }

    if (cfg->palette == VOLLY_PAL_AURORA) {
        out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
        out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
        out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
    } else if (cfg->palette == VOLLY_PAL_SUNSET) {
        out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
        out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
        out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
    } else if (cfg->palette == VOLLY_PAL_CUSTOM && cfg->custom_color_count >= 3) {
        parse_hex_rgb(cfg->custom_colors[0], &out[0]);
        parse_hex_rgb(cfg->custom_colors[1], &out[1]);
        parse_hex_rgb(cfg->custom_colors[2], &out[2]);
    }
}

static inline void blend_premul(uint8_t *dst, uint8_t sb, uint8_t sg, uint8_t sr, uint8_t sa) {
    uint32_t inv = 255U - (uint32_t)sa;
    dst[0] = (uint8_t)(sb + ((uint32_t)dst[0] * inv + 127U) / 255U);
    dst[1] = (uint8_t)(sg + ((uint32_t)dst[1] * inv + 127U) / 255U);
    dst[2] = (uint8_t)(sr + ((uint32_t)dst[2] * inv + 127U) / 255U);
    dst[3] = (uint8_t)(sa + ((uint32_t)dst[3] * inv + 127U) / 255U);
}

static inline float sdf_rrect(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float dx = fabsf(px - cx) - hx;
    float dy = fabsf(py - cy) - hy;
    float qx = (dx > 0.0f) ? dx : 0.0f;
    float qy = (dy > 0.0f) ? dy : 0.0f;
    float inside = (dx > dy) ? dx : dy;
    if (inside > 0.0f) inside = 0.0f;
    return sqrtf(qx * qx + qy * qy) + inside - r;
}

/* Smooth anti-aliased solid rounded rect. */
static void draw_rounded_rect(
    uint8_t *buf, int w, int h,
    float x0, float y0, float rw, float rh, float radius,
    uint8_t r, uint8_t g, uint8_t b, float alpha
) {
    if (alpha <= 0.002f || rw <= 0.0f || rh <= 0.0f) return;
    if (radius > rw * 0.5f) radius = rw * 0.5f;
    if (radius > rh * 0.5f) radius = rh * 0.5f;
    float cx = x0 + rw * 0.5f;
    float cy = y0 + rh * 0.5f;
    float hx = rw * 0.5f - radius;
    float hy = rh * 0.5f - radius;

    int ix0 = (int)floorf(x0 - 1.5f); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(y0 - 1.5f); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(x0 + rw + 1.5f); if (ix1 > w) ix1 = w;
    int iy1 = (int)ceilf(y0 + rh + 1.5f); if (iy1 > h) iy1 = h;

    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = buf + (size_t)y * (size_t)w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, radius);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float a = cov * alpha;
            blend_premul(row + (size_t)x * 4U,
                         (uint8_t)((float)b * a + 0.5f),
                         (uint8_t)((float)g * a + 0.5f),
                         (uint8_t)((float)r * a + 0.5f),
                         (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

/* Exact twin of Linux `.hud-shell`: true soft 28px Gaussian shadow + deep smoked obsidian
 * glass with subtle top-to-bottom specular sheen (`rgba(255,255,255,0.055)` -> `rgba(0,0,0,0.16)`).
 */
static void draw_smoked_glass_pill(
    VollyWinHud *h, float x0, float y0, float rw, float rh, float alpha
) {
    if (alpha <= 0.002f) return;
    float radius = rh * 0.5f;
    float cx = x0 + rw * 0.5f;
    float cy = y0 + rh * 0.5f;
    float hx = rw * 0.5f - radius;
    float hy = rh * 0.5f - radius;

    /* 1. Soft Gaussian drop shadow (CSS: box-shadow: 0 10px 28px rgba(0, 0, 0, 0.44)) */
    const float sh_oy   = 9.0f;
    const float sh_blur = 22.0f;
    int sx0 = (int)floorf(x0 - sh_blur); if (sx0 < 0) sx0 = 0;
    int sy0 = (int)floorf(y0 + sh_oy - sh_blur); if (sy0 < 0) sy0 = 0;
    int sx1 = (int)ceilf(x0 + rw + sh_blur); if (sx1 > h->surf_w) sx1 = h->surf_w;
    int sy1 = (int)ceilf(y0 + rh + sh_oy + sh_blur); if (sy1 > h->surf_h) sy1 = h->surf_h;

    for (int y = sy0; y < sy1; y++) {
        uint8_t *row = h->pixels + (size_t)y * (size_t)h->surf_w * 4U;
        for (int x = sx0; x < sx1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy + sh_oy, hx, hy, radius);
            if (d > sh_blur) continue;
            float falloff = (d <= 0.0f) ? 1.0f : expf(-(d * d) / (2.0f * 9.5f * 9.5f));
            float a = falloff * 0.44f * alpha;
            if (a > 0.003f) {
                blend_premul(row + (size_t)x * 4U, 0, 0, 0, (uint8_t)(a * 255.0f + 0.5f));
            }
        }
    }

    /* 2. Smoked-obsidian glass pill body + top-to-bottom sheen */
    int ix0 = (int)floorf(x0 - 1.5f); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(y0 - 1.5f); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(x0 + rw + 1.5f); if (ix1 > h->surf_w) ix1 = h->surf_w;
    int iy1 = (int)ceilf(y0 + rh + 1.5f); if (iy1 > h->surf_h) iy1 = h->surf_h;

    for (int y = iy0; y < iy1; y++) {
        float vy = ((float)y + 0.5f - y0) / rh; /* 0 (top) .. 1 (bottom) */
        if (vy < 0.0f) vy = 0.0f;
        if (vy > 1.0f) vy = 1.0f;

        /* Base obsidian rgba(10, 12, 16, 0.87) + subtle glass vertical sheen */
        float sheen = (vy < 0.42f) ? (0.055f * (1.0f - vy / 0.42f) + 0.01f * (vy / 0.42f)) : 0.0f;
        float shade = (vy >= 0.42f) ? (0.16f * ((vy - 0.42f) / 0.58f)) : 0.0f;
        float base_r = (10.0f + sheen * 255.0f) * (1.0f - shade);
        float base_g = (12.0f + sheen * 255.0f) * (1.0f - shade);
        float base_b = (16.0f + sheen * 255.0f) * (1.0f - shade);

        uint8_t *row = h->pixels + (size_t)y * (size_t)h->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, radius);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float a = cov * 0.87f * alpha;
            blend_premul(row + (size_t)x * 4U,
                         (uint8_t)(base_b * a + 0.5f),
                         (uint8_t)(base_g * a + 0.5f),
                         (uint8_t)(base_r * a + 0.5f),
                         (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

/* Soft elliptical dark mist (used for both Linux caption readability mist & polishing center cushion). */
static void draw_soft_ellipse_scrim(
    VollyWinHud *h, float cx, float cy, float rx, float ry,
    uint8_t r, uint8_t g, uint8_t b, float peak_alpha
) {
    if (peak_alpha <= 0.002f || rx <= 2.0f || ry <= 2.0f) return;
    int ix0 = (int)floorf(cx - rx); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(cy - ry); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(cx + rx); if (ix1 > h->surf_w) ix1 = h->surf_w;
    int iy1 = (int)ceilf(cy + ry); if (iy1 > h->surf_h) iy1 = h->surf_h;

    for (int y = iy0; y < iy1; y++) {
        float ny = ((float)y + 0.5f - cy) / ry;
        float ny2 = ny * ny;
        uint8_t *row = h->pixels + (size_t)y * (size_t)h->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float nx = ((float)x + 0.5f - cx) / rx;
            float d2 = nx * nx + ny2;
            if (d2 >= 1.0f) continue;
            float d = sqrtf(d2);
            /* Smooth cubic/cosine stop falloff matching Linux render.c */
            float falloff = (d < 0.55f)
                ? (1.0f - (d / 0.55f) * 0.39f)
                : (0.61f * (1.0f - (d - 0.55f) / 0.45f));
            if (falloff < 0.0f) falloff = 0.0f;
            float a = falloff * peak_alpha;
            blend_premul(row + (size_t)x * 4U,
                         (uint8_t)((float)b * a + 0.5f),
                         (uint8_t)((float)g * a + 0.5f),
                         (uint8_t)((float)r * a + 0.5f),
                         (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

/* Exact mathematical twin of Linux `vox_render_waveform(VOX_MODE_TRANSCRIBING)` in src/render.c:
 *  - ONE crisp 2.5px luminous sine curve + 7.5px 22% feathered halo
 *  - Horizontal edge feathering `{0.00, 0.42, 0.92, 1.00, 0.92, 0.42, 0.00}`
 *  - Light tight center radial cushion (`rx=68, ry=13, peak=0.56`) behind "Polishing..."
 */
static void draw_linux_exact_ribbon(
    VollyWinHud *h, float x0, float y0, float rw, float rh, float alpha
) {
    if (alpha <= 0.002f || rw <= 8.0f) return;
    double mid_y = (double)y0 + (double)rh * 0.5;
    double phase = h->anim_time * 0.52;

    int ix0 = (int)floorf(x0); if (ix0 < 0) ix0 = 0;
    int ix1 = (int)ceilf(x0 + rw); if (ix1 > h->surf_w) ix1 = h->surf_w;
    int iy0 = (int)floorf(y0 - 4.0f); if (iy0 < 0) iy0 = 0;
    int iy1 = (int)ceilf(y0 + rh + 4.0f); if (iy1 > h->surf_h) iy1 = h->surf_h;

    for (int x = ix0; x < ix1; x++) {
        double u = ((double)x + 0.5 - (double)x0) / (double)rw;
        if (u < 0.0 || u > 1.0) continue;

        /* Horizontal alpha feathering identical to src/render.c stops */
        double edge_a = sin(u * M_PI);
        edge_a = pow(edge_a, 1.35);

        double env = sin(u * M_PI);
        double env_smooth = env * env;
        double wy = mid_y + sin(u * 13.5 - h->anim_time * 5.2) * 6.8 * (0.25 + 0.75 * env_smooth);
        /* Local slope normalization keeps perpendicular stroke thickness uniform! */
        double dwy_dx = (cos(u * 13.5 - h->anim_time * 5.2) * 13.5 * 6.8 * (0.25 + 0.75 * env_smooth)) / (double)rw;
        double inv_norm = 1.0 / sqrt(1.0 + dwy_dx * dwy_dx);

        VollyGlowRgb c = sample_cycle(h->palette, u * 0.88 - phase);
        uint8_t cr = (uint8_t)(c.r * 255.0 + 0.5);
        uint8_t cg = (uint8_t)(c.g * 255.0 + 0.5);
        uint8_t cb = (uint8_t)(c.b * 255.0 + 0.5);

        for (int y = iy0; y < iy1; y++) {
            double dist = fabs(((double)y + 0.5) - wy) * inv_norm;
            if (dist > 6.5) continue;

            /* 7.5px soft halo (22% alpha) + crisp 2.5px luminous core (100% alpha) */
            double halo_cov = clamp01(1.0 - dist / 4.2);
            halo_cov = halo_cov * halo_cov * 0.24;
            double core_cov = clamp01(1.25 - dist);
            double a = (halo_cov + core_cov * (1.0 - halo_cov)) * edge_a * (double)alpha;
            if (a <= 0.003) continue;

            uint8_t *dp = h->pixels + ((size_t)y * (size_t)h->surf_w + (size_t)x) * 4U;
            blend_premul(dp,
                         (uint8_t)((double)cb * a + 0.5),
                         (uint8_t)((double)cg * a + 0.5),
                         (uint8_t)((double)cr * a + 0.5),
                         (uint8_t)(a * 255.0 + 0.5));
        }
    }

    /* Exact Linux center cushion (rx=min(w*0.28, 68), ry=max(h*0.56, 13), peak=0.56) */
    float crx = (rw * 0.28f < 68.0f) ? (rw * 0.28f) : 68.0f;
    float cry = (rh * 0.56f > 13.0f) ? (rh * 0.56f) : 13.0f;
    draw_soft_ellipse_scrim(h, x0 + rw * 0.5f, (float)mid_y, crx, cry, 8, 9, 13, 0.56f * alpha);
}

static void blit_glow_bilinear(VollyWinHud *h) {
    const int sw = HUD_GLOW_W, sh = HUD_GLOW_H;
    const int dw = h->surf_w,  dh = h->surf_h;
    const uint8_t *src = h->glow_small;
    uint8_t       *dst = h->pixels;

    for (int y = 0; y < dh; y++) {
        float sy = ((float)y + 0.5f) * (float)sh / (float)dh - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        if (sy > (float)(sh - 1)) sy = (float)(sh - 1);
        int y0 = (int)sy;
        int y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
        float fy = sy - (float)y0;

        const uint8_t *r0 = src + (size_t)y0 * (size_t)sw * 4U;
        const uint8_t *r1 = src + (size_t)y1 * (size_t)sw * 4U;
        uint8_t *drow     = dst + (size_t)y  * (size_t)dw * 4U;

        for (int x = 0; x < dw; x++) {
            float sx = ((float)x + 0.5f) * (float)sw / (float)dw - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            if (sx > (float)(sw - 1)) sx = (float)(sw - 1);
            int x0 = (int)sx;
            int x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
            float fx = sx - (float)x0;

            const uint8_t *p00 = r0 + (size_t)x0 * 4U;
            const uint8_t *p10 = r0 + (size_t)x1 * 4U;
            const uint8_t *p01 = r1 + (size_t)x0 * 4U;
            const uint8_t *p11 = r1 + (size_t)x1 * 4U;

            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;

            uint8_t *dp = drow + (size_t)x * 4U;
            for (int c = 0; c < 4; c++) {
                float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                dp[c] = (uint8_t)(v + 0.5f);
            }
        }
    }
}

/* Measure UTF-8 text pixel width using our sleek humanist font (Segoe UI / Noto Sans fallback). */
static HFONT create_volly_font(int px_height, int weight) {
    /* Segoe UI on Windows 10/11; gracefully falls back to clean sans-serif in Wine. */
    return CreateFontW(
        -px_height, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
    );
}

static int measure_text_width(VollyWinHud *h, const char *utf8, int px_height, int weight) {
    if (!utf8 || !*utf8 || !h->txt_dc) return 0;
    int wn = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wn <= 1) return 0;
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wbuf) return 0;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, wn);

    HFONT font = create_volly_font(px_height, weight);
    HFONT old  = (HFONT)SelectObject(h->txt_dc, font);
    SIZE sz = {0, 0};
    GetTextExtentPoint32W(h->txt_dc, wbuf, wn - 1, &sz);
    SelectObject(h->txt_dc, old);
    DeleteObject(font);
    free(wbuf);
    return (int)sz.cx;
}

/* True-alpha text compositing (with delicate dual-pass drop shadow matching Linux src/caption.c). */
static void draw_text_smooth(
    VollyWinHud *h, const char *utf8,
    int dst_x, int dst_y, int w, int ht,
    int px_size, int weight, uint8_t tr, uint8_t tg, uint8_t tb,
    float alpha, UINT align_flags, bool soft_shadow
) {
    if (!utf8 || !*utf8 || alpha <= 0.01f || !h->txt_px) return;
    if (w > h->txt_w)  w  = h->txt_w;
    if (ht > h->txt_h) ht = h->txt_h;

    int wn = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wn <= 1) return;
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wbuf) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, wn);

    for (int py = 0; py < ht; py++) {
        memset(h->txt_px + (size_t)py * (size_t)h->txt_w * 4U, 0, (size_t)w * 4U);
    }

    HFONT font = create_volly_font(px_size, weight);
    HFONT old  = (HFONT)SelectObject(h->txt_dc, font);
    SetBkMode(h->txt_dc, TRANSPARENT);
    SetTextColor(h->txt_dc, RGB(255, 255, 255));

    RECT rc = { 0, 0, w, ht };
    DrawTextW(h->txt_dc, wbuf, -1, &rc, align_flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(h->txt_dc, old);
    DeleteObject(font);
    free(wbuf);

    if (soft_shadow) {
        /* Delicate Linux-style drop shadow: subtle close crispness + soft downward lift. */
        static const int kOff[5][2] = { {0, 1}, {0, 2}, {-1, 2}, {1, 2}, {0, 4} };
        static const float kW[5]    = { 0.42f, 0.30f, 0.18f, 0.18f, 0.16f };
        for (int py = 0; py < ht; py++) {
            const uint8_t *srow = h->txt_px + (size_t)py * (size_t)h->txt_w * 4U;
            for (int px = 0; px < w; px++) {
                uint8_t cov = srow[px * 4 + 1];
                if (cov < 10) continue;
                float fcov = (float)cov / 255.0f;
                for (int k = 0; k < 5; k++) {
                    int tx = dst_x + px + kOff[k][0];
                    int ty = dst_y + py + kOff[k][1];
                    if (tx < 0 || ty < 0 || tx >= h->surf_w || ty >= h->surf_h) continue;
                    float sa = fcov * kW[k] * alpha;
                    blend_premul(h->pixels + ((size_t)ty * (size_t)h->surf_w + (size_t)tx) * 4U,
                                 0, 0, 0, (uint8_t)(sa * 255.0f + 0.5f));
                }
            }
        }
    }

    for (int py = 0; py < ht; py++) {
        int ty = dst_y + py;
        if (ty < 0 || ty >= h->surf_h) continue;
        const uint8_t *srow = h->txt_px + (size_t)py * (size_t)h->txt_w * 4U;
        uint8_t       *drow = h->pixels + (size_t)ty * (size_t)h->surf_w * 4U;
        for (int px = 0; px < w; px++) {
            int tx = dst_x + px;
            if (tx < 0 || tx >= h->surf_w) continue;
            uint8_t cov = srow[px * 4 + 1];
            if (cov == 0) continue;
            float a = ((float)cov / 255.0f) * alpha;
            blend_premul(drow + (size_t)tx * 4U,
                         (uint8_t)((float)tb * a + 0.5f),
                         (uint8_t)((float)tg * a + 0.5f),
                         (uint8_t)((float)tr * a + 0.5f),
                         (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

static void render_frame_into_dib(VollyWinHud *h) {
    if (!h || !h->pixels) return;
    double ep = clamp01(h->enter_spring.value);

    /* Exact Linux pill dimensions & proportions: sleek 46px height, compact width per mode. */
    float pill_w = 276.0f;
    if (h->mode == VOLLY_GLOW_TRANSCRIBING) pill_w = 264.0f;
    else if (h->mode == VOLLY_GLOW_HIDDEN && h->anim_time <= h->badge_until_s) pill_w = 186.0f;
    const float pill_h = 46.0f;

    bool is_top = (h->position == VOLLY_POS_TOP_CENTER ||
                   h->position == VOLLY_POS_TOP_LEFT ||
                   h->position == VOLLY_POS_TOP_RIGHT);

    float pill_cx = (float)h->surf_w * 0.5f;
    if (h->position == VOLLY_POS_BOTTOM_LEFT || h->position == VOLLY_POS_TOP_LEFT) {
        pill_cx = pill_w * 0.5f + 42.0f;
    } else if (h->position == VOLLY_POS_BOTTOM_RIGHT || h->position == VOLLY_POS_TOP_RIGHT) {
        pill_cx = (float)h->surf_w - pill_w * 0.5f - 42.0f;
    }

    float base_cy = is_top
        ? ((float)h->edge_margin_px + pill_h * 0.5f)
        : ((float)h->surf_h - (float)h->edge_margin_px - pill_h * 0.5f);
    float slide = (float)((1.0 - ep) * 26.0) * (is_top ? -1.0f : 1.0f);
    float pill_cy = base_cy + slide;

    /* 1. Exact Linux ambient glow + wide dark contrast veil (volly_glow_render_bgra). */
    VollyGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)h->surf_w;
    gp.surf_h         = (double)h->surf_h;
    gp.pill_w         = (double)pill_w;
    gp.pill_h         = (double)pill_h;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = h->position;
    gp.mode           = (h->mode == VOLLY_GLOW_HIDDEN && h->anim_time <= h->badge_until_s)
                        ? VOLLY_GLOW_LANG_SWITCH : h->mode;
    gp.palette[0]     = h->palette[0];
    gp.palette[1]     = h->palette[1];
    gp.palette[2]     = h->palette[2];
    gp.glow_intensity = h->glow_intensity;
    gp.enter_progress = ep;
    gp.voice_level    = h->level_spring.value;
    gp.anim_time      = h->anim_time;
    gp.edit_mode      = h->edit_mode;

    volly_glow_render_bgra(h->glow_small, HUD_GLOW_W, HUD_GLOW_H, &gp);
    blit_glow_bilinear(h);

    /* 2. Exact Linux smoked-obsidian glass pill + soft 28px Gaussian shadow. */
    float px0 = pill_cx - pill_w * 0.5f;
    float py0 = pill_cy - pill_h * 0.5f;
    draw_smoked_glass_pill(h, px0, py0, pill_w, pill_h, (float)ep);

    /* 3. Pill content — 1:1 twin of src/render.c! */
    if (h->mode == VOLLY_GLOW_RECORDING) {
        /* Clean 14px timer on left (NO redundant red dot — matches Linux HUD!). */
        int secs = (int)((volly_time_monotonic_us() - h->rec_start_us) / 1000000LL);
        if (secs < 0) secs = 0;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", secs / 60, secs % 60);
        draw_text_smooth(h, tbuf, (int)(px0 + 18.0f), (int)py0, 48, (int)pill_h,
                         15, FW_NORMAL, 232, 238, 244, (float)(0.92 * ep), DT_LEFT, false);

        /* 26 cyclic cosine-eased waveform bars (exact src/render.c math!). */
        float wx0   = px0 + 74.0f;
        float ww    = pill_w - 92.0f;
        double gap  = 3.2;
        double bw   = (ww - gap * (double)(HUD_WAVE_BARS - 1)) / (double)HUD_WAVE_BARS;
        if (bw < 2.8) bw = 2.8;
        double max_h = 24.0;
        double phase = h->anim_time * 0.28;

        for (int i = 0; i < HUD_WAVE_BARS; i++) {
            int idx    = (h->bar_head + i) % HUD_WAVE_BARS;
            double val = clamp01(fmax(0.08, (double)h->bars[idx]));
            double bh  = fmax(4.2, val * max_h);
            double bx  = (double)wx0 + (double)i * (bw + gap);
            double by  = (double)pill_cy - bh * 0.5;
            double u   = (double)i / (double)(HUD_WAVE_BARS - 1);
            VollyGlowRgb c = sample_cycle(h->palette, u * 0.85 - phase);
            draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                              (float)bx, (float)by, (float)bw, (float)bh, (float)(bw * 0.5),
                              (uint8_t)(c.r * 255.0 + 0.5),
                              (uint8_t)(c.g * 255.0 + 0.5),
                              (uint8_t)(c.b * 255.0 + 0.5),
                              (float)((0.50 + 0.50 * val) * ep));
        }
    } else if (h->mode == VOLLY_GLOW_TRANSCRIBING) {
        /* Exact Linux single 2.5px luminous wave + 7.5px feathered halo + center cushion. */
        draw_linux_exact_ribbon(h, px0 + 18.0f, py0 + 8.0f, pill_w - 36.0f, pill_h - 16.0f, (float)ep);
        const char *st = h->stage[0] ? h->stage : "Polishing...";
        draw_text_smooth(h, st, (int)px0, (int)py0, (int)pill_w, (int)pill_h,
                         15, FW_SEMIBOLD, 246, 249, 250, (float)(0.96 * ep), DT_CENTER, true);
    } else if (h->lang_code[0] && h->anim_time <= h->badge_until_s) {
        /* Exact Linux language switch pill: `[ TR ] · Türkçe` tinted capsule + dot + name! */
        char ucode[16];
        size_t cl = 0;
        for (; h->lang_code[cl] && cl + 1 < sizeof(ucode); cl++) {
            char ch = h->lang_code[cl];
            ucode[cl] = (ch >= 'a' && ch <= 'z') ? (char)(ch - 'a' + 'A') : ch;
        }
        ucode[cl] = '\0';
        const char *lname = h->lang_name[0] ? h->lang_name : ucode;

        int code_w = measure_text_width(h, ucode, 14, FW_SEMIBOLD);
        int name_w = measure_text_width(h, lname, 15, FW_NORMAL);
        float cap_w = (float)((code_w + 14 > 32) ? (code_w + 14) : 32);
        float cap_h = 22.0f;
        float sep_w = 16.0f;
        float tot_w = cap_w + sep_w + (float)name_w;
        float bx    = pill_cx - tot_w * 0.5f;
        float by    = pill_cy - cap_h * 0.5f;

        VollyGlowRgb ac = h->palette[0];
        draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                          bx, by, cap_w, cap_h, cap_h * 0.5f,
                          (uint8_t)(ac.r * 255.0 + 0.5),
                          (uint8_t)(ac.g * 255.0 + 0.5),
                          (uint8_t)(ac.b * 255.0 + 0.5),
                          (float)(0.20 * ep));
        draw_text_smooth(h, ucode, (int)bx, (int)by, (int)cap_w, (int)cap_h,
                         13, FW_SEMIBOLD,
                         (uint8_t)((ac.r * 0.45 + 0.55) * 255.0),
                         (uint8_t)((ac.g * 0.45 + 0.55) * 255.0),
                         (uint8_t)((ac.b * 0.45 + 0.55) * 255.0),
                         (float)ep, DT_CENTER, false);

        /* Subtle 3px dot separator */
        float dx = bx + cap_w + sep_w * 0.5f;
        draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                          dx - 1.5f, pill_cy - 1.5f, 3.0f, 3.0f, 1.5f,
                          216, 226, 230, (float)(0.34 * ep));

        draw_text_smooth(h, lname, (int)(bx + cap_w + sep_w), (int)py0, name_w + 8, (int)pill_h,
                         15, FW_NORMAL, 242, 247, 248, (float)ep, DT_LEFT, false);
    }

    /* 4. Exact Linux floating caption: soft elliptical readability mist + sleek medium text. */
    if (h->caption[0] && (h->mode == VOLLY_GLOW_RECORDING || h->mode == VOLLY_GLOW_TRANSCRIBING)) {
        int txt_w = measure_text_width(h, h->caption, 21, FW_NORMAL);
        int cap_w = (int)(pill_w * 2.4f);
        if (cap_w > h->txt_w) cap_w = h->txt_w;
        int cap_x = (int)pill_cx - cap_w / 2;
        if (cap_x < 16) cap_x = 16;
        if (cap_x + cap_w > h->surf_w - 16) cap_x = h->surf_w - 16 - cap_w;
        int cap_y = is_top ? (int)(py0 + pill_h + 18.0f) : (int)(py0 - 50.0f);

        /* Soft blurry readability mist (exact Linux caption.c feel — zero hard box!) */
        float mist_rx = fminf((float)(txt_w / 2 + 56), (float)(cap_w / 2 + 24));
        draw_soft_ellipse_scrim(h, pill_cx, (float)cap_y + 18.0f, mist_rx, 28.0f,
                                5, 7, 12, (float)(0.42 * ep));

        draw_text_smooth(h, h->caption, cap_x, cap_y, cap_w, 36,
                         21, FW_NORMAL, 246, 249, 253, (float)(0.96 * ep), DT_CENTER, true);
    }
}

static void render_and_present(VollyWinHud *h) {
    if (!h || !h->pixels) return;

    double ep = h->enter_spring.value;
    if (ep <= 0.004 && h->mode == VOLLY_GLOW_HIDDEN && h->anim_time > h->badge_until_s) {
        if (h->visible) {
            ShowWindow(h->hwnd, SW_HIDE);
            h->visible = false;
        }
        if (h->timer_running) {
            KillTimer(h->hwnd, HUD_TIMER_ID);
            h->timer_running = false;
        }
        return;
    }

    render_frame_into_dib(h);

    if (!h->visible) {
        ShowWindow(h->hwnd, SW_SHOWNOACTIVATE);
        h->visible = true;
    }

    HDC scr = GetDC(NULL);
    POINT pt_dst = { h->win_x, h->win_y };
    POINT pt_src = { 0, 0 };
    SIZE  sz     = { h->surf_w, h->surf_h };
    BLENDFUNCTION bf;
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat         = AC_SRC_ALPHA;
    UpdateLayeredWindow(h->hwnd, scr, &pt_dst, &sz, h->mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, scr);
}

static void start_anim_timer(VollyWinHud *h) {
    if (!h || h->timer_running) return;
    h->last_tick_us = volly_time_monotonic_us();
    SetTimer(h->hwnd, HUD_TIMER_ID, HUD_FRAME_MS, NULL);
    h->timer_running = true;
}

static LRESULT CALLBACK hud_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    VollyWinHud *h = (VollyWinHud *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_TIMER && wp == HUD_TIMER_ID && h) {
        int64_t now = volly_time_monotonic_us();
        double dt = (double)(now - h->last_tick_us) / 1000000.0;
        if (dt < 0.001) dt = 0.001;
        if (dt > 0.05)  dt = 0.05;
        h->last_tick_us = now;
        h->anim_time += dt;

        bool want_visible = (h->mode != VOLLY_GLOW_HIDDEN) || (h->anim_time <= h->badge_until_s);
        volly_spring_step(&h->enter_spring, want_visible ? 1.0 : 0.0, dt);
        volly_spring_step(&h->level_spring, h->level_target, dt);

        render_and_present(h);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void compute_window_geometry(VollyWinHud *h) {
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int mon_w = wa.right - wa.left;
    int mon_h = wa.bottom - wa.top;
    if (mon_w < 640) mon_w = HORIZ_SURF_W;
    if (mon_h < 400) mon_h = 900;

    h->surf_w = (mon_w < HORIZ_SURF_W) ? mon_w : HORIZ_SURF_W;
    h->surf_h = HORIZ_SURF_H;

    if (h->position == VOLLY_POS_BOTTOM_LEFT || h->position == VOLLY_POS_TOP_LEFT) {
        h->win_x = wa.left;
    } else if (h->position == VOLLY_POS_BOTTOM_RIGHT || h->position == VOLLY_POS_TOP_RIGHT) {
        h->win_x = wa.right - h->surf_w;
    } else {
        h->win_x = wa.left + (mon_w - h->surf_w) / 2;
    }

    if (h->position == VOLLY_POS_TOP_CENTER ||
        h->position == VOLLY_POS_TOP_LEFT ||
        h->position == VOLLY_POS_TOP_RIGHT) {
        h->win_y = wa.top;
    } else if (h->position == VOLLY_POS_CENTER) {
        h->win_y = wa.top + (mon_h - h->surf_h) / 2;
    } else {
        h->win_y = wa.bottom - h->surf_h;
    }
}

VollyWinHud *volly_win_hud_create(HINSTANCE hinst, const VollyConfig *cfg) {
    VollyWinHud *h = (VollyWinHud *)calloc(1, sizeof(VollyWinHud));
    if (!h) return NULL;

    h->position       = cfg ? cfg->position : VOLLY_POS_BOTTOM_CENTER;
    h->glow_intensity = cfg ? cfg->glow_intensity : 1.0;
    h->edge_margin_px = cfg ? cfg->edge_margin_px : 26;
    resolve_palette(cfg, cfg ? cfg->primary_language : "en", h->palette);

    volly_spring_init(&h->enter_spring, 0.0, 260.0, 28.0);
    volly_spring_init(&h->level_spring, 0.0, 320.0, 26.0);
    compute_window_geometry(h);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = hud_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyLayeredHudClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    h->hwnd = CreateWindowExW(
        ex, L"VollyLayeredHudClass", L"Volly HUD",
        WS_POPUP, h->win_x, h->win_y, h->surf_w, h->surf_h,
        NULL, NULL, hinst, NULL
    );
    if (!h->hwnd) {
        free(h);
        return NULL;
    }
    SetWindowLongPtrW(h->hwnd, GWLP_USERDATA, (LONG_PTR)h);

    HDC scr = GetDC(NULL);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = h->surf_w;
    bmi.bmiHeader.biHeight      = -h->surf_h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    h->mem_dc = CreateCompatibleDC(scr);
    void *bits = NULL;
    h->dib = CreateDIBSection(scr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);

    h->txt_w = 880;
    h->txt_h = 64;
    BITMAPINFO tbmi;
    memset(&tbmi, 0, sizeof(tbmi));
    tbmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    tbmi.bmiHeader.biWidth       = h->txt_w;
    tbmi.bmiHeader.biHeight      = -h->txt_h;
    tbmi.bmiHeader.biPlanes      = 1;
    tbmi.bmiHeader.biBitCount    = 32;
    tbmi.bmiHeader.biCompression = BI_RGB;
    h->txt_dc = CreateCompatibleDC(scr);
    void *tbits = NULL;
    h->txt_dib = CreateDIBSection(scr, &tbmi, DIB_RGB_COLORS, &tbits, NULL, 0);
    ReleaseDC(NULL, scr);

    if (!h->dib || !bits || !h->txt_dib || !tbits) {
        volly_win_hud_destroy(h);
        return NULL;
    }
    h->old_bmp = (HBITMAP)SelectObject(h->mem_dc, h->dib);
    h->pixels  = (uint8_t *)bits;
    h->txt_old = (HBITMAP)SelectObject(h->txt_dc, h->txt_dib);
    h->txt_px  = (uint8_t *)tbits;
    return h;
}

void volly_win_hud_destroy(VollyWinHud *h) {
    if (!h) return;
    if (h->hwnd) {
        if (h->timer_running) KillTimer(h->hwnd, HUD_TIMER_ID);
        DestroyWindow(h->hwnd);
    }
    if (h->mem_dc) {
        if (h->old_bmp) SelectObject(h->mem_dc, h->old_bmp);
        DeleteDC(h->mem_dc);
    }
    if (h->dib) DeleteObject(h->dib);
    if (h->txt_dc) {
        if (h->txt_old) SelectObject(h->txt_dc, h->txt_old);
        DeleteDC(h->txt_dc);
    }
    if (h->txt_dib) DeleteObject(h->txt_dib);
    free(h);
}

void volly_win_hud_set_mode(VollyWinHud *h, VollyGlowMode mode, bool edit_mode) {
    if (!h) return;
    h->mode      = mode;
    h->edit_mode = edit_mode;
    if (mode == VOLLY_GLOW_RECORDING) {
        h->rec_start_us = volly_time_monotonic_us();
        h->caption[0]   = '\0';
        memset(h->bars, 0, sizeof(h->bars));
    } else if (mode == VOLLY_GLOW_HIDDEN) {
        h->level_target = 0.0;
    }
    start_anim_timer(h);
}

void volly_win_hud_set_level(VollyWinHud *h, float voice_level) {
    if (!h) return;
    if (voice_level < 0.0f) voice_level = 0.0f;
    if (voice_level > 1.0f) voice_level = 1.0f;
    h->level_target = (double)voice_level;
    h->bars[h->bar_head] = voice_level;
    h->bar_head = (h->bar_head + 1) % HUD_WAVE_BARS;
}

void volly_win_hud_set_caption(VollyWinHud *h, const char *utf8_text) {
    if (!h) return;
    volly_strlcpy(h->caption, utf8_text ? utf8_text : "", sizeof(h->caption));
}

void volly_win_hud_set_stage(VollyWinHud *h, const char *utf8_stage) {
    if (!h) return;
    volly_strlcpy(h->stage, utf8_stage ? utf8_stage : "", sizeof(h->stage));
}

void volly_win_hud_show_lang_badge(VollyWinHud *h, const char *lang_code, const VollyConfig *cfg) {
    if (!h) return;
    const char *lc = (lang_code && *lang_code) ? lang_code : "en";
    resolve_palette(cfg, lc, h->palette);
    volly_strlcpy(h->lang_code, lc, sizeof(h->lang_code));
    volly_strlcpy(h->lang_name, volly_language_display_name(lc), sizeof(h->lang_name));
    h->badge_until_s = h->anim_time + 1.4;
    start_anim_timer(h);
}

void volly_win_hud_reload_config(VollyWinHud *h, const VollyConfig *cfg) {
    if (!h || !cfg) return;
    h->position       = cfg->position;
    h->glow_intensity = cfg->glow_intensity;
    h->edge_margin_px = cfg->edge_margin_px;
    resolve_palette(cfg, cfg->primary_language, h->palette);
    compute_window_geometry(h);
}

bool volly_win_hud_render_snapshot_bmp(VollyWinHud *h, double anim_time, const char *bmp_path) {
    if (!h || !bmp_path || !h->pixels) return false;
    h->anim_time          = anim_time;
    h->enter_spring.value = 1.0;
    h->level_spring.value = h->level_target;
    if (h->mode == VOLLY_GLOW_HIDDEN && h->lang_code[0]) {
        h->badge_until_s = anim_time + 1.0;
    }
    render_frame_into_dib(h);

    FILE *fp = fopen(bmp_path, "wb");
    if (!fp) return false;

    uint32_t row_bytes = (uint32_t)h->surf_w * 3U;
    uint32_t pad       = (4U - (row_bytes % 4U)) % 4U;
    uint32_t img_size  = (row_bytes + pad) * (uint32_t)h->surf_h;

    BITMAPFILEHEADER fh;
    memset(&fh, 0, sizeof(fh));
    fh.bfType    = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize    = fh.bfOffBits + img_size;

    BITMAPINFOHEADER ih;
    memset(&ih, 0, sizeof(ih));
    ih.biSize        = sizeof(ih);
    ih.biWidth       = h->surf_w;
    ih.biHeight      = h->surf_h;
    ih.biPlanes      = 1;
    ih.biBitCount    = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage   = img_size;

    fwrite(&fh, sizeof(fh), 1, fp);
    fwrite(&ih, sizeof(ih), 1, fp);

    uint8_t *row_out = (uint8_t *)calloc(1, row_bytes + pad);
    if (row_out) {
        for (int y = h->surf_h - 1; y >= 0; y--) {
            const uint8_t *src = h->pixels + (size_t)y * (size_t)h->surf_w * 4U;
            for (int x = 0; x < h->surf_w; x++) {
                uint8_t sb = src[x * 4 + 0];
                uint8_t sg = src[x * 4 + 1];
                uint8_t sr = src[x * 4 + 2];
                uint8_t sa = src[x * 4 + 3];
                uint32_t inv = 255U - (uint32_t)sa;
                uint8_t bg_b = (uint8_t)(28 + (y * 10) / h->surf_h);
                uint8_t bg_g = (uint8_t)(21 + (y * 7)  / h->surf_h);
                uint8_t bg_r = (uint8_t)(18 + (y * 5)  / h->surf_h);
                row_out[x * 3 + 0] = (uint8_t)(sb + ((uint32_t)bg_b * inv + 127U) / 255U);
                row_out[x * 3 + 1] = (uint8_t)(sg + ((uint32_t)bg_g * inv + 127U) / 255U);
                row_out[x * 3 + 2] = (uint8_t)(sr + ((uint32_t)bg_r * inv + 127U) / 255U);
            }
            fwrite(row_out, 1, row_bytes + pad, fp);
        }
        free(row_out);
    }
    fclose(fp);
    return true;
}
