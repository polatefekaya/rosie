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

bool rosie_wf_visual_compute_patch(const uint8_t *rgb,
                                   int32_t        width,
                                   int32_t        height,
                                   RosieCuRect    rect,
                                   uint64_t      *dhash_out,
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

    /* Sample a 9x8 grid (row-major) for horizontal gradient 64-bit dHash */
    float grid[8][9];
    float sum = 0.0f;
    float min_v = 255.0f;
    float max_v = 0.0f;

    for (int r = 0; r < 8; r++) {
        float fy = (float)y0 + (((float)r + 0.5f) * (float)rh) / 8.0f;
        for (int c = 0; c < 9; c++) {
            float fx = (float)x0 + (((float)c + 0.5f) * (float)rw) / 9.0f;
            float lv = sample_rgb_luma_bilinear(rgb, width, height, fx, fy);
            grid[r][c] = lv;
            sum += lv;
            if (lv < min_v) min_v = lv;
            if (lv > max_v) max_v = lv;
        }
    }

    uint64_t hash = 0u;
    uint32_t bit = 0u;
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (grid[r][c] > grid[r][c + 1]) {
                hash |= (UINT64_C(1) << bit);
            }
            bit++;
        }
    }

    *dhash_out = hash;
    if (luma_mean_out) {
        int m = (int)(sum / 72.0f + 0.5f);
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

bool rosie_wf_visual_build_anchor(const uint8_t     *rgb,
                                  int32_t            width,
                                  int32_t            height,
                                  RosieCuRect        crop_rect,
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

    out->norm_x = (float)x0 / (float)width;
    out->norm_y = (float)y0 / (float)height;
    out->norm_w = (float)rw / (float)width;
    out->norm_h = (float)rh / (float)height;
    if (app_id && *app_id)         rosie_strlcpy(out->app_id, app_id, sizeof(out->app_id));
    if (title_hint && *title_hint) rosie_strlcpy(out->title_hint, title_hint, sizeof(out->title_hint));
    if (ocr_label && *ocr_label)   rosie_strlcpy(out->ocr_label, ocr_label, sizeof(out->ocr_label));
    if (intent && *intent)         rosie_strlcpy(out->intent, intent, sizeof(out->intent));
    return true;
}

static bool patch_luma_compatible(const RosieVisualAnchor *a, uint8_t mean, uint8_t contrast) {
    if (a->luma_mean == 0u && a->luma_contrast == 0u) return true;
    int dm = abs((int)mean - (int)a->luma_mean);
    int dc = abs((int)contrast - (int)a->luma_contrast);
    /* Reject completely flat uniform patches matching a high-contrast button, or big brightness flips */
    if (a->luma_contrast >= 24u && contrast < 6u) return false;
    return (dm <= 44 && dc <= 64);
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
    if (!anchor || !rgb || width <= 0 || height <= 0 || !cx_out || !cy_out) return false;
    if (anchor->norm_w <= 0.001f || anchor->norm_h <= 0.001f) return false;
    if (anchor->dhash64 == 0u && anchor->luma_contrast == 0u) return false;

    int32_t rw = (int32_t)(anchor->norm_w * (float)width + 0.5f);
    int32_t rh = (int32_t)(anchor->norm_h * (float)height + 0.5f);
    if (rw < 4 || rh < 4 || rw > width || rh > height) return false;

    int32_t base_x = (int32_t)(anchor->norm_x * (float)width + 0.5f);
    int32_t base_y = (int32_t)(anchor->norm_y * (float)height + 0.5f);
    if (base_x < 0) base_x = 0;
    if (base_y < 0) base_y = 0;
    if (base_x + rw > width)  base_x = width - rw;
    if (base_y + rh > height) base_y = height - rh;

    if (max_hamming == 0u) max_hamming = 10u;

    /* 1) Fast exact-position check (<0.05 ms) */
    uint64_t h0 = 0u;
    uint8_t m0 = 0u, c0 = 0u;
    if (rosie_wf_visual_compute_patch(rgb, width, height, (RosieCuRect){ base_x, base_y, rw, rh },
                                      &h0, &m0, &c0)) {
        uint32_t dist0 = rosie_wf_visual_hamming64(h0, anchor->dhash64);
        if (dist0 <= 6u && patch_luma_compatible(anchor, m0, c0)) {
            *cx_out = base_x + rw / 2;
            *cy_out = base_y + rh / 2;
            if (hamming_out) *hamming_out = dist0;
            return true;
        }
    }

    if (search_radius_px <= 0) {
        if (patch_luma_compatible(anchor, m0, c0)) {
            uint32_t d = rosie_wf_visual_hamming64(h0, anchor->dhash64);
            if (d <= max_hamming) {
                *cx_out = base_x + rw / 2;
                *cy_out = base_y + rh / 2;
                if (hamming_out) *hamming_out = d;
                return true;
            }
        }
        return false;
    }

    if (search_radius_px > 160) search_radius_px = 160;

    /* 2) Coarse-to-fine local template search (handles layout shifts & resized windows in <2 ms!) */
    int32_t best_x = base_x;
    int32_t best_y = base_y;
    uint32_t best_d = 65u;

    const int32_t coarse_step = 6;
    for (int32_t dy = -search_radius_px; dy <= search_radius_px; dy += coarse_step) {
        int32_t y = base_y + dy;
        if (y < 0 || y + rh > height) continue;
        for (int32_t dx = -search_radius_px; dx <= search_radius_px; dx += coarse_step) {
            int32_t x = base_x + dx;
            if (x < 0 || x + rw > width) continue;
            uint64_t hc = 0u;
            uint8_t mc = 0u, cc = 0u;
            if (!rosie_wf_visual_compute_patch(rgb, width, height, (RosieCuRect){ x, y, rw, rh },
                                               &hc, &mc, &cc)) {
                continue;
            }
            if (!patch_luma_compatible(anchor, mc, cc)) continue;
            uint32_t d = rosie_wf_visual_hamming64(hc, anchor->dhash64);
            if (d < best_d) {
                best_d = d;
                best_x = x;
                best_y = y;
            }
        }
    }

    /* Fine 2-pixel refinement around best coarse candidate */
    if (best_d <= max_hamming + 6u) {
        int32_t fx0 = best_x, fy0 = best_y;
        for (int32_t dy = -coarse_step; dy <= coarse_step; dy += 2) {
            int32_t y = fy0 + dy;
            if (y < 0 || y + rh > height) continue;
            for (int32_t dx = -coarse_step; dx <= coarse_step; dx += 2) {
                int32_t x = fx0 + dx;
                if (x < 0 || x + rw > width) continue;
                uint64_t hf = 0u;
                uint8_t mf = 0u, cf = 0u;
                if (!rosie_wf_visual_compute_patch(rgb, width, height, (RosieCuRect){ x, y, rw, rh },
                                                   &hf, &mf, &cf)) {
                    continue;
                }
                if (!patch_luma_compatible(anchor, mf, cf)) continue;
                uint32_t d = rosie_wf_visual_hamming64(hf, anchor->dhash64);
                if (d < best_d) {
                    best_d = d;
                    best_x = x;
                    best_y = y;
                }
            }
        }
    }

    if (best_d <= max_hamming) {
        *cx_out = best_x + rw / 2;
        *cy_out = best_y + rh / 2;
        if (hamming_out) *hamming_out = best_d;
        return true;
    }
    return false;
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
