/* Pure C17 UI-JIT Learning Engine — Tracing-JIT Compiler + Topological UI SLAM (Block 5).
 *
 * Inspired by EAM (arXiv:2605.12294), UI-KOBE (arXiv:2605.29534), and LuaJIT/V8:
 *   - Tier 1 (Topological UI SLAM): persistent graph of UI states & verified transitions
 *     with empirical reliability stats (`success_cnt / attempts`, `median_settle_ms`)
 *   - Tier 2 (Anti-Unification Generalizer): diffs 2+ concrete traces to extract `$slot`
 *     parameters automatically (zero LLM fine-tuning!)
 *   - Tier 3 (Guarded Fast-Path Compilation + Single-Step Deoptimization):
 *     executes compiled paths at 0 LLM calls / 0% drift; if an app UI update breaks ONE
 *     step's guard, deoptimizes ONLY that 1 step, self-heals the edge, and resumes!
 *   - Endian-safe binary persistence with CRC32 integrity check.
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_UIJIT_H
#define ROSIE_CORE_CU_UIJIT_H

#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_scene.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_UIJIT_MAX_NODES      256
#define ROSIE_UIJIT_MAX_EDGES      512
#define ROSIE_UIJIT_MAX_PATH        24
#define ROSIE_UIJIT_MAX_SLOTS        8

typedef struct {
    uint64_t node_hash;
    char     app_id[64];
    char     label_hint[96];
    uint32_t visit_count;
} RosieUiJitNode;

typedef struct {
    uint32_t          edge_id;
    uint64_t          from_node;
    uint64_t          to_node;
    char              workflow_key[64];  /* e.g. "export_pdf", "resume_session" */
    uint32_t          step_ordinal;
    RosieCuActionKind action_kind;
    RosieUiRole       target_role;
    char              target_label[96];  /* invariant UI label anchor */
    uint64_t          target_dhash;      /* visual patch fallback anchor */
    char              payload_tpl[192];  /* literal or "$arg0" anti-unified slot! */
    char              slot_name[32];     /* non-empty if parameterized */
    uint32_t          success_cnt;
    uint32_t          fail_cnt;
    uint32_t          median_settle_ms;
    bool              compiled_hot;
} RosieUiJitEdge;

typedef struct {
    char key[32];
    char value[192];
} RosieUiJitSlotBinding;

typedef enum {
    ROSIE_JIT_STEP_READY = 0,       /* guard passed -> execute `action_out` with 0 LLM calls! */
    ROSIE_JIT_DEOPT_SINGLE_STEP = 1,/* app UI changed -> wake Cortex ONLY for this 1 step! */
    ROSIE_JIT_WORKFLOW_DONE = 2,
    ROSIE_JIT_COLD_MISS = 3
} RosieJitStepStatus;

typedef struct {
    RosieJitStepStatus status;
    uint32_t           edge_id;
    RosieCuAction      action_out;
    const char        *reason;
} RosieJitStepResult;

typedef struct {
    RosieUiJitNode nodes[ROSIE_UIJIT_MAX_NODES];
    uint32_t       n_nodes;
    RosieUiJitEdge edges[ROSIE_UIJIT_MAX_EDGES];
    uint32_t       n_edges;
    uint32_t       next_edge_id;
    uint64_t       compiled_hits;
    uint64_t       deopt_recoveries;
} RosieUiJitGraph;

void rosie_uijit_init(RosieUiJitGraph *g);

/* Compute a dynamic-text-tolerant topological node fingerprint from a SceneGraph. */
uint64_t rosie_uijit_fingerprint_node(const RosieSceneGraph *scene);

/* Tier 1: Record an observed transition (active execution OR opt-in passive shadow mapping). */
uint32_t rosie_uijit_observe_transition(RosieUiJitGraph *g,
                                        const char *workflow_key, uint32_t step_ordinal,
                                        uint64_t from_node, uint64_t to_node,
                                        const char *app_id,
                                        RosieCuActionKind kind, RosieUiRole role,
                                        const char *target_label, uint64_t target_dhash,
                                        const char *payload, uint32_t settle_ms, bool succeeded);

/* Tier 2: Anti-Unification Generalizer — compares a newly observed payload against an
 * existing edge for the same `(workflow_key, step_ordinal, from_node)` and automatically
 * promotes differing literals into `$arg0`, `$arg1`, ...! Returns true if generalized. */
bool rosie_uijit_anti_unify(RosieUiJitGraph *g, const char *workflow_key,
                            uint32_t step_ordinal, const char *new_payload);

/* Tier 3: Guarded Fast-Path Step — checks live SceneGraph & TileEngine guards for
 * `(workflow_key, step_ordinal)`. Returns READY (0 LLM calls!) or DEOPT_SINGLE_STEP. */
RosieJitStepResult rosie_uijit_step_compiled(RosieUiJitGraph *g,
                                             const char *workflow_key, uint32_t step_ordinal,
                                             const RosieSceneGraph *scene,
                                             const RosieUiJitSlotBinding *slots, size_t n_slots);

/* Self-heal a broken edge after single-step Cortex deoptimization finds the moved/renamed UI! */
bool rosie_uijit_patch_edge(RosieUiJitGraph *g, uint32_t edge_id,
                            const char *new_target_label, uint64_t new_target_dhash,
                            uint64_t new_to_node);

/* Shortest reliable path search (Dijkstra weighted by reliability & settle latency).
 * Writes ordered edge_ids into `edges_out` and returns path length (0 if unreachable). */
uint32_t rosie_uijit_plan_path(const RosieUiJitGraph *g, uint64_t start_node, uint64_t goal_node,
                               uint32_t *edges_out, uint32_t max_edges);

/* Binary persistence with magic header + CRC32 integrity verification. */
bool rosie_uijit_save(const RosieUiJitGraph *g, const char *path);
bool rosie_uijit_load(RosieUiJitGraph *g, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_UIJIT_H */
