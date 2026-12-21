/* Pass-through LLM backend (selected when LLM_BACKEND=none in build.conf).
 * Compiles with zero libcurl dependency and returns the raw transcription unchanged.
 */
#include "llm.h"

#include <glib.h>
#include <stdio.h>

char *vox_llm_build_prompt(const VoxConfig *cfg, const char *app_profile) {
    (void)cfg;
    (void)app_profile;
    return g_strdup("");
}

static char *none_cleanup(
    const VoxConfig *cfg,
    const char      *raw_text,
    const char      *app_profile,
    VoxLlmStreamCb   on_partial,
    void            *userdata
) {
    (void)cfg;
    (void)app_profile;
    (void)on_partial;
    (void)userdata;
    if (!raw_text) return NULL;
    char *copy = g_strdup(raw_text);
    g_strstrip(copy);
    return copy;
}

static char *none_transform(
    const VoxConfig *cfg,
    const char      *selection,
    const char      *instruction,
    const char      *app_profile,
    VoxLlmStreamCb   on_partial,
    void            *userdata
) {
    (void)cfg;
    (void)instruction;
    (void)app_profile;
    (void)on_partial;
    (void)userdata;
    /* Without an LLM backend, return the original selection safely unchanged. */
    return selection ? g_strdup(selection) : NULL;
}

static void none_warmup(const VoxConfig *cfg) {
    (void)cfg;
}

static bool none_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    (void)cfg;
    snprintf(detail_out, detail_cap, "LLM post-processing disabled at compile time (LLM_BACKEND=none)");
    return true;
}

static const VoxLlmBackend kNoneBackend = {
    .name         = "none",
    .cleanup      = none_cleanup,
    .transform    = none_transform,
    .warmup       = none_warmup,
    .check_health = none_check_health,
};

const VoxLlmBackend *vox_llm_backend(void) {
    return &kNoneBackend;
}
