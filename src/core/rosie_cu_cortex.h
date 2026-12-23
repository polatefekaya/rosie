/* Pure C17 Pluggable Model Cortex & Unified 7-Block Stateless Orchestrator (Block 7).
 *
 * Keeps small local models (`gemma4:e4b`) 100% drift-free via:
 *   - Fixed tiny stateless packet (<1.2K tokens: Goal + Current Step + Bank-2 NEEDED_NOW
 *     Blackboard + Compact SceneGraph + Banned Dead-End hints)
 *   - Hard llama.cpp GBNF grammar (`ROSIE_CU_ACTION_GBNF`) — physically impossible to ramble
 *   - Priority Cascade: Kill-Switch -> AAPT (<5ms) -> UI-JIT (0 LLM) -> Cortex (1-step / Deopt)
 *   - Automatic UI-JIT Single-Step Self-Healing when an app moves a button!
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_CORTEX_H
#define ROSIE_CORE_CU_CORTEX_H

#include "core/rosie_cu_aapt.h"
#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_uijit.h"

#ifdef __cplusplus
extern "C" {
#endif

/* llama.cpp GBNF grammar strictly constraining local 4B/8B Cortex output to valid actions. */
extern const char *const ROSIE_CU_ACTION_GBNF;

typedef enum {
    ROSIE_CTX_ACT_CLICK = 0,
    ROSIE_CTX_ACT_TYPE,
    ROSIE_CTX_ACT_KEY,
    ROSIE_CTX_ACT_ZOOM,
    ROSIE_CTX_ACT_WAIT,
    ROSIE_CTX_ACT_ASK_USER,
    ROSIE_CTX_ACT_DONE,
    ROSIE_CTX_ACT_ABORT
} RosieCortexActionKind;

typedef struct {
    RosieCortexActionKind kind;
    uint32_t              som_id;
    RosieCuRect           zoom_rect;
    uint32_t              wait_ms;
    char                  text[256];
    char                  inverse_hint[64];
} RosieCortexDecision;

/* Pluggable Cortex Vtable (Local Gemma 4 E4B GBNF | Local 8B Zoom Grounder | Frontier Cloud). */
typedef struct {
    const char *name;
    bool (*decide_step)(void *ctx, const char *stateless_prompt,
                        const RosieCuRoiImage *optional_crop,
                        char *raw_out, size_t raw_cap);
} RosieCortexBackend;

typedef enum {
    ROSIE_ORCH_STEP_AAPT_FAST = 0,  /* handled in < 5ms by AAPT with 0 LLM calls */
    ROSIE_ORCH_STEP_UIJIT_HOT,      /* handled by UI-JIT compiled bytecode with 0 LLM calls */
    ROSIE_ORCH_STEP_CORTEX_OK,      /* handled by stateless 1-step Cortex call */
    ROSIE_ORCH_STEP_DEOPT_HEALED,   /* UI-JIT guard failed -> Cortex solved 1 step & patched graph */
    ROSIE_ORCH_WAIT_IN_FLIGHT,      /* CommitJIT lease active */
    ROSIE_ORCH_NEED_USER_CONFIRM,   /* Bank-1 gate or Cortex ASK -> show Rosie HUD prompt */
    ROSIE_ORCH_BLOCKED_SAFETY,      /* Bank-1 immutable constraint blocked hallucinated action */
    ROSIE_ORCH_DONE,
    ROSIE_ORCH_KILLED,
    ROSIE_ORCH_FAILED
} RosieOrchStatus;

typedef struct {
    RosieOrchStatus  status;
    RosieExecOutcome exec;
    char             hud_message[256];
    bool             used_llm;
} RosieOrchTickResult;

typedef struct {
    RosieCuMemory             mem;
    RosieCuExecutor           exec;
    RosieAaptTree             aapt;
    RosieUiJitGraph           uijit;
    const RosieCortexBackend *cortex;
    void                     *cortex_ctx;

    char                      goal[256];
    char                      workflow_key[64];
    uint32_t                  current_step;
    RosieUiJitSlotBinding     slots[ROSIE_UIJIT_MAX_SLOTS];
    size_t                    n_slots;

    uint64_t                  total_ticks;
    uint64_t                  llm_calls;
    uint64_t                  uijit_fast_steps;
    uint64_t                  aapt_fast_steps;
    uint64_t                  safety_blocks;
    uint64_t                  dead_end_avoids;
} RosieCuOrchestrator;

void rosie_cu_orch_init(RosieCuOrchestrator *o,
                        const RosieCuInputBackend *input,
                        const RosieCortexBackend *cortex, void *cortex_ctx);

void rosie_cu_orch_start_goal(RosieCuOrchestrator *o, const char *goal,
                              const char *workflow_key,
                              const RosieUiJitSlotBinding *slots, size_t n_slots);

/* Build the fixed-size (<1.2K token) anti-drift prompt packet for stateless 1-step Cortex. */
size_t rosie_cu_cortex_build_prompt(const RosieCuOrchestrator *o,
                                    const RosieSceneGraph *scene,
                                    const char *deopt_hint,
                                    char *out, size_t out_cap);

/* Parse & validate GBNF-constrained action string (`CLICK 3`, `TYPE 2 "hello"`, `ASK "..."`). */
bool rosie_cu_parse_cortex_action(const char *raw, RosieCortexDecision *out);

/* Execute ONE deterministic orchestration tick across all 7 blocks:
 *   Kill-Switch -> AAPT -> UI-JIT -> Cortex (or Single-Step Deopt) -> Bank-1 -> CommitJIT -> Chronotope. */
RosieOrchTickResult rosie_cu_orch_tick(RosieCuOrchestrator *o,
                                       const RosieCuTileEngine *tiles,
                                       const RosieCuTracker *trk,
                                       const RosieSceneGraph *scene,
                                       bool user_confirmed,
                                       uint64_t now_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_CORTEX_H */
