/* Pure C17 Hierarchical Manageable Task Queue Implementation (`RosieTaskQueue`). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_cu_queue.h"
#include "core/rosie_base.h"
#include "core/rosie_intent.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ROSIE_QUEUE_FORMAT_VERSION 1u

static const char *const k_queue_splitter_prompt =
    "You are Rosie's hierarchical mission splitter. Split a complex multi-app or multi-page goal into 2 to 5 clean, independent, ordered PHASES.\n"
    "Rules:\n"
    "- If the goal is already a single simple task on one app/page, reply ONLY with: SINGLE\n"
    "- Group related actions on the SAME app or page into ONE phase (e.g. 'Open URL, fill both inputs, and click Submit' is ONE phase; NEVER create 1-click micro-phases).\n"
    "- Every phase GOAL must be self-contained and explicitly state exact values, URLs, files, or plain-English references to prior facts.\n"
    "- NEVER write angle-bracket placeholders like <id>, <token>, or <error_code> in a GOAL — write 'the Build ID from CARRIED_FACTS' instead!\n"
    "- Keep EVERY requirement from the user's original goal — NEVER drop the final reporting/verification phase.\n"
    "- Format STRICTLY one phase per line:\n"
    "  PHASE: <short 2-5 word title> | GOAL: <concrete actionable phase goal> | EXPECT: <key fact or outcome>\n"
    "Reply ONLY with SINGLE or the PHASE lines, nothing else.";

static const char *const k_queue_steer_prompt =
    "You are Rosie's natural-language live task controller. The user spoke naturally (in any language) while a task queue is active.\n"
    "Classify their intent into ONE exact JSON object:\n"
    "- \"add\": user wants to append an EXTRA task/step AFTER the current work (e.g. 'oh also check X after', 'sonra şunu da yap'). Put a short 2-4 word \"title\" and full concrete \"arg\" goal.\n"
    "- \"replan\": user wants to CHANGE / REPLACE the remaining plan or switch to a DIFFERENT target/destination (e.g. 'forget staging, deploy to prod instead', 'planı değiştir şunu yap'). Put the updated remaining objective in \"arg\".\n"
    "- \"skip\": user wants to skip the current phase and move to the next existing phase (e.g. 'skip this part', 'forget this optional step, move on', 'bu kısmı geç').\n"
    "- \"retry\": user wants to redo/restart the current phase from scratch (e.g. 'try that part again', 'baştan dene').\n"
    "- \"pause\" / \"resume\" / \"approve\" / \"stop\": user wants to pause, continue, approve checkpoint, or stop completely.\n"
    "- \"adjust\": user is giving a small hint/correction for the CURRENT active step without changing the queue (put concise hint in \"arg\").\n"
    "Reply ONLY ONE compact JSON object:\n"
    "{\"intent\":\"adjust|add|replan|skip|retry|pause|resume|approve|stop\",\"title\":\"\",\"arg\":\"\"}";

const char *rosie_cu_queue_splitter_prompt(void) {
    return k_queue_splitter_prompt;
}

const char *rosie_cu_queue_steer_prompt(void) {
    return k_queue_steer_prompt;
}

const char *rosie_cu_queue_status_name(RosieSubTaskStatus st) {
    switch (st) {
        case ROSIE_TASK_PENDING:    return "pending";
        case ROSIE_TASK_RUNNING:    return "running";
        case ROSIE_TASK_CHECKPOINT: return "checkpoint";
        case ROSIE_TASK_DONE:       return "done";
        case ROSIE_TASK_SKIPPED:    return "skipped";
        case ROSIE_TASK_FAILED:     return "failed";
    }
    return "pending";
}

static RosieSubTaskStatus parse_status_name(const char *s) {
    if (!s || !*s) return ROSIE_TASK_PENDING;
    if (rosie_str_ieq(s, "running"))    return ROSIE_TASK_RUNNING;
    if (rosie_str_ieq(s, "checkpoint")) return ROSIE_TASK_CHECKPOINT;
    if (rosie_str_ieq(s, "done"))       return ROSIE_TASK_DONE;
    if (rosie_str_ieq(s, "skipped"))    return ROSIE_TASK_SKIPPED;
    if (rosie_str_ieq(s, "failed"))     return ROSIE_TASK_FAILED;
    return ROSIE_TASK_PENDING;
}

void rosie_cu_queue_init(RosieTaskQueue *q, const char *mission_goal, bool checkpoint_mode) {
    if (!q) return;
    memset(q, 0, sizeof(*q));
    q->version         = ROSIE_QUEUE_FORMAT_VERSION;
    q->checkpoint_mode = checkpoint_mode;
    if (mission_goal && *mission_goal) {
        rosie_strlcpy(q->mission_goal, mission_goal, sizeof(q->mission_goal));
    }
}

bool rosie_cu_queue_should_split(const char *goal) {
    if (!goal || !*goal) return false;
    /* Explicit user phase delimiters always split deterministically */
    if (strstr(goal, "||") != NULL || strchr(goal, '\n') != NULL) return true;

    /* 2+ distinct URLs in one request (e.g. site A -> site B) naturally deserve separate phases! */
    uint32_t url_cnt = 0u;
    for (const char *u = goal; *u; u++) {
        if (strncmp(u, "https://", 8) == 0 || strncmp(u, "http://", 7) == 0) {
            url_cnt++;
            u += 6;
            if (url_cnt >= 2u) return true;
        }
    }

    size_t len = strlen(goal);
    if (len < 280u) return false;

    /* Count clause separators (commas, semicolons, " then ", "->", " finally ", " next ") */
    char low[640];
    size_t cp = len < sizeof(low) - 1u ? len : sizeof(low) - 1u;
    for (size_t i = 0u; i < cp; i++) low[i] = (char)tolower((unsigned char)goal[i]);
    low[cp] = '\0';

    uint32_t clauses = 1u;
    for (const char *p = low; *p; p++) {
        if (*p == ';' || *p == ',') clauses++;
        else if (p[0] == '-' && p[1] == '>') { clauses++; p++; }
        else if (strncmp(p, " then ", 6) == 0) { clauses++; p += 5; }
        else if (strncmp(p, " finally ", 9) == 0) { clauses++; p += 8; }
        else if (strncmp(p, " next ", 6) == 0) { clauses++; p += 5; }
    }
    return clauses >= 6u;
}

bool rosie_cu_queue_add_task(RosieTaskQueue *q, const char *title, const char *goal,
                             const char *expected_output, uint32_t step_budget) {
    if (!q || !goal || !*goal || q->n_tasks >= ROSIE_QUEUE_MAX_TASKS) return false;
    RosieSubTask *t = &q->tasks[q->n_tasks];
    memset(t, 0, sizeof(*t));
    t->id          = q->n_tasks + 1u;
    t->status      = ROSIE_TASK_PENDING;
    t->step_budget = (step_budget >= 4u && step_budget <= 30u) ? step_budget : ROSIE_QUEUE_DEFAULT_BUDGET;
    t->max_retries = 1u;

    rosie_strlcpy(t->goal, goal, sizeof(t->goal));
    rosie_str_trim_inplace(t->goal);
    if (!t->goal[0]) return false;

    if (title && *title) {
        rosie_strlcpy(t->title, title, sizeof(t->title));
        rosie_str_trim_inplace(t->title);
    }
    if (!t->title[0]) {
        /* Derive crisp short title from first <= 42 chars of goal */
        rosie_strlcpy(t->title, t->goal, sizeof(t->title));
        if (strlen(t->title) > 42u) {
            t->title[42] = '\0';
            char *sp = strrchr(t->title, ' ');
            if (sp && sp > t->title + 12) *sp = '\0';
        }
    }
    if (expected_output && *expected_output) {
        rosie_strlcpy(t->expected_output, expected_output, sizeof(t->expected_output));
        rosie_str_trim_inplace(t->expected_output);
    }
    q->n_tasks++;
    return true;
}

uint32_t rosie_cu_queue_parse_explicit(RosieTaskQueue *q, const char *goal) {
    if (!q || !goal || !*goal) return 0u;
    bool has_pipe = (strstr(goal, "||") != NULL);
    bool has_nl   = (strchr(goal, '\n') != NULL);
    if (!has_pipe && !has_nl) return 0u;

    uint32_t added = 0u;
    const char *p = goal;
    while (*p && q->n_tasks < ROSIE_QUEUE_MAX_TASKS) {
        const char *sep = has_pipe ? strstr(p, "||") : strchr(p, '\n');
        size_t len = sep ? (size_t)(sep - p) : strlen(p);
        char chunk[320];
        if (len >= sizeof(chunk)) len = sizeof(chunk) - 1u;
        memcpy(chunk, p, len);
        chunk[len] = '\0';
        rosie_str_trim_inplace(chunk);

        /* Strip optional leading numbering ("1. ", "- ", "Phase 1: ") */
        char *s = chunk;
        while (*s && (isdigit((unsigned char)*s) || *s == '.' || *s == ')' || *s == '-' || *s == '*' || *s == ' ')) {
            s++;
        }
        rosie_str_trim_inplace(s);
        if (strlen(s) >= 4u) {
            /* Optional "Title :: Goal" split inside an explicit phase */
            char *cc = strstr(s, "::");
            if (cc && cc > s) {
                *cc = '\0';
                char *gpart = cc + 2;
                rosie_str_trim_inplace(s);
                rosie_str_trim_inplace(gpart);
                if (rosie_cu_queue_add_task(q, s, gpart, NULL, ROSIE_QUEUE_DEFAULT_BUDGET)) added++;
            } else {
                if (rosie_cu_queue_add_task(q, NULL, s, NULL, ROSIE_QUEUE_DEFAULT_BUDGET)) added++;
            }
        }
        if (!sep) break;
        p = sep + (has_pipe ? 2u : 1u);
    }
    return added;
}

static bool ci_prefix(const char *s, const char *pfx) {
    while (*pfx) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*pfx)) return false;
        s++; pfx++;
    }
    return true;
}

static const char *ci_find(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return NULL;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0u;
        while (k < nl && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nl) return p;
    }
    return NULL;
}

static uint32_t parse_phases_into(RosieTaskQueue *q, const char *raw) {
    if (!q || !raw || !*raw) return 0u;
    const char *trim = raw;
    while (*trim && isspace((unsigned char)*trim)) trim++;
    if (*trim == '{') return 0u;
    if (ci_prefix(trim, "SINGLE") && (trim[6] == '\0' || isspace((unsigned char)trim[6]) || trim[6] == '.')) {
        return 0u;
    }

    uint32_t added = 0u;
    const char *p = raw;
    while (*p && q->n_tasks < ROSIE_QUEUE_MAX_TASKS) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        char line[512];
        if (len >= sizeof(line)) len = sizeof(line) - 1u;
        memcpy(line, p, len);
        line[len] = '\0';
        rosie_str_trim_inplace(line);

        char *s = line;
        while (*s && (isdigit((unsigned char)*s) || *s == '.' || *s == ')' || *s == '-' || *s == '*' || *s == ' ')) {
            s++;
        }
        rosie_str_trim_inplace(s);

        if (strlen(s) >= 6u && strchr(s, '{') == NULL) {
            char title[96] = "";
            char goal[256] = "";
            char expect[128] = "";

            const char *gp = ci_find(s, "| GOAL:");
            if (!gp) gp = ci_find(s, "GOAL:");
            const char *ep = ci_find(s, "| EXPECT:");
            if (!ep) ep = ci_find(s, "EXPECT:");

            if (gp) {
                /* Extract title from before `gp` (stripping optional `PHASE:`) */
                const char *ts = s;
                if (ci_prefix(ts, "PHASE:")) ts += 6;
                else if (ci_prefix(ts, "PHASE ")) {
                    ts += 6;
                    while (*ts && isdigit((unsigned char)*ts)) ts++;
                    if (*ts == ':') ts++;
                }
                size_t tlen = (gp > ts) ? (size_t)(gp - ts) : 0u;
                if (tlen >= sizeof(title)) tlen = sizeof(title) - 1u;
                memcpy(title, ts, tlen);
                title[tlen] = '\0';
                rosie_str_trim_inplace(title);

                const char *gs = gp + (gp[0] == '|' ? 7 : 5);
                const char *ge = (ep && ep > gs) ? ep : (s + strlen(s));
                size_t glen = (size_t)(ge - gs);
                if (glen >= sizeof(goal)) glen = sizeof(goal) - 1u;
                memcpy(goal, gs, glen);
                goal[glen] = '\0';
                rosie_str_trim_inplace(goal);

                if (ep) {
                    const char *es = ep + (ep[0] == '|' ? 9 : 7);
                    rosie_strlcpy(expect, es, sizeof(expect));
                    rosie_str_trim_inplace(expect);
                }
            } else {
                if (ci_prefix(s, "PHASE:")) s += 6;
                rosie_str_trim_inplace(s);
                rosie_strlcpy(goal, s, sizeof(goal));
            }

            if (strlen(goal) >= 5u &&
                rosie_cu_queue_add_task(q, title[0] ? title : NULL, goal, expect[0] ? expect : NULL,
                                        ROSIE_QUEUE_DEFAULT_BUDGET)) {
                added++;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    return added;
}

uint32_t rosie_cu_queue_parse_llm_phases(RosieTaskQueue *q, const char *raw) {
    if (!q) return 0u;
    q->n_tasks    = 0u;
    q->active_idx = 0u;
    return parse_phases_into(q, raw);
}

uint32_t rosie_cu_queue_replan_tail(RosieTaskQueue *q, const char *raw_llm_phases) {
    if (!q || !raw_llm_phases || !*raw_llm_phases) return 0u;
    /* Atomic tail replace: keep [0 .. active_idx) intact; only commit if >= 1 valid phase parsed */
    RosieTaskQueue tmp = *q;
    uint32_t keep = (tmp.active_idx < tmp.n_tasks) ? tmp.active_idx : tmp.n_tasks;
    tmp.n_tasks = keep;
    uint32_t added = parse_phases_into(&tmp, raw_llm_phases);
    if (added == 0u) return 0u;
    for (uint32_t i = 0u; i < tmp.n_tasks; i++) {
        tmp.tasks[i].id = i + 1u;
    }
    *q = tmp;
    return added;
}

void rosie_cu_queue_set_fact(RosieTaskQueue *q, const char *key, const char *value, const char *source) {
    if (!q || !key || !*key || !value || !*value) return;
    char clean[128];
    rosie_strlcpy(clean, value, sizeof(clean));
    for (char *p = clean; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
    rosie_str_trim_inplace(clean);
    if (!clean[0]) return;

    for (uint32_t i = 0u; i < q->n_facts; i++) {
        if (rosie_str_ieq(q->facts[i].key, key)) {
            rosie_strlcpy(q->facts[i].value, clean, sizeof(q->facts[i].value));
            if (source && *source) rosie_strlcpy(q->facts[i].source, source, sizeof(q->facts[i].source));
            return;
        }
    }

    uint32_t slot = q->n_facts;
    if (slot >= ROSIE_QUEUE_MAX_FACTS) {
        memmove(&q->facts[0], &q->facts[1], (ROSIE_QUEUE_MAX_FACTS - 1u) * sizeof(RosieQueueFact));
        slot = ROSIE_QUEUE_MAX_FACTS - 1u;
    } else {
        q->n_facts++;
    }
    rosie_strlcpy(q->facts[slot].key, key, sizeof(q->facts[slot].key));
    rosie_strlcpy(q->facts[slot].value, clean, sizeof(q->facts[slot].value));
    rosie_strlcpy(q->facts[slot].source, (source && *source) ? source : "phase", sizeof(q->facts[slot].source));
}

void rosie_cu_queue_absorb_ledger(RosieTaskQueue *q, const RosieCuLedger *ledger) {
    if (!q || !ledger) return;
    for (uint32_t i = 0u; i < ledger->n_facts; i++) {
        rosie_cu_queue_set_fact(q, ledger->facts[i].key, ledger->facts[i].value, ledger->facts[i].source);
    }
}

void rosie_cu_queue_seed_ledger(const RosieTaskQueue *q, RosieCuLedger *ledger_out) {
    if (!q || !ledger_out) return;
    for (uint32_t i = 0u; i < q->n_facts; i++) {
        rosie_cu_ledger_set_fact(ledger_out, q->facts[i].key, q->facts[i].value, q->facts[i].source);
    }
}

RosieSubTask *rosie_cu_queue_current(RosieTaskQueue *q) {
    if (!q || q->active_idx >= q->n_tasks) return NULL;
    return &q->tasks[q->active_idx];
}

const RosieSubTask *rosie_cu_queue_current_const(const RosieTaskQueue *q) {
    if (!q || q->active_idx >= q->n_tasks) return NULL;
    return &q->tasks[q->active_idx];
}

bool rosie_cu_queue_mark_running(RosieTaskQueue *q) {
    RosieSubTask *t = rosie_cu_queue_current(q);
    if (!t) return false;
    t->status = ROSIE_TASK_RUNNING;
    return true;
}

bool rosie_cu_queue_complete_current(RosieTaskQueue *q, const char *result_summary, uint32_t steps_used) {
    RosieSubTask *t = rosie_cu_queue_current(q);
    if (!t) return false;
    t->status      = ROSIE_TASK_DONE;
    t->steps_used += steps_used;
    q->total_steps_used += steps_used;
    q->phases_completed++;
    if (result_summary && *result_summary) {
        rosie_strlcpy(t->result_summary, result_summary, sizeof(t->result_summary));
    }
    return true;
}

bool rosie_cu_queue_skip_current(RosieTaskQueue *q, const char *reason) {
    RosieSubTask *t = rosie_cu_queue_current(q);
    if (!t) return false;
    t->status = ROSIE_TASK_SKIPPED;
    q->phases_skipped++;
    if (reason && *reason) rosie_strlcpy(t->result_summary, reason, sizeof(t->result_summary));
    else                   rosie_strlcpy(t->result_summary, "Skipped by user", sizeof(t->result_summary));
    return true;
}

bool rosie_cu_queue_retry_current(RosieTaskQueue *q) {
    RosieSubTask *t = rosie_cu_queue_current(q);
    if (!t) return false;
    t->retries++;
    q->phases_retried++;
    t->status = ROSIE_TASK_PENDING;
    t->result_summary[0] = '\0';
    return true;
}

bool rosie_cu_queue_fail_current(RosieTaskQueue *q, const char *reason, uint32_t steps_used) {
    RosieSubTask *t = rosie_cu_queue_current(q);
    if (!t) return false;
    t->status      = ROSIE_TASK_FAILED;
    t->steps_used += steps_used;
    q->total_steps_used += steps_used;
    if (reason && *reason) rosie_strlcpy(t->result_summary, reason, sizeof(t->result_summary));
    return true;
}

bool rosie_cu_queue_advance(RosieTaskQueue *q) {
    if (!q || q->active_idx >= q->n_tasks) return false;
    q->active_idx++;
    while (q->active_idx < q->n_tasks &&
           (q->tasks[q->active_idx].status == ROSIE_TASK_DONE ||
            q->tasks[q->active_idx].status == ROSIE_TASK_SKIPPED)) {
        q->active_idx++;
    }
    return q->active_idx < q->n_tasks;
}

bool rosie_cu_queue_has_remaining(const RosieTaskQueue *q) {
    if (!q) return false;
    for (uint32_t i = q->active_idx; i < q->n_tasks; i++) {
        if (q->tasks[i].status == ROSIE_TASK_PENDING ||
            q->tasks[i].status == ROSIE_TASK_RUNNING ||
            q->tasks[i].status == ROSIE_TASK_CHECKPOINT) {
            return true;
        }
    }
    return false;
}

size_t rosie_cu_queue_format_handoff(const RosieTaskQueue *q, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!q || q->n_tasks <= 1u) return 0u;

    size_t budget = out_cap < 700u ? out_cap : 700u;
    RosieStr s;
    rosie_str_init(&s, budget);

    const RosieSubTask *cur = rosie_cu_queue_current_const(q);
    if (cur) {
        rosie_str_append_fmt(&s, "MISSION_PHASE (%u/%u): %.64s\n",
                             q->active_idx + 1u, q->n_tasks, cur->title);
    }

    /* Completed phase 1-line summaries */
    bool any_done = false;
    for (uint32_t i = 0u; i < q->n_tasks && i < q->active_idx; i++) {
        if (q->tasks[i].status == ROSIE_TASK_DONE || q->tasks[i].status == ROSIE_TASK_SKIPPED) {
            any_done = true; break;
        }
    }
    if (any_done && s.len + 48u < budget) {
        rosie_str_append(&s, "COMPLETED_PHASES:\n");
        size_t p_cap = (q->n_facts > 0u && budget > 360u) ? (budget - 300u) : (budget - 24u);
        for (uint32_t i = 0u; i < q->active_idx && i < q->n_tasks && s.len + 48u < p_cap; i++) {
            const RosieSubTask *t = &q->tasks[i];
            if (t->status == ROSIE_TASK_DONE) {
                rosie_str_append_fmt(&s, "  [x] P%u %.36s -> %.48s\n",
                                     t->id, t->title, t->result_summary[0] ? t->result_summary : "ok");
            } else if (t->status == ROSIE_TASK_SKIPPED) {
                rosie_str_append_fmt(&s, "  [-] P%u %.36s (skipped)\n", t->id, t->title);
            }
        }
    }

    /* Carried-over verified facts across phases */
    if (q->n_facts > 0u && s.len + 40u < budget) {
        rosie_str_append(&s, "CARRIED_FACTS:\n");
        uint32_t start = (q->n_facts > 10u) ? (q->n_facts - 10u) : 0u;
        for (uint32_t i = start; i < q->n_facts && s.len + 28u < budget; i++) {
            rosie_str_append_fmt(&s, "  - %.28s=%.64s\n", q->facts[i].key, q->facts[i].value);
        }
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

size_t rosie_cu_queue_build_replan_prompt(const RosieTaskQueue *q, const char *feedback,
                                          char *out, size_t out_cap) {
    if (!q || !out || out_cap == 0u) return 0u;
    out[0] = '\0';
    RosieStr s;
    rosie_str_init(&s, 1024u);
    rosie_str_append_fmt(&s, "ORIGINAL MISSION: %.360s\n", q->mission_goal);

    char handoff[700] = "";
    if (rosie_cu_queue_format_handoff(q, handoff, sizeof(handoff)) > 0u) {
        rosie_str_append(&s, handoff);
    }
    if (feedback && *feedback) {
        rosie_str_append_fmt(&s, "NEW_SITUATION_OR_STEERING: %.220s\n", feedback);
    }
    rosie_str_append(&s, "Emit ONLY the revised remaining PHASE lines to finish the mission from here.");
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

/* ---------- Portable Crash-Safe JSON Persistence & Status Serialization ---------- */

size_t rosie_cu_queue_format_json(const RosieTaskQueue *q, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!q) return 0u;

    RosieStr js;
    rosie_str_init(&js, 1024u);
    rosie_str_append_fmt(&js,
        "{\"version\":%u,\"checkpoint\":%s,\"active\":%u,\"total\":%u,"
        "\"done\":%u,\"skipped\":%u,\"retried\":%u,\"steps\":%u,\"goal\":\"",
        q->version ? q->version : ROSIE_QUEUE_FORMAT_VERSION,
        q->checkpoint_mode ? "true" : "false",
        q->active_idx, q->n_tasks,
        q->phases_completed, q->phases_skipped, q->phases_retried, q->total_steps_used);
    rosie_json_append_escaped(&js, q->mission_goal);
    rosie_str_append(&js, "\",\"tasks\":[");
    for (uint32_t i = 0u; i < q->n_tasks; i++) {
        const RosieSubTask *t = &q->tasks[i];
        if (i > 0u) rosie_str_append_char(&js, ',');
        rosie_str_append_fmt(&js, "{\"id\":%u,\"status\":\"%s\",\"budget\":%u,\"steps\":%u,\"retries\":%u,\"title\":\"",
                             t->id, rosie_cu_queue_status_name(t->status),
                             t->step_budget, t->steps_used, t->retries);
        rosie_json_append_escaped(&js, t->title);
        rosie_str_append(&js, "\",\"goal\":\"");
        rosie_json_append_escaped(&js, t->goal);
        rosie_str_append(&js, "\",\"expect\":\"");
        rosie_json_append_escaped(&js, t->expected_output);
        rosie_str_append(&js, "\",\"result\":\"");
        rosie_json_append_escaped(&js, t->result_summary);
        rosie_str_append(&js, "\"}");
    }
    rosie_str_append(&js, "],\"facts\":[");
    for (uint32_t i = 0u; i < q->n_facts; i++) {
        if (i > 0u) rosie_str_append_char(&js, ',');
        rosie_str_append(&js, "{\"k\":\"");
        rosie_json_append_escaped(&js, q->facts[i].key);
        rosie_str_append(&js, "\",\"v\":\"");
        rosie_json_append_escaped(&js, q->facts[i].value);
        rosie_str_append(&js, "\",\"s\":\"");
        rosie_json_append_escaped(&js, q->facts[i].source);
        rosie_str_append(&js, "\"}");
    }
    rosie_str_append(&js, "]}");

    rosie_strlcpy(out, js.data ? js.data : "{}", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&js);
    return written;
}

bool rosie_cu_queue_save(const RosieTaskQueue *q, const char *path) {
    if (!q || !path || !*path) return false;
    size_t cap = 16384u;
    char *buf = (char *)malloc(cap);
    if (!buf) return false;
    size_t len = rosie_cu_queue_format_json(q, buf, cap);
    bool ok = (len > 2u) && rosie_fs_write_atomic(path, buf, len);
    free(buf);
    return ok;
}

/* Minimal zero-dependency JSON object scanner for portable queue reload */
static const char *q_skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

static const char *q_find_key_shallow(const char *obj, const char *key) {
    if (!obj || !key) return NULL;
    const char *p = q_skip_ws(obj);
    if (*p == '{') p++;
    size_t klen = strlen(key);
    int depth = 0;
    while (*p) {
        p = q_skip_ws(p);
        if (!*p) break;
        if (*p == '}') { if (depth == 0) return NULL; depth--; p++; continue; }
        if (*p == '{' || *p == '[') { depth++; p++; continue; }
        if (*p == ']') { if (depth > 0) depth--; p++; continue; }
        if (*p == '"') {
            const char *ks = p + 1;
            p++;
            while (*p && *p != '"') { if (*p == '\\' && p[1]) p++; p++; }
            size_t gl = (size_t)(p - ks);
            if (*p == '"') p++;
            p = q_skip_ws(p);
            if (depth == 0 && *p == ':') {
                p = q_skip_ws(p + 1);
                if (gl == klen && memcmp(ks, key, klen) == 0) return p;
            }
            continue;
        }
        p++;
    }
    return NULL;
}

static bool q_parse_str(const char *p, char *out, size_t cap) {
    if (!p || !out || cap == 0u) return false;
    out[0] = '\0';
    p = q_skip_ws(p);
    if (*p != '"') return false;
    p++;
    size_t o = 0u;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            char c = *p++;
            char put = (c == 'n') ? '\n' : ((c == 't') ? '\t' : ((c == 'r') ? '\r' : c));
            if (o + 1u < cap) out[o++] = put;
        } else {
            if (o + 1u < cap) out[o++] = *p;
            p++;
        }
    }
    out[o] = '\0';
    return true;
}

static bool q_get_str(const char *obj, const char *key, char *out, size_t cap) {
    const char *v = q_find_key_shallow(obj, key);
    return v && q_parse_str(v, out, cap);
}

static bool q_get_u32(const char *obj, const char *key, uint32_t *out) {
    const char *v = q_find_key_shallow(obj, key);
    if (!v || !out || !isdigit((unsigned char)*v)) return false;
    *out = (uint32_t)strtoul(v, NULL, 10);
    return true;
}

static bool q_get_bool(const char *obj, const char *key, bool *out) {
    const char *v = q_find_key_shallow(obj, key);
    if (!v || !out) return false;
    if (strncmp(v, "true", 4) == 0)  { *out = true; return true; }
    if (strncmp(v, "false", 5) == 0) { *out = false; return true; }
    return false;
}

static const char *q_next_array_obj(const char *p, char *obuf, size_t ocap) {
    while (*p) {
        p = q_skip_ws(p);
        if (!*p || *p == ']') return NULL;
        if (*p == ',') { p++; continue; }
        if (*p != '{') { p++; continue; }
        const char *st = p;
        int depth = 0;
        bool in_s = false;
        while (*p) {
            if (*p == '"' && (p == st || p[-1] != '\\')) in_s = !in_s;
            else if (!in_s) {
                if (*p == '{') depth++;
                else if (*p == '}') {
                    depth--;
                    if (depth == 0) { p++; break; }
                }
            }
            p++;
        }
        size_t olen = (size_t)(p - st);
        if (olen >= 2u && olen < ocap) {
            memcpy(obuf, st, olen);
            obuf[olen] = '\0';
            return p;
        }
    }
    return NULL;
}

bool rosie_cu_queue_load(RosieTaskQueue *q, const char *path) {
    if (!q || !path || !*path) return false;
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw || len < 8u) { free(raw); return false; }

    rosie_cu_queue_init(q, "", false);
    (void)q_get_u32(raw, "version", &q->version);
    (void)q_get_bool(raw, "checkpoint", &q->checkpoint_mode);
    (void)q_get_u32(raw, "active", &q->active_idx);
    (void)q_get_u32(raw, "done", &q->phases_completed);
    (void)q_get_u32(raw, "skipped", &q->phases_skipped);
    (void)q_get_u32(raw, "retried", &q->phases_retried);
    (void)q_get_u32(raw, "steps", &q->total_steps_used);
    (void)q_get_str(raw, "goal", q->mission_goal, sizeof(q->mission_goal));

    const char *tasks_arr = q_find_key_shallow(raw, "tasks");
    if (tasks_arr && *tasks_arr == '[') {
        const char *p = tasks_arr + 1;
        char obuf[2048];
        while (q->n_tasks < ROSIE_QUEUE_MAX_TASKS && (p = q_next_array_obj(p, obuf, sizeof(obuf))) != NULL) {
            RosieSubTask *t = &q->tasks[q->n_tasks];
            memset(t, 0, sizeof(*t));
            t->id          = q->n_tasks + 1u;
            t->step_budget = ROSIE_QUEUE_DEFAULT_BUDGET;
            t->max_retries = 1u;
            char st_s[24] = "";
            (void)q_get_u32(obuf, "id", &t->id);
            (void)q_get_str(obuf, "status", st_s, sizeof(st_s));
            t->status = parse_status_name(st_s);
            /* If daemon crashed mid-RUNNING, restore cleanly to PENDING so resume picks it up! */
            if (t->status == ROSIE_TASK_RUNNING || t->status == ROSIE_TASK_CHECKPOINT) {
                t->status = ROSIE_TASK_PENDING;
            }
            (void)q_get_u32(obuf, "budget", &t->step_budget);
            (void)q_get_u32(obuf, "steps", &t->steps_used);
            (void)q_get_u32(obuf, "retries", &t->retries);
            (void)q_get_str(obuf, "title", t->title, sizeof(t->title));
            (void)q_get_str(obuf, "goal", t->goal, sizeof(t->goal));
            (void)q_get_str(obuf, "expect", t->expected_output, sizeof(t->expected_output));
            (void)q_get_str(obuf, "result", t->result_summary, sizeof(t->result_summary));
            if (t->goal[0]) q->n_tasks++;
        }
    }

    const char *facts_arr = q_find_key_shallow(raw, "facts");
    if (facts_arr && *facts_arr == '[') {
        const char *p = facts_arr + 1;
        char obuf[512];
        while ((p = q_next_array_obj(p, obuf, sizeof(obuf))) != NULL) {
            char k[40] = "", v[128] = "", s[24] = "";
            if (q_get_str(obuf, "k", k, sizeof(k)) && q_get_str(obuf, "v", v, sizeof(v))) {
                (void)q_get_str(obuf, "s", s, sizeof(s));
                rosie_cu_queue_set_fact(q, k, v, s);
            }
        }
    }

    if (q->active_idx > q->n_tasks) q->active_idx = q->n_tasks;
    free(raw);
    return q->n_tasks > 0u;
}

size_t rosie_cu_queue_format_pretty(const RosieTaskQueue *q, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!q || q->n_tasks == 0u) {
        rosie_strlcpy(out, "No active or saved task queue.\n", out_cap);
        return strlen(out);
    }

    RosieStr s;
    rosie_str_init(&s, 1024u);
    rosie_str_append_fmt(&s, "Mission: %s\nMode: %s | Phases: %u/%u done | Facts: %u\n",
                         q->mission_goal,
                         q->checkpoint_mode ? "checkpoint (approve per phase)" : "autonomous",
                         q->phases_completed, q->n_tasks, q->n_facts);
    for (uint32_t i = 0u; i < q->n_tasks; i++) {
        const RosieSubTask *t = &q->tasks[i];
        const char *mark = "[ ]";
        if (t->status == ROSIE_TASK_DONE)            mark = "[x]";
        else if (t->status == ROSIE_TASK_RUNNING)    mark = "[>]";
        else if (t->status == ROSIE_TASK_CHECKPOINT) mark = "[?]";
        else if (t->status == ROSIE_TASK_SKIPPED)    mark = "[-]";
        else if (t->status == ROSIE_TASK_FAILED)     mark = "[!]";
        rosie_str_append_fmt(&s, "  %s Phase %u: %s (%s, %u steps)",
                             mark, t->id, t->title, rosie_cu_queue_status_name(t->status), t->steps_used);
        if (t->result_summary[0]) {
            rosie_str_append_fmt(&s, " -> %.90s", t->result_summary);
        }
        rosie_str_append_char(&s, '\n');
    }
    if (q->n_facts > 0u) {
        rosie_str_append(&s, "Carried Facts:\n");
        for (uint32_t i = 0u; i < q->n_facts; i++) {
            rosie_str_append_fmt(&s, "  - %s = %s (%s)\n",
                                 q->facts[i].key, q->facts[i].value, q->facts[i].source);
        }
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

size_t rosie_cu_queue_build_steer_prompt(const RosieTaskQueue *q, const char *user_note,
                                         char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    RosieStr s;
    rosie_str_init(&s, 1024u);
    if (q && q->n_tasks > 0u) {
        rosie_str_append_fmt(&s, "MISSION: %.240s\nQUEUE (%u phases):\n", q->mission_goal, q->n_tasks);
        for (uint32_t i = 0u; i < q->n_tasks; i++) {
            const RosieSubTask *t = &q->tasks[i];
            const char *cur = (i == q->active_idx) ? " <-- ACTIVE" : "";
            rosie_str_append_fmt(&s, "  %u. [%s] %.60s%s\n",
                                 t->id, rosie_cu_queue_status_name(t->status), t->title, cur);
        }
    }
    rosie_str_append_fmt(&s, "USER_SAID_NOW: %.320s\nClassify the intent as ONE JSON object.",
                         (user_note && *user_note) ? user_note : "");
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}

static const RosieIntentActionSpec k_steer_intent_actions[] = {
    { ROSIE_STEER_ADD_PHASE,   "add",     "add_phase|append",             "append a new phase to the task queue" },
    { ROSIE_STEER_REPLAN_TAIL, "replan",  "replan_tail|change_plan",      "replan remaining phases from here" },
    { ROSIE_STEER_SKIP_PHASE,  "skip",    "skip_phase",                   "skip the active phase" },
    { ROSIE_STEER_RETRY_PHASE, "retry",   "retry_phase",                  "retry the active phase" },
    { ROSIE_STEER_PAUSE,       "pause",   NULL,                           "pause execution" },
    { ROSIE_STEER_RESUME,      "resume",  NULL,                           "resume execution" },
    { ROSIE_STEER_APPROVE,     "approve", "next",                         "approve current checkpoint" },
    { ROSIE_STEER_STOP,        "stop",    "cancel",                       "stop the active mission" },
    { ROSIE_STEER_ADJUST,      "adjust",  "steer|hint",                   "apply an adjustment note to the current phase" },
};

static const RosieIntentSchema k_steer_intent_schema = {
    .role_line    = "You classify mid-flight user steering instructions for Rosie's desktop agent.",
    .action_key   = "intent",
    .extra_fields = ",\"title\":\"\"",
    .actions      = k_steer_intent_actions,
    .n_actions    = ROSIE_ARRAY_LEN(k_steer_intent_actions),
    .default_id   = ROSIE_STEER_ADJUST,
    .include_say  = false,
};

bool rosie_cu_queue_parse_steer_intent(const char *raw_llm, const char *fallback_note,
                                       RosieSteerIntent *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    out->kind = ROSIE_STEER_ADJUST;
    if (fallback_note && *fallback_note) {
        rosie_strlcpy(out->arg, fallback_note, sizeof(out->arg));
    }
    if (!raw_llm || !*raw_llm) return false;

    RosieIntentResult res;
    if (!rosie_intent_parse_json(&k_steer_intent_schema, raw_llm, &res)) return false;
    out->kind = (RosieSteerIntentKind)res.action_id;
    if (res.title[0]) rosie_strlcpy(out->title, res.title, sizeof(out->title));
    if (res.arg[0])   rosie_strlcpy(out->arg, res.arg, sizeof(out->arg));
    return true;
}
