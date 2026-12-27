/* Pure C17 Durable Workflow State Store (`src/core/rosie_workflow_state.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Single Responsibility (SRP):
 *   Owns all persistent per-workflow runtime reliability state in one atomic file
 *   (`<data_dir>/rosie/workflow_state/<slug>.state`):
 *     1. Idempotency Hash Ring (64-slot FIFO FNV-1a64 ring — prevents duplicate processing)
 *     2. SRE Circuit Breaker   (consecutive failure counter + open/closed state + auto-reset)
 *     3. Step Checkpoint       (`next_step_idx` + full `RosieWorkflowVars` snapshot for clean resume)
 */
#ifndef ROSIE_CORE_WORKFLOW_STATE_H
#define ROSIE_CORE_WORKFLOW_STATE_H

#include "core/rosie_workflow.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_WF_DEDUPE_RING_CAP        64u
#define ROSIE_WF_DEFAULT_BREAKER_THRESH  3u

typedef struct {
    bool              valid;
    uint32_t          next_step_idx;
    int64_t           saved_us;
    RosieWorkflowVars vars;
} RosieWfCheckpoint;

typedef struct {
    /* 1) Idempotency FIFO ring of 64-bit FNV-1a fingerprints */
    uint64_t          dedupe_hashes[ROSIE_WF_DEDUPE_RING_CAP];
    uint32_t          dedupe_count;   /* [0 .. ROSIE_WF_DEDUPE_RING_CAP] */
    uint32_t          dedupe_head;    /* next write slot modulo cap */

    /* 2) SRE Circuit Breaker */
    uint32_t          consecutive_failures;
    bool              circuit_open;
    int64_t           last_failure_us;
    int64_t           last_success_us;
    char              last_error[180];

    /* 3) Step-level checkpoint for mid-run resume */
    RosieWfCheckpoint ckpt;
} RosieWorkflowState;

/* Initialize a clean empty state struct. */
void rosie_wf_state_init(RosieWorkflowState *st);

/* Deterministic 64-bit FNV-1a hash with whitespace trimming & internal space collapse so
 * trivial formatting jitter never defeats deduplication. */
uint64_t rosie_wf_fnv1a64_normalized(const char *text);

/* Idempotency ring operations */
bool rosie_wf_state_dedupe_seen(const RosieWorkflowState *st, uint64_t hash);
void rosie_wf_state_dedupe_record(RosieWorkflowState *st, uint64_t hash);

/* SRE Circuit Breaker state machine:
 *   - Scheduled runs are blocked while `circuit_open == true` (prevents failure storms).
 *   - Manual runs (`!triggered_by_schedule`) are always allowed so the user can recover & reset. */
bool rosie_wf_state_circuit_allows(const RosieWorkflowState *st, bool triggered_by_schedule);
void rosie_wf_state_record_success(RosieWorkflowState *st, int64_t now_us);
void rosie_wf_state_record_failure(RosieWorkflowState *st, const char *reason,
                                   int64_t now_us, uint32_t trip_threshold);
void rosie_wf_state_reset_health(RosieWorkflowState *st);

/* Step checkpoint management */
void rosie_wf_state_save_checkpoint(RosieWorkflowState *st, uint32_t next_step_idx,
                                    const RosieWorkflowVars *vars, int64_t now_us);
void rosie_wf_state_clear_checkpoint(RosieWorkflowState *st);

/* Default state directory (`~/.local/share/rosie/workflow_state` or `%APPDATA%\Rosie\workflow_state`).
 * Caller owns returned string and frees with free(). */
char *rosie_wf_state_default_dir(void);
char *rosie_wf_state_path_for_slug(const char *slug);

/* Pure serialization & atomic file persistence */
bool   rosie_wf_state_parse(const char *text, RosieWorkflowState *out);
size_t rosie_wf_state_format(const RosieWorkflowState *st, char *out, size_t out_cap);
bool   rosie_wf_state_load(RosieWorkflowState *st, const char *path);
bool   rosie_wf_state_save(const RosieWorkflowState *st, const char *path);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_STATE_H */
