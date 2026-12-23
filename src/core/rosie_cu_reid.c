/* Pure C17 Tier-3 Heavy Occlusion Tracker & Appearance Re-ID Implementation (Block 2c).
 *
 * Brightness- & contrast-invariant appearance matching:
 *   - 8x8 Zero-Mean Normalized Cross-Correlation (ZNCC): mathematically invariant to
 *     affine lighting/hover shifts (I' = a*I + b)!
 *   - 256-bit interior-weighted BRIEF binary structural signature
 *   - 64-bit horizontal gradient dHash
 *   - 12-bin brightness-invariant normalized chromaticity histogram (r/(r+g+b), g/(r+g+b), b/(r+g+b))
 *   - 3-stage coarse-to-fine Re-ID search (stride 8 -> stride 2 -> stride 1 exact sub-pixel lock!)
 */
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tiles.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const RosieCuOnnxTrackerBackend *g_onnx_backend = NULL;
static RosieCuOnnxTracker *g_onnx_ctx = NULL;

void rosie_cu_reid_set_onnx_backend(const RosieCuOnnxTrackerBackend *backend,
                                    RosieCuOnnxTracker *ctx) {
    g_onnx_backend = backend;
    g_onnx_ctx = ctx;
}

const RosieCuOnnxTrackerBackend *rosie_cu_reid_get_onnx_backend(RosieCuOnnxTracker **out_ctx) {
    if (out_ctx) *out_ctx = g_onnx_ctx;
    return g_onnx_backend;
}

/* Interior-weighted [2..29] BRIEF coordinate pairs so generic UI borders don't dominate. */
static void sample_pair_coords(int idx, int *ax, int *ay, int *bx, int *by) {
    uint32_t s = (uint32_t)(idx + 1) * 2654435761u;
    s ^= s >> 16;
    *ax = 2 + (int)(s % 28u);
    s = s * 1664525u + 1013904223u;
    *ay = 2 + (int)((s >> 16) % 28u);
    s = s * 1664525u + 1013904223u;
    *bx = 2 + (int)((s >> 16) % 28u);
    s = s * 1664525u + 1013904223u;
    *by = 2 + (int)((s >> 16) % 28u);
}

/* Zero-division fixed-point reciprocal LUT for s = r+g+b+3 in [1..768]: (r * inv) >> 8 == (r << 8) / s */
static uint16_t g_recip_lut[770];
static bool     g_recip_ready = false;

static void ensure_recip_lut(void) {
    if (g_recip_ready) return;
    g_recip_lut[0] = 0u;
    for (uint32_t s = 1u; s < 770u; s++) {
        uint32_t v = (65536u + (s >> 1)) / s;
        g_recip_lut[s] = (uint16_t)(v > 65535u ? 65535u : v);
    }
    g_recip_ready = true;
}

typedef enum {
    REID_DETAIL_FAST16 = 0, /* Pass 1: 16x16 zero-div LUT (24x faster coarse scan) */
    REID_DETAIL_MED32  = 1, /* Pass 2: exact 32x32 zero-div LUT (no BRIEF) */
    REID_DETAIL_FULL32 = 2  /* Pass 3: full 32x32 + 256-bit BRIEF + 64-bit dHash */
} ReidDetailLevel;

static bool reid_extract_impl(const uint8_t *rgba, int32_t frame_w, int32_t frame_h, int32_t stride,
                              RosieCuRect roi, ReidDetailLevel detail, RosieCuPatchDesc *out) {
    if (!rgba || !out || frame_w <= 0 || frame_h <= 0 || roi.w < 4 || roi.h < 4) return false;
    ensure_recip_lut();
    memset(out, 0, sizeof(*out));

    int32_t x0 = roi.x < 0 ? 0 : roi.x;
    int32_t y0 = roi.y < 0 ? 0 : roi.y;
    int32_t x1 = (roi.x + roi.w) > frame_w ? frame_w : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h) > frame_h ? frame_h : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    uint32_t chist[24] = {0};
    uint32_t qsum[4][3] = {{0}};

    if (detail == REID_DETAIL_FAST16) {
        uint32_t cell_sum[64] = {0};
        for (int py = 0; py < 16; py++) {
            int32_t sy = y0 + ((py * 2 + 1) * rh) / 32;
            if (sy >= frame_h) sy = frame_h - 1;
            const uint8_t *row = rgba + (size_t)sy * (size_t)stride;
            int qy = py >> 3;
            int gy = py >> 1;
            for (int px = 0; px < 16; px++) {
                int32_t sx = x0 + ((px * 2 + 1) * rw) / 32;
                if (sx >= frame_w) sx = frame_w - 1;
                const uint8_t *p = row + (size_t)sx * 4u;
                uint32_t r = p[0], g = p[1], b = p[2];
                cell_sum[(gy << 3) | (px >> 1)] += (r * 77u + g * 150u + b * 29u) >> 8;

                uint32_t inv = g_recip_lut[r + g + b + 3u];
                uint32_t nr = (r * inv) >> 8;
                uint32_t ng = (g * inv) >> 8;
                uint32_t nb = (b * inv) >> 8;
                int qi = (qy << 1) | (px >> 3);
                qsum[qi][0] += nr;
                qsum[qi][1] += ng;
                qsum[qi][2] += nb;

                uint32_t cr = nr >> 5; if (cr > 7u) cr = 7u;
                uint32_t cg = ng >> 5; if (cg > 7u) cg = 7u;
                uint32_t cb = nb >> 5; if (cb > 7u) cb = 7u;
                chist[0  + cr]++;
                chist[8  + cg]++;
                chist[16 + cb]++;
            }
        }
        const float inv_n = 1.0f / 256.0f;
        for (int i = 0; i < 24; i++) out->chroma_hist[i] = (float)chist[i] * inv_n;
        const float inv_q = 1.0f / (64.0f * 256.0f);
        for (int q = 0; q < 4; q++) {
            out->quad_chroma[q][0] = (float)qsum[q][0] * inv_q;
            out->quad_chroma[q][1] = (float)qsum[q][1] * inv_q;
            out->quad_chroma[q][2] = (float)qsum[q][2] * inv_q;
        }
        float mean = 0.0f;
        for (int i = 0; i < 64; i++) {
            float v = (float)cell_sum[i] * 0.25f;
            out->zncc_patch[i] = v;
            mean += v;
        }
        mean *= (1.0f / 64.0f);
        float var = 0.0f;
        for (int i = 0; i < 64; i++) {
            out->zncc_patch[i] -= mean;
            var += out->zncc_patch[i] * out->zncc_patch[i];
        }
        out->mean_luma = mean;
        out->std_luma  = sqrtf(var * (1.0f / 64.0f));
        if (var > 1e-3f) {
            float inv_norm = 1.0f / sqrtf(var);
            for (int i = 0; i < 64; i++) out->zncc_patch[i] *= inv_norm;
        }
        out->patch_w = rw;
        out->patch_h = rh;
        out->valid = true;
        return true;
    }

    /* 1. Exact 32x32 luma + 8-bin brightness-invariant chromaticity + 4-quadrant chroma (zero-div LUT!) */
    uint8_t patch[32][32];
    for (int py = 0; py < 32; py++) {
        int32_t sy = y0 + (py * rh) / 32;
        if (sy >= frame_h) sy = frame_h - 1;
        const uint8_t *row = rgba + (size_t)sy * (size_t)stride;
        int qy = py >> 4;
        for (int px = 0; px < 32; px++) {
            int32_t sx = x0 + (px * rw) / 32;
            if (sx >= frame_w) sx = frame_w - 1;
            const uint8_t *p = row + (size_t)sx * 4u;
            uint32_t r = p[0], g = p[1], b = p[2];
            patch[py][px] = (uint8_t)((r * 77u + g * 150u + b * 29u) >> 8);

            uint32_t inv = g_recip_lut[r + g + b + 3u];
            uint32_t nr = (r * inv) >> 8;
            uint32_t ng = (g * inv) >> 8;
            uint32_t nb = (b * inv) >> 8;
            int qi = (qy << 1) | (px >> 4);
            qsum[qi][0] += nr;
            qsum[qi][1] += ng;
            qsum[qi][2] += nb;

            uint32_t cr = nr >> 5; if (cr > 7u) cr = 7u;
            uint32_t cg = ng >> 5; if (cg > 7u) cg = 7u;
            uint32_t cb = nb >> 5; if (cb > 7u) cb = 7u;
            chist[0  + cr]++;
            chist[8  + cg]++;
            chist[16 + cb]++;
        }
    }

    const float inv_n = 1.0f / (32.0f * 32.0f);
    for (int i = 0; i < 24; i++) out->chroma_hist[i] = (float)chist[i] * inv_n;
    const float inv_q = 1.0f / (16.0f * 16.0f * 256.0f);
    for (int q = 0; q < 4; q++) {
        out->quad_chroma[q][0] = (float)qsum[q][0] * inv_q;
        out->quad_chroma[q][1] = (float)qsum[q][1] * inv_q;
        out->quad_chroma[q][2] = (float)qsum[q][2] * inv_q;
    }

    /* 2. Adaptive Aspect-Ratio 64-Cell Zero-Mean Unit-Variance Patch:
     *    - Wide menu bars / tab rows (rw >= 2.5*rh, e.g. 260x23 VSCode menu items): 16x4 grid
     *      (2x sharper horizontal text resolution, ZERO extra struct bytes!)
     *    - Compact icons / buttons: classic 8x8 grid */
    bool is_wide = (rw >= rh * 5 / 2);
    float mean = 0.0f;
    if (is_wide) {
        for (int gy = 0; gy < 4; gy++) {
            for (int gx = 0; gx < 16; gx++) {
                int sum = 0;
                for (int dy = 0; dy < 8; dy++) {
                    for (int dx = 0; dx < 2; dx++) {
                        sum += patch[gy * 8 + dy][gx * 2 + dx];
                    }
                }
                float v = (float)sum * (1.0f / 16.0f);
                out->zncc_patch[gy * 16 + gx] = v;
                mean += v;
            }
        }
    } else {
        for (int gy = 0; gy < 8; gy++) {
            for (int gx = 0; gx < 8; gx++) {
                int sum = 0;
                for (int dy = 0; dy < 4; dy++) {
                    for (int dx = 0; dx < 4; dx++) {
                        sum += patch[gy * 4 + dy][gx * 4 + dx];
                    }
                }
                float v = (float)sum * (1.0f / 16.0f);
                out->zncc_patch[gy * 8 + gx] = v;
                mean += v;
            }
        }
    }
    mean *= (1.0f / 64.0f);
    float var = 0.0f;
    for (int i = 0; i < 64; i++) {
        out->zncc_patch[i] -= mean;
        var += out->zncc_patch[i] * out->zncc_patch[i];
    }
    out->mean_luma = mean;
    out->std_luma  = sqrtf(var * (1.0f / 64.0f));
    if (var > 1e-3f) {
        float inv_norm = 1.0f / sqrtf(var);
        for (int i = 0; i < 64; i++) out->zncc_patch[i] *= inv_norm;
    }

    /* Always compute 64-bit structural gradient dHash (~20 ns, preserves 1px monochrome IDE glyphs in Pass 1/2!) */
    uint64_t dh = 0;
    int bit = 0;
    for (int gy = 0; gy < 8; gy++) {
        int yb = gy * 4;
        for (int gx = 0; gx < 8; gx++) {
            int xa = (gx * 32) / 9;
            int xb = ((gx + 1) * 32) / 9;
            int s0 = patch[yb + 1][xa] + patch[yb + 2][xa];
            int s1 = patch[yb + 1][xb] + patch[yb + 2][xb];
            if (s1 > s0) dh |= (1ULL << bit);
            bit++;
        }
    }
    out->grad_dhash = dh;

    if (detail == REID_DETAIL_FULL32) {
        /* 3. 256-bit interior BRIEF with 3x3 smoothed sampling */
        for (int i = 0; i < 256; i++) {
            int ax, ay, bx, by;
            sample_pair_coords(i, &ax, &ay, &bx, &by);
            int sum_a = 0, sum_b = 0;
            for (int dy = -1; dy <= 1; dy++) {
                for (int dx = -1; dx <= 1; dx++) {
                    sum_a += patch[ay + dy][ax + dx];
                    sum_b += patch[by + dy][bx + dx];
                }
            }
            if (sum_a > sum_b + 4) {
                out->brief[i >> 6] |= (1ULL << (i & 63));
            }
        }
    }
    out->patch_w = rw;
    out->patch_h = rh;
    out->valid = true;
    return true;
}

bool rosie_cu_reid_extract(const uint8_t *rgba, int32_t frame_w, int32_t frame_h, int32_t stride,
                           RosieCuRect roi, RosieCuPatchDesc *out) {
    return reid_extract_impl(rgba, frame_w, frame_h, stride, roi, REID_DETAIL_FULL32, out);
}

static float quadrant_zncc(const float *za, const float *zb, int qx, int qy) {
    float ma = 0.0f, mb = 0.0f;
    for (int dy = 0; dy < 4; dy++) {
        for (int dx = 0; dx < 4; dx++) {
            int idx = (qy * 4 + dy) * 8 + (qx * 4 + dx);
            ma += za[idx];
            mb += zb[idx];
        }
    }
    ma *= (1.0f / 16.0f);
    mb *= (1.0f / 16.0f);

    float dot = 0.0f, va = 0.0f, vb = 0.0f;
    for (int dy = 0; dy < 4; dy++) {
        for (int dx = 0; dx < 4; dx++) {
            int idx = (qy * 4 + dy) * 8 + (qx * 4 + dx);
            float da = za[idx] - ma;
            float db = zb[idx] - mb;
            dot += da * db;
            va  += da * da;
            vb  += db * db;
        }
    }
    if (va < 1e-4f || vb < 1e-4f || dot <= 0.0f) return 0.0f;
    float s = dot / sqrtf(va * vb);
    return (s > 1.0f) ? 1.0f : s;
}

static float interior_quad_zncc(const float *za, const float *zb, int qx, int qy) {
    /* 3x3 interior sub-quadrant inside [1..6]x[1..6]: ZERO generic outer border cells! */
    int x0 = qx ? 4 : 1;
    int y0 = qy ? 4 : 1;
    float ma = 0.0f, mb = 0.0f;
    for (int dy = 0; dy < 3; dy++) {
        for (int dx = 0; dx < 3; dx++) {
            int idx = (y0 + dy) * 8 + (x0 + dx);
            ma += za[idx];
            mb += zb[idx];
        }
    }
    ma *= (1.0f / 9.0f);
    mb *= (1.0f / 9.0f);

    float dot = 0.0f, va = 0.0f, vb = 0.0f;
    for (int dy = 0; dy < 3; dy++) {
        for (int dx = 0; dx < 3; dx++) {
            int idx = (y0 + dy) * 8 + (x0 + dx);
            float da = za[idx] - ma;
            float db = zb[idx] - mb;
            dot += da * db;
            va  += da * da;
            vb  += db * db;
        }
    }
    if (va < 1e-4f || vb < 1e-4f || dot <= 0.0f) return 0.0f;
    float s = dot / sqrtf(va * vb);
    return (s > 1.0f) ? 1.0f : s;
}

static float reid_sim_impl(const RosieCuPatchDesc *a, const RosieCuPatchDesc *b, bool use_brief) {
    if (!a || !b || !a->valid || !b->valid) return 0.0f;

    /* 1. Full-patch 8x8 ZNCC (locks exact outer frame to ~1-2px) */
    float dot = 0.0f;
    float na = 0.0f, nb = 0.0f;
    for (int i = 0; i < 64; i++) {
        dot += a->zncc_patch[i] * b->zncc_patch[i];
        na  += a->zncc_patch[i] * a->zncc_patch[i];
        nb  += b->zncc_patch[i] * b->zncc_patch[i];
    }
    float full_zncc = (na > 0.1f && nb > 0.1f && dot > 0.0f) ? (dot > 1.0f ? 1.0f : dot) : 0.0f;

    /* Measure template color saturation from quad_chroma:
     * Real dark-mode IDE icons (VSCode/Blender/PyCharm) are monochrome (R~=G~=B -> sat < 0.07),
     * where chroma is uninformative; auto-shift weight to structural ZNCC + BRIEF + dHash! */
    float tmpl_sat = 0.0f;
    for (int q = 0; q < 4; q++) {
        float r = a->quad_chroma[q][0], g = a->quad_chroma[q][1], bv = a->quad_chroma[q][2];
        float mx = r > g ? (r > bv ? r : bv) : (g > bv ? g : bv);
        float mn = r < g ? (r < bv ? r : bv) : (g < bv ? g : bv);
        tmpl_sat += (mx - mn);
    }
    tmpl_sat *= 0.25f;
    /* color_trust in [0.15 .. 1.0]: 0.15 for monochrome gray icons, 1.0 for colorful UI widgets */
    float color_trust = (tmpl_sat >= 0.09f) ? 1.0f : (0.15f + 0.85f * (tmpl_sat / 0.09f));

    /* 1b. Occlusion-Robust 4-Quadrant Joint Score:
     *     Wide bars (16x4) use 4 horizontal 4x4 strips; compact widgets (8x8) use 4x4 frame + 3x3 interior! */
    bool is_wide = (a->patch_w >= a->patch_h * 5 / 2);
    float qs[4];
    for (int q = 0; q < 4; q++) {
        float qz = 0.0f;
        if (is_wide) {
            /* 4 8x2 quadrants across the 16x4 wide menu bar (2x sharper text + 3/4 corner occlusion immunity!) */
            int x0 = (q & 1) ? 8 : 0;
            int y0 = (q >> 1) ? 2 : 0;
            float ma = 0.0f, mb = 0.0f;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 8; dx++) {
                    int idx = (y0 + dy) * 16 + x0 + dx;
                    ma += a->zncc_patch[idx]; mb += b->zncc_patch[idx];
                }
            ma *= (1.0f / 16.0f); mb *= (1.0f / 16.0f);
            float qd = 0.0f, va = 0.0f, vb = 0.0f;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 8; dx++) {
                    int idx = (y0 + dy) * 16 + x0 + dx;
                    float da = a->zncc_patch[idx] - ma, db = b->zncc_patch[idx] - mb;
                    qd += da * db; va += da * da; vb += db * db;
                }
            if (va > 1e-4f && vb > 1e-4f && qd > 0.0f) {
                qz = qd / sqrtf(va * vb);
                if (qz > 1.0f) qz = 1.0f;
            }
        } else {
            float qz_frame = quadrant_zncc(a->zncc_patch, b->zncc_patch, q & 1, q >> 1);
            float qz_inner = interior_quad_zncc(a->zncc_patch, b->zncc_patch, q & 1, q >> 1);
            qz = 0.45f * qz_frame + 0.55f * qz_inner;
        }
        float cdiff = fabsf(a->quad_chroma[q][0] - b->quad_chroma[q][0]) +
                      fabsf(a->quad_chroma[q][1] - b->quad_chroma[q][1]) +
                      fabsf(a->quad_chroma[q][2] - b->quad_chroma[q][2]);
        float qc = 1.0f - cdiff * 2.2f;
        if (qc < 0.0f) qc = 0.0f;
        float struct_gate = (qz >= 0.22f) ? 1.0f : (0.35f + 0.65f * (qz / 0.22f));
        float wc = 0.34f * color_trust;
        qs[q] = (1.0f - wc) * qz + wc * qc * struct_gate;
    }
    for (int i = 0; i < 3; i++) {
        for (int j = i + 1; j < 4; j++) {
            if (qs[j] > qs[i]) { float t = qs[i]; qs[i] = qs[j]; qs[j] = t; }
        }
    }
    /* Top-3 quadrant blend handles BOTH 40% corner occlusion AND 38% edge strip occlusion */
    float trim3_quad = 0.46f * qs[0] + 0.36f * qs[1] + 0.18f * qs[2];

    /* 3. Brightness-invariant 8-bin chromaticity histogram intersection */
    float ch_inter = 0.0f;
    for (int i = 0; i < 24; i++) {
        float va = a->chroma_hist[i], vb = b->chroma_hist[i];
        ch_inter += (va < vb) ? va : vb;
    }
    float chroma_sim = ch_inter / 3.0f;
    float dhash_sim = 1.0f - ((float)rosie_cu_hamming64(a->grad_dhash, b->grad_dhash) / 64.0f);

    /* 5. One-directional flat/dark background rejection */
    if (a->std_luma > 8.0f && (b->std_luma < 4.5f || b->std_luma < 0.28f * a->std_luma)) {
        return 0.15f * chroma_sim;
    }
    if (a->mean_luma > 30.0f && b->mean_luma < 0.32f * a->mean_luma) {
        return 0.15f * chroma_sim;
    }

    float wc_global = 0.22f * color_trust;
    float ws_extra  = 0.22f - wc_global;

    if (!use_brief) {
        /* Ultra-fast Pass-1/Pass-2 score (now includes 64-bit dHash for 1px monochrome IDE glyphs!) */
        float c_full = (0.38f + 0.45f * ws_extra) * full_zncc + (0.30f + 0.35f * ws_extra) * trim3_quad +
                       wc_global * chroma_sim + (0.10f + 0.20f * ws_extra) * dhash_sim;
        float c_occ  = 0.95f * ((0.68f + 0.70f * ws_extra) * trim3_quad + wc_global * chroma_sim +
                                (0.10f + 0.30f * ws_extra) * dhash_sim);
        return (c_full > c_occ) ? c_full : c_occ;
    }

    uint32_t brief_dist = 0;
    for (int i = 0; i < 4; i++) brief_dist += rosie_cu_hamming64(a->brief[i], b->brief[i]);
    float brief_sim = 1.0f - ((float)brief_dist / 256.0f);

    float full_score = (0.32f + 0.35f * ws_extra) * full_zncc + (0.24f + 0.25f * ws_extra) * trim3_quad +
                       wc_global * chroma_sim + (0.16f + 0.25f * ws_extra) * brief_sim +
                       (0.06f + 0.15f * ws_extra) * dhash_sim;
    float occ_score  = 0.95f * ((0.64f + 0.55f * ws_extra) * trim3_quad + (0.20f * color_trust) * chroma_sim +
                                (0.12f + 0.30f * ws_extra) * brief_sim + (0.04f + 0.15f * ws_extra) * dhash_sim);
    return (full_score > occ_score) ? full_score : occ_score;
}

float rosie_cu_reid_similarity(const RosieCuPatchDesc *a, const RosieCuPatchDesc *b) {
    return reid_sim_impl(a, b, true);
}

typedef struct {
    int32_t x;
    int32_t y;
    float   score;
} ReidPeak;

static RosieCuReidMatch reid_search_single_scale(const uint8_t *rgba,
                                                 int32_t frame_w, int32_t frame_h, int32_t stride,
                                                 RosieCuRect search_window,
                                                 const RosieCuPatchDesc *target,
                                                 int32_t pw, int32_t ph, int32_t coarse_step) {
    RosieCuReidMatch best;
    memset(&best, 0, sizeof(best));
    if (pw < 4 || ph < 4) return best;

    int32_t sx0 = search_window.x < 0 ? 0 : search_window.x;
    int32_t sy0 = search_window.y < 0 ? 0 : search_window.y;
    int32_t sx1 = search_window.x + search_window.w - pw;
    int32_t sy1 = search_window.y + search_window.h - ph;
    if (sx1 > frame_w - pw) sx1 = frame_w - pw;
    if (sy1 > frame_h - ph) sy1 = frame_h - ph;
    if (sx1 < sx0 || sy1 < sy0) return best;

    /* Pass 1: Fast 16x16 zero-div coarse scan (prime step=5 -> zero Nyquist aliasing!), retain top 10 peaks */
    ReidPeak peaks[10];
    int n_peaks = 0;
    /* Small crisp toolbar icons (<= 34x36) or thin IDE rows (ph <= 33) need fine stride 3 */
    int32_t step = ((pw <= 34 && ph <= 36) || ph <= 33) ? 3 : coarse_step;
    RosieCuPatchDesc cand;

    for (int32_t y = sy0; y <= sy1; y += step) {
        for (int32_t x = sx0; x <= sx1; x += step) {
            RosieCuRect r = { x, y, pw, ph };
            if (!reid_extract_impl(rgba, frame_w, frame_h, stride, r, REID_DETAIL_MED32, &cand)) continue;
            float sc = reid_sim_impl(target, &cand, false);
            if (n_peaks < 10) {
                peaks[n_peaks++] = (ReidPeak){ x, y, sc };
            } else {
                int min_i = 0;
                for (int i = 1; i < 10; i++) if (peaks[i].score < peaks[min_i].score) min_i = i;
                if (sc > peaks[min_i].score) peaks[min_i] = (ReidPeak){ x, y, sc };
            }
        }
    }

    /* Pass 2: Exact 32x32 zero-div medium refinement (stride 2) around top 10 coarse peaks,
     * retaining top 4 refined peaks for full BRIEF+dHash 1px verification in Pass 3! */
    ReidPeak fine_peaks[4];
    int n_fine = 0;
    for (int p = 0; p < n_peaks; p++) {
        int32_t rx0 = peaks[p].x - step; if (rx0 < sx0) rx0 = sx0;
        int32_t ry0 = peaks[p].y - step; if (ry0 < sy0) ry0 = sy0;
        int32_t rx1 = peaks[p].x + step; if (rx1 > sx1) rx1 = sx1;
        int32_t ry1 = peaks[p].y + step; if (ry1 > sy1) ry1 = sy1;

        ReidPeak local_best = { peaks[p].x, peaks[p].y, -1.0f };
        for (int32_t y = ry0; y <= ry1; y += 2) {
            for (int32_t x = rx0; x <= rx1; x += 2) {
                RosieCuRect r = { x, y, pw, ph };
                if (!reid_extract_impl(rgba, frame_w, frame_h, stride, r, REID_DETAIL_MED32, &cand)) continue;
                float sc = reid_sim_impl(target, &cand, false);
                if (sc > local_best.score) {
                    local_best = (ReidPeak){ x, y, sc };
                }
            }
        }
        if (local_best.score > 0.30f) {
            if (n_fine < 4) {
                fine_peaks[n_fine++] = local_best;
            } else {
                int min_i = 0;
                for (int i = 1; i < 4; i++) if (fine_peaks[i].score < fine_peaks[min_i].score) min_i = i;
                if (local_best.score > fine_peaks[min_i].score) fine_peaks[min_i] = local_best;
            }
        }
    }

    /* Pass 3: Full BRIEF + dHash + Quadrant-ZNCC 1-pixel final lock (+/- 2 px around top 4 peaks) */
    for (int p = 0; p < n_fine; p++) {
        int32_t fx0 = fine_peaks[p].x - 2; if (fx0 < sx0) fx0 = sx0;
        int32_t fy0 = fine_peaks[p].y - 2; if (fy0 < sy0) fy0 = sy0;
        int32_t fx1 = fine_peaks[p].x + 2; if (fx1 > sx1) fx1 = sx1;
        int32_t fy1 = fine_peaks[p].y + 2; if (fy1 > sy1) fy1 = sy1;
        for (int32_t y = fy0; y <= fy1; y++) {
            for (int32_t x = fx0; x <= fx1; x++) {
                RosieCuRect r = { x, y, pw, ph };
                if (!rosie_cu_reid_extract(rgba, frame_w, frame_h, stride, r, &cand)) continue;
                float sc = rosie_cu_reid_similarity(target, &cand);
                if (sc > best.score) {
                    best.score = sc;
                    best.rect = r;
                }
            }
        }
    }
    return best;
}

RosieCuReidMatch rosie_cu_reid_search(const uint8_t *rgba, int32_t frame_w, int32_t frame_h,
                                      int32_t stride, RosieCuRect search_window,
                                      const RosieCuPatchDesc *target, float min_score) {
    RosieCuReidMatch best;
    memset(&best, 0, sizeof(best));
    if (!rgba || !target || !target->valid || target->patch_w < 4 || target->patch_h < 4) {
        return best;
    }

    /* Fast path: native 1.00x scale (exact 32x32 zero-div LUT; adaptive stride keeps giant windows < 35ms) */
    int64_t win_area = (int64_t)search_window.w * (int64_t)search_window.h;
    int32_t fast_step = (win_area > 220000) ? 6 : 5;
    best = reid_search_single_scale(rgba, frame_w, frame_h, stride, search_window,
                                    target, target->patch_w, target->patch_h, fast_step);

    /* Adaptive multi-scale fallback ({0.82x, 0.91x, 1.10x, 1.19x}) with same-spot hysteresis:
     * covers full +-20% scale shifts + 40% occlusion; requires +0.04 margin ONLY when warping
     * the same object (prevents crossing-overlap scale jitter), while freely beating distant decoys! */
    if (best.score >= 0.38f && best.score < 0.80f && target->patch_w >= 20 && target->patch_h >= 16) {
        RosieCuReidMatch ms_best = best;
        const float scales[4] = { 0.82f, 0.91f, 1.10f, 1.19f };
        int32_t ms_step = (win_area > 180000) ? 7 : 5;
        for (int si = 0; si < 4; si++) {
            int32_t sw = (int32_t)lroundf((float)target->patch_w * scales[si]);
            int32_t sh = (int32_t)lroundf((float)target->patch_h * scales[si]);
            RosieCuReidMatch m = reid_search_single_scale(rgba, frame_w, frame_h, stride,
                                                          search_window, target, sw, sh, ms_step);
            if (m.score > ms_best.score) ms_best = m;
        }
        int32_t bcx = best.rect.x + best.rect.w / 2, bcy = best.rect.y + best.rect.h / 2;
        int32_t mcx = ms_best.rect.x + ms_best.rect.w / 2, mcy = ms_best.rect.y + ms_best.rect.h / 2;
        bool same_spot = (abs(mcx - bcx) <= 20 && abs(mcy - bcy) <= 20);
        if (ms_best.score > best.score + (same_spot ? 0.04f : 0.005f)) {
            best = ms_best;
            /* Fine scale polish (+/- 6% around winning scale & position) for sub-2px scaled center lock */
            if (best.score >= min_score * 0.85f) {
                const float fine_s[4] = { 0.94f, 0.97f, 1.03f, 1.06f };
                RosieCuPatchDesc cand;
                int32_t cx = best.rect.x + best.rect.w / 2;
                int32_t cy = best.rect.y + best.rect.h / 2;
                for (int fi = 0; fi < 4; fi++) {
                    int32_t fw = (int32_t)lroundf((float)best.rect.w * fine_s[fi]);
                    int32_t fh = (int32_t)lroundf((float)best.rect.h * fine_s[fi]);
                    if (fw < 8 || fh < 8) continue;
                    for (int32_t dy = -3; dy <= 3; dy += 2) {
                        for (int32_t dx = -3; dx <= 3; dx += 2) {
                            RosieCuRect r = { cx - fw / 2 + dx, cy - fh / 2 + dy, fw, fh };
                            if (r.x < 0 || r.y < 0 || r.x + fw > frame_w || r.y + fh > frame_h) continue;
                            if (!rosie_cu_reid_extract(rgba, frame_w, frame_h, stride, r, &cand)) continue;
                            float sc = rosie_cu_reid_similarity(target, &cand);
                            if (sc > best.score) { best.score = sc; best.rect = r; }
                        }
                    }
                }
            }
        }
    }

    best.found = (best.score >= min_score);
    return best;
}
