/* Pure C17 Adaptive Anticipatory Policy Trees (AAPT) Implementation (Phase 13.2). */
#include "core/rosie_cu_aapt.h"
#include "core/rosie_os_services.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

void rosie_aapt_init(RosieAaptTree *tree) {
    if (!tree) return;
    memset(tree, 0, sizeof(*tree));
    tree->next_rule_id = 1u;
}

void rosie_aapt_clear(RosieAaptTree *tree) {
    if (!tree) return;
    tree->n_rules = 0u;
    memset(tree->rules, 0, sizeof(tree->rules));
}

uint32_t rosie_aapt_add_rule(RosieAaptTree *tree, const RosieAaptRule *rule) {
    if (!tree || !rule || tree->n_rules >= ROSIE_AAPT_MAX_RULES) return 0u;
    RosieAaptRule *dst = &tree->rules[tree->n_rules++];
    *dst = *rule;
    dst->rule_id = tree->next_rule_id++;
    dst->enabled = true;
    dst->fire_count = 0u;
    dst->last_fired_us = 0u;
    return dst->rule_id;
}

static bool aapt_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    if (strcmp(needle, "*") == 0) return true;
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

static bool extract_quoted(const char *src, char *out, size_t cap) {
    if (!src || !out || cap == 0u) return false;
    const char *q1 = strchr(src, '"');
    if (!q1) return false;
    const char *q2 = strchr(q1 + 1, '"');
    if (!q2) return false;
    size_t len = (size_t)(q2 - (q1 + 1));
    if (len >= cap) len = cap - 1u;
    memcpy(out, q1 + 1, len);
    out[len] = '\0';
    return true;
}

uint32_t rosie_aapt_compile_text(RosieAaptTree *tree, const char *spec_text,
                                 uint64_t now_us, uint32_t default_ttl_ms) {
    if (!tree || !spec_text) return 0u;
    uint32_t added = 0u;
    const char *p = spec_text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        char line[384];
        if (len >= sizeof(line)) len = sizeof(line) - 1u;
        memcpy(line, p, len);
        line[len] = '\0';
        p = nl ? (nl + 1) : (p + strlen(p));

        const char *arrow = strstr(line, "->");
        if (!arrow) continue;

        RosieAaptRule r;
        memset(&r, 0, sizeof(r));
        r.priority = 10;
        r.max_fires = 1u;
        r.cooldown_ms = 250u;
        if (default_ttl_ms > 0u) {
            r.expires_us = now_us + (uint64_t)default_ttl_ms * 1000ULL;
        }

        const char *app_kw = strstr(line, "app=");
        if (app_kw && app_kw < arrow) {
            app_kw += 4;
            size_t k = 0;
            while (app_kw[k] && app_kw[k] != ' ' && app_kw + k < arrow && k + 1u < sizeof(r.app_substr)) {
                r.app_substr[k] = app_kw[k];
                k++;
            }
            r.app_substr[k] = '\0';
        }
        const char *lbl_kw = strstr(line, "label=");
        if (lbl_kw && lbl_kw < arrow) {
            extract_quoted(lbl_kw + 6, r.label_substr, sizeof(r.label_substr));
        }
        if (strstr(line, "role=Button") && strstr(line, "role=Button") < arrow) {
            r.role_filter = ROSIE_ROLE_BUTTON;
        } else if (strstr(line, "role=Item") && strstr(line, "role=Item") < arrow) {
            r.role_filter = ROSIE_ROLE_LIST_ITEM;
        }

        const char *rhs = arrow + 2;
        while (*rhs == ' ' || *rhs == '\t') rhs++;

        if (strncmp(rhs, "CLICK", 5) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_CLICK_MATCH;
        } else if (strncmp(rhs, "KEY ", 4) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_KEY_COMBO;
            snprintf(r.payload, sizeof(r.payload), "%s", rhs + 4);
            /* Trim trailing CR/spaces */
            size_t pl = strlen(r.payload);
            while (pl > 0u && (r.payload[pl - 1u] == '\r' || r.payload[pl - 1u] == ' ')) r.payload[--pl] = '\0';
        } else if (strncmp(rhs, "TYPE ", 5) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_TYPE_TEXT;
            extract_quoted(rhs + 5, r.payload, sizeof(r.payload));
        } else if (strncmp(rhs, "NOTIFY ", 7) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_HUD_NOTIFY;
            extract_quoted(rhs + 7, r.payload, sizeof(r.payload));
        } else if (strncmp(rhs, "ASK ", 4) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_ASK_USER;
            extract_quoted(rhs + 4, r.payload, sizeof(r.payload));
        } else if (strncmp(rhs, "ESCALATE", 8) == 0) {
            r.act_kind = ROSIE_AAPT_ACT_ESCALATE;
            extract_quoted(rhs + 8, r.payload, sizeof(r.payload));
        } else {
            continue;
        }

        if (rosie_aapt_add_rule(tree, &r) > 0u) added++;
    }
    return added;
}

RosieAaptDecision rosie_aapt_evaluate(RosieAaptTree *tree,
                                      const RosieSceneGraph *scene,
                                      const RosieCuTileEngine *tiles,
                                      uint64_t now_us) {
    RosieAaptDecision out;
    memset(&out, 0, sizeof(out));
    if (!tree || !scene) return out;

    uint64_t t0 = rosie_cu_monotonic_us();
    tree->total_evals++;

    int best_idx = -1;
    const RosieSceneNode *best_node = NULL;

    for (uint32_t i = 0; i < tree->n_rules; i++) {
        RosieAaptRule *r = &tree->rules[i];
        if (!r->enabled) continue;
        if (r->expires_us > 0u && now_us > r->expires_us) {
            r->enabled = false;
            continue;
        }
        if (r->max_fires > 0u && r->fire_count >= r->max_fires) continue;
        if (r->last_fired_us > 0u && r->cooldown_ms > 0u &&
            now_us < r->last_fired_us + (uint64_t)r->cooldown_ms * 1000ULL) {
            continue;
        }
        if (r->app_substr[0] && !aapt_contains_ci(scene->app_id, r->app_substr)) continue;
        if (r->require_semantic_settle && (!tiles || !rosie_cu_tiles_has_semantic_event(tiles))) continue;
        if (r->require_scroll && (!tiles || !tiles->scroll_detected)) continue;

        const RosieSceneNode *matched_node = NULL;
        if (r->label_substr[0]) {
            matched_node = rosie_scene_find_label(scene, r->label_substr, r->role_filter);
            if (!matched_node) continue;
            if (matched_node->state_flags & ROSIE_UI_STATE_OCCLUDED) continue;
        }

        if (best_idx < 0 || r->priority > tree->rules[best_idx].priority) {
            best_idx = (int)i;
            best_node = matched_node;
        }
    }

    if (best_idx >= 0) {
        RosieAaptRule *win = &tree->rules[best_idx];
        win->fire_count++;
        win->last_fired_us = now_us;
        tree->total_hits++;

        out.matched = true;
        out.rule_id = win->rule_id;
        out.act_kind = win->act_kind;
        snprintf(out.message, sizeof(out.message), "%s", win->payload);

        out.action.win_id = scene->win_id;
        snprintf(out.action.app_id, sizeof(out.action.app_id), "%s", scene->app_id);
        out.action.settle_budget_ms = 450u;

        if (win->act_kind == ROSIE_AAPT_ACT_CLICK_MATCH && best_node) {
            out.action.kind = ROSIE_ACT_CLICK;
            out.action.som_id = best_node->som_id;
            out.action.pending.track_id = best_node->track_id;
            out.action.pending.t_obs_us = scene->timestamp_us;
            out.action.pending.orig_x = (float)best_node->rect.x + (float)best_node->rect.w * 0.5f;
            out.action.pending.orig_y = (float)best_node->rect.y + (float)best_node->rect.h * 0.5f;
            out.action.pending.orig_dhash = best_node->dhash64;
        } else if (win->act_kind == ROSIE_AAPT_ACT_KEY_COMBO) {
            out.action.kind = ROSIE_ACT_KEY_COMBO;
            snprintf(out.action.text, sizeof(out.action.text), "%s", win->payload);
        } else if (win->act_kind == ROSIE_AAPT_ACT_TYPE_TEXT) {
            out.action.kind = ROSIE_ACT_TYPE_TEXT;
            snprintf(out.action.text, sizeof(out.action.text), "%s", win->payload);
        }
    }

    out.eval_us = (double)(rosie_cu_monotonic_us() - t0);
    return out;
}
