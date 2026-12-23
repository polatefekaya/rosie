/* Pluggable Cortex LLM Adapter (`RosieCortexBackend`) bridging Rosie's resident LLM.
 *
 * Works seamlessly with whichever LLM backend Rosie was compiled with:
 *   - `LLM_BACKEND=llamacpp` (local resident Gemma 4 E4B)
 *   - `LLM_BACKEND=openai`   (local Ollama / LAN Rosie server / Frontier Cloud API)
 */
#include "core/rosie_cu_cortex.h"
#include "llm/llm.h"
#include "core/rosie_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool llm_cortex_decide(void *ctx, const char *stateless_prompt,
                              const RosieCuRoiImage *optional_crop,
                              char *raw_out, size_t raw_cap) {
    (void)optional_crop;
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !stateless_prompt || !raw_out || raw_cap == 0u) return false;
    const VoxLlmBackend *llm = vox_llm_backend();
    if (!llm || !llm->transform) return false;

    char *resp = llm->transform(
        cfg,
        stateless_prompt,
        "You are a stateless 1-step OS UI router. Output ONLY ONE valid command line: "
        "CLICK <id>, TYPE <id> \"<text>\", KEY <combo>, WAIT <ms>, ASK \"<question>\", or DONE \"<summary>\".",
        "cu_cortex",
        NULL, NULL
    );
    if (!resp) return false;
    snprintf(raw_out, raw_cap, "%s", resp);
    free(resp);
    return true;
}

static const RosieCortexBackend k_llm_cortex = {
    .name = "rosie-pluggable-llm-cortex",
    .decide_step = llm_cortex_decide,
};

const RosieCortexBackend *rosie_cu_llm_cortex_backend(void) {
    return &k_llm_cortex;
}
