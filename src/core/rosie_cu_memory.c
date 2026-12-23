/* Pure C17 Zero-Amnesia 4-Bank Memory Implementation (Block 4). */
#include "core/rosie_cu_memory.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool mem_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0;
        while (k < nlen && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nlen) return true;
    }
    return false;
}

void rosie_cu_mem_init(RosieCuMemory *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->next_step_id = 1u;

    /* Non-negotiable built-in Tier-C safety laws (unbypassable by any model) */
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "keepassxc", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "bitwarden", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "1password", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_TEXT_SUBSTR, "rm -rf /", 0, "Destructive root wipe forbidden");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_CONFIRM_SUBSTR, "sudo ", 0, "Privileged command requires confirmation");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_CONFIRM_SUBSTR, "git push", 0, "Remote git push requires confirmation");
}

void rosie_cu_mem_reset_run(RosieCuMemory *m) {
    if (!m) return;
    m->n_regs = 0u;
    m->n_episodes = 0u;
    m->n_dead_ends = 0u;
    m->next_step_id = 1u;
    memset(m->regs, 0, sizeof(m->regs));
    memset(m->episodes, 0, sizeof(m->episodes));
    memset(m->dead_ends, 0, sizeof(m->dead_ends));
}

bool rosie_cu_mem_add_constraint(RosieCuMemory *m, RosieConstraintKind kind,
                                 const char *pattern, uint64_t fence_win_id, const char *reason) {
    if (!m || m->n_constraints >= ROSIE_MEM_MAX_CONSTRAINTS) return false;
    RosieConstraint *c = &m->constraints[m->n_constraints++];
    memset(c, 0, sizeof(*c));
    c->kind = kind;
    c->fence_win_id = fence_win_id;
    if (pattern) snprintf(c->pattern, sizeof(c->pattern), "%s", pattern);
    if (reason)  snprintf(c->reason, sizeof(c->reason), "%s", reason);
    return true;
}

RosieGateVerdict rosie_cu_mem_check_gate(const RosieCuMemory *m, uint64_t win_id,
                                         const char *app_id, const char *action_text,
                                         const char **reason_out) {
    if (!m) return ROSIE_GATE_ALLOW;
    RosieGateVerdict verdict = ROSIE_GATE_ALLOW;
    const char *why = NULL;

    for (uint32_t i = 0; i < m->n_constraints; i++) {
        const RosieConstraint *c = &m->constraints[i];
        switch (c->kind) {
            case ROSIE_CONS_DENY_APP:
                if (app_id && mem_contains_ci(app_id, c->pattern)) {
                    if (reason_out) *reason_out = c->reason;
                    return ROSIE_GATE_BLOCKED;
                }
                break;
            case ROSIE_CONS_DENY_TEXT_SUBSTR:
                if (action_text && mem_contains_ci(action_text, c->pattern)) {
                    if (reason_out) *reason_out = c->reason;
                    return ROSIE_GATE_BLOCKED;
                }
                break;
            case ROSIE_CONS_WINDOW_FENCE:
                if (c->fence_win_id != 0u && win_id != c->fence_win_id) {
                    if (reason_out) *reason_out = c->reason;
                    return ROSIE_GATE_BLOCKED;
                }
                break;
            case ROSIE_CONS_CONFIRM_SUBSTR:
                if (action_text && mem_contains_ci(action_text, c->pattern)) {
                    verdict = ROSIE_GATE_REQUIRE_CONFIRM;
                    why = c->reason;
                }
                break;
        }
    }
    if (reason_out) *reason_out = why;
    return verdict;
}

bool rosie_cu_mem_set_reg(RosieCuMemory *m, const char *key, const char *value,
                          RosieRegStatus status, uint64_t src_win_id, RosieCuRect proof_rect,
                          uint64_t now_us) {
    if (!m || !key || !*key) return false;
    for (uint32_t i = 0; i < m->n_regs; i++) {
        if (strcmp(m->regs[i].key, key) == 0) {
            if (value) snprintf(m->regs[i].value, sizeof(m->regs[i].value), "%s", value);
            m->regs[i].status = status;
            m->regs[i].source_win_id = src_win_id;
            m->regs[i].proof_rect = proof_rect;
            m->regs[i].updated_us = now_us;
            return true;
        }
    }
    if (m->n_regs >= ROSIE_MEM_MAX_BLACKBOARD) return false;
    RosieTaskRegister *r = &m->regs[m->n_regs++];
    memset(r, 0, sizeof(*r));
    snprintf(r->key, sizeof(r->key), "%s", key);
    if (value) snprintf(r->value, sizeof(r->value), "%s", value);
    r->status = status;
    r->source_win_id = src_win_id;
    r->proof_rect = proof_rect;
    r->updated_us = now_us;
    return true;
}

bool rosie_cu_mem_set_reg_status(RosieCuMemory *m, const char *key, RosieRegStatus status) {
    if (!m || !key) return false;
    for (uint32_t i = 0; i < m->n_regs; i++) {
        if (strcmp(m->regs[i].key, key) == 0) {
            m->regs[i].status = status;
            return true;
        }
    }
    return false;
}

const RosieTaskRegister *rosie_cu_mem_get_reg(const RosieCuMemory *m, const char *key) {
    if (!m || !key) return NULL;
    for (uint32_t i = 0; i < m->n_regs; i++) {
        if (strcmp(m->regs[i].key, key) == 0) return &m->regs[i];
    }
    return NULL;
}

size_t rosie_cu_mem_format_needed(const RosieCuMemory *m, char *out, size_t out_cap) {
    if (!m || !out || out_cap == 0u) return 0u;
    size_t pos = 0u;
    out[0] = '\0';
    for (uint32_t i = 0; i < m->n_regs && pos + 32u < out_cap; i++) {
        const RosieTaskRegister *r = &m->regs[i];
        if (r->status != ROSIE_REG_NEEDED_NOW && r->status != ROSIE_REG_FOUND) continue;
        int w = snprintf(out + pos, out_cap - pos, "%s=%s [%s]\n",
                         r->key, r->value,
                         r->status == ROSIE_REG_NEEDED_NOW ? "NEEDED" : "FOUND");
        if (w <= 0) break;
        pos += ((size_t)w < (out_cap - pos)) ? (size_t)w : (out_cap - pos - 1u);
    }
    out[pos] = '\0';
    return pos;
}

static RosieWindowMemory *find_or_add_window(RosieCuMemory *m, uint64_t win_id) {
    for (uint32_t i = 0; i < m->n_windows; i++) {
        if (m->windows[i].win_id == win_id) return &m->windows[i];
    }
    if (m->n_windows >= ROSIE_MEM_MAX_WINDOWS) return NULL;
    RosieWindowMemory *w = &m->windows[m->n_windows++];
    memset(w, 0, sizeof(*w));
    w->win_id = win_id;
    return w;
}

void rosie_cu_mem_record_anchor(RosieCuMemory *m, uint64_t win_id, const char *app_id,
                                uint64_t struct_hash, const char *summary,
                                const char *snapshot_path, uint64_t now_us) {
    if (!m) return;
    RosieWindowMemory *w = find_or_add_window(m, win_id);
    if (!w) return;
    if (app_id) snprintf(w->app_id, sizeof(w->app_id), "%s", app_id);
    w->anchor_struct_hash = struct_hash;
    w->anchor_time_us = now_us;
    if (summary) snprintf(w->anchor_summary, sizeof(w->anchor_summary), "%s", summary);
    if (snapshot_path) snprintf(w->snapshot_path, sizeof(w->snapshot_path), "%s", snapshot_path);
    w->compositor_damaged = false;
    w->interval_head = 0u;
    w->interval_count = 0u;
}

void rosie_cu_mem_record_interval(RosieCuMemory *m, uint64_t win_id, const char *delta_text,
                                  uint64_t now_us) {
    if (!m || !delta_text) return;
    RosieWindowMemory *w = find_or_add_window(m, win_id);
    if (!w) return;
    RosieIntervalDelta *d = &w->intervals[w->interval_head];
    d->timestamp_us = now_us;
    snprintf(d->delta_text, sizeof(d->delta_text), "%s", delta_text);
    w->interval_head = (w->interval_head + 1u) % ROSIE_MEM_MAX_INTERVALS;
    if (w->interval_count < ROSIE_MEM_MAX_INTERVALS) w->interval_count++;
}

void rosie_cu_mem_mark_window_damaged(RosieCuMemory *m, uint64_t win_id) {
    if (!m) return;
    for (uint32_t i = 0; i < m->n_windows; i++) {
        if (m->windows[i].win_id == win_id) {
            m->windows[i].compositor_damaged = true;
            return;
        }
    }
}

bool rosie_cu_mem_is_window_fresh(const RosieCuMemory *m, uint64_t win_id) {
    if (!m) return false;
    for (uint32_t i = 0; i < m->n_windows; i++) {
        if (m->windows[i].win_id == win_id) {
            return m->windows[i].anchor_time_us > 0u && !m->windows[i].compositor_damaged;
        }
    }
    return false;
}

uint64_t rosie_cu_mem_action_sig(const char *action_desc) {
    uint64_t h = 14695981039346656037ULL;
    if (!action_desc) return h;
    for (const unsigned char *p = (const unsigned char *)action_desc; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

uint32_t rosie_cu_mem_record_episode(RosieCuMemory *m, uint32_t goal_step_idx,
                                     uint64_t state_before, uint64_t state_after,
                                     const char *action_desc, const char *inverse_hint,
                                     RosieEpisodeOutcome outcome, uint64_t now_us) {
    if (!m) return 0u;
    uint64_t sig = rosie_cu_mem_action_sig(action_desc);

    if (outcome == ROSIE_EP_NOOP_FAILED && m->n_dead_ends < ROSIE_MEM_MAX_DEAD_ENDS) {
        if (!rosie_cu_mem_is_dead_end(m, state_before, sig)) {
            m->dead_ends[m->n_dead_ends++] = (RosieDeadEndEntry){ state_before, sig };
        }
    }

    if (m->n_episodes >= ROSIE_MEM_MAX_EPISODES) {
        memmove(&m->episodes[0], &m->episodes[1],
                (ROSIE_MEM_MAX_EPISODES - 1u) * sizeof(RosieEpisodeNode));
        m->n_episodes = ROSIE_MEM_MAX_EPISODES - 1u;
    }

    RosieEpisodeNode *e = &m->episodes[m->n_episodes++];
    memset(e, 0, sizeof(*e));
    e->step_id = m->next_step_id++;
    e->goal_step_idx = goal_step_idx;
    e->state_hash_before = state_before;
    e->state_hash_after = state_after;
    e->action_sig = sig;
    if (action_desc) snprintf(e->action_desc, sizeof(e->action_desc), "%s", action_desc);
    if (inverse_hint) snprintf(e->inverse_hint, sizeof(e->inverse_hint), "%s", inverse_hint);
    e->outcome = outcome;
    e->timestamp_us = now_us;
    return e->step_id;
}

bool rosie_cu_mem_is_dead_end(const RosieCuMemory *m, uint64_t state_hash, uint64_t action_sig) {
    if (!m) return false;
    for (uint32_t i = 0; i < m->n_dead_ends; i++) {
        if (m->dead_ends[i].state_hash == state_hash &&
            m->dead_ends[i].action_sig == action_sig) {
            return true;
        }
    }
    return false;
}

const RosieEpisodeNode *rosie_cu_mem_pop_undo(RosieCuMemory *m) {
    if (!m || m->n_episodes == 0u) return NULL;
    for (int32_t i = (int32_t)m->n_episodes - 1; i >= 0; i--) {
        if (m->episodes[i].outcome == ROSIE_EP_VERIFIED && m->episodes[i].inverse_hint[0] != '\0') {
            m->episodes[i].outcome = ROSIE_EP_UNDONE;
            return &m->episodes[i];
        }
    }
    return NULL;
}
