/* Pure C17 Platform-Agnostic Visual Grounding & Iterative 1:1 Square Zoom Engine.
 *
 * Implements Rosie's empirically validated zero-cheat grounding pipeline in portable C17:
 *   1. Square-Calibrated High-Res Vision Resampling (eliminates non-square libmtmd Y-axis
 *      compression on 16:9 / 21:9 / 5K displays while using 100% of Gemma 4's vision budget).
 *   2. Lexical + Quoted-Phrase SceneGraph Ranking (ranks OCR + A11y nodes against any NL query).
 *   3. Modality-Aware Spatial Router:
 *        - Direct OCR/A11y Set-of-Mark hit (`{"som": id}`) with relative-target guard
 *        - Anchor-Guided 1:1 Square Zoom (`{"anchor": id, "dir": "..."}`)
 *        - Coarse-to-Fine 4K/5K Iterative Square Zoom Cascade (`ScreenSeekeR`-style)
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies — works identically on Linux, Windows, macOS.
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
    ROSIE_GROUND_XY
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
    ROSIE_GROUND_MODE_ANCHOR_ZOOM,
    ROSIE_GROUND_MODE_ZOOM_BOX,
    ROSIE_GROUND_MODE_S1_FALLBACK
} RosieGroundMode;

typedef struct {
    bool            ok;
    float           px;        /* predicted click X in original screen pixel coordinates */
    float           py;        /* predicted click Y in original screen pixel coordinates */
    RosieGroundMode mode;
    uint32_t        matched_som_id;
    uint32_t        vision_calls;
} RosieGroundResult;

/* Pluggable Vision Vtable (Dependency Inversion: local libmtmd Gemma 4 | remote LAN | Cloud). */
typedef struct {
    const char *name;
    bool (*ask_vision)(void *ctx,
                       const uint8_t *rgb, int32_t width, int32_t height,
                       const char *sys_prompt, const char *user_prompt,
                       int max_tokens,
                       char *out_buf, size_t out_cap);
} RosieCuVisionBackend;

/* Fast pure-C17 bilinear RGB24 resizer (for square-calibrated Gemma 4 vision inputs). */
bool rosie_cu_rgb_resize_bilinear(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                                  uint8_t *dst_rgb, int32_t dw, int32_t dh);

/* Extract a native 1:1 RGB24 crop from `src_rgb`. `rect` must lie within `[0..sw, 0..sh]`. */
bool rosie_cu_rgb_crop(const uint8_t *src_rgb, int32_t sw, int32_t sh,
                       RosieCuRect rect, uint8_t *dst_rgb);

/* Compute a boundary-clamped square crop `[x, y, s, s]` centered near `(cx, cy)`. */
RosieCuRect rosie_cu_ground_clamp_square(int32_t W, int32_t H, float cx, float cy, int32_t side);

/* Rank SceneGraph nodes against `instruction` (quoted phrases + whole words + substrings).
 * Writes up to `max_out` node indices into `node_indices_out` and returns the count. */
size_t rosie_cu_ground_rank_scene(const RosieSceneGraph *scene, const char *instruction,
                                  uint32_t *node_indices_out, size_t max_out);

/* Detect whether `instruction` asks for an icon/control spatially relative to a text label
 * (e.g. "arrow next to 'foo'", "funnel on the right of 'search'", "radio button under 'X'"). */
bool rosie_cu_ground_is_relative_target(const char *instruction, RosieGroundDir *hint_dir_out);

/* Robustly parse `{"som":id}`, `{"anchor":id,"dir":"..."}`, `{"box_2d":[...]}`, or `[y,x,y,x]`. */
bool rosie_cu_ground_parse_response(const char *raw_text, RosieGroundParsed *out);

/* Run Rosie's full multi-stage Square-Calibrated + OCR-Anchor + Iterative 1:1 Zoom Cascade. */
RosieGroundResult rosie_cu_ground_run(const RosieCuVisionBackend *vision, void *vision_ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const RosieSceneGraph *scene, const char *instruction);

const char *rosie_cu_ground_mode_name(RosieGroundMode mode);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_GROUND_H */
