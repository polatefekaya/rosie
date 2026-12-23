/* Pure C17 Tier-3 Heavy Occlusion Tracker & Appearance Re-ID Implementation (Block 2c).
 *
 * Zero external dependencies: 256-bit BRIEF + 64-bit gradient dHash + 12-bin RGB histogram,
 * plus an optional runtime ONNX vtable hook for EdgeTAM / CoTracker3 heavy neural tracking.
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

/* Deterministic pseudo-random pair table in normalized [0..31] patch space (256 pairs). */
static void sample_pair_coords(int idx, int *ax, int *ay, int *bx, int *by) {
    uint32_t s = (uint32_t)(idx + 1) * 2654435761u;
    s ^= s >> 16;
    *ax = (int)(s & 31u);
    s = s * 1664525u + 1013904223u;
    *ay = (int)((s >> 16) & 31u);
    s = s * 1664525u + 1013904223u;
    *bx = (int)((s >> 16) & 31u);
    s = s * 1664525u + 1013904223u;
    *by = (int)((s >> 16) & 31u);
}

static inline uint8_t sample_luma_clamped(const uint8_t *rgba, int32_t fw, int32_t fh,
                                          int32_t stride, int32_t x, int32_t y) {
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= fw) x = fw - 1;
    if (y >= fh) y = fh - 1;
    const uint8_t *p = rgba + (size_t)y * (size_t)stride + (size_t)x * 4u;
    return (uint8_t)(((uint32_t)p[0] * 77u + (uint32_t)p[1] * 150u + (uint32_t)p[2] * 29u) >> 8);
}

bool rosie_cu_reid_extract(const uint8_t *rgba, int32_t frame_w, int32_t frame_h, int32_t stride,
                           RosieCuRect roi, RosieCuPatchDesc *out) {
    if (!rgba || !out || frame_w <= 0 || frame_h <= 0 || roi.w < 4 || roi.h < 4) return false;
    memset(out, 0, sizeof(*out));

    /* Clamp ROI cleanly to frame */
    int32_t x0 = roi.x < 0 ? 0 : roi.x;
    int32_t y0 = roi.y < 0 ? 0 : roi.y;
    int32_t x1 = (roi.x + roi.w) > frame_w ? frame_w : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h) > frame_h ? frame_h : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    /* 1. Resample ROI into a crisp 32x32 luma patch + 12-bin RGB histogram */
    uint8_t patch[32][32];
    uint32_t hist[12] = {0};
    for (int py = 0; py < 32; py++) {
        int32_t sy = y0 + (py * rh) / 32;
        if (sy >= frame_h) sy = frame_h - 1;
        const uint8_t *row = rgba + (size_t)sy * (size_t)stride;
        for (int px = 0; px < 32; px++) {
            int32_t sx = x0 + (px * rw) / 32;
            if (sx >= frame_w) sx = frame_w - 1;
            const uint8_t *p = row + (size_t)sx * 4u;
            uint8_t r = p[0], g = p[1], b = p[2];
            patch[py][px] = (uint8_t)(((uint32_t)r * 77u + (uint32_t)g * 150u + (uint32_t)b * 29u) >> 8);
            hist[0 + (r >> 6)]++;
            hist[4 + (g >> 6)]++;
            hist[8 + (b >> 6)]++;
        }
    }

    const float inv_n = 1.0f / (32.0f * 32.0f);
    for (int i = 0; i < 12; i++) out->color_hist[i] = (float)hist[i] * inv_n;

    /* 2. 256-bit BRIEF with 3x3 smoothed samples for noise/subpixel immunity */
    for (int i = 0; i < 256; i++) {
        int ax, ay, bx, by;
        sample_pair_coords(i, &ax, &ay, &bx, &by);
        int sum_a = 0, sum_b = 0;
        for (int dy = -1; dy <= 1; dy++) {
            int yay = ay + dy; if (yay < 0) yay = 0; if (yay > 31) yay = 31;
            int yby = by + dy; if (yby < 0) yby = 0; if (yby > 31) yby = 31;
            for (int dx = -1; dx <= 1; dx++) {
                int xax = ax + dx; if (xax < 0) xax = 0; if (xax > 31) xax = 31;
                int xbx = bx + dx; if (xbx < 0) xbx = 0; if (xbx > 31) xbx = 31;
                sum_a += patch[yay][xax];
                sum_b += patch[yby][xbx];
            }
        }
        if (sum_a > sum_b + 4) {
            out->brief[i >> 6] |= (1ULL << (i & 63));
        }
    }

    /* 3. 64-bit structural gradient dHash over 9x8 coarse cells */
    uint64_t dh = 0;
    int bit = 0;
    for (int gy = 0; gy < 8; gy++) {
        int y_base = gy * 4;
        for (int gx = 0; gx < 8; gx++) {
            int x0c = (gx * 32) / 9;
            int x1c = ((gx + 1) * 32) / 9;
            int s0 = patch[y_base + 1][x0c] + patch[y_base + 2][x0c];
            int s1 = patch[y_base + 1][x1c] + patch[y_base + 2][x1c];
            if (s1 > s0) dh |= (1ULL << bit);
            bit++;
        }
    }
    out->grad_dhash = dh;
    out->patch_w = rw;
    out->patch_h = rh;
    out->valid = true;
    (void)sample_luma_clamped;
    return true;
}

float rosie_cu_reid_similarity(const RosieCuPatchDesc *a, const RosieCuPatchDesc *b) {
    if (!a || !b || !a->valid || !b->valid) return 0.0f;

    uint32_t brief_dist = 0;
    for (int i = 0; i < 4; i++) {
        brief_dist += rosie_cu_hamming64(a->brief[i], b->brief[i]);
    }
    float brief_sim = 1.0f - ((float)brief_dist / 256.0f);

    uint32_t dhash_dist = rosie_cu_hamming64(a->grad_dhash, b->grad_dhash);
    float dhash_sim = 1.0f - ((float)dhash_dist / 64.0f);

    /* Histogram intersection similarity (3 channels, each sums to 1.0 -> total 3.0) */
    float hist_inter = 0.0f;
    for (int i = 0; i < 12; i++) {
        float va = a->color_hist[i];
        float vb = b->color_hist[i];
        hist_inter += (va < vb) ? va : vb;
    }
    float color_sim = hist_inter / 3.0f;

    /* Weighted fusion: appearance structure + edge gradients + color distribution */
    return 0.50f * brief_sim + 0.25f * dhash_sim + 0.25f * color_sim;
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

    int32_t pw = target->patch_w;
    int32_t ph = target->patch_h;
    int32_t sx0 = search_window.x;
    int32_t sy0 = search_window.y;
    int32_t sx1 = search_window.x + search_window.w - pw;
    int32_t sy1 = search_window.y + search_window.h - ph;

    if (sx0 < 0) sx0 = 0;
    if (sy0 < 0) sy0 = 0;
    if (sx1 > frame_w - pw) sx1 = frame_w - pw;
    if (sy1 > frame_h - ph) sy1 = frame_h - ph;
    if (sx1 < sx0 || sy1 < sy0) return best;

    /* Pass 1: Coarse search (stride 8 px), retain top 6 candidates */
    ReidPeak peaks[6];
    int n_peaks = 0;
    int32_t step = 8;
    if (pw < 16 || ph < 16) step = 4;

    RosieCuPatchDesc cand;
    for (int32_t y = sy0; y <= sy1; y += step) {
        for (int32_t x = sx0; x <= sx1; x += step) {
            RosieCuRect r = { x, y, pw, ph };
            if (!rosie_cu_reid_extract(rgba, frame_w, frame_h, stride, r, &cand)) continue;
            float sc = rosie_cu_reid_similarity(target, &cand);
            if (n_peaks < 6) {
                peaks[n_peaks++] = (ReidPeak){ x, y, sc };
            } else {
                int min_i = 0;
                for (int i = 1; i < 6; i++) {
                    if (peaks[i].score < peaks[min_i].score) min_i = i;
                }
                if (sc > peaks[min_i].score) {
                    peaks[min_i] = (ReidPeak){ x, y, sc };
                }
            }
        }
    }

    /* Pass 2: Fine local refinement around each top coarse peak (stride 2 px) */
    for (int p = 0; p < n_peaks; p++) {
        int32_t rx0 = peaks[p].x - step;
        int32_t ry0 = peaks[p].y - step;
        int32_t rx1 = peaks[p].x + step;
        int32_t ry1 = peaks[p].y + step;
        if (rx0 < sx0) rx0 = sx0;
        if (ry0 < sy0) ry0 = sy0;
        if (rx1 > sx1) rx1 = sx1;
        if (ry1 > sy1) ry1 = sy1;

        for (int32_t y = ry0; y <= ry1; y += 2) {
            for (int32_t x = rx0; x <= rx1; x += 2) {
                RosieCuRect r = { x, y, pw, ph };
                if (!rosie_cu_reid_extract(rgba, frame_w, frame_h, stride, r, &cand)) continue;
                float sc = rosie_cu_reid_similarity(target, &cand);
                if (sc > best.score) {
                    best.score = sc;
                    best.rect = r;
                    uint32_t bd = 0;
                    for (int i = 0; i < 4; i++) bd += rosie_cu_hamming64(target->brief[i], cand.brief[i]);
                    best.brief_sim = 1.0f - ((float)bd / 256.0f);
                    float hi = 0.0f;
                    for (int i = 0; i < 12; i++) hi += (target->color_hist[i] < cand.color_hist[i])
                                                        ? target->color_hist[i] : cand.color_hist[i];
                    best.color_sim = hi / 3.0f;
                }
            }
        }
    }

    best.found = (best.score >= min_score);
    return best;
}
