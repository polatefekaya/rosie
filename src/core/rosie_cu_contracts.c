/* Pure C17 Hard Pre-Action & Post-Action Verification Contracts Implementation. */
#include "core/rosie_cu_contracts.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool ci_contains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t k = 0u;
        while (k < nl && p[k] &&
               tolower((unsigned char)p[k]) == tolower((unsigned char)needle[k])) {
            k++;
        }
        if (k == nl) return true;
    }
    return false;
}

bool rosie_cu_app_is_terminal(const char *app_id) {
    if (!app_id || !*app_id) return false;
    if (rosie_str_ieq(app_id, "st") || rosie_str_ieq(app_id, "st-256color")) return true;
    static const char *const k_terms[] = {
        "kitty", "alacritty", "wezterm", "ghostty", "foot", "konsole",
        "gnome-terminal", "xfce4-terminal", "tilix", "terminator", "xterm",
        "urxvt", "tmux", "wt.exe", "windowsterminal", "cmd.exe",
        "powershell", "pwsh", "iterm", "terminal"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_terms); i++) {
        if (ci_contains(app_id, k_terms[i])) return true;
    }
    return false;
}

static bool node_is_editable(const RosieSceneNode *n) {
    if (!n) return false;
    return n->role == ROSIE_ROLE_TEXT_INPUT || (n->state_flags & ROSIE_UI_STATE_EDITABLE) != 0u;
}

RosieContractVerdict rosie_cu_contract_pre_type(
    const RosieSceneGraph *scene,
    uint32_t               target_som_id
) {
    RosieContractVerdict v;
    memset(&v, 0, sizeof(v));
    v.status = ROSIE_CONTRACT_PASS;

    if (!scene) return v;

    /* Terminals always accept direct keyboard input cleanly. */
    if (rosie_cu_app_is_terminal(scene->app_id)) {
        snprintf(v.reason, sizeof(v.reason), "terminal window accepts direct typing");
        return v;
    }

    /* If caller explicitly targets a valid editable node, TYPE will focus it first -> PASS. */
    if (target_som_id >= 1u && target_som_id <= scene->n_nodes) {
        const RosieSceneNode *tn = &scene->nodes[target_som_id - 1u];
        if (node_is_editable(tn)) {
            snprintf(v.reason, sizeof(v.reason), "explicit editable target [%u]", target_som_id);
            return v;
        }
    }

    /* Bridge or OS explicitly confirmed an editable field is focused -> PASS. */
    if (scene->active_editable) {
        snprintf(v.reason, sizeof(v.reason), "active_editable confirmed");
        return v;
    }

    /* Scan semantic nodes for a focused editable field, and count available editable inputs. */
    uint32_t n_editable = 0u;
    uint32_t sole_editable_som = 0u;
    uint32_t candidate_soms[4] = { 0u, 0u, 0u, 0u };
    uint32_t n_cand = 0u;
    for (uint32_t i = 0u; i < scene->n_nodes; i++) {
        const RosieSceneNode *n = &scene->nodes[i];
        if (!node_is_editable(n)) continue;
        if (n->state_flags & ROSIE_UI_STATE_FOCUSED) {
            snprintf(v.reason, sizeof(v.reason), "focused editable node [%u]", n->som_id);
            return v;
        }
        n_editable++;
        sole_editable_som = n->som_id;
        if (n_cand < 4u) candidate_soms[n_cand++] = n->som_id;
    }

    /* If the app exposes NO semantic tree and NO bridge URL (opaque canvas/custom app),
     * do not false-reject: allow typing through and let Post-Action contract verify effect. */
    if (scene->n_nodes == 0u && !scene->url[0]) {
        snprintf(v.reason, sizeof(v.reason), "no semantic tree exposed; defer to post-action contract");
        return v;
    }

    /* Unambiguous single input field on screen -> deterministic AUTO_FIX (0 extra LLM calls!). */
    if (n_editable == 1u && sole_editable_som > 0u) {
        v.status = ROSIE_CONTRACT_AUTO_FIX;
        v.auto_focus_som_id = sole_editable_som;
        const RosieSceneNode *sn = &scene->nodes[sole_editable_som - 1u];
        snprintf(v.reason, sizeof(v.reason), "auto-focusing sole editable input [%u] \"%s\"",
                 sole_editable_som, sn->label[0] ? sn->label : "input");
        return v;
    }

    /* Hard REJECT: semantic UI is visible, NO editable box is focused, and either 0 or multiple inputs exist. */
    v.status = ROSIE_CONTRACT_REJECT;
    if (n_editable > 1u) {
        snprintf(v.reason, sizeof(v.reason), "no input focused (%u editable fields present)", n_editable);
        RosieStr hs;
        rosie_str_init(&hs, 220);
        rosie_str_append(&hs, "PRE-TYPE CONTRACT: No text field is focused! Call TYPE <id> \"text\" or CLICK <id> on one of these inputs first: ");
        for (uint32_t i = 0u; i < n_cand; i++) {
            const RosieSceneNode *cn = &scene->nodes[candidate_soms[i] - 1u];
            if (i > 0u) rosie_str_append(&hs, ", ");
            rosie_str_append_fmt(&hs, "[%u] \"%.28s\"", cn->som_id, cn->label[0] ? cn->label : "input");
        }
        rosie_strlcpy(v.hint, hs.data ? hs.data : "", sizeof(v.hint));
        rosie_str_clear(&hs);
    } else {
        snprintf(v.reason, sizeof(v.reason), "no focused or visible editable input in active scene");
        rosie_strlcpy(
            v.hint,
            "PRE-TYPE CONTRACT: No editable text field is focused! Click or FIND_CLICK the actual text input box (not a search button/icon) before calling TYPE.",
            sizeof(v.hint)
        );
    }
    return v;
}

RosieContractVerdict rosie_cu_contract_post_action(
    RosieAgentActionKind   kind,
    const char            *typed_text,
    const RosieSceneGraph *before,
    const RosieSceneGraph *after,
    uint32_t               changed_tiles,
    const char            *term_delta
) {
    RosieContractVerdict v;
    memset(&v, 0, sizeof(v));
    v.status = ROSIE_CONTRACT_PASS;

    /* Workspace switches may legitimately land on a visually minimal/empty desktop. */
    if (kind == ROSIE_AG_WORKSPACE) {
        snprintf(v.reason, sizeof(v.reason), "workspace dispatch acknowledged");
        return v;
    }

    /* 1. Terminal new-line delta is rock-solid deterministic evidence */
    if (term_delta && term_delta[0]) {
        snprintf(v.reason, sizeof(v.reason), "terminal delta observed");
        return v;
    }

    /* 2. Semantic scene transitions (URL, window/app, title, focus, structural hash, input value) */
    if (before && after) {
        if (before->url[0] != after->url[0] || strcmp(before->url, after->url) != 0) {
            snprintf(v.reason, sizeof(v.reason), "URL navigated -> %.120s", after->url);
            return v;
        }
        if (strcmp(before->app_id, after->app_id) != 0 || strcmp(before->title, after->title) != 0) {
            snprintf(v.reason, sizeof(v.reason), "window/title changed -> %.100s", after->title);
            return v;
        }
        if (before->active_editable != after->active_editable) {
            snprintf(v.reason, sizeof(v.reason), "editable focus changed (%d -> %d)",
                     before->active_editable ? 1 : 0, after->active_editable ? 1 : 0);
            return v;
        }
        if (before->structural_hash != 0ULL && after->structural_hash != 0ULL &&
            before->structural_hash != after->structural_hash) {
            snprintf(v.reason, sizeof(v.reason), "semantic scene hash changed");
            return v;
        }
        if (kind == ROSIE_AG_TYPE && typed_text && typed_text[0]) {
            char probe[24];
            rosie_strlcpy(probe, typed_text, sizeof(probe));
            for (uint32_t i = 0u; i < after->n_nodes; i++) {
                if (after->nodes[i].value[0] && ci_contains(after->nodes[i].value, probe)) {
                    snprintf(v.reason, sizeof(v.reason), "typed value verified in node [%u]",
                             after->nodes[i].som_id);
                    return v;
                }
            }
        }
    }

    /* 3. Perceptual pixel/tile change */
    if (changed_tiles > 0u) {
        snprintf(v.reason, sizeof(v.reason), "%u perceptual tiles changed", changed_tiles);
        return v;
    }

    /* Zero deterministic evidence of effect -> REJECT! */
    v.status = ROSIE_CONTRACT_REJECT;
    snprintf(v.reason, sizeof(v.reason), "no URL, focus, DOM, terminal, or pixel change");
    if (kind == ROSIE_AG_TYPE) {
        rosie_strlcpy(
            v.hint,
            "POST-ACTION CONTRACT: TYPE produced 0 verified changes — the text box was not focused or rejected input. Focus the exact input field first, then retry TYPE.",
            sizeof(v.hint)
        );
    } else if (kind == ROSIE_AG_CLICK_A11Y || kind == ROSIE_AG_FIND_CLICK) {
        rosie_strlcpy(
            v.hint,
            "POST-ACTION CONTRACT: CLICK produced 0 DOM, focus, or pixel changes — you likely clicked a disabled control or wrong spot. Try a different element ID, keyboard shortcut, or BACKSTEP.",
            sizeof(v.hint)
        );
    } else {
        rosie_strlcpy(
            v.hint,
            "POST-ACTION CONTRACT: Previous action produced 0 verified state changes — do not repeat it; try a different channel or BACKSTEP.",
            sizeof(v.hint)
        );
    }
    return v;
}

RosieContractVerdict rosie_cu_contract_pre_done(
    bool        had_mutating_action,
    bool        last_mutating_ok,
    uint32_t    plan_idx,
    uint32_t    n_plan_steps,
    const char *done_arg,
    uint32_t    prior_done_rejections
) {
    RosieContractVerdict v;
    memset(&v, 0, sizeof(v));
    v.status = ROSIE_CONTRACT_PASS;
    (void)done_arg;

    /* Anti-loop safety cap: never block DONE more than twice in one mission. */
    if (prior_done_rejections >= 2u) {
        snprintf(v.reason, sizeof(v.reason), "done rejection cap reached; allowing completion");
        return v;
    }

    /* Rule A: Never claim DONE right after a failed / no-op mutating action! */
    if (had_mutating_action && !last_mutating_ok) {
        v.status = ROSIE_CONTRACT_REJECT;
        snprintf(v.reason, sizeof(v.reason), "last mutating action had 0 verified effect");
        rosie_strlcpy(
            v.hint,
            "PRE-DONE CONTRACT: Refused premature DONE because your last UI action FAILED or had 0 verified effect! Inspect the screen, recover/retry via a different channel, or emit BACKSTEP before calling DONE.",
            sizeof(v.hint)
        );
        return v;
    }

    /* Rule B: Multi-step plan with >= 2 remaining unexecuted substeps after at least one mutation */
    if (had_mutating_action && n_plan_steps >= 2u && plan_idx + 1u < n_plan_steps) {
        v.status = ROSIE_CONTRACT_REJECT;
        snprintf(v.reason, sizeof(v.reason), "plan incomplete (%u/%u substeps done)",
                 plan_idx, n_plan_steps);
        snprintf(
            v.hint, sizeof(v.hint),
            "PRE-DONE CONTRACT: Refused premature DONE — only %u of %u planned substeps completed! Finish the remaining substeps before calling DONE.",
            plan_idx, n_plan_steps
        );
        return v;
    }

    snprintf(v.reason, sizeof(v.reason), "completion evidence verified");
    return v;
}
