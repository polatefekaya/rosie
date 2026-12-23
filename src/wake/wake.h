/* Pluggable local wake-word engine interface (Dependency Inversion Principle in C17).
 *
 * Selected at compile time via WAKE_BACKEND in build.conf:
 *   - openwakeword : Local ~2.6 MB ONNX Runtime CPU wake-word listener (opt-in, ~1-2% CPU)
 *   - none         : Compiled out completely (zero onnxruntime dependency, 0.00% idle CPU)
 */
#ifndef ROSIE_WAKE_H
#define ROSIE_WAKE_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct VoxWakeEngine VoxWakeEngine;

/* Invoked on the wake worker thread when the wake phrase crosses threshold. */
typedef void (*VoxWakeTriggerCb)(float score, void *userdata);

typedef struct {
    const char *name;
    VoxWakeEngine *(*create)(void);
    bool           (*start)(VoxWakeEngine *e, const VoxConfig *cfg, VoxWakeTriggerCb cb, void *userdata);
    void           (*stop)(VoxWakeEngine *e);
    void           (*destroy)(VoxWakeEngine *e);
    bool           (*check_health)(const VoxConfig *cfg, char *detail_out, size_t detail_cap);
} VoxWakeBackend;

/* Provided by whichever src/wake/wake_<WAKE_BACKEND>.c is compiled in. */
const VoxWakeBackend *vox_wake_backend(void);

/* Resolve ~/.local/share/rosie/wake/ model directory (caller frees with g_free). */
char *vox_wake_models_dir(void);

#endif /* ROSIE_WAKE_H */
