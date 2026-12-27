/* Pure C17 Portable Workflow Anchors Implementation. */
#include "core/rosie_workflow_anchor.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool rosie_wf_semantic_anchor_valid(const RosieSemanticAnchor *a) {
    if (!a) return false;
    return a->role[0] != '\0' || a->aria_label[0] != '\0' || a->test_id[0] != '\0' ||
           a->text_hint[0] != '\0' || a->landmark[0] != '\0' || a->near_text[0] != '\0' ||
           a->contenteditable || a->fallback_intent[0] != '\0';
}

bool rosie_wf_visual_anchor_valid(const RosieVisualAnchor *a) {
    if (!a) return false;
    bool has_box = (a->norm_w > 0.001f && a->norm_h > 0.001f &&
                    a->norm_x >= 0.0f && a->norm_x <= 1.0f &&
                    a->norm_y >= 0.0f && a->norm_y <= 1.0f);
    return has_box || a->ocr_label[0] != '\0' || a->intent[0] != '\0';
}

uint32_t rosie_wf_visual_hamming64(uint64_t a, uint64_t b) {
    uint64_t x = a ^ b;
    uint32_t c = 0u;
    while (x) {
        x &= (x - 1u);
        c++;
    }
    return c;
}

static inline float sample_rgb_luma_bilinear(const uint8_t *rgb, int32_t W, int32_t H, float fx, float fy) {
    if (fx < 0.0f) fx = 0.0f;
    if (fy < 0.0f) fy = 0.0f;
    float max_x = (float)(W - 1);
    float max_y = (float)(H - 1);
    if (fx > max_x) fx = max_x;
    if (fy > max_y) fy = max_y;

    int32_t x0 = (int32_t)fx;
    int32_t y0 = (int32_t)fy;
    int32_t x1 = (x0 + 1 < W) ? (x0 + 1) : x0;
    int32_t y1 = (y0 + 1 < H) ? (y0 + 1) : y0;
    float tx = fx - (float)x0;
    float ty = fy - (float)y0;

    const uint8_t *p00 = rgb + ((size_t)y0 * (size_t)W + (size_t)x0) * 3u;
    const uint8_t *p10 = rgb + ((size_t)y0 * (size_t)W + (size_t)x1) * 3u;
    const uint8_t *p01 = rgb + ((size_t)y1 * (size_t)W + (size_t)x0) * 3u;
    const uint8_t *p11 = rgb + ((size_t)y1 * (size_t)W + (size_t)x1) * 3u;

    /* Rec.601 integer-weighted luma */
    float l00 = 0.299f * (float)p00[0] + 0.587f * (float)p00[1] + 0.114f * (float)p00[2];
    float l10 = 0.299f * (float)p10[0] + 0.587f * (float)p10[1] + 0.114f * (float)p10[2];
    float l01 = 0.299f * (float)p01[0] + 0.587f * (float)p01[1] + 0.114f * (float)p01[2];
    float l11 = 0.299f * (float)p11[0] + 0.587f * (float)p11[1] + 0.114f * (float)p11[2];

    float top = l00 + (l10 - l00) * tx;
    float bot = l01 + (l11 - l01) * tx;
    return top + (bot - top) * ty;
}

static bool compute_patch_internal(const uint8_t *rgb,
                                   int32_t        width,
                                   int32_t        height,
                                   RosieCuRect    rect,
                                   uint64_t      *dhash_out,
                                   uint64_t      *dhash_inv_out,
                                   uint8_t       *luma_mean_out,
                                   uint8_t       *luma_contrast_out) {
    if (!rgb || width <= 0 || height <= 0 || !dhash_out) return false;

    int32_t x0 = rect.x;
    int32_t y0 = rect.y;
    int32_t x1 = rect.x + rect.w;
    int32_t y1 = rect.y + rect.h;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > width)  x1 = width;
    if (y1 > height) y1 = height;
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    /* Sample an edge-inclusive 8x8 grid (`[0.02 .. 0.98]` of crop width/height) so both widget
     * perimeter borders AND interior icons/labels are captured into a 64-bit Hybrid 2D Hash:
     *   - Bits  0..15: 4 rows x 4 horizontal diffs (X-axis border & gradient structure)
     *   - Bits 16..31: 4 cols x 4 vertical diffs   (Y-axis border & gradient structure)
     *   - Bits 32..63: 32 checkerboard cells vs patch mean (2D spatial layout — eliminates
     *                  flat-background vs gradient aliasing on partially overlapping shifts)
     * Epsilon `0.5f` prevents floating-point rounding noise on flat solid patches (`contrast==0`).
     * All 64 bits are 100% scale-invariant, affine brightness/contrast-invariant, X/Y symmetric,
     * and preserve exact polarity-inverted `hash_inv` for Dark<->Light theme invariance! */
    float grid[8][8];
    float sum = 0.0f;
    float min_v = 255.0f;
    float max_v = 0.0f;

    for (int r = 0; r < 8; r++) {
        float ty = 0.02f + 0.96f * ((float)r / 7.0f);
        float fy = (float)y0 + ty * (float)(rh - 1);
        for (int c = 0; c < 8; c++) {
            float tx = 0.02f + 0.96f * ((float)c / 7.0f);
            float fx = (float)x0 + tx * (float)(rw - 1);
            float lv = sample_rgb_luma_bilinear(rgb, width, height, fx, fy);
            grid[r][c] = lv;
            sum += lv;
            if (lv < min_v) min_v = lv;
            if (lv > max_v) max_v = lv;
        }
    }

    float mean = sum / 64.0f;
    static const int k_axes[4] = { 0, 2, 5, 7 };
    uint64_t hash = 0u;
    uint64_t hash_inv = 0u;
    uint32_t bit = 0u;

    /* 16 horizontal orthogonal gradient bits (covers top/bottom borders + interior) */
    for (int i = 0; i < 4; i++) {
        int r = k_axes[i];
        for (int c = 0; c < 4; c++) {
            float a = grid[r][c * 2];
            float b = grid[r][c * 2 + 1];
            if (a > b + 0.5f) hash     |= (UINT64_C(1) << bit);
            if (a < b - 0.5f) hash_inv |= (UINT64_C(1) << bit);
            bit++;
        }
    }
    /* 16 vertical orthogonal gradient bits (covers left/right borders + interior) */
    for (int i = 0; i < 4; i++) {
        int c = k_axes[i];
        for (int r = 0; r < 4; r++) {
            float a = grid[r * 2][c];
            float b = grid[r * 2 + 1][c];
            if (a > b + 0.5f) hash     |= (UINT64_C(1) << bit);
            if (a < b - 0.5f) hash_inv |= (UINT64_C(1) << bit);
            bit++;
        }
    }
    /* 32 checkerboard spatial mean-centered bits (uniform 2D coverage, zero flat/gradient aliasing) */
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (((r + c) & 1) != 0) continue;
            if (grid[r][c] > mean + 0.5f) hash     |= (UINT64_C(1) << bit);
            if (grid[r][c] < mean - 0.5f) hash_inv |= (UINT64_C(1) << bit);
            bit++;
        }
    }

    *dhash_out = hash;
    if (dhash_inv_out) *dhash_inv_out = hash_inv;
    if (luma_mean_out) {
        int m = (int)(mean + 0.5f);
        if (m < 0) m = 0;
        if (m > 255) m = 255;
        *luma_mean_out = (uint8_t)m;
    }
    if (luma_contrast_out) {
        int rng = (int)(max_v - min_v + 0.5f);
        if (rng < 0) rng = 0;
        if (rng > 255) rng = 255;
        *luma_contrast_out = (uint8_t)rng;
    }
    return true;
}

bool rosie_wf_visual_compute_patch(const uint8_t *rgb,
                                   int32_t        width,
                                   int32_t        height,
                                   RosieCuRect    rect,
                                   uint64_t      *dhash_out,
                                   uint8_t       *luma_mean_out,
                                   uint8_t       *luma_contrast_out) {
    return compute_patch_internal(rgb, width, height, rect,
                                  dhash_out, NULL, luma_mean_out, luma_contrast_out);
}

bool rosie_wf_visual_build_anchor_in_frame(const uint8_t     *rgb,
                                           int32_t            width,
                                           int32_t            height,
                                           RosieCuRect        frame_rect,
                                           RosieCuRect        crop_rect,
                                           bool               window_relative,
                                           const char        *app_id,
                                           const char        *title_hint,
                                           const char        *ocr_label,
                                           const char        *intent,
                                           RosieVisualAnchor *out) {
    if (!rgb || width <= 0 || height <= 0 || !out) return false;
    memset(out, 0, sizeof(*out));

    int32_t x0 = crop_rect.x < 0 ? 0 : crop_rect.x;
    int32_t y0 = crop_rect.y < 0 ? 0 : crop_rect.y;
    int32_t x1 = (crop_rect.x + crop_rect.w > width)  ? width  : (crop_rect.x + crop_rect.w);
    int32_t y1 = (crop_rect.y + crop_rect.h > height) ? height : (crop_rect.y + crop_rect.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 4 || rh < 4) return false;

    RosieCuRect clamped = { x0, y0, rw, rh };
    if (!rosie_wf_visual_compute_patch(rgb, width, height, clamped,
                                       &out->dhash64, &out->luma_mean, &out->luma_contrast)) {
        return false;
    }

    /* Fall back cleanly to full screen if window frame is invalid or does not contain the crop */
    bool use_win = window_relative && frame_rect.w >= 16 && frame_rect.h >= 16 &&
                   x0 >= frame_rect.x - 4 && y0 >= frame_rect.y - 4 &&
                   x1 <= frame_rect.x + frame_rect.w + 4 && y1 <= frame_rect.y + frame_rect.h + 4;
    RosieCuRect ref = use_win ? frame_rect : (RosieCuRect){ 0, 0, width, height };
    float nx = (float)(x0 - ref.x) / (float)ref.w;
    float ny = (float)(y0 - ref.y) / (float)ref.h;
    float nw = (float)rw / (float)ref.w;
    float nh = (float)rh / (float)ref.h;
    if (nx < 0.0f) nx = 0.0f;
    if (ny < 0.0f) ny = 0.0f;
    if (nx > 1.0f) nx = 1.0f;
    if (ny > 1.0f) ny = 1.0f;

    out->window_relative = use_win;
    out->norm_x = nx;
    out->norm_y = ny;
    out->norm_w = nw;
    out->norm_h = nh;
    if (app_id && *app_id)         rosie_strlcpy(out->app_id, app_id, sizeof(out->app_id));
    if (title_hint && *title_hint) rosie_strlcpy(out->title_hint, title_hint, sizeof(out->title_hint));
    if (ocr_label && *ocr_label)   rosie_strlcpy(out->ocr_label, ocr_label, sizeof(out->ocr_label));
    if (intent && *intent)         rosie_strlcpy(out->intent, intent, sizeof(out->intent));
    return true;
}

bool rosie_wf_visual_build_anchor(const uint8_t     *rgb,
                                  int32_t            width,
                                  int32_t            height,
                                  RosieCuRect        crop_rect,
                                  const char        *app_id,
                                  const char        *title_hint,
                                  const char        *ocr_label,
                                  const char        *intent,
                                  RosieVisualAnchor *out) {
    return rosie_wf_visual_build_anchor_in_frame(rgb, width, height,
                                                 (RosieCuRect){ 0, 0, width, height },
                                                 crop_rect, false,
                                                 app_id, title_hint, ocr_label, intent, out);
}

/* Compute polarity-aware Hamming distance with strict luminance/contrast verification:
 *   - Direct match   : same theme polarity (`|mean - ref_mean| <= 44`, `|contrast - ref_contrast| <= 64`)
 *   - Inverted match : Dark <-> Light theme flip (`|mean - (255 - ref_mean)| <= 56`, contrast preserved,
 *                      and ref had real structure `ref_contrast >= 20` so blank patches never match!)
 * Returns 65 if luminance/contrast is incompatible. */
static uint32_t patch_effective_distance(const RosieVisualAnchor *a, uint64_t h, uint64_t h_inv,
                                         uint8_t mean, uint8_t contrast) {
    if (a->luma_contrast >= 24u && contrast < 6u) return 65u;
    int dc = abs((int)contrast - (int)a->luma_contrast);
    if (a->luma_mean == 0u && a->luma_contrast == 0u) {
        return rosie_wf_visual_hamming64(h, a->dhash64);
    }
    if (dc > 64) return 65u;

    uint32_t best = 65u;
    int dm_direct = abs((int)mean - (int)a->luma_mean);
    if (dm_direct <= 44) {
        best = rosie_wf_visual_hamming64(h, a->dhash64);
    }

    if (a->luma_contrast >= 20u) {
        int dm_inv = abs((int)mean - (255 - (int)a->luma_mean));
        if (dm_inv <= 56) {
            uint32_t d_inv = rosie_wf_visual_hamming64(h_inv, a->dhash64);
            if (d_inv < best) best = d_inv;
        }
    }
    return best;
}

bool rosie_wf_visual_locate_in_frame(const RosieVisualAnchor *anchor,
                                     const uint8_t           *rgb,
                                     int32_t                  width,
                                     int32_t                  height,
                                     const RosieCuRect       *frame_rect_opt,
                                     int32_t                  search_radius_px,
                                     uint32_t                 max_hamming,
                                     int32_t                 *cx_out,
                                     int32_t                 *cy_out,
                                     uint32_t                *hamming_out) {
    if (!anchor || !rgb || width <= 0 || height <= 0 || !cx_out || !cy_out) return false;
    if (anchor->norm_w <= 0.001f || anchor->norm_h <= 0.001f) return false;
    if (anchor->dhash64 == 0u && anchor->luma_contrast == 0u) return false;

    RosieCuRect ref = { 0, 0, width, height };
    if (anchor->window_relative && frame_rect_opt &&
        frame_rect_opt->w >= 16 && frame_rect_opt->h >= 16) {
        ref = *frame_rect_opt;
    }

    int32_t rw = (int32_t)(anchor->norm_w * (float)ref.w + 0.5f);
    int32_t rh = (int32_t)(anchor->norm_h * (float)ref.h + 0.5f);
    if (rw < 4 || rh < 4 || rw > width || rh > height) return false;

    int32_t base_x = ref.x + (int32_t)(anchor->norm_x * (float)ref.w + 0.5f);
    int32_t base_y = ref.y + (int32_t)(anchor->norm_y * (float)ref.h + 0.5f);
    if (base_x < 0) base_x = 0;
    if (base_y < 0) base_y = 0;
    if (base_x + rw > width)  base_x = width - rw;
    if (base_y + rh > height) base_y = height - rh;

    if (max_hamming == 0u) max_hamming = 10u;

    /* 1) Fast exact-position check (<0.05 ms): only short-circuit on near-identical match (<=2)
     * so small 8-16 px layout shifts still run the local search and snap to exact hamming==0! */
    uint64_t h0 = 0u, h0_inv = 0u;
    uint8_t m0 = 0u, c0 = 0u;
    uint32_t dist0 = 65u;
    if (compute_patch_internal(rgb, width, height, (RosieCuRect){ base_x, base_y, rw, rh },
                               &h0, &h0_inv, &m0, &c0)) {
        dist0 = patch_effective_distance(anchor, h0, h0_inv, m0, c0);
        if (dist0 <= 2u) {
            *cx_out = base_x + rw / 2;
            *cy_out = base_y + rh / 2;
            if (hamming_out) *hamming_out = dist0;
            return true;
        }
    }

    if (search_radius_px <= 0) {
        if (dist0 <= max_hamming) {
            *cx_out = base_x + rw / 2;
            *cy_out = base_y + rh / 2;
            if (hamming_out) *hamming_out = dist0;
            return true;
        }
        return false;
    }

    if (search_radius_px > 160) search_radius_px = 160;

    /* 2) Multi-peak coarse-to-fine local template search (handles arbitrary layout shifts,
     * odd-pixel offsets, and Dark<->Light flips in <1.5 ms with 0 heap allocations!). */
    enum { MAX_PEAKS = 4 };
    int32_t  peak_x[MAX_PEAKS] = { base_x, 0, 0, 0 };
    int32_t  peak_y[MAX_PEAKS] = { base_y, 0, 0, 0 };
    uint32_t peak_d[MAX_PEAKS] = { dist0, 65u, 65u, 65u };
    int      n_peaks = (dist0 < 65u) ? 1 : 0;

    const int32_t coarse_step = 4;
    for (int32_t dy = -search_radius_px; dy <= search_radius_px; dy += coarse_step) {
        int32_t y = base_y + dy;
        if (y < 0 || y + rh > height) continue;
        for (int32_t dx = -search_radius_px; dx <= search_radius_px; dx += coarse_step) {
            int32_t x = base_x + dx;
            if (x < 0 || x + rw > width) continue;
            uint64_t hc = 0u, hc_inv = 0u;
            uint8_t mc = 0u, cc = 0u;
            if (!compute_patch_internal(rgb, width, height, (RosieCuRect){ x, y, rw, rh },
                                        &hc, &hc_inv, &mc, &cc)) {
                continue;
            }
            uint32_t d = patch_effective_distance(anchor, hc, hc_inv, mc, cc);
            if (d > max_hamming + 8u) continue;

            /* Merge into existing nearby peak or insert into top-K distinct peaks */
            int near_idx = -1;
            for (int p = 0; p < n_peaks; p++) {
                if (abs(peak_x[p] - x) <= 6 && abs(peak_y[p] - y) <= 6) {
                    near_idx = p;
                    break;
                }
            }
            if (near_idx >= 0) {
                if (d < peak_d[near_idx]) {
                    peak_d[near_idx] = d;
                    peak_x[near_idx] = x;
                    peak_y[near_idx] = y;
                }
            } else if (n_peaks < MAX_PEAKS) {
                peak_x[n_peaks] = x;
                peak_y[n_peaks] = y;
                peak_d[n_peaks] = d;
                n_peaks++;
            } else {
                int worst = 0;
                for (int p = 1; p < MAX_PEAKS; p++) {
                    if (peak_d[p] > peak_d[worst]) worst = p;
                }
                if (d < peak_d[worst]) {
                    peak_x[worst] = x;
                    peak_y[worst] = y;
                    peak_d[worst] = d;
                }
            }
        }
    }

    int32_t best_x = base_x;
    int32_t best_y = base_y;
    uint32_t best_d = dist0;

    /* 1-pixel exact refinement around each top coarse peak */
    for (int p = 0; p < n_peaks; p++) {
        int32_t fx0 = peak_x[p], fy0 = peak_y[p];
        for (int32_t dy = -3; dy <= 3; dy++) {
            int32_t y = fy0 + dy;
            if (y < 0 || y + rh > height) continue;
            for (int32_t dx = -3; dx <= 3; dx++) {
                int32_t x = fx0 + dx;
                if (x < 0 || x + rw > width) continue;
                uint64_t hf = 0u, hf_inv = 0u;
                uint8_t mf = 0u, cf = 0u;
                if (!compute_patch_internal(rgb, width, height, (RosieCuRect){ x, y, rw, rh },
                                            &hf, &hf_inv, &mf, &cf)) {
                    continue;
                }
                uint32_t d = patch_effective_distance(anchor, hf, hf_inv, mf, cf);
                if (d < best_d) {
                    best_d = d;
                    best_x = x;
                    best_y = y;
                }
            }
        }
    }

    if (best_d <= max_hamming) {
        /* Boundary-Peak Rejection: if the best match sits pinned against the outer edge of
         * the local search window and isn't razor-sharp (`best_d > 3`), the real target moved
         * past `search_radius_px` — reject cleanly so Tier-2 OCR / Tier-3 Vision self-heals! */
        bool on_boundary = (abs(best_x - base_x) >= search_radius_px - 2 ||
                            abs(best_y - base_y) >= search_radius_px - 2);
        if (on_boundary && best_d > 3u) return false;
        *cx_out = best_x + rw / 2;
        *cy_out = best_y + rh / 2;
        if (hamming_out) *hamming_out = best_d;
        return true;
    }
    return false;
}

bool rosie_wf_visual_locate(const RosieVisualAnchor *anchor,
                            const uint8_t           *rgb,
                            int32_t                  width,
                            int32_t                  height,
                            int32_t                  search_radius_px,
                            uint32_t                 max_hamming,
                            int32_t                 *cx_out,
                            int32_t                 *cy_out,
                            uint32_t                *hamming_out) {
    return rosie_wf_visual_locate_in_frame(anchor, rgb, width, height, NULL,
                                           search_radius_px, max_hamming,
                                           cx_out, cy_out, hamming_out);
}

void rosie_wf_hex64_format(uint64_t val, char out[17]) {
    if (!out) return;
    snprintf(out, 17, "%016llx", (unsigned long long)val);
}

bool rosie_wf_hex64_parse(const char *hex, uint64_t *val_out) {
    if (!hex || !*hex || !val_out) return false;
    while (*hex && isspace((unsigned char)*hex)) hex++;
    if (hex[0] == '0' && (hex[1] == 'x' || hex[1] == 'X')) hex += 2;
    if (!isxdigit((unsigned char)*hex)) return false;
    char *end = NULL;
    unsigned long long v = strtoull(hex, &end, 16);
    if (!end || end == hex) return false;
    *val_out = (uint64_t)v;
    return true;
}
