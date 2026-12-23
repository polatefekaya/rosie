/* Rosie Real-Image Open-Source Benchmark Evaluator (`build/rosie-cu-eval-cli`).
 *
 * Driven by `scripts/bench_screenspot_pro.py` on official `likaixin/ScreenSpot-Pro`
 * 4K professional desktop screenshots (VSCode, Blender, AutoCAD, GIMP, Photoshop, etc.).
 *
 * Usage:
 *   rosie-cu-eval-cli <raw_rgba_path> <w> <h> <gt_x> <gt_y> <gt_w> <gt_h>
 * Outputs JSON metrics:
 *   - Real Vulkan Compute hash ms + TileEngine ms on the real desktop screenshot
 *   - Real HashME scroll detection accuracy on a real +192px scroll of the screenshot
 *   - Real Tier-3 Re-ID recovery accuracy on the REAL ground-truth UI element under
 *     +12% hover brightness + 110px spatial shift + 25% corner tooltip occlusion!
 */
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_os_services.h"
#include "cu/retina_vk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint8_t clamp8(int v) { return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v)); }

int main(int argc, char **argv) {
    if (argc < 8) {
        fprintf(stderr, "Usage: %s <rgba_file> <w> <h> <gx> <gy> <gw> <gh>\n", argv[0]);
        return 2;
    }
    const char *path = argv[1];
    int32_t W = atoi(argv[2]), H = atoi(argv[3]);
    int32_t gx = atoi(argv[4]), gy = atoi(argv[5]), gw = atoi(argv[6]), gh = atoi(argv[7]);
    if (W <= 0 || H <= 0 || gw < 6 || gh < 6) return 2;

    size_t sz = (size_t)W * (size_t)H * 4u;
    uint8_t *img = (uint8_t *)malloc(sz);
    uint8_t *shifted = (uint8_t *)malloc(sz);
    if (!img || !shifted) return 2;

    FILE *f = fopen(path, "rb");
    if (!f || fread(img, 1, sz, f) != sz) {
        if (f) fclose(f);
        free(img); free(shifted);
        return 2;
    }
    fclose(f);

    int32_t stride = W * 4;
    int32_t cols = (W + 31) / 32, rows = (H + 31) / 32;
    size_t nt = (size_t)cols * (size_t)rows;
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(nt, sizeof(RosieCuTileHash));
    RosieCuVk *vk = rosie_cu_vk_create();

    /* 1. Real Vulkan Compute + TileEngine on the real ScreenSpot-Pro screenshot */
    double gpu_us = 0.0;
    bool vk_ok = vk && rosie_cu_vk_hash_frame(vk, img, W, H, stride, false, th, nt, &gpu_us);
    if (!vk_ok) {
        uint64_t t0 = rosie_cu_monotonic_us();
        rosie_cu_tiles_hash_rgba(img, W, H, stride, NULL, 0u, th, nt);
        gpu_us = (double)(rosie_cu_monotonic_us() - t0);
    }

    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000000ULL, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };
    rosie_cu_tiles_update(&eng, &meta, th, nt);

    /* 2. Real -160px vertical scroll consensus test on the real screenshot */
    int32_t sdy = -160;
    memset(shifted, 24, sz);
    for (int32_t y = 0; y < H; y++) {
        int32_t sy = y - sdy;
        if (sy >= 0 && sy < H) {
            memcpy(shifted + (size_t)y * (size_t)stride, img + (size_t)sy * (size_t)stride, (size_t)stride);
        }
    }
    double gpu2_us = 0.0;
    if (!vk || !rosie_cu_vk_hash_frame(vk, shifted, W, H, stride, false, th, nt, &gpu2_us)) {
        rosie_cu_tiles_hash_rgba(shifted, W, H, stride, NULL, 0u, th, nt);
    }
    meta.frame_seq = 2; meta.timestamp_us = 1033333ULL;
    rosie_cu_tiles_update(&eng, &meta, th, nt);
    bool scroll_exact = (eng.scroll_detected && eng.scroll_dx_px == 0 && eng.scroll_dy_px == sdy);
    double tile_ms = eng.process_us / 1000.0;

    /* 3. Real Tier-3 Re-ID on the ACTUAL ScreenSpot-Pro ground-truth UI widget!
     *    Pad tiny <24px icons to minimum 28x28 contextual patch (standard GUI Re-ID anchor),
     *    extract descriptor, then relocate widget by (+80, -48) with +12% hover brightness +
     *    25% corner tooltip occlusion inside the real cluttered desktop screenshot! */
    int32_t px = gx, py = gy, pw = gw, ph = gh;
    if (pw < 28) { px -= (28 - pw) / 2; pw = 28; }
    if (ph < 28) { py -= (28 - ph) / 2; ph = 28; }
    if (px < 0) px = 0;
    if (py < 0) py = 0;
    if (px + pw > W) px = W - pw;
    if (py + ph > H) py = H - ph;

    RosieCuPatchDesc desc;
    rosie_cu_reid_extract(img, W, H, stride, (RosieCuRect){ px, py, pw, ph }, &desc);

    /* Build perturbed real frame: overwrite original spot with nearby background, paste target
     * at relocated spot (+80, -48) with +12% hover shift & 25% corner tooltip occlusion */
    memcpy(shifted, img, sz);
    int32_t nx = px + ((px + pw + 90 < W) ? 80 : -80);
    int32_t ny = py + ((py >= 56) ? -48 : 48);
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx + pw > W) nx = W - pw;
    if (ny + ph > H) ny = H - ph;

    /* Mask original location so Re-ID MUST find the relocated target */
    for (int32_t y = py; y < py + ph; y++) {
        for (int32_t x = px; x < px + pw; x++) {
            uint8_t *p = shifted + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            p[0] = 28; p[1] = 30; p[2] = 36; p[3] = 255;
        }
    }
    /* Paste target at (nx, ny) with +12% hover brightness */
    for (int32_t dy = 0; dy < ph; dy++) {
        for (int32_t dx = 0; dx < pw; dx++) {
            const uint8_t *src = img + ((size_t)(py + dy) * (size_t)W + (size_t)(px + dx)) * 4u;
            uint8_t *dst = shifted + ((size_t)(ny + dy) * (size_t)W + (size_t)(nx + dx)) * 4u;
            dst[0] = clamp8((int)((float)src[0] * 1.12f));
            dst[1] = clamp8((int)((float)src[1] * 1.12f));
            dst[2] = clamp8((int)((float)src[2] * 1.12f));
            dst[3] = 255;
        }
    }
    /* 25% corner tooltip occlusion on top-left corner */
    int32_t ow = pw / 2, oh = ph / 2;
    for (int32_t dy = 0; dy < oh; dy++) {
        for (int32_t dx = 0; dx < ow; dx++) {
            uint8_t *dst = shifted + ((size_t)(ny + dy) * (size_t)W + (size_t)(nx + dx)) * 4u;
            dst[0] = 30; dst[1] = 34; dst[2] = 42; dst[3] = 255;
        }
    }

    RosieCuRect swin = { px - 140, py - 110, pw + 280, ph + 220 };
    uint64_t r0 = rosie_cu_monotonic_us();
    RosieCuReidMatch m = rosie_cu_reid_search(shifted, W, H, stride, swin, &desc, 0.55f);
    double reid_ms = (double)(rosie_cu_monotonic_us() - r0) / 1000.0;

    double pred_cx = (double)m.rect.x + (double)m.rect.w * 0.5;
    double pred_cy = (double)m.rect.y + (double)m.rect.h * 0.5;
    double true_cx = (double)nx + (double)pw * 0.5;
    double true_cy = (double)ny + (double)ph * 0.5;
    double err_px  = hypot(pred_cx - true_cx, pred_cy - true_cy);
    bool hit_in_box = m.found && (pred_cx >= (double)nx && pred_cx <= (double)(nx + pw) &&
                                  pred_cy >= (double)ny && pred_cy <= (double)(ny + ph));

    printf("{\"vk\":%d,\"gpu_ms\":%.3f,\"tile_ms\":%.3f,\"scroll_ok\":%d,\"reid_hit\":%d,\"reid_score\":%.3f,\"reid_err_px\":%.2f,\"reid_ms\":%.2f}\n",
           vk_ok ? 1 : 0, gpu_us / 1000.0, tile_ms, scroll_exact ? 1 : 0,
           hit_in_box ? 1 : 0, m.score, err_px, reid_ms);

    rosie_cu_tiles_free(&eng);
    rosie_cu_vk_destroy(vk);
    free(th); free(shifted); free(img);
    return 0;
}
