/* Pure Portable C17 Ambient Glow pixel generator (Linux Vulkan / Windows Direct2D / macOS Metal). */
#include "volly_glow.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static inline double clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

/* Smooth cyclic cosine-eased sample of the 3-color palette. */
static VollyGlowRgb sample_cycle(const VollyGlowRgb c[3], double u) {
    double wrapped = u - floor(u);
    double pos = wrapped * 3.0;
    int idx = ((int)pos) % 3;
    int nxt = (idx + 1) % 3;
    double frac = pos - floor(pos);
    double t = 0.5 - 0.5 * cos(frac * M_PI);
    return (VollyGlowRgb){
        .r = c[idx].r + (c[nxt].r - c[idx].r) * t,
        .g = c[idx].g + (c[nxt].g - c[idx].g) * t,
        .b = c[idx].b + (c[nxt].b - c[idx].b) * t,
    };
}

/* Piecewise-linear radial falloff matching our 5-stop Cairo radial gradients exactly. */
static inline float eval_stops5(float d, const float off[5], const float val[5]) {
    if (d <= off[0]) return val[0];
    if (d >= off[4]) return val[4];
    for (int i = 0; i < 4; i++) {
        if (d <= off[i + 1]) {
            float t = (d - off[i]) / (off[i + 1] - off[i]);
            return val[i] + (val[i + 1] - val[i]) * t;
        }
    }
    return 0.0f;
}

/* Premultiplied Porter-Duff OVER composite: dst = src + dst * (1 - src_a). */
static inline void over_premul(float *dr, float *dg, float *db, float *da,
                               float sr, float sg, float sb, float sa) {
    float inv = 1.0f - sa;
    *dr = sr * sa + (*dr) * inv;
    *dg = sg * sa + (*dg) * inv;
    *db = sb * sa + (*db) * inv;
    *da = sa      + (*da) * inv;
}

typedef struct {
    float ox, oy, rx, ry;
    float peak_a;
    float col_r[512];
    float col_g[512];
    float col_b[512];
    bool  enabled;
} WashLayer;

static void build_wash_layer(
    WashLayer          *w,
    int                 tex_w,
    double              sx,
    double              ox,
    double              oy,
    double              rx,
    double              ry,
    const VollyGlowRgb  colors[3],
    double              phase,
    double              peak_alpha
) {
    if (rx <= 2.0 || ry <= 2.0 || peak_alpha <= 0.002 || tex_w > 512) {
        w->enabled = false;
        return;
    }
    w->enabled = true;
    w->ox      = (float)ox;
    w->oy      = (float)oy;
    w->rx      = (float)rx;
    w->ry      = (float)ry;
    w->peak_a  = (float)peak_alpha;

    /* Precompute the 1D horizontal scrolling 3-color gradient once per column (O(tex_w) instead of O(W*H)!). */
    double left = ox - rx;
    double inv_span = 1.0 / (2.0 * rx);
    for (int x = 0; x < tex_w; x++) {
        double lx = ((double)x + 0.5) * sx;
        double u  = clamp01((lx - left) * inv_span);
        VollyGlowRgb c = sample_cycle(colors, u * 0.95 - phase);
        w->col_r[x] = (float)c.r;
        w->col_g[x] = (float)c.g;
        w->col_b[x] = (float)c.b;
    }
}

void volly_glow_render_bgra(uint8_t *bgra_out, int tex_w, int tex_h, const VollyGlowParams *p) {
    if (!bgra_out || tex_w <= 0 || tex_h <= 0) return;
    memset(bgra_out, 0, (size_t)tex_w * (size_t)tex_h * 4U);

    if (!p || p->mode == VOLLY_GLOW_HIDDEN || p->surf_w <= 4.0 || p->surf_h <= 4.0) return;
    double enter = clamp01(p->enter_progress);
    if (enter <= 0.005) return;

    double ox = p->pill_cx;
    double oy = p->pill_cy;
    bool centered = false;
    switch (p->position) {
        case VOLLY_POS_BOTTOM_CENTER:
        case VOLLY_POS_BOTTOM_LEFT:
        case VOLLY_POS_BOTTOM_RIGHT:
            oy = p->surf_h;
            break;
        case VOLLY_POS_TOP_CENTER:
        case VOLLY_POS_TOP_LEFT:
        case VOLLY_POS_TOP_RIGHT:
            oy = 0.0;
            break;
        case VOLLY_POS_CENTER:
        default:
            centered = true;
            break;
    }

    double span  = fmax(p->pill_w, 340.0) * (0.72 + 0.28 * enter);
    double reach = (centered ? fmax(p->pill_h * 3.1, 185.0)
                             : fmin(p->surf_h * 0.94, 295.0))
                   * (0.38 + 0.62 * enter);

    double sx = p->surf_w / (double)tex_w;
    double sy = p->surf_h / (double)tex_h;

    /* Layer 1: Wide dark contrast scrim behind the glow & widget (stays strictly < 0.83 blur threshold). */
    float scrim_rx = (float)fmin(span * 1.68, p->surf_w * 0.48);
    float scrim_ry = (float)fmin(reach * 1.02, centered ? p->surf_h * 0.48 : p->surf_h * 0.96);
    float scrim_a  = (float)(0.56 * enter);

    /* Layer 2: Primary + Rim flowing 3-color washes. */
    WashLayer w1 = {0}, w2 = {0};
    if (p->glow_intensity > 0.01) {
        VollyGlowRgb base[3];
        if (p->edit_mode) {
            base[0] = (VollyGlowRgb){1.00, 0.72, 0.22};
            base[1] = (VollyGlowRgb){0.96, 0.36, 0.62};
            base[2] = (VollyGlowRgb){0.74, 0.42, 1.00};
        } else {
            base[0] = p->palette[0];
            base[1] = p->palette[1];
            base[2] = p->palette[2];
        }
        double k  = p->glow_intensity * enter;
        double vl = p->voice_level;

        if (p->mode == VOLLY_GLOW_RECORDING) {
            double phase  = p->anim_time * 0.28;
            double energy = 0.88 + 0.42 * vl;
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * (1.36 + 0.14 * vl), p->surf_w * 0.46),
                             fmin(reach * (0.86 + 0.12 * vl), p->surf_h * 0.92),
                             base, phase, fmin(0.48, 0.38 * energy * k));
            build_wash_layer(&w2, tex_w, sx, ox, oy,
                             fmin(span * 0.98, p->surf_w * 0.42),
                             reach * 0.34,
                             base, phase * 1.45 + 0.18, fmin(0.54, 0.44 * energy * k));
        } else if (p->mode == VOLLY_GLOW_TRANSCRIBING) {
            double phase = p->anim_time * 0.62;
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * 1.40, p->surf_w * 0.46),
                             fmin(reach * 0.88, p->surf_h * 0.92),
                             base, phase, fmin(0.50, 0.42 * k));
            build_wash_layer(&w2, tex_w, sx, ox, oy,
                             fmin(span * 1.00, p->surf_w * 0.42),
                             reach * 0.32,
                             base, phase * 1.35 + 0.25, fmin(0.54, 0.46 * k));
        } else if (p->mode == VOLLY_GLOW_PAUSED) {
            VollyGlowRgb paused[3] = {{0.30, 0.48, 1.0}, {0.56, 0.36, 1.0}, {0.24, 0.64, 0.96}};
            double breathe = 0.88 + 0.12 * sin(p->anim_time * 1.8);
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * 1.24, p->surf_w * 0.46),
                             fmin(reach * 0.78, p->surf_h * 0.90),
                             paused, p->anim_time * 0.12, fmin(0.46, 0.38 * breathe * k));
        } else if (p->mode == VOLLY_GLOW_DONE) {
            double breathe = 0.92 + 0.08 * sin(p->anim_time * 2.0);
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * 1.28, p->surf_w * 0.46),
                             fmin(reach * 0.82, p->surf_h * 0.90),
                             base, p->anim_time * 0.20, fmin(0.48, 0.40 * breathe * k));
        } else if (p->mode == VOLLY_GLOW_LANG_SWITCH) {
            double phase = p->anim_time * 0.42;
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * 1.28, p->surf_w * 0.46),
                             fmin(reach * 0.84, p->surf_h * 0.90),
                             base, phase, fmin(0.52, 0.44 * k));
            build_wash_layer(&w2, tex_w, sx, ox, oy,
                             fmin(span * 0.94, p->surf_w * 0.42),
                             reach * 0.34,
                             base, phase * 1.35 + 0.18, fmin(0.56, 0.48 * k));
        } else if (p->mode == VOLLY_GLOW_WARNING) {
            VollyGlowRgb warn[3] = {{1.0, 0.30, 0.36}, {1.0, 0.56, 0.22}, {0.98, 0.26, 0.52}};
            build_wash_layer(&w1, tex_w, sx, ox, oy,
                             fmin(span * 1.26, p->surf_w * 0.46),
                             fmin(reach * 0.84, p->surf_h * 0.90),
                             warn, p->anim_time * 0.30, fmin(0.52, 0.44 * k));
        }
    }

    static const float kScrimOff[5] = { 0.00f, 0.34f, 0.64f, 0.86f, 1.00f };
    static const float kScrimVal[5] = { 1.00f, 0.78f, 0.34f, 0.08f, 0.00f };
    static const float kWashOff[5]  = { 0.00f, 0.30f, 0.60f, 0.84f, 1.00f };
    static const float kWashVal[5]  = { 1.00f, 0.72f, 0.28f, 0.06f, 0.00f };

    float f_ox = (float)ox;
    float f_oy = (float)oy;
    float inv_srx = (scrim_rx > 2.0f) ? (1.0f / scrim_rx) : 0.0f;
    float inv_sry = (scrim_ry > 2.0f) ? (1.0f / scrim_ry) : 0.0f;
    float inv_w1x = w1.enabled ? (1.0f / w1.rx) : 0.0f;
    float inv_w1y = w1.enabled ? (1.0f / w1.ry) : 0.0f;
    float inv_w2x = w2.enabled ? (1.0f / w2.rx) : 0.0f;
    float inv_w2y = w2.enabled ? (1.0f / w2.ry) : 0.0f;

    for (int y = 0; y < tex_h; y++) {
        float ly = (float)(((double)y + 0.5) * sy);
        float dy = ly - f_oy;
        float sdy = dy * inv_sry;
        float sdy2 = sdy * sdy;
        float w1dy2 = w1.enabled ? (dy * inv_w1y) * (dy * inv_w1y) : 2.0f;
        float w2dy2 = w2.enabled ? (dy * inv_w2y) * (dy * inv_w2y) : 2.0f;

        if (sdy2 >= 1.0f && w1dy2 >= 1.0f && w2dy2 >= 1.0f) continue;

        uint8_t *row = bgra_out + (size_t)y * (size_t)tex_w * 4U;
        for (int x = 0; x < tex_w; x++) {
            float lx = (float)(((double)x + 0.5) * sx);
            float dx = lx - f_ox;

            float dr = 0.0f, dg = 0.0f, db = 0.0f, da = 0.0f;

            /* Layer 1: dark contrast scrim */
            float sdx = dx * inv_srx;
            float sd2 = sdx * sdx + sdy2;
            if (sd2 < 1.0f) {
                float sa = scrim_a * eval_stops5(sqrtf(sd2), kScrimOff, kScrimVal);
                over_premul(&dr, &dg, &db, &da, 0.012f, 0.016f, 0.028f, sa);
            }

            /* Layer 2a: primary flowing 3-color wash */
            if (w1.enabled) {
                float u = dx * inv_w1x;
                float d2 = u * u + w1dy2;
                if (d2 < 1.0f) {
                    float wa = w1.peak_a * eval_stops5(sqrtf(d2), kWashOff, kWashVal);
                    over_premul(&dr, &dg, &db, &da, w1.col_r[x], w1.col_g[x], w1.col_b[x], wa);
                }
            }

            /* Layer 2b: luminous edge rim wash */
            if (w2.enabled) {
                float u = dx * inv_w2x;
                float d2 = u * u + w2dy2;
                if (d2 < 1.0f) {
                    float wa = w2.peak_a * eval_stops5(sqrtf(d2), kWashOff, kWashVal);
                    over_premul(&dr, &dg, &db, &da, w2.col_r[x], w2.col_g[x], w2.col_b[x], wa);
                }
            }

            if (da > 0.001f) {
                /* Soft-cap combined glow alpha <= 0.81 so compositor blur rules (ignore_alpha=0.83)
                 * ONLY blur the frosted glass pill and never create a blur edge outside the glow!
                 */
                if (da > 0.81f) {
                    float scale = 0.81f / da;
                    dr *= scale;
                    dg *= scale;
                    db *= scale;
                    da  = 0.81f;
                }
                uint8_t *px = row + (size_t)x * 4U;
                px[0] = (uint8_t)(db > 1.0f ? 255 : (db * 255.0f + 0.5f));
                px[1] = (uint8_t)(dg > 1.0f ? 255 : (dg * 255.0f + 0.5f));
                px[2] = (uint8_t)(dr > 1.0f ? 255 : (dr * 255.0f + 0.5f));
                px[3] = (uint8_t)(da > 1.0f ? 255 : (da * 255.0f + 0.5f));
            }
        }
    }
}
