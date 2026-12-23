/* Pure C17 Pluggable Model Cortex & Unified 7-Block Stateless Orchestrator (Block 7). */
#include "core/rosie_cu_cortex.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *const ROSIE_CU_ACTION_GBNF =
    "root ::= click | type | key | zoom | wait | ask | done | abort\n"
    "click ::= \"CLICK \" [0-9]+ \"\\n\"?\n"
    "type  ::= \"TYPE \" [0-9]+ \" \\\"\" [^\"\\n]+ \"\\\"\\n\"?\n"
    "key   ::= \"KEY \" [A-Za-z0-9_+\\-]+ \"\\n\"?\n"
    "zoom  ::= \"ZOOM \" [0-9]+ \",\" [0-9]+ \",\" [0-9]+ \",\" [0-9]+ \"\\n\"?\n"
    "wait  ::= \"WAIT \" [0-9]+ \"\\n\"?\n"
    "ask   ::= \"ASK \\\"\" [^\"\\n]+ \"\\\"\\n\"?\n"
    "done  ::= \"DONE \\\"\" [^\"\\n]+ \"\\\"\\n\"?\n"
    "abort ::= \"ABORT \\\"\" [^\"\\n]+ \"\\\"\\n\"?\n";

void rosie_cu_orch_init(RosieCuOrchestrator *o,
                        const RosieCuInputBackend *input,
                        const RosieCortexBackend *cortex, void *cortex_ctx) {
    if (!o) return;
    memset(o, 0, sizeof(*o));
    rosie_cu_mem_init(&o->mem);
    rosie_cu_exec_init(&o->exec, input);
    rosie_aapt_init(&o->aapt);
    rosie_uijit_init(&o->uijit);
    o->cortex = cortex;
    o->cortex_ctx = cortex_ctx;
}

void rosie_cu_orch_start_goal(RosieCuOrchestrator *o, const char *goal,
                              const char *workflow_key,
                              const RosieUiJitSlotBinding *slots, size_t n_slots) {
    if (!o) return;
    rosie_cu_mem_reset_run(&o->mem);
    rosie_cu_exec_clear_kill(&o->exec);
    o->current_step = 0u;
    snprintf(o->goal, sizeof(o->goal), "%s", goal ? goal : "");
    snprintf(o->workflow_key, sizeof(o->workflow_key), "%s", workflow_key ? workflow_key : "");
    o->n_slots = (n_slots > ROSIE_UIJIT_MAX_SLOTS) ? ROSIE_UIJIT_MAX_SLOTS : n_slots;
    if (slots && o->n_slots > 0u) {
        memcpy(o->slots, slots, o->n_slots * sizeof(RosieUiJitSlotBinding));
    }
}

size_t rosie_cu_cortex_build_prompt(const RosieCuOrchestrator *o,
                                    const RosieSceneGraph *scene,
                                    const char *deopt_hint,
                                    char *out, size_t out_cap) {
    if (!o || !scene || !out || out_cap == 0u) return 0u;
    char bb[512];
    rosie_cu_mem_format_needed(&o->mem, bb, sizeof(bb));
    char sg[2048];
    rosie_scene_format_compact(scene, sg, sizeof(sg));

    int w = snprintf(out, out_cap,
                     "GOAL: %s\nSTEP: %u\n%s%s%s%s"
                     "STATE_HASH: %llx\n%s"
                     "Reply ONE action: CLICK <id> | TYPE <id> \"<text>\" | KEY <combo> | WAIT <ms> | ASK \"<q>\" | DONE \"<summary>\"\n",
                     o->goal, o->current_step,
                     bb[0] ? "ACTIVE_MEMORY:\n" : "", bb,
                     deopt_hint ? "DEOPT_HINT: " : "", deopt_hint ? deopt_hint : "",
                     (unsigned long long)scene->structural_hash, sg);
    if (w < 0) return 0u;
    return ((size_t)w < out_cap) ? (size_t)w : (out_cap - 1u);
}

static bool extract_quoted_str(const char *s, char *out, size_t cap) {
    const char *q1 = strchr(s, '"');
    if (!q1) return false;
    const char *q2 = strrchr(q1 + 1, '"');
    if (!q2 || q2 <= q1) return false;
    size_t len = (size_t)(q2 - (q1 + 1));
    if (len >= cap) len = cap - 1u;
    memcpy(out, q1 + 1, len);
    out[len] = '\0';
    return true;
}

bool rosie_cu_parse_cortex_action(const char *raw, RosieCortexDecision *out) {
    if (!raw || !out) return false;
    memset(out, 0, sizeof(*out));
    while (*raw && isspace((unsigned char)*raw)) raw++;

    if (strncmp(raw, "CLICK ", 6) == 0) {
        out->kind = ROSIE_CTX_ACT_CLICK;
        out->som_id = (uint32_t)strtoul(raw + 6, NULL, 10);
        snprintf(out->inverse_hint, sizeof(out->inverse_hint), "Escape");
        return out->som_id > 0u;
    }
    if (strncmp(raw, "TYPE ", 5) == 0) {
        out->kind = ROSIE_CTX_ACT_TYPE;
        char *endp = NULL;
        out->som_id = (uint32_t)strtoul(raw + 5, &endp, 10);
        snprintf(out->inverse_hint, sizeof(out->inverse_hint), "Ctrl+Z");
        return endp && extract_quoted_str(endp, out->text, sizeof(out->text));
    }
    if (strncmp(raw, "KEY ", 4) == 0) {
        out->kind = ROSIE_CTX_ACT_KEY;
        size_t k = 0;
        const char *p = raw + 4;
        while (p[k] && !isspace((unsigned char)p[k]) && k + 1u < sizeof(out->text)) {
            out->text[k] = p[k];
            k++;
        }
        out->text[k] = '\0';
        snprintf(out->inverse_hint, sizeof(out->inverse_hint), "Escape");
        return k > 0u;
    }
    if (strncmp(raw, "ZOOM ", 5) == 0) {
        out->kind = ROSIE_CTX_ACT_ZOOM;
        int x = 0, y = 0, w = 0, h = 0;
        if (sscanf(raw + 5, "%d,%d,%d,%d", &x, &y, &w, &h) == 4 && w > 0 && h > 0) {
            out->zoom_rect = (RosieCuRect){ x, y, w, h };
            return true;
        }
        return false;
    }
    if (strncmp(raw, "WAIT ", 5) == 0) {
        out->kind = ROSIE_CTX_ACT_WAIT;
        out->wait_ms = (uint32_t)strtoul(raw + 5, NULL, 10);
        return true;
    }
    if (strncmp(raw, "ASK ", 4) == 0) {
        out->kind = ROSIE_CTX_ACT_ASK_USER;
        return extract_quoted_str(raw + 4, out->text, sizeof(out->text));
    }
    if (strncmp(raw, "DONE", 4) == 0 && (raw[4] == '\0' || isspace((unsigned char)raw[4]))) {
        out->kind = ROSIE_CTX_ACT_DONE;
        if (!extract_quoted_str(raw + 4, out->text, sizeof(out->text))) {
            snprintf(out->text, sizeof(out->text), "Done");
        }
        return true;
    }
    if (strncmp(raw, "ABORT ", 6) == 0) {
        out->kind = ROSIE_CTX_ACT_ABORT;
        return extract_quoted_str(raw + 6, out->text, sizeof(out->text));
    }
    return false;
}

RosieOrchTickResult rosie_cu_orch_tick(RosieCuOrchestrator *o,
                                       const RosieCuTileEngine *tiles,
                                       const RosieCuTracker *trk,
                                       const RosieSceneGraph *scene,
                                       bool user_confirmed,
                                       uint64_t now_us) {
    RosieOrchTickResult res;
    memset(&res, 0, sizeof(res));
    if (!o || !scene) {
        res.status = ROSIE_ORCH_FAILED;
        return res;
    }
    o->total_ticks++;

    /* 1. Hardware Escape Kill-Switch */
    if (rosie_cu_exec_is_killed(&o->exec)) {
        res.status = ROSIE_ORCH_KILLED;
        snprintf(res.hud_message, sizeof(res.hud_message), "Aborted by Escape kill-switch");
        return res;
    }

    /* 1b. CommitJIT Active Lease Gate — never waste an LLM call while previous action is in-flight! */
    if (o->exec.active_lease_id != 0u && now_us < o->exec.lease_expires_us &&
        o->exec.lease_state_before == scene->structural_hash) {
        res.status = ROSIE_ORCH_WAIT_IN_FLIGHT;
        res.exec.status = ROSIE_EXEC_IN_FLIGHT_LEASE;
        res.exec.lease_id = o->exec.active_lease_id;
        return res;
    }

    /* 2. AAPT Pre-Compiled Policy Tree (< 50 us, ZERO LLM delay!) */
    RosieAaptDecision ad = rosie_aapt_evaluate(&o->aapt, scene, tiles, now_us);
    if (ad.matched) {
        o->aapt_fast_steps++;
        if (ad.act_kind == ROSIE_AAPT_ACT_HUD_NOTIFY) {
            res.status = ROSIE_ORCH_STEP_AAPT_FAST;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s", ad.message);
            return res;
        }
        if (ad.act_kind == ROSIE_AAPT_ACT_ASK_USER) {
            res.status = ROSIE_ORCH_NEED_USER_CONFIRM;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s", ad.message);
            return res;
        }
        if (ad.act_kind != ROSIE_AAPT_ACT_ESCALATE) {
            res.exec = rosie_cu_exec_dispatch(&o->exec, &o->mem, tiles, trk,
                                              scene->structural_hash, &ad.action,
                                              user_confirmed, now_us);
            if (res.exec.status == ROSIE_EXEC_COMMITTED) {
                res.status = ROSIE_ORCH_STEP_AAPT_FAST;
                return res;
            }
            if (res.exec.status == ROSIE_EXEC_BLOCKED_SAFETY) {
                o->safety_blocks++;
                res.status = ROSIE_ORCH_BLOCKED_SAFETY;
                snprintf(res.hud_message, sizeof(res.hud_message), "%s", res.exec.reason ? res.exec.reason : "Blocked");
                return res;
            }
            if (res.exec.status == ROSIE_EXEC_NEED_CONFIRM) {
                res.status = ROSIE_ORCH_NEED_USER_CONFIRM;
                snprintf(res.hud_message, sizeof(res.hud_message), "%s", res.exec.reason ? res.exec.reason : "Confirm?");
                return res;
            }
        }
    }

    /* 3. UI-JIT Guarded Fast-Path (0 LLM calls, 0% drift!) */
    bool is_deopt = false;
    uint32_t deopt_edge_id = 0u;
    if (o->workflow_key[0]) {
        RosieJitStepResult jr = rosie_uijit_step_compiled(&o->uijit, o->workflow_key,
                                                          o->current_step, scene,
                                                          o->slots, o->n_slots);
        if (jr.status == ROSIE_JIT_WORKFLOW_DONE) {
            res.status = ROSIE_ORCH_DONE;
            snprintf(res.hud_message, sizeof(res.hud_message), "Compiled workflow complete");
            return res;
        }
        if (jr.status == ROSIE_JIT_STEP_READY) {
            res.exec = rosie_cu_exec_dispatch(&o->exec, &o->mem, tiles, trk,
                                              scene->structural_hash, &jr.action_out,
                                              user_confirmed, now_us);
            if (res.exec.status == ROSIE_EXEC_COMMITTED) {
                o->uijit_fast_steps++;
                o->current_step++;
                res.status = ROSIE_ORCH_STEP_UIJIT_HOT;
                return res;
            }
            if (res.exec.status == ROSIE_EXEC_IN_FLIGHT_LEASE) {
                res.status = ROSIE_ORCH_WAIT_IN_FLIGHT;
                return res;
            }
            if (res.exec.status == ROSIE_EXEC_BLOCKED_SAFETY) {
                o->safety_blocks++;
                res.status = ROSIE_ORCH_BLOCKED_SAFETY;
                return res;
            }
            if (res.exec.status == ROSIE_EXEC_NEED_CONFIRM) {
                res.status = ROSIE_ORCH_NEED_USER_CONFIRM;
                return res;
            }
        } else if (jr.status == ROSIE_JIT_DEOPT_SINGLE_STEP) {
            is_deopt = true;
            deopt_edge_id = jr.edge_id;
        }
    }

    /* 4. Stateless 1-Step Model Cortex (Cold Path OR Single-Step Deoptimization!) */
    if (!o->cortex || !o->cortex->decide_step) {
        res.status = ROSIE_ORCH_FAILED;
        snprintf(res.hud_message, sizeof(res.hud_message), "No Cortex backend attached");
        return res;
    }

    char prompt[3072];
    rosie_cu_cortex_build_prompt(o, scene,
                                 is_deopt ? "UI-JIT guard missed (element moved/renamed); locate replacement." : NULL,
                                 prompt, sizeof(prompt));

    /* Retry once cleanly if Cortex proposes a banned dead-end or blocked action */
    for (int attempt = 0; attempt < 2; attempt++) {
        char raw[512];
        memset(raw, 0, sizeof(raw));
        o->llm_calls++;
        res.used_llm = true;
        if (!o->cortex->decide_step(o->cortex_ctx, prompt, NULL, raw, sizeof(raw))) {
            res.status = ROSIE_ORCH_FAILED;
            return res;
        }

        RosieCortexDecision dec;
        if (!rosie_cu_parse_cortex_action(raw, &dec)) {
            res.status = ROSIE_ORCH_FAILED;
            snprintf(res.hud_message, sizeof(res.hud_message), "Malformed Cortex action");
            return res;
        }

        if (dec.kind == ROSIE_CTX_ACT_DONE) {
            res.status = ROSIE_ORCH_DONE;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s", dec.text);
            return res;
        }
        if (dec.kind == ROSIE_CTX_ACT_ASK_USER) {
            res.status = ROSIE_ORCH_NEED_USER_CONFIRM;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s", dec.text);
            return res;
        }
        if (dec.kind == ROSIE_CTX_ACT_ABORT) {
            res.status = ROSIE_ORCH_FAILED;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s", dec.text);
            return res;
        }

        RosieCuAction act;
        memset(&act, 0, sizeof(act));
        act.win_id = scene->win_id;
        snprintf(act.app_id, sizeof(act.app_id), "%s", scene->app_id);
        act.settle_budget_ms = 500u;

        const RosieSceneNode *node = NULL;
        if (dec.kind == ROSIE_CTX_ACT_CLICK) {
            node = rosie_scene_find_som(scene, dec.som_id);
            if (!node) { res.status = ROSIE_ORCH_FAILED; return res; }
            act.kind = ROSIE_ACT_CLICK;
            act.som_id = node->som_id;
            act.pending.track_id = node->track_id;
            act.pending.t_obs_us = scene->timestamp_us;
            act.pending.orig_x = (float)node->rect.x + (float)node->rect.w * 0.5f;
            act.pending.orig_y = (float)node->rect.y + (float)node->rect.h * 0.5f;
            act.pending.orig_dhash = node->dhash64;
        } else if (dec.kind == ROSIE_CTX_ACT_TYPE) {
            act.kind = ROSIE_ACT_TYPE_TEXT;
            act.som_id = dec.som_id;
            snprintf(act.text, sizeof(act.text), "%s", dec.text);
        } else if (dec.kind == ROSIE_CTX_ACT_KEY) {
            act.kind = ROSIE_ACT_KEY_COMBO;
            snprintf(act.text, sizeof(act.text), "%s", dec.text);
        } else {
            res.status = ROSIE_ORCH_WAIT_IN_FLIGHT;
            return res;
        }

        res.exec = rosie_cu_exec_dispatch(&o->exec, &o->mem, tiles, trk,
                                          scene->structural_hash, &act, user_confirmed, now_us);

        if (res.exec.status == ROSIE_EXEC_BANNED_DEAD_END) {
            o->dead_end_avoids++;
            strncat(prompt, "\nNOTE: Previous action is a BANNED DEAD END. Pick an alternate action!\n",
                    sizeof(prompt) - strlen(prompt) - 1u);
            continue;
        }
        if (res.exec.status == ROSIE_EXEC_BLOCKED_SAFETY) {
            o->safety_blocks++;
            res.status = ROSIE_ORCH_BLOCKED_SAFETY;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s",
                     res.exec.reason ? res.exec.reason : "Blocked by safety constraint");
            return res;
        }
        if (res.exec.status == ROSIE_EXEC_NEED_CONFIRM) {
            res.status = ROSIE_ORCH_NEED_USER_CONFIRM;
            snprintf(res.hud_message, sizeof(res.hud_message), "%s",
                     res.exec.reason ? res.exec.reason : "Needs confirmation");
            return res;
        }
        if (res.exec.status == ROSIE_EXEC_IN_FLIGHT_LEASE) {
            res.status = ROSIE_ORCH_WAIT_IN_FLIGHT;
            return res;
        }
        if (res.exec.status == ROSIE_EXEC_COMMITTED) {
            /* If we were in Single-Step Deoptimization, self-heal the broken UI-JIT edge! */
            if (is_deopt && deopt_edge_id > 0u && node) {
                rosie_uijit_patch_edge(&o->uijit, deopt_edge_id, node->label, node->dhash64, 0ULL);
                o->current_step++;
                res.status = ROSIE_ORCH_STEP_DEOPT_HEALED;
                return res;
            }
            o->current_step++;
            res.status = ROSIE_ORCH_STEP_CORTEX_OK;
            return res;
        }
        res.status = ROSIE_ORCH_FAILED;
        return res;
    }

    res.status = ROSIE_ORCH_FAILED;
    return res;
}
