/* Pure C17 Hard Pre-Action & Post-Action Verification Contracts (`RosieCuContracts`).
 *
 * Eliminates the three #1 real-world desktop computer-use failure modes deterministically:
 *   1. Pre-Type Focus Contract (`rosie_cu_contract_pre_type`):
 *        Never blind-types into an unfocused browser/app window. Either verifies editable focus,
 *        auto-focuses an unambiguous single input box (0 extra LLM calls!), or rejects with an
 *        actionable list of candidate input controls.
 *   2. Post-Action Effect Contract (`rosie_cu_contract_post_action`):
 *        Verifies deterministic state change after mutating actions via URL, window/title,
 *        structural hash, editable focus, typed value reflection, terminal delta, or pixel tiles.
 *   3. Pre-DONE Evidence Contract (`rosie_cu_contract_pre_done`):
 *        Refuses premature `DONE` when the last mutating action failed / produced zero effect or
 *        when planned substeps remain unexecuted (with an anti-loop rejection cap).
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_CONTRACTS_H
#define ROSIE_CORE_CU_CONTRACTS_H

#include "core/rosie_agent.h"
#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_CONTRACT_PASS     = 0,
    ROSIE_CONTRACT_AUTO_FIX = 1, /* deterministic recovery available (e.g. auto_focus_som_id) */
    ROSIE_CONTRACT_REJECT   = 2  /* block action and feed `hint` into next decision step */
} RosieContractStatus;

typedef struct {
    RosieContractStatus status;
    uint32_t            auto_focus_som_id; /* 1-based SceneGraph som_id when status == AUTO_FIX */
    char                reason[192];
    char                hint[256];
} RosieContractVerdict;

/* Returns true if `app_id` is a terminal emulator where keyboard typing always goes to stdin. */
bool rosie_cu_app_is_terminal(const char *app_id);

/* Contract 1: Verify an editable control is focused (or `target_som_id` points to one) BEFORE typing. */
RosieContractVerdict rosie_cu_contract_pre_type(
    const RosieSceneGraph *scene,
    uint32_t               target_som_id
);

/* Contract 2: Verify deterministic post-action evidence after a mutating UI step. */
RosieContractVerdict rosie_cu_contract_post_action(
    RosieAgentActionKind   kind,
    const char            *typed_text,
    const RosieSceneGraph *before,
    const RosieSceneGraph *after,
    uint32_t               changed_tiles,
    const char            *term_delta
);

/* Contract 3: Verify `DONE` is backed by actual verified progress rather than a failed/no-op tail. */
RosieContractVerdict rosie_cu_contract_pre_done(
    bool        had_mutating_action,
    bool        last_mutating_ok,
    uint32_t    plan_idx,
    uint32_t    n_plan_steps,
    const char *done_arg,
    uint32_t    prior_done_rejections
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_CONTRACTS_H */
