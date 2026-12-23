/* Pure C17 Real-Time Execution & CommitJIT Transactional Core Implementation (Block 6). */
#include "core/rosie_cu_exec.h"

#include <stdio.h>
#include <string.h>

void rosie_cu_exec_init(RosieCuExecutor *ex, const RosieCuInputBackend *input) {
    if (!ex) return;
    memset(ex, 0, sizeof(*ex));
    ex->input = input;
    atomic_init(&ex->killed, false);
    ex->next_lease_id = 1u;
    ex->inject_lead_ms = 12.0f;
}

void rosie_cu_exec_kill(RosieCuExecutor *ex) {
    if (!ex) return;
    atomic_store(&ex->killed, true);
    ex->active_lease_id = 0u;
    if (ex->input && ex->input->release_all) {
        ex->input->release_all();
    }
}

void rosie_cu_exec_clear_kill(RosieCuExecutor *ex) {
    if (!ex) return;
    atomic_store(&ex->killed, false);
}

bool rosie_cu_exec_is_killed(const RosieCuExecutor *ex) {
    return ex && atomic_load(&ex->killed);
}

static void build_action_desc(const RosieCuAction *act, char *buf, size_t cap) {
    switch (act->kind) {
        case ROSIE_ACT_CLICK:
            snprintf(buf, cap, "click(som=%u,trk=%u,%.0f,%.0f)",
                     act->som_id, act->pending.track_id, act->pending.orig_x, act->pending.orig_y);
            break;
        case ROSIE_ACT_DOUBLE_CLICK:
            snprintf(buf, cap, "dblclick(som=%u,%.0f,%.0f)",
                     act->som_id, act->pending.orig_x, act->pending.orig_y);
            break;
        case ROSIE_ACT_RIGHT_CLICK:
            snprintf(buf, cap, "rclick(som=%u,%.0f,%.0f)",
                     act->som_id, act->pending.orig_x, act->pending.orig_y);
            break;
        case ROSIE_ACT_TYPE_TEXT:
            snprintf(buf, cap, "type(%.80s)", act->text);
            break;
        case ROSIE_ACT_KEY_COMBO:
            snprintf(buf, cap, "key(%.80s)", act->text);
            break;
        case ROSIE_ACT_SCROLL:
            snprintf(buf, cap, "scroll(%d,%d)", act->scroll_dx, act->scroll_dy);
            break;
    }
}

RosieExecOutcome rosie_cu_exec_dispatch(RosieCuExecutor *ex,
                                        RosieCuMemory *mem,
                                        const RosieCuTileEngine *tiles,
                                        const RosieCuTracker *trk,
                                        uint64_t state_hash_before,
                                        const RosieCuAction *act,
                                        bool user_confirmed,
                                        uint64_t now_us) {
    RosieExecOutcome out;
    memset(&out, 0, sizeof(out));
    if (!ex || !act) {
        out.status = ROSIE_EXEC_BLOCKED_SAFETY;
        out.reason = "invalid-args";
        return out;
    }

    /* 1. Hardware Escape Kill-Switch Gate */
    if (atomic_load(&ex->killed)) {
        out.status = ROSIE_EXEC_KILLED;
        out.reason = "hardware-kill-switch";
        return out;
    }

    char desc[160];
    build_action_desc(act, desc, sizeof(desc));
    uint64_t sig = rosie_cu_mem_action_sig(desc);

    /* 2. Bank-1 Immutable Constraint Gate (unbypassable by any LLM!) */
    if (mem) {
        const char *why = NULL;
        RosieGateVerdict gv = rosie_cu_mem_check_gate(mem, act->win_id, act->app_id,
                                                      act->text[0] ? act->text : desc, &why);
        if (gv == ROSIE_GATE_BLOCKED) {
            out.status = ROSIE_EXEC_BLOCKED_SAFETY;
            out.reason = why ? why : "blocked-by-constraint";
            return out;
        }
        if (gv == ROSIE_GATE_REQUIRE_CONFIRM && !user_confirmed) {
            out.status = ROSIE_EXEC_NEED_CONFIRM;
            out.reason = why ? why : "confirmation-required";
            return out;
        }

        /* 3. Bank-4 Dead-End Ban Check (forbids repeating failed no-op actions!) */
        if (rosie_cu_mem_is_dead_end(mem, state_hash_before, sig)) {
            out.status = ROSIE_EXEC_BANNED_DEAD_END;
            out.reason = "action-banned-for-this-state";
            return out;
        }
    }

    /* 4. CommitJIT Fenced Work Lease (blocks duplicate submits while previous action is in-flight!) */
    if (ex->active_lease_id != 0u && now_us < ex->lease_expires_us &&
        ex->lease_action_sig == sig && ex->lease_state_before == state_hash_before) {
        out.status = ROSIE_EXEC_IN_FLIGHT_LEASE;
        out.lease_id = ex->active_lease_id;
        out.reason = "fenced-lease-in-flight";
        return out;
    }

    /* 5. Chronotope EODA Live Retargeting for pointer actions */
    int32_t target_x = (int32_t)act->pending.orig_x;
    int32_t target_y = (int32_t)act->pending.orig_y;
    bool is_pointer = (act->kind == ROSIE_ACT_CLICK || act->kind == ROSIE_ACT_DOUBLE_CLICK ||
                       act->kind == ROSIE_ACT_RIGHT_CLICK || act->kind == ROSIE_ACT_SCROLL);
    if (is_pointer && (trk || tiles)) {
        out.retarget = rosie_cu_retarget_action(trk, tiles, &act->pending, now_us, ex->inject_lead_ms);
        if (out.retarget.decision == ROSIE_RETARGET_REDECIDE) {
            out.status = ROSIE_EXEC_REDECIDE_MOVED;
            out.reason = out.retarget.reason ? out.retarget.reason : "target-invalidated";
            return out;
        }
        target_x = (int32_t)(out.retarget.out_x + 0.5f);
        target_y = (int32_t)(out.retarget.out_y + 0.5f);
    }

    /* 6. Final kill-switch double check & inject through platform input vtable */
    if (atomic_load(&ex->killed)) {
        out.status = ROSIE_EXEC_KILLED;
        out.reason = "hardware-kill-switch";
        return out;
    }

    bool ok = true;
    if (ex->input) {
        switch (act->kind) {
            case ROSIE_ACT_CLICK:
                ok = ex->input->click ? ex->input->click(target_x, target_y, 1, false) : false;
                break;
            case ROSIE_ACT_DOUBLE_CLICK:
                ok = ex->input->click ? ex->input->click(target_x, target_y, 1, true) : false;
                break;
            case ROSIE_ACT_RIGHT_CLICK:
                ok = ex->input->click ? ex->input->click(target_x, target_y, 3, false) : false;
                break;
            case ROSIE_ACT_SCROLL:
                ok = ex->input->scroll ? ex->input->scroll(target_x, target_y, act->scroll_dx, act->scroll_dy) : false;
                break;
            case ROSIE_ACT_TYPE_TEXT:
                ok = ex->input->type_utf8 ? ex->input->type_utf8(act->text) : false;
                break;
            case ROSIE_ACT_KEY_COMBO:
                ok = ex->input->key_combo ? ex->input->key_combo(act->text) : false;
                break;
        }
    }

    if (!ok) {
        out.status = ROSIE_EXEC_NOOP_FAILED;
        out.reason = "input-backend-failed";
        return out;
    }

    /* Open CommitJIT fenced lease until settle reconciliation completes */
    uint32_t budget_ms = act->settle_budget_ms ? act->settle_budget_ms : 600u;
    ex->active_lease_id = ex->next_lease_id++;
    ex->lease_action_sig = sig;
    ex->lease_state_before = state_hash_before;
    ex->lease_expires_us = now_us + (uint64_t)budget_ms * 1000ULL;

    out.status = ROSIE_EXEC_COMMITTED;
    out.lease_id = ex->active_lease_id;
    out.reason = "dispatched-under-lease";
    return out;
}

RosieExecStatus rosie_cu_exec_reconcile(RosieCuExecutor *ex,
                                        RosieCuMemory *mem,
                                        uint32_t goal_step_idx,
                                        uint64_t state_hash_after,
                                        bool tile_semantic_changed,
                                        const char *action_desc,
                                        const char *inverse_hint,
                                        uint64_t now_us) {
    if (!ex || ex->active_lease_id == 0u) return ROSIE_EXEC_COMMITTED;
    bool changed = (state_hash_after != ex->lease_state_before) || tile_semantic_changed;

    if (changed) {
        if (mem) {
            rosie_cu_mem_record_episode(mem, goal_step_idx, ex->lease_state_before,
                                        state_hash_after, action_desc, inverse_hint,
                                        ROSIE_EP_VERIFIED, now_us);
        }
        ex->active_lease_id = 0u;
        return ROSIE_EXEC_COMMITTED;
    }

    if (now_us < ex->lease_expires_us) {
        return ROSIE_EXEC_IN_FLIGHT_LEASE;
    }

    /* Settle window expired with ZERO structural or visual change -> ban dead-end! */
    if (mem) {
        rosie_cu_mem_record_episode(mem, goal_step_idx, ex->lease_state_before,
                                    state_hash_after, action_desc, inverse_hint,
                                    ROSIE_EP_NOOP_FAILED, now_us);
    }
    ex->active_lease_id = 0u;
    return ROSIE_EXEC_NOOP_FAILED;
}
