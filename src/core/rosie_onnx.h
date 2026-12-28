/* Universal Pure-C17 ONNX Runtime CPU Session Configurator (Linux / Windows / macOS).
 *
 * Single source of truth for ALL ONNX Runtime models in Rosie (TTS, OCR, Re-ID, Wake-Word,
 * and any future ONNX models). Dynamically adapts intra-op threading to detected physical CPU
 * cores via `rosie_hw_physical_cores()`, disables idle busy-spinning (`allow_spinning=0`),
 * and enables denormal-as-zero (`set_denormal_as_zero=1`) with zero model-specific hardcoding.
 *
 * Include AFTER `<onnxruntime_c_api.h>`.
 */
#ifndef ROSIE_CORE_ONNX_H
#define ROSIE_CORE_ONNX_H

#include "core/rosie_hw.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_ONNX_PROFILE_LIGHTWEIGHT = 0, /* Always-on tiny streams (wake-word: 1 thread, <1% CPU) */
    ROSIE_ONNX_PROFILE_EMBEDDING,       /* Small crop/vector encoders (up to 2 physical cores) */
    ROSIE_ONNX_PROFILE_INTERACTIVE,     /* Real-time concurrent TTS while 144 Hz UI streams: leaves CPU headroom! */
    ROSIE_ONNX_PROFILE_HEAVY,           /* Full neural inference (OCR, offline tasks: up to 8 physical cores) */
} RosieOnnxProfile;

static inline void rosie_onnx_release_status(const OrtApi *api, OrtStatus *st) {
    if (st && api) api->ReleaseStatus(st);
}

/* Apply universal hardware-aware CPU session options for `profile`.
 * Returns the dynamically selected intra-op thread count (always >= 1). */
static inline int rosie_onnx_configure_session(const OrtApi *api,
                                               OrtSessionOptions *opts,
                                               RosieOnnxProfile profile) {
    if (!api || !opts) return 1;

    int n_threads = 1;
    GraphOptimizationLevel opt_level = ORT_ENABLE_ALL;
    switch (profile) {
        case ROSIE_ONNX_PROFILE_LIGHTWEIGHT:
            n_threads = 1;
            opt_level = ORT_ENABLE_BASIC;
            break;
        case ROSIE_ONNX_PROFILE_EMBEDDING:
            n_threads = rosie_hw_choose_onnx_threads(rosie_hw_physical_cores(), 2);
            opt_level = ORT_ENABLE_ALL;
            break;
        case ROSIE_ONNX_PROFILE_INTERACTIVE: {
            int phys = rosie_hw_physical_cores();
            int avail = (phys >= 4) ? (phys - 2) : ((phys > 1) ? (phys - 1) : 1);
            n_threads = rosie_hw_choose_onnx_threads(avail, 6);
            opt_level = ORT_ENABLE_ALL;
            break;
        }
        case ROSIE_ONNX_PROFILE_HEAVY:
        default:
            n_threads = rosie_hw_choose_onnx_threads(rosie_hw_physical_cores(), 8);
            opt_level = ORT_ENABLE_ALL;
            break;
    }

    rosie_onnx_release_status(api, api->SetIntraOpNumThreads(opts, n_threads));
    rosie_onnx_release_status(api, api->SetInterOpNumThreads(opts, 1));
    rosie_onnx_release_status(api, api->SetSessionExecutionMode(opts, ORT_SEQUENTIAL));
    rosie_onnx_release_status(api, api->SetSessionGraphOptimizationLevel(opts, opt_level));
    rosie_onnx_release_status(api, api->AddSessionConfigEntry(opts, "session.intra_op.allow_spinning", "0"));
    rosie_onnx_release_status(api, api->AddSessionConfigEntry(opts, "session.set_denormal_as_zero", "1"));
    /* Prevent ORT's CPU BFCArena from hoarding peak activation scratch tensors (e.g. 1440x810 OCR
     * or long TTS vocoder buffers) forever in daemon RSS after inference finishes! */
    if (profile != ROSIE_ONNX_PROFILE_LIGHTWEIGHT) {
        rosie_onnx_release_status(api, api->DisableCpuMemArena(opts));
        rosie_onnx_release_status(api, api->DisableMemPattern(opts));
    }
    return n_threads;
}

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_ONNX_H */
