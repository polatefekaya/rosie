/* Pure-C17 On-Demand Vision Grounding Specialist (`UI-Venus-1.5-8B` / `Qwen3-VL-8B`).
 *
 * Brings our exact benchmark-winning Tool-Cortex v5.3 visual grounder (`98%` ScreenSpot-v2,
 * `84%` OSWorld-G, `73.1%` ScreenSpot-Pro ALL-26, `50%` UI-Vision — ZERO OCR needed!)
 * directly into Rosie's live Linux agent:
 *   - Spawns `rosie-cu-vision-cli` lazily on first `FIND_CLICK` (0 MB VRAM when idle!)
 *   - Auto-discovers `UI-Venus-1.5-8B` or `Qwen3-VL-8B` in `~/.local/share/rosie/models/`
 *     or `/mnt/cachy_storage/rosie-models/` (or `ROSIE_VISION_MODEL` env)
 *   - Runs native-aspect Stage-1 (`1280px` max side, `[x1,y1,x2,y2]`) -> Box-Scaled
 *     Context-Preserving Multi-Image `VISION2` (`[Global + Cyan ROI, 1:1 Crop]`) ->
 *     Shifted Parallax + `rosie_cu_ground_fuse_3scale()` 3-scale geometric consensus!
 *   - Unloads cleanly on mission end (`rosie_vision_specialist_unload()`) so VRAM returns to baseline.
 */
#ifndef ROSIE_CU_VISION_SPECIALIST_H
#define ROSIE_CU_VISION_SPECIALIST_H

#include "core/rosie_config.h"
#include "core/rosie_cu_ground.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct RosieVisionSpecialist RosieVisionSpecialist;

/* Optional generalist-to-specialist visual morphology hint callback (text-only legacy hook). */
typedef bool (*RosieVisionPriorExpandFn)(void *userdata, const char *instruction,
                                         char *hint_out, size_t hint_cap);

/* Optional vision-grounded conceptual label cue callback (invoked ONLY on Post-Stage-2 uncertainty). */
typedef bool (*RosieVisionPriorImgExpandFn)(void *userdata,
                                            const uint8_t *rgb, int32_t w, int32_t h,
                                            const char *instruction,
                                            char *hint_out, size_t hint_cap);

/* Optional model-driven 4-primitive geometric router callback (DIRECT/RANGE/INTERSECTION/CONTAINER). */
typedef bool (*RosieVisionGeomRouterFn)(void *userdata,
                                        const char *sys_prompt,
                                        const char *instruction,
                                        char *plan_json_out, size_t out_cap);

/* Optional lazy native-resolution OCR/A11y spatial candidate proposer (0 MB VRAM). */
typedef size_t (*RosieVisionTextProposeFn)(void *userdata,
                                           const uint8_t *screen_rgb, int32_t W, int32_t H,
                                           const char *instruction,
                                           float *xs_out, float *ys_out, size_t max_out);

/* Optional rich OCR spatial anchor finder (word rect + lexical score + quoted_match, 0 MB VRAM). */
typedef size_t (*RosieVisionTextAnchorsFn)(void *userdata,
                                           const uint8_t *screen_rgb, int32_t W, int32_t H,
                                           const char *instruction,
                                           RosieCuTextAnchor *anchors_out, size_t max_out);

RosieVisionSpecialist *rosie_vision_specialist_new(void);
/* Create a dedicated role-scoped worker instance (e.g. role="brain", n_ctx=8192, require_mmproj=false)
 * reusing the exact same persistent libllama/libmtmd subprocess runtime with isolated temp files. */
RosieVisionSpecialist *rosie_vision_specialist_new_for_role(const char *role_tag,
                                                            int n_ctx,
                                                            bool require_mmproj);
void                   rosie_vision_specialist_free(RosieVisionSpecialist *vs);

/* Apply all optional `[agent]` grounding knobs from `RosieConfig` (zero hardcoded overrides!). */
void rosie_vision_specialist_configure(RosieVisionSpecialist *vs, const RosieConfig *cfg);

/* Apply `[agent]` dynamic brain slot knobs (`brain_ctx`, `brain_gpu_layers`, VRAM reserve/offload). */
void rosie_vision_specialist_configure_brain(RosieVisionSpecialist *vs, const RosieConfig *cfg);

/* Attach an optional generalist visual-prior expander (used only when `vision_prior_expand = true`). */
void rosie_vision_specialist_set_prior_expander(RosieVisionSpecialist *vs,
                                                RosieVisionPriorExpandFn cb,
                                                void *userdata);

/* Attach an optional vision-grounded conceptual cue expander (falls back to worker VISION if NULL). */
void rosie_vision_specialist_set_prior_img_expander(RosieVisionSpecialist *vs,
                                                    RosieVisionPriorImgExpandFn cb,
                                                    void *userdata);

/* Attach an optional geometric router callback (falls back to worker TEXT if NULL). */
void rosie_vision_specialist_set_geom_router(RosieVisionSpecialist *vs,
                                             RosieVisionGeomRouterFn cb,
                                             void *userdata);

/* Attach an optional lazy native-res OCR spatial proposer (used only when Stage-2 is uncertain). */
void rosie_vision_specialist_set_text_proposer(RosieVisionSpecialist *vs,
                                               RosieVisionTextProposeFn cb,
                                               void *userdata);

/* Attach an optional rich OCR anchor finder (contradiction check + landmark VISION2 + word micro-zoom). */
void rosie_vision_specialist_set_text_anchors(RosieVisionSpecialist *vs,
                                              RosieVisionTextAnchorsFn cb,
                                              void *userdata);

/* True if a dedicated GUI vision specialist model + mmproj + CLI binary are available. */
bool rosie_vision_specialist_available(const RosieVisionSpecialist *vs);

/* True if the vision specialist worker process is currently loaded and resident in VRAM. */
bool rosie_vision_specialist_is_loaded(const RosieVisionSpecialist *vs);

/* True if the currently selected model has a paired multimodal vision projector (`mmproj`). */
bool rosie_vision_specialist_has_vision(const RosieVisionSpecialist *vs);

/* Dynamically estimated VRAM footprint (MiB) from GGUF + mmproj file sizes + KV headroom. */
uint64_t rosie_vision_specialist_est_vram_mb(const RosieVisionSpecialist *vs);

/* Dynamically select a specific local vision model ("auto", "off", filename, or full path). */
void rosie_vision_specialist_select(RosieVisionSpecialist *vs, const char *model_spec);

/* Returns basename of the currently selected vision model GGUF (or "" if unavailable). */
const char *rosie_vision_specialist_model_name(const RosieVisionSpecialist *vs);

typedef void (*RosieVisionStreamCb)(const char *partial_text, void *userdata);

/* General-purpose text inference on a role worker (e.g. Dynamic Brain Slot for Chat & Agent). */
bool rosie_vision_specialist_ask_text(RosieVisionSpecialist *vs,
                                      const char *sys_prompt,
                                      const char *user_prompt,
                                      float temperature,
                                      int max_tokens,
                                      bool allow_thinking,
                                      char *out_buf,
                                      size_t out_cap);

/* Streaming text inference on a role worker: fires `on_partial` live as tokens arrive. */
bool rosie_vision_specialist_ask_text_stream(RosieVisionSpecialist *vs,
                                             const char *sys_prompt,
                                             const char *user_prompt,
                                             float temperature,
                                             int max_tokens,
                                             bool allow_thinking,
                                             RosieVisionStreamCb on_partial,
                                             void *userdata,
                                             char *out_buf,
                                             size_t out_cap);

/* General-purpose multimodal vision+text inference on a role worker (requires paired `mmproj`). */
bool rosie_vision_specialist_ask_vision(RosieVisionSpecialist *vs,
                                        const uint8_t *rgb,
                                        int32_t w,
                                        int32_t h,
                                        const char *sys_prompt,
                                        const char *user_prompt,
                                        float temperature,
                                        int max_tokens,
                                        bool allow_thinking,
                                        char *out_buf,
                                        size_t out_cap);

/* Ground `instruction` on an RGB888 screenshot (`W x H`), optionally returning full
 * `RosieGroundResult` telemetry (including `low_confidence` & runner-up candidates for live hover verify). */
bool rosie_vision_specialist_ground_ex(RosieVisionSpecialist *vs,
                                       const uint8_t *rgb, int32_t W, int32_t H,
                                       const char *instruction,
                                       int32_t *x_out, int32_t *y_out,
                                       char *mode_out, size_t mode_cap,
                                       RosieGroundResult *detail_out);

/* Backwards-compatible wrapper around `rosie_vision_specialist_ground_ex()`. */
bool rosie_vision_specialist_ground(RosieVisionSpecialist *vs,
                                    const uint8_t *rgb, int32_t W, int32_t H,
                                    const char *instruction,
                                    int32_t *x_out, int32_t *y_out,
                                    char *mode_out, size_t mode_cap);

/* Stop worker process and free all GPU VRAM when an agent mission ends. */
void rosie_vision_specialist_unload(RosieVisionSpecialist *vs);

#endif /* ROSIE_CU_VISION_SPECIALIST_H */
