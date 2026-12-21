/* Pluggable LLM post-processing backend interface (compile-time selectable via LLM_BACKEND). */
#ifndef VOXGLOW_LLM_H
#define VOXGLOW_LLM_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *name;

    /* Faithfully clean raw_text using cfg + active app_profile ("code"|"terminal"|"chat"|"prose").
     * Never translates or paraphrases. Returns heap string (g_free()), or NULL on failure.
     */
    char *(*cleanup)(const VoxConfig *cfg, const char *raw_text, const char *app_profile);

    /* Voice Edit: apply a spoken instruction to highlighted selection text.
     * Returns heap string (g_free()), or NULL on failure.
     */
    char *(*transform)(
        const VoxConfig *cfg,
        const char      *selection,
        const char      *instruction,
        const char      *app_profile
    );

    /* Fire-and-forget async warm-up ping when recording starts so the model is hot in VRAM
     * by the time the user finishes speaking (never blocks the GTK main loop).
     */
    void  (*warmup)(const VoxConfig *cfg);

    /* Run a fast latency & health probe; writes human-readable result into detail_out. */
    bool  (*check_health)(const VoxConfig *cfg, char *detail_out, size_t detail_cap);
} VoxLlmBackend;

/* Provided by src/llm/llm_<LLM_BACKEND>.c selected in build.conf. */
const VoxLlmBackend *vox_llm_backend(void);

/* Build the strict copy-editor system prompt. Caller frees with g_free(). */
char *vox_llm_build_prompt(const VoxConfig *cfg, const char *app_profile);

#endif /* VOXGLOW_LLM_H */
