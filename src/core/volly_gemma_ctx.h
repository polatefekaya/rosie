/* Pure C17 shared llama.cpp + libmtmd multimodal model context manager (zero GLib).
 *
 * Keeps ONE resident Gemma 4 (or other GGUF) model + optional audio mmproj in VRAM/RAM,
 * shared safely across:
 *   - Built-in text LLM cleanup & Voice Edit (llm_llamacpp.c, with system-prompt KV prefix cache)
 *   - Native single-pass Gemma 4 Audio ASR (asr_gemma4.c)
 *   - Real-time rolling Gemma 4 live caption preview (preview_gemma4.c, with < 8 ms preemption)
 */
#ifndef VOLLY_CORE_GEMMA_CTX_H
#define VOLLY_CORE_GEMMA_CTX_H

#include "volly_config.h"
#include "volly_screen.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*VollyGemmaStreamCb)(const char *partial_text, void *userdata);

/* Resolve model GGUF path (and optional audio mmproj path if `mmproj_out` is non-NULL).
 * Checks explicit config paths, ~/.local/share/volly/models/, and local Ollama manifests.
 * Caller frees returned string(s) with free().
 */
char *volly_gemma_resolve_model(const VollyConfig *cfg, char **mmproj_out);

/* Preload model (and audio mmproj when `want_audio` is true) synchronously into VRAM/RAM.
 * Returns true on success.
 */
bool volly_gemma_preload(const VollyConfig *cfg, bool want_audio);

/* Generate text from a system + user text prompt (reuses System-Prompt KV Prefix Cache!).
 * Caller frees returned string with free(). Returns NULL on error or empty output.
 */
char *volly_gemma_generate_text(
    const VollyConfig *cfg,
    const char        *system_prompt,
    const char        *user_content,
    float              temperature,
    int                max_tokens,
    VollyGemmaStreamCb on_partial,
    void              *userdata
);

/* Generate text directly from 16 kHz mono F32 PCM audio via libmtmd (Gemma 4 Audio, etc.).
 * - `user_hint` is an optional short instruction placed after the `<__media__>` audio marker.
 * - `cancel` (optional) aborts decoding on the next token (~6 ms latency).
 * - `is_preview`: when true, ALSO yields immediately whenever volly_gemma_preempt_preview(true) is set.
 * - `encode_ms_out` / `total_ms_out`: optional timing telemetry outputs.
 * Caller frees returned string with free(). Returns NULL on cancel, silence, or error.
 */
char *volly_gemma_generate_audio(
    const VollyConfig *cfg,
    const char        *system_prompt,
    const char        *user_hint,
    const float       *pcm_16k,
    size_t             n_samples,
    float              temperature,
    int                max_tokens,
    const atomic_bool *cancel,
    bool               is_preview,
    VollyGemmaStreamCb on_partial,
    void              *userdata,
    double            *encode_ms_out,
    double            *total_ms_out
);

/* Extended multimodal generation: attaches an optional compact RGB active-window snapshot
 * alongside the 16 kHz audio via Gemma 4 E4B's already-loaded libmtmd vision projector (0 extra VRAM!).
 */
char *volly_gemma_generate_audio_vision(
    const VollyConfig      *cfg,
    const char             *system_prompt,
    const char             *user_hint,
    const float            *pcm_16k,
    size_t                  n_samples,
    const VollyScreenImage *screen_img,
    float                   temperature,
    int                     max_tokens,
    const atomic_bool      *cancel,
    bool                    is_preview,
    VollyGemmaStreamCb      on_partial,
    void                   *userdata,
    double                 *encode_ms_out,
    double                 *total_ms_out
);

/* Telemetry from the most recent generation call (for diagnostics & A/B benchmarking). */
typedef struct {
    double      encode_ms;
    double      decode_ms;
    double      total_ms;
    size_t      prefix_cached_tokens;
    size_t      gen_tokens;
    size_t      spec_drafted;
    size_t      spec_accepted;
    bool        spec_active;
    const char *kv_type_name;
} VollyGemmaLastStats;

void volly_gemma_get_last_stats(VollyGemmaLastStats *out);

/* Stage-2 resident Gemma 4 Audio wake-word verification (kills YouTube/speaker false wakes!).
 * NEVER loads the model if unloaded (returns VOLLY_WAKE_VERIFY_UNLOADED with 0 VRAM impact).
 * When resident, transcribes the 2-second wake clip in ~95 ms and verifies the wake phrase.
 */
typedef enum {
    VOLLY_WAKE_VERIFY_UNLOADED  = -1,
    VOLLY_WAKE_VERIFY_REJECTED  = 0,
    VOLLY_WAKE_VERIFY_CONFIRMED = 1,
} VollyWakeVerifyResult;

VollyWakeVerifyResult volly_gemma_verify_wake_audio(
    const VollyConfig *cfg,
    const char        *wake_model,
    const float       *pcm_16k,
    size_t             n_samples,
    char              *heard_out,
    size_t             heard_cap,
    double            *ms_out
);

/* Preempt any running preview decode immediately so final ASR acquires the GPU in < 8 ms. */
void volly_gemma_set_preempt_preview(bool preempt);

/* Deterministically free model + context + mmproj (~5 ms, reclaims full VRAM & RSS). */
void volly_gemma_unload(void);

/* Check if audio mmproj support is compiled in AND available for the configured model. */
bool volly_gemma_audio_available(const VollyConfig *cfg, char *detail_out, size_t detail_cap);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_GEMMA_CTX_H */
