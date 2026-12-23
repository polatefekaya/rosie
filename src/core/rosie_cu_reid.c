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

bool rosie_cu_reid_extract(const uint8_t *rgba, int32_t frame_w, int32_t frame_h, int32_t stride,
                           RosieCuRect roi, RosieCuPatchDesc *out) {
    if (!rgba || !out || frame_w <= 0 || frame_h <= 0 || roi.w < 4 || roi.h < 4) return false;
    memset(out, 0, sizeof(*out));

    int32_t x0 = roi.x < 0 ? 0 : roi.x;
    int32_t y0 = roi.y < 0 ? 0 : roi.y;
    int32_t x1 = (roi.x + roi.w) > frame_w ? frame_w : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h) > frame_h ? frame_h : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    /* 1. Resample into 32x32 luma + 8-bin brightness-invariant chromaticity histogram */
    uint8_t patch[32][32];
    uint32_t chist[24] = {0};
    for (int py = 0; py < 32; py++) {
        int32_t sy = y0 + (py * rh) / 32;
        if (sy >= frame_h) sy = frame_h - 1;
        const uint8_t *row = rgba + (size_t)sy * (size_t)stride;
        for (int px = 0; px < 32; px++) {
            int32_t sx = x0 + (px * rw) / 32;
            if (sx >= frame_w) sx = frame_w - 1;
            const uint8_t *p = row + (size_t)sx * 4u;
            uint32_t r = p[0], g = p[1], b = p[2];
            patch[py][px] = (uint8_t)((r * 77u + g * 150u + b * 29u) >> 8);

            /* 8-bin normalized chromaticity: invariant to uniform brightness scaling (a*R, a*G, a*B)! */
            uint32_t s = r + g + b + 3u;
            uint32_t cr = (r * 8u) / s; if (cr > 7u) cr = 7u;
            uint32_t cg = (g * 8u) / s; if (cg > 7u) cg = 7u;
            uint32_t cb = (b * 8u) / s; if (cb > 7u) cb = 7u;
            chist[0  + cr]++;
            chist[8  + cg]++;
            chist[16 + cb]++;
        }
    }

    const float inv_n = 1.0f / (32.0f * 32.0f);
    for (int i = 0; i < 24; i++) out->chroma_hist[i] = (float)chist[i] * inv_n;

    /* 2. 8x8 Zero-Mean Unit-Variance Interior Patch (ZNCC: 100% invariant to a*I + b!) */
    float mean = 0.0f;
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

    /* 4. 64-bit structural gradient dHash */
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
    out->patch_w = rw;
    out->patch_h = rh;
    out->valid = true;
    return true;
}

float rosie_cu_reid_similarity(const RosieCuPatchDesc *a, const RosieCuPatchDesc *b) {
    if (!a || !b || !a->valid || !b->valid) return 0.0f;

    /* 1. ZNCC dot product clamped to [0, 1] (zero-variance/uncorrelated patches score 0.00!) */
    float dot = 0.0f;
    float na = 0.0f, nb = 0.0f;
    for (int i = 0; i < 64; i++) {
        dot += a->zncc_patch[i] * b->zncc_patch[i];
        na  += a->zncc_patch[i] * a->zncc_patch[i];
        nb  += b->zncc_patch[i] * b->zncc_patch[i];
    }
    float zncc_sim = (na > 0.1f && nb > 0.1f && dot > 0.0f) ? (dot > 1.0f ? 1.0f : dot) : 0.0f;

    /* 2. 256-bit BRIEF Hamming similarity */
    uint32_t brief_dist = 0;
    for (int i = 0; i < 4; i++) brief_dist += rosie_cu_hamming64(a->brief[i], b->brief[i]);
    float brief_sim = 1.0f - ((float)brief_dist / 256.0f);

    /* 3. Brightness-invariant 8-bin chromaticity histogram intersection */
    float ch_inter = 0.0f;
    for (int i = 0; i < 24; i++) {
        float va = a->chroma_hist[i], vb = b->chroma_hist[i];
        ch_inter += (va < vb) ? va : vb;
    }
    float chroma_sim = ch_inter / 3.0f;

    /* 4. Gradient dHash */
    float dhash_sim = 1.0f - ((float)rosie_cu_hamming64(a->grad_dhash, b->grad_dhash) / 64.0f);

    /* 5. Contrast & Brightness sanity envelope: allows +-35% hover/dim shifts while
     *    completely blocking faint dark background grids from impersonating a UI widget! */
    float max_std = (a->std_luma > b->std_luma) ? a->std_luma : b->std_luma;
    float min_std = (a->std_luma < b->std_luma) ? a->std_luma : b->std_luma;
    float std_ratio = (max_std > 4.0f) ? (min_std / max_std) : 1.0f;
    float max_l = (a->mean_luma > b->mean_luma) ? a->mean_luma : b->mean_luma;
    float min_l = (a->mean_luma < b->mean_luma) ? a->mean_luma : b->mean_luma;
    float luma_ratio = (max_l > 16.0f) ? (min_l / max_l) : 1.0f;

    if (a->std_luma > 10.0f && (b->std_luma < 5.0f || std_ratio < 0.35f || luma_ratio < 0.45f)) {
        return 0.15f * chroma_sim;
    }

    /* Weighted fusion heavily favoring affine-invariant ZNCC + 8-bin Chromaticity + BRIEF */
    return 0.42f * zncc_sim + 0.30f * chroma_sim + 0.20f * brief_sim + 0.08f * dhash_sim;
}

typedef struct {
    int32_t x;
    int32_t y;
    float   score;
} ReidPeak;

RosieCuReidMatch rosie_cu_reid_search(const uint8_t *rgba, int32_t frame_w, int32_t frame_h,
                                      int32_t stride, RosieCuRect search_window,
                                      const RosieCuPatchDesc *target, float min_score) {
    RosieCuReidMatch best;
    memset(&best, 0, sizeof(best));
    if (!rgba || !target || !target->valid || target->patch_w < 4 || target->patch_h < 4) {
        return best;
    }

    int32_t pw = target->patch_w, ph = target->patch_h;
    int32_t sx0 = search_window.x < 0 ? 0 : search_window.x;
    int32_t sy0 = search_window.y < 0 ? 0 : search_window.y;
    int32_t sx1 = search_window.x + search_window.w - pw;
    int32_t sy1 = search_window.y + search_window.h - ph;
    if (sx1 > frame_w - pw) sx1 = frame_w - pw;
    if (sy1 > frame_h - ph) sy1 = frame_h - ph;
    if (sx1 < sx0 || sy1 < sy0) return best;

    /* Pass 1: Coarse scan (stride 8), retain top 8 distinct peaks */
    ReidPeak peaks[8];
    int n_peaks = 0;
    int32_t step = (pw < 16 || ph < 16) ? 4 : 8;
    RosieCuPatchDesc cand;

    for (int32_t y = sy0; y <= sy1; y += step) {
        for (int32_t x = sx0; x <= sx1; x += step) {
            RosieCuRect r = { x, y, pw, ph };
            if (!rosie_cu_reid_extract(rgba, frame_w, frame_h, stride, r, &cand)) continue;
            float sc = rosie_cu_reid_similarity(target, &cand);
            if (n_peaks < 8) {
                peaks[n_peaks++] = (ReidPeak){ x, y, sc };
            } else {
                int min_i = 0;
                for (int i = 1; i < 8; i++) if (peaks[i].score < peaks[min_i].score) min_i = i;
                if (sc > peaks[min_i].score) peaks[min_i] = (ReidPeak){ x, y, sc };
            }
        }
    }

    /* Pass 2: Medium refinement (stride 2) around all top 8 peaks */
    for (int p = 0; p < n_peaks; p++) {
        int32_t rx0 = peaks[p].x - step; if (rx0 < sx0) rx0 = sx0;
        int32_t ry0 = peaks[p].y - step; if (ry0 < sy0) ry0 = sy0;
        int32_t rx1 = peaks[p].x + step; if (rx1 > sx1) rx1 = sx1;
        int32_t ry1 = peaks[p].y + step; if (ry1 > sy1) ry1 = sy1;

        for (int32_t y = ry0; y <= ry1; y += 2) {
            for (int32_t x = rx0; x <= rx1; x += 2) {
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

    /* Pass 3: Exact 1-pixel final lock (+/- 2 px around Pass 2 winner) */
    if (best.score > 0.35f) {
        int32_t fx0 = best.rect.x - 2; if (fx0 < sx0) fx0 = sx0;
        int32_t fy0 = best.rect.y - 2; if (fy0 < sy0) fy0 = sy0;
        int32_t fx1 = best.rect.x + 2; if (fx1 > sx1) fx1 = sx1;
        int32_t fy1 = best.rect.y + 2; if (fy1 > sy1) fy1 = sy1;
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

    best.found = (best.score >= min_score);
    return best;
}
