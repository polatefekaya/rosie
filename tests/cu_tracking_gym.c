/* Rosie Tracking Gym — Scientific 5-KPI Benchmark Harness (Phase 13.0d).
 *
 * Measures exact hard numbers on all 5 Phase 13.0 Exit KPIs:
 *   KPI 1: Moving Target Click Retargeting (300 px/s, 800 ms simulated LLM latency)
 *   KPI 2: Spinner + 60 FPS Video + Blinking Cursor Immunity (0 false semantic wakes)
 *   KPI 3: 2560x1440 Scroll Teleport (-320 px) + Panoramic Virtual Canvas (< 1 ms tiles)
 *   KPI 4: 100% Heavy Occlusion (2.0 s popup) -> Tier-3 Re-ID Recovery (< 50 ms)
 *   KPI 5: Vulkan Compute 1440p Tile Hash Shader vs CPU Latency & Live Retina Probe
 */
#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_reid.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_os_services.h"
#include "cu/retina_vk.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);

static void draw_textured_button(uint8_t *rgba, int32_t w, int32_t h,
                                 int32_t bx, int32_t by, int32_t bw, int32_t bh) {
    for (int32_t y = by; y < by + bh; y++) {
        if (y < 0 || y >= h) continue;
        for (int32_t x = bx; x < bx + bw; x++) {
            if (x < 0 || x >= w) continue;
            int32_t lx = x - bx, ly = y - by;
            uint8_t r = 227, g = 87, b = 110;
            if (lx < 3 || lx >= bw - 3 || ly < 3 || ly >= bh - 3) {
                r = 250; g = 240; b = 244;
            } else if (((lx / 7 + ly / 7) & 1) == 0 && lx > 8 && lx < bw - 8 && ly > 6 && ly < bh - 6) {
                r = 45; g = 215; b = 185;
            } else if (ly == bh / 2) {
                r = 255; g = 255; b = 255;
            }
            uint8_t *p = rgba + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = r; p[1] = g; p[2] = b; p[3] = 255;
        }
    }
}

static bool run_kpi1_moving_retarget(void) {
    const int32_t W = 1280, H = 720, stride = W * 4;
    const int32_t cols = W / 32, rows = (H + 31) / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *prev = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    uint8_t *curr = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));

    int naive_hits = 0, chrono_hits = 0;
    double err_sum = 0.0;
    const int trials = 20;
    const int32_t bw = 72, bh = 38;

    for (int tr = 0; tr < trials; tr++) {
        RosieCuTileEngine eng;
        rosie_cu_tiles_init(&eng, W, H);
        RosieCuTracker trk;
        rosie_cu_tracker_init(&trk);

        float x = 80.0f + (float)(tr * 15);
        float y = 120.0f + (float)((tr % 5) * 80);
        float vx = 300.0f; /* 300 px/s */
        float vy = (tr % 2 == 0) ? 45.0f : -35.0f;

        memset(prev, 20, (size_t)stride * (size_t)H);
        draw_textured_button(prev, W, H, (int32_t)x, (int32_t)y, bw, bh);
        uint64_t t_obs = 1000000ULL;
        RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = t_obs, .width = W, .height = H,
                                  .grid_cols = cols, .grid_rows = rows };
        rosie_cu_tiles_hash_rgba(prev, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

        uint32_t tid = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ (int32_t)x, (int32_t)y, bw, bh },
                                                   prev, W, H, stride, t_obs, 0ULL);
        RosieCuPendingAction pa;
        memset(&pa, 0, sizeof(pa));
        pa.track_id = tid;
        pa.t_obs_us = t_obs;
        pa.orig_x = x + bw * 0.5f;
        pa.orig_y = y + bh * 0.5f;

        /* 24 frames @ 30 Hz = 800 ms simulated LLM deliberation delay */
        for (int f = 1; f <= 24; f++) {
            float dt = 1.0f / 30.0f;
            x += vx * dt;
            y += vy * dt;
            memset(curr, 20, (size_t)stride * (size_t)H);
            draw_textured_button(curr, W, H, (int32_t)x, (int32_t)y, bw, bh);
            meta.frame_seq = (uint64_t)(f + 1);
            meta.timestamp_us = t_obs + (uint64_t)f * 33333ULL;
            rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
            rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
            rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
            memcpy(prev, curr, (size_t)stride * (size_t)H);
        }

        /* Ground truth box at t_act */
        float gt_cx = x + bw * 0.5f, gt_cy = y + bh * 0.5f;
        if (pa.orig_x >= x && pa.orig_x <= x + bw && pa.orig_y >= y && pa.orig_y <= y + bh) {
            naive_hits++;
        }
        RosieCuRetargetResult rr = rosie_cu_retarget_action(&trk, &eng, &pa, meta.timestamp_us, 0.0f);
        if (rr.decision == ROSIE_RETARGET_UPDATE &&
            rr.out_x >= x && rr.out_x <= x + bw && rr.out_y >= y && rr.out_y <= y + bh) {
            chrono_hits++;
            err_sum += hypot((double)(rr.out_x - gt_cx), (double)(rr.out_y - gt_cy));
        }
        rosie_cu_tiles_free(&eng);
    }

    free(th); free(curr); free(prev);
    double hit_pct = 100.0 * (double)chrono_hits / (double)trials;
    double mean_err = chrono_hits ? (err_sum / (double)chrono_hits) : 999.0;
    printf("[KPI 1] Moving Target (300px/s, 800ms LLM delay): Naive=%d/%d (%.0f%%) -> Chronotope=%d/%d (%.1f%%, err=%.2fpx)\n",
           naive_hits, trials, 100.0 * naive_hits / trials, chrono_hits, trials, hit_pct, mean_err);
    return hit_pct >= 98.0;
}

static bool run_kpi2_animation_immunity(void) {
    const int32_t W = 640, H = 480, stride = W * 4;
    const int32_t cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *buf = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);

    uint32_t false_semantic = 0;
    uint32_t seed = 1337u;
    RosieCuFrameMeta meta = { .width = W, .height = H, .grid_cols = cols, .grid_rows = rows };

    /* 120 frames @ 30 Hz = 4.0 seconds of continuous spinner + cursor + 30fps random video */
    for (int f = 0; f < 120; f++) {
        memset(buf, 16, (size_t)stride * (size_t)H);
        /* 1. 8-frame looping spinner at tile (1, 1) */
        int sp = f % 8;
        draw_textured_button(buf, W, H, 34 + (sp % 4) * 2, 34 + (sp / 4) * 2, 16, 16);
        /* 2. 1 Hz blinking cursor at tile (1, 5) */
        if ((f / 15) % 2 == 0) {
            draw_textured_button(buf, W, H, 36, 164, 8, 22);
        }
        /* 3. High-entropy continuous video box at (320..512, 64..224) */
        for (int32_t y = 64; y < 224; y += 2) {
            for (int32_t x = 320; x < 512; x += 2) {
                seed = seed * 1664525u + 1013904223u;
                uint8_t *p = buf + ((size_t)y * (size_t)W + (size_t)x) * 4u;
                p[0] = (uint8_t)(seed >> 24);
                p[1] = (uint8_t)(seed >> 16);
                p[2] = (uint8_t)(seed >> 8);
                p[3] = 255;
            }
        }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = 1000000ULL + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(buf, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        if (f >= 50 && eng.n_semantic > 0u) false_semantic += eng.n_semantic;
    }

    uint32_t muted_cyclic = eng.n_cyclic;
    uint32_t masked_media = eng.n_media;

    /* Now pop open a real static modal at (64..224, 288..384) and hold quiet for 350ms */
    bool modal_detected = false;
    for (int f = 120; f < 138; f++) {
        memset(buf, 16, (size_t)stride * (size_t)H);
        draw_textured_button(buf, W, H, 64, 288, 160, 96);
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = 1000000ULL + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(buf, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        if (eng.n_semantic > 0u) modal_detected = true;
    }

    rosie_cu_tiles_free(&eng);
    free(th); free(buf);
    printf("[KPI 2] Animation Immunity: FalseWakes=%u (CyclicMuted=%u, MediaMasked=%u), RealModalDetected=%s\n",
           false_semantic, muted_cyclic, masked_media, modal_detected ? "YES" : "NO");
    return (false_semantic == 0u && muted_cyclic >= 1u && masked_media >= 10u && modal_detected);
}

static bool run_kpi3_1440p_scroll_and_gpu(void) {
    const int32_t W = 2560, H = 1440, stride = W * 4;
    const int32_t cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *f0 = (uint8_t *)malloc((size_t)stride * (size_t)H);
    uint8_t *f1 = (uint8_t *)malloc((size_t)stride * (size_t)H);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));

    for (int32_t y = 0; y < H; y++) {
        uint32_t row_id = (uint32_t)(y / 32);
        for (int32_t x = 0; x < W; x++) {
            uint32_t col_id = (uint32_t)(x / 32);
            uint8_t *p = f0 + ((size_t)y * (size_t)W + (size_t)x) * 4u;
            /* Mix realistic unique text/UI tiles alongside repeating sidebar borders (col < 4) */
            uint32_t h = (col_id < 4u)
                         ? ((uint32_t)(x & 31) * 7u + (uint32_t)(y & 31) * 13u)
                         : ((row_id * 2654435761u ^ col_id * 2246822519u) + (uint32_t)(x & 31) * 9u + (uint32_t)(y & 31) * 17u);
            p[0] = (uint8_t)(24 + (h & 0xBFu));
            p[1] = (uint8_t)(32 + ((h >> 6) & 0xAFu));
            p[2] = (uint8_t)(48 + ((h >> 12) & 0x9Fu));
            p[3] = 255;
        }
    }
    /* Single-frame -320 px (-10 tile) upward scroll teleport */
    memcpy(f1, f0 + (size_t)320 * (size_t)stride, (size_t)(H - 320) * (size_t)stride);
    memset(f1 + (size_t)(H - 320) * (size_t)stride, 30, (size_t)320 * (size_t)stride);

    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = 1000000ULL, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };

    /* Benchmark Vulkan Compute shader on real 2560x1440 frame if available! */
    RosieCuVk *vk = rosie_cu_vk_create();
    double gpu_us = 0.0;
    bool gpu_ok = false;
    if (vk) {
        /* Warmup + measure */
        rosie_cu_vk_hash_frame(vk, f0, W, H, stride, false, th, n_tiles, &gpu_us);
        gpu_ok = rosie_cu_vk_hash_frame(vk, f0, W, H, stride, false, th, n_tiles, &gpu_us);
    }
    if (!gpu_ok) {
        rosie_cu_tiles_hash_rgba(f0, W, H, stride, NULL, 0u, th, n_tiles);
    }
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

    meta.frame_seq = 2; meta.timestamp_us = 1033333ULL;
    if (gpu_ok) {
        rosie_cu_vk_hash_frame(vk, f1, W, H, stride, false, th, n_tiles, &gpu_us);
    } else {
        rosie_cu_tiles_hash_rgba(f1, W, H, stride, NULL, 0u, th, n_tiles);
    }
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);

    bool ok = eng.scroll_detected && eng.scroll_dy_px == -320 && eng.pano_count > 0u;
    printf("[KPI 3] 2560x1440 Scroll Teleport (-320px): Detected=%s (dy=%dpx, conf=%.2f, pano=%u) | TileEngine=%.3fms | VulkanGPU=%s (%.3fms)\n",
           eng.scroll_detected ? "YES" : "NO", eng.scroll_dy_px, eng.scroll_confidence,
           eng.pano_count, eng.process_us / 1000.0, gpu_ok ? "YES" : "CPU-only", gpu_us / 1000.0);

    rosie_cu_vk_destroy(vk);
    rosie_cu_tiles_free(&eng);
    free(th); free(f1); free(f0);
    return ok && eng.process_us < 2500.0;
}

static bool run_kpi4_heavy_occlusion_reid(void) {
    const int32_t W = 640, H = 480, stride = W * 4;
    const int32_t cols = W / 32, rows = H / 32;
    const size_t n_tiles = (size_t)cols * (size_t)rows;
    uint8_t *prev = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    uint8_t *curr = (uint8_t *)calloc((size_t)stride * (size_t)H, 1u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(n_tiles, sizeof(RosieCuTileHash));
    RosieCuTileEngine eng;
    rosie_cu_tiles_init(&eng, W, H);
    RosieCuTracker trk;
    rosie_cu_tracker_init(&trk);

    memset(prev, 18, (size_t)stride * (size_t)H);
    draw_textured_button(prev, W, H, 180, 180, 80, 44);
    uint64_t t_us = 1000000ULL;
    RosieCuFrameMeta meta = { .frame_seq = 1, .timestamp_us = t_us, .width = W, .height = H,
                              .grid_cols = cols, .grid_rows = rows };
    rosie_cu_tiles_hash_rgba(prev, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    uint32_t tid = rosie_cu_tracker_pin_target(&trk, (RosieCuRect){ 180, 180, 80, 44 },
                                               prev, W, H, stride, t_us, 0ULL);

    /* 60 frames (2.0 s) of 100% opaque popup occlusion */
    bool stayed_occluded = true;
    for (int f = 1; f <= 60; f++) {
        memset(curr, 18, (size_t)stride * (size_t)H);
        for (int32_t y = 120; y < 320; y++) {
            for (int32_t x = 120; x < 380; x++) {
                uint8_t *p = curr + ((size_t)y * (size_t)W + (size_t)x) * 4u;
                p[0] = 30; p[1] = 34; p[2] = 44; p[3] = 255;
            }
        }
        meta.frame_seq = (uint64_t)(f + 1);
        meta.timestamp_us = t_us + (uint64_t)f * 33333ULL;
        rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
        rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
        rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
        const RosieCuTrack *t = rosie_cu_tracker_find(&trk, tid);
        if (!t || t->state != ROSIE_TRACK_OCCLUDED) stayed_occluded = false;
        memcpy(prev, curr, (size_t)stride * (size_t)H);
    }

    /* Popup disappears and button shifted (+28, +14) px -> measure Tier-3 Re-ID recovery time! */
    memset(curr, 18, (size_t)stride * (size_t)H);
    draw_textured_button(curr, W, H, 208, 194, 80, 44);
    meta.frame_seq = 62;
    meta.timestamp_us = t_us + 61ULL * 33333ULL;
    rosie_cu_tiles_hash_rgba(curr, W, H, stride, NULL, 0u, th, n_tiles);
    rosie_cu_tiles_update(&eng, &meta, th, n_tiles);
    uint64_t r0 = rosie_cu_monotonic_us();
    rosie_cu_tracker_step(&trk, &eng, prev, curr, stride, meta.timestamp_us);
    double reid_ms = (double)(rosie_cu_monotonic_us() - r0) / 1000.0;

    const RosieCuTrack *rec = rosie_cu_tracker_find(&trk, tid);
    bool recovered = rec && rec->state == ROSIE_TRACK_ACTIVE && rec->tier == ROSIE_TIER_REID &&
                     fabsf(rec->cx - 248.0f) < 6.0f && fabsf(rec->cy - 216.0f) < 6.0f;

    rosie_cu_tiles_free(&eng);
    free(th); free(curr); free(prev);
    printf("[KPI 4] 2.0s Heavy Occlusion -> Tier-3 Re-ID: StayedOccluded=%s, Recovered=%s (%.2fms, err=%.1fpx)\n",
           stayed_occluded ? "YES" : "NO", recovered ? "YES" : "NO", reid_ms,
           rec ? hypotf(rec->cx - 248.0f, rec->cy - 216.0f) : 999.0f);
    return stayed_occluded && recovered && reid_ms < 50.0;
}

static void run_kpi5_live_wayland_probe(void) {
    const RosieCuRetinaBackend *be = rosie_cu_retina_backend();
    if (!be || !be->create) return;
    RosieCuRetina *r = be->create();
    if (!r) {
        printf("[KPI 5] Live Wayland Retina: skipped (no Wayland display or ext-image-copy-capture)\n");
        return;
    }
    RosieCuWindowInfo wins[ROSIE_CU_MAX_WINDOWS];
    size_t nw = be->list_windows(r, wins, ROSIE_CU_MAX_WINDOWS);
    bool bound = be->bind_target(r, 0u);
    RosieCuTileHash *th = (RosieCuTileHash *)calloc(ROSIE_CU_DEBUG_MAX_TILES, sizeof(RosieCuTileHash));
    RosieCuFrameMeta meta;
    bool got = bound && be->acquire_tiles(r, 500u, &meta, th, ROSIE_CU_DEBUG_MAX_TILES);
    printf("[KPI 5] Live Wayland Retina (%s): Toplevels=%zu, Capture=%s (%dx%d, %s %.2fms)\n",
           be->name, nw, got ? "OK" : "FAIL",
           got ? meta.width : 0, got ? meta.height : 0,
           (got && meta.zero_copy_gpu) ? "Vulkan" : "SHM",
           got ? meta.gpu_hash_us / 1000.0 : 0.0);
    free(th);
    be->destroy(r);
}

int main(void) {
    printf("Rosie Milestone 13.0 — Scientific Tracking Gym Benchmark\n");
    printf("========================================================\n");
    bool k1 = run_kpi1_moving_retarget();
    bool k2 = run_kpi2_animation_immunity();
    bool k3 = run_kpi3_1440p_scroll_and_gpu();
    bool k4 = run_kpi4_heavy_occlusion_reid();
    run_kpi5_live_wayland_probe();
    printf("--------------------------------------------------------\n");
    printf("KPI Summary: %d/4 core gates PASSED\n", (int)k1 + (int)k2 + (int)k3 + (int)k4);
    return (k1 && k2 && k3 && k4) ? 0 : 1;
}
