/* Pure C17 Tier-3 Heavy Occlusion Tracker & Re-ID Engine (Block 2c).
 *
 * Combines two complementary layers:
 *   1. Built-in zero-dependency C17 Multi-Scale Edge/BRIEF Patch Descriptor (`RosieCuPatchDesc`):
 *      - 256-bit binary intensity-pair BRIEF signature (rotation- & contrast-tolerant)
 *      - 64-bit structural gradient dHash
 *      - 12-bin normalized RGB color histogram
 *      - Fast coarse-to-fine sliding-window Re-ID search over newly revealed ROIs (< 2 ms)
 *   2. Pluggable ONNX Heavy Occlusion Hook (`RosieCuOnnxTrackerBackend`):
 *      - Optional runtime backend for `EdgeTAM` / `CoTracker3` ONNX models via libonnxruntime
 *        for severely deforming / non-rigid visual objects (video, games, morphing canvases).
 */
#ifndef ROSIE_CORE_CU_REID_H
#define ROSIE_CORE_CU_REID_H

#include "core/rosie_cu_retina.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint64_t brief[4];        /* 256-bit binary appearance descriptor */
    uint64_t grad_dhash;      /* 64-bit coarse structural gradient hash */
    float    zncc_patch[64];  /* 8x8 zero-mean unit-variance interior luma (100% invariant to a*I+b!) */
    float    chroma_hist[24]; /* 8-bin R + 8-bin G + 8-bin B brightness-invariant chromaticity */
    float    quad_chroma[4][3]; /* per-quadrant normalized (r,g,b) for occlusion-robust color matching */
    float    mean_luma;       /* 0..255 patch mean brightness (soft ratio gate blocks dark bg!) */
    float    std_luma;        /* 0..128 patch contrast std-dev (blocks flat backgrounds!) */
    int32_t  patch_w;
    int32_t  patch_h;
    bool     valid;
} RosieCuPatchDesc;

typedef struct {
    bool        found;
    RosieCuRect rect;
    float       score;        /* 0.0 .. 1.0 combined similarity */
    float       brief_sim;
    float       color_sim;
} RosieCuReidMatch;

/* Extract a 256-bit BRIEF + gradient + color descriptor from an RGBA8 frame rectangle. */
bool rosie_cu_reid_extract(const uint8_t *rgba, int32_t frame_w, int32_t frame_h, int32_t stride,
                           RosieCuRect roi, RosieCuPatchDesc *out);

/* Similarity score in [0.0, 1.0] between two patch descriptors. */
float rosie_cu_reid_similarity(const RosieCuPatchDesc *a, const RosieCuPatchDesc *b);

/* Coarse-to-fine appearance search inside `search_window` for a lost/occluded target.
 * Evaluates stride=8 coarse grid first, then refines around top candidates at stride=2. */
RosieCuReidMatch rosie_cu_reid_search(const uint8_t *rgba, int32_t frame_w, int32_t frame_h,
                                      int32_t stride, RosieCuRect search_window,
                                      const RosieCuPatchDesc *target, float min_score);

/* Optional Tier-3 Neural ONNX Tracker Vtable (EdgeTAM / CoTracker3 via libonnxruntime). */
typedef struct RosieCuOnnxTracker RosieCuOnnxTracker;

typedef struct {
    const char *name;
    RosieCuOnnxTracker *(*create)(const char *model_path);
    void (*destroy)(RosieCuOnnxTracker *t);
    bool (*init_target)(RosieCuOnnxTracker *t, uint32_t track_id,
                        const uint8_t *rgba, int32_t w, int32_t h, int32_t stride,
                        RosieCuRect bbox);
    bool (*step)(RosieCuOnnxTracker *t, uint32_t track_id,
                 const uint8_t *rgba, int32_t w, int32_t h, int32_t stride,
                 RosieCuRect *bbox_out, float *conf_out);
    void (*drop_target)(RosieCuOnnxTracker *t, uint32_t track_id);
} RosieCuOnnxTrackerBackend;

/* Optional runtime registration (NULL = pure C17 Tier-3 BRIEF/Edge Re-ID only). */
void rosie_cu_reid_set_onnx_backend(const RosieCuOnnxTrackerBackend *backend,
                                    RosieCuOnnxTracker *ctx);
const RosieCuOnnxTrackerBackend *rosie_cu_reid_get_onnx_backend(RosieCuOnnxTracker **out_ctx);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_REID_H */
