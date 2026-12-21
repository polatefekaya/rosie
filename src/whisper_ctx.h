/* Shared thread-safe whisper.cpp model context manager (zero double VRAM!).
 *
 * When both built-in ASR and real-time live preview use the same model (e.g. large-v3-turbo),
 * they share ONE single resident whisper_context on GPU (1.62 GB total instead of 3.24 GB).
 * Compiled only when ASR_BACKEND=builtin or PREVIEW_BACKEND=whispercpp.
 */
#ifndef VOLLY_WHISPER_CTX_H
#define VOLLY_WHISPER_CTX_H

#include <stdbool.h>
#include <stddef.h>
#include <whisper.h>

/* Resolve a model spec ("large-v3-turbo", "small", or absolute path) searching:
 *   1. absolute path
 *   2. ~/.local/share/volly/models/ggml-<spec>.bin
 *   3. ~/.local/share/voxtype/models/ggml-<spec>.bin (seamless migration)
 * Caller frees returned string with g_free().
 */
char *vox_whisper_resolve_model(const char *spec);

/* Return GPU device name (e.g. "Vulkan0") if a GGML GPU backend is available, else NULL. */
const char *vox_whisper_gpu_device_name(void);

/* Acquire the shared mutex and return a loaded whisper_context for (model_path, use_gpu).
 * Caller MUST call vox_whisper_ctx_unlock() once whisper_full() completes!
 * Returns NULL (with mutex unlocked) if model is missing or GPU is required but unavailable.
 */
struct whisper_context *vox_whisper_ctx_lock_and_get(const char *model_path, bool use_gpu);

/* Release the shared inference mutex acquired by vox_whisper_ctx_lock_and_get(). */
void vox_whisper_ctx_unlock(void);

/* Explicitly free the shared whisper_context (used on daemon exit or on_demand_loading=true). */
void vox_whisper_ctx_unload(void);

#endif /* VOLLY_WHISPER_CTX_H */
