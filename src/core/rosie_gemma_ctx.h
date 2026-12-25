/* Pure C17 shared llama.cpp + libmtmd multimodal model context manager (zero GLib).
 *
 * Keeps ONE resident Gemma 4 (or other GGUF) model + optional audio mmproj in VRAM/RAM,
 * shared safely across:
 *   - Built-in text LLM cleanup & Voice Edit (llm_llamacpp.c, with system-prompt KV prefix cache)
 *   - Native single-pass Gemma 4 Audio ASR (asr_gemma4.c)
 *   - Real-time rolling Gemma 4 live caption preview (preview_gemma4.c, with < 8 ms preemption)
 */
#ifndef ROSIE_CORE_GEMMA_CTX_H
#define ROSIE_CORE_GEMMA_CTX_H

#include "rosie_config.h"
#include "rosie_screen.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RosieGemmaStreamCb)(const char *partial_text, void *userdata);

/* Resolve model GGUF path (and optional audio mmproj path if `mmproj_out` is non-NULL).
 * Checks explicit config paths, ~/.local/share/rosie/models/, and local Ollama manifests.
 * Caller frees returned string(s) with free().
 */
char *rosie_gemma_resolve_model(const RosieConfig *cfg, char **mmproj_out);

/* Preload model (and audio mmproj when `want_audio` is true) synchronously into VRAM/RAM.
 * Returns true on success.
 */
bool rosie_gemma_preload(const RosieConfig *cfg, bool want_audio);

/* Generate text from a system + user text prompt (reuses System-Prompt KV Prefix Cache!).
 * Caller frees returned string with free(). Returns NULL on error or empty output.
 */
char *rosie_gemma_generate_text(
    const RosieConfig *cfg,
    const char        *system_prompt,
    const char        *user_content,
    float              temperature,
    int                max_tokens,
    RosieGemmaStreamCb on_partial,
    void              *userdata
);

/* Generate text directly from 16 kHz mono F32 PCM audio via libmtmd (Gemma 4 Audio, etc.).
 * - `user_hint` is an optional short instruction placed after the `<__media__>` audio marker.
 * - `cancel` (optional) aborts decoding on the next token (~6 ms latency).
 * - `is_preview`: when true, ALSO yields immediately whenever rosie_gemma_preempt_preview(true) is set.
 * - `encode_ms_out` / `total_ms_out`: optional timing telemetry outputs.
 * Caller frees returned string with free(). Returns NULL on cancel, silence, or error.
 */
char *rosie_gemma_generate_audio(
    const RosieConfig *cfg,
    const char        *system_prompt,
    const char        *user_hint,
    const float       *pcm_16k,
    size_t             n_samples,
    float              temperature,
    int                max_tokens,
    const atomic_bool *cancel,
    bool               is_preview,
    RosieGemmaStreamCb on_partial,
    void              *userdata,
    double            *encode_ms_out,
    double            *total_ms_out
);

/* Extended multimodal generation: attaches an optional compact RGB active-window snapshot
 * alongside the 16 kHz audio via Gemma 4 E4B's already-loaded libmtmd vision projector (0 extra VRAM!).
 */
char *rosie_gemma_generate_audio_vision(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_hint,
    const float            *pcm_16k,
    size_t                  n_samples,
    const RosieScreenImage *screen_img,
    float                   temperature,
    int                     max_tokens,
    const atomic_bool      *cancel,
    bool                    is_preview,
    RosieGemmaStreamCb      on_partial,
    void                   *userdata,
    double                 *encode_ms_out,
    double                 *total_ms_out
);

/* Vision-only multimodal generation: sends one or more RGB images + prompt through the
 * resident libmtmd vision projector (0 extra VRAM when already loaded!).
 * In multi-image mode (`n_imgs > 1`), place `<__media__>` markers in `user_prompt` where each
 * image belongs (or omit markers to prepend all images before `user_prompt`).
 * Caller frees returned string with free(). Returns NULL if vision is unavailable or on error.
 */
char *rosie_gemma_generate_vision_multi(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_prompt,
    const RosieScreenImage *imgs,
    size_t                  n_imgs,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
);

char *rosie_gemma_generate_vision(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_prompt,
    const RosieScreenImage *img,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
);

/* Persistent-KV foveal continuation: appends a 1:1 zoomed crop as turn 2 directly onto the live
 * Stage-1 global vision KV cache (zero re-encoding of the full screenshot, preserves full-res
 * global layout context). Returns NULL if no vision KV is active, context would overflow, or
 * model chat template does not support clean multi-turn continuation (caller falls back to VISION2).
 */
char *rosie_gemma_generate_vision_continue(
    const RosieConfig      *cfg,
    const char             *user_prompt,
    const RosieScreenImage *crop_img,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
);

/* White-box Stage-1 KV multi-peak coordinate proposals: reuses the live Stage-1 vision KV cache
 * (zero 2nd image encode!) and branches alternative top-K coordinate digit hypotheses at both the
 * first coordinate (X/Y) and second coordinate token positions via logit suppression.
 * Writes up to `max_proposals` candidate JSON strings into `out_bufs` and returns count produced.
 */
size_t rosie_gemma_generate_vision_proposals(
    const RosieConfig *cfg,
    size_t             max_proposals,
    int                max_tokens,
    char             (*out_bufs)[256]
);

/* Telemetry from the most recent generation call (for diagnostics & A/B benchmarking). */
typedef struct {
    double      encode_ms;
    double      decode_ms;
    double      total_ms;
    size_t      prefix_cached_tokens;
    size_t      prompt_tokens;
    size_t      gen_tokens;
    size_t      spec_drafted;
    size_t      spec_accepted;
    bool        spec_active;
    const char *kv_type_name;
    double      coord_entropy;     /* mean Shannon entropy (nats) over emitted numeric coord tokens */
    double      coord_max_entropy; /* peak Shannon entropy over emitted numeric coord tokens */
    double      coord_min_margin;  /* min (p1 - p2) probability margin over numeric coord tokens */
    size_t      coord_tokens;      /* number of numeric tokens observed (0 = unavailable) */
} RosieGemmaLastStats;

void rosie_gemma_get_last_stats(RosieGemmaLastStats *out);

/* Stage-2 resident Gemma 4 Audio wake-word verification (kills YouTube/speaker false wakes!).
 * NEVER loads the model if unloaded (returns ROSIE_WAKE_VERIFY_UNLOADED with 0 VRAM impact).
 * When resident, transcribes the 2-second wake clip in ~95 ms and verifies the wake phrase.
 */
typedef enum {
    ROSIE_WAKE_VERIFY_UNLOADED  = -1,
    ROSIE_WAKE_VERIFY_REJECTED  = 0,
    ROSIE_WAKE_VERIFY_CONFIRMED = 1,
} RosieWakeVerifyResult;

RosieWakeVerifyResult rosie_gemma_verify_wake_audio(
    const RosieConfig *cfg,
    const char        *wake_model,
    const float       *pcm_16k,
    size_t             n_samples,
    char              *heard_out,
    size_t             heard_cap,
    double            *ms_out
);

/* Preempt any running preview decode immediately so final ASR acquires the GPU in < 8 ms. */
void rosie_gemma_set_preempt_preview(bool preempt);

/* Deterministically free model + context + mmproj (~5 ms, reclaims full VRAM & RSS). */
void rosie_gemma_unload(void);

/* Check if audio mmproj support is compiled in AND available for the configured model. */
bool rosie_gemma_audio_available(const RosieConfig *cfg, char *detail_out, size_t detail_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_GEMMA_CTX_H */
