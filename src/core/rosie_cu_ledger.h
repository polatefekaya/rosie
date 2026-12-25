/* Pure C17 Long-Horizon World Ledger, Auto-Fact Indexer, Anti-Cycle Graph & Drift Detector.
 *
 * Solves long-horizon context rot & oscillation loops for small (4B-8B) local agents in ONE
 * fixed-size, zero-heap-fragmentation portable C17 module (`ZERO GLib / ZERO GTK / ZERO OS deps`):
 *   1. Collapsible Milestone Ledger (`M1..M12`): verified milestones collapse into permanent
 *      1-line evidence entries that NEVER get evicted even at step 80.
 *   2. Automatic Deterministic Fact Extractor: indexes URLs, error codes, tokens/IDs, versions,
 *      prices, and shell outputs from every observation without relying on manual `REMEMBER`.
 *   3. Full-Mission Visited `(state_hash, act_sig)` Graph + 2/3-Step Oscillation Cycle Detector:
 *      persists across the entire mission (never wiped by a single successful step!).
 *   4. Semantic Drift Detector: distinguishes wrong-target navigation derailment from intended
 *      navigation so the agent can deterministically `GO_BACK` / retry.
 *   5. Strictly Token-Budgeted Formatter (`<= 900 bytes` even at Step 100 — zero context rot!).
 */
#ifndef ROSIE_CORE_CU_LEDGER_H
#define ROSIE_CORE_CU_LEDGER_H

#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_LEDGER_MAX_MILESTONES  12
#define ROSIE_LEDGER_MAX_FACTS       24
#define ROSIE_LEDGER_MAX_VISITS      128
#define ROSIE_LEDGER_MAX_DEAD_PAIRS  64

typedef enum {
    ROSIE_MS_PENDING  = 0,
    ROSIE_MS_ACTIVE   = 1,
    ROSIE_MS_VERIFIED = 2,
    ROSIE_MS_FAILED   = 3
} RosieMilestoneStatus;

typedef struct {
    RosieMilestoneStatus status;
    uint32_t             steps_spent;
    uint64_t             checkpoint_hash;
    char                 title[160];
    char                 evidence[144];
    char                 checkpoint_url[192];
    char                 checkpoint_app[64];
} RosieLedgerMilestone;

typedef struct {
    char key[40];
    char value[128];
    char source[24];
} RosieLedgerFact;

typedef struct {
    uint64_t state_before;
    uint64_t state_after;
    uint64_t sig_hash;
    char     act_sig[72];
    bool     ok;
} RosieLedgerVisit;

typedef struct {
    uint64_t state_hash;
    uint64_t sig_hash;
    char     act_sig[72];
} RosieLedgerDeadPair;

typedef struct {
    bool drifted;
    bool can_go_back;
    char reason[160];
    char recovery_hint[220];
} RosieDriftVerdict;

typedef struct {
    RosieLedgerMilestone milestones[ROSIE_LEDGER_MAX_MILESTONES];
    uint32_t             n_milestones;
    uint32_t             active_idx;

    RosieLedgerFact      facts[ROSIE_LEDGER_MAX_FACTS];
    uint32_t             n_facts;

    RosieLedgerVisit     visits[ROSIE_LEDGER_MAX_VISITS];
    uint32_t             visit_count;     /* total steps recorded */
    uint32_t             visit_head;      /* ring write index */

    RosieLedgerDeadPair  dead_pairs[ROSIE_LEDGER_MAX_DEAD_PAIRS];
    uint32_t             n_dead_pairs;

    uint32_t             cycle_breaks;
    uint32_t             drift_recoveries;
    uint64_t             last_good_hash;
    char                 last_good_url[192];
    char                 last_good_app[64];
} RosieCuLedger;

void rosie_cu_ledger_init(RosieCuLedger *l);

/* Append a planned milestone (up to ROSIE_LEDGER_MAX_MILESTONES). */
void rosie_cu_ledger_add_milestone(RosieCuLedger *l, const char *title);

/* Mark current active milestone verified with concise evidence, collapsing its history! */
void rosie_cu_ledger_complete_active(RosieCuLedger *l, const char *evidence, const RosieSceneGraph *sc);

/* Rewind active milestone cursor cleanly on BACKSTEP / drift rollback. */
void rosie_cu_ledger_rewind(RosieCuLedger *l, uint32_t steps_back);

/* Upsert a structured key=value fact (bounded ring, deduplicated by key). */
void rosie_cu_ledger_set_fact(RosieCuLedger *l, const char *key, const char *value, const char *source);

/* Automatically extract high-signal facts (errors, uppercase tokens/IDs, versions, prices,
 * URLs, concise shell lines) from any SHELL / READ_SCREEN / WATCH / BRIDGE text output! */
uint32_t rosie_cu_ledger_ingest_text(RosieCuLedger *l, const char *source, const char *text);

/* Record every step transition across the full mission (never wiped on unrelated success!). */
void rosie_cu_ledger_record_step(
    RosieCuLedger *l,
    uint64_t       state_before,
    uint64_t       state_after,
    const char    *act_sig,
    bool           ok,
    const RosieSceneGraph *after_scene
);

/* True if the exact `(state_hash, act_sig)` already failed earlier in this mission. */
bool rosie_cu_ledger_is_dead_at_state(const RosieCuLedger *l, uint64_t state_hash, const char *act_sig);

/* Detect 2-step (`A->B->A->B`) or 3-step (`A->B->C->A->B->C`) oscillation cycles across history. */
bool rosie_cu_ledger_detect_cycle(const RosieCuLedger *l, char *reason_out, size_t reason_cap);

/* Semantic Drift Detector: detect accidental wrong-link derailment on non-navigation clicks. */
RosieDriftVerdict rosie_cu_ledger_check_drift(
    const RosieCuLedger   *l,
    bool                   is_click_action,
    const char            *current_substep,
    const RosieSceneGraph *before,
    const RosieSceneGraph *after
);

/* Format a strictly token-budgeted compact ledger summary (`<= out_cap`, designed <= 900 bytes). */
size_t rosie_cu_ledger_format(const RosieCuLedger *l, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_LEDGER_H */
