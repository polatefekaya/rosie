/* Pluggable LLM post-processing backend interface (compile-time selectable via LLM_BACKEND). */
#ifndef VOLLY_LLM_H
#define VOLLY_LLM_H

#include "config.h"
#include "core/volly_prompt.h"

#include <stdbool.h>
#include <stddef.h>

/* Optional streaming callback invoked with cleaned cumulative text as LLM tokens arrive. */
typedef void (*VoxLlmStreamCb)(const char *partial_text, void *userdata);

typedef struct {
    const char *name;

    /* Faithfully clean raw_text using cfg + active app_profile ("code"|"terminal"|"chat"|"prose").
     * When on_partial != NULL, streams tokens live as they arrive.
     * Never translates or paraphrases. Returns heap string (free()), or NULL on failure.
     */
    char *(*cleanup)(
        const VoxConfig *cfg,
        const char      *raw_text,
        const char      *app_profile,
        VoxLlmStreamCb   on_partial,
        void            *userdata
    );

    /* Voice Edit: apply a spoken instruction to highlighted selection text.
     * When on_partial != NULL, streams transformed tokens live as they arrive.
     */
    char *(*transform)(
        const VoxConfig *cfg,
        const char      *selection,
        const char      *instruction,
        const char      *app_profile,
        VoxLlmStreamCb   on_partial,
        void            *userdata
    );

    /* Fire-and-forget async warm-up when recording starts so the model is hot in VRAM
     * by the time the user finishes speaking (never blocks the UI main loop).
     */
    void  (*warmup)(const VoxConfig *cfg);

    /* Optional immediate VRAM eviction hook (for on_demand_loading, daemon exit, or Game Mode). */
    void  (*unload)(void);

    /* Run a fast latency & health probe; writes human-readable result into detail_out. */
    bool  (*check_health)(const VoxConfig *cfg, char *detail_out, size_t detail_cap);
} VoxLlmBackend;

/* Provided by src/llm/llm_<LLM_BACKEND>.c selected in build.conf. */
const VoxLlmBackend *vox_llm_backend(void);

#define vox_llm_build_prompt volly_llm_build_cleanup_prompt

#endif /* VOLLY_LLM_H */
