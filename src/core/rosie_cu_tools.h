/* Pure C17 Universal OS Tool Registry & Active-Perception Toolbelt (`RosieCuToolbelt`).
 *
 * Bridges Rosie's low-level C17 OS physics & memory engines (Vulkan HashME Tile Engine,
 * 32-Frame Cycle Filter, OC-SORT + Chronotope, AT-SPI2/UIA A11y, 4-Bank Memory, UI-JIT)
 * directly to ANY VLM/LLM (`gemma4:e4b`, `Qwen3-VL-8B`, Cloud) as 10 clean, zero-heuristic tools:
 *
 *   1. `find_text(query)`             — Pull-based text radar returning ALL matches + screen region + size
 *   2. `zoom(rect)`                   — 1:1 native high-res optical crop (DeepEyes / RegionFocus)
 *   3. `parallax_refine(cx, cy)`      — Two-scale shift-equivariant ViT sub-patch consensus & hallucination detector
 *   4. `backtrack(exclude_rect)`      — Exclusion-mask visual search memory ("Image-as-Map")
 *   5. `hover_probe(x, y)`            — Tactile tooltip reader (0.1ms HashME diff -> micro-OCR -> UI-JIT Icon Atlas)
 *   6. `diff_after_action()`          — Automatic 0.1ms "What Just Changed" bounding box & semantic-change flag
 *   7. `read_a11y(rect)`              — Scoped on-demand OS accessibility inspector (role, state, aria-label, value)
 *   8. `scroll_until(query, dir, N)`  — HashME-tracked smart scroll stopping the ms target appears or page ends
 *   9. `watch_until_calm(roi, ms)`    — 32-frame cycle-filtered progress watcher (0 LLM calls while builds/CLIs spin)
 *  10. `remember(k,v)` / `recall()` + `click_moving(track_id)` — Bank-2 scratchpad & Chronotope lead click
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies — 100% portable C17 across Linux, Windows, macOS.
 */
#ifndef ROSIE_CORE_CU_TOOLS_H
#define ROSIE_CORE_CU_TOOLS_H

#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_ground.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_tracker.h"
#include "core/rosie_cu_uijit.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_ICON_ATLAS_MAX 128

/* Learned perceptual icon entry cached permanently by `hover_probe()` (0 training data!). */
typedef struct {
    char     app_id[64];
    uint64_t icon_dhash64;
    char     tooltip[128];
    int32_t  last_x;
    int32_t  last_y;
    uint32_t hits;
} RosieIconAtlasEntry;

typedef struct {
    RosieIconAtlasEntry entries[ROSIE_ICON_ATLAS_MAX];
    uint32_t            count;
} RosieIconAtlas;

/* Narrow platform host vtable (Dependency Inversion: Linux Wayland/Vulkan/AT-SPI2 | Win32 | Mock Arena). */
typedef struct {
    const char *name;
    /* Capture latest RGBA8 frame into caller-managed pointer (valid until next capture). */
    bool (*capture_frame)(void *ctx, const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                          int32_t *stride_out, uint64_t *ts_us_out);
    /* Move pointer smoothly to (x, y) without clicking (for tactile hover_probe). */
    bool (*move_pointer)(void *ctx, int32_t x, int32_t y);
    /* Emit scroll wheel delta (dy < 0 scrolls down, dy > 0 scrolls up). */
    bool (*scroll_wheel)(void *ctx, int32_t x, int32_t y, int32_t dy);
    /* Run micro-OCR on a tight ROI rectangle and append results to `scene_io`. */
    uint32_t (*ocr_roi)(void *ctx, const uint8_t *rgba, int32_t fw, int32_t fh, int32_t stride,
                        RosieCuRect roi, RosieSceneGraph *scene_io);
    /* Snapshot scoped OS accessibility nodes inside `roi` (or full window if roi.w==0). */
    bool (*a11y_roi)(void *ctx, RosieCuRect roi, RosieSceneGraph *scene_io);
    /* Sleep helper (yields in live OS, advances virtual clock in deterministic tests). */
    void (*sleep_ms)(void *ctx, uint32_t ms);
} RosieCuToolHost;

typedef struct {
    const RosieCuToolHost     *host;
    void                      *host_ctx;
    RosieCuTileEngine         *tiles;
    RosieCuTracker            *tracker;
    RosieCuMemory             *mem;
    RosieCuExecutor           *exec;
    RosieIconAtlas             icon_atlas;

    /* Telemetry for benchmarking & debug overlays */
    uint64_t                   hover_probes;
    uint64_t                   atlas_hits;
    uint64_t                   scroll_steps_saved;
    uint64_t                   watch_frames_filtered;
    uint64_t                   diff_checks;
} RosieCuToolbelt;

/* Results for individual universal tools */
typedef struct {
    uint32_t    som_id;
    RosieCuRect rect;
    char        text[128];
    const char *quadrant;   /* "top-left", "top-right", "bottom-left", "bottom-right", "center" */
    float       score;
} RosieFindTextHit;

typedef struct {
    bool        found;
    bool        from_atlas_cache;
    char        tooltip[128];
    RosieCuRect popup_rect;
    uint64_t    icon_dhash64;
} RosieHoverProbeResult;

typedef struct {
    bool        changed;
    uint32_t    dirty_tiles;
    uint32_t    semantic_tiles;
    RosieCuRect changed_bbox;
} RosieDiffResult;

typedef struct {
    bool        found;
    bool        hit_end;
    uint32_t    steps_taken;
    int32_t     total_scroll_dy;
    RosieCuRect target_rect;
    char        matched_text[128];
} RosieScrollUntilResult;

typedef struct {
    bool        settled;
    bool        timed_out;
    uint32_t    frames_observed;
    uint32_t    semantic_events;
    uint32_t    cyclic_ignored;
    uint32_t    elapsed_ms;
    RosieCuRect changed_roi; /* union bounding box of all non-cyclic dirty tiles observed */
} RosieWatchCalmResult;

typedef struct {
    bool  agreed;         /* true iff both shifted/scaled views converged within `agree_px` */
    float px;             /* sub-patch consensus X (average of both views if agreed) */
    float py;             /* sub-patch consensus Y */
    float divergence_px;  /* Euclidean distance between view-1 and view-2 predictions */
} RosieParallaxResult;

void rosie_cu_tools_init(RosieCuToolbelt *tb, const RosieCuToolHost *host, void *host_ctx,
                         RosieCuTileEngine *tiles, RosieCuTracker *tracker,
                         RosieCuMemory *mem, RosieCuExecutor *exec);

/* Tool 1: Pull-based On-Demand Text Radar returning ALL matches with quadrant + box size. */
size_t rosie_cu_tool_find_text(const RosieSceneGraph *scene, const char *query,
                               RosieFindTextHit *hits_out, size_t max_hits);

/* Tool 3: Pure-math Parallax Consensus evaluator (sub-patch averaging + hallucination gate). */
RosieParallaxResult rosie_cu_tool_parallax_combine(float x1, float y1, float x2, float y2,
                                                   float agree_px);

/* Tool 5: Tactile Hover Tooltip Probe (checks UI-JIT Icon Atlas first -> moves pointer ->
 * catches tooltip popup via 0.1ms HashME diff -> micro-OCRs ONLY popup -> caches forever!). */
RosieHoverProbeResult rosie_cu_tool_hover_probe(RosieCuToolbelt *tb, const char *app_id,
                                                int32_t x, int32_t y, uint32_t dwell_ms);

/* Lookup a previously learned icon tooltip by perceptual dhash64 (0 ms, 0 hover!). */
const RosieIconAtlasEntry *rosie_cu_atlas_lookup(const RosieIconAtlas *atlas,
                                                 const char *app_id, uint64_t dhash64);

/* Lookup a previously hover-learned icon by user instruction + live RGB888 dHash verification
 * (< 1 ms, 0 VLM calls, immune to stale layout shifts!). Returns true if score >= 0.70 and live patch matches. */
bool rosie_cu_atlas_find_by_query(const RosieIconAtlas *atlas, const char *app_id,
                                  const char *instruction,
                                  const uint8_t *rgb, int32_t W, int32_t H,
                                  int32_t *x_out, int32_t *y_out, float *score_out);

/* Atomic binary persistence with magic header + CRC32 integrity verification (`icon_atlas.bin`). */
bool rosie_cu_atlas_save(const RosieIconAtlas *atlas, const char *path);
bool rosie_cu_atlas_load(RosieIconAtlas *atlas, const char *path);

/* Tool 6: Automatic 0.1ms Vulkan/HashME "What Just Changed" Diff Lens. */
RosieDiffResult rosie_cu_tool_diff_after_action(RosieCuToolbelt *tb);

/* Tool 7: Scoped On-Demand OS Accessibility Inspector (returns formatted compact text). */
size_t rosie_cu_tool_read_a11y(RosieCuToolbelt *tb, RosieCuRect roi, char *out, size_t out_cap);

/* Tool 8: HashME-Tracked Smart Scroll stopping the ms `query` enters viewport or page ends. */
RosieScrollUntilResult rosie_cu_tool_scroll_until(RosieCuToolbelt *tb, const char *query,
                                                  int32_t anchor_x, int32_t anchor_y,
                                                  int32_t wheel_dy, uint32_t max_steps);

/* Tool 9: 32-Frame Animation Cycle-Filtered Progress Watcher (0 LLM calls while spinning!). */
RosieWatchCalmResult rosie_cu_tool_watch_until_calm(RosieCuToolbelt *tb, RosieCuRect roi,
                                                    uint32_t quiet_frames_needed,
                                                    uint32_t max_frames, uint32_t poll_ms);

/* Tool 10a: Bank-2 Working-Memory Scratchpad (`remember` / `recall`). */
bool   rosie_cu_tool_remember(RosieCuToolbelt *tb, const char *key, const char *value,
                              uint32_t step_idx, uint64_t now_us);
size_t rosie_cu_tool_recall(const RosieCuToolbelt *tb, char *out, size_t out_cap);

/* Tool 10b: Chronotope Physics-Compensated Click on a live moving track_id. */
RosieExecOutcome rosie_cu_tool_click_moving(RosieCuToolbelt *tb, uint32_t track_id,
                                            uint64_t state_hash, bool user_confirmed,
                                            uint64_t now_us);

/* Format the unified tool manifest string injected into Cortex prompts. */
size_t rosie_cu_tools_format_manifest(char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_TOOLS_H */
