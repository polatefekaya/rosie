/* Pure-C17 PP-OCRv4 ONNX Engine (Block 3b — Visual Text Layer, 0 MB GPU VRAM).
 *
 * Extracts crisp UTF-8 text labels + bounding boxes from any desktop frame or ROI
 * (works on Firefox, Electron, Wayland canvases, and terminals even when AT-SPI2 returns 0 nodes!):
 *   1. Loads `ch_PP-OCRv4_det_infer.onnx` + `ch_PP-OCRv4_rec_infer.onnx` from
 *      `~/.local/share/rosie/models/ocr/` via already-linked `libonnxruntime` (CPU, ~150 ms).
 *   2. Reads the 6,623-character dictionary directly from ONNX custom metadata (`"character"`).
 *   3. Runs DBNet text detection -> connected-component unclip -> batched 48px CTC recognition.
 *   4. Supports both RGB888 (`stride == fw * 3`) and RGBA8888 (`stride >= fw * 4`) buffers.
 *   5. Falls back to fast <0.3 ms edge-projection line segmentation when ONNX models aren't present.
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_scene.h"
#include "core/rosie_hw.h"

#ifdef ROSIE_HAS_ONNX
#include <onnxruntime_c_api.h>
#endif

#include <ctype.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct RosieCuOcr {
    char            model_dir[512];
    bool            has_onnx_models;
    pthread_mutex_t mu;
#ifdef ROSIE_HAS_ONNX
    const OrtApi   *api;
    OrtEnv         *env;
    OrtSession     *det_sess;
    OrtSession     *rec_sess;
    OrtMemoryInfo  *mem_info;
    char           *dict_buf;   /* single contiguous buffer owning all UTF-8 tokens */
    const char    **dict;       /* dict[0] = "", dict[1..n] = chars, dict[n+1] = " " */
    size_t          dict_size;
#endif
};

#ifdef ROSIE_HAS_ONNX

typedef struct {
    int32_t x0, y0, x1, y1;
    float   score;
    float   aspect;
} OcrDetBox;

static void ort_release_status(const OrtApi *api, OrtStatus *st) {
    if (st && api) api->ReleaseStatus(st);
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool resolve_ocr_pair(const char *dir, char *det_out, size_t dcap, char *rec_out, size_t rcap) {
    static const struct { const char *det; const char *rec; } k_pairs[] = {
        { "ch_PP-OCRv4_det_infer.onnx", "ch_PP-OCRv4_rec_infer.onnx" },
        { "ppocrv4_det_int8.onnx",      "ppocrv4_rec_int8.onnx" },
    };
    for (size_t i = 0; i < sizeof(k_pairs) / sizeof(k_pairs[0]); i++) {
        snprintf(det_out, dcap, "%s/%s", dir, k_pairs[i].det);
        snprintf(rec_out, rcap, "%s/%s", dir, k_pairs[i].rec);
        if (file_exists(det_out) && file_exists(rec_out)) return true;
    }
    return false;
}

/* Extract PP-OCRv4 character dictionary straight from ONNX custom metadata (`"character"`). */
static bool load_dict_from_onnx(RosieCuOcr *o) {
    OrtModelMetadata *meta = NULL;
    OrtAllocator *alloc = NULL;
    OrtStatus *st = o->api->SessionGetModelMetadata(o->rec_sess, &meta);
    if (st || !meta) { ort_release_status(o->api, st); return false; }

    st = o->api->GetAllocatorWithDefaultOptions(&alloc);
    if (st || !alloc) {
        ort_release_status(o->api, st);
        o->api->ReleaseModelMetadata(meta);
        return false;
    }

    char *raw = NULL;
    st = o->api->ModelMetadataLookupCustomMetadataMap(meta, alloc, "character", &raw);
    if (st || !raw) {
        ort_release_status(o->api, st);
        o->api->ReleaseModelMetadata(meta);
        return false;
    }

    size_t len = strlen(raw);
    o->dict_buf = (char *)malloc(len + 4u);
    if (!o->dict_buf) {
        ort_release_status(o->api, o->api->AllocatorFree(alloc, raw));
        o->api->ReleaseModelMetadata(meta);
        return false;
    }
    memcpy(o->dict_buf, raw, len + 1u);
    ort_release_status(o->api, o->api->AllocatorFree(alloc, raw));
    o->api->ReleaseModelMetadata(meta);

    /* Count lines */
    size_t n_lines = 0u;
    for (size_t i = 0; i < len; i++) {
        if (o->dict_buf[i] == '\n') n_lines++;
    }
    if (len > 0 && o->dict_buf[len - 1] != '\n') n_lines++;

    /* Index 0 = CTC blank, 1..n_lines = characters, n_lines+1 = space (" ") */
    o->dict = (const char **)calloc(n_lines + 3u, sizeof(const char *));
    if (!o->dict) return false;

    size_t idx = 0u;
    o->dict[idx++] = "";
    char *p = o->dict_buf;
    while (*p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        size_t sl = strlen(p);
        if (sl > 0 && p[sl - 1] == '\r') p[sl - 1] = '\0';
        o->dict[idx++] = p;
        if (!nl) break;
        p = nl + 1;
    }
    o->dict[idx++] = " ";
    o->dict_size = idx;
    return o->dict_size > 10u;
}

static inline void sample_bilinear_bgr(const uint8_t *img, int32_t fw, int32_t fh,
                                       int32_t stride, int32_t bpp,
                                       float sx, float sy,
                                       float *b_out, float *g_out, float *r_out) {
    if (sx < 0.0f) sx = 0.0f;
    if (sy < 0.0f) sy = 0.0f;
    if (sx > (float)(fw - 1)) sx = (float)(fw - 1);
    if (sy > (float)(fh - 1)) sy = (float)(fh - 1);
    int32_t x0 = (int32_t)sx;
    int32_t y0 = (int32_t)sy;
    int32_t x1 = (x0 + 1 < fw) ? (x0 + 1) : (fw - 1);
    int32_t y1 = (y0 + 1 < fh) ? (y0 + 1) : (fh - 1);
    float wx = sx - (float)x0;
    float wy = sy - (float)y0;
    float iwx = 1.0f - wx;
    float iwy = 1.0f - wy;

    const uint8_t *row0 = img + (size_t)y0 * (size_t)stride;
    const uint8_t *row1 = img + (size_t)y1 * (size_t)stride;
    const uint8_t *p00 = row0 + (size_t)x0 * (size_t)bpp;
    const uint8_t *p10 = row0 + (size_t)x1 * (size_t)bpp;
    const uint8_t *p01 = row1 + (size_t)x0 * (size_t)bpp;
    const uint8_t *p11 = row1 + (size_t)x1 * (size_t)bpp;

    /* Input buffer is RGB(A); PP-OCRv4 expects BGR channels normalized to [-1, +1]. */
    float r = ((float)p00[0] * iwx + (float)p10[0] * wx) * iwy +
              ((float)p01[0] * iwx + (float)p11[0] * wx) * wy;
    float g = ((float)p00[1] * iwx + (float)p10[1] * wx) * iwy +
              ((float)p01[1] * iwx + (float)p11[1] * wx) * wy;
    float b = ((float)p00[2] * iwx + (float)p10[2] * wx) * iwy +
              ((float)p01[2] * iwx + (float)p11[2] * wx) * wy;

    const float k = 2.0f / 255.0f;
    *b_out = b * k - 1.0f;
    *g_out = g * k - 1.0f;
    *r_out = r * k - 1.0f;
}

static int cmp_det_aspect(const void *a, const void *b) {
    const OcrDetBox *ba = (const OcrDetBox *)a;
    const OcrDetBox *bb = (const OcrDetBox *)b;
    if (ba->aspect < bb->aspect) return -1;
    if (ba->aspect > bb->aspect) return 1;
    return 0;
}

static size_t run_det_onnx(RosieCuOcr *o, const uint8_t *img, int32_t fw, int32_t fh,
                           int32_t stride, int32_t bpp, RosieCuRect roi,
                           OcrDetBox *boxes_out, size_t max_boxes) {
    int32_t x0 = roi.x < 0 ? 0 : roi.x;
    int32_t y0 = roi.y < 0 ? 0 : roi.y;
    int32_t x1 = (roi.x + roi.w > fw) ? fw : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h > fh) ? fh : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 16 || rh < 12) return 0u;

    /* Fast desktop detection scale: max_side <= 960 (e.g. 960x544 on 2560x1440), multiple of 32. */
    float max_side = (float)(rw > rh ? rw : rh);
    float ratio = (max_side > 960.0f) ? (960.0f / max_side) : 1.0f;

    int32_t dw = ((int32_t)((float)rw * ratio + 16.0f) / 32) * 32;
    int32_t dh = ((int32_t)((float)rh * ratio + 16.0f) / 32) * 32;
    if (dw < 32) dw = 32;
    if (dh < 32) dh = 32;

    size_t plane = (size_t)dw * (size_t)dh;
    float *in_data = (float *)malloc(plane * 3u * sizeof(float));
    if (!in_data) return 0u;

    float sx_step = (float)rw / (float)dw;
    float sy_step = (float)rh / (float)dh;
    float *ch_b = in_data;
    float *ch_g = in_data + plane;
    float *ch_r = in_data + plane * 2u;

    for (int32_t y = 0; y < dh; y++) {
        float sy = (float)y0 + ((float)y + 0.5f) * sy_step - 0.5f;
        size_t row_off = (size_t)y * (size_t)dw;
        for (int32_t x = 0; x < dw; x++) {
            float sx = (float)x0 + ((float)x + 0.5f) * sx_step - 0.5f;
            float bv, gv, rv;
            sample_bilinear_bgr(img, fw, fh, stride, bpp, sx, sy, &bv, &gv, &rv);
            ch_b[row_off + (size_t)x] = bv;
            ch_g[row_off + (size_t)x] = gv;
            ch_r[row_off + (size_t)x] = rv;
        }
    }

    int64_t in_dims[4] = { 1, 3, (int64_t)dh, (int64_t)dw };
    OrtValue *in_val = NULL;
    OrtValue *out_val = NULL;
    OrtStatus *st = o->api->CreateTensorWithDataAsOrtValue(
        o->mem_info, in_data, plane * 3u * sizeof(float), in_dims, 4u,
        ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st || !in_val) {
        ort_release_status(o->api, st);
        free(in_data);
        return 0u;
    }

    const char *in_names[1]  = { "x" };
    const char *out_names[1] = { "sigmoid_0.tmp_0" };
    st = o->api->Run(o->det_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1u,
                     out_names, 1u, &out_val);
    o->api->ReleaseValue(in_val);
    free(in_data);
    if (st || !out_val) {
        ort_release_status(o->api, st);
        if (out_val) o->api->ReleaseValue(out_val);
        return 0u;
    }

    float *prob = NULL;
    st = o->api->GetTensorMutableData(out_val, (void **)&prob);
    if (st || !prob) {
        ort_release_status(o->api, st);
        o->api->ReleaseValue(out_val);
        return 0u;
    }

    /* Fast 4-connected component extraction over prob >= 0.30 + DBNet unclip */
    uint8_t *vis = (uint8_t *)calloc(plane, 1u);
    int32_t *q   = (int32_t *)malloc(plane * sizeof(int32_t));
    size_t n_boxes = 0u;

    if (vis && q) {
        for (int32_t y = 0; y < dh && n_boxes < max_boxes; y++) {
            for (int32_t x = 0; x < dw && n_boxes < max_boxes; x++) {
                size_t p0 = (size_t)y * (size_t)dw + (size_t)x;
                if (vis[p0] || prob[p0] < 0.30f) continue;

                size_t head = 0u, tail = 0u;
                q[tail++] = (int32_t)p0;
                vis[p0] = 1u;

                int32_t bx0 = x, bx1 = x, by0 = y, by1 = y;
                double sum_p = 0.0;
                int32_t area = 0;

                while (head < tail) {
                    int32_t cur = q[head++];
                    int32_t cx = cur % dw;
                    int32_t cy = cur / dw;
                    sum_p += (double)prob[cur];
                    area++;
                    if (cx < bx0) bx0 = cx;
                    if (cx > bx1) bx1 = cx;
                    if (cy < by0) by0 = cy;
                    if (cy > by1) by1 = cy;

                    static const int32_t dx4[4] = { -1, 1, 0, 0 };
                    static const int32_t dy4[4] = { 0, 0, -1, 1 };
                    for (int k = 0; k < 4; k++) {
                        int32_t nx = cx + dx4[k];
                        int32_t ny = cy + dy4[k];
                        if (nx >= 0 && nx < dw && ny >= 0 && ny < dh) {
                            size_t np = (size_t)ny * (size_t)dw + (size_t)nx;
                            if (!vis[np] && prob[np] >= 0.30f) {
                                vis[np] = 1u;
                                q[tail++] = (int32_t)np;
                            }
                        }
                    }
                }

                int32_t bw = bx1 - bx0 + 1;
                int32_t bh = by1 - by0 + 1;
                float mean_p = (area > 0) ? (float)(sum_p / (double)area) : 0.0f;
                if (area < 6 || bw < 3 || bh < 2 || mean_p < 0.48f) continue;

                /* DBNet unclip expansion (unclip_ratio = 1.6) */
                float perim = 2.0f * (float)(bw + bh);
                float pad = ((float)area * 1.6f) / (perim > 1.0f ? perim : 1.0f);
                if (pad < 1.5f) pad = 1.5f;
                if (pad > (float)bh * 0.85f) pad = (float)bh * 0.85f;
                float pad_x = pad * 1.65f + 1.5f;
                float pad_y = pad * 1.05f + 0.5f;

                int32_t fx0 = x0 + (int32_t)floorf(((float)bx0 - pad_x) * sx_step);
                int32_t fy0 = y0 + (int32_t)floorf(((float)by0 - pad_y) * sy_step);
                int32_t fx1 = x0 + (int32_t)ceilf(((float)(bx1 + 1) + pad_x) * sx_step);
                int32_t fy1 = y0 + (int32_t)ceilf(((float)(by1 + 1) + pad_y) * sy_step);

                if (fx0 < x0) fx0 = x0;
                if (fy0 < y0) fy0 = y0;
                if (fx1 > x1) fx1 = x1;
                if (fy1 > y1) fy1 = y1;
                if (fx1 - fx0 < 6 || fy1 - fy0 < 6) continue;

                boxes_out[n_boxes].x0     = fx0;
                boxes_out[n_boxes].y0     = fy0;
                boxes_out[n_boxes].x1     = fx1;
                boxes_out[n_boxes].y1     = fy1;
                boxes_out[n_boxes].score  = mean_p;
                boxes_out[n_boxes].aspect = (float)(fx1 - fx0) / (float)(fy1 - fy0);
                n_boxes++;
            }
        }
    }

    free(vis);
    free(q);
    o->api->ReleaseValue(out_val);
    return n_boxes;
}

typedef struct {
    RosieCuRect rect;
    float       conf;
    char        label[128];
} OcrRecItem;

static bool is_pure_short_digits(const char *s) {
    size_t n = 0u;
    while (s[n]) {
        if (s[n] < '0' || s[n] > '9') return false;
        n++;
    }
    return n > 0u && n <= 3u;
}

static uint32_t run_rec_onnx(RosieCuOcr *o, const uint8_t *img, int32_t fw, int32_t fh,
                             int32_t stride, int32_t bpp,
                             OcrDetBox *boxes, size_t n_boxes,
                             RosieSceneGraph *graph_io) {
    if (n_boxes == 0u || !o->dict || o->dict_size == 0u) return 0u;

    /* Sort by aspect ratio so batches share tight uniform widths (minimal wasted compute!) */
    qsort(boxes, n_boxes, sizeof(OcrDetBox), cmp_det_aspect);

    const int32_t img_h = 48;
    const size_t max_batch = 16u;
    OcrRecItem *items = (OcrRecItem *)calloc(n_boxes, sizeof(OcrRecItem));
    size_t n_items = 0u;
    if (!items) return 0u;

    for (size_t bi = 0u; bi < n_boxes; bi += max_batch) {
        size_t B = n_boxes - bi;
        if (B > max_batch) B = max_batch;

        int32_t widths[16];
        int32_t w_max = 32;
        for (size_t i = 0u; i < B; i++) {
            int32_t bw = boxes[bi + i].x1 - boxes[bi + i].x0;
            int32_t bh = boxes[bi + i].y1 - boxes[bi + i].y0;
            int32_t rw = (int32_t)ceilf((float)img_h * ((float)bw / (float)(bh > 0 ? bh : 1)));
            if (rw < 16) rw = 16;
            if (rw > 320) rw = 320;
            widths[i] = rw;
            if (rw > w_max) w_max = rw;
        }
        /* Round batch width up to multiple of 4 for clean SIMD alignment */
        w_max = ((w_max + 3) / 4) * 4;

        size_t item_elems = (size_t)3u * (size_t)img_h * (size_t)w_max;
        float *in_data = (float *)calloc(B * item_elems, sizeof(float));
        if (!in_data) continue;

        size_t plane = (size_t)img_h * (size_t)w_max;
        for (size_t i = 0u; i < B; i++) {
            const OcrDetBox *bx = &boxes[bi + i];
            int32_t bw = bx->x1 - bx->x0;
            int32_t bh = bx->y1 - bx->y0;
            int32_t rw = widths[i];
            float sx_step = (float)bw / (float)rw;
            float sy_step = (float)bh / (float)img_h;

            float *base = in_data + i * item_elems;
            float *ch_b = base;
            float *ch_g = base + plane;
            float *ch_r = base + plane * 2u;

            for (int32_t y = 0; y < img_h; y++) {
                float sy = (float)bx->y0 + ((float)y + 0.5f) * sy_step - 0.5f;
                size_t row_off = (size_t)y * (size_t)w_max;
                for (int32_t x = 0; x < rw; x++) {
                    float sx = (float)bx->x0 + ((float)x + 0.5f) * sx_step - 0.5f;
                    float bv, gv, rv;
                    sample_bilinear_bgr(img, fw, fh, stride, bpp, sx, sy, &bv, &gv, &rv);
                    ch_b[row_off + (size_t)x] = bv;
                    ch_g[row_off + (size_t)x] = gv;
                    ch_r[row_off + (size_t)x] = rv;
                }
            }
        }

        int64_t in_dims[4] = { (int64_t)B, 3, (int64_t)img_h, (int64_t)w_max };
        OrtValue *in_val = NULL;
        OrtValue *out_val = NULL;
        OrtStatus *st = o->api->CreateTensorWithDataAsOrtValue(
            o->mem_info, in_data, B * item_elems * sizeof(float), in_dims, 4u,
            ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
        );
        if (st || !in_val) {
            ort_release_status(o->api, st);
            free(in_data);
            continue;
        }

        const char *in_names[1]  = { "x" };
        const char *out_names[1] = { "softmax_11.tmp_0" };
        st = o->api->Run(o->rec_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1u,
                         out_names, 1u, &out_val);
        o->api->ReleaseValue(in_val);
        free(in_data);
        if (st || !out_val) {
            ort_release_status(o->api, st);
            if (out_val) o->api->ReleaseValue(out_val);
            continue;
        }

        OrtTensorTypeAndShapeInfo *sinfo = NULL;
        int64_t odims[3] = { 0, 0, 0 };
        float *probs = NULL;
        bool ok_out = false;
        if (o->api->GetTensorTypeAndShape(out_val, &sinfo) == NULL && sinfo) {
            size_t ndims = 0u;
            if (o->api->GetDimensionsCount(sinfo, &ndims) == NULL && ndims == 3u &&
                o->api->GetDimensions(sinfo, odims, 3u) == NULL &&
                o->api->GetTensorMutableData(out_val, (void **)&probs) == NULL && probs) {
                ok_out = true;
            }
            o->api->ReleaseTensorTypeAndShapeInfo(sinfo);
        }

        if (ok_out && odims[0] == (int64_t)B && odims[1] > 0 && odims[2] > 1) {
            size_t T = (size_t)odims[1];
            size_t C = (size_t)odims[2];

            for (size_t i = 0u; i < B; i++) {
                char text[128];
                size_t pos = 0u;
                size_t prev_c = 0u;
                double sum_p = 0.0;
                size_t n_ch = 0u;

                const float *item_p = probs + i * T * C;
                for (size_t t = 0u; t < T; t++) {
                    const float *row = item_p + t * C;
                    size_t best_c = 0u;
                    float best_p = row[0];
                    for (size_t c = 1u; c < C; c++) {
                        if (row[c] > best_p) { best_p = row[c]; best_c = c; }
                    }
                    if (best_c > 0u && best_c != prev_c && best_c < o->dict_size) {
                        const char *tok = o->dict[best_c];
                        size_t tl = tok ? strlen(tok) : 0u;
                        if (tl > 0u && pos + tl + 1u < sizeof(text)) {
                            memcpy(text + pos, tok, tl);
                            pos += tl;
                        }
                        sum_p += (double)best_p;
                        n_ch++;
                    }
                    prev_c = best_c;
                }
                text[pos] = '\0';

                /* Trim leading/trailing ASCII whitespace */
                char *start = text;
                while (*start && isspace((unsigned char)*start)) start++;
                size_t slen = strlen(start);
                while (slen > 0u && isspace((unsigned char)start[slen - 1u])) start[--slen] = '\0';

                float conf = (n_ch > 0u) ? (float)(sum_p / (double)n_ch) : 0.0f;
                if (slen == 0u || conf < 0.55f) continue;

                OcrRecItem *it = &items[n_items++];
                it->rect = (RosieCuRect){
                    boxes[bi + i].x0,
                    boxes[bi + i].y0,
                    boxes[bi + i].x1 - boxes[bi + i].x0,
                    boxes[bi + i].y1 - boxes[bi + i].y0,
                };
                it->conf = conf;
                snprintf(it->label, sizeof(it->label), "%s", start);
            }
        }
        o->api->ReleaseValue(out_val);
    }

    /* Two-pass insert into RosieSceneGraph (64-node cap): real text UI labels FIRST
     * (buttons, tabs, search bars, menus), then pure short numbers (line gutters, badges)
     * only if spare slots remain! */
    uint32_t added = 0u;
    for (int pass = 0; pass < 2; pass++) {
        for (size_t i = 0u; i < n_items; i++) {
            bool num = is_pure_short_digits(items[i].label);
            if ((pass == 0 && num) || (pass == 1 && !num)) continue;
            RosieSceneNode n;
            memset(&n, 0, sizeof(n));
            n.role = ROSIE_ROLE_TEXT_BLOCK;
            n.rect = items[i].rect;
            n.source_mask = ROSIE_SRC_OCR;
            n.state_flags = ROSIE_UI_STATE_VISIBLE;
            n.confidence  = items[i].conf;
            snprintf(n.label, sizeof(n.label), "%s", items[i].label);
            if (rosie_scene_upsert_node(graph_io, &n, 0.55f) >= 0) added++;
        }
    }
    free(items);
    return added;
}

#endif /* ROSIE_HAS_ONNX */

static RosieCuOcr *ocr_create(const char *model_dir) {
    RosieCuOcr *o = (RosieCuOcr *)calloc(1u, sizeof(*o));
    if (!o) return NULL;
    pthread_mutex_init(&o->mu, NULL);

    if (model_dir && *model_dir) {
        snprintf(o->model_dir, sizeof(o->model_dir), "%s", model_dir);
    } else {
        const char *home = getenv("HOME");
        if (home && *home) {
            snprintf(o->model_dir, sizeof(o->model_dir), "%s/.local/share/rosie/models/ocr", home);
        }
    }

#ifdef ROSIE_HAS_ONNX
    if (o->model_dir[0]) {
        char det_path[640], rec_path[640];
        if (resolve_ocr_pair(o->model_dir, det_path, sizeof(det_path), rec_path, sizeof(rec_path))) {
            o->api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
            if (o->api &&
                o->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "rosie-ocr", &o->env) == NULL &&
                o->api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &o->mem_info) == NULL) {
                OrtSessionOptions *opts = NULL;
                if (o->api->CreateSessionOptions(&opts) == NULL && opts) {
                    int n_threads = rosie_hw_choose_onnx_threads(rosie_hw_physical_cores(), 8);
                    ort_release_status(o->api, o->api->SetIntraOpNumThreads(opts, n_threads));
                    ort_release_status(o->api, o->api->SetInterOpNumThreads(opts, 1));
                    ort_release_status(o->api, o->api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL));
                    ort_release_status(o->api, o->api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL));
                    ort_release_status(o->api, o->api->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0"));
                    ort_release_status(o->api, o->api->AddSessionConfigEntry(opts, "session.set_denormal_as_zero", "1"));
                    OrtStatus *sd = o->api->CreateSession(o->env, det_path, opts, &o->det_sess);
                    OrtStatus *sr = o->api->CreateSession(o->env, rec_path, opts, &o->rec_sess);
                    ort_release_status(o->api, sd);
                    ort_release_status(o->api, sr);
                    o->api->ReleaseSessionOptions(opts);
                    if (o->det_sess && o->rec_sess && load_dict_from_onnx(o)) {
                        o->has_onnx_models = true;
                        fprintf(stderr, "rosie-ocr: PP-OCRv4 ONNX ready (%zu chars, threads=%d, 0 MB VRAM)\n",
                                o->dict_size, n_threads);
                        fflush(stderr);
                    }
                }
            }
        }
    }
#endif
    return o;
}

static void ocr_destroy(RosieCuOcr *o) {
    if (!o) return;
#ifdef ROSIE_HAS_ONNX
    if (o->api) {
        if (o->rec_sess) o->api->ReleaseSession(o->rec_sess);
        if (o->det_sess) o->api->ReleaseSession(o->det_sess);
        if (o->mem_info) o->api->ReleaseMemoryInfo(o->mem_info);
        if (o->env)      o->api->ReleaseEnv(o->env);
    }
    free(o->dict);
    free(o->dict_buf);
#endif
    pthread_mutex_destroy(&o->mu);
    free(o);
}

/* Fallback fast horizontal edge-projection text-line segmentation (< 0.3 ms) when ONNX absent. */
static uint32_t ocr_extract_edge_fallback(const uint8_t *img, int32_t fw, int32_t fh,
                                          int32_t stride, int32_t bpp, RosieCuRect roi,
                                          RosieSceneGraph *graph_io) {
    int32_t x0 = roi.x < 0 ? 0 : roi.x;
    int32_t y0 = roi.y < 0 ? 0 : roi.y;
    int32_t x1 = (roi.x + roi.w) > fw ? fw : (roi.x + roi.w);
    int32_t y1 = (roi.y + roi.h) > fh ? fh : (roi.y + roi.h);
    int32_t rw = x1 - x0;
    int32_t rh = y1 - y0;
    if (rw < 12 || rh < 10 || rh > 2048) return 0u;

    uint32_t *row_edges = (uint32_t *)calloc((size_t)rh, sizeof(uint32_t));
    if (!row_edges) return 0u;

    for (int32_t ry = 0; ry < rh; ry++) {
        const uint8_t *row = img + (size_t)(y0 + ry) * (size_t)stride + (size_t)x0 * (size_t)bpp;
        uint32_t prev_l = 0, cnt = 0;
        for (int32_t rx = 0; rx < rw; rx++) {
            const uint8_t *px = row + (size_t)rx * (size_t)bpp;
            uint32_t l = ((uint32_t)px[0] * 77u + (uint32_t)px[1] * 150u + (uint32_t)px[2] * 29u) >> 8;
            if (rx > 0) {
                int32_t d = (int32_t)l - (int32_t)prev_l;
                if (d < 0) d = -d;
                if (d >= 24) cnt++;
            }
            prev_l = l;
        }
        row_edges[ry] = cnt;
    }

    uint32_t added = 0u;
    int32_t line_start = -1;
    for (int32_t ry = 0; ry <= rh; ry++) {
        bool has_glyph = (ry < rh) && (row_edges[ry] >= 3u);
        if (has_glyph && line_start < 0) {
            line_start = ry;
        } else if (!has_glyph && line_start >= 0) {
            int32_t lh = ry - line_start;
            if (lh >= 8 && lh <= 48) {
                RosieSceneNode n;
                memset(&n, 0, sizeof(n));
                n.role = ROSIE_ROLE_TEXT_BLOCK;
                n.rect = (RosieCuRect){ x0, y0 + line_start, rw, lh };
                n.source_mask = ROSIE_SRC_OCR;
                n.state_flags = ROSIE_UI_STATE_VISIBLE;
                n.confidence = 0.85f;
                snprintf(n.label, sizeof(n.label), "text-line@%d", y0 + line_start);
                if (rosie_scene_upsert_node(graph_io, &n, 0.55f) >= 0) added++;
            }
            line_start = -1;
        }
    }
    free(row_edges);
    return added;
}

static uint32_t ocr_extract_roi(RosieCuOcr *o, const uint8_t *img, int32_t fw, int32_t fh,
                                int32_t stride, RosieCuRect roi, RosieSceneGraph *graph_io) {
    if (!img || !graph_io || fw <= 0 || fh <= 0 || roi.w < 12 || roi.h < 10) return 0u;
    int32_t bpp = (stride >= fw * 4) ? 4 : 3;

#ifdef ROSIE_HAS_ONNX
    if (o && o->has_onnx_models) {
        pthread_mutex_lock(&o->mu);
        OcrDetBox boxes[128];
        size_t n_det = run_det_onnx(o, img, fw, fh, stride, bpp, roi, boxes, 128u);
        uint32_t added = run_rec_onnx(o, img, fw, fh, stride, bpp, boxes, n_det, graph_io);
        pthread_mutex_unlock(&o->mu);
        return added;
    }
#else
    (void)o;
#endif
    return ocr_extract_edge_fallback(img, fw, fh, stride, bpp, roi, graph_io);
}

static const RosieCuOcrBackend k_ocr_backend = {
    .name = "ppocrv4-onnx-cpu",
    .create = ocr_create,
    .destroy = ocr_destroy,
    .extract_roi = ocr_extract_roi,
};

const RosieCuOcrBackend *rosie_cu_ocr_backend(void) {
    return &k_ocr_backend;
}
