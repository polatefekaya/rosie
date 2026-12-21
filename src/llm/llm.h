/* Pluggable LLM post-processing backend interface (compile-time selectable via LLM_BACKEND). */
#ifndef VOXGLOW_LLM_H
#define VOXGLOW_LLM_H

#include "config.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    const char *name;
    /* Clean raw_text using cfg + active app_profile ("code"|"terminal"|"chat"|"prose").
     * Returns newly allocated cleaned string (caller frees with g_free()), or NULL on failure.
     */
    char *(*cleanup)(const VoxConfig *cfg, const char *raw_text, const char *app_profile);

    /* Run a fast latency & health probe; writes human-readable result into detail_out. */
    bool  (*check_health)(const VoxConfig *cfg, char *detail_out, size_t detail_cap);
} VoxLlmBackend;

/* Provided by src/llm/llm_<LLM_BACKEND>.c selected in build.conf. */
const VoxLlmBackend *vox_llm_backend(void);

/* Build the app-aware + personal-vocabulary system prompt. Caller frees with g_free(). */
char *vox_llm_build_prompt(const VoxConfig *cfg, const char *app_profile);

#endif /* VOXGLOW_LLM_H */
