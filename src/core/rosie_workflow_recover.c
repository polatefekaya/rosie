/* Pure C17 Stuck-Step Obstacle & Modal Recovery Policy Implementation. */
#include "core/rosie_workflow_recover.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *const k_wf_recover_sys_prompt =
    "You are Rosie's stuck-step obstacle diagnostician for a deterministic desktop/browser workflow.\n"
    "A deterministic step just failed because a popup, modal, splash screen, wrong landing screen, "
    "login/2FA/CAPTCHA prompt, or site error may be in the way.\n"
    "Classify the situation into ONE obstacle `kind`:\n"
    "- \"dismiss_modal\": A benign modal/popup/cookie banner/notification prompt/splash screen is covering the UI "
    "(e.g. 'Not Now', 'Close', 'Dismiss', 'Accept Cookies', 'Skip', 'Maybe Later', or Escape).\n"
    "- \"unblock_nav\": The app or tab opened on a different screen than expected (e.g. Home instead of Direct Inbox) "
    "and ONE safe click or URL navigation reaches the right screen.\n"
    "- \"needs_user\": Login wall, sign-in, password, 2FA/OTP, CAPTCHA/verify-human, permission prompt, "
    "or payment/checkout screen. NEVER attempt to bypass these — ALWAYS return \"needs_user\"!\n"
    "- \"unrecoverable\": 404/500/503 error, offline page, crashed app, or missing feature.\n"
    "For \"dismiss_modal\" or \"unblock_nav\", choose ONE safe `action`:\n"
    "  \"key\" (key:\"Escape\"|\"Return\"|\"Space\"|\"Alt+Left\") | "
    "\"click_anchor\" (role, aria_label, text_hint, landmark) | "
    "\"click_target\" (target:\"<visible dismiss/nav button>\") | "
    "\"navigate\" (target:\"https://...\").\n"
    "Reply ONLY with ONE compact JSON object:\n"
    "{\"kind\":\"dismiss_modal|unblock_nav|needs_user|unrecoverable\","
    "\"diagnosis\":\"<=18 words explaining what is on screen\","
    "\"action\":\"key|click_anchor|click_target|navigate|none\","
    "\"key\":\"\",\"target\":\"\",\"role\":\"\",\"aria_label\":\"\",\"text_hint\":\"\",\"landmark\":\"\"}";

const char *rosie_wf_obstacle_kind_name(RosieWfObstacleKind kind) {
    switch (kind) {
        case ROSIE_WF_OBS_NONE:          return "none";
        case ROSIE_WF_OBS_DISMISS_MODAL: return "dismiss_modal";
        case ROSIE_WF_OBS_UNBLOCK_NAV:   return "unblock_nav";
        case ROSIE_WF_OBS_NEEDS_USER:    return "needs_user";
        case ROSIE_WF_OBS_UNRECOVERABLE: return "unrecoverable";
    }
    return "none";
}

const char *rosie_wf_recovery_action_name(RosieWfRecoveryActionKind action) {
    switch (action) {
        case ROSIE_WF_RACT_NONE:         return "none";
        case ROSIE_WF_RACT_KEY:          return "key";
        case ROSIE_WF_RACT_CLICK_ANCHOR: return "click_anchor";
        case ROSIE_WF_RACT_CLICK_TARGET: return "click_target";
        case ROSIE_WF_RACT_NAVIGATE:     return "navigate";
    }
    return "none";
}

const char *rosie_wf_recover_system_prompt(void) {
    return k_wf_recover_sys_prompt;
}

size_t rosie_wf_recover_build_prompt(const char *workflow_name,
                                     const char *step_id,
                                     const char *step_action,
                                     const char *target_intent,
                                     const char *app_or_url,
                                     const char *live_context_opt,
                                     uint32_t    attempt_num,
                                     uint32_t    max_attempts,
                                     char       *out,
                                     size_t      out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';

    RosieStr s;
    rosie_str_init(&s, 1024u);
    rosie_str_append_fmt(
        &s,
        "WORKFLOW: %.80s\n"
        "STUCK_STEP: %s (%s) [recovery attempt %u/%u]\n"
        "EXPECTED_TARGET: %.160s\n"
        "CONTEXT: %.160s\n",
        (workflow_name && *workflow_name) ? workflow_name : "workflow",
        (step_id && *step_id) ? step_id : "step",
        (step_action && *step_action) ? step_action : "action",
        attempt_num, max_attempts,
        (target_intent && *target_intent) ? target_intent : "(unspecified target)",
        (app_or_url && *app_or_url) ? app_or_url : "(live screen)"
    );
    if (live_context_opt && *live_context_opt) {
        rosie_str_append_fmt(&s, "LIVE_OBSERVATION:\n%.1400s\n", live_context_opt);
    }
    rosie_str_append(&s, "What is blocking this step right now, and what ONE safe action clears it?");

    size_t len = s.len;
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    rosie_str_clear(&s);
    return (len < out_cap) ? len : (out_cap - 1u);
}

/* Extract a JSON string value for `"key":"..."` handling standard escapes safely.
 * Loops past occurrences where `"key"` appears as a JSON string value (e.g. `"action":"key"`). */
static bool extract_json_str(const char *obj, const char *key, char *out, size_t cap) {
    if (!obj || !key || !out || cap == 0u) return false;
    out[0] = '\0';
    char needle[64];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    size_t nlen = strlen(needle);
    const char *scan = obj;
    const char *p = NULL;
    while ((scan = strstr(scan, needle)) != NULL) {
        const char *q = scan + nlen;
        while (*q && (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n')) q++;
        if (*q == ':') {
            p = q + 1;
            break;
        }
        scan += nlen;
    }
    if (!p) return false;
    while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    if (*p != '"') return false;
    p++;

    size_t o = 0u;
    while (*p && *p != '"' && o + 1u < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n')      out[o++] = ' ';
            else if (*p == 't') out[o++] = ' ';
            else if (*p == 'r') { /* skip */ }
            else                out[o++] = *p;
            p++;
        } else {
            out[o++] = *p++;
        }
    }
    out[o] = '\0';
    rosie_str_trim_inplace(out);
    return out[0] != '\0';
}

bool rosie_wf_recover_parse_plan(const char *raw_response, RosieWfRecoveryPlan *plan_out) {
    if (!raw_response || !*raw_response || !plan_out) return false;
    memset(plan_out, 0, sizeof(*plan_out));

    /* Skip any leading `<think>...</think>` reasoning block */
    const char *scan = raw_response;
    const char *end_think = strstr(scan, "</think>");
    if (end_think) scan = end_think + 8;

    const char *obj = strchr(scan, '{');
    if (!obj) return false;

    char kind_s[48] = "";
    char act_s[48]  = "";
    (void)extract_json_str(obj, "kind", kind_s, sizeof(kind_s));
    (void)extract_json_str(obj, "diagnosis", plan_out->diagnosis, sizeof(plan_out->diagnosis));
    (void)extract_json_str(obj, "action", act_s, sizeof(act_s));
    (void)extract_json_str(obj, "key", plan_out->key, sizeof(plan_out->key));
    (void)extract_json_str(obj, "target", plan_out->target, sizeof(plan_out->target));
    (void)extract_json_str(obj, "role", plan_out->anchor.role, sizeof(plan_out->anchor.role));
    (void)extract_json_str(obj, "aria_label", plan_out->anchor.aria_label, sizeof(plan_out->anchor.aria_label));
    (void)extract_json_str(obj, "text_hint", plan_out->anchor.text_hint, sizeof(plan_out->anchor.text_hint));
    (void)extract_json_str(obj, "landmark", plan_out->anchor.landmark, sizeof(plan_out->anchor.landmark));

    if (rosie_str_ieq(kind_s, "dismiss_modal") || rosie_str_ieq(kind_s, "modal") ||
        rosie_str_ieq(kind_s, "popup")) {
        plan_out->kind = ROSIE_WF_OBS_DISMISS_MODAL;
    } else if (rosie_str_ieq(kind_s, "unblock_nav") || rosie_str_ieq(kind_s, "navigate") ||
               rosie_str_ieq(kind_s, "wrong_screen")) {
        plan_out->kind = ROSIE_WF_OBS_UNBLOCK_NAV;
    } else if (rosie_str_ieq(kind_s, "needs_user") || rosie_str_ieq(kind_s, "needs_human") ||
               rosie_str_ieq(kind_s, "login") || rosie_str_ieq(kind_s, "captcha")) {
        plan_out->kind = ROSIE_WF_OBS_NEEDS_USER;
    } else if (rosie_str_ieq(kind_s, "unrecoverable") || rosie_str_ieq(kind_s, "error")) {
        plan_out->kind = ROSIE_WF_OBS_UNRECOVERABLE;
    } else {
        return false;
    }

    if (rosie_str_ieq(act_s, "key")) {
        plan_out->action = ROSIE_WF_RACT_KEY;
    } else if (rosie_str_ieq(act_s, "click_anchor")) {
        plan_out->action = ROSIE_WF_RACT_CLICK_ANCHOR;
    } else if (rosie_str_ieq(act_s, "click_target") || rosie_str_ieq(act_s, "click")) {
        plan_out->action = ROSIE_WF_RACT_CLICK_TARGET;
    } else if (rosie_str_ieq(act_s, "navigate")) {
        plan_out->action = ROSIE_WF_RACT_NAVIGATE;
    } else {
        plan_out->action = ROSIE_WF_RACT_NONE;
    }

    /* Convenience normalization: if click_anchor only filled `target`, mirror into `text_hint` */
    if (plan_out->action == ROSIE_WF_RACT_CLICK_ANCHOR &&
        !rosie_wf_semantic_anchor_valid(&plan_out->anchor) && plan_out->target[0]) {
        rosie_strlcpy(plan_out->anchor.text_hint, plan_out->target, sizeof(plan_out->anchor.text_hint));
    }
    return true;
}

static bool text_hits_blocked_keyword(const char *s, const char **matched_out) {
    if (!s || !*s) return false;
    char *low = rosie_utf8_tolower(s);
    if (!low) return false;

    /* Hard deny-list: NEVER autonomously click/bypass auth, CAPTCHA, payments, destructive, or OS perms */
    static const char *const k_blocked[] = {
        "captcha", "recaptcha", "hcaptcha", "turnstile", "verify you are human",
        "verify human", "i am human", "i'm not a robot", "not a robot", "cloudflare",
        "log in", "login", "sign in", "signin", "password", "passcode", "2fa",
        "two-factor", "authenticator", "verification code", "one-time code", "otp",
        "purchase", "buy now", "checkout", "pay now", "confirm payment", "place order",
        "subscribe", "billing", "credit card", "transfer money", "send money",
        "delete", "remove permanently", "erase", "format disk", "uninstall", "reset all",
        "allow camera", "allow microphone", "allow location", "grant permission", "authorize app"
    };

    bool hit = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_blocked); i++) {
        if (strstr(low, k_blocked[i]) != NULL) {
            if (matched_out) *matched_out = k_blocked[i];
            hit = true;
            break;
        }
    }
    free(low);
    return hit;
}

static bool key_is_benign_recovery(const char *key) {
    if (!key || !*key) return false;
    static const char *const k_safe_keys[] = {
        "Escape", "Esc", "Return", "Enter", "Space", "Tab", "Alt+Left", "Backspace"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_safe_keys); i++) {
        if (rosie_str_ieq(key, k_safe_keys[i])) return true;
    }
    return false;
}

bool rosie_wf_recover_is_safe_autonomous(const RosieWfRecoveryPlan *plan,
                                         char *reason_out,
                                         size_t reason_cap) {
    if (reason_out && reason_cap > 0u) reason_out[0] = '\0';
    if (!plan) return false;

    if (plan->kind != ROSIE_WF_OBS_DISMISS_MODAL && plan->kind != ROSIE_WF_OBS_UNBLOCK_NAV) {
        if (reason_out && reason_cap > 0u) {
            rosie_strlcpy(reason_out, "obstacle requires human or is unrecoverable", reason_cap);
        }
        return false;
    }

    const char *hit = NULL;
    if (text_hits_blocked_keyword(plan->diagnosis, &hit) ||
        text_hits_blocked_keyword(plan->target, &hit) ||
        text_hits_blocked_keyword(plan->anchor.aria_label, &hit) ||
        text_hits_blocked_keyword(plan->anchor.text_hint, &hit) ||
        text_hits_blocked_keyword(plan->anchor.fallback_intent, &hit)) {
        if (reason_out && reason_cap > 0u) {
            snprintf(reason_out, reason_cap,
                     "blocked autonomous recovery matching sensitive/auth gate \"%s\"", hit ? hit : "policy");
        }
        return false;
    }

    switch (plan->action) {
        case ROSIE_WF_RACT_KEY:
            if (!key_is_benign_recovery(plan->key)) {
                if (reason_out && reason_cap > 0u) {
                    snprintf(reason_out, reason_cap, "key \"%.24s\" is not in benign recovery allow-list",
                             plan->key);
                }
                return false;
            }
            return true;

        case ROSIE_WF_RACT_CLICK_ANCHOR:
            if (!rosie_wf_semantic_anchor_valid(&plan->anchor)) {
                if (reason_out && reason_cap > 0u) rosie_strlcpy(reason_out, "empty recovery anchor", reason_cap);
                return false;
            }
            return true;

        case ROSIE_WF_RACT_CLICK_TARGET:
            if (!plan->target[0]) {
                if (reason_out && reason_cap > 0u) rosie_strlcpy(reason_out, "empty recovery target", reason_cap);
                return false;
            }
            return true;

        case ROSIE_WF_RACT_NAVIGATE:
            if (!rosie_str_starts_with(plan->target, "https://") &&
                !rosie_str_starts_with(plan->target, "http://")) {
                if (reason_out && reason_cap > 0u) {
                    rosie_strlcpy(reason_out, "navigate recovery requires http(s) URL", reason_cap);
                }
                return false;
            }
            return true;

        case ROSIE_WF_RACT_NONE:
        default:
            if (reason_out && reason_cap > 0u) rosie_strlcpy(reason_out, "no recovery action specified", reason_cap);
            return false;
    }
}
