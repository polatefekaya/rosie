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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct RosieVisionSpecialist RosieVisionSpecialist;

/* Optional generalist-to-specialist visual morphology hint callback (invoked ONLY on high entropy). */
typedef bool (*RosieVisionPriorExpandFn)(void *userdata, const char *instruction,
                                         char *hint_out, size_t hint_cap);

RosieVisionSpecialist *rosie_vision_specialist_new(void);
void                   rosie_vision_specialist_free(RosieVisionSpecialist *vs);

/* Apply all optional `[agent]` grounding knobs from `RosieConfig` (zero hardcoded overrides!). */
void rosie_vision_specialist_configure(RosieVisionSpecialist *vs, const RosieConfig *cfg);

/* Attach an optional generalist visual-prior expander (used only when `vision_prior_expand = true`). */
void rosie_vision_specialist_set_prior_expander(RosieVisionSpecialist *vs,
                                                RosieVisionPriorExpandFn cb,
                                                void *userdata);

/* True if a dedicated GUI vision specialist model + mmproj + CLI binary are available. */
bool rosie_vision_specialist_available(const RosieVisionSpecialist *vs);

/* Dynamically select a specific local vision model ("auto", "off", filename, or full path). */
void rosie_vision_specialist_select(RosieVisionSpecialist *vs, const char *model_spec);

/* Returns basename of the currently selected vision model GGUF (or "" if unavailable). */
const char *rosie_vision_specialist_model_name(const RosieVisionSpecialist *vs);

/* Ground `instruction` on an RGB888 screenshot (`W x H`) using Tool-Cortex v5.3.
 * Returns true with exact pixel `(x_out, y_out)` on success. */
bool rosie_vision_specialist_ground(RosieVisionSpecialist *vs,
                                    const uint8_t *rgb, int32_t W, int32_t H,
                                    const char *instruction,
                                    int32_t *x_out, int32_t *y_out,
                                    char *mode_out, size_t mode_cap);

/* Stop worker process and free all GPU VRAM when an agent mission ends. */
void rosie_vision_specialist_unload(RosieVisionSpecialist *vs);

#endif /* ROSIE_CU_VISION_SPECIALIST_H */
