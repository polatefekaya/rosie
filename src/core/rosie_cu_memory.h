/* Pure C17 Zero-Amnesia 4-Bank Memory Architecture (Block 4).
 *
 * Replaces fragile rolling chat histories with 4 deterministic hardware-like C17 banks:
 *   - Bank 1: Immutable Constraint Registers (Mitigating Task Drift, 2026)
 *             Hard C17 pre-execution filters unbypassable by any LLM!
 *   - Bank 2: Active Task Blackboard (ATMem, 2026)
 *             Typed variables with lifecycle (FOUND / NEEDED_NOW / CONSUMED / STALE).
 *   - Bank 3: WeaveMem Streaming Anchor + Interval Dynamics (arXiv:2612.34096) +
 *             Compositor Freshness Bit (`compositor_damaged`) per background window!
 *   - Bank 4: Causal Episode Graph + O(1) Dead-End Ban Table (BacktrackAgent, ACL 2025)
 *             Prevents infinite click-loops & supports instant inverse backtracking!
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_MEMORY_H
#define ROSIE_CORE_CU_MEMORY_H

#include "core/rosie_cu_retina.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_MEM_MAX_CONSTRAINTS  32
#define ROSIE_MEM_MAX_BLACKBOARD   64
#define ROSIE_MEM_MAX_WINDOWS      32
#define ROSIE_MEM_MAX_INTERVALS    16
#define ROSIE_MEM_MAX_EPISODES    128
#define ROSIE_MEM_MAX_DEAD_ENDS   128

/* ---------------- Bank 1: Immutable Constraint Registers ---------------- */

typedef enum {
    ROSIE_CONS_DENY_APP = 0,          /* forbid any action targeting matching app_id */
    ROSIE_CONS_DENY_TEXT_SUBSTR = 1,  /* forbid typing/clicking matching dangerous pattern (e.g. rm -rf) */
    ROSIE_CONS_CONFIRM_SUBSTR = 2,    /* require user confirmation before matching action */
    ROSIE_CONS_WINDOW_FENCE = 3       /* restrict all actions strictly to `fence_win_id` */
} RosieConstraintKind;

typedef enum {
    ROSIE_GATE_ALLOW = 0,
    ROSIE_GATE_REQUIRE_CONFIRM = 1,
    ROSIE_GATE_BLOCKED = 2
} RosieGateVerdict;

typedef struct {
    RosieConstraintKind kind;
    char                pattern[96];
    uint64_t            fence_win_id;
    char                reason[128];
} RosieConstraint;

/* ---------------- Bank 2: Active Task Blackboard (ATMem) ---------------- */

typedef enum {
    ROSIE_REG_FOUND = 0,
    ROSIE_REG_NEEDED_NOW = 1,
    ROSIE_REG_CONSUMED = 2,
    ROSIE_REG_STALE = 3
} RosieRegStatus;

typedef struct {
    char           key[64];
    char           value[256];
    RosieRegStatus status;
    uint64_t       source_win_id;
    RosieCuRect    proof_rect;
    uint64_t       updated_us;
} RosieTaskRegister;

/* ---------------- Bank 3: WeaveMem Anchor + Interval + Freshness ---------------- */

typedef struct {
    uint64_t timestamp_us;
    char     delta_text[128]; /* AOI-style distilled interval narration (no raw image bloat!) */
} RosieIntervalDelta;

typedef struct {
    uint64_t           win_id;
    char               app_id[96];
    uint64_t           anchor_struct_hash;
    uint64_t           anchor_time_us;
    char               anchor_summary[192];
    char               snapshot_path[256]; /* versioned v0, v1, ... screenshot if captured */
    bool               compositor_damaged; /* hardware freshness bit driven by Retina */
    RosieIntervalDelta intervals[ROSIE_MEM_MAX_INTERVALS];
    uint32_t           interval_head;
    uint32_t           interval_count;
} RosieWindowMemory;

/* ---------------- Bank 4: Causal Episode Graph & Dead-End Ban Table ---------------- */

typedef enum {
    ROSIE_EP_VERIFIED = 0,
    ROSIE_EP_NOOP_FAILED = 1,
    ROSIE_EP_UNDONE = 2
} RosieEpisodeOutcome;

typedef struct {
    uint32_t            step_id;
    uint32_t            goal_step_idx;
    uint64_t            state_hash_before;
    uint64_t            state_hash_after;
    uint64_t            action_sig;       /* hash(action_kind + target + payload) */
    char                action_desc[128];
    char                inverse_hint[64]; /* e.g. "Ctrl+Z", "Escape", "Alt+Left" */
    RosieEpisodeOutcome outcome;
    uint64_t            timestamp_us;
} RosieEpisodeNode;

typedef struct {
    uint64_t state_hash;
    uint64_t action_sig;
} RosieDeadEndEntry;

typedef struct {
    /* Bank 1 */
    RosieConstraint   constraints[ROSIE_MEM_MAX_CONSTRAINTS];
    uint32_t          n_constraints;

    /* Bank 2 */
    RosieTaskRegister regs[ROSIE_MEM_MAX_BLACKBOARD];
    uint32_t          n_regs;

    /* Bank 3 */
    RosieWindowMemory windows[ROSIE_MEM_MAX_WINDOWS];
    uint32_t          n_windows;

    /* Bank 4 */
    RosieEpisodeNode  episodes[ROSIE_MEM_MAX_EPISODES];
    uint32_t          n_episodes;
    uint32_t          next_step_id;
    RosieDeadEndEntry dead_ends[ROSIE_MEM_MAX_DEAD_ENDS];
    uint32_t          n_dead_ends;
} RosieCuMemory;

void rosie_cu_mem_init(RosieCuMemory *m);
void rosie_cu_mem_reset_run(RosieCuMemory *m); /* keeps Bank 1 default safety laws intact */

/* Bank 1 API */
bool rosie_cu_mem_add_constraint(RosieCuMemory *m, RosieConstraintKind kind,
                                 const char *pattern, uint64_t fence_win_id, const char *reason);
RosieGateVerdict rosie_cu_mem_check_gate(const RosieCuMemory *m, uint64_t win_id,
                                         const char *app_id, const char *action_text,
                                         const char **reason_out);

/* Bank 2 API */
bool rosie_cu_mem_set_reg(RosieCuMemory *m, const char *key, const char *value,
                          RosieRegStatus status, uint64_t src_win_id, RosieCuRect proof_rect,
                          uint64_t now_us);
bool rosie_cu_mem_set_reg_status(RosieCuMemory *m, const char *key, RosieRegStatus status);
const RosieTaskRegister *rosie_cu_mem_get_reg(const RosieCuMemory *m, const char *key);
size_t rosie_cu_mem_format_needed(const RosieCuMemory *m, char *out, size_t out_cap);

/* Bank 3 API */
void rosie_cu_mem_record_anchor(RosieCuMemory *m, uint64_t win_id, const char *app_id,
                                uint64_t struct_hash, const char *summary,
                                const char *snapshot_path, uint64_t now_us);
void rosie_cu_mem_record_interval(RosieCuMemory *m, uint64_t win_id, const char *delta_text,
                                  uint64_t now_us);
void rosie_cu_mem_mark_window_damaged(RosieCuMemory *m, uint64_t win_id);
bool rosie_cu_mem_is_window_fresh(const RosieCuMemory *m, uint64_t win_id);

/* Bank 4 API */
uint64_t rosie_cu_mem_action_sig(const char *action_desc);
uint32_t rosie_cu_mem_record_episode(RosieCuMemory *m, uint32_t goal_step_idx,
                                     uint64_t state_before, uint64_t state_after,
                                     const char *action_desc, const char *inverse_hint,
                                     RosieEpisodeOutcome outcome, uint64_t now_us);
bool rosie_cu_mem_is_dead_end(const RosieCuMemory *m, uint64_t state_hash, uint64_t action_sig);
/* Pop the most recent verified reversible step for backtracking, marking it UNDONE. */
const RosieEpisodeNode *rosie_cu_mem_pop_undo(RosieCuMemory *m);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_MEMORY_H */
