/* Pluggable Cortex LLM Adapter (`RosieCortexBackend`) bridging Rosie's resident LLM.
 *
 * Works seamlessly with whichever LLM backend Rosie was compiled with:
 *   - `LLM_BACKEND=llamacpp` (local resident Gemma 4 E4B)
 *   - `LLM_BACKEND=openai`   (local Ollama / LAN Rosie server / Frontier Cloud API)
 */
#include "core/rosie_cu_cortex.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_config.h"
#include "core/rosie_gemma_ctx.h"
#include "llm/llm.h"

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

static bool gemma_vision_ask(void *ctx,
                             const uint8_t *rgb, int32_t width, int32_t height,
                             const char *sys_prompt, const char *user_prompt,
                             int max_tokens,
                             char *out_buf, size_t out_cap) {
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !rgb || width <= 0 || height <= 0 || !sys_prompt || !out_buf || out_cap == 0u) return false;
#ifdef ROSIE_HAS_MTMD
    RosieScreenImage img = { .rgb = (uint8_t *)(uintptr_t)rgb, .width = width, .height = height };
    char *resp = rosie_gemma_generate_vision(cfg, sys_prompt, user_prompt ? user_prompt : "",
                                             &img, 0.0f, max_tokens > 0 ? max_tokens : 56, NULL, NULL);
    if (!resp) return false;
    snprintf(out_buf, out_cap, "%s", resp);
    free(resp);
    return true;
#else
    (void)user_prompt; (void)max_tokens;
    return false;
#endif
}

static bool gemma_vision_ask_pair(void *ctx,
                                  const uint8_t *rgb1, int32_t w1, int32_t h1,
                                  const uint8_t *rgb2, int32_t w2, int32_t h2,
                                  const char *sys_prompt, const char *user_prompt,
                                  int max_tokens,
                                  char *out_buf, size_t out_cap) {
    const RosieConfig *cfg = (const RosieConfig *)ctx;
    if (!cfg || !rgb1 || !rgb2 || w1 <= 0 || h1 <= 0 || w2 <= 0 || h2 <= 0 || !sys_prompt || !out_buf || out_cap == 0u) {
        return false;
    }
#ifdef ROSIE_HAS_MTMD
    RosieScreenImage imgs[2] = {
        { .rgb = (uint8_t *)(uintptr_t)rgb1, .width = w1, .height = h1 },
        { .rgb = (uint8_t *)(uintptr_t)rgb2, .width = w2, .height = h2 },
    };
    char *resp = rosie_gemma_generate_vision_multi(cfg, sys_prompt, user_prompt ? user_prompt : "",
                                                   imgs, 2u, 0.0f, max_tokens > 0 ? max_tokens : 56, NULL, NULL);
    if (!resp) return false;
    snprintf(out_buf, out_cap, "%s", resp);
    free(resp);
    return true;
#else
    (void)user_prompt; (void)max_tokens;
    return false;
#endif
}

static const RosieCortexBackend k_llm_cortex = {
    .name = "rosie-pluggable-llm-cortex",
    .decide_step = llm_cortex_decide,
};

static const RosieCuVisionBackend k_gemma_vision = {
    .name = "rosie-gemma4-mtmd-vision",
    .ask_vision = gemma_vision_ask,
    .ask_vision_pair = gemma_vision_ask_pair,
};

const RosieCortexBackend *rosie_cu_llm_cortex_backend(void) {
    return &k_llm_cortex;
}

const RosieCuVisionBackend *rosie_cu_gemma_vision_backend(void) {
    return &k_gemma_vision;
}
