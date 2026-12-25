/* Pure C17 Hierarchical Manageable Task Queue (`RosieTaskQueue`).
 *
 * Splits complex long-horizon goals (15-50+ steps) into controllable, isolated, checkpointed
 * sub-tasks (Phases) so small local 4B-8B models keep crisp short-horizon focus while NEVER
 * losing facts across phases:
 *   1. Zero overhead on short goals: `rosie_cu_queue_should_split()` leaves simple goals intact.
 *   2. Supports BOTH deterministic user-defined phase lists (`A || B || C`) AND automatic
 *      LLM phase decomposition (`PHASE: ... | GOAL: ... | EXPECT: ...`).
 *   3. Carries verified `AUTO_FACTS` + 1-line `COMPLETED_PHASES` across clean phase resets
 *      within a strict `<= 700 byte` handoff budget (zero context rot even at step 40+).
 *   4. Full live phase controls: checkpoint pause/approve, skip, retry, dynamic append,
 *      and tail re-planning without touching already-completed phases.
 *   5. Crash-safe atomic disk persistence (`rosie_cu_queue_save` / `rosie_cu_queue_load`)
 *      using `rosie_fs_write_atomic()` — resumes exact unfinished phase + all facts!
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland dependencies (Linux, Windows, macOS).
 */
#ifndef ROSIE_CORE_CU_QUEUE_H
#define ROSIE_CORE_CU_QUEUE_H

#include "core/rosie_cu_ledger.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_QUEUE_MAX_TASKS         8
#define ROSIE_QUEUE_MAX_FACTS        32
#define ROSIE_QUEUE_DEFAULT_BUDGET   12u

typedef enum {
    ROSIE_TASK_PENDING = 0,
    ROSIE_TASK_RUNNING = 1,
    ROSIE_TASK_CHECKPOINT = 2,
    ROSIE_TASK_DONE = 3,
    ROSIE_TASK_SKIPPED = 4,
    ROSIE_TASK_FAILED = 5
} RosieSubTaskStatus;

typedef struct {
    uint32_t           id;                  /* 1-based stable phase ID */
    RosieSubTaskStatus status;
    uint32_t           step_budget;         /* independent local step cap for this phase */
    uint32_t           steps_used;
    uint32_t           retries;
    uint32_t           max_retries;
    char               title[96];
    char               goal[256];
    char               expected_output[128];
    char               result_summary[220];
} RosieSubTask;

typedef struct {
    char key[40];
    char value[128];
    char source[24];
} RosieQueueFact;

typedef struct {
    uint32_t       version;
    bool           checkpoint_mode;         /* true = pause for user approval between phases */
    char           mission_goal[512];
    RosieSubTask   tasks[ROSIE_QUEUE_MAX_TASKS];
    uint32_t       n_tasks;
    uint32_t       active_idx;
    RosieQueueFact facts[ROSIE_QUEUE_MAX_FACTS];
    uint32_t       n_facts;
    uint32_t       total_steps_used;
    uint32_t       phases_completed;
    uint32_t       phases_skipped;
    uint32_t       phases_retried;
} RosieTaskQueue;

void        rosie_cu_queue_init(RosieTaskQueue *q, const char *mission_goal, bool checkpoint_mode);
const char *rosie_cu_queue_status_name(RosieSubTaskStatus st);

/* Heuristic gate: returns true when a goal is genuinely multi-phase (explicit `||` / `\n`,
 * >= 2 distinct URLs, or >= 220 chars with >= 5 distinct action clauses). */
bool rosie_cu_queue_should_split(const char *goal);

/* System prompt instructing any LLM to decompose a long goal into 2..5 self-contained phases
 * (or reply `SINGLE` when the goal belongs cleanly in one focused phase). */
const char *rosie_cu_queue_splitter_prompt(void);

/* Universal Natural-Language Mid-Flight Steering Interpreter (zero hardcoded keywords!).
 * Classifies ANY natural user utterance (EN/TR/any language) into a structured queue operation. */
typedef enum {
    ROSIE_STEER_ADJUST = 0,     /* tweak/guide current step without changing queue structure */
    ROSIE_STEER_ADD_PHASE,      /* append a new manageable phase to the end of the queue */
    ROSIE_STEER_REPLAN_TAIL,    /* revise remaining pending phases (keep completed phases & facts!) */
    ROSIE_STEER_SKIP_PHASE,     /* skip current phase and advance to next */
    ROSIE_STEER_RETRY_PHASE,    /* restart current phase cleanly */
    ROSIE_STEER_PAUSE,          /* pause execution */
    ROSIE_STEER_RESUME,         /* resume execution */
    ROSIE_STEER_APPROVE,        /* approve current checkpoint / confirm */
    ROSIE_STEER_STOP            /* stop mission cleanly (persisting queue for later resume) */
} RosieSteerIntentKind;

typedef struct {
    RosieSteerIntentKind kind;
    char                 title[96];
    char                 arg[256];
} RosieSteerIntent;

const char *rosie_cu_queue_steer_prompt(void);
size_t      rosie_cu_queue_build_steer_prompt(const RosieTaskQueue *q, const char *user_note,
                                              char *out, size_t out_cap);
bool        rosie_cu_queue_parse_steer_intent(const char *raw_llm, const char *fallback_note,
                                              RosieSteerIntent *out);

/* Parse deterministic user-delimited phases (`A || B || C` or newline-separated).
 * Returns number of phases added (0 if no explicit delimiter was present). */
uint32_t rosie_cu_queue_parse_explicit(RosieTaskQueue *q, const char *goal);

/* Parse LLM splitter output (`PHASE: <title> | GOAL: <goal> | EXPECT: <expect>` or plain lines). */
uint32_t rosie_cu_queue_parse_llm_phases(RosieTaskQueue *q, const char *raw);

/* Append one manageable sub-task (safe both during setup and dynamically mid-flight!). */
bool rosie_cu_queue_add_task(RosieTaskQueue *q, const char *title, const char *goal,
                             const char *expected_output, uint32_t step_budget);

/* Dynamically replace ONLY pending tasks after `active_idx` (preserves all completed phases!). */
uint32_t rosie_cu_queue_replan_tail(RosieTaskQueue *q, const char *raw_llm_phases);

/* Carryover fact management: upsert, absorb from a phase's `RosieCuLedger`, and seed next phase. */
void rosie_cu_queue_set_fact(RosieTaskQueue *q, const char *key, const char *value, const char *source);
void rosie_cu_queue_absorb_ledger(RosieTaskQueue *q, const RosieCuLedger *ledger);
void rosie_cu_queue_seed_ledger(const RosieTaskQueue *q, RosieCuLedger *ledger_out);

/* Phase lifecycle transitions */
RosieSubTask *rosie_cu_queue_current(RosieTaskQueue *q);
const RosieSubTask *rosie_cu_queue_current_const(const RosieTaskQueue *q);
bool rosie_cu_queue_mark_running(RosieTaskQueue *q);
bool rosie_cu_queue_complete_current(RosieTaskQueue *q, const char *result_summary, uint32_t steps_used);
bool rosie_cu_queue_skip_current(RosieTaskQueue *q, const char *reason);
bool rosie_cu_queue_retry_current(RosieTaskQueue *q);
bool rosie_cu_queue_fail_current(RosieTaskQueue *q, const char *reason, uint32_t steps_used);
bool rosie_cu_queue_advance(RosieTaskQueue *q);
bool rosie_cu_queue_has_remaining(const RosieTaskQueue *q);

/* Compact prompt handoff (`<= 700 bytes`): completed phase summaries + carried-over facts! */
size_t rosie_cu_queue_format_handoff(const RosieTaskQueue *q, char *out, size_t out_cap);

/* Build a concise prompt for re-planning remaining phases when a phase fails or user steers. */
size_t rosie_cu_queue_build_replan_prompt(const RosieTaskQueue *q, const char *feedback,
                                          char *out, size_t out_cap);

/* Crash-safe atomic JSON persistence (save after every phase, resume across restarts!). */
bool rosie_cu_queue_save(const RosieTaskQueue *q, const char *path);
bool rosie_cu_queue_load(RosieTaskQueue *q, const char *path);

/* Serialize compact queue JSON object (`{"active":...,"total":...,"tasks":[...]}`) for status IPC. */
size_t rosie_cu_queue_format_json(const RosieTaskQueue *q, char *out, size_t out_cap);

/* Human-readable summary table for CLI `rosie agent queue`. */
size_t rosie_cu_queue_format_pretty(const RosieTaskQueue *q, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_QUEUE_H */
