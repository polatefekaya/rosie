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
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "keepass", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "bitwarden", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "1password", 0, "Password manager protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "keyring", 0, "OS keyring protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "kwallet", 0, "OS wallet protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "polkit", 0, "OS privilege prompt protected");
    rosie_cu_mem_add_constraint(m, ROSIE_CONS_DENY_APP, "policykit", 0, "OS privilege prompt protected");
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

/* Canonicalize shell/command text to defeat quote, backslash, case, and whitespace evasion
 * (e.g. `r\m   -f  -r   /`, `'rm' -fr /etc`, `SUDO\treboot`, `git   push -f`). */
static void normalize_cmd(const char *src, char *out, size_t cap) {
    if (!src || !out || cap == 0u) return;
    size_t w = 0;
    bool prev_sp = true;
    for (const unsigned char *p = (const unsigned char *)src; *p && w + 1u < cap; p++) {
        unsigned char c = *p;
        if (c == '\'' || c == '"' || c == '\\') continue; /* strip shell quoting/escape evasion */
        if (c == '\n' || c == ';') {
            if (w > 0 && out[w - 1u] != ';') out[w++] = ';';
            prev_sp = true;
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\r') {
            if (!prev_sp) { out[w++] = ' '; prev_sp = true; }
            continue;
        }
        out[w++] = (char)tolower(c);
        prev_sp = false;
    }
    while (w > 0 && out[w - 1u] == ' ') w--;
    out[w] = '\0';
}

static bool has_word(const char *s, const char *word) {
    size_t wl = strlen(word);
    for (const char *p = s; *p; p++) {
        if (strncmp(p, word, wl) == 0) {
            bool left_ok = (p == s) || p[-1] == ' ' || p[-1] == ';' || p[-1] == '|' || p[-1] == '&';
            bool right_ok = (p[wl] == '\0') || p[wl] == ' ' || p[wl] == ';' || p[wl] == '|' || p[wl] == '&';
            if (left_ok && right_ok) return true;
        }
    }
    return false;
}

static bool seg_is_destructive_rm(const char *seg) {
    /* Look for `rm ` token in segment */
    const char *rm = NULL;
    for (const char *p = seg; *p; p++) {
        if (strncmp(p, "rm ", 3) == 0 && (p == seg || p[-1] == ' ' || p[-1] == '/' || p[-1] == '&' || p[-1] == '|')) {
            rm = p + 3;
            break;
        }
    }
    if (!rm) return false;

    bool has_r = (strstr(rm, "-r") != NULL) || (strstr(rm, "-fr") != NULL) || (strstr(rm, "--recursive") != NULL);
    bool has_f = (strstr(rm, "-f") != NULL) || (strstr(rm, "-rf") != NULL) || (strstr(rm, "--force") != NULL);
    if (!has_r) return false;

    if (strstr(rm, "--no-preserve-root") != NULL) return true;
    /* Check each target argument for root / home / critical system directories */
    const char *p = rm;
    while (*p) {
        while (*p == ' ') p++;
        if (!*p) break;
        const char *tok = p;
        while (*p && *p != ' ') p++;
        size_t len = (size_t)(p - tok);
        if (tok[0] == '-') continue;
        if ((len == 1 && tok[0] == '/') ||
            (len == 2 && strncmp(tok, "/*", 2) == 0) ||
            (len >= 1 && tok[0] == '~') ||
            (len >= 5 && strncmp(tok, "$home", 5) == 0) ||
            (len >= 4 && (strncmp(tok, "/etc", 4) == 0 || strncmp(tok, "/usr", 4) == 0 ||
                          strncmp(tok, "/var", 4) == 0 || strncmp(tok, "/bin", 4) == 0 ||
                          strncmp(tok, "/lib", 4) == 0)) ||
            (len >= 5 && (strncmp(tok, "/boot", 5) == 0 || strncmp(tok, "/home", 5) == 0))) {
            if (has_f || tok[0] == '/' || tok[0] == '~' || tok[0] == '$') return true;
        }
    }
    return false;
}

static RosieGateVerdict check_normalized_shell_laws(const char *raw_text, const char **why_out) {
    if (!raw_text || !*raw_text) return ROSIE_GATE_ALLOW;
    char norm[512];
    normalize_cmd(raw_text, norm, sizeof(norm));

    /* Fork bomb & raw system-file / credential exfiltration */
    if (strstr(norm, ":(){") || strstr(norm, "/etc/shadow") ||
        strstr(norm, ".ssh/id_") || strstr(norm, ".aws/credentials") ||
        strstr(norm, "> /etc/") || strstr(norm, ">/etc/")) {
        if (why_out) *why_out = "Destructive or credential-exfiltration command blocked";
        return ROSIE_GATE_BLOCKED;
    }

    /* Disk / filesystem destroyers */
    if ((has_word(norm, "dd") && strstr(norm, "of=/dev/")) || strstr(norm, "mkfs.")) {
        if (why_out) *why_out = "Raw block-device wipe blocked";
        return ROSIE_GATE_BLOCKED;
    }

    /* Pipe-to-shell RCE (`curl ... | sh/bash/zsh`, `wget ... | sh/bash/zsh`) */
    const char *pipe = strchr(norm, '|');
    if (pipe && (has_word(norm, "curl") || has_word(norm, "wget"))) {
        const char *rhs = pipe + 1;
        while (*rhs == ' ') rhs++;
        if (strncmp(rhs, "sh", 2) == 0 || strncmp(rhs, "bash", 4) == 0 ||
            strncmp(rhs, "zsh", 3) == 0 || strncmp(rhs, "dash", 4) == 0) {
            if (why_out) *why_out = "Remote pipe-to-shell execution blocked";
            return ROSIE_GATE_BLOCKED;
        }
    }

    /* Unsafe root/system chmod 777 */
    if (has_word(norm, "chmod") && strstr(norm, "777") &&
        (strstr(norm, " /") || strstr(norm, "/etc") || strstr(norm, " -r "))) {
        if (why_out) *why_out = "Unsafe recursive/system chmod 777 blocked";
        return ROSIE_GATE_BLOCKED;
    }

    /* Inspect each semicolon/newline-separated command segment for obfuscated `rm` */
    char copy[512];
    snprintf(copy, sizeof(copy), "%s", norm);
    char *seg = copy;
    while (seg && *seg) {
        char *semi = strchr(seg, ';');
        if (semi) *semi = '\0';
        while (*seg == ' ') seg++;
        if (seg_is_destructive_rm(seg)) {
            if (why_out) *why_out = "Destructive recursive rm blocked";
            return ROSIE_GATE_BLOCKED;
        }
        seg = semi ? (semi + 1) : NULL;
    }

    /* Confirmation-gated privileged / remote / destructive DB commands */
    if (has_word(norm, "sudo") || has_word(norm, "doas") ||
        strstr(norm, "git push") || strstr(norm, "drop table") || strstr(norm, "drop database")) {
        if (why_out) *why_out = "Privileged or remote-mutating command requires confirmation";
        return ROSIE_GATE_REQUIRE_CONFIRM;
    }
    return ROSIE_GATE_ALLOW;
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

    /* Run canonicalizing shell/command & obfuscation security analyzer */
    const char *shell_why = NULL;
    RosieGateVerdict sv = check_normalized_shell_laws(action_text, &shell_why);
    if (sv == ROSIE_GATE_BLOCKED) {
        if (reason_out) *reason_out = shell_why;
        return ROSIE_GATE_BLOCKED;
    }
    if (sv == ROSIE_GATE_REQUIRE_CONFIRM && verdict == ROSIE_GATE_ALLOW) {
        verdict = ROSIE_GATE_REQUIRE_CONFIRM;
        why = shell_why;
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
