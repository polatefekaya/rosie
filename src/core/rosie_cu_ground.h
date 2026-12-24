/* Pure C17 Platform-Agnostic Model-Driven Visual Tool-Cortex (v3.1 — Zero Brittle Heuristics).
 *
 * Bitter-Lesson Architecture:
 *   Code owns ONLY universal optical physics & memory tools; the VLM owns 100% of UI semantics.
 *   ZERO hardcoded English keyword lists, ZERO benchmark-specific regexes, ZERO app assumptions.
 *
 * 4 Universal Tools exposed to any Vision Model (`gemma4:e4b`, `Qwen3-VL-8B`, Cloud):
 *   1. Ultrawide 2-Row Optical Folding (`W/H > 2.1`): folds ultrawide monitors (e.g. 3840x1080)
 *      into a distortion-free 1:1 2-row composite (Left half top, Right half bottom) with exact
 *      reversible coordinate mapping for BOTH vision and SceneGraph OCR coordinates.
 *   2. Global High-Res Vision + Language-Agnostic SceneGraph: lets the model freely choose
 *      `{"som": id}` (click text), `{"anchor": id, "dir": "..."}` (zoom 1:1 next to label), or
 *      `{"box_2d": [ymin, xmin, ymax, xmax]}` (visual target / zoom).
 *   3. Adaptive 1:1 Microscope Zoom: skips context-destroying zoom on compact displays (<=1480px)
 *      when Stage 1 already sees native pixels; runs 1-to-2 stage 1:1 square zoom on FHD/4K/5K.
 *   4. Exclusion-Mask Backtracking (`{"absent": true}` inside zoom): dims & red-hatches empty
 *      searched regions on the global view so the model searches elsewhere, and honestly refuses
 *      (`target_absent = true`) only when confirmed absent across two independent views.
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies — portable across Linux, Windows, macOS.
 */
#ifndef ROSIE_CORE_CU_GROUND_H
#define ROSIE_CORE_CU_GROUND_H

#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_GROUND_NONE = 0,
    ROSIE_GROUND_SOM,
    ROSIE_GROUND_ANCHOR,
    ROSIE_GROUND_BOX2D,
    ROSIE_GROUND_XY,
    ROSIE_GROUND_ABSENT
} RosieGroundActKind;

typedef enum {
    ROSIE_DIR_NEAR = 0,
    ROSIE_DIR_LEFT,
    ROSIE_DIR_RIGHT,
    ROSIE_DIR_ABOVE,
    ROSIE_DIR_BELOW
} RosieGroundDir;

typedef struct {
    RosieGroundActKind kind;
    uint32_t           som_id;
    RosieGroundDir     anchor_dir;
    float              y1, x1, y2, x2; /* normalized 0..1000 for BOX2D */
    float              x, y;           /* normalized 0..1000 for XY */
} RosieGroundParsed;

typedef enum {
    ROSIE_GROUND_MODE_FAIL = 0,
    ROSIE_GROUND_MODE_OCR_SOM,
    ROSIE_GROUND_MODE_S1_DIRECT,
    ROSIE_GROUND_MODE_ANCHOR_ZOOM,
    ROSIE_GROUND_MODE_ZOOM_BOX,
    ROSIE_GROUND_MODE_BACKTRACKED,
    ROSIE_GROUND_MODE_ABSENT_REFUSED
} RosieGroundMode;

typedef struct {
    bool            ok;
    bool            target_absent;
    float           px;        /* predicted click X in original screen pixel coordinates */
    float           py;        /* predicted click Y in original screen pixel coordinates */
    RosieGroundMode mode;
    uint32_t        matched_som_id;
    uint32_t        vision_calls;
    uint32_t        backtracks;
} RosieGroundResult;

typedef struct {
    bool    folded;
    int32_t orig_w;
    int32_t orig_h;
    int32_t half_w;
    int32_t right_x0;
    int32_t out_w;
    int32_t out_h;
} RosieFoldGeom;

/* Pluggable Vision Vtable (Dependency Inversion: local libmtmd Gemma 4 | Qwen3-VL | Cloud). */
typedef struct {
    const char *name;
    bool (*ask_vision)(void *ctx,
                       const uint8_t *rgb, int32_t width, int32_t height,
                       const char *sys_prompt, const char *user_prompt,
                       int max_tokens,
                       char *out_buf, size_t out_cap);
    /* Optional 2-image call (Image 1 = global map with ROI outline, Image 2 = 1:1 zoom crop).
     * Eliminates Keyhole Blindness when available; falls back to single-image `ask_vision` if NULL. */
    bool (*ask_vision_pair)(void *ctx,
                            const uint8_t *rgb1, int32_t w1, int32_t h1,
                            const uint8_t *rgb2, int32_t w2, int32_t h2,
                            const char *sys_prompt, const char *user_prompt,
                            int max_tokens,
                            char *out_buf, size_t out_cap);
} RosieCuVisionBackend;

bool rosie_cu_rgb_resize_bilinear(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                  uint8_t *dst_rgb, int32_t dw, int32_t dh);

bool rosie_cu_rgb_crop(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                       RosieCuRect rect, uint8_t *dst_rgb);

/* Tool 1: Fold ultrawide frames (`W/H > 2.1`) into a 2-row near-square composite. */
bool rosie_cu_rgb_fold_ultrawide(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                 uint8_t **out_rgb, RosieFoldGeom *geom_out);

void rosie_cu_fold_map_point(const RosieFoldGeom *geom, float px, float py,
                             int *nx_out, int *ny_out);

void rosie_cu_fold_unmap_norm(const RosieFoldGeom *geom, float nx, float ny,
                              float *orig_px_out, float *orig_py_out);

/* Tool 4 helper: Dim & hatch an already-searched exclusion zone on an RGB buffer. */
void rosie_cu_rgb_dim_rect(uint8_t *rgb, int32_t w, int32_t h, RosieCuRect rect);

/* Context-Preserving Zoom helper: draw a thin ROI outline on a global overview RGB buffer. */
void rosie_cu_rgb_draw_roi_frame(uint8_t *rgb, int32_t w, int32_t h, RosieCuRect rect,
                                 uint8_t r, uint8_t g, uint8_t b, int32_t thickness);

/* Optical Contrast Lens: computes local luminance stddev; if low-contrast (e.g. dark-on-dark
 * CAD/IDE monochrome icons, stddev < 28), applies clean percentile stretch + subtle sharpening.
 * Returns true if enhancement was applied, false if patch already had healthy contrast. */
bool rosie_cu_rgb_contrast_lens(uint8_t *rgb, int32_t w, int32_t h);

/* 3-Scale Geometric Consensus: fuse Global (P0) + 1:1 Context Zoom (P1) + Shifted Parallax (P2).
 * Returns true if a consensus point was selected; sets `*severe_div_out = true` when all views
 * diverge sharply (indicating a hallucination / empty crop that should trigger backtracking). */
bool rosie_cu_ground_fuse_3scale(float p0x, float p0y, bool has_p0,
                                 float p1x, float p1y,
                                 float p2x, float p2y, bool has_p2,
                                 float *out_x, float *out_y,
                                 bool *severe_div_out);

RosieCuRect rosie_cu_ground_clamp_square(int32_t W, int32_t H, float cx, float cy, int32_t side);

/* 2-Hop Landmark-to-Target Spatial Crop: computes a directionally-biased square ROI around a
 * reference landmark `(lx, ly)` so BOTH the landmark and the neighboring target stay inside the crop. */
RosieCuRect rosie_cu_ground_directional_roi(int32_t W, int32_t H, float lx, float ly,
                                            RosieGroundDir dir, int32_t side);

/* Language-agnostic lexical SceneGraph ranker (ZERO English action keyword lists). */
size_t rosie_cu_ground_rank_scene(const RosieSceneGraph *scene, const char *instruction,
                                  uint32_t *node_indices_out, size_t max_out);

bool rosie_cu_ground_parse_response(const char *raw_text, RosieGroundParsed *out);

RosieGroundResult rosie_cu_ground_run(const RosieCuVisionBackend *vision, void *vision_ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const RosieSceneGraph *scene, const char *instruction);

const char *rosie_cu_ground_mode_name(RosieGroundMode mode);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_GROUND_H */
