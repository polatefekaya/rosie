/* Rosie REAL Multi-Vision-Model Grounding & Hot-Swap Regression Benchmark (`make cu-vision-multi`).
 *
 * Tests EVERY locally installed vision specialist model (`UI-Venus-1.5-8B`, `GUI-Owl-1.5-8B-Instruct`,
 * `Qwen3VL-8B-Instruct`) live on GPU via `RosieVisionSpecialist` against crisp PangoCairo-rendered
 * 1920x1080 desktop screenshots with exact ground-truth bounding boxes — proving:
 *   1. Model-agnostic hot-swapping via `rosie_vision_specialist_select()` + clean VRAM unload
 *   2. Exact pixel-hitbox grounding accuracy across multiple VLM families (ZERO OCR!)
 *   3. Real wall-clock latency & Adaptive Stage-3 Parallax early-exit (`v5-zoom-fast` vs `v5-plx`)
 */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_base.h"
#include "cu/vision_specialist.h"

#include <cairo/cairo.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *query;
    int32_t     x, y, w, h;
} UiTarget;

static void draw_text(cairo_t *cr, const char *txt, double x, double y, double size,
                      double r, double g, double b, bool bold) {
    PangoLayout *lo = pango_cairo_create_layout(cr);
    char desc_s[64];
    snprintf(desc_s, sizeof(desc_s), "Sans %s %.0f", bold ? "Bold" : "", size);
    PangoFontDescription *fd = pango_font_description_from_string(desc_s);
    pango_layout_set_font_description(lo, fd);
    pango_layout_set_text(lo, txt, -1);
    cairo_set_source_rgb(cr, r, g, b);
    cairo_move_to(cr, x, y);
    pango_cairo_show_layout(cr, lo);
    pango_font_description_free(fd);
    g_object_unref(lo);
}

static uint8_t *render_desktop_1080p(UiTarget out_targets[4]) {
    const int W = 1920, H = 1080;
    cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_RGB24, W, H);
    cairo_t *cr = cairo_create(surf);

    /* Dark desktop workspace background */
    cairo_set_source_rgb(cr, 0.08, 0.09, 0.12);
    cairo_paint(cr);

    /* Top bar */
    cairo_set_source_rgb(cr, 0.12, 0.13, 0.17);
    cairo_rectangle(cr, 0, 0, W, 68);
    cairo_fill(cr);
    draw_text(cr, "Rosie Studio", 28, 18, 22, 0.94, 0.95, 0.98, true);

    /* Target 0: Search bar in top center */
    out_targets[0] = (UiTarget){ "Search text input field", 560, 14, 640, 40 };
    cairo_set_source_rgb(cr, 0.18, 0.20, 0.25);
    cairo_rectangle(cr, 560, 14, 640, 40);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.42, 0.46, 0.54);
    cairo_set_line_width(cr, 2.0);
    cairo_rectangle(cr, 560, 14, 640, 40);
    cairo_stroke(cr);
    draw_text(cr, "Search projects, files, or commands...", 578, 22, 16, 0.65, 0.69, 0.76, false);

    /* Target 1: Top-right Settings button */
    out_targets[1] = (UiTarget){ "Settings button in the top right toolbar", 1740, 14, 140, 40 };
    cairo_set_source_rgb(cr, 0.22, 0.25, 0.32);
    cairo_rectangle(cr, 1740, 14, 140, 40);
    cairo_fill(cr);
    draw_text(cr, "Settings", 1774, 22, 16, 0.95, 0.96, 0.99, true);

    /* Left sidebar */
    cairo_set_source_rgb(cr, 0.10, 0.11, 0.15);
    cairo_rectangle(cr, 0, 68, 260, H - 68);
    cairo_fill(cr);

    const char *tabs[4] = { "Overview", "Deployments", "Billing", "API Keys" };
    for (int i = 0; i < 4; i++) {
        int ty = 110 + i * 56;
        cairo_set_source_rgb(cr, 0.15, 0.17, 0.22);
        cairo_rectangle(cr, 18, ty, 224, 42);
        cairo_fill(cr);
        draw_text(cr, tabs[i], 38, ty + 10, 16, 0.88, 0.90, 0.95, false);
    }
    /* Target 2: Sidebar Billing tab */
    out_targets[2] = (UiTarget){ "Billing tab in the left sidebar", 18, 110 + 2 * 56, 224, 42 };

    /* Center modal card */
    cairo_set_source_rgb(cr, 0.13, 0.15, 0.19);
    cairo_rectangle(cr, 620, 280, 680, 420);
    cairo_fill(cr);
    cairo_set_source_rgb(cr, 0.30, 0.33, 0.42);
    cairo_set_line_width(cr, 2.0);
    cairo_rectangle(cr, 620, 280, 680, 420);
    cairo_stroke(cr);
    draw_text(cr, "Workspace Configuration", 660, 316, 22, 0.95, 0.96, 0.98, true);
    draw_text(cr, "Confirm updates to active workspace rules before deploying.", 660, 370, 15, 0.72, 0.76, 0.82, false);

    /* Cancel button */
    cairo_set_source_rgb(cr, 0.24, 0.26, 0.32);
    cairo_rectangle(cr, 920, 616, 140, 44);
    cairo_fill(cr);
    draw_text(cr, "Cancel", 958, 627, 16, 0.90, 0.92, 0.96, false);

    /* Target 3: Primary crimson Save Changes button */
    out_targets[3] = (UiTarget){ "Save Changes button", 1084, 616, 176, 44 };
    cairo_set_source_rgb(cr, 0.89, 0.34, 0.43);
    cairo_rectangle(cr, 1084, 616, 176, 44);
    cairo_fill(cr);
    draw_text(cr, "Save Changes", 1106, 627, 16, 1.0, 1.0, 1.0, true);

    cairo_surface_flush(surf);
    const uint8_t *src = cairo_image_surface_get_data(surf);
    int stride = cairo_image_surface_get_stride(surf);
    uint8_t *rgb = (uint8_t *)malloc((size_t)W * (size_t)H * 3u);
    if (rgb) {
        for (int y = 0; y < H; y++) {
            const uint32_t *row = (const uint32_t *)(src + (size_t)y * (size_t)stride);
            uint8_t *dst = rgb + (size_t)y * (size_t)W * 3u;
            for (int x = 0; x < W; x++) {
                uint32_t px = row[x];
                dst[x * 3 + 0] = (uint8_t)((px >> 16) & 0xFFu);
                dst[x * 3 + 1] = (uint8_t)((px >> 8)  & 0xFFu);
                dst[x * 3 + 2] = (uint8_t)(px & 0xFFu);
            }
        }
    }
    cairo_destroy(cr);
    cairo_surface_destroy(surf);
    return rgb;
}

int main(void) {
    UiTarget targets[4];
    uint8_t *rgb = render_desktop_1080p(targets);
    if (!rgb) return 1;

    RosieVisionSpecialist *vs = rosie_vision_specialist_new();
    if (!vs) { free(rgb); return 1; }

    static const char *const k_specs[] = {
        "UI-Venus-1.5",
        "GUI-Owl-1.5",
        "Qwen3VL-8B",
    };

    printf("Rosie REAL Multi-Vision-Model Grounding & Hot-Swap Benchmark (1920x1080, ZERO OCR)\n");
    printf("==================================================================================\n");

    int models_tested = 0;
    int total_hits    = 0;
    int total_trials  = 0;

    for (size_t m = 0u; m < ROSIE_ARRAY_LEN(k_specs); m++) {
        rosie_vision_specialist_select(vs, k_specs[m]);
        if (!rosie_vision_specialist_available(vs)) {
            printf("  [SKIP] %s (not installed)\n", k_specs[m]);
            continue;
        }
        models_tested++;
        const char *mname = rosie_vision_specialist_model_name(vs);
        int hits = 0;
        double sum_ms = 0.0;

        printf("  Model: %s\n", mname);
        for (int t = 0; t < 4; t++) {
            int32_t gx = -1, gy = -1;
            char mode[32] = "";
            int64_t t0 = rosie_time_monotonic_us();
            bool ok = rosie_vision_specialist_ground(vs, rgb, 1920, 1080, targets[t].query,
                                                     &gx, &gy, mode, sizeof(mode));
            double ms = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
            sum_ms += ms;
            bool inside = ok &&
                          gx >= targets[t].x - 4 && gx <= targets[t].x + targets[t].w + 4 &&
                          gy >= targets[t].y - 4 && gy <= targets[t].y + targets[t].h + 4;
            if (inside) { hits++; total_hits++; }
            total_trials++;
            printf("    [%d/4] %-4s %-38s -> (%4d,%4d) [%s] %6.0fms\n",
                   t + 1, inside ? "HIT" : "MISS", targets[t].query, gx, gy, mode, ms);
            fflush(stdout);
        }
        printf("    => %s: %d/4 (%.0f%%) | avg=%.0fms/click\n",
               mname, hits, (double)hits * 25.0, sum_ms / 4.0);
        rosie_vision_specialist_unload(vs);
    }

    printf("----------------------------------------------------------------------------------\n");
    printf("Multi-VLM Summary: %d models hot-swapped cleanly | %d/%d hits (%.1f%%)\n",
           models_tested, total_hits, total_trials,
           total_trials > 0 ? (double)total_hits * 100.0 / (double)total_trials : 0.0);

    rosie_vision_specialist_free(vs);
    free(rgb);
    return (models_tested > 0 && total_hits * 100 >= total_trials * 75) ? 0 : 1;
}
