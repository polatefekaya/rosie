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

static void draw_panel_badge(uint8_t *rgb, int32_t w, int32_t h, int32_t bx, int32_t by, size_t idx) {
    static const uint8_t k_glyphs[4][7] = {
        { 0x0Eu, 0x11u, 0x11u, 0x1Fu, 0x11u, 0x11u, 0x11u }, /* A */
        { 0x1Eu, 0x11u, 0x11u, 0x1Eu, 0x11u, 0x11u, 0x1Eu }, /* B */
        { 0x0Eu, 0x11u, 0x10u, 0x10u, 0x10u, 0x11u, 0x0Eu }, /* C */
        { 0x1Cu, 0x12u, 0x11u, 0x11u, 0x11u, 0x12u, 0x1Cu }, /* D */
    };
    if (!rgb || idx >= 4u) return;
    const int32_t scale = 2;
    const int32_t pad = 4;
    const int32_t bw = 5 * scale + pad * 2;
    const int32_t bh = 7 * scale + pad * 2;

    for (int32_t dy = 0; dy < bh; dy++) {
        int32_t py = by + dy;
        if (py < 0 || py >= h) continue;
        uint8_t *row = rgb + (size_t)py * (size_t)w * 3u;
        for (int32_t dx = 0; dx < bw; dx++) {
            int32_t px = bx + dx;
            if (px < 0 || px >= w) continue;
            bool border = (dx == 0 || dy == 0 || dx + 1 == bw || dy + 1 == bh);
            row[px * 3 + 0] = border ? 0u : 18u;
            row[px * 3 + 1] = border ? 240u : 20u;
            row[px * 3 + 2] = border ? 255u : 28u;
        }
    }
    for (int32_t gy = 0; gy < 7; gy++) {
        uint8_t bits = k_glyphs[idx][gy];
        for (int32_t gx = 0; gx < 5; gx++) {
            if (((bits >> (4 - gx)) & 1u) == 0u) continue;
            for (int32_t sy = 0; sy < scale; sy++) {
                int32_t py = by + pad + gy * scale + sy;
                if (py < 0 || py >= h) continue;
                uint8_t *row = rgb + (size_t)py * (size_t)w * 3u;
                for (int32_t sx = 0; sx < scale; sx++) {
                    int32_t px = bx + pad + gx * scale + sx;
                    if (px < 0 || px >= w) continue;
                    row[px * 3 + 0] = 255u;
                    row[px * 3 + 1] = 255u;
                    row[px * 3 + 2] = 255u;
                }
            }
        }
    }
}

bool rosie_cu_rgb_stitch_2x2(const uint8_t *screen_rgb, int32_t W, int32_t H,
                             const RosieCuRect *tile_rects, size_t n_tiles,
                             int32_t cell_side, int32_t border,
                             uint8_t **out_rgb, RosieStitch2x2Geom *geom_out) {
    if (!screen_rgb || !tile_rects || !out_rgb || !geom_out || W <= 0 || H <= 0 || n_tiles < 2u) {
        return false;
    }
    *out_rgb = NULL;
    memset(geom_out, 0, sizeof(*geom_out));
    if (n_tiles > 4u) n_tiles = 4u;
    if (cell_side < 128) cell_side = 128;
    if (cell_side > 640) cell_side = 640;
    if (border < 2) border = 2;
    if (border > 16) border = 16;

    const int32_t out_w = 2 * cell_side + 3 * border;
    const int32_t out_h = 2 * cell_side + 3 * border;
    uint8_t *canvas = (uint8_t *)calloc((size_t)out_w * (size_t)out_h * 3u, 1u);
    if (!canvas) return false;

    /* High-contrast cyan divider cross between the 4 tiles so visual self-attention separates panels cleanly */
    const int32_t mid0 = border + cell_side;
    for (int32_t y = 0; y < out_h; y++) {
        uint8_t *row = canvas + (size_t)y * (size_t)out_w * 3u;
        bool on_h_mid = (y >= mid0 && y < mid0 + border);
        for (int32_t x = 0; x < out_w; x++) {
            bool on_v_mid = (x >= mid0 && x < mid0 + border);
            if (on_h_mid || on_v_mid) {
                row[x * 3 + 0] = 0u;
                row[x * 3 + 1] = 220u;
                row[x * 3 + 2] = 255u;
            }
        }
    }

    uint8_t *cell = (uint8_t *)malloc((size_t)cell_side * (size_t)cell_side * 3u);
    if (!cell) { free(canvas); return false; }

    for (size_t q = 0; q < n_tiles; q++) {
        RosieCuRect r = tile_rects[q];
        if (r.x < 0) r.x = 0;
        if (r.y < 0) r.y = 0;
        if (r.w <= 0) r.w = 1;
        if (r.h <= 0) r.h = 1;
        if (r.x + r.w > W) r.w = W - r.x;
        if (r.y + r.h > H) r.h = H - r.y;
        geom_out->tile_rects[q] = r;

        uint8_t *crop = (uint8_t *)malloc((size_t)r.w * (size_t)r.h * 3u);
        if (!crop) { free(cell); free(canvas); return false; }
        bool ok = rosie_cu_rgb_crop(screen_rgb, W, H, r, crop) &&
                  rosie_cu_rgb_resize_bilinear(crop, r.w, r.h, cell, cell_side, cell_side);
        free(crop);
        if (!ok) { free(cell); free(canvas); return false; }
        (void)rosie_cu_rgb_contrast_lens(cell, cell_side, cell_side);

        int32_t col = (int32_t)(q & 1u);
        int32_t row_idx = (int32_t)(q >> 1u);
        int32_t ox = border + col * (cell_side + border);
        int32_t oy = border + row_idx * (cell_side + border);
        const size_t rb = (size_t)cell_side * 3u;
        for (int32_t y = 0; y < cell_side; y++) {
            memcpy(canvas + ((size_t)(oy + y) * (size_t)out_w + (size_t)ox) * 3u,
                   cell + (size_t)y * rb, rb);
        }
        draw_panel_badge(canvas, out_w, out_h, ox + 4, oy + 4, q);
    }

    free(cell);
    geom_out->n_tiles   = n_tiles;
    geom_out->cell_side = cell_side;
    geom_out->border    = border;
    geom_out->out_w     = out_w;
    geom_out->out_h     = out_h;
    *out_rgb = canvas;
    return true;
}

bool rosie_cu_stitch_2x2_unmap(const RosieStitch2x2Geom *geom, float nx, float ny,
                               size_t *tile_idx_out, float *orig_px_out, float *orig_py_out) {
    if (!geom || geom->n_tiles < 2u || geom->cell_side <= 0 || geom->out_w <= 0 || geom->out_h <= 0 ||
        !orig_px_out || !orig_py_out) {
        return false;
    }
    float cx = nx * (float)geom->out_w / 1000.0f;
    float cy = ny * (float)geom->out_h / 1000.0f;
    int col = (cx >= (float)geom->out_w * 0.5f) ? 1 : 0;
    int row = (cy >= (float)geom->out_h * 0.5f) ? 1 : 0;
    size_t q = (size_t)(row * 2 + col);
    if (q >= geom->n_tiles) q = 0u;

    int32_t ox = geom->border + (int32_t)(q & 1u) * (geom->cell_side + geom->border);
    int32_t oy = geom->border + (int32_t)(q >> 1u) * (geom->cell_side + geom->border);
    float u = (cx - (float)ox) / (float)geom->cell_side;
    float v = (cy - (float)oy) / (float)geom->cell_side;
    if (u < 0.0f) u = 0.0f;
    if (u > 1.0f) u = 1.0f;
    if (v < 0.0f) v = 0.0f;
    if (v > 1.0f) v = 1.0f;

    const RosieCuRect *tr = &geom->tile_rects[q];
    *orig_px_out = (float)tr->x + u * (float)tr->w;
    *orig_py_out = (float)tr->y + v * (float)tr->h;
    if (tile_idx_out) *tile_idx_out = q;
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

/* Universal linguistic check: does `ins` (lowercased) target a non-text graphical widget,
 * a spatial offset relative to a text landmark, or a single character inside a word?
 * Clicking the center of an OCR word box is ONLY semantically valid when the user wants
 * to click that text label itself — never a checkbox/toggle/icon next to it! */
static bool instruction_targets_non_text_or_offset(const char *ins) {
    if (!ins || !*ins) return false;

    /* 1) Non-text graphical widgets & sub-character targets where nearby text is a landmark, not the hitbox */
    static const char *const k_non_text_words[] = {
        "checkbox", "toggle", "switch", "radio", "slider", "scrollbar", "scroll",
        "dropdown", "combobox", "icon", "glyph", "symbol", "arrow", "circle",
        "square", "triangle", "rectangle", "cross", "dot", "dots", "star",
        "avatar", "thumbnail", "image", "photo", "picture", "chart", "graph",
        "divider", "border", "handle", "stepper", "spinner", "swatch", "caret",
        "chevron", "cell", "column", "row", "grid", "input", "field", "textarea",
        "cursor", "letter", "character", "exclamation", "punctuation",
        "parentheses", "bracket", "endpoint", "fullscreen"
    };
    for (size_t i = 0u; i < sizeof(k_non_text_words) / sizeof(k_non_text_words[0]); i++) {
        if (contains_word(ins, k_non_text_words[i])) return true;
    }

    /* 2) Spatial / relational / sub-text offsets where quoted text is an anchor, NOT the target center */
    static const char *const k_spatial_phrases[] = {
        "left of", "right of", "to the left", "to the right",
        "above ", "below ", "under ", "beneath ", "beside ", "next to ",
        "adjacent", "opposite", "between ",
        "before the ", "after the ", "right after ", "right before ", "inside the ",
        "top-right", "top-left", "bottom-right", "bottom-left",
        "top right", "top left", "bottom right", "bottom left",
        "upper right", "upper left", "lower right", "lower left",
        "corner of", "edge of", "end of", "part of", "way from",
        "middle option", "right-most", "left-most", "rightmost", "leftmost",
        "check box", "text box", "search box", "input box", "color picker",
        "\"x\"", "'x'", "close button", "minimize", "maximize"
    };
    for (size_t i = 0u; i < sizeof(k_spatial_phrases) / sizeof(k_spatial_phrases[0]); i++) {
        if (strstr(ins, k_spatial_phrases[i]) != NULL) return true;
    }

    return false;
}

bool rosie_cu_ground_instruction_needs_vision(const char *instruction) {
    if (!instruction || !*instruction) return true;
    char ins[256];
    size_t n = 0u;
    for (; instruction[n] && n + 1u < sizeof(ins); n++) {
        ins[n] = (char)tolower((unsigned char)instruction[n]);
    }
    ins[n] = '\0';
    return instruction_targets_non_text_or_offset(ins);
}

bool rosie_cu_ground_should_try_ocr_fastpath(const RosieSceneGraph *scene, const char *instruction) {
    if (!scene || scene->n_nodes == 0u || !instruction || !*instruction) return false;

    char ins[512];
    to_lower_copy(instruction, ins, sizeof(ins));

    /* Never let upfront 4B OCR-SoM hijack non-text controls, spatial offsets, or sub-character clicks!
     * Those belong to the high-res Vision Specialist (which still uses PP-OCRv4 safely as a landmark!). */
    if (instruction_targets_non_text_or_offset(ins)) return false;

    /* Extract quoted phrases (>=3 chars) and content tokens from instruction */
    char quoted[4][64];
    size_t n_quoted = 0u;
    for (const char *p = ins; *p && n_quoted < 4u; p++) {
        if (*p == '"' || *p == '\'') {
            char qch = *p;
            const char *end = strchr(p + 1, qch);
            if (end && end > p + 1) {
                size_t len = (size_t)(end - (p + 1));
                if (len >= 3u && len < sizeof(quoted[0])) {
                    memcpy(quoted[n_quoted], p + 1, len);
                    quoted[n_quoted][len] = '\0';
                    n_quoted++;
                }
                p = end;
            }
        }
    }

    char toks[16][32];
    size_t n_toks = 0u;
    for (const char *p = ins; *p && n_toks < 16u; ) {
        while (*p && !isalnum((unsigned char)*p) && *p != '_' && *p != '-' && *p != '+') p++;
        if (!*p) break;
        size_t len = 0u;
        while (p[len] && (isalnum((unsigned char)p[len]) || p[len] == '_' || p[len] == '-' || p[len] == '+')) len++;
        if (len >= 2u && len < sizeof(toks[0])) {
            char tmp[32];
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            if (!is_fn_word(tmp)) memcpy(toks[n_toks++], tmp, len + 1u);
        }
        p += len;
    }

    for (uint32_t i = 0; i < scene->n_nodes; i++) {
        if (!scene->nodes[i].label[0]) continue;
        char lbl[128];
        to_lower_copy(scene->nodes[i].label, lbl, sizeof(lbl));
        if (!lbl[0]) continue;

        /* 1) Exact match on an explicit quoted phrase (e.g. "Save As", "Normal").
         * For single-word quotes (e.g. "File"), require exact OCR box match so we don't
         * hijack onto unrelated multi-word labels like "File Explorer Settings". */
        for (size_t q = 0u; q < n_quoted; q++) {
            if (strcmp(lbl, quoted[q]) == 0) return true;
            if (strchr(quoted[q], ' ') != NULL && contains_word(lbl, quoted[q])) return true;
        }
        /* 2) Single-word instruction matching an OCR label verbatim (e.g. "clipboard", "Settings") */
        if (n_toks == 1u && strcmp(lbl, toks[0]) == 0) return true;
        /* 3) Multi-word instruction: require >= 2 distinct content words matching the SAME OCR box! */
        if (n_toks >= 2u) {
            size_t matched = 0u;
            for (size_t t = 0u; t < n_toks; t++) {
                if (contains_word(lbl, toks[t])) matched++;
            }
            if (matched >= 2u) return true;
        }
    }
    return false;
}

float rosie_cu_ground_score_tooltip(const char *instruction, const char *tooltip_text) {
    if (!instruction || !*instruction || !tooltip_text || !*tooltip_text) return 0.0f;
    char ins[512], tip[256];
    to_lower_copy(instruction, ins, sizeof(ins));
    to_lower_copy(tooltip_text, tip, sizeof(tip));
    if (!tip[0]) return 0.0f;
    if (strcmp(ins, tip) == 0) return 1.0f;

    /* Extract content tokens from tooltip (the concise UI label) and measure fraction matched in instruction */
    char ttoks[16][32];
    size_t nt = 0u;
    for (const char *p = tip; *p && nt < 16u; ) {
        while (*p && !isalnum((unsigned char)*p) && *p != '_' && *p != '+' && *p != '-') p++;
        if (!*p) break;
        size_t len = 0u;
        while (p[len] && (isalnum((unsigned char)p[len]) || p[len] == '_' || p[len] == '+' || p[len] == '-')) len++;
        if (len >= 2u && len < sizeof(ttoks[0])) {
            char tmp[32];
            memcpy(tmp, p, len);
            tmp[len] = '\0';
            if (!is_fn_word(tmp)) memcpy(ttoks[nt++], tmp, len + 1u);
        }
        p += len;
    }
    if (nt == 0u) return strstr(ins, tip) ? 0.8f : 0.0f;
    float hits = 0.0f;
    for (size_t i = 0; i < nt; i++) {
        if (contains_word(ins, ttoks[i])) hits += 1.0f;
        else if (strlen(ttoks[i]) >= 4u && strstr(ins, ttoks[i])) hits += 0.7f;
    }
    float score = hits / (float)nt;
    if (score > 1.0f) score = 1.0f;
    return score;
}

static bool has_explicit_quoted_phrase(const char *instruction) {
    if (!instruction) return false;
    for (const char *p = instruction; *p; p++) {
        if (*p == '"' || *p == '\'') {
            char qch = *p;
            const char *end = strchr(p + 1, qch);
            if (end && (size_t)(end - (p + 1)) >= 3u) return true;
            if (end) p = end;
        }
    }
    return false;
}

/* Score one OCR label against instruction (returns score + whether it matched a quoted phrase >=3 chars). */
static float score_ocr_anchor_label(const char *instruction, const char *label, bool *quoted_hit_out) {
    if (quoted_hit_out) *quoted_hit_out = false;
    if (!instruction || !*instruction || !label || !*label) return 0.0f;

    char ins[512], lbl[128];
    to_lower_copy(instruction, ins, sizeof(ins));
    to_lower_copy(label, lbl, sizeof(lbl));
    if (!lbl[0]) return 0.0f;

    float sc = 0.0f;
    for (const char *p = ins; *p; p++) {
        if (*p == '"' || *p == '\'') {
            char qch = *p;
            const char *end = strchr(p + 1, qch);
            if (end && end > p + 1) {
                size_t len = (size_t)(end - (p + 1));
                if (len >= 3u && len < 64u) {
                    char qbuf[64];
                    memcpy(qbuf, p + 1, len);
                    qbuf[len] = '\0';
                    if (strcmp(lbl, qbuf) == 0) {
                        sc += 18.0f;
                        if (quoted_hit_out) *quoted_hit_out = true;
                    } else if (contains_word(lbl, qbuf) || (strlen(lbl) >= 3u && contains_word(qbuf, lbl))) {
                        sc += 13.0f;
                        if (quoted_hit_out) *quoted_hit_out = true;
                    } else if (strstr(lbl, qbuf)) {
                        sc += 9.0f;
                        if (quoted_hit_out) *quoted_hit_out = true;
                    }
                }
                p = end;
            }
        }
    }

    size_t n_toks = 0u, n_hits = 0u;
    for (const char *p = ins; *p && n_toks < 24u; ) {
        while (*p && !isalnum((unsigned char)*p) && *p != '_' && *p != '-' && *p != '+') p++;
        if (!*p) break;
        size_t len = 0u;
        while (p[len] && (isalnum((unsigned char)p[len]) || p[len] == '_' || p[len] == '-' || p[len] == '+')) len++;
        if (len >= 2u && len < 32u) {
            char tok[32];
            memcpy(tok, p, len);
            tok[len] = '\0';
            if (!is_fn_word(tok)) {
                n_toks++;
                if (strcmp(lbl, tok) == 0) { sc += 9.0f; n_hits++; }
                else if (contains_word(lbl, tok)) { sc += 4.0f; n_hits++; }
                else if (len >= 4u && strstr(lbl, tok)) { sc += 2.2f; n_hits++; }
            }
        }
        p += len;
    }
    if (n_toks > 0u && n_hits == n_toks) sc += 3.0f;
    float pen = (float)strlen(lbl) * 0.012f;
    if (pen > 1.0f) pen = 1.0f;
    return (sc > pen) ? (sc - pen) : 0.0f;
}

size_t rosie_cu_ocr_find_anchors(const RosieCuOcrBackend *ocr_be, RosieCuOcr *ocr,
                                 const uint8_t *screen_rgb, int32_t W, int32_t H,
                                 const char *instruction,
                                 RosieCuTextAnchor *anchors_out, size_t max_out) {
    if (!ocr_be || !ocr_be->extract_roi || !ocr || !screen_rgb || W <= 0 || H <= 0 ||
        !instruction || !*instruction || !anchors_out || max_out == 0u) {
        return 0u;
    }
    RosieSceneGraph *sc = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
    if (!sc) return 0u;
    rosie_scene_init(sc, 1u, W, H, "desktop", "ocr_anchors", 0u);

    if (W >= 2560 || H >= 1600) {
        /* 2x2 overlapping native 1:1 OCR scan so 10px 4K/5K menu labels are never blurred by downscale */
        int32_t qw = (W * 55) / 100;
        int32_t qh = (H * 55) / 100;
        if (qw > W) qw = W;
        if (qh > H) qh = H;
        RosieCuRect quads[4] = {
            { 0,      0,      qw, qh },
            { W - qw, 0,      qw, qh },
            { 0,      H - qh, qw, qh },
            { W - qw, H - qh, qw, qh },
        };
        for (int q = 0; q < 4; q++) {
            (void)ocr_be->extract_roi(ocr, screen_rgb, W, H, W * 3, quads[q], sc);
        }
    } else {
        RosieCuRect full = { 0, 0, W, H };
        (void)ocr_be->extract_roi(ocr, screen_rgb, W, H, W * 3, full, sc);
    }

    RosieCuTextAnchor cands[ROSIE_SCENE_MAX_NODES];
    size_t nc = 0u;
    for (uint32_t i = 0; i < sc->n_nodes && nc < ROSIE_SCENE_MAX_NODES; i++) {
        const RosieSceneNode *nd = &sc->nodes[i];
        if (!nd->label[0]) continue;
        bool qhit = false;
        float score = score_ocr_anchor_label(instruction, nd->label, &qhit);
        if (score <= 0.0f) continue;
        RosieCuTextAnchor a;
        memset(&a, 0, sizeof(a));
        a.rect         = nd->rect;
        a.cx           = (float)nd->rect.x + (float)nd->rect.w * 0.5f;
        a.cy           = (float)nd->rect.y + (float)nd->rect.h * 0.5f;
        a.score        = score;
        a.quoted_match = qhit;
        snprintf(a.label, sizeof(a.label), "%s", nd->label);
        cands[nc++] = a;
    }

    for (size_t i = 1u; i < nc; i++) {
        RosieCuTextAnchor cur = cands[i];
        size_t j = i;
        while (j > 0u && cands[j - 1u].score < cur.score) {
            cands[j] = cands[j - 1u];
            j--;
        }
        cands[j] = cur;
    }

    size_t n_out = 0u;
    for (size_t i = 0u; i < nc && n_out < max_out; i++) {
        bool dup = false;
        for (size_t k = 0u; k < n_out; k++) {
            if (hypotf(cands[i].cx - anchors_out[k].cx, cands[i].cy - anchors_out[k].cy) < 160.0f) {
                dup = true;
                break;
            }
        }
        if (!dup) anchors_out[n_out++] = cands[i];
    }
    free(sc);
    return n_out;
}

size_t rosie_cu_ocr_propose_candidates(const RosieCuOcrBackend *ocr_be, RosieCuOcr *ocr,
                                       const uint8_t *screen_rgb, int32_t W, int32_t H,
                                       const char *instruction,
                                       float *xs_out, float *ys_out, size_t max_out) {
    if (!xs_out || !ys_out || max_out == 0u) return 0u;
    size_t cap = (max_out > 8u) ? 8u : max_out;
    RosieCuTextAnchor tmp[8];
    size_t n = rosie_cu_ocr_find_anchors(ocr_be, ocr, screen_rgb, W, H, instruction, tmp, cap);
    for (size_t i = 0u; i < n; i++) {
        xs_out[i] = tmp[i].cx;
        ys_out[i] = tmp[i].cy;
    }
    return n;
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

bool rosie_cu_ground_parse_box(const char *raw_text, bool yx_order, int32_t img_w, int32_t img_h,
                               float *x1_out, float *y1_out, float *x2_out, float *y2_out,
                               bool *absent_out) {
    if (absent_out) *absent_out = false;
    if (!raw_text || !x1_out || !y1_out || !x2_out || !y2_out) return false;

    RosieGroundParsed p;
    if (!rosie_cu_ground_parse_response(raw_text, &p)) return false;
    if (p.kind == ROSIE_GROUND_ABSENT) {
        if (absent_out) *absent_out = true;
        return false;
    }
    if (p.kind == ROSIE_GROUND_BOX2D) {
        if (yx_order) {
            *x1_out = p.x1; *y1_out = p.y1; *x2_out = p.x2; *y2_out = p.y2;
        } else {
            *x1_out = p.y1; *y1_out = p.x1; *x2_out = p.y2; *y2_out = p.x2;
        }
    } else if (p.kind == ROSIE_GROUND_XY) {
        *x1_out = *x2_out = p.x;
        *y1_out = *y2_out = p.y;
    } else {
        return false;
    }

    /* Auto-scale raw pixel outputs (> 1000) back to canonical 0..1000 normalized space */
    if ((*x1_out > 1005.0f || *x2_out > 1005.0f || *y1_out > 1005.0f || *y2_out > 1005.0f) &&
        img_w > 0 && img_h > 0) {
        *x1_out = (*x1_out / (float)img_w) * 1000.0f;
        *x2_out = (*x2_out / (float)img_w) * 1000.0f;
        *y1_out = (*y1_out / (float)img_h) * 1000.0f;
        *y2_out = (*y2_out / (float)img_h) * 1000.0f;
    }
    if (*x1_out > *x2_out) { float t = *x1_out; *x1_out = *x2_out; *x2_out = t; }
    if (*y1_out > *y2_out) { float t = *y1_out; *y1_out = *y2_out; *y2_out = t; }
    return true;
}

static const char *const k_sys_geom_router =
    "You classify a GUI click instruction into ONE of 4 universal geometric tools.\n"
    "Reply ONLY with ONE JSON object:\n"
    "1. {\"kind\":\"direct\"} - DEFAULT for almost all clicks (buttons, icons, links, menus, tabs, inputs, checkboxes, or simply clicking a scrollbar/slider without a specific position).\n"
    "2. {\"kind\":\"range\",\"primary\":\"<full slider, scrollbar, or seekbar>\",\"t\":0.0} - ONLY when the user specifies a concrete fraction, percentage, value, or end along a bar (0.0=left/top/start, 0.25=quarter, 0.5=middle, 0.8=80%, 1.0=right/bottom/end). If no position along the bar is specified, reply {\"kind\":\"direct\"}.\n"
    "3. {\"kind\":\"intersection\",\"primary\":\"<column header label>\",\"secondary\":\"<row header label>\"} - ONLY for a 2D table, spreadsheet, calendar, or timeline cell defined by a column header AND a row header (e.g. cell G27 -> primary:\"column header G\", secondary:\"row header 27\"; optionally add \"anchor\":\"bottom_right\" ONLY if asked for the lower-right corner of that cell).\n"
    "4. {\"kind\":\"container\",\"primary\":\"<owning sub-panel, tab pane, or embedded window>\",\"secondary\":\"<exact target element inside it>\"} - ONLY when the instruction explicitly scopes a generic/repeated icon or button to a SPECIFIC sub-panel or embedded window (e.g. \"collapse all in TODO panel\", \"close terminal\", \"volume of virtual phone\").\n"
    "When in doubt, ALWAYS reply {\"kind\":\"direct\"}.";

static bool extract_json_str_field(const char *src, const char *key, char *out, size_t cap) {
    if (!src || !key || !out || cap == 0u) return false;
    out[0] = '\0';
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(src, pat);
    if (!p) return false;
    const char *colon = strchr(p + strlen(pat), ':');
    if (!colon) return false;
    const char *q = colon + 1;
    while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r') q++;
    if (*q != '"') return false;
    q++;
    size_t n = 0u;
    while (*q && *q != '"' && n + 1u < cap) {
        if (*q == '\\' && q[1]) q++;
        out[n++] = *q++;
    }
    out[n] = '\0';
    return n > 0u;
}

static RosieGeomAnchor parse_geom_anchor_str(const char *s) {
    if (!s || !*s) return ROSIE_ANCHOR_CENTER;
    char lo[32];
    to_lower_copy(s, lo, sizeof(lo));
    if (strstr(lo, "bottom_right") || strstr(lo, "lower_right") || strstr(lo, "bottom-right")) return ROSIE_ANCHOR_BOTTOM_RIGHT;
    if (strstr(lo, "bottom_left")  || strstr(lo, "lower_left")  || strstr(lo, "bottom-left"))  return ROSIE_ANCHOR_BOTTOM_LEFT;
    if (strstr(lo, "top_right")    || strstr(lo, "upper_right") || strstr(lo, "top-right"))    return ROSIE_ANCHOR_TOP_RIGHT;
    if (strstr(lo, "top_left")     || strstr(lo, "upper_left")  || strstr(lo, "top-left"))     return ROSIE_ANCHOR_TOP_LEFT;
    if (strcmp(lo, "left") == 0   || strstr(lo, "left_edge"))   return ROSIE_ANCHOR_LEFT_EDGE;
    if (strcmp(lo, "right") == 0  || strstr(lo, "right_edge"))  return ROSIE_ANCHOR_RIGHT_EDGE;
    if (strcmp(lo, "top") == 0    || strstr(lo, "top_edge"))    return ROSIE_ANCHOR_TOP_EDGE;
    if (strcmp(lo, "bottom") == 0 || strstr(lo, "bottom_edge")) return ROSIE_ANCHOR_BOTTOM_EDGE;
    return ROSIE_ANCHOR_CENTER;
}

bool rosie_cu_ground_parse_geom_plan(const char *raw_json, RosieGeomPlan *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->kind   = ROSIE_GEOM_DIRECT;
    out->anchor = ROSIE_ANCHOR_CENTER;
    if (!raw_json || !*raw_json) return false;

    char anc_s[32] = "";
    if (extract_json_str_field(raw_json, "anchor", anc_s, sizeof(anc_s))) {
        out->anchor = parse_geom_anchor_str(anc_s);
    }

    char kind_s[32] = "";
    if (!extract_json_str_field(raw_json, "kind", kind_s, sizeof(kind_s))) return false;
    char klo[32];
    to_lower_copy(kind_s, klo, sizeof(klo));

    if (strcmp(klo, "range") == 0) {
        if (!extract_json_str_field(raw_json, "primary", out->primary, sizeof(out->primary))) return true;
        float t = 0.5f;
        const char *tp = strstr(raw_json, "\"t\"");
        if (!tp) tp = strstr(raw_json, "\"fraction\"");
        if (tp) {
            const char *col = strchr(tp, ':');
            if (col) (void)parse_c_float(col + 1, NULL, &t);
        }
        if (t > 1.0f && t <= 100.0f) t *= 0.01f;
        if (t < 0.0f) t = 0.0f;
        if (t > 1.0f) t = 1.0f;
        out->kind     = ROSIE_GEOM_RANGE;
        out->fraction = t;
        return true;
    }
    if (strcmp(klo, "intersection") == 0) {
        if (extract_json_str_field(raw_json, "primary", out->primary, sizeof(out->primary)) &&
            extract_json_str_field(raw_json, "secondary", out->secondary, sizeof(out->secondary))) {
            out->kind = ROSIE_GEOM_INTERSECTION;
        }
        return true;
    }
    if (strcmp(klo, "container") == 0) {
        if (extract_json_str_field(raw_json, "primary", out->primary, sizeof(out->primary)) &&
            extract_json_str_field(raw_json, "secondary", out->secondary, sizeof(out->secondary))) {
            out->kind = ROSIE_GEOM_CONTAINER;
        }
        return true;
    }
    return true;
}

bool rosie_cu_ground_compute_range_point(float x1, float y1, float x2, float y2, float t,
                                         float *px_out, float *py_out) {
    if (!px_out || !py_out) return false;
    if (x2 < x1) { float tmp = x1; x1 = x2; x2 = tmp; }
    if (y2 < y1) { float tmp = y1; y1 = y2; y2 = tmp; }
    float bw = x2 - x1;
    float bh = y2 - y1;
    float long_s  = fmaxf(bw, bh);
    float short_s = fmaxf(1.0f, fminf(bw, bh));
    /* Hard geometric invariant: a real slider/scrollbar/seekbar MUST be elongated (AR >= 2.2)! */
    if (long_s < 40.0f || (long_s / short_s) < 2.2f) return false;

    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    float pad = (long_s > 18.0f) ? 3.0f : 0.0f;
    if (bw >= bh) {
        float px = x1 + t * bw;
        if (px < x1 + pad) px = x1 + pad;
        if (px > x2 - pad) px = x2 - pad;
        *px_out = px;
        *py_out = (y1 + y2) * 0.5f;
    } else {
        float py = y1 + t * bh;
        if (py < y1 + pad) py = y1 + pad;
        if (py > y2 - pad) py = y2 - pad;
        *px_out = (x1 + x2) * 0.5f;
        *py_out = py;
    }
    return true;
}

bool rosie_cu_ground_compute_intersection(float xh_x, float xh_y, float yh_x, float yh_y,
                                          int32_t W, int32_t H,
                                          float *px_out, float *py_out) {
    if (!px_out || !py_out || W <= 0 || H <= 0) return false;
    /* Hard L-axis geometric invariant: column header sits ABOVE row header & row header sits LEFT! */
    if (!(xh_y < yh_y && yh_x < xh_x)) return false;
    if (xh_x < 0.0f || xh_x >= (float)W || yh_y < 0.0f || yh_y >= (float)H) return false;
    *px_out = xh_x;
    *py_out = yh_y;
    return true;
}

bool rosie_cu_ground_apply_anchor(float x1, float y1, float x2, float y2,
                                  RosieGeomAnchor anchor,
                                  float *px_out, float *py_out) {
    if (!px_out || !py_out) return false;
    if (x2 < x1) { float t = x1; x1 = x2; x2 = t; }
    if (y2 < y1) { float t = y1; y1 = y2; y2 = t; }
    float bw = x2 - x1;
    float bh = y2 - y1;
    float cx = (x1 + x2) * 0.5f;
    float cy = (y1 + y2) * 0.5f;
    float inset_x = (bw > 8.0f) ? 2.0f : (bw * 0.15f);
    float inset_y = (bh > 8.0f) ? 2.0f : (bh * 0.15f);
    switch (anchor) {
        case ROSIE_ANCHOR_TOP_LEFT:     *px_out = x1 + inset_x; *py_out = y1 + inset_y; break;
        case ROSIE_ANCHOR_TOP_RIGHT:    *px_out = x2 - inset_x; *py_out = y1 + inset_y; break;
        case ROSIE_ANCHOR_BOTTOM_LEFT:  *px_out = x1 + inset_x; *py_out = y2 - inset_y; break;
        case ROSIE_ANCHOR_BOTTOM_RIGHT: *px_out = x2 - inset_x; *py_out = y2 - inset_y; break;
        case ROSIE_ANCHOR_LEFT_EDGE:    *px_out = x1 + inset_x; *py_out = cy;           break;
        case ROSIE_ANCHOR_RIGHT_EDGE:   *px_out = x2 - inset_x; *py_out = cy;           break;
        case ROSIE_ANCHOR_TOP_EDGE:     *px_out = cx;           *py_out = y1 + inset_y; break;
        case ROSIE_ANCHOR_BOTTOM_EDGE:  *px_out = cx;           *py_out = y2 - inset_y; break;
        case ROSIE_ANCHOR_CENTER:
        default:                        *px_out = cx;           *py_out = cy;           break;
    }
    return true;
}

bool rosie_cu_rgb_patch_changed(const uint8_t *before_rgb, const uint8_t *after_rgb,
                                int32_t W, int32_t H, int32_t cx, int32_t cy, int32_t radius,
                                float *diff_ratio_out) {
    if (diff_ratio_out) *diff_ratio_out = 0.0f;
    if (!before_rgb || !after_rgb || W <= 0 || H <= 0 || radius <= 0) return false;
    int32_t x0 = cx - radius; if (x0 < 0) x0 = 0;
    int32_t y0 = cy - radius; if (y0 < 0) y0 = 0;
    int32_t x1 = cx + radius; if (x1 > W) x1 = W;
    int32_t y1 = cy + radius; if (y1 > H) y1 = H;
    if (x1 <= x0 || y1 <= y0) return false;

    size_t total = 0u, changed = 0u;
    for (int32_t y = y0; y < y1; y++) {
        const uint8_t *pb = before_rgb + ((size_t)y * (size_t)W + (size_t)x0) * 3u;
        const uint8_t *pa = after_rgb  + ((size_t)y * (size_t)W + (size_t)x0) * 3u;
        for (int32_t x = x0; x < x1; x++) {
            int dr = (int)pb[0] - (int)pa[0]; if (dr < 0) dr = -dr;
            int dg = (int)pb[1] - (int)pa[1]; if (dg < 0) dg = -dg;
            int db = (int)pb[2] - (int)pa[2]; if (db < 0) db = -db;
            if (dr + dg + db >= 24) changed++;
            total++;
            pb += 3;
            pa += 3;
        }
    }
    float ratio = (total > 0u) ? ((float)changed / (float)total) : 0.0f;
    if (diff_ratio_out) *diff_ratio_out = ratio;
    return ratio >= 0.005f;
}

/* DRY helper: run standard in-distribution Stage-2 `VISION2` ([Global+Cyan ROI, 1:1 Crop])
 * around `(cx, cy)` with square FOV `z_side`. Never uses synthetic collages! */
static bool eval_stage2_vision2(const RosieCuVisionBackend *vision, void *vision_ctx,
                                const uint8_t *screen_rgb, int32_t W, int32_t H,
                                float cx, float cy, int32_t z_side,
                                bool yx_box_order,
                                const char *sys_s2, const char *sys_s3, const char *active_instr,
                                RosieCuRect *zrect_out,
                                float *px_out, float *py_out,
                                float *box_x1_out, float *box_y1_out,
                                float *box_x2_out, float *box_y2_out,
                                bool *absent_out,
                                RosieCuVisionMeta *meta_out, bool *has_meta_out,
                                uint32_t *vision_calls_io) {
    if (absent_out)   *absent_out   = false;
    if (has_meta_out) *has_meta_out = false;
    if (meta_out)     *meta_out     = (RosieCuVisionMeta){ -1.0, -1.0, -1.0, 0u };
    if (box_x1_out)   *box_x1_out   = 0.0f;
    if (box_y1_out)   *box_y1_out   = 0.0f;
    if (box_x2_out)   *box_x2_out   = 0.0f;
    if (box_y2_out)   *box_y2_out   = 0.0f;

    RosieCuRect zrect = rosie_cu_ground_clamp_square(W, H, cx, cy, z_side);
    if (zrect_out) *zrect_out = zrect;
    int32_t zd_side = (zrect.w > 768) ? ((zrect.w > 960) ? 960 : zrect.w) : 768;

    int32_t gw = 640;
    int32_t gh = (int32_t)((int64_t)H * 640 / (W > 0 ? W : 1));
    if (gh < 64) gh = 64;
    if (gh > 640) { gh = 640; gw = (int32_t)((int64_t)W * 640 / (H > 0 ? H : 1)); }

    uint8_t *zc = (uint8_t *)malloc((size_t)zrect.w * (size_t)zrect.h * 3u);
    uint8_t *zd = (uint8_t *)malloc((size_t)zd_side * (size_t)zd_side * 3u);
    bool parsed = false;

    if (zc && zd &&
        rosie_cu_rgb_crop(screen_rgb, W, H, zrect, zc) &&
        rosie_cu_rgb_resize_bilinear(zc, zrect.w, zrect.h, zd, zd_side, zd_side)) {
        (void)rosie_cu_rgb_contrast_lens(zd, zd_side, zd_side);

        char raw2[512] = "";
        bool ok2 = false;
        if (vision->ask_vision_pair) {
            uint8_t *gmap = (uint8_t *)malloc((size_t)gw * (size_t)gh * 3u);
            if (gmap && rosie_cu_rgb_resize_bilinear(screen_rgb, W, H, gmap, gw, gh)) {
                RosieCuRect groi = {
                    (int32_t)((int64_t)zrect.x * gw / W),
                    (int32_t)((int64_t)zrect.y * gh / H),
                    (int32_t)((int64_t)zrect.w * gw / W),
                    (int32_t)((int64_t)zrect.h * gh / H),
                };
                rosie_cu_rgb_draw_roi_frame(gmap, gw, gh, groi, 0u, 240u, 255u, 3);
                char u2[1024];
                snprintf(u2, sizeof(u2), "Locate the UI element to click INSIDE Image 2 for: %s", active_instr);
                ok2 = vision->ask_vision_pair(vision_ctx, gmap, gw, gh, zd, zd_side, zd_side,
                                              sys_s2, u2, 48, raw2, sizeof(raw2));
            }
            free(gmap);
        }
        if (!ok2) {
            char u2s[1024];
            snprintf(u2s, sizeof(u2s), "Locate the UI element to click for: %s", active_instr);
            ok2 = vision->ask_vision(vision_ctx, zd, zd_side, zd_side, sys_s3, u2s, 48, raw2, sizeof(raw2));
        }
        if (vision_calls_io) (*vision_calls_io)++;
        if (ok2) {
            if (meta_out && has_meta_out && vision->get_last_meta &&
                vision->get_last_meta(vision_ctx, meta_out) && meta_out->coord_tokens > 0u) {
                *has_meta_out = true;
            }
            float zx1 = 0, zy1 = 0, zx2 = 0, zy2 = 0;
            bool zabs = false;
            if (rosie_cu_ground_parse_box(raw2, yx_box_order, zd_side, zd_side,
                                          &zx1, &zy1, &zx2, &zy2, &zabs)) {
                float sx1 = (float)zrect.x + zx1 * (float)zrect.w / 1000.0f;
                float sy1 = (float)zrect.y + zy1 * (float)zrect.h / 1000.0f;
                float sx2 = (float)zrect.x + zx2 * (float)zrect.w / 1000.0f;
                float sy2 = (float)zrect.y + zy2 * (float)zrect.h / 1000.0f;
                *px_out = (sx1 + sx2) * 0.5f;
                *py_out = (sy1 + sy2) * 0.5f;
                if (box_x1_out) *box_x1_out = sx1;
                if (box_y1_out) *box_y1_out = sy1;
                if (box_x2_out) *box_x2_out = sx2;
                if (box_y2_out) *box_y2_out = sy2;
                parsed = true;
            }
            if (absent_out) *absent_out = zabs;
        }
    }
    free(zc);
    free(zd);
    return parsed;
}

static RosieGroundResult ground_multiscale_impl(const RosieCuVisionBackend *vision, void *vision_ctx,
                                                const uint8_t *screen_rgb, int32_t W, int32_t H,
                                                const char *instruction,
                                                const RosieCuGroundSpec *spec_opt,
                                                int router_depth) {
    RosieGroundResult res;
    memset(&res, 0, sizeof(res));
    if (!vision || !vision->ask_vision || !screen_rgb || W <= 0 || H <= 0 ||
        !instruction || !*instruction) {
        return res;
    }

    RosieCuGroundSpec spec;
    if (spec_opt) {
        spec = *spec_opt;
    } else {
        memset(&spec, 0, sizeof(spec));
        spec.max_stage1_side     = 2560;
        spec.enable_entropy_gate = true;
        spec.enable_cascade      = true;
        spec.enable_ocr_propose  = true;
        spec.enable_ocr_anchor   = true;
        spec.enable_4k_quadrants = true;
        spec.enable_micro_zoom   = true;
        spec.enable_geom_router  = true;
        spec.enable_foveal_kv    = false;
        spec.enable_beam_search  = false;
        spec.enable_backtrack    = false;
        spec.enable_parallax     = true;
        spec.enable_prior_expand = true;
    }
    int32_t max_s1_side = (spec.max_stage1_side > 0) ? spec.max_stage1_side : 2560;
    const char *coord_fmt = spec.yx_box_order ? "[ymin, xmin, ymax, xmax]" : "[x1, y1, x2, y2]";

    char sys_s1[384], sys_s2[512], sys_s3[320], sys_tourn[512];
    snprintf(sys_s1, sizeof(sys_s1),
        "You are a precise desktop GUI grounding specialist.\n"
        "Locate the exact UI element requested by the user on this screenshot.\n"
        "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates %s:\n"
        "{\"box_2d\": %s}",
        coord_fmt, coord_fmt);
    if (spec.enable_backtrack) {
        snprintf(sys_s2, sizeof(sys_s2),
            "You are Rosie's Context-Preserving 1:1 GUI Microscope.\n"
            "Image 1 is the full desktop with a cyan rectangle marking the zoomed region.\n"
            "Image 2 is the crisp zoomed view of ONLY that cyan rectangle.\n"
            "If the requested UI element IS inside Image 2, locate it and reply ONLY with:\n"
            "{\"box_2d\": %s} (0-1000 normalized coordinates of Image 2).\n"
            "If the requested UI element is CLEARLY NOT inside Image 2 (wrong region of the screen), reply ONLY with:\n"
            "{\"absent\": true}",
            coord_fmt);
    } else {
        snprintf(sys_s2, sizeof(sys_s2),
            "You are Rosie's Context-Preserving 1:1 GUI Microscope.\n"
            "Image 1 is the full desktop with a cyan rectangle marking the zoomed region.\n"
            "Image 2 is the crisp zoomed view of ONLY that cyan rectangle.\n"
            "Locate the exact UI element requested by the user INSIDE Image 2.\n"
            "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates %s of Image 2:\n"
            "{\"box_2d\": %s}",
            coord_fmt, coord_fmt);
    }
    snprintf(sys_s3, sizeof(sys_s3),
        "You are a 1:1 desktop GUI microscope. Locate the requested UI element inside this zoomed crop.\n"
        "Reply ONLY with ONE JSON object in 0-1000 normalized coordinates %s:\n"
        "{\"box_2d\": %s}",
        coord_fmt, coord_fmt);
    snprintf(sys_tourn, sizeof(sys_tourn),
        "You see a 2x2 composite sheet of 1:1 zoomed candidate panels (A, B, C, D) from a desktop screenshot.\n"
        "Compare all panels side-by-side, find the ONE panel that truly contains the requested UI element, "
        "and reply ONLY with its exact 0-1000 bounding box in THIS composite image:\n"
        "{\"box_2d\": %s}",
        coord_fmt);

    /* Ultrawide optical folding (`W/H > 2.1`) for distortion-free Stage-1 scouting */
    uint8_t *folded_rgb = NULL;
    RosieFoldGeom fgeom;
    memset(&fgeom, 0, sizeof(fgeom));
    fgeom.orig_w = W;
    fgeom.orig_h = H;
    fgeom.out_w  = W;
    fgeom.out_h  = H;
    const uint8_t *scout_src = screen_rgb;
    int32_t scout_w = W, scout_h = H;
    if ((float)W > (float)H * 2.1f &&
        rosie_cu_rgb_fold_ultrawide(screen_rgb, W, H, &folded_rgb, &fgeom) && folded_rgb) {
        scout_src = folded_rgb;
        scout_w   = fgeom.out_w;
        scout_h   = fgeom.out_h;
    }

    int32_t scout_max = (scout_w > scout_h) ? scout_w : scout_h;
    float s1_scale = (scout_max > max_s1_side) ? ((float)max_s1_side / (float)scout_max) : 1.0f;
    int32_t sw = (int32_t)((float)scout_w * s1_scale + 0.5f);
    int32_t sh = (int32_t)((float)scout_h * s1_scale + 0.5f);
    if (sw < 64) sw = 64;
    if (sh < 64) sh = 64;

    uint8_t *s1_base = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3u);
    if (!s1_base || !rosie_cu_rgb_resize_bilinear(scout_src, scout_w, scout_h, s1_base, sw, sh)) {
        free(s1_base);
        free(folded_rgb);
        return res;
    }
    free(folded_rgb);

    int32_t max_wh = (W > H) ? W : H;
    int32_t min_wh = (W < H) ? W : H;
    char usr1[512];
    snprintf(usr1, sizeof(usr1), "Locate the UI element to click for: %s", instruction);

    /* ============================================================================
     * Milestone 24+25 (Tier 1B): Universal Composable 4-Primitive Geometric Router!
     * Model-driven (ZERO hardcoded regexes/apps). Supports depth-1 composition
     * (`CONTAINER` -> `RANGE` / `INTERSECTION` / `DIRECT`), micro-track endpoint snap
     * on short sliders (<=220px), and exact sub-box corner/edge anchor resolution!
     * ============================================================================ */
    RosieGeomAnchor direct_anchor = ROSIE_ANCHOR_CENTER;
    if (router_depth <= 1 && spec.enable_geom_router && !spec.raw_single_pass &&
        !fgeom.folded && vision->route_geometry) {
        char plan_raw[512] = "";
        if (vision->route_geometry(vision_ctx, k_sys_geom_router, instruction, plan_raw, sizeof(plan_raw))) {
            RosieGeomPlan plan;
            if (rosie_cu_ground_parse_geom_plan(plan_raw, &plan)) {
                if (plan.kind == ROSIE_GEOM_DIRECT) {
                    direct_anchor = plan.anchor;
                } else if (plan.kind == ROSIE_GEOM_RANGE) {
                    /* Locate full track bounding box [tx1,ty1,tx2,ty2] -> optional micro-snap -> compute exact fraction! */
                    char r_usr[512], r_raw[512] = "";
                    snprintf(r_usr, sizeof(r_usr),
                             "Locate the FULL bounding box of the entire bar/track: %s", plan.primary);
                    if (vision->ask_vision(vision_ctx, s1_base, sw, sh, sys_s1, r_usr, 48, r_raw, sizeof(r_raw))) {
                        res.vision_calls++;
                        float rx1 = 0, ry1 = 0, rx2 = 0, ry2 = 0;
                        bool rabs = false;
                        if (rosie_cu_ground_parse_box(r_raw, spec.yx_box_order, sw, sh,
                                                      &rx1, &ry1, &rx2, &ry2, &rabs) && !rabs) {
                            float tx1 = rx1 * (float)W / 1000.0f;
                            float ty1 = ry1 * (float)H / 1000.0f;
                            float tx2 = rx2 * (float)W / 1000.0f;
                            float ty2 = ry2 * (float)H / 1000.0f;
                            float tcx = (tx1 + tx2) * 0.5f, tcy = (ty1 + ty2) * 0.5f;
                            int32_t r_side = (int32_t)(fmaxf(tx2 - tx1, ty2 - ty1) * 2.2f);
                            if (r_side < 440) r_side = 440;
                            if (r_side > 960) r_side = 960;
                            if (r_side > min_wh) r_side = min_wh;
                            RosieCuRect rzrect;
                            float rpx = tcx, rpy = tcy;
                            float bx1 = tx1, by1 = ty1, bx2 = tx2, by2 = ty2;
                            bool r2abs = false, has_rm = false;
                            RosieCuVisionMeta rm = { -1.0, -1.0, -1.0, 0u };
                            if (eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H, tcx, tcy, r_side,
                                                    spec.yx_box_order, sys_s2, sys_s3, r_usr,
                                                    &rzrect, &rpx, &rpy, &bx1, &by1, &bx2, &by2,
                                                    &r2abs, &rm, &has_rm, &res.vision_calls) && !r2abs) {
                                tx1 = bx1; ty1 = by1; tx2 = bx2; ty2 = by2;
                                /* Micro-track endpoint snap on short sliders (<=220px) for sub-pixel [tx1..tx2]! */
                                float tlong = fmaxf(fabsf(tx2 - tx1), fabsf(ty2 - ty1));
                                if (spec.enable_micro_zoom && tlong >= 40.0f && tlong <= 220.0f &&
                                    min_wh >= 240 && vision->ask_vision_pair) {
                                    int32_t ms = (int32_t)(tlong * 1.85f);
                                    if (ms < 220) ms = 220;
                                    if (ms > 340) ms = 340;
                                    if (ms > min_wh) ms = min_wh;
                                    RosieCuRect mrz;
                                    float mpx = rpx, mpy = rpy;
                                    float mx1 = tx1, my1 = ty1, mx2 = tx2, my2 = ty2;
                                    bool mabs = false, has_mm = false;
                                    RosieCuVisionMeta mm = { -1.0, -1.0, -1.0, 0u };
                                    if (eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H,
                                                            (tx1 + tx2) * 0.5f, (ty1 + ty2) * 0.5f, ms,
                                                            spec.yx_box_order, sys_s2, sys_s3, r_usr,
                                                            &mrz, &mpx, &mpy, &mx1, &my1, &mx2, &my2,
                                                            &mabs, &mm, &has_mm, &res.vision_calls) && !mabs) {
                                        float mw = fabsf(mx2 - mx1), mh = fabsf(my2 - my1);
                                        float mlong = fmaxf(mw, mh), mshort = fmaxf(1.0f, fminf(mw, mh));
                                        if (mlong >= 40.0f && (mlong / mshort) >= 2.2f) {
                                            tx1 = mx1; ty1 = my1; tx2 = mx2; ty2 = my2;
                                        }
                                    }
                                }
                            }
                            float gx = 0.0f, gy = 0.0f;
                            if (rosie_cu_ground_compute_range_point(tx1, ty1, tx2, ty2, plan.fraction, &gx, &gy)) {
                                res.ok     = true;
                                res.px     = gx;
                                res.py     = gy;
                                res.box_x1 = tx1; res.box_y1 = ty1;
                                res.box_x2 = tx2; res.box_y2 = ty2;
                                res.mode   = ROSIE_GROUND_MODE_GEOM_RANGE;
                                free(s1_base);
                                return res;
                            }
                        }
                    }
                } else if (plan.kind == ROSIE_GEOM_INTERSECTION) {
                    /* Locate X-axis column header & Y-axis row header independently -> exact cell box + anchor! */
                    char x_q[256], y_q[256], plo[160], slo[160];
                    to_lower_copy(plan.primary, plo, sizeof(plo));
                    to_lower_copy(plan.secondary, slo, sizeof(slo));
                    if (strstr(plo, "column") || strstr(plo, "header")) {
                        snprintf(x_q, sizeof(x_q), "%s", plan.primary);
                    } else {
                        snprintf(x_q, sizeof(x_q), "column header %s", plan.primary);
                    }
                    if (strstr(slo, "row") || strstr(slo, "header")) {
                        snprintf(y_q, sizeof(y_q), "%s", plan.secondary);
                    } else {
                        snprintf(y_q, sizeof(y_q), "row header %s", plan.secondary);
                    }
                    RosieCuGroundSpec sub = spec;
                    sub.enable_geom_router  = false;
                    sub.enable_cascade      = false;
                    sub.enable_ocr_anchor   = false;
                    sub.enable_4k_quadrants = false;
                    sub.enable_prior_expand = false;
                    sub.enable_beam_search  = false;
                    RosieGroundResult rx = ground_multiscale_impl(vision, vision_ctx, screen_rgb, W, H,
                                                                  x_q, &sub, 2);
                    RosieGroundResult ry = ground_multiscale_impl(vision, vision_ctx, screen_rgb, W, H,
                                                                  y_q, &sub, 2);
                    res.vision_calls += rx.vision_calls + ry.vision_calls;
                    float ix = 0.0f, iy = 0.0f;
                    if (rx.ok && ry.ok && !rx.target_absent && !ry.target_absent &&
                        rosie_cu_ground_compute_intersection(rx.px, rx.py, ry.px, ry.py, W, H, &ix, &iy)) {
                        float cell_x1 = (rx.box_x2 > rx.box_x1 + 4.0f) ? rx.box_x1 : (ix - 12.0f);
                        float cell_x2 = (rx.box_x2 > rx.box_x1 + 4.0f) ? rx.box_x2 : (ix + 12.0f);
                        float cell_y1 = (ry.box_y2 > ry.box_y1 + 4.0f) ? ry.box_y1 : (iy - 8.0f);
                        float cell_y2 = (ry.box_y2 > ry.box_y1 + 4.0f) ? ry.box_y2 : (iy + 8.0f);
                        if (plan.anchor != ROSIE_ANCHOR_CENTER) {
                            (void)rosie_cu_ground_apply_anchor(cell_x1, cell_y1, cell_x2, cell_y2,
                                                               plan.anchor, &ix, &iy);
                        }
                        res.ok     = true;
                        res.px     = ix;
                        res.py     = iy;
                        res.box_x1 = cell_x1; res.box_y1 = cell_y1;
                        res.box_x2 = cell_x2; res.box_y2 = cell_y2;
                        res.mode   = ROSIE_GROUND_MODE_GEOM_INTERSECT;
                        free(s1_base);
                        return res;
                    }
                } else if (plan.kind == ROSIE_GEOM_CONTAINER && router_depth == 0) {
                    /* 2-Hop Composable Hierarchical Grounding: Hop 1 = owning panel, Hop 2 = RANGE/INTERSECT/DIRECT! */
                    char c_usr[512], c_raw[512] = "";
                    snprintf(c_usr, sizeof(c_usr),
                             "Locate the FULL bounding box of the panel, pane, or window: %s", plan.primary);
                    if (vision->ask_vision(vision_ctx, s1_base, sw, sh, sys_s1, c_usr, 48, c_raw, sizeof(c_raw))) {
                        res.vision_calls++;
                        float cx1 = 0, cy1 = 0, cx2 = 0, cy2 = 0;
                        bool cabs = false;
                        if (rosie_cu_ground_parse_box(c_raw, spec.yx_box_order, sw, sh,
                                                      &cx1, &cy1, &cx2, &cy2, &cabs) && !cabs) {
                            float px1 = cx1 * (float)W / 1000.0f;
                            float py1 = cy1 * (float)H / 1000.0f;
                            float px2 = cx2 * (float)W / 1000.0f;
                            float py2 = cy2 * (float)H / 1000.0f;
                            float cw = px2 - px1, ch = py2 - py1;
                            /* Hard container invariant: real panel (>=120x100) and narrower than full screen */
                            if (cw >= 120.0f && ch >= 100.0f && (cw < (float)W * 0.92f || ch < (float)H * 0.92f)) {
                                float pad_x = cw * 0.12f, pad_y = ch * 0.12f;
                                int32_t rx0 = (int32_t)floorf(px1 - pad_x);
                                int32_t ry0 = (int32_t)floorf(py1 - pad_y);
                                int32_t rx1i = (int32_t)ceilf(px2 + pad_x);
                                int32_t ry1i = (int32_t)ceilf(py2 + pad_y);
                                if (rx0 < 0) rx0 = 0;
                                if (ry0 < 0) ry0 = 0;
                                if (rx1i > W) rx1i = W;
                                if (ry1i > H) ry1i = H;
                                RosieCuRect crect = { rx0, ry0, rx1i - rx0, ry1i - ry0 };
                                if (crect.w >= 120 && crect.h >= 100) {
                                    uint8_t *sub_rgb = (uint8_t *)malloc((size_t)crect.w * (size_t)crect.h * 3u);
                                    if (sub_rgb && rosie_cu_rgb_crop(screen_rgb, W, H, crect, sub_rgb)) {
                                        RosieCuGroundSpec sub = spec;
                                        sub.enable_4k_quadrants = false;
                                        RosieGroundResult cr = ground_multiscale_impl(
                                            vision, vision_ctx, sub_rgb, crect.w, crect.h,
                                            plan.secondary, &sub, 1
                                        );
                                        res.vision_calls += cr.vision_calls;
                                        free(sub_rgb);
                                        if (cr.ok && !cr.target_absent && !cr.low_confidence) {
                                            res.ok     = true;
                                            res.px     = (float)crect.x + cr.px;
                                            res.py     = (float)crect.y + cr.py;
                                            res.box_x1 = (float)crect.x + cr.box_x1;
                                            res.box_y1 = (float)crect.y + cr.box_y1;
                                            res.box_x2 = (float)crect.x + cr.box_x2;
                                            res.box_y2 = (float)crect.y + cr.box_y2;
                                            res.mode   = ROSIE_GROUND_MODE_GEOM_CONTAINER;
                                            free(s1_base);
                                            return res;
                                        }
                                    } else {
                                        free(sub_rgb);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    bool has_exclude = false;
    RosieCuRect excl_rect = { 0, 0, 0, 0 };
    float saved_p0x = 0.0f, saved_p0y = 0.0f;
    bool  has_saved_p0 = false;

    int max_attempts = spec.enable_backtrack ? 2 : 1;
    for (int attempt = 0; attempt < max_attempts; attempt++) {
        uint8_t *s1_buf = s1_base;
        uint8_t *s1_masked = NULL;
        if (attempt > 0 && has_exclude && !fgeom.folded) {
            s1_masked = (uint8_t *)malloc((size_t)sw * (size_t)sh * 3u);
            if (s1_masked) {
                memcpy(s1_masked, s1_base, (size_t)sw * (size_t)sh * 3u);
                RosieCuRect sm = {
                    (int32_t)((int64_t)excl_rect.x * sw / W),
                    (int32_t)((int64_t)excl_rect.y * sh / H),
                    (int32_t)((int64_t)excl_rect.w * sw / W),
                    (int32_t)((int64_t)excl_rect.h * sh / H),
                };
                rosie_cu_rgb_dim_rect(s1_masked, sw, sh, sm);
                s1_buf = s1_masked;
            }
        }

        char raw1[512] = "";
        char u_try[640];
        if (attempt == 0) {
            snprintf(u_try, sizeof(u_try), "%s", usr1);
        } else {
            snprintf(u_try, sizeof(u_try),
                     "The darkened red-hatched region was already checked and did NOT contain the target. "
                     "Search the REST of the screen and locate the UI element to click for: %s",
                     instruction);
        }
        bool ok1 = vision->ask_vision(vision_ctx, s1_buf, sw, sh, sys_s1, u_try, 48, raw1, sizeof(raw1));
        res.vision_calls++;
        free(s1_masked);

        float bx1 = 0, by1 = 0, bx2 = 0, by2 = 0;
        bool s1_abs = false;
        if (!ok1 || !rosie_cu_ground_parse_box(raw1, spec.yx_box_order, sw, sh,
                                               &bx1, &by1, &bx2, &by2, &s1_abs)) {
            if (has_saved_p0) {
                res.ok   = true;
                res.px   = saved_p0x;
                res.py   = saved_p0y;
                res.mode = ROSIE_GROUND_MODE_S1_DIRECT;
            } else if (s1_abs) {
                res.target_absent = true;
                res.mode = ROSIE_GROUND_MODE_ABSENT_REFUSED;
            }
            free(s1_base);
            return res;
        }

        float p0x = 0.0f, p0y = 0.0f;
        float bw = 0.0f, bh = 0.0f;
        if (fgeom.folded) {
            rosie_cu_fold_unmap_norm(&fgeom, (bx1 + bx2) * 0.5f, (by1 + by2) * 0.5f, &p0x, &p0y);
            bw = fabsf(bx2 - bx1) * (float)fgeom.half_w / 1000.0f;
            bh = fabsf(by2 - by1) * (float)H / 500.0f;
        } else {
            p0x = ((bx1 + bx2) * 0.5f) * (float)W / 1000.0f;
            p0y = ((by1 + by2) * 0.5f) * (float)H / 1000.0f;
            bw  = fabsf(bx2 - bx1) * (float)W / 1000.0f;
            bh  = fabsf(by2 - by1) * (float)H / 1000.0f;
        }
        if (attempt == 0) {
            saved_p0x = p0x; saved_p0y = p0y; has_saved_p0 = true;
        }

        /* Stage 1 white-box entropy & margin check (zero extra forward passes!) */
        RosieCuVisionMeta s1_meta = { -1.0, -1.0, -1.0, 0u };
        bool has_s1_meta = (vision->get_last_meta && vision->get_last_meta(vision_ctx, &s1_meta) &&
                            s1_meta.coord_tokens > 0u);
        bool high_s1_entropy = has_s1_meta &&
            (s1_meta.coord_max_entropy > 0.75 || s1_meta.coord_min_margin < 0.30);
        bool very_conf_s1 = spec.enable_entropy_gate && has_s1_meta &&
            (s1_meta.coord_max_entropy < 0.18 && s1_meta.coord_min_margin > 0.80);

        /* Tier 1A: Smart Nyquist passthrough on compact screens (<= 1480px):
         * Skip Stage-2 ONLY when Stage-1's predicted box is comfortable (>=36px) AND confident!
         * Tiny targets (<36px: drag endpoints, steppers, single letters) or uncertain hits still zoom! */
        bool compact_comfortable = (max_wh <= 1480) &&
            (!spec.enable_micro_zoom || (fminf(bw, bh) >= 36.0f && !high_s1_entropy));
        if (spec.raw_single_pass || compact_comfortable) {
            res.ok   = true;
            res.px   = p0x;
            res.py   = p0y;
            res.mode = ROSIE_GROUND_MODE_S1_DIRECT;
            free(s1_base);
            return res;
        }

        char active_instr[768];
        snprintf(active_instr, sizeof(active_instr), "%s", instruction);
        /* Legacy opt-in 2x2 beam-search path (when cascade is OFF): keep pre-beam visual hint support */
        if (spec.enable_beam_search && !spec.enable_cascade && spec.enable_prior_expand &&
            high_s1_entropy && vision->expand_visual_prior) {
            char hint[256] = "";
            if (vision->expand_visual_prior(vision_ctx, instruction, hint, sizeof(hint)) && hint[0]) {
                snprintf(active_instr, sizeof(active_instr), "%s (Visual hint: %s)", instruction, hint);
            }
        }

        /* Stage 2 Proportional-FOV size: 24% of max side (520px on 1080p, ~920px on 4K) */
        int32_t prop_side = (int32_t)((float)max_wh * 0.24f + 0.5f);
        int32_t z_side = prop_side;
        if (z_side < 520) z_side = 520;
        if (z_side > 960) z_side = 960;
        int32_t need_side = (int32_t)(fmaxf(bw, bh) * 2.4f);
        if (need_side > z_side) z_side = need_side;
        if (z_side > min_wh) z_side = min_wh;

        /* Stage 1 white-box KV Multi-Peak Proposal Extraction (zero 2nd image encode, non-destructive!).
         * Extracted while Stage-1 KV is still live whenever Stage-1 is uncertain and either the
         * Post-Stage-2 Confidence Cascade OR legacy 2x2 beam tournament is enabled. */
        float kv_alt_x[3] = { 0, 0, 0 };
        float kv_alt_y[3] = { 0, 0, 0 };
        size_t n_kv_alts = 0u;
        bool want_props = (spec.enable_cascade || spec.enable_beam_search) && attempt == 0 && !fgeom.folded &&
                          vision->ask_vision_proposals &&
                          (!spec.enable_entropy_gate || high_s1_entropy);
        if (want_props) {
            char prop_raws[8][256];
            memset(prop_raws, 0, sizeof(prop_raws));
            size_t n_props = vision->ask_vision_proposals(vision_ctx, 8u, 36, prop_raws);
            const float nms_r = fmaxf(220.0f, (float)z_side * 0.45f);
            for (size_t pi = 0; pi < n_props && n_kv_alts < 3u; pi++) {
                float px1 = 0, py1 = 0, px2 = 0, py2 = 0;
                bool p_abs = false;
                if (!rosie_cu_ground_parse_box(prop_raws[pi], spec.yx_box_order, sw, sh,
                                               &px1, &py1, &px2, &py2, &p_abs)) {
                    continue;
                }
                float cx = ((px1 + px2) * 0.5f) * (float)W / 1000.0f;
                float cy = ((py1 + py2) * 0.5f) * (float)H / 1000.0f;
                if (hypotf(cx - p0x, cy - p0y) < nms_r) continue;
                bool dup = false;
                for (size_t k = 0; k < n_kv_alts; k++) {
                    if (hypotf(cx - kv_alt_x[k], cy - kv_alt_y[k]) < nms_r) { dup = true; break; }
                }
                if (!dup) {
                    kv_alt_x[n_kv_alts] = cx;
                    kv_alt_y[n_kv_alts] = cy;
                    n_kv_alts++;
                }
            }
        }

        /* Optional experimental 2x2 Composite Tournament (default OFF; opt-in via config.toml) */
        bool beam_overturned = false;
        bool beam_ran = false;
        float beam_px = p0x, beam_py = p0y;
        if (spec.enable_beam_search && n_kv_alts >= 1u) {
            float cand_x[4] = { p0x, 0, 0, 0 };
            float cand_y[4] = { p0y, 0, 0, 0 };
            size_t n_cands = 1u;
            for (size_t k = 0; k < n_kv_alts && n_cands < 4u; k++) {
                cand_x[n_cands] = kv_alt_x[k];
                cand_y[n_cands] = kv_alt_y[k];
                n_cands++;
            }
            int32_t t_side = (int32_t)((float)z_side * 0.78f);
            if (t_side < 420) t_side = 420;
            if (t_side > 640) t_side = 640;
            if (t_side > min_wh) t_side = min_wh;

            RosieCuRect trects[4];
            for (size_t k = 0; k < n_cands; k++) {
                trects[k] = rosie_cu_ground_clamp_square(W, H, cand_x[k], cand_y[k], t_side);
            }
            uint8_t *sheet = NULL;
            RosieStitch2x2Geom sgeom;
            if (rosie_cu_rgb_stitch_2x2(screen_rgb, W, H, trects, n_cands, 448, 6, &sheet, &sgeom) && sheet) {
                char ut[1024], rt[512] = "";
                snprintf(ut, sizeof(ut),
                         "Compare panels A..%c and locate the exact UI element for: %s",
                         (char)('A' + (int)(n_cands - 1u)), active_instr);
                bool okt = vision->ask_vision(vision_ctx, sheet, sgeom.out_w, sgeom.out_h,
                                              sys_tourn, ut, 48, rt, sizeof(rt));
                res.vision_calls++;
                free(sheet);
                if (okt) {
                    float tx1 = 0, ty1 = 0, tx2 = 0, ty2 = 0;
                    bool t_abs = false;
                    size_t win_q = 0u;
                    if (rosie_cu_ground_parse_box(rt, spec.yx_box_order, sgeom.out_w, sgeom.out_h,
                                                  &tx1, &ty1, &tx2, &ty2, &t_abs) &&
                        rosie_cu_stitch_2x2_unmap(&sgeom, (tx1 + tx2) * 0.5f, (ty1 + ty2) * 0.5f,
                                                  &win_q, &beam_px, &beam_py)) {
                        beam_ran = true;
                        if (win_q > 0u && hypotf(beam_px - p0x, beam_py - p0y) >= (float)z_side * 0.45f) {
                            p0x = beam_px;
                            p0y = beam_py;
                            beam_overturned = true;
                        }
                    }
                }
            }
        }

        RosieCuRect zrect = rosie_cu_ground_clamp_square(W, H, p0x, p0y, z_side);
        int32_t zd_side = (zrect.w > 768) ? ((zrect.w > 960) ? 960 : zrect.w) : 768;

        float p1x = p0x, p1y = p0y;
        float s2_bx1 = 0.0f, s2_by1 = 0.0f, s2_bx2 = 0.0f, s2_by2 = 0.0f;
        float s2_bw = bw, s2_bh = bh;
        bool has_p1 = false;
        bool z_absent = false;
        bool used_foveal_kv = false;
        RosieCuVisionMeta s2_meta = { -1.0, -1.0, -1.0, 0u };
        bool has_s2_meta = false;

        /* Stage 2A: Optional persistent global KV + foveal crop continuation (opt-in via config.toml) */
        if (spec.enable_foveal_kv && !beam_ran && !fgeom.folded && vision->ask_vision_continue) {
            uint8_t *zc = (uint8_t *)malloc((size_t)zrect.w * (size_t)zrect.h * 3u);
            uint8_t *zd = (uint8_t *)malloc((size_t)zd_side * (size_t)zd_side * 3u);
            if (zc && zd &&
                rosie_cu_rgb_crop(screen_rgb, W, H, zrect, zc) &&
                rosie_cu_rgb_resize_bilinear(zc, zrect.w, zrect.h, zd, zd_side, zd_side)) {
                (void)rosie_cu_rgb_contrast_lens(zd, zd_side, zd_side);
                int rx1 = (int)((int64_t)zrect.x * 1000 / W);
                int ry1 = (int)((int64_t)zrect.y * 1000 / H);
                int rx2 = (int)((int64_t)(zrect.x + zrect.w) * 1000 / W);
                int ry2 = (int)((int64_t)(zrect.y + zrect.h) * 1000 / H);
                char u_cont[1280], raw2[512] = "";
                if (spec.enable_backtrack) {
                    snprintf(u_cont, sizeof(u_cont),
                             "Here is a crisp 1:1 zoomed view of region [%d, %d, %d, %d] from the screenshot above.\n"
                             "Locate the exact UI element INSIDE this zoomed crop for: %s\n"
                             "Reply ONLY with {\"box_2d\": %s} in 0-1000 coordinates of THIS zoomed crop, "
                             "or {\"absent\": true} if it is clearly NOT inside this zoomed crop.",
                             rx1, ry1, rx2, ry2, active_instr, coord_fmt);
                } else {
                    snprintf(u_cont, sizeof(u_cont),
                             "Here is a crisp 1:1 zoomed view of region [%d, %d, %d, %d] from the screenshot above.\n"
                             "Locate the exact UI element INSIDE this zoomed crop for: %s\n"
                             "Reply ONLY with {\"box_2d\": %s} in 0-1000 coordinates of THIS zoomed crop.",
                             rx1, ry1, rx2, ry2, active_instr, coord_fmt);
                }
                bool okc = vision->ask_vision_continue(vision_ctx, zd, zd_side, zd_side, u_cont, 48, raw2, sizeof(raw2));
                if (okc && strcmp(raw2, raw1) != 0) {
                    res.vision_calls++;
                    used_foveal_kv = true;
                    has_s2_meta = (vision->get_last_meta && vision->get_last_meta(vision_ctx, &s2_meta) &&
                                   s2_meta.coord_tokens > 0u);
                    float zx1 = 0, zy1 = 0, zx2 = 0, zy2 = 0;
                    if (rosie_cu_ground_parse_box(raw2, spec.yx_box_order, zd_side, zd_side,
                                                  &zx1, &zy1, &zx2, &zy2, &z_absent)) {
                        s2_bx1 = (float)zrect.x + zx1 * (float)zrect.w / 1000.0f;
                        s2_by1 = (float)zrect.y + zy1 * (float)zrect.h / 1000.0f;
                        s2_bx2 = (float)zrect.x + zx2 * (float)zrect.w / 1000.0f;
                        s2_by2 = (float)zrect.y + zy2 * (float)zrect.h / 1000.0f;
                        p1x    = (s2_bx1 + s2_bx2) * 0.5f;
                        p1y    = (s2_by1 + s2_by2) * 0.5f;
                        s2_bw  = fabsf(s2_bx2 - s2_bx1);
                        s2_bh  = fabsf(s2_by2 - s2_by1);
                        has_p1 = true;
                    }
                }
            }
            free(zc); free(zd);
        }

        /* Stage 2B: Default Rock-Solid In-Distribution Native VISION2 ([Global + Cyan ROI, 1:1 Crop]) */
        if (!used_foveal_kv) {
            has_p1 = eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H, p0x, p0y, z_side,
                                         spec.yx_box_order, sys_s2, sys_s3, active_instr,
                                         &zrect, &p1x, &p1y, &s2_bx1, &s2_by1, &s2_bx2, &s2_by2,
                                         &z_absent, &s2_meta, &has_s2_meta,
                                         &res.vision_calls);
            if (has_p1) {
                s2_bw = fabsf(s2_bx2 - s2_bx1);
                s2_bh = fabsf(s2_by2 - s2_by1);
            }
        }

        /* ============================================================================
         * Milestone 25: Universal OCR Contradiction Cross-Check & Landmark-Anchored VISION2!
         * Zero-VRAM multi-sensor cross-check: when the user quotes a literal label or on
         * downscaled 4K/5K frames, if native OCR finds an unambiguous matching landmark >240px
         * away AND P0's Stage-2 crop contains ZERO matching OCR anchor, run native VISION2
         * around the OCR landmark (so the VLM clicks checkboxes/icons NEXT to labels, never
         * blindly clicking decoys!). Also flags word-locked micro-zoom for sub-word targets!
         * ============================================================================ */
        int cascade_win_src = 0; /* 0=none, 1=KV, 2=OCR cascade, 3=4K quad, 4=prior cue, 5=OCR anchor */
        bool s2_uncertain = (!has_p1 || z_absent ||
                             (has_s2_meta && (s2_meta.coord_max_entropy > 0.72 || s2_meta.coord_min_margin < 0.35)));
        bool word_locked_micro = false;
        if (spec.enable_ocr_anchor && vision->find_text_anchors && attempt == 0 && !fgeom.folded &&
            (has_explicit_quoted_phrase(instruction) || s1_scale < 0.99f || s2_uncertain)) {
            RosieCuTextAnchor anchors[4];
            size_t na = vision->find_text_anchors(vision_ctx, screen_rgb, W, H, instruction, anchors, 4u);
            if (na > 0u) {
                bool p1_has_anchor = false;
                float crop_r = (float)z_side * 0.55f;
                for (size_t ai = 0u; ai < na; ai++) {
                    if (has_p1 && hypotf(anchors[ai].cx - p1x, anchors[ai].cy - p1y) <= crop_r) {
                        p1_has_anchor = true;
                        if (anchors[ai].quoted_match &&
                            hypotf(anchors[ai].cx - p1x, anchors[ai].cy - p1y) <= 120.0f &&
                            anchors[ai].rect.w >= 20 && anchors[ai].rect.h <= 36) {
                            word_locked_micro = true;
                        }
                    }
                }
                bool strong_a0 = (anchors[0].quoted_match && anchors[0].score >= 12.0f) ||
                                 (s1_scale < 0.99f && anchors[0].score >= 8.5f);
                if (!p1_has_anchor && strong_a0 &&
                    (!has_p1 || hypotf(anchors[0].cx - p1x, anchors[0].cy - p1y) > 240.0f)) {
                    RosieCuRect arect;
                    float ax = 0.0f, ay = 0.0f;
                    float abx1 = 0, aby1 = 0, abx2 = 0, aby2 = 0;
                    bool a_abs = false, has_ameta = false;
                    RosieCuVisionMeta ameta = { -1.0, -1.0, -1.0, 0u };
                    bool a_ok = eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H,
                                                    anchors[0].cx, anchors[0].cy, z_side,
                                                    spec.yx_box_order, sys_s2, sys_s3, active_instr,
                                                    &arect, &ax, &ay, &abx1, &aby1, &abx2, &aby2,
                                                    &a_abs, &ameta, &has_ameta, &res.vision_calls);
                    if (a_ok && !a_abs) {
                        bool accept_anchor = false;
                        if (!has_p1 || z_absent || s2_uncertain) {
                            accept_anchor = true;
                        } else if (anchors[0].quoted_match &&
                                   (!has_ameta || (ameta.coord_max_entropy < 0.55 && ameta.coord_min_margin > 0.45))) {
                            accept_anchor = true;
                        } else if (has_ameta && has_s2_meta &&
                                   ameta.coord_max_entropy + 0.12 < s2_meta.coord_max_entropy &&
                                   ameta.coord_min_margin > s2_meta.coord_min_margin + 0.10) {
                            accept_anchor = true;
                        }
                        if (accept_anchor) {
                            p0x = anchors[0].cx; p0y = anchors[0].cy;
                            p1x = ax; p1y = ay;
                            s2_bx1 = abx1; s2_by1 = aby1; s2_bx2 = abx2; s2_by2 = aby2;
                            s2_bw = fabsf(abx2 - abx1);
                            s2_bh = fabsf(aby2 - aby1);
                            zrect = arect;
                            has_p1 = true;
                            z_absent = false;
                            s2_meta = ameta;
                            has_s2_meta = has_ameta;
                            s2_uncertain = (has_s2_meta && (s2_meta.coord_max_entropy > 0.72 || s2_meta.coord_min_margin < 0.35));
                            cascade_win_src = 5;
                            if (anchors[0].quoted_match && anchors[0].rect.w >= 20 && anchors[0].rect.h <= 36) {
                                word_locked_micro = true;
                            }
                        }
                    }
                }
            }
        }

        /* ============================================================================
         * Milestone 23: Zero-Regression Post-Stage-2 Confidence Cascade!
         * ONLY fires when Stage-2 on P0 is genuinely uncertain/absent -> mathematically
         * ~0% regression on confident passing hits! Uses ONLY native in-distribution
         * VISION2 (zero synthetic collages!) across KV proposals, lazy 4K OCR proposals,
         * and (when severely lost on >=3200px) 1:1 native 4K/5K overlapping quadrants.
         * ============================================================================ */
        if (spec.enable_cascade && s2_uncertain && attempt == 0 && !fgeom.folded) {
            float c_x[4] = { 0 };
            float c_y[4] = { 0 };
            int   c_src[4] = { 0 };
            size_t nc = 0u;
            const float min_sep = fmaxf(220.0f, (float)z_side * 0.45f);

            /* 1) Lazy native-res OCR spatial candidates (0 MB VRAM): ONLY invoke when Stage-1
             * actually downscaled the screenshot (`s1_scale < 0.99f`, e.g. 4K/5K displays where
             * tiny 10px labels blur below Nyquist). On native 1:1 1080p frames the VLM already
             * reads every pixel natively, so single-word OCR distractors are skipped cleanly! */
            if (spec.enable_ocr_propose && s1_scale < 0.99f && vision->propose_text_candidates) {
                float ox[3] = { 0 }, oy[3] = { 0 };
                size_t no = vision->propose_text_candidates(vision_ctx, screen_rgb, W, H, instruction, ox, oy, 2u);
                for (size_t i = 0; i < no && nc < 3u; i++) {
                    if (hypotf(ox[i] - p0x, oy[i] - p0y) < min_sep) continue;
                    bool dup = false;
                    for (size_t k = 0; k < nc; k++) {
                        if (hypotf(ox[i] - c_x[k], oy[i] - c_y[k]) < min_sep) { dup = true; break; }
                    }
                    if (!dup) { c_x[nc] = ox[i]; c_y[nc] = oy[i]; c_src[nc] = 2; nc++; }
                }
            }
            /* 2) Distant Stage-1 KV logit-branched proposals (already extracted in <400ms!) */
            for (size_t i = 0; i < n_kv_alts && nc < 3u; i++) {
                if (hypotf(kv_alt_x[i] - p0x, kv_alt_y[i] - p0y) < min_sep) continue;
                bool dup = false;
                for (size_t k = 0; k < nc; k++) {
                    if (hypotf(kv_alt_x[i] - c_x[k], kv_alt_y[i] - c_y[k]) < min_sep) { dup = true; break; }
                }
                if (!dup) { c_x[nc] = kv_alt_x[i]; c_y[nc] = kv_alt_y[i]; c_src[nc] = 1; nc++; }
            }

            /* Evaluate up to 2 distant candidates via native VISION2; accept ONLY on decisive confidence win! */
            size_t eval_limit = (nc > 2u) ? 2u : nc;
            for (size_t ci = 0; ci < eval_limit; ci++) {
                RosieCuRect arect;
                float ax = 0.0f, ay = 0.0f;
                float abx1 = 0, aby1 = 0, abx2 = 0, aby2 = 0;
                bool a_abs = false, has_ameta = false;
                RosieCuVisionMeta ameta = { -1.0, -1.0, -1.0, 0u };
                bool a_ok = eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H, c_x[ci], c_y[ci], z_side,
                                                spec.yx_box_order, sys_s2, sys_s3, active_instr,
                                                &arect, &ax, &ay, &abx1, &aby1, &abx2, &aby2,
                                                &a_abs, &ameta, &has_ameta,
                                                &res.vision_calls);
                if (!a_ok || a_abs) continue;

                bool decisive_win = false;
                if (!has_p1 || z_absent) {
                    decisive_win = true;
                } else if (has_ameta && has_s2_meta) {
                    decisive_win = (ameta.coord_max_entropy + 0.18 < s2_meta.coord_max_entropy &&
                                    ameta.coord_min_margin > s2_meta.coord_min_margin + 0.15);
                }
                if (decisive_win) {
                    p0x = c_x[ci]; p0y = c_y[ci];
                    p1x = ax; p1y = ay;
                    s2_bw = fabsf(abx2 - abx1);
                    s2_bh = fabsf(aby2 - aby1);
                    zrect = arect;
                    has_p1 = true;
                    z_absent = false;
                    s2_meta = ameta;
                    has_s2_meta = has_ameta;
                    cascade_win_src = c_src[ci];
                    if (has_s2_meta && s2_meta.coord_max_entropy < 0.35 && s2_meta.coord_min_margin > 0.65) {
                        break; /* locked in with crisp certainty! */
                    }
                }
            }

            /* Tier 1C: Post-Stage-2 Vision-Grounded Conceptual Cue (`vision_prior_expand`)!
             * Runs ONLY when Stage-2 on P0 is STILL uncertain/absent (0 ms on confident hits,
             * 0 regressions!). Translates functional jargon ("round corner" -> "Fillet") using
             * the actual screenshot, then accepts ONLY on decisive Stage-2 confidence win! */
            bool cue_needed = (!has_p1 || z_absent ||
                               (has_s2_meta && (s2_meta.coord_max_entropy > 0.72 || s2_meta.coord_min_margin < 0.35)));
            if (spec.enable_prior_expand && cue_needed &&
                (vision->expand_visual_prior_img || vision->expand_visual_prior)) {
                char cue[256] = "";
                bool got_cue = false;
                if (vision->expand_visual_prior_img) {
                    int32_t cw = (W > 1024) ? 1024 : W;
                    int32_t ch = (int32_t)((int64_t)H * cw / W);
                    if (ch < 64) ch = 64;
                    if (ch > 1024) { ch = 1024; cw = (int32_t)((int64_t)W * ch / H); }
                    uint8_t *cimg = (uint8_t *)malloc((size_t)cw * (size_t)ch * 3u);
                    if (cimg && rosie_cu_rgb_resize_bilinear(screen_rgb, W, H, cimg, cw, ch)) {
                        got_cue = vision->expand_visual_prior_img(vision_ctx, cimg, cw, ch,
                                                                  instruction, cue, sizeof(cue));
                    }
                    free(cimg);
                } else if (vision->expand_visual_prior) {
                    got_cue = vision->expand_visual_prior(vision_ctx, instruction, cue, sizeof(cue));
                }
                if (got_cue && cue[0]) {
                    char cued_instr[896];
                    snprintf(cued_instr, sizeof(cued_instr), "%s (UI cue: %s)", instruction, cue);
                    char cued_u1[1024], raw_c1[512] = "";
                    snprintf(cued_u1, sizeof(cued_u1), "Locate the UI element to click for: %s", cued_instr);
                    if (vision->ask_vision(vision_ctx, s1_base, sw, sh, sys_s1, cued_u1, 48, raw_c1, sizeof(raw_c1))) {
                        res.vision_calls++;
                        float cx1 = 0, cy1 = 0, cx2 = 0, cy2 = 0;
                        bool cabs = false;
                        if (rosie_cu_ground_parse_box(raw_c1, spec.yx_box_order, sw, sh,
                                                      &cx1, &cy1, &cx2, &cy2, &cabs) && !cabs) {
                            float cpx = ((cx1 + cx2) * 0.5f) * (float)W / 1000.0f;
                            float cpy = ((cy1 + cy2) * 0.5f) * (float)H / 1000.0f;
                            RosieCuRect crect;
                            float ax = cpx, ay = cpy;
                            float abx1 = 0, aby1 = 0, abx2 = 0, aby2 = 0;
                            bool a_abs = false, has_ameta = false;
                            RosieCuVisionMeta ameta = { -1.0, -1.0, -1.0, 0u };
                            bool a_ok = eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H, cpx, cpy, z_side,
                                                            spec.yx_box_order, sys_s2, sys_s3, cued_instr,
                                                            &crect, &ax, &ay, &abx1, &aby1, &abx2, &aby2,
                                                            &a_abs, &ameta, &has_ameta, &res.vision_calls);
                            if (a_ok && !a_abs &&
                                ((!has_p1 || z_absent) ||
                                 (has_ameta && has_s2_meta &&
                                  ameta.coord_max_entropy + 0.18 < s2_meta.coord_max_entropy &&
                                  ameta.coord_min_margin > s2_meta.coord_min_margin + 0.15))) {
                                p0x = cpx; p0y = cpy;
                                p1x = ax;  p1y = ay;
                                s2_bw = fabsf(abx2 - abx1);
                                s2_bh = fabsf(aby2 - aby1);
                                zrect = crect;
                                has_p1 = true;
                                z_absent = false;
                                s2_meta = ameta;
                                has_s2_meta = has_ameta;
                                cascade_win_src = 4;
                            }
                        }
                    }
                }
            }

            /* 3) 4K/5K Native 1:1 Overlapping Quadrant Pyramid: ONLY when max_wh >= 3200 AND STILL severely lost! */
            bool still_lost = (!has_p1 || z_absent ||
                               (has_s2_meta && s2_meta.coord_max_entropy > 0.95 && s2_meta.coord_min_margin < 0.25));
            if (spec.enable_4k_quadrants && still_lost && max_wh >= 3200) {
                int32_t qw = (W * 55) / 100;
                int32_t qh = (H * 55) / 100;
                if (qw > W) qw = W;
                if (qh > H) qh = H;
                RosieCuRect qtiles[4] = {
                    { 0,      0,      qw, qh },
                    { W - qw, 0,      qw, qh },
                    { 0,      H - qh, qw, qh },
                    { W - qw, H - qh, qw, qh },
                };
                int p0_quad = (p0x >= (float)W * 0.5f ? 1 : 0) + (p0y >= (float)H * 0.5f ? 2 : 0);
                int probed = 0;
                for (int qi = 0; qi < 4 && probed < 2; qi++) {
                    if (qi == p0_quad) continue;
                    probed++;
                    RosieCuRect qr = qtiles[qi];
                    int32_t qmax = (qr.w > qr.h) ? qr.w : qr.h;
                    float qsc = (qmax > 2048) ? (2048.0f / (float)qmax) : 1.0f;
                    int32_t dw = (int32_t)((float)qr.w * qsc + 0.5f);
                    int32_t dh = (int32_t)((float)qr.h * qsc + 0.5f);
                    uint8_t *qc = (uint8_t *)malloc((size_t)qr.w * (size_t)qr.h * 3u);
                    uint8_t *qd = (uint8_t *)malloc((size_t)dw * (size_t)dh * 3u);
                    bool qhit = false;
                    float qpx = 0.0f, qpy = 0.0f;
                    RosieCuVisionMeta qmeta = { -1.0, -1.0, -1.0, 0u };
                    bool has_qmeta = false;
                    if (qc && qd && rosie_cu_rgb_crop(screen_rgb, W, H, qr, qc) &&
                        rosie_cu_rgb_resize_bilinear(qc, qr.w, qr.h, qd, dw, dh)) {
                        char rawq[512] = "";
                        if (vision->ask_vision(vision_ctx, qd, dw, dh, sys_s1, usr1, 48, rawq, sizeof(rawq))) {
                            res.vision_calls++;
                            has_qmeta = (vision->get_last_meta && vision->get_last_meta(vision_ctx, &qmeta) &&
                                         qmeta.coord_tokens > 0u);
                            float qx1 = 0, qy1 = 0, qx2 = 0, qy2 = 0;
                            bool qabs = false;
                            if (rosie_cu_ground_parse_box(rawq, spec.yx_box_order, dw, dh,
                                                          &qx1, &qy1, &qx2, &qy2, &qabs) && !qabs) {
                                qpx = (float)qr.x + ((qx1 + qx2) * 0.5f) * (float)qr.w / 1000.0f;
                                qpy = (float)qr.y + ((qy1 + qy2) * 0.5f) * (float)qr.h / 1000.0f;
                                qhit = true;
                            }
                        }
                    }
                    free(qc); free(qd);
                    if (qhit && has_qmeta && qmeta.coord_max_entropy < 0.45 && qmeta.coord_min_margin > 0.55) {
                        RosieCuRect arect;
                        float ax = qpx, ay = qpy;
                        float abx1 = 0, aby1 = 0, abx2 = 0, aby2 = 0;
                        bool a_abs = false, has_ameta = false;
                        RosieCuVisionMeta ameta = { -1.0, -1.0, -1.0, 0u };
                        bool a_ok = eval_stage2_vision2(vision, vision_ctx, screen_rgb, W, H, qpx, qpy, z_side,
                                                        spec.yx_box_order, sys_s2, sys_s3, active_instr,
                                                        &arect, &ax, &ay, &abx1, &aby1, &abx2, &aby2,
                                                        &a_abs, &ameta, &has_ameta,
                                                        &res.vision_calls);
                        if (a_ok && !a_abs && (!has_ameta || (ameta.coord_max_entropy < s2_meta.coord_max_entropy - 0.15 &&
                                                              ameta.coord_min_margin > s2_meta.coord_min_margin + 0.12))) {
                            p0x = qpx; p0y = qpy;
                            p1x = ax;  p1y = ay;
                            s2_bw = fabsf(abx2 - abx1);
                            s2_bh = fabsf(aby2 - aby1);
                            zrect = arect;
                            has_p1 = true;
                            z_absent = false;
                            s2_meta = ameta;
                            has_s2_meta = has_ameta;
                            cascade_win_src = 3;
                            break;
                        }
                    }
                }
            }
        }

        /* Exclusion-Mask Backtracking: Stage-2 confirmed target is NOT in this zoomed region! */
        if (z_absent && spec.enable_backtrack && attempt == 0 && !fgeom.folded) {
            excl_rect = zrect;
            has_exclude = true;
            res.backtracks++;
            continue;
        }

        /* Tier 1A: True 3.5x Optical Micro-Magnification (`220x220 -> 768x768`) via VISION2!
         * Fires ONLY when Stage-2 localized a tiny control (`max(s2_bw, s2_bh) <= 44px`:
         * 18x12px twin steppers, 10x38px split dropdowns, 20x20px CAD icons). Always keeps
         * Stage-2 context + cyan micro-ROI in Image 1 to prevent keyhole blindness! */
        bool used_micro_zoom = false;
        float p2x = p1x, p2y = p1y;
        bool has_p2 = false;
        float s12_dist = hypotf(p1x - p0x, p1y - p0y);
        bool high_s2_entropy = spec.enable_entropy_gate && has_s2_meta &&
            (s2_meta.coord_max_entropy > 0.72 || s2_meta.coord_min_margin < 0.38);
        bool very_conf_s2 = spec.enable_entropy_gate && has_s2_meta &&
            (s2_meta.coord_max_entropy < 0.22 && s2_meta.coord_min_margin > 0.75);

        float micro_thresh = high_s2_entropy ? 48.0f : 44.0f;
        bool want_micro = spec.enable_micro_zoom && has_p1 && !z_absent && vision->ask_vision_pair &&
                          min_wh >= 220 &&
                          (word_locked_micro ||
                           (fmaxf(s2_bw, s2_bh) > 0.0f && fmaxf(s2_bw, s2_bh) <= micro_thresh));
        if (want_micro) {
            int32_t m_side = 220;
            if (m_side > min_wh) m_side = min_wh;
            RosieCuRect mrect = rosie_cu_ground_clamp_square(W, H, p1x, p1y, m_side);
            int32_t cw = (zrect.w > 512) ? 512 : zrect.w;
            int32_t ch = (zrect.h > 512) ? 512 : zrect.h;
            uint8_t *z_ctx_raw = (uint8_t *)malloc((size_t)zrect.w * (size_t)zrect.h * 3u);
            uint8_t *z_ctx_img = (uint8_t *)malloc((size_t)cw * (size_t)ch * 3u);
            uint8_t *mc        = (uint8_t *)malloc((size_t)mrect.w * (size_t)mrect.h * 3u);
            uint8_t *md        = (uint8_t *)malloc(768u * 768u * 3u);
            if (z_ctx_raw && z_ctx_img && mc && md &&
                rosie_cu_rgb_crop(screen_rgb, W, H, zrect, z_ctx_raw) &&
                rosie_cu_rgb_resize_bilinear(z_ctx_raw, zrect.w, zrect.h, z_ctx_img, cw, ch) &&
                rosie_cu_rgb_crop(screen_rgb, W, H, mrect, mc) &&
                rosie_cu_rgb_resize_bilinear(mc, mrect.w, mrect.h, md, 768, 768)) {
                RosieCuRect mroi = {
                    (int32_t)((int64_t)(mrect.x - zrect.x) * cw / (zrect.w > 0 ? zrect.w : 1)),
                    (int32_t)((int64_t)(mrect.y - zrect.y) * ch / (zrect.h > 0 ? zrect.h : 1)),
                    (int32_t)((int64_t)mrect.w * cw / (zrect.w > 0 ? zrect.w : 1)),
                    (int32_t)((int64_t)mrect.h * ch / (zrect.h > 0 ? zrect.h : 1)),
                };
                rosie_cu_rgb_draw_roi_frame(z_ctx_img, cw, ch, mroi, 0u, 240u, 255u, 2);
                (void)rosie_cu_rgb_contrast_lens(md, 768, 768);
                char um[1024], rawm[512] = "";
                snprintf(um, sizeof(um), "Locate the UI element to click INSIDE Image 2 for: %s", active_instr);
                if (vision->ask_vision_pair(vision_ctx, z_ctx_img, cw, ch, md, 768, 768,
                                            sys_s2, um, 48, rawm, sizeof(rawm))) {
                    res.vision_calls++;
                    RosieCuVisionMeta mmeta = { -1.0, -1.0, -1.0, 0u };
                    bool has_mmeta = (vision->get_last_meta && vision->get_last_meta(vision_ctx, &mmeta) &&
                                      mmeta.coord_tokens > 0u);
                    float mx1 = 0, my1 = 0, mx2 = 0, my2 = 0;
                    bool mabs = false;
                    if (rosie_cu_ground_parse_box(rawm, spec.yx_box_order, 768, 768,
                                                  &mx1, &my1, &mx2, &my2, &mabs) && !mabs) {
                        float mx = (float)mrect.x + ((mx1 + mx2) * 0.5f) * (float)mrect.w / 1000.0f;
                        float my = (float)mrect.y + ((my1 + my2) * 0.5f) * (float)mrect.h / 1000.0f;
                        float mdist = hypotf(mx - p1x, my - p1y);
                        /* Zero-regression local refinement guard: blend crisp (Stage-2, Micro-Zoom) directly
                         * so coarse Stage-1 can never outvote a 1:1 / 3.5x high-res lock! */
                        if (mdist <= 18.0f) {
                            float bx = (p1x + mx) * 0.5f;
                            float by = (p1y + my) * 0.5f;
                            p1x = bx; p1y = by;
                            p2x = bx; p2y = by;
                            has_p2 = true; used_micro_zoom = true;
                        } else if (mdist <= 48.0f &&
                                   (!has_mmeta || !has_s2_meta ||
                                    (mmeta.coord_max_entropy <= s2_meta.coord_max_entropy + 0.05 &&
                                     mmeta.coord_min_margin >= s2_meta.coord_min_margin - 0.05))) {
                            p1x = mx; p1y = my; p2x = mx; p2y = my; has_p2 = true; used_micro_zoom = true;
                        }
                    }
                }
            }
            free(z_ctx_raw); free(z_ctx_img); free(mc); free(md);
        }

        /* Stage 3 Fallback: Entropy-Gated Adaptive Shifted Parallax (when 3.5x micro-zoom didn't run) */
        bool need_parallax = false;
        if (!used_micro_zoom && spec.enable_parallax && has_p1) {
            if (high_s2_entropy) {
                need_parallax = true;
            } else if (very_conf_s1 && very_conf_s2 && s12_dist <= 24.0f) {
                need_parallax = false; /* entropy-gated fast exit on rock-solid targets! */
            } else {
                need_parallax = (s12_dist > 18.0f || fmaxf(bw, bh) < 34.0f);
            }
        }
        if (need_parallax) {
            int32_t p_side = (int32_t)((float)zrect.w * 0.62f);
            if (p_side < 280) p_side = 280;
            if (p_side > 640) p_side = 640;
            if (p_side > min_wh) p_side = min_wh;
            RosieCuRect qrect = rosie_cu_ground_clamp_square(W, H, p1x + 18.0f, p1y - 14.0f, p_side);
            uint8_t *qc = (uint8_t *)malloc((size_t)qrect.w * (size_t)qrect.h * 3u);
            uint8_t *qd = (uint8_t *)malloc(768u * 768u * 3u);
            if (qc && qd && rosie_cu_rgb_crop(screen_rgb, W, H, qrect, qc) &&
                rosie_cu_rgb_resize_bilinear(qc, qrect.w, qrect.h, qd, 768, 768)) {
                (void)rosie_cu_rgb_contrast_lens(qd, 768, 768);
                char u3[1024], raw3[512] = "";
                snprintf(u3, sizeof(u3), "Locate the UI element to click for: %s", active_instr);
                if (vision->ask_vision(vision_ctx, qd, 768, 768, sys_s3, u3, 48, raw3, sizeof(raw3))) {
                    res.vision_calls++;
                    float qx1 = 0, qy1 = 0, qx2 = 0, qy2 = 0;
                    bool q_abs = false;
                    if (rosie_cu_ground_parse_box(raw3, spec.yx_box_order, 768, 768,
                                                  &qx1, &qy1, &qx2, &qy2, &q_abs)) {
                        p2x = (float)qrect.x + ((qx1 + qx2) * 0.5f) * (float)qrect.w / 1000.0f;
                        p2y = (float)qrect.y + ((qy1 + qy2) * 0.5f) * (float)qrect.h / 1000.0f;
                        has_p2 = true;
                    }
                }
            }
            free(qc); free(qd);
        }

        float fx = p1x, fy = p1y;
        bool sdiv = false;
        if (has_p1) {
            (void)rosie_cu_ground_fuse_3scale(p0x, p0y, true, p1x, p1y, p2x, p2y, has_p2, &fx, &fy, &sdiv);
        } else {
            fx = p0x; fy = p0y;
        }
        /* Apply explicit non-center sub-box anchor (corner/edge/border) when requested by router! */
        if (direct_anchor != ROSIE_ANCHOR_CENTER && has_p1 && s2_bx2 > s2_bx1 + 4.0f && s2_by2 > s2_by1 + 4.0f) {
            (void)rosie_cu_ground_apply_anchor(s2_bx1, s2_by1, s2_bx2, s2_by2, direct_anchor, &fx, &fy);
        }

        res.ok             = true;
        res.px             = fx;
        res.py             = fy;
        if (has_p1 && s2_bx2 > s2_bx1 && s2_by2 > s2_by1) {
            res.box_x1 = s2_bx1; res.box_y1 = s2_by1;
            res.box_x2 = s2_bx2; res.box_y2 = s2_by2;
        } else {
            res.box_x1 = fx - bw * 0.5f; res.box_y1 = fy - bh * 0.5f;
            res.box_x2 = fx + bw * 0.5f; res.box_y2 = fy + bh * 0.5f;
        }
        res.low_confidence = high_s2_entropy || (has_s1_meta && high_s1_entropy && !has_s2_meta);
        res.n_alts         = 0u;
        for (size_t k = 0; k < n_kv_alts && res.n_alts < 3u; k++) {
            if (hypotf(kv_alt_x[k] - fx, kv_alt_y[k] - fy) >= 48.0f) {
                res.alt_px[res.n_alts] = kv_alt_x[k];
                res.alt_py[res.n_alts] = kv_alt_y[k];
                res.n_alts++;
            }
        }
        if (attempt > 0)                      res.mode = ROSIE_GROUND_MODE_BACKTRACKED;
        else if (cascade_win_src == 5)        res.mode = ROSIE_GROUND_MODE_OCR_ANCHOR;
        else if (cascade_win_src == 1)        res.mode = ROSIE_GROUND_MODE_CASCADE_KV;
        else if (cascade_win_src == 2)        res.mode = ROSIE_GROUND_MODE_CASCADE_OCR;
        else if (cascade_win_src == 3)        res.mode = ROSIE_GROUND_MODE_QUADRANT_1X1;
        else if (cascade_win_src == 4)        res.mode = ROSIE_GROUND_MODE_PRIOR_EXPAND;
        else if (beam_overturned)             res.mode = ROSIE_GROUND_MODE_BEAM_2X2;
        else if (used_micro_zoom)             res.mode = ROSIE_GROUND_MODE_MICRO_ZOOM;
        else if (has_p2)                      res.mode = ROSIE_GROUND_MODE_PARALLAX;
        else if (used_foveal_kv && very_conf_s1 && very_conf_s2)
                                              res.mode = ROSIE_GROUND_MODE_ENTROPY_FAST;
        else if (used_foveal_kv)              res.mode = ROSIE_GROUND_MODE_FOVEAL_KV;
        else if (has_p1)                      res.mode = ROSIE_GROUND_MODE_ZOOM_FAST;
        else                                  res.mode = ROSIE_GROUND_MODE_S1_DIRECT;
        free(s1_base);
        return res;
    }

    free(s1_base);
    return res;
}

RosieGroundResult rosie_cu_ground_multiscale(const RosieCuVisionBackend *vision, void *vision_ctx,
                                             const uint8_t *screen_rgb, int32_t W, int32_t H,
                                             const char *instruction,
                                             const RosieCuGroundSpec *spec_opt) {
    return ground_multiscale_impl(vision, vision_ctx, screen_rgb, W, H, instruction, spec_opt, 0);
}

const char *rosie_cu_ground_mode_name(RosieGroundMode mode) {
    switch (mode) {
        case ROSIE_GROUND_MODE_OCR_SOM:        return "ocr-som";
        case ROSIE_GROUND_MODE_S1_DIRECT:      return "s1-direct";
        case ROSIE_GROUND_MODE_ANCHOR_ZOOM:    return "anc-zoom";
        case ROSIE_GROUND_MODE_ZOOM_BOX:       return "zoom-box";
        case ROSIE_GROUND_MODE_BACKTRACKED:    return "backtrack";
        case ROSIE_GROUND_MODE_ABSENT_REFUSED: return "absent";
        case ROSIE_GROUND_MODE_ZOOM_FAST:      return "v5-zoom-fast";
        case ROSIE_GROUND_MODE_PARALLAX:       return "v5-plx";
        case ROSIE_GROUND_MODE_FOVEAL_KV:      return "v7-foveal-kv";
        case ROSIE_GROUND_MODE_BEAM_2X2:       return "v7-beam-2x2";
        case ROSIE_GROUND_MODE_ENTROPY_FAST:   return "v7-ent-fast";
        case ROSIE_GROUND_MODE_CASCADE_KV:     return "v8-cascade-kv";
        case ROSIE_GROUND_MODE_CASCADE_OCR:    return "v8-cascade-ocr";
        case ROSIE_GROUND_MODE_QUADRANT_1X1:   return "v8-quad-1x1";
        case ROSIE_GROUND_MODE_MICRO_ZOOM:     return "v9-micro-zoom";
        case ROSIE_GROUND_MODE_GEOM_RANGE:     return "v9-geom-range";
        case ROSIE_GROUND_MODE_GEOM_INTERSECT: return "v9-geom-xsect";
        case ROSIE_GROUND_MODE_GEOM_CONTAINER: return "v9-geom-pane";
        case ROSIE_GROUND_MODE_PRIOR_EXPAND:   return "v9-prior-cue";
        case ROSIE_GROUND_MODE_OCR_ANCHOR:     return "v10-ocr-anchor";
        default:                               return "fail";
    }
}
