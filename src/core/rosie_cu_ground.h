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
    ROSIE_GROUND_MODE_ABSENT_REFUSED,
    ROSIE_GROUND_MODE_ZOOM_FAST,
    ROSIE_GROUND_MODE_PARALLAX,
    ROSIE_GROUND_MODE_FOVEAL_KV,
    ROSIE_GROUND_MODE_BEAM_2X2,
    ROSIE_GROUND_MODE_ENTROPY_FAST,
    ROSIE_GROUND_MODE_CASCADE_KV,
    ROSIE_GROUND_MODE_CASCADE_OCR,
    ROSIE_GROUND_MODE_QUADRANT_1X1,
    ROSIE_GROUND_MODE_MICRO_ZOOM,
    ROSIE_GROUND_MODE_GEOM_RANGE,
    ROSIE_GROUND_MODE_GEOM_INTERSECT,
    ROSIE_GROUND_MODE_GEOM_CONTAINER,
    ROSIE_GROUND_MODE_PRIOR_EXPAND,
    ROSIE_GROUND_MODE_OCR_ANCHOR
} RosieGroundMode;

/* Universal 4-primitive spatial decomposition (model-driven, ZERO hardcoded regexes). */
typedef enum {
    ROSIE_GEOM_DIRECT = 0,   /* Standard element click */
    ROSIE_GEOM_RANGE,        /* Elongated track/slider/scrollbar + normalized fraction t in [0..1] */
    ROSIE_GEOM_INTERSECTION, /* 2D grid/table/timeline/calendar: X-axis header + Y-axis header */
    ROSIE_GEOM_CONTAINER     /* 2-hop hierarchical pane/window container -> target inside it */
} RosieGeomKind;

/* Optional sub-box target anchor (for corners, autofill handles, resize borders, text edges). */
typedef enum {
    ROSIE_ANCHOR_CENTER = 0,
    ROSIE_ANCHOR_TOP_LEFT,
    ROSIE_ANCHOR_TOP_RIGHT,
    ROSIE_ANCHOR_BOTTOM_LEFT,
    ROSIE_ANCHOR_BOTTOM_RIGHT,
    ROSIE_ANCHOR_LEFT_EDGE,
    ROSIE_ANCHOR_RIGHT_EDGE,
    ROSIE_ANCHOR_TOP_EDGE,
    ROSIE_ANCHOR_BOTTOM_EDGE
} RosieGeomAnchor;

typedef struct {
    RosieGeomKind   kind;
    RosieGeomAnchor anchor;        /* defaults to ROSIE_ANCHOR_CENTER */
    char            primary[160];  /* bar description | x_header | owning container/panel */
    char            secondary[160];/* ""              | y_header | target inside container */
    float           fraction;      /* [0.0..1.0] for ROSIE_GEOM_RANGE */
} RosieGeomPlan;

/* Scored OCR spatial anchor (word/line bounding box + lexical match confidence, 0 MB VRAM). */
typedef struct {
    RosieCuRect rect;
    float       cx;
    float       cy;
    float       score;
    bool        quoted_match;
    char        label[96];
} RosieCuTextAnchor;

/* Model-agnostic pure-C17 configuration for `rosie_cu_ground_multiscale()`. */
typedef struct {
    bool    yx_box_order;       /* true for [ymin,xmin,ymax,xmax] models; false for [x1,y1,x2,y2] */
    int32_t max_stage1_side;    /* 0 = auto (2560px: native 1080p/2.5K, 4x pixels vs 1280px on 4K/5K) */
    bool    raw_single_pass;    /* true = Stage-1 only (for honest same-weight A/B evaluation) */
    bool    enable_entropy_gate;/* white-box coordinate logit entropy/margin gating */
    bool    enable_cascade;     /* post-Stage-2 confidence-verified cascade (zero-regression!) */
    bool    enable_ocr_propose; /* lazy native-res OCR spatial candidate fallback when Stage-2 uncertain */
    bool    enable_ocr_anchor;  /* OCR contradiction cross-check, landmark VISION2 & word-locked micro-zoom */
    bool    enable_4k_quadrants;/* 4K/5K native 1:1 quadrant pyramid on severe Stage-2 uncertainty */
    bool    enable_micro_zoom;  /* 3.5x optical micro-magnification for tiny <=36px controls */
    bool    enable_geom_router; /* universal 4-primitive geometric router (DIRECT/RANGE/INTERSECT/CONTAINER) */
    bool    enable_foveal_kv;   /* persistent Stage-1 global KV + 1:1 foveal crop continuation */
    bool    enable_beam_search; /* experimental 2x2 composite collage tournament */
    bool    enable_backtrack;   /* true = Stage-2 honest absence verification + 1x exclusion retry */
    bool    enable_parallax;    /* true = Stage-3 shifted parallax consensus on tiny/divergent hits */
    bool    enable_prior_expand;/* post-Stage-2 vision-grounded conceptual cue on uncertainty */
} RosieCuGroundSpec;

typedef struct {
    bool            ok;
    bool            target_absent;
    bool            low_confidence; /* true when final Stage-2 entropy remains high (for live hover verify!) */
    float           px;        /* predicted click X in original screen pixel coordinates */
    float           py;        /* predicted click Y in original screen pixel coordinates */
    float           box_x1;    /* predicted element bounding box in screen pixels (0 if point-only) */
    float           box_y1;
    float           box_x2;
    float           box_y2;
    float           alt_px[3]; /* spatially disjoint runner-up candidates for live hover-tooltip verify */
    float           alt_py[3];
    size_t          n_alts;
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

/* Optional white-box logit telemetry from the most recent vision call (-1 = unavailable). */
typedef struct {
    double coord_entropy;     /* mean Shannon entropy (nats) over emitted numeric coord tokens */
    double coord_max_entropy; /* peak Shannon entropy over emitted numeric coord tokens */
    double coord_min_margin;  /* min (p1 - p2) top1-top2 margin over numeric coord tokens */
    size_t coord_tokens;
} RosieCuVisionMeta;

/* Geometry of a 2x2 composite tournament sheet produced by `rosie_cu_rgb_stitch_2x2()`. */
typedef struct {
    size_t      n_tiles;
    int32_t     cell_side;
    int32_t     border;
    int32_t     out_w;
    int32_t     out_h;
    RosieCuRect tile_rects[4];
} RosieStitch2x2Geom;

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
    /* Optional persistent-KV foveal continuation: appends 1:1 crop directly onto Stage-1 global KV. */
    bool (*ask_vision_continue)(void *ctx,
                                const uint8_t *rgb_crop, int32_t w, int32_t h,
                                const char *user_prompt,
                                int max_tokens,
                                char *out_buf, size_t out_cap);
    /* Optional Stage-1 KV multi-peak coordinate proposals (returns count written <= max_proposals). */
    size_t (*ask_vision_proposals)(void *ctx,
                                   size_t max_proposals,
                                   int max_tokens,
                                   char (*out_bufs)[256]);
    /* Optional white-box coordinate logit telemetry from the immediately preceding vision call. */
    bool (*get_last_meta)(void *ctx, RosieCuVisionMeta *meta_out);
    /* Optional generalist-to-specialist visual morphology cue (text-only legacy hook). */
    bool (*expand_visual_prior)(void *ctx,
                                const char *instruction,
                                char *hint_out, size_t hint_cap);
    /* Optional vision-grounded conceptual label cue: inspects compact screenshot + instruction
     * ONLY inside the Post-Stage-2 Cascade when Stage-2 is uncertain/absent (0 ms on confident hits!). */
    bool (*expand_visual_prior_img)(void *ctx,
                                    const uint8_t *rgb, int32_t w, int32_t h,
                                    const char *instruction,
                                    char *hint_out, size_t hint_cap);
    /* Optional model-driven 4-primitive geometric router (DIRECT / RANGE / INTERSECTION / CONTAINER).
     * Receives the universal system prompt + user instruction; writes compact JSON plan. */
    bool (*route_geometry)(void *ctx,
                           const char *sys_prompt,
                           const char *instruction,
                           char *plan_json_out, size_t out_cap);
    /* Optional lazy native-resolution OCR/A11y spatial candidate proposer (0 MB VRAM).
     * Invoked ONLY when Stage-2 on P0 is uncertain; candidates are NEVER clicked blindly —
     * they are fed through standard native VISION2 verification! */
    size_t (*propose_text_candidates)(void *ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const char *instruction,
                                      float *xs_out, float *ys_out, size_t max_out);
    /* Optional rich OCR spatial anchor finder (word rect + lexical score + quoted_match, 0 MB VRAM).
     * Used for spatial contradiction detection, landmark-anchored VISION2, and word-locked micro-zoom. */
    size_t (*find_text_anchors)(void *ctx,
                                const uint8_t *screen_rgb, int32_t W, int32_t H,
                                const char *instruction,
                                RosieCuTextAnchor *anchors_out, size_t max_out);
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

/* Pure-C17 2x2 Composite Contact-Sheet Stitcher for Single-Pass Discriminative Tournaments.
 * Crops 2..4 regions from `screen_rgb`, resizes each to `cell_side x cell_side`, applies optical
 * contrast lens on dark patches, stitches with high-contrast dividers + crisp corner badges A/B/C/D.
 * Caller frees `*out_rgb` with `free()`. */
bool rosie_cu_rgb_stitch_2x2(const uint8_t *screen_rgb, int32_t W, int32_t H,
                             const RosieCuRect *tile_rects, size_t n_tiles,
                             int32_t cell_side, int32_t border,
                             uint8_t **out_rgb, RosieStitch2x2Geom *geom_out);

/* Exact inverse coordinate map from normalized 0..1000 composite coords -> winning tile index & screen px. */
bool rosie_cu_stitch_2x2_unmap(const RosieStitch2x2Geom *geom, float nx, float ny,
                               size_t *tile_idx_out, float *orig_px_out, float *orig_py_out);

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

/* High-precision gate for upfront 4B `ocr-som` fast-path when a dedicated vision specialist exists:
 * returns true ONLY for exact quoted labels, single-word exact labels, or >=2 content-word matches,
 * preventing 1-word partial matches (e.g. "Insert" tab) from hijacking icon clicks! */
bool rosie_cu_ground_should_try_ocr_fastpath(const RosieSceneGraph *scene, const char *instruction);
bool rosie_cu_ground_instruction_needs_vision(const char *instruction);

/* Language-agnostic lexical overlap scorer between a user instruction and a live OS hover tooltip
 * (returns [0.0..1.0], ZERO hardcoded English/app keyword tables). */
float rosie_cu_ground_score_tooltip(const char *instruction, const char *tooltip_text);

/* Universal, 0-VRAM native-resolution OCR spatial anchor finder (word rect + lexical score +
 * quoted-phrase detection; 2x2 overlapping 1:1 tiles on >=2560px). */
size_t rosie_cu_ocr_find_anchors(const RosieCuOcrBackend *ocr_be, RosieCuOcr *ocr,
                                 const uint8_t *screen_rgb, int32_t W, int32_t H,
                                 const char *instruction,
                                 RosieCuTextAnchor *anchors_out, size_t max_out);

/* Thin wrapper returning just deduplicated centers `(x, y)` from `rosie_cu_ocr_find_anchors()`. */
size_t rosie_cu_ocr_propose_candidates(const RosieCuOcrBackend *ocr_be, RosieCuOcr *ocr,
                                       const uint8_t *screen_rgb, int32_t W, int32_t H,
                                       const char *instruction,
                                       float *xs_out, float *ys_out, size_t max_out);

/* Pure-C17 sub-box anchor resolver (center, corners, edges for handles/dividers/autofill). */
bool rosie_cu_ground_apply_anchor(float x1, float y1, float x2, float y2,
                                  RosieGeomAnchor anchor,
                                  float *px_out, float *py_out);

/* Pure-C17 local post-click pixel diff check (returns true if >= 0.5% pixels in patch changed). */
bool rosie_cu_rgb_patch_changed(const uint8_t *before_rgb, const uint8_t *after_rgb,
                                int32_t W, int32_t H, int32_t cx, int32_t cy, int32_t radius,
                                float *diff_ratio_out);

bool rosie_cu_ground_parse_response(const char *raw_text, RosieGroundParsed *out);

/* Model-agnostic normalized 0..1000 box/point/absent parser (handles xy, yx, 0..1 floats,
 * raw >1000 pixels, `<point>`, and `{"absent": true}`). */
bool rosie_cu_ground_parse_box(const char *raw_text, bool yx_order, int32_t img_w, int32_t img_h,
                               float *x1_out, float *y1_out, float *x2_out, float *y2_out,
                               bool *absent_out);

/* Universal 4-primitive geometric router JSON parser & pure geometric invariant evaluators. */
bool rosie_cu_ground_parse_geom_plan(const char *raw_json, RosieGeomPlan *out);
bool rosie_cu_ground_compute_range_point(float x1, float y1, float x2, float y2, float t,
                                         float *px_out, float *py_out);
bool rosie_cu_ground_compute_intersection(float xh_x, float xh_y, float yh_x, float yh_y,
                                          int32_t W, int32_t H,
                                          float *px_out, float *py_out);

RosieGroundResult rosie_cu_ground_run(const RosieCuVisionBackend *vision, void *vision_ctx,
                                      const uint8_t *screen_rgb, int32_t W, int32_t H,
                                      const RosieSceneGraph *scene, const char *instruction);

/* Portable, model-agnostic multi-scale visual grounding engine (Stage-1 unstarved native-aspect
 * scout + Ultrawide folding -> Stage-2 proportional-FOV Context-Preserving VISION2 + Exclusion-Mask
 * Backtracking -> Stage-3 Adaptive Shifted Parallax + 3-Scale Geometric Consensus).
 * ZERO GLib / ZERO GTK / ZERO OS dependencies — shared identically on Linux, Windows & macOS! */
RosieGroundResult rosie_cu_ground_multiscale(const RosieCuVisionBackend *vision, void *vision_ctx,
                                             const uint8_t *screen_rgb, int32_t W, int32_t H,
                                             const char *instruction,
                                             const RosieCuGroundSpec *spec_opt);

const char *rosie_cu_ground_mode_name(RosieGroundMode mode);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_GROUND_H */
