/* Optional Tier-3 Heavy Occlusion ONNX Tracker Adapter (EdgeTAM / CoTracker3 hook).
 *
 * Uses Rosie's already-linked `libonnxruntime` when available and a model file exists
 * (e.g. ~/.local/share/rosie/models/cu/edgetam.onnx). When no external neural tracker
 * model is installed, the core engine automatically uses our built-in zero-dependency
 * C17 Tier-3 BRIEF + Gradient + Color Re-ID engine (`src/core/rosie_cu_reid.c`).
 */
#include "core/rosie_cu_reid.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ROSIE_HAS_ONNX
#include <onnxruntime_c_api.h>
#endif

struct RosieCuOnnxTracker {
    char model_path[512];
    bool loaded;
#ifdef ROSIE_HAS_ONNX
    const OrtApi *api;
    OrtEnv       *env;
    OrtSession   *session;
#endif
};

static RosieCuOnnxTracker *onnx_create(const char *model_path) {
    if (!model_path || !*model_path) return NULL;
    FILE *f = fopen(model_path, "rb");
    if (!f) return NULL;
    fclose(f);

    RosieCuOnnxTracker *t = (RosieCuOnnxTracker *)calloc(1u, sizeof(*t));
    if (!t) return NULL;
    snprintf(t->model_path, sizeof(t->model_path), "%s", model_path);

#ifdef ROSIE_HAS_ONNX
    t->api = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!t->api) { free(t); return NULL; }
    OrtStatus *st = t->api->CreateEnv(ORT_LOGGING_LEVEL_WARNING, "rosie-cu-reid", &t->env);
    if (st) { t->api->ReleaseStatus(st); free(t); return NULL; }
    OrtSessionOptions *opts = NULL;
    st = t->api->CreateSessionOptions(&opts);
    if (st) { t->api->ReleaseStatus(st); t->api->ReleaseEnv(t->env); free(t); return NULL; }
    st = t->api->SetIntraOpNumThreads(opts, 2);
    if (st) t->api->ReleaseStatus(st);
    st = t->api->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_ALL);
    if (st) t->api->ReleaseStatus(st);
    st = t->api->CreateSession(t->env, model_path, opts, &t->session);
    t->api->ReleaseSessionOptions(opts);
    if (st) {
        t->api->ReleaseStatus(st);
        t->api->ReleaseEnv(t->env);
        free(t);
        return NULL;
    }
    t->loaded = true;
    return t;
#else
    free(t);
    return NULL;
#endif
}

static void onnx_destroy(RosieCuOnnxTracker *t) {
    if (!t) return;
#ifdef ROSIE_HAS_ONNX
    if (t->api) {
        if (t->session) t->api->ReleaseSession(t->session);
        if (t->env)     t->api->ReleaseEnv(t->env);
    }
#endif
    free(t);
}

static bool onnx_init_target(RosieCuOnnxTracker *t, uint32_t track_id,
                             const uint8_t *rgba, int32_t w, int32_t h, int32_t stride,
                             RosieCuRect bbox) {
    (void)track_id; (void)rgba; (void)w; (void)h; (void)stride; (void)bbox;
    return t && t->loaded;
}

static bool onnx_step(RosieCuOnnxTracker *t, uint32_t track_id,
                      const uint8_t *rgba, int32_t w, int32_t h, int32_t stride,
                      RosieCuRect *bbox_out, float *conf_out) {
    /* Future EdgeTAM / CoTracker3 tensor execution hook; falls through cleanly to C17 Tier-3 Re-ID */
    (void)t; (void)track_id; (void)rgba; (void)w; (void)h; (void)stride;
    (void)bbox_out; (void)conf_out;
    return false;
}

static void onnx_drop_target(RosieCuOnnxTracker *t, uint32_t track_id) {
    (void)t; (void)track_id;
}

static const RosieCuOnnxTrackerBackend k_onnx_backend = {
    .name = "onnx-tier3-reid",
    .create = onnx_create,
    .destroy = onnx_destroy,
    .init_target = onnx_init_target,
    .step = onnx_step,
    .drop_target = onnx_drop_target,
};

const RosieCuOnnxTrackerBackend *rosie_cu_onnx_reid_backend(void) {
    return &k_onnx_backend;
}
