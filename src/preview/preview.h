/* Pluggable real-time live caption preview engine (compile-time via PREVIEW_BACKEND).
 *
 * Runs passively alongside Voxtype during VOX_ASR_RECORDING, writing live partial words
 * into $XDG_RUNTIME_DIR/voxtype/live_preview.txt so the HUD displays speech in real time.
 * Stopping preview releases the mic immediately without erasing the last shown text, so
 * the HUD holds it smoothly until the LLM token stream takes over.
 */
#ifndef ROSIE_PREVIEW_H
#define ROSIE_PREVIEW_H

#include "config.h"
#include "state.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct VoxPreviewEngine VoxPreviewEngine;

typedef struct {
    const char *name;

    /* Create engine context (model loads lazily on first recording). */
    VoxPreviewEngine *(*create)(void);

    /* Begin tapping the mic itself and periodically updating paths->live_preview. */
    void (*start)(VoxPreviewEngine *eng, const VoxConfig *cfg, const VoxPaths *paths);

    /* Start worker WITHOUT opening a second mic stream (builtin ASR pushes PCM via feed_pcm). */
    void (*start_external)(VoxPreviewEngine *eng, const VoxConfig *cfg, const VoxPaths *paths);

    /* Push 16 kHz mono float PCM samples when started via start_external(). */
    void (*feed_pcm)(VoxPreviewEngine *eng, const float *samples, size_t count);

    /* Stop capturing mic & worker loop (keeps last live_preview.txt on disk for handoff). */
    void (*stop)(VoxPreviewEngine *eng);

    /* Free model weights and all engine resources on daemon exit. */
    void (*destroy)(VoxPreviewEngine *eng);

    /* Report model availability for `rosie doctor`. */
    bool (*check_health)(const VoxConfig *cfg, char *detail_out, size_t detail_cap);
} VoxPreviewBackend;

/* Provided by src/preview/preview_<PREVIEW_BACKEND>.c selected in build.conf. */
const VoxPreviewBackend *vox_preview_backend(void);

#endif /* ROSIE_PREVIEW_H */
