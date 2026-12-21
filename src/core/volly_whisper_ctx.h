/* Pure C17 Shared Thread-Safe whisper.cpp Model Context Manager (zero GLib, Vulkan/CUDA/Metal/CPU).
 *
 * Shares ONE resident whisper_context on GPU between live kinetic preview and final transcription
 * (cutting VRAM in half), with an explicit unload hook for on_demand_loading and Game Mode.
 */
#ifndef VOLLY_CORE_WHISPER_CTX_H
#define VOLLY_CORE_WHISPER_CTX_H

#include <stdbool.h>
#include <stddef.h>
#include <whisper.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Resolve a model spec ("large-v3-turbo", "small", or absolute path). Caller frees with free(). */
char *volly_whisper_resolve_model(const char *spec);

/* Return GPU device name (e.g. "Vulkan0" / "Metal" / "CUDA0") if available, else NULL. */
const char *volly_whisper_gpu_device_name(void);

/* Acquire shared mutex and return a loaded whisper_context for (model_path, use_gpu).
 * Caller MUST call volly_whisper_ctx_unlock() once whisper_full() completes!
 */
struct whisper_context *volly_whisper_ctx_lock_and_get(const char *model_path, bool use_gpu);

/* Release the shared inference mutex acquired by volly_whisper_ctx_lock_and_get(). */
void volly_whisper_ctx_unlock(void);

/* Immediately free GPU VRAM (used on daemon exit, on_demand_loading, or Game Mode). */
void volly_whisper_ctx_unload(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_WHISPER_CTX_H */
