/* Pure C17 Platform-Agnostic Model-Driven Visual Tool-Cortex (v3.1 — Zero Brittle Heuristics). */
#include "core/rosie_cu_ground.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_sys_stage1 =
    "You are Rosie's OS Visual Agent. You see a desktop screenshot and a list of visible OCR text labels "
    "([id] \"text\" @ (x,y) in 0-1000).\n"
    "Choose the SINGLE best tool and reply ONLY with ONE JSON object:\n"
    "1. {\"som\": <id>} - ONLY when OCR text [id] ITSELF is the exact clickable button, menu item, tab, or link.\n"
    "2. {\"anchor\": <id>, \"dir\": \"left|right|above|below|near\"} - when the target is an icon, arrow, control, "
    "checkbox, radio circle, or input field NEXT TO / ABOVE / BELOW label [id]. Do NOT click the label itself.\n"
    "3. {\"box_2d\": [ymin, xmin, ymax, xmax]} - when the target is a visual icon, dock app, toolbar glyph, slider, "
    "or element not best matched by a text label.";

static const char *const k_sys_backtrack =
    "You are Rosie's OS Visual Agent performing a SECOND-PASS search. The darkened red-hatched region was "
    "already zoomed in 1:1 and did NOT contain the target.\n"
    "Search the REST of the screen and reply ONLY with ONE JSON object:\n"
    "1. {\"som\": <id>} - if an unsearched OCR text label [id] IS the exact target.\n"
    "2. {\"anchor\": <id>, \"dir\": \"left|right|above|below|near\"} - to zoom 1:1 near unsearched label [id].\n"
    "3. {\"box_2d\": [ymin, xmin, ymax, xmax]} - to zoom into a different unsearched region.\n"
    "4. {\"absent\": true} - ONLY if the requested element genuinely does not exist ANYWHERE on this screen.";

static const char *const k_sys_zoom =
    "You are Rosie's 1:1 High-Resolution Microscope. You see a crisp zoomed crop of the desktop.\n"
    "Reply ONLY with ONE JSON object:\n"
    "1. {\"box_2d\": [ymin, xmin, ymax, xmax]} - exact 0-1000 bounding box of the target inside THIS zoomed crop.\n"
    "2. {\"absent\": true} - ONLY if the requested target is completely absent from this zoomed crop.";

static const char *const k_sys_zoom_ctx =
    "You are Rosie's Context-Preserving 1:1 Microscope.\n"
    "Image 1 is the full desktop with a cyan box marking the zoomed region.\n"
    "Image 2 is the 1:1 zoomed view of ONLY the cyan box.\n"
    "Use Image 1 for global context (headers, corners, surrounding panels) and locate the exact target INSIDE Image 2.\n"
    "Reply ONLY with ONE JSON object in 0-1000 coordinates of Image 2:\n"
    "1. {\"box_2d\": [ymin, xmin, ymax, xmax]} - exact bounding box of the target inside Image 2.\n"
    "2. {\"absent\": true} - ONLY if the target is clearly NOT inside Image 2.";

bool rosie_cu_rgb_resize_bilinear(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                  uint8_t *dst_rgb, int32_t dw, int32_t dh) {
    if (!src_rgb || !dst_rgb || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return false;
    const float sx = (dw > 1) ? ((float)(sw - 1) / (float)(dw - 1)) : 0.0f;
    const float sy = (dh > 1) ? ((float)(sh - 1) / (float)(dh - 1)) : 0.0f;

    for (int32_t y = 0; y < dh; y++) {
        float fy = (float)y * sy;
        int32_t y0 = (int32_t)fy;
        int32_t y1 = (y0 + 1 < sh) ? (y0 + 1) : (sh - 1);
        float wy = fy - (float)y0;
        float iwy = 1.0f - wy;
        const uint8_t *row0 = src_rgb + (size_t)y0 * (size_t)sw * 3u;
        const uint8_t *row1 = src_rgb + (size_t)y1 * (size_t)sw * 3u;
        uint8_t *out = dst_rgb + (size_t)y * (size_t)dw * 3u;

        for (int32_t x = 0; x < dw; x++) {
            float fx = (float)x * sx;
            int32_t x0 = (int32_t)fx;
            int32_t x1 = (x0 + 1 < sw) ? (x0 + 1) : (sw - 1);
            float wx = fx - (float)x0;
            float iwx = 1.0f - wx;

            const uint8_t *p00 = row0 + (size_t)x0 * 3u;
            const uint8_t *p10 = row0 + (size_t)x1 * 3u;
            const uint8_t *p01 = row1 + (size_t)x0 * 3u;
            const uint8_t *p11 = row1 + (size_t)x1 * 3u;

            for (int c = 0; c < 3; c++) {
                float top = (float)p00[c] * iwx + (float)p10[c] * wx;
                float bot = (float)p01[c] * iwx + (float)p11[c] * wx;
                int iv = (int)(top * iwy + bot * wy + 0.5f);
                if (iv < 0) iv = 0;
                if (iv > 255) iv = 255;
                out[x * 3 + c] = (uint8_t)iv;
            }
        }
    }
    return true;
}

bool rosie_cu_rgb_crop(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                       RosieCuRect rect, uint8_t *dst_rgb) {
    if (!src_rgb || !dst_rgb || sw <= 0 || sh <= 0) return false;
    if (rect.x < 0 || rect.y < 0 || rect.w <= 0 || rect.h <= 0) return false;
    if (rect.x + rect.w > sw || rect.y + rect.h > sh) return false;

    const size_t row_bytes = (size_t)rect.w * 3u;
    for (int32_t y = 0; y < rect.h; y++) {
        const uint8_t *src = src_rgb + ((size_t)(rect.y + y) * (size_t)sw + (size_t)rect.x) * 3u;
        uint8_t *dst = dst_rgb + (size_t)y * row_bytes;
        memcpy(dst, src, row_bytes);
    }
    return true;
}

bool rosie_cu_rgb_fold_ultrawide(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                 uint8_t **out_rgb, RosieFoldGeom *geom_out) {
    if (!src_rgb || !out_rgb || !geom_out || sw <= 0 || sh <= 0) return false;
    *out_rgb = NULL;
    memset(geom_out, 0, sizeof(*geom_out));
    geom_out->orig_w = sw;
    geom_out->orig_h = sh;

    if ((float)sw <= (float)sh * 2.1f) {
        geom_out->folded = false;
        geom_out->out_w = sw;
        geom_out->out_h = sh;
        return true;
    }

    int32_t ov = sw / 16;
    int32_t half_w = (sw / 2) + ov;
    if (half_w > sw) half_w = sw;
    int32_t right_x0 = sw - half_w;
    int32_t out_h = sh * 2;

    uint8_t *buf = (uint8_t *)malloc((size_t)half_w * (size_t)out_h * 3u);
    if (!buf) return false;

    const size_t row_bytes = (size_t)half_w * 3u;
    for (int32_t y = 0; y < sh; y++) {
        const uint8_t *srow = src_rgb + (size_t)y * (size_t)sw * 3u;
        memcpy(buf + (size_t)y * row_bytes, srow, row_bytes);
        memcpy(buf + (size_t)(sh + y) * row_bytes, srow + (size_t)right_x0 * 3u, row_bytes);
    }
    for (int32_t y = sh - 1; y <= sh && y < out_h; y++) {
        if (y < 0) continue;
        uint8_t *drow = buf + (size_t)y * row_bytes;
        for (int32_t x = 0; x < half_w; x++) {
            drow[x * 3 + 0] = 255u; drow[x * 3 + 1] = 60u; drow[x * 3 + 2] = 100u;
        }
    }

    geom_out->folded   = true;
    geom_out->half_w   = half_w;
    geom_out->right_x0 = right_x0;
    geom_out->out_w    = half_w;
    geom_out->out_h    = out_h;
    *out_rgb = buf;
    return true;
}

void rosie_cu_fold_map_point(const RosieFoldGeom *geom, float px, float py,
                             int *nx_out, int *ny_out) {
    if (!geom || !nx_out || !ny_out) return;
    if (!geom->folded) {
        *nx_out = (int)(px * 1000.0f / (float)geom->orig_w);
        *ny_out = (int)(py * 1000.0f / (float)geom->orig_h);
        return;
    }
    if (px <= (float)(geom->half_w - (geom->orig_w / 32))) {
        *nx_out = (int)(px * 1000.0f / (float)geom->half_w);
        *ny_out = (int)((py / (float)geom->orig_h) * 500.0f);
    } else {
        *nx_out = (int)((px - (float)geom->right_x0) * 1000.0f / (float)geom->half_w);
        *ny_out = (int)(500.0f + (py / (float)geom->orig_h) * 500.0f);
    }
}

void rosie_cu_fold_unmap_norm(const RosieFoldGeom *geom, float nx, float ny,
                              float *orig_px_out, float *orig_py_out) {
    if (!geom || !orig_px_out || !orig_py_out) return;
    if (!geom->folded) {
        *orig_px_out = nx * (float)geom->orig_w / 1000.0f;
        *orig_py_out = ny * (float)geom->orig_h / 1000.0f;
        return;
    }
    if (ny < 500.0f) {
        *orig_px_out = nx * (float)geom->half_w / 1000.0f;
        *orig_py_out = (ny / 500.0f) * (float)geom->orig_h;
    } else {
        *orig_px_out = (float)geom->right_x0 + nx * (float)geom->half_w / 1000.0f;
        *orig_py_out = ((ny - 500.0f) / 500.0f) * (float)geom->orig_h;
    }
}

void rosie_cu_rgb_dim_rect(uint8_t *rgb, int32_t w, int32_t h, RosieCuRect rect) {
    if (!rgb || w <= 0 || h <= 0) return;
    int32_t x0 = rect.x < 0 ? 0 : rect.x;
    int32_t y0 = rect.y < 0 ? 0 : rect.y;
    int32_t x1 = (rect.x + rect.w > w) ? w : (rect.x + rect.w);
    int32_t y1 = (rect.y + rect.h > h) ? h : (rect.y + rect.h);
    for (int32_t y = y0; y < y1; y++) {
        uint8_t *row = rgb + (size_t)y * (size_t)w * 3u;
        for (int32_t x = x0; x < x1; x++) {
            if (((x + y) & 15) == 0) {
                row[x * 3 + 0] = 120u; row[x * 3 + 1] = 32u; row[x * 3 + 2] = 44u;
            } else {
                row[x * 3 + 0] = (uint8_t)(row[x * 3 + 0] >> 2);
                row[x * 3 + 1] = (uint8_t)(row[x * 3 + 1] >> 2);
                row[x * 3 + 2] = (uint8_t)(row[x * 3 + 2] >> 2);
            }
        }
    }
}

void rosie_cu_rgb_draw_roi_frame(uint8_t *rgb, int32_t w, int32_t h, RosieCuRect rect,
                                 uint8_t r, uint8_t g, uint8_t b, int32_t thickness) {
    if (!rgb || w <= 0 || h <= 0 || rect.w <= 0 || rect.h <= 0) return;
    if (thickness < 1) thickness = 1;
    int32_t x0 = rect.x < 0 ? 0 : rect.x;
    int32_t y0 = rect.y < 0 ? 0 : rect.y;
    int32_t x1 = (rect.x + rect.w > w) ? w : (rect.x + rect.w);
    int32_t y1 = (rect.y + rect.h > h) ? h : (rect.y + rect.h);
    if (x0 >= x1 || y0 >= y1) return;

    for (int32_t y = y0; y < y1; y++) {
        bool on_h_edge = (y - y0 < thickness) || (y1 - 1 - y < thickness);
        uint8_t *row = rgb + (size_t)y * (size_t)w * 3u;
        for (int32_t x = x0; x < x1; x++) {
            bool on_v_edge = (x - x0 < thickness) || (x1 - 1 - x < thickness);
            if (on_h_edge || on_v_edge) {
                row[x * 3 + 0] = r;
                row[x * 3 + 1] = g;
                row[x * 3 + 2] = b;
            }
        }
    }
}

bool rosie_cu_rgb_contrast_lens(uint8_t *rgb, int32_t w, int32_t h) {
    if (!rgb || w <= 2 || h <= 2) return false;
    const size_t npix = (size_t)w * (size_t)h;
    uint32_t hist[256];
    memset(hist, 0, sizeof(hist));
    double sum = 0.0, sum2 = 0.0;

    for (size_t i = 0; i < npix; i++) {
        uint8_t r = rgb[i * 3u + 0u];
        uint8_t g = rgb[i * 3u + 1u];
        uint8_t b = rgb[i * 3u + 2u];
        int lum = (77 * r + 150 * g + 29 * b) >> 8;
        if (lum < 0) lum = 0;
        if (lum > 255) lum = 255;
        hist[lum]++;
        sum += (double)lum;
        sum2 += (double)lum * (double)lum;
    }

    double mean = sum / (double)npix;
    double var = (sum2 / (double)npix) - mean * mean;
    double std = var > 0.0 ? sqrt(var) : 0.0;

    /* Find 2nd and 98th luminance percentiles */
    size_t p2_target = npix / 50u;
    size_t p98_target = npix - p2_target;
    size_t acc = 0u;
    int lo = 0, hi = 255;
    for (int v = 0; v < 256; v++) {
        acc += hist[v];
        if (acc >= p2_target) { lo = v; break; }
    }
    acc = 0u;
    for (int v = 0; v < 256; v++) {
        acc += hist[v];
        if (acc >= p98_target) { hi = v; break; }
    }

    /* Only enhance genuinely low-contrast / dark-on-dark patches (pure pixel physics!) */
    if (std >= 28.0 && (hi - lo) >= 100) return false;
    if (hi <= lo + 4) return false;

    const float scale = 235.0f / (float)(hi - lo);
    for (size_t i = 0; i < npix * 3u; i++) {
        float v = ((float)rgb[i] - (float)lo) * scale + 10.0f;
        if (v < 0.0f) v = 0.0f;
        if (v > 255.0f) v = 255.0f;
        rgb[i] = (uint8_t)(v + 0.5f);
    }
    return true;
}

bool rosie_cu_ground_fuse_3scale(float p0x, float p0y, bool has_p0,
                                 float p1x, float p1y,
                                 float p2x, float p2y, bool has_p2,
                                 float *out_x, float *out_y,
                                 bool *severe_div_out) {
    if (severe_div_out) *severe_div_out = false;
    if (!out_x || !out_y) return false;
    if (!has_p2) {
        *out_x = p1x;
        *out_y = p1y;
        return true;
    }

    float d12 = hypotf(p2x - p1x, p2y - p1y);
    if (d12 <= 28.0f) {
        /* Sub-patch Parallax Consensus midpoint cancels ViT patch jitter */
        *out_x = (p1x + p2x) * 0.5f;
        *out_y = (p1y + p2y) * 0.5f;
        return true;
    }

    if (has_p0) {
        float d01 = hypotf(p1x - p0x, p1y - p0y);
        float d02 = hypotf(p2x - p0x, p2y - p0y);
        /* If Global + Context-Preserving View-1 agree while tight View-2 drifted -> trust View-1 */
        if (d01 <= 36.0f && d12 > 36.0f) {
            *out_x = p1x;
            *out_y = p1y;
            return true;
        }
        /* If Global + View-2 agree while View-1 drifted -> trust View-2 */
        if (d02 <= 36.0f && d12 > 36.0f) {
            *out_x = p2x;
            *out_y = p2y;
            return true;
        }
        /* Severe divergence across ALL views -> likely hallucination -> backtrack */
        if (d12 > 110.0f && d01 > 80.0f) {
            if (severe_div_out) *severe_div_out = true;
            return false;
        }
    } else if (d12 > 110.0f) {
        if (severe_div_out) *severe_div_out = true;
        return false;
    }

    *out_x = p2x;
    *out_y = p2y;
    return true;
}

RosieCuRect rosie_cu_ground_clamp_square(int32_t W, int32_t H, float cx, float cy, int32_t side) {
    int32_t s = side;
    if (s < 200) s = 200;
    if (s > W) s = W;
    if (s > H) s = H;
    int32_t x = (int32_t)floorf(cx - (float)s * 0.5f);
    int32_t y = (int32_t)floorf(cy - (float)s * 0.5f);
    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x > W - s) x = W - s;
    if (y > H - s) y = H - s;
    return (RosieCuRect){ x, y, s, s };
}

RosieCuRect rosie_cu_ground_directional_roi(int32_t W, int32_t H, float lx, float ly,
                                            RosieGroundDir dir, int32_t side) {
    /* Shift crop center by 30% of side toward the requested spatial direction while keeping
     * the landmark itself anchored safely inside the frame (never clipping it out!). */
    float shift = (float)(side > 200 ? side : 200) * 0.30f;
    float cx = lx, cy = ly;
    switch (dir) {
        case ROSIE_DIR_LEFT:  cx -= shift; break;
        case ROSIE_DIR_RIGHT: cx += shift; break;
        case ROSIE_DIR_ABOVE: cy -= shift; break;
        case ROSIE_DIR_BELOW: cy += shift; break;
        case ROSIE_DIR_NEAR:
        default: break;
    }
    return rosie_cu_ground_clamp_square(W, H, cx, cy, side);
}

static void to_lower_copy(const char *src, char *dst, size_t cap) {
    size_t i = 0;
    while (src && src[i] && i + 1u < cap) {
        dst[i] = (char)tolower((unsigned char)src[i]);
        i++;
    }
    dst[i] = '\0';
}

static bool contains_word(const char *haystack, const char *word) {
    size_t wlen = strlen(word);
    if (wlen == 0u) return false;
    const char *p = haystack;
    while ((p = strstr(p, word)) != NULL) {
        bool left_ok = (p == haystack) || !isalnum((unsigned char)p[-1]);
        bool right_ok = !isalnum((unsigned char)p[wlen]);
        if (left_ok && right_ok) return true;
        p += wlen;
    }
    return false;
}

static bool is_fn_word(const char *w) {
    static const char *const k_fn[] = {
        "the", "and", "for", "with", "that", "this", "from", "into", "your", "have", "in", "of", "on", "to", "at"
    };
    for (size_t i = 0; i < sizeof(k_fn) / sizeof(k_fn[0]); i++) {
        if (strcmp(w, k_fn[i]) == 0) return true;
    }
    return false;
}

size_t rosie_cu_ground_rank_scene(const RosieSceneGraph *scene, const char *instruction,
                                  uint32_t *node_indices_out, size_t max_out) {
    if (!scene || !instruction || !node_indices_out || max_out == 0u || scene->n_nodes == 0u) return 0u;

    char instr_lo[512];
    to_lower_copy(instruction, instr_lo, sizeof(instr_lo));

    char quoted[8][64];
    size_t n_quoted = 0;
    for (const char *p = instr_lo; *p && n_quoted < 8u; ) {
        if (*p == '\'' || *p == '"') {
            char qch = *p++;
            const char *end = strchr(p, qch);
            if (end && end > p) {
                size_t len = (size_t)(end - p);
                if (len >= sizeof(quoted[0])) len = sizeof(quoted[0]) - 1u;
                memcpy(quoted[n_quoted], p, len);
                quoted[n_quoted][len] = '\0';
                n_quoted++;
                p = end + 1;
                continue;
            }
        }
        p++;
    }

    char toks[24][32];
    size_t n_toks = 0;
    for (const char *p = instr_lo; *p && n_toks < 24u; ) {
        while (*p && !isalnum((unsigned char)*p) && *p != '_' && *p != '+' && *p != '-') p++;
        if (!*p) break;
        size_t len = 0;
        while (p[len] && (isalnum((unsigned char)p[len]) || p[len] == '_' || p[len] == '+' || p[len] == '-')) len++;
        if (len >= 2u && len < sizeof(toks[0])) {
            char tmp[32];
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            if (!is_fn_word(tmp)) memcpy(toks[n_toks++], tmp, len + 1u);
        }
        p += len;
    }

    typedef struct { uint32_t idx; float score; } Ranked;
    Ranked ranked[ROSIE_SCENE_MAX_NODES];
    size_t n_ranked = 0;

    for (uint32_t i = 0; i < scene->n_nodes; i++) {
        if (!scene->nodes[i].label[0]) continue;
        char lbl[128];
        to_lower_copy(scene->nodes[i].label, lbl, sizeof(lbl));
        float sc = 0.0f;

        for (size_t q = 0; q < n_quoted; q++) {
            if (strcmp(lbl, quoted[q]) == 0) sc += 16.0f;
            else if (strstr(lbl, quoted[q]) || (strlen(lbl) >= 2u && strstr(quoted[q], lbl))) sc += 9.0f;
        }
        for (size_t t = 0; t < n_toks; t++) {
            if (strcmp(lbl, toks[t]) == 0) sc += 6.0f;
            else if (strstr(lbl, toks[t])) sc += contains_word(lbl, toks[t]) ? 3.4f : 2.2f;
        }
        if (sc > 0.0f) {
            float pen = (float)strlen(lbl) * 0.012f;
            if (pen > 1.0f) pen = 1.0f;
            ranked[n_ranked++] = (Ranked){ i, sc - pen };
        }
    }

    for (size_t i = 1; i < n_ranked; i++) {
        Ranked cur = ranked[i];
        size_t j = i;
        while (j > 0u && ranked[j - 1u].score < cur.score) {
            ranked[j] = ranked[j - 1u];
            j--;
        }
        ranked[j] = cur;
    }

    size_t take = (n_ranked < max_out) ? n_ranked : max_out;
    for (size_t i = 0; i < take; i++) node_indices_out[i] = ranked[i].idx;
    return take;
}

static RosieGroundDir parse_dir_token(const char *s) {
    if (!s) return ROSIE_DIR_NEAR;
    char lo[32];
    to_lower_copy(s, lo, sizeof(lo));
    if (strstr(lo, "right")) return ROSIE_DIR_RIGHT;
    if (strstr(lo, "left"))  return ROSIE_DIR_LEFT;
    if (strstr(lo, "above") || strstr(lo, "top") || strstr(lo, "up")) return ROSIE_DIR_ABOVE;
    if (strstr(lo, "below") || strstr(lo, "bottom") || strstr(lo, "down") || strstr(lo, "under")) return ROSIE_DIR_BELOW;
    return ROSIE_DIR_NEAR;
}

static unsigned long parse_json_uint_after_colon(const char *colon) {
    if (!colon) return 0ul;
    const char *q = colon + 1;
    while (*q && (*q == ' ' || *q == '\t' || *q == '"' || *q == '\'' || *q == '[')) q++;
    return strtoul(q, NULL, 10);
}

/* Locale-independent ASCII float parser (immune to LC_NUMERIC comma locales like tr_TR.UTF-8!). */
static bool parse_c_float(const char *s, const char **end_out, float *val_out) {
    if (!s || !val_out) return false;
    while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r') s++;
    float sign = 1.0f;
    if (*s == '-') { sign = -1.0f; s++; }
    else if (*s == '+') { s++; }
    bool any = false;
    double v = 0.0;
    while (*s >= '0' && *s <= '9') { v = v * 10.0 + (double)(*s - '0'); s++; any = true; }
    if (*s == '.') {
        s++;
        double frac = 0.1;
        while (*s >= '0' && *s <= '9') { v += (double)(*s - '0') * frac; frac *= 0.1; s++; any = true; }
    }
    if (!any) return false;
    *val_out = (float)(v * (double)sign);
    if (end_out) *end_out = s;
    return true;
}

static size_t parse_c_float_list(const char *s, float *vals, size_t max_vals) {
    size_t n = 0u;
    const char *p = s;
    while (p && *p && n < max_vals) {
        float f = 0.0f;
        const char *next = NULL;
        if (!parse_c_float(p, &next, &f)) break;
        vals[n++] = f;
        p = next;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p == ',') p++;
        else if (*p == '-' || *p == '+' || (*p >= '0' && *p <= '9')) continue;
        else break;
    }
    return n;
}

bool rosie_cu_ground_parse_response(const char *raw_text, RosieGroundParsed *out) {
    if (!raw_text || !out) return false;
    memset(out, 0, sizeof(*out));
    char lo[512];
    to_lower_copy(raw_text, lo, sizeof(lo));

    if (strstr(lo, "\"absent\"") && strstr(lo, "true")) {
        out->kind = ROSIE_GROUND_ABSENT;
        return true;
    }

    const char *p = strstr(lo, "\"anchor\"");
    if (p) {
        const char *colon = strchr(p + 8, ':');
        unsigned long id = parse_json_uint_after_colon(colon);
        if (id > 0ul) {
            out->kind = ROSIE_GROUND_ANCHOR;
            out->som_id = (uint32_t)id;
            out->anchor_dir = ROSIE_DIR_NEAR;
            const char *dp = strstr(lo, "\"dir\"");
            if (dp) {
                const char *q1 = strchr(dp + 5, '"');
                if (q1) out->anchor_dir = parse_dir_token(q1 + 1);
            }
            return true;
        }
    }

    p = strstr(lo, "\"som\"");
    if (p) {
        const char *colon = strchr(p + 5, ':');
        unsigned long id = parse_json_uint_after_colon(colon);
        if (id > 0ul) {
            out->kind = ROSIE_GROUND_SOM;
            out->som_id = (uint32_t)id;
            return true;
        }
    }

    /* Support <point>x y</point> (Qwen3-VL / UI-TARS / GUI-Owl native point syntax) */
    const char *ptag = strstr(lo, "<point>");
    if (ptag) {
        float v[2] = { 0.0f, 0.0f };
        if (parse_c_float_list(ptag + 7, v, 2u) == 2u) {
            if (v[0] > 0.0f && v[0] <= 1.0f && v[1] > 0.0f && v[1] <= 1.0f) {
                v[0] *= 1000.0f;
                v[1] *= 1000.0f;
            }
            out->kind = ROSIE_GROUND_XY;
            out->x = v[0];
            out->y = v[1];
            return true;
        }
    }

    p = strstr(lo, "\"bbox_2d\"");
    if (!p) p = strstr(lo, "\"box_2d\"");
    if (!p) p = strstr(lo, "\"coordinate\"");
    if (!p) p = strstr(lo, "\"point\"");
    const char *br = p ? strchr(p, '[') : strchr(lo, '[');
    if (!br) br = p ? strchr(p, '(') : strchr(lo, '(');
    if (br) {
        float v[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
        size_t nv = parse_c_float_list(br + 1, v, 4u);
        if (nv == 4u) {
            /* Auto-normalize 0.0..1.0 float boxes (OS-Atlas / Aguvis / InternVL) into 0..1000 */
            if (v[0] >= 0.0f && v[1] >= 0.0f && v[2] <= 1.0f && v[3] <= 1.0f &&
                (v[2] > 0.0f || v[3] > 0.0f) &&
                (v[0] < 1.0f || v[1] < 1.0f || v[2] < 1.0f || v[3] < 1.0f)) {
                for (int i = 0; i < 4; i++) v[i] *= 1000.0f;
            }
            out->kind = ROSIE_GROUND_BOX2D;
            out->y1 = v[0]; out->x1 = v[1]; out->y2 = v[2]; out->x2 = v[3];
            return true;
        }
        if (nv == 2u) {
            if (v[0] >= 0.0f && v[1] >= 0.0f && v[0] <= 1.0f && v[1] <= 1.0f &&
                (v[0] > 0.0f || v[1] > 0.0f) && (v[0] < 1.0f || v[1] < 1.0f)) {
                v[0] *= 1000.0f;
                v[1] *= 1000.0f;
            }
            out->kind = ROSIE_GROUND_XY;
            out->x = v[0]; out->y = v[1];
            return true;
        }
    }

    const char *px = strstr(lo, "\"x\"");
    const char *py = strstr(lo, "\"y\"");
    if (px && py) {
        const char *cx = strchr(px + 3, ':');
        const char *cy = strchr(py + 3, ':');
        float vx = 0.0f, vy = 0.0f;
        if (cx && cy && parse_c_float(cx + 1, NULL, &vx) && parse_c_float(cy + 1, NULL, &vy)) {
            if (vx >= 0.0f && vy >= 0.0f && vx <= 1.0f && vy <= 1.0f &&
                (vx > 0.0f || vy > 0.0f) && (vx < 1.0f || vy < 1.0f)) {
                vx *= 1000.0f;
                vy *= 1000.0f;
            }
            out->kind = ROSIE_GROUND_XY;
            out->x = vx;
            out->y = vy;
            return true;
        }
    }
    return false;
}

RosieGroundResult rosie_cu_ground_run(const RosieCuVisionBackend *vision, void *vision_ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const RosieSceneGraph *scene, const char *instruction) {
    RosieGroundResult res;
    memset(&res, 0, sizeof(res));
    if (!vision || !vision->ask_vision || !screen_rgb || W <= 0 || H <= 0 || !instruction) return res;

    uint32_t top_idx[20];
    size_t n_top = scene ? rosie_cu_ground_rank_scene(scene, instruction, top_idx, 20u) : 0u;
    int32_t max_wh = (W > H) ? W : H;

    RosieCuRect exclude = { 0, 0, 0, 0 };
    bool has_exclude = false;

    for (int attempt = 0; attempt < 2; attempt++) {
        /* Prepare optional exclusion-masked global view + Tool 1 Ultrawide 2-row folding */
        uint8_t *work_copy = NULL;
        const uint8_t *src = screen_rgb;
        if (has_exclude) {
            work_copy = (uint8_t *)malloc((size_t)W * (size_t)H * 3u);
            if (work_copy) {
                memcpy(work_copy, screen_rgb, (size_t)W * (size_t)H * 3u);
                rosie_cu_rgb_dim_rect(work_copy, W, H, exclude);
                src = work_copy;
            }
        }
        uint8_t *folded_buf = NULL;
        RosieFoldGeom fg;
        rosie_cu_rgb_fold_ultrawide(src, W, H, &folded_buf, &fg);
        const uint8_t *in_rgb = fg.folded ? folded_buf : src;

        uint8_t *s1_rgb = (uint8_t *)malloc(1024u * 1024u * 3u);
        if (!s1_rgb) { free(folded_buf); free(work_copy); return res; }
        rosie_cu_rgb_resize_bilinear(in_rgb, fg.out_w, fg.out_h, s1_rgb, 1024, 1024);
        free(folded_buf);
        free(work_copy);

        /* Format SceneGraph coordinates in exact folded (or normal) 0..1000 space */
        char usr1[3072];
        size_t off = (size_t)snprintf(usr1, sizeof(usr1), "INSTRUCTION: %s\n%s%sOCR_SCENEGRAPH:\n",
                                      instruction,
                                      fg.folded ? "NOTE: Wide screen stacked TOP=left half, BOTTOM=right half.\n" : "",
                                      has_exclude ? "NOTE: Darkened hatched region was searched and did NOT contain target.\n" : "");
        size_t listed = 0u;
        for (size_t i = 0; i < n_top && off + 96u < sizeof(usr1); i++) {
            const RosieSceneNode *nd = &scene->nodes[top_idx[i]];
            float ncx = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
            float ncy = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
            if (has_exclude && ncx >= (float)exclude.x && ncx <= (float)(exclude.x + exclude.w) &&
                ncy >= (float)exclude.y && ncy <= (float)(exclude.y + exclude.h)) {
                continue;
            }
            int nx = 0, ny = 0;
            rosie_cu_fold_map_point(&fg, ncx, ncy, &nx, &ny);
            off += (size_t)snprintf(usr1 + off, sizeof(usr1) - off,
                                    "[%zu] \"%.42s\" @ (x=%d,y=%d)\n", i + 1u, nd->label, nx, ny);
            listed++;
        }
        if (listed == 0u) off += (size_t)snprintf(usr1 + off, sizeof(usr1) - off, "(no matching OCR text)\n");
        snprintf(usr1 + off, sizeof(usr1) - off, "Reply JSON only.");

        char raw1[512] = "";
        bool ok1 = vision->ask_vision(vision_ctx, s1_rgb, 1024, 1024,
                                      has_exclude ? k_sys_backtrack : k_sys_stage1,
                                      usr1, 56, raw1, sizeof(raw1));
        free(s1_rgb);
        res.vision_calls++;

        RosieGroundParsed p1;
        bool has_p1 = ok1 && rosie_cu_ground_parse_response(raw1, &p1);
        if (has_p1 && p1.kind == ROSIE_GROUND_ABSENT) {
            res.target_absent = true;
            res.mode = ROSIE_GROUND_MODE_ABSENT_REFUSED;
            return res;
        }
        if (has_p1 && p1.kind == ROSIE_GROUND_SOM && p1.som_id >= 1u && p1.som_id <= n_top) {
            const RosieSceneNode *nd = &scene->nodes[top_idx[p1.som_id - 1u]];
            res.ok = true;
            res.px = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
            res.py = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
            res.matched_som_id = nd->som_id;
            res.mode = (attempt > 0) ? ROSIE_GROUND_MODE_BACKTRACKED : ROSIE_GROUND_MODE_OCR_SOM;
            return res;
        }

        float cx = (float)W * 0.5f, cy = (float)H * 0.5f;
        float s1_bw = 0.0f, s1_bh = 0.0f;
        bool is_anchor = false;

        if (has_p1 && p1.kind == ROSIE_GROUND_ANCHOR && p1.som_id >= 1u && p1.som_id <= n_top) {
            is_anchor = true;
            const RosieSceneNode *nd = &scene->nodes[top_idx[p1.som_id - 1u]];
            cx = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
            cy = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
            float shift = (float)((W < H) ? W : H) * 0.08f;
            if (p1.anchor_dir == ROSIE_DIR_RIGHT) cx += shift;
            else if (p1.anchor_dir == ROSIE_DIR_LEFT) cx -= shift;
            else if (p1.anchor_dir == ROSIE_DIR_ABOVE) cy -= shift;
            else if (p1.anchor_dir == ROSIE_DIR_BELOW) cy += shift;
        } else if (has_p1 && p1.kind == ROSIE_GROUND_BOX2D) {
            float x1p = 0.0f, y1p = 0.0f, x2p = 0.0f, y2p = 0.0f;
            rosie_cu_fold_unmap_norm(&fg, p1.x1, p1.y1, &x1p, &y1p);
            rosie_cu_fold_unmap_norm(&fg, p1.x2, p1.y2, &x2p, &y2p);
            cx = (x1p + x2p) * 0.5f;
            cy = (y1p + y2p) * 0.5f;
            s1_bw = fabsf(x2p - x1p);
            s1_bh = fabsf(y2p - y1p);
        } else if (has_p1 && p1.kind == ROSIE_GROUND_XY) {
            rosie_cu_fold_unmap_norm(&fg, p1.x, p1.y, &cx, &cy);
        }

        /* Optional Mid-Zoom on 2.5K-5K unanchored displays (skip for already-wide targets like search bars!) */
        if (max_wh >= 2200 && !is_anchor && s1_bw < 320.0f) {
            int32_t ms = (int32_t)((float)max_wh * 0.36f);
            if (ms < 920) ms = 920;
            if (ms > H) ms = H;
            RosieCuRect mrect = rosie_cu_ground_clamp_square(W, H, cx, cy, ms);
            uint8_t *mc = (uint8_t *)malloc((size_t)mrect.w * (size_t)mrect.h * 3u);
            uint8_t *md = (uint8_t *)malloc(896u * 896u * 3u);
            bool mid_abs = false;
            if (mc && md && rosie_cu_rgb_crop(screen_rgb, W, H, mrect, mc)) {
                rosie_cu_rgb_resize_bilinear(mc, mrect.w, mrect.h, md, 896, 896);
                char um[512];
                snprintf(um, sizeof(um), "INSTRUCTION: %s\nLocate target or reply {\"absent\": true}. JSON only.", instruction);
                char rm[256] = "";
                bool om = vision->ask_vision(vision_ctx, md, 896, 896, k_sys_zoom, um, 48, rm, sizeof(rm));
                res.vision_calls++;
                RosieGroundParsed pm;
                if (om && rosie_cu_ground_parse_response(rm, &pm)) {
                    if (pm.kind == ROSIE_GROUND_ABSENT) mid_abs = true;
                    else if (pm.kind == ROSIE_GROUND_BOX2D) {
                        cx = (float)mrect.x + ((pm.x1 + pm.x2) * 0.5f) * (float)mrect.w / 1000.0f;
                        cy = (float)mrect.y + ((pm.y1 + pm.y2) * 0.5f) * (float)mrect.h / 1000.0f;
                    }
                }
            }
            free(mc); free(md);
            if (mid_abs) {
                exclude = mrect; has_exclude = true; res.backtracks++;
                if (attempt == 0) continue;
                res.target_absent = true;
                res.mode = ROSIE_GROUND_MODE_ABSENT_REFUSED;
                return res;
            }
        }

        /* Box-Scaled 1:1 Native-Resolution Square Zoom (keeps wide controls like 640px search bars intact!) */
        int32_t fine_side = is_anchor ? 480 : ((max_wh <= 2100) ? 560 : 640);
        int32_t box_need = (int32_t)(fmaxf(s1_bw, s1_bh) * 2.2f);
        if (box_need > fine_side) fine_side = box_need;
        int32_t min_wh = (W < H) ? W : H;
        if (fine_side > min_wh) fine_side = min_wh;
        RosieCuRect frect = rosie_cu_ground_clamp_square(W, H, cx, cy, fine_side);
        uint8_t *fc = (uint8_t *)malloc((size_t)frect.w * (size_t)frect.h * 3u);
        uint8_t *fd = (uint8_t *)malloc(768u * 768u * 3u);
        bool z_abs = false;
        if (fc && fd && rosie_cu_rgb_crop(screen_rgb, W, H, frect, fc)) {
            rosie_cu_rgb_resize_bilinear(fc, frect.w, frect.h, fd, 768, 768);
            char u2[512];
            char r2[256] = "";
            bool ok2 = false;
            if (vision->ask_vision_pair) {
                int32_t gw = 640;
                int32_t gh = (int32_t)((int64_t)H * 640 / (W > 0 ? W : 1));
                if (gh < 64) gh = 64;
                if (gh > 640) { gh = 640; gw = (int32_t)((int64_t)W * 640 / (H > 0 ? H : 1)); }
                uint8_t *gmap = (uint8_t *)malloc((size_t)gw * (size_t)gh * 3u);
                if (gmap && rosie_cu_rgb_resize_bilinear(screen_rgb, W, H, gmap, gw, gh)) {
                    RosieCuRect groi = {
                        (int32_t)((int64_t)frect.x * gw / W),
                        (int32_t)((int64_t)frect.y * gh / H),
                        (int32_t)((int64_t)frect.w * gw / W),
                        (int32_t)((int64_t)frect.h * gh / H),
                    };
                    rosie_cu_rgb_draw_roi_frame(gmap, gw, gh, groi, 0u, 240u, 255u, 3);
                    snprintf(u2, sizeof(u2), "INSTRUCTION: %s\nReply JSON in 0-1000 coordinates of Image 2 only.", instruction);
                    ok2 = vision->ask_vision_pair(vision_ctx, gmap, gw, gh, fd, 768, 768, k_sys_zoom_ctx, u2, 48, r2, sizeof(r2));
                }
                free(gmap);
            }
            if (!ok2) {
                snprintf(u2, sizeof(u2), "INSTRUCTION: %s\nLocate target in this 1:1 crop or reply {\"absent\": true}. JSON only.", instruction);
                ok2 = vision->ask_vision(vision_ctx, fd, 768, 768, k_sys_zoom, u2, 48, r2, sizeof(r2));
            }
            res.vision_calls++;
            RosieGroundParsed p2;
            if (ok2 && rosie_cu_ground_parse_response(r2, &p2)) {
                if (p2.kind == ROSIE_GROUND_ABSENT) {
                    z_abs = true;
                } else if (p2.kind == ROSIE_GROUND_BOX2D) {
                    float px1 = (float)frect.x + ((p2.x1 + p2.x2) * 0.5f) * (float)frect.w / 1000.0f;
                    float py1 = (float)frect.y + ((p2.y1 + p2.y2) * 0.5f) * (float)frect.h / 1000.0f;

                    /* Parallax Consensus View-2 + 3-Scale Geometric Consensus (Global + View-1 + View-2) */
                    int32_t p_side = (int32_t)((float)frect.w * 0.62f);
                    if (p_side < 240) p_side = 240;
                    RosieCuRect qrect = rosie_cu_ground_clamp_square(W, H, px1 + 18.0f, py1 - 14.0f, p_side);
                    uint8_t *qc = (uint8_t *)malloc((size_t)qrect.w * (size_t)qrect.h * 3u);
                    uint8_t *qd = (uint8_t *)malloc(768u * 768u * 3u);
                    float px2 = px1, py2 = py1;
                    bool has_p2 = false;
                    if (qc && qd && rosie_cu_rgb_crop(screen_rgb, W, H, qrect, qc)) {
                        rosie_cu_rgb_resize_bilinear(qc, qrect.w, qrect.h, qd, 768, 768);
                        char rq[256] = "";
                        snprintf(u2, sizeof(u2), "INSTRUCTION: %s\nLocate target in this 1:1 crop or reply {\"absent\": true}. JSON only.", instruction);
                        bool okq = vision->ask_vision(vision_ctx, qd, 768, 768, k_sys_zoom, u2, 48, rq, sizeof(rq));
                        res.vision_calls++;
                        RosieGroundParsed pq;
                        if (okq && rosie_cu_ground_parse_response(rq, &pq) && pq.kind == ROSIE_GROUND_BOX2D) {
                            px2 = (float)qrect.x + ((pq.x1 + pq.x2) * 0.5f) * (float)qrect.w / 1000.0f;
                            py2 = (float)qrect.y + ((pq.y1 + pq.y2) * 0.5f) * (float)qrect.h / 1000.0f;
                            has_p2 = true;
                        }
                    }
                    free(qc); free(qd);
                    float fx = px1, fy = py1;
                    bool severe_div = false;
                    bool fused_ok = rosie_cu_ground_fuse_3scale(cx, cy, has_p1, px1, py1, px2, py2, has_p2,
                                                                &fx, &fy, &severe_div);
                    if (!fused_ok && severe_div && attempt == 0) {
                        z_abs = true;
                    } else {
                        res.ok = true;
                        res.px = fx;
                        res.py = fy;
                        res.mode = (attempt > 0) ? ROSIE_GROUND_MODE_BACKTRACKED
                                                 : (is_anchor ? ROSIE_GROUND_MODE_ANCHOR_ZOOM : ROSIE_GROUND_MODE_ZOOM_BOX);
                        free(fc); free(fd);
                        return res;
                    }
                }
            }
        }
        free(fc); free(fd);

        if (z_abs) {
            exclude = frect; has_exclude = true; res.backtracks++;
            if (attempt == 0) continue;
            /* If Stage-1 located a concrete box on the global view, prefer it over a false zoomed refusal! */
            if (has_p1 && p1.kind == ROSIE_GROUND_BOX2D) {
                res.ok = true;
                res.px = cx;
                res.py = cy;
                res.mode = ROSIE_GROUND_MODE_S1_DIRECT;
                return res;
            }
            res.target_absent = true;
            res.mode = ROSIE_GROUND_MODE_ABSENT_REFUSED;
            return res;
        }

        res.ok = has_p1;
        res.px = cx;
        res.py = cy;
        res.mode = ROSIE_GROUND_MODE_S1_DIRECT;
        return res;
    }

    return res;
}

const char *rosie_cu_ground_mode_name(RosieGroundMode mode) {
    switch (mode) {
        case ROSIE_GROUND_MODE_OCR_SOM:        return "ocr-som";
        case ROSIE_GROUND_MODE_S1_DIRECT:      return "s1-direct";
        case ROSIE_GROUND_MODE_ANCHOR_ZOOM:    return "anc-zoom";
        case ROSIE_GROUND_MODE_ZOOM_BOX:       return "zoom-box";
        case ROSIE_GROUND_MODE_BACKTRACKED:    return "backtrack";
        case ROSIE_GROUND_MODE_ABSENT_REFUSED: return "absent";
        default:                               return "fail";
    }
}
