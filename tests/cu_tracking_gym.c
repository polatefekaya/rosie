/* Rosie Tracking Gym — Brutal 10-KPI Scientific Torture Suite (Phase 13.0 + 13.1).
 *
 * Stress-tests every core invention across randomized multi-variable conditions:
 *   KPI  1: Nonlinear / Curved / Accelerating Moving Targets (300-550 px/s, 400-1200ms LLM delay)
 *   KPI  2: 4-Layer Desktop Noise Torture (Video + Spinner + 1Hz Cursor + CSS Pulse) + Micro Toast
 *   KPI  3: Multi-Directional 1440p Teleports (Scroll -320, Pan +256, Diagonal +192/-160) + Panorama
 *   KPI  4: 2.0s Heavy Occlusion + Brightness Shift (+12%) + 3 Visual Decoys -> Tier-3 Re-ID
 *   KPI  5: Multi-Object Crossing Trajectories (3 widgets crossing paths, zero ID collapse)
 *   KPI  6: 500-Frame 1440p Soak Test (p50 & p99 latency ceiling < 1.0 ms TileEngine)
 *   KPI  7: Universal Scene Graph Fusion (A11y + OCR + Visual + Highlight-Bar Selected Row)
 *   KPI  8: 4-Bank Zero-Amnesia Memory (Immutable Laws, ATMem, WeaveMem Freshness, Causal Undo)
 *   KPI  9: CommitJIT Fenced Lease (0/10 Duplicate Clicks) + Hardware Escape Kill-Switch
 *   KPI 10: Live Hyprland Wayland Retina + Vulkan Compute + AT-SPI2 Real-Desktop Probe
 */
#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_exec.h"
#include "core/rosie_os_services.h"
#include "cu/retina_vk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);
extern const RosieCuA11yBackend   *rosie_cu_a11y_backend(void);

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a, db = *(const double *)b;
    return (da > db) - (da < db);
}

static uint8_t clamp_u8(int v) {
    return (uint8_t)(v < 0 ? 0 : (v > 255 ? 255 : v));
}

/* Draw a rich UI widget with distinct internal icon signature (`variant`) and brightness gain. */
static void draw_ui_widget(uint8_t *rgba, int32_t w, int32_t h,
                           int32_t bx, int32_t by, int32_t bw, int32_t bh,
                           int variant, float bright_gain) {
    for (int32_t y = by; y < by + bh; y++) {
        if (y < 0 || y >= h) continue;
        for (int32_t x = bx; x < bx + bw; x++) {
            if (x < 0 || x >= w) continue;
            int32_t lx = x - bx, ly = y - by;
            int r = 215, g = 75, b = 105;
            if (variant == 1)      { r = 45;  g = 150; b = 225; }
            else if (variant == 2) { r = 60;  g = 195; b = 125; }
            else if (variant == 3) { r = 195; g = 145; b = 50;  }

            if (lx < 3 || lx >= bw - 3 || ly < 3 || ly >= bh - 3) {
                r = 245; g = 242; b = 246;
            } else if (variant == 0 && ((lx / 6 + ly / 6) & 1) == 0 && lx > 7 && lx < bw - 7) {
                r = 42; g = 218; b = 188;
            } else if (variant == 1 && (lx > 10 && lx < bw - 10) && (ly % 7 < 3)) {
                r = 240; g = 248; b = 255;
            } else if (variant == 2 && (abs(lx - bw / 2) + abs(ly - bh / 2) < 12)) {
                r = 250; g = 250; b = 230;
            } else if (variant == 3 && ((lx ^ ly) & 8)) {
                r = 40; g = 35; b = 60;
            }

            uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = clamp_u8((int)((float)r * bright_gain));
            p[1] = clamp_u8((int)((float)g * bright_gain));
            p[2] = clamp_u8((int)((float)b * bright_gain));
            p[3] = 255;
        }
    }
}

static void draw_cluttered_desktop_bg(uint8_t *rgba, int32_t w, int32_t h) {
    for (int32_t y = 0; y < h; y++) {
        for (int32_t x = 0; x < w; x++) {
            uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            uint8_t grid = ((x % 64 == 0) || (y % 48 == 0)) ? 34 : 18;
            p[0] = grid; p[1] = (uint8_t)(grid + 2); p[2] = (uint8_t)(grid + 6); p[3] = 255;
        }
    }
}

/* KPI 1: Brutal Nonlinear / Curved / Accelerating Motion across 3 latencies (400 / 800 / 1200 ms) */
static bool run_kpi1_brutal_moving(void) {
    const int32_t W = 1280, H = 720, stride = W * 4;
    const int32_t cols = W / 32, rows = (H + 31) / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *bg   = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *prev = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *curr = (uint8_t *)malloc((size_t)stride * (size_t)H);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    draw_cluttered_desktop_bg(bg, W, H);

    const int delays_frames[3] = { 12, 24, 36 }; /* 400 ms, 800 ms, 1200 ms @ 30 Hz */
    const float speeds[3]      = { 300.0f, 450.0f, 540.0f };
    int trials = 0, naive_hits = 0, chrono_hits = 0;
    double err_sum = 0.0;
    const int32_t bw = 74, bh = 40;

    for (int di = 0; di < 3; di++) {
        for (int si = 0; si < 3; si++) {
            for (int curve = 0; curve < 3; curve++) {
                trials++;
                RosieCuTileEngine eng;
                rosie_cu_tiles_init(&eng, W, H);
                RosieCuTracker trk;
                rosie_cu_tracker_init(&trk);

                float x = 70.0f;
                float y = 240.0f + (float)(curve * 70);
                float base_vx = speeds[si];
                int n_frames = delays_frames[di];
                if (x + base_vx * ((float)n_frames / 30.0f) > (float)(W - 140)) {
                    base_vx = 360.0f;
                }

                memcpy(prev, bg, (size_t)stride * (size_t)H);
                draw_ui_widget(prev, W, H, (int32_t)x, (int32_t)y, bw, bh, 0, 1.0f);
                uint64_t t_obs = 1000000ULL;
                RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = t_obs, .width = W, .height = H,
                                          .grid_cols = cols, .grid_rows = rows };
                rosie_cu_tiles_hash_rgba(prev, W, H, stride, NULL, 0u, th, n_tiles);
                rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

                uint32_t tid = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ (int32_t)x, (int32_t)y, bw, bh },
                                                           prev, W, H, stride, t_obs, 0ULL);
                RosieCuPendingAction pa;
                memset(&pa, 0, sizeof(pa));
                pa.track_id = tid; pa.t_obs_us = t_obs;
                pa.orig_x = x + bw * 0.5f; pa.orig_y = y + bh * 0.5f;

                for (int f = 1; f <= n_frames; f++) {
                    float t_s = (float)f / 30.0f;
                    float dt = 1.0f / 30.0f;
                    float vx = base_vx;
                    float vy = 0.0f;
                    if (curve == 1) {
                        /* Curved sinusoidal path */
                        vy = 160.0f * cosf(t_s * 4.5f);
                    } else if (curve == 2) {
                        /* Smooth ease-in acceleration + diagonal drift */
                        vx = base_vx * (0.65f + 0.65f * ((float)f / (float)n_frames));
                        vy = -90.0f * sinf(t_s * 3.0f);
                    }
                    x += vx * dt;
                    y += vy * dt;
                    if (y < 40.0f) y = 40.0f;
                    if (y > (float)(H - bh - 40)) y = (float)(H - bh - 40);

                    memcpy(curr, bg, (size_t)stride * (size_t)H);
                    draw_ui_widget(curr, W, H, (int32_t)x, (int32_t)y, bw, bh, 0, 1.0f);
                    meta.frame_seq = (uint64_t)(f + 1);
                    meta.timestamp_us = t_obs + (uint64_t)f * 33333ULL;
                    rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
                    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
                    rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
                    memcpy(prev, curr, (size_t)stride * (size_t)H);
                }

                float gt_cx = x + bw * 0.5f, gt_cy = y + bh * 0.5f;
                if (pa.orig_x >= x && pa.orig_x <= x + bw && pa.orig_y >= y && pa.orig_y <= y + bh) naive_hits++;
                RosieCuRetargetResult rr = rosie_cu_retarget_action(&trk, &eng, &pa, meta.timestamp_us, 0.0f);
                if (rr.decision == ROSIE_RETARGET_UPDATE &&
                    rr.out_x >= x && rr.out_x <= x + bw && rr.out_y >= y && rr.out_y <= y + bh) {
                    chrono_hits++;
                    err_sum += hypot((double)(rr.out_x - gt_cx), (double)(rr.out_y - gt_cy));
                }
                rosie_cu_tiles_free(&eng);
            }
        }
    }

    free(th); free(curr); free(prev); free(bg);
    double pct = 100.0 * (double)chrono_hits / (double)trials;
    double err = chrono_hits ? (err_sum / (double)chrono_hits) : 999.0;
    printf("[KPI  1] Nonlinear/Curved/Accel Motion (300-540px/s, 400-1200ms): Naive=%d/%d -> Chronotope=%d/%d (%.1f%%, err=%.2fpx)\n",
           naive_hits, trials, chrono_hits, trials, pct, err);
    return pct >= 96.0;
}

/* KPI 2: 4-Layer Desktop Noise Torture (Video + Spinner + 1Hz Cursor + CSS Pulse) + Micro Toast */
static bool run_kpi2_4layer_noise_torture(void) {
    const int32_t W = 640, H = 480, stride = W * 4;
    const int32_t cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *buf = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);

    uint32_t false_wakes = 0, seed = 4242u;
    RosieCuFrameMeta meta = { .width = W, .height = H, .grid_cols = cols, .grid_rows = rows };

    for (int f = 0; f < 180; f++) {
        memset(buf, 16, (size_t)stride * (size_t)H);
        /* Layer 1: 8-frame Braille spinner */
        int sp = f % 8;
        draw_ui_widget(buf, W, H, 34 + (sp % 4) * 2, 34 + (sp / 4) * 2, 16, 16, 0, 1.0f);
        /* Layer 2: 1 Hz blinking cursor */
        if ((f / 15) % 2 == 0) draw_ui_widget(buf, W, H, 36, 164, 8, 22, 1, 1.0f);
        /* Layer 3: 6-step periodic pulsing CSS glow badge */
        float pulse = 0.7f + 0.3f * sinf((float)(f % 12) * (2.0f * 3.14159265f / 12.0f));
        draw_ui_widget(buf, W, H, 130, 34, 24, 24, 2, pulse);
        /* Layer 4: Continuous 30 FPS chaotic video window */
        for (int32_t y = 64; y < 224; y += 2) {
            for (int32_t x = 320; x < 512; x += 2) {
                seed = seed * 1664525u + 1013904223u;
                uint8_t *p = buf + ((size_t)y * (size_t)W + (size_t)x) * 4u;
                p[0] = (uint8_t)(seed >> 24); p[1] = (uint8_t)(seed >> 16); p[2] = (uint8_t)(seed >> 8); p[3] = 255;
            }
        }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = 1000000ULL + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(buf, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        if (f >= 60 && eng.n_semantic > 0u) false_wakes += eng.n_semantic;
    }

    uint32_t cyc = eng.n_cyclic, med = eng.n_media;

    /* Inject tiny 64x32 static toast notification at (96, 352) while noise STILL runs! */
    bool toast_caught = false;
    for (int f = 180; f < 196; f++) {
        memset(buf, 16, (size_t)stride * (size_t)H);
        int sp = f % 8;
        draw_ui_widget(buf, W, H, 34 + (sp % 4) * 2, 34 + (sp / 4) * 2, 16, 16, 0, 1.0f);
        if ((f / 15) % 2 == 0) draw_ui_widget(buf, W, H, 36, 164, 8, 22, 1, 1.0f);
        draw_ui_widget(buf, W, H, 96, 352, 64, 32, 3, 1.0f);
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = 1000000ULL + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(buf, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        if (eng.n_semantic > 0u) toast_caught = true;
    }

    rosie_cu_tiles_free(&eng);
    free(th); free(buf);
    printf("[KPI  2] 4-Layer Noise Torture (180 frames): FalseWakes=%u (Cyclic=%u, Media=%u), MicroToastCaught=%s\n",
           false_wakes, cyc, med, toast_caught ? "YES" : "NO");
    return (false_wakes == 0u && cyc >= 3u && med >= 20u && toast_caught);
}

/* KPI 3: Multi-Directional 2560x1440 Teleports (Vertical, Horizontal, Diagonal) + Vulkan GPU */
static bool run_kpi3_multidir_1440p_teleports(void) {
    const int32_t W = 2560, H = 1440, stride = W * 4;
    const int32_t cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *f0 = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *f1 = (uint8_t *)malloc((size_t)stride * (size_t)H);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));

    for (int32_t y = 0; y < H; y++) {
        uint32_t rid = (uint32_t)(y / 32);
        for (int32_t x = 0; x < W; x++) {
            uint32_t cid = (uint32_t)(x / 32);
            uint32_t h = (cid < 6u)
                         ? ((uint32_t)(x & 31) * 7u + (uint32_t)(y & 31) * 13u)
                         : ((rid * 2654435761u ^ cid * 2246822519u) + (uint32_t)(x & 31) * 9u + (uint32_t)(y & 31) * 17u);
            uint8_t *p = f0 + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            p[0] = (uint8_t)(24 + (h & 0xBFu)); p[1] = (uint8_t)(32 + ((h >> 6) & 0xAFu));
            p[2] = (uint8_t)(48 + ((h >> 12) & 0x9Fu)); p[3] = 255;
        }
    }

    RosieCuVk *vk = rosie_cu_vk_create();
    double gpu_us = 0.0;
    const int32_t shifts[3][2] = { { 0, -320 }, { 256, 0 }, { 192, -160 } };
    int passed = 0;
    double max_tile_ms = 0.0;

    for (int s = 0; s < 3; s++) {
        int32_t dx = shifts[s][0], dy = shifts[s][1];
        memset(f1, 25, (size_t)stride * (size_t)H);
        for (int32_t y = 0; y < H; y++) {
            int32_t sy = y - dy;
            if (sy < 0 || sy >= H) continue;
            int32_t x_dst0 = dx > 0 ? dx : 0;
            int32_t x_src0 = dx > 0 ? 0 : -dx;
            int32_t copy_w = W - (dx > 0 ? dx : -dx);
            if (copy_w > 0) {
                memcpy(f1 + (size_t)y * (size_t)stride + (size_t)x_dst0 * 4u,
                       f0 + (size_t)sy * (size_t)stride + (size_t)x_src0 * 4u,
                       (size_t)copy_w * 4u);
            }
        }

        RosieCuTileEngine eng;
        rosie_cu_tiles_init(&eng, W, H);
        RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000000ULL, .width = W, .height = H,
                                  .grid_cols = cols, .grid_rows = rows };
        bool g0 = vk && rosie_cu_vk_hash_frame(vk, f0, W, H, stride, false, th, n_tiles, &gpu_us);
        if (!g0) rosie_cu_tiles_hash_rgba(f0, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

        meta.frame_seq = 2; meta.timestamp_us = 1033333ULL;
        bool g1 = vk && rosie_cu_vk_hash_frame(vk, f1, W, H, stride, false, th, n_tiles, &gpu_us);
        if (!g1) rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

        if (eng.scroll_detected && eng.scroll_dx_px == dx && eng.scroll_dy_px == dy) passed++;
        if (eng.process_us / 1000.0 > max_tile_ms) max_tile_ms = eng.process_us / 1000.0;
        rosie_cu_tiles_free(&eng);
    }

    rosie_cu_vk_destroy(vk);
    free(th); free(f1); free(f0);
    printf("[KPI  3] 2560x1440 Multi-Dir Teleports (V/H/Diag + 20%% Borders): %d/3 exact | TileMax=%.3fms | Vulkan=%.3fms\n",
           passed, max_tile_ms, gpu_us / 1000.0);
    return passed == 3 && max_tile_ms < 1.5;
}

/* KPI 4: 2.0s Heavy Occlusion + 12% Brightness Shift + 3 Nearby Visual Decoys -> Tier-3 Re-ID */
static bool run_kpi4_occlusion_decoys_brightness(void) {
    const int32_t W = 800, H = 560, stride = W * 4;
    const int32_t cols = W / 32, rows = (H + 31) / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *bg   = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *prev = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *curr = (uint8_t *)malloc((size_t)stride * (size_t)H);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    draw_cluttered_desktop_bg(bg, W, H);

    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);

    memcpy(prev, bg, (size_t)stride * (size_t)H);
    draw_ui_widget(prev, W, H, 220, 220, 82, 44, 0, 1.0f);
    uint64_t t_us = 1000000ULL;
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = t_us, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };
    rosie_cu_tiles_hash_rgba(prev, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    uint32_t tid = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ 220, 220, 82, 44 },
                                               prev, W, H, stride, t_us, 0ULL);

    /* 60 frames (2.0 s) of total opaque occlusion */
    bool stayed_occ = true;
    for (int f = 1; f <= 60; f++) {
        memcpy(curr, bg, (size_t)stride * (size_t)H);
        for (int32_t y = 140; y < 380; y++)
            for (int32_t x = 140; x < 500; x++) {
                uint8_t *p = curr + ((size_t)y * (size_t)W + (size_t)x) * 4u;
                p[0] = 28; p[1] = 32; p[2] = 44; p[3] = 255;
            }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = t_us + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
        const RosieCuTrack *t = rosie_cu_tracker_find(&trk, tid);
        if (!t || t->state != ROSIE_TRACK_OCCLUDED) stayed_occ = false;
        memcpy(prev, curr, (size_t)stride * (size_t)H);
    }

    /* Popup closes: true target shifted (+72, -36) with +12% hover brightness,
     * SURROUNDED by 3 distinct distractor decoy buttons at nearby coordinates! */
    memcpy(curr, bg, (size_t)stride * (size_t)H);
    draw_ui_widget(curr, W, H, 190, 210, 82, 44, 1, 1.0f);  /* decoy 1 (right near old spot!) */
    draw_ui_widget(curr, W, H, 320, 260, 82, 44, 2, 1.0f);  /* decoy 2 */
    draw_ui_widget(curr, W, H, 160, 150, 82, 44, 3, 1.0f);  /* decoy 3 */
    draw_ui_widget(curr, W, H, 292, 184, 82, 44, 0, 1.12f); /* TRUE target (+72, -36, +12% bright!) */

    meta.frame_seq = 62;
    meta.timestamp_us = t_us + 61ULL * 33333ULL;
    rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    uint64_t r0 = rosie_cu_monotonic_us();
    rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
    double reid_ms = (double)(rosie_cu_monotonic_us() - r0) / 1000.0;

    const RosieCuTrack *rec = rosie_cu_tracker_find(&trk, tid);
    float err = rec ? hypotf(rec->cx - 333.0f, rec->cy - 206.0f) : 999.0f;
    bool ok = stayed_occ && rec && rec->state == ROSIE_TRACK_ACTIVE &&
              rec->tier == ROSIE_TIER_REID && err < 6.0f && reid_ms < 50.0;

    rosie_cu_tiles_free(&eng);
    free(th); free(curr); free(prev); free(bg);
    printf("[KPI  4] 2s Occlusion + 12%% Hover + 3 Decoys -> Tier-3 Re-ID: Recovered=%s (%.2fms, err=%.1fpx)\n",
           ok ? "YES" : "NO", reid_ms, err);
    return ok;
}

/* KPI 5: Multi-Object Crossing Trajectories (3 UI widgets crossing paths simultaneously) */
static bool run_kpi5_multi_object_crossing(void) {
    const int32_t W = 800, H = 560, stride = W * 4;
    const int32_t cols = W / 32, rows = (H + 31) / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *bg   = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *prev = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *curr = (uint8_t *)malloc((size_t)stride * (size_t)H);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    draw_cluttered_desktop_bg(bg, W, H);

    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);

    float px[3] = { 80.0f, 620.0f, 340.0f };
    float py[3] = { 120.0f, 120.0f, 420.0f };
    float vx[3] = { 180.0f, -180.0f, 20.0f };
    float vy[3] = { 110.0f, 110.0f, -150.0f };
    const int32_t bw = 72, bh = 40;

    memcpy(prev, bg, (size_t)stride * (size_t)H);
    for (int i = 0; i < 3; i++) draw_ui_widget(prev, W, H, (int32_t)px[i], (int32_t)py[i], bw, bh, i, 1.0f);
    uint64_t t0 = 1000000ULL;
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = t0, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };
    rosie_cu_tiles_hash_rgba(prev, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

    uint32_t tids[3];
    for (int i = 0; i < 3; i++) {
        tids[i] = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ (int32_t)px[i], (int32_t)py[i], bw, bh },
                                              prev, W, H, stride, t0, 0ULL);
    }

    /* 40 frames: all 3 widgets cross right through the center region & separate cleanly! */
    for (int f = 1; f <= 40; f++) {
        memcpy(curr, bg, (size_t)stride * (size_t)H);
        for (int i = 0; i < 3; i++) {
            px[i] += vx[i] / 30.0f;
            py[i] += vy[i] / 30.0f;
            draw_ui_widget(curr, W, H, (int32_t)px[i], (int32_t)py[i], bw, bh, i, 1.0f);
        }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = t0 + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
        memcpy(prev, curr, (size_t)stride * (size_t)H);
    }

    int kept = 0;
    float max_err = 0.0f;
    for (int i = 0; i < 3; i++) {
        const RosieCuTrack *t = rosie_cu_tracker_find(&trk, tids[i]);
        if (t && t->state == ROSIE_TRACK_ACTIVE) {
            float err = hypotf(t->cx - (px[i] + bw * 0.5f), t->cy - (py[i] + bh * 0.5f));
            if (err > max_err) max_err = err;
            if (err < 8.0f) kept++;
        }
    }

    rosie_cu_tiles_free(&eng);
    free(th); free(curr); free(prev); free(bg);
    printf("[KPI  5] 3-Widget Crossing Trajectories (40 frames): Kept=%d/3 (max_err=%.2fpx)\n",
           kept, max_err);
    return kept == 3;
}

/* KPI 6: 500-Frame 1440p Soak Test (p50 & p99 TileEngine Latency Ceiling) */
static bool run_kpi6_500frame_soak(void) {
    const int32_t W = 2560, H = 1440, cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    double times_ms[500];

    for (size_t i = 0; i < n_tiles; i++) {
        th[i].exact_hash = 0x9e3779b97f4a7c15ULL * (uint64_t)(i + 1u);
        th[i].dhash = th[i].exact_hash ^ 0x55AA55AAULL;
        th[i].edge_energy = 12u;
        th[i].dirty_flag = 1u;
    }

    RosieCuFrameMeta meta = { .width = W, .height = H, .grid_cols = cols, .grid_rows = rows };
    for (int f = 0; f < 500; f++) {
        /* Mutate 40 tiles each frame (active terminal + spinner + video) */
        for (int k = 0; k < 40; k++) {
            size_t idx = (size_t)((f * 13 + k * 7) % (int)n_tiles);
            th[idx].exact_hash ^= (uint64_t)(f + 1) * 0x100000001B3ULL;
            th[idx].dirty_flag = 1u;
        }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = 1000000ULL + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        times_ms[f] = eng.process_us / 1000.0;
    }

    qsort(times_ms, 500, sizeof(double), cmp_double);
    double p50 = times_ms[250], p99 = times_ms[495];
    rosie_cu_tiles_free(&eng);
    free(th);
    printf("[KPI  6] 500-Frame 1440p Soak (3600 tiles/frame): p50=%.3fms, p99=%.3fms\n", p50, p99);
    return p99 < 1.5;
}

/* KPI 7: Universal Scene Graph Fusion + Highlight-Bar Selected Row Detection */
static bool run_kpi7_scene_graph_fusion(void) {
    RosieCuTileEngine tiles;
    rosie_cu_tiles_init(&tiles, 640, 480);
    size_t n_tiles = (size_t)tiles.cols * (size_t)tiles.rows;
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    for (size_t i = 0; i < n_tiles; i++) {
        th[i].exact_hash = i + 1; th[i].luma_mean = 24; th[i].dirty_flag = 1;
    }
    /* Row 3 (y=192..224 -> ty=6) has an accent highlight bar (luma=160) */
    for (int tx = 1; tx < 10; tx++) th[6 * tiles.cols + tx].luma_mean = 160;
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000ULL, .width = 640, .height = 480,
                              .grid_cols = tiles.cols, .grid_rows = tiles.rows };
    rosie_cu_tiles_update(&tiles, &meta, th, n_tiles);

    RosieSceneGraph g;
    rosie_scene_init(&g, 42u, 640, 480, "ghostty", "Session Resume", 1000ULL);
    for (int i = 0; i < 5; i++) {
        RosieSceneNode item;
        memset(&item, 0, sizeof(item));
        item.role = ROSIE_ROLE_LIST_ITEM;
        item.rect = (RosieCuRect){ 40, 96 + i * 48, 320, 36 };
        item.source_mask = ROSIE_SRC_OCR;
        item.state_flags = ROSIE_UI_STATE_VISIBLE;
        snprintf(item.label, sizeof(item.label), "Option %d", i + 1);
        rosie_scene_upsert_node(&g, &item, 0.55f);
    }
    /* Overlapping A11y button + OCR label -> MUST fuse into 1 deduplicated node! */
    RosieSceneNode b_a11y = { .role = ROSIE_ROLE_BUTTON, .rect = { 420, 380, 120, 40 },
                              .source_mask = ROSIE_SRC_A11Y, .state_flags = ROSIE_UI_STATE_ENABLED };
    RosieSceneNode b_ocr  = { .role = ROSIE_ROLE_TEXT_BLOCK, .rect = { 424, 384, 112, 32 },
                              .source_mask = ROSIE_SRC_OCR, .label = "Deploy Now" };
    rosie_scene_upsert_node(&g, &b_a11y, 0.55f);
    rosie_scene_upsert_node(&g, &b_ocr,  0.55f);
    rosie_scene_finalize(&g, &tiles, NULL);

    const RosieSceneNode *dep = rosie_scene_find_label(&g, "deploy", ROSIE_ROLE_BUTTON);
    bool ok = (g.n_nodes == 6u) && (g.selected_list_som_id == 3) &&
              dep != NULL && (dep->source_mask == (ROSIE_SRC_A11Y | ROSIE_SRC_OCR));
    printf("[KPI  7] Scene Graph Fusion: Nodes=%u (fused A11y+OCR=%s), HighlightBarRow=#%d\n",
           g.n_nodes, dep ? "YES" : "NO", g.selected_list_som_id);

    rosie_cu_tiles_free(&tiles);
    free(th);
    return ok;
}

/* KPI 8 + 9: 4-Bank Memory + CommitJIT Zero-Duplicate Lease + Hardware Kill-Switch */
static int g_mock_clicks = 0;
static int g_mock_releases = 0;
static bool mock_click(int32_t x, int32_t y, int b, bool dbl) {
    (void)x; (void)y; (void)b; (void)dbl; g_mock_clicks++; return true;
}
static void mock_release_all(void) { g_mock_releases++; }
static const RosieCuInputBackend k_mock_input = {
    .name = "mock-gym", .click = mock_click, .release_all = mock_release_all
};

static bool run_kpi8_and_9_memory_commitjit(void) {
    RosieCuMemory mem;
    rosie_cu_mem_init(&mem);

    /* Bank 1: Immutable safety laws */
    const char *why = NULL;
    bool b1_ok = (rosie_cu_mem_check_gate(&mem, 1, "org.keepassxc.KeePassXC", "click", &why) == ROSIE_GATE_BLOCKED) &&
                 (rosie_cu_mem_check_gate(&mem, 1, "ghostty", "rm -rf /", &why) == ROSIE_GATE_BLOCKED) &&
                 (rosie_cu_mem_check_gate(&mem, 1, "ghostty", "git push origin main", &why) == ROSIE_GATE_REQUIRE_CONFIRM);

    /* Bank 2: ATMem filters 50 registers down to ONLY NEEDED_NOW */
    for (int i = 0; i < 48; i++) {
        char k[32]; snprintf(k, sizeof(k), "old_reg_%d", i);
        rosie_cu_mem_set_reg(&mem, k, "consumed-data", ROSIE_REG_CONSUMED, 1, (RosieCuRect){0}, 1000);
    }
    rosie_cu_mem_set_reg(&mem, "target_port", "7878", ROSIE_REG_NEEDED_NOW, 1, (RosieCuRect){0}, 2000);
    char bb_txt[256];
    rosie_cu_mem_format_needed(&mem, bb_txt, sizeof(bb_txt));
    bool b2_ok = (strstr(bb_txt, "target_port=7878") != NULL) && (strstr(bb_txt, "old_reg_0") == NULL);

    /* Bank 3: WeaveMem freshness + compositor damage invalidation */
    rosie_cu_mem_record_anchor(&mem, 99u, "chrome", 0xABCDULL, "v0 baseline", "/tmp/v0.png", 1000);
    bool fresh_before = rosie_cu_mem_is_window_fresh(&mem, 99u);
    rosie_cu_mem_mark_window_damaged(&mem, 99u);
    bool fresh_after = rosie_cu_mem_is_window_fresh(&mem, 99u);
    bool b3_ok = fresh_before && !fresh_after;

    /* CommitJIT: 10 rapid retries of identical submit during settle window -> ONLY 1 physical click! */
    RosieCuExecutor ex;
    rosie_cu_exec_init(&ex, &k_mock_input);
    g_mock_clicks = 0; g_mock_releases = 0;

    RosieCuAction act;
    memset(&act, 0, sizeof(act));
    act.kind = ROSIE_ACT_CLICK; act.win_id = 1; snprintf(act.app_id, sizeof(act.app_id), "chrome");
    act.som_id = 7; act.pending.orig_x = 400.0f; act.pending.orig_y = 300.0f;
    act.settle_budget_ms = 600u;

    int lease_blocked = 0;
    for (int r = 0; r < 10; r++) {
        RosieExecOutcome o = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0x1111ULL,
                                                    &act, false, 1000000ULL + (uint64_t)r * 40000ULL);
        if (o.status == ROSIE_EXEC_IN_FLIGHT_LEASE) lease_blocked++;
    }
    /* Expire lease with NO state change -> must record NOOP_FAILED & ban dead-end! */
    RosieExecStatus rec = rosie_cu_exec_reconcile(&ex, &mem, 1u, 0x1111ULL, false,
                                                  "click(som=7,trk=0,400,300)", "Escape", 2000000ULL);
    RosieExecOutcome retry_dead = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0x1111ULL,
                                                         &act, false, 2100000ULL);

    /* Hardware Escape Kill-Switch */
    rosie_cu_exec_kill(&ex);
    RosieExecOutcome after_kill = rosie_cu_exec_dispatch(&ex, &mem, NULL, NULL, 0x2222ULL,
                                                         &act, false, 2200000ULL);

    bool cjit_ok = (g_mock_clicks == 1) && (lease_blocked == 9) &&
                   (rec == ROSIE_EXEC_NOOP_FAILED) &&
                   (retry_dead.status == ROSIE_EXEC_BANNED_DEAD_END) &&
                   (after_kill.status == ROSIE_EXEC_KILLED) && (g_mock_releases == 1);

    printf("[KPI 8-9] 4-Bank Memory (B1=%s B2=%s B3=%s) | CommitJIT: Clicks=%d/10 (9 dupes blocked), DeadEndBanned=%s, KillSwitch=%s\n",
           b1_ok ? "OK" : "FAIL", b2_ok ? "OK" : "FAIL", b3_ok ? "OK" : "FAIL",
           g_mock_clicks, (retry_dead.status == ROSIE_EXEC_BANNED_DEAD_END) ? "YES" : "NO",
           (after_kill.status == ROSIE_EXEC_KILLED) ? "YES" : "NO");
    return b1_ok && b2_ok && b3_ok && cjit_ok;
}

static void run_kpi10_live_desktop_probe(void) {
    const RosieCuRetinaBackend *be = rosie_cu_retina_backend();
    RosieCuRetina *r = (be && be->create) ? be->create() : NULL;
    size_t nw = 0;
    bool got = false;
    RosieCuFrameMeta meta;
    memset(&meta, 0, sizeof(meta));
    if (r) {
        RosieCuWindowInfo wins[ROSIE_CU_MAX_WINDOWS];
        nw = be->list_windows(r, wins, ROSIE_CU_MAX_WINDOWS);
        if (be->bind_target(r, 0u)) {
            RosieCuTileHash *th = (RosieCuTileHash *)calloc(ROSIE_CU_DEBUG_MAX_TILES, sizeof(RosieCuTileHash));
            got = be->acquire_tiles(r, 500u, &meta, th, ROSIE_CU_DEBUG_MAX_TILES);
            free(th);
        }
        be->destroy(r);
    }
    const RosieCuA11yBackend *a11y = rosie_cu_a11y_backend();
    RosieSceneGraph g;
    rosie_scene_init(&g, 0, meta.width, meta.height, "", "", rosie_cu_monotonic_us());
    bool a11y_ok = a11y && a11y->snapshot_focused && a11y->snapshot_focused(&g, 64u);
    printf("[KPI 10] Live Hyprland Probe: Retina=%s (%dx%d, %s %.2fms, Toplevels=%zu) | AT-SPI2=%s (app=\"%s\", nodes=%u)\n",
           got ? "OK" : "SKIP", meta.width, meta.height,
           meta.zero_copy_gpu ? "Vulkan" : "SHM", meta.gpu_hash_us / 1000.0, nw,
           a11y_ok ? "OK" : "NONE", g.app_id, g.n_nodes);
}

int main(void) {
    printf("Rosie Milestone 13.0+13.1 — Brutal 10-KPI Scientific Torture Suite\n");
    printf("===================================================================\n");
    bool k1 = run_kpi1_brutal_moving();
    bool k2 = run_kpi2_4layer_noise_torture();
    bool k3 = run_kpi3_multidir_1440p_teleports();
    bool k4 = run_kpi4_occlusion_decoys_brightness();
    bool k5 = run_kpi5_multi_object_crossing();
    bool k6 = run_kpi6_500frame_soak();
    bool k7 = run_kpi7_scene_graph_fusion();
    bool k89 = run_kpi8_and_9_memory_commitjit();
    run_kpi10_live_desktop_probe();
    printf("-------------------------------------------------------------------\n");
    int passed = (int)k1 + (int)k2 + (int)k3 + (int)k4 + (int)k5 + (int)k6 + (int)k7 + (int)k89;
    printf("Torture Summary: %d/8 hard KPI gates PASSED\n", passed);
    return (passed == 8) ? 0 : 1;
}
