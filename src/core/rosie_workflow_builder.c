/* Pure C17 Voice-Driven Workflow Builder State Machine Implementation. */
#include "core/rosie_workflow_builder.h"

#include "core/rosie_base.h"
#include "core/rosie_intent.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_wf_builder_init(RosieWfBuilder *b) {
    if (b) memset(b, 0, sizeof(*b));
}

static void extract_host_alias(const char *url, char *host_out, size_t hcap,
                               char *alias_out, size_t acap) {
    if (host_out && hcap > 0u) host_out[0] = '\0';
    if (alias_out && acap > 0u) rosie_strlcpy(alias_out, "main", acap);
    if (!url || !*url) return;

    const char *p = strstr(url, "://");
    p = p ? (p + 3) : url;
    if (strncmp(p, "www.", 4) == 0) p += 4;
    const char *end = p;
    while (*end && *end != '/' && *end != '?' && *end != '#' && *end != ':') end++;
    size_t hlen = (size_t)(end - p);
    if (hlen == 0u) return;

    if (host_out && hcap > 0u) {
        size_t take = (hlen < hcap - 1u) ? hlen : (hcap - 1u);
        memcpy(host_out, p, take);
        host_out[take] = '\0';
    }
    if (alias_out && acap > 0u) {
        /* First DNS label (e.g. "youtube" from "youtube.com") */
        const char *dot = (const char *)memchr(p, '.', hlen);
        size_t alen = dot ? (size_t)(dot - p) : hlen;
        if (alen > 0u) {
            size_t o = 0u;
            for (size_t i = 0u; i < alen && o + 1u < acap; i++) {
                unsigned char c = (unsigned char)p[i];
                if (isalnum(c) || c == '_') alias_out[o++] = (char)tolower(c);
            }
            alias_out[o] = '\0';
            if (o == 0u) rosie_strlcpy(alias_out, "main", acap);
        }
    }
}

static void refresh_lane(RosieWorkflow *wf) {
    bool has_br = false, has_nat = false;
    for (uint32_t i = 0u; i < wf->n_steps; i++) {
        const RosieWorkflowStep *st = &wf->steps[i];
        if (st->kind == ROSIE_WF_STEP_TAB || st->has_semantic || st->tab_alias[0]) has_br = true;
        if (st->kind == ROSIE_WF_STEP_APP || st->has_visual) has_nat = true;
    }
    if (has_br && has_nat) wf->lane = ROSIE_WF_LANE_HYBRID;
    else if (has_nat)      wf->lane = ROSIE_WF_LANE_NATIVE_FG;
    else                   wf->lane = ROSIE_WF_LANE_BROWSER_BG;
}

static void init_builder_step(RosieWorkflowStep *st, uint32_t seq, const char *prefix,
                              RosieWorkflowStepKind kind) {
    memset(st, 0, sizeof(*st));
    snprintf(st->id, sizeof(st->id), "%s_%u", prefix ? prefix : "step", seq);
    st->kind           = kind;
    st->reuse_tab      = true;
    st->background     = true;
    st->quiet_ms       = 1200;
    st->timeout_ms     = 12000;
    st->on_timeout     = ROSIE_WF_ON_FAIL_ABORT;
    st->on_false       = ROSIE_WF_ON_FAIL_STOP_QUIETLY;
    st->gate_mode      = ROSIE_WF_GATE_CONFIRM;
    st->retries        = 2;
    st->retry_delay_ms = 400;
}

static void apply_workflow_identity(RosieWorkflow *wf, const char *name_or_goal, const char *dir_opt) {
    const char *raw = (name_or_goal && *name_or_goal) ? name_or_goal : "New Workflow";
    char clean[96];
    rosie_strlcpy(clean, raw, sizeof(clean));
    rosie_str_trim_inplace(clean);
    size_t clen = strlen(clean);
    while (clen > 0u && (clean[clen - 1u] == '.' || clean[clen - 1u] == '!' || clean[clen - 1u] == '?')) {
        clean[--clen] = '\0';
    }
    if (!clean[0]) rosie_strlcpy(clean, "New Workflow", sizeof(clean));

    rosie_strlcpy(wf->name, clean, sizeof(wf->name));
    rosie_workflow_slugify(clean, wf->slug, sizeof(wf->slug));

    char *tlow = rosie_utf8_tolower(clean);
    if (tlow && tlow[0]) {
        rosie_strlcpy(wf->triggers[0], tlow, sizeof(wf->triggers[0]));
        wf->n_triggers = 1u;
    }
    free(tlow);

    char *owned_dir = NULL;
    const char *wdir = dir_opt;
    if (!wdir || !*wdir) {
        owned_dir = rosie_workflow_default_dir();
        wdir = owned_dir;
    }
    if (wdir && *wdir) {
        char *fname = rosie_asprintf("%s.yaml", wf->slug);
        if (fname) {
            char *full = rosie_fs_join(wdir, fname);
            if (full) {
                rosie_strlcpy(wf->path, full, sizeof(wf->path));
                free(full);
            }
            free(fname);
        }
    }
    free(owned_dir);
}

bool rosie_wf_builder_start(RosieWfBuilder *b, const char *name_or_goal, const char *dir_opt) {
    if (!b) return false;
    memset(b, 0, sizeof(*b));
    b->active = true;
    b->awaiting_name = (!name_or_goal || !*name_or_goal);

    RosieWorkflow *wf = &b->draft;
    rosie_strlcpy(wf->description, "Voice-recorded deterministic Rosie workflow", sizeof(wf->description));
    wf->lane         = ROSIE_WF_LANE_BROWSER_BG;
    wf->default_gate = ROSIE_WF_GATE_AUTO;
    wf->enabled      = true;
    wf->max_failures = 3u;
    apply_workflow_identity(wf, name_or_goal, dir_opt);
    return true;
}

bool rosie_wf_builder_rename(RosieWfBuilder *b, const char *name_or_goal, const char *dir_opt) {
    if (!b || !b->active || !name_or_goal || !*name_or_goal) return false;
    char *existing_dir = NULL;
    if ((!dir_opt || !*dir_opt) && b->draft.path[0]) {
        existing_dir = rosie_fs_dirname(b->draft.path);
        dir_opt = existing_dir;
    }
    apply_workflow_identity(&b->draft, name_or_goal, dir_opt);
    b->awaiting_name = false;
    free(existing_dir);
    return true;
}

void rosie_wf_builder_cancel(RosieWfBuilder *b) {
    if (b) memset(b, 0, sizeof(*b));
}

bool rosie_wf_builder_is_active(const RosieWfBuilder *b) {
    return b && b->active;
}

static bool strip_prefix_ci(const char *low, const char *orig, const char *pfx, char *rest_out, size_t cap) {
    size_t plen = strlen(pfx);
    if (strncmp(low, pfx, plen) != 0) return false;
    const char *r = orig + plen;
    while (*r == ' ' || *r == '\t' || *r == ':' || *r == '-') r++;
    rosie_strlcpy(rest_out, r, cap);
    rosie_str_trim_inplace(rest_out);
    return true;
}

static const char *find_after_kw(const char *low, const char *orig, const char *kw) {
    const char *hit = strstr(low, kw);
    if (!hit) return NULL;
    size_t off = (size_t)(hit - low) + strlen(kw);
    const char *r = orig + off;
    while (*r == ' ' || *r == '\t' || *r == ':' || *r == '-') r++;
    return r;
}

static void strip_workflow_filler(char *s) {
    if (!s || !*s) return;
    rosie_str_trim_inplace(s);
    static const char *const k_lead[] = {
        "to ", "for ", "called ", "named ", "that ", "my ", "the ", "a ", "an ",
        "automatically ", "auto "
    };
    bool changed = true;
    while (changed) {
        changed = false;
        char *low = rosie_utf8_tolower(s);
        if (!low) break;
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_lead); i++) {
            size_t l = strlen(k_lead[i]);
            if (strncmp(low, k_lead[i], l) == 0 && s[l] != '\0') {
                memmove(s, s + l, strlen(s + l) + 1u);
                rosie_str_trim_inplace(s);
                changed = true;
                break;
            }
        }
        free(low);
    }
    size_t len = strlen(s);
    while (len > 0u && (s[len - 1u] == '.' || s[len - 1u] == '!' || s[len - 1u] == '?')) {
        s[--len] = '\0';
    }
    /* Strip trailing " workflow" */
    char *low = rosie_utf8_tolower(s);
    if (low) {
        size_t ll = strlen(low);
        if (ll > 9u && strcmp(low + ll - 9u, " workflow") == 0) {
            s[ll - 9u] = '\0';
            rosie_str_trim_inplace(s);
        }
        free(low);
    }
}

bool rosie_wf_builder_parse_utterance(const char               *utterance,
                                      bool                      builder_active,
                                      const RosieWorkflowStore *store_opt,
                                      RosieWfBuilderCmd        *cmd_out) {
    if (!utterance || !*utterance || !cmd_out) return false;
    memset(cmd_out, 0, sizeof(*cmd_out));

    char trimmed[512];
    rosie_strlcpy(trimmed, utterance, sizeof(trimmed));
    rosie_str_trim_inplace(trimmed);
    char *low = rosie_utf8_tolower(trimmed);
    if (!low) return false;

    bool has_wf_word = (strstr(low, "workflow") != NULL ||
                        strstr(low, "iş akışı") != NULL ||
                        strstr(low, "is akisi") != NULL);
    cmd_out->prefer_native = (strstr(low, "on screen") != NULL ||
                              strstr(low, "screen crop") != NULL ||
                              strstr(low, "crop") != NULL ||
                              strstr(low, "native") != NULL ||
                              strstr(low, "ekrandan") != NULL);

    /* ---- 1) Active Builder Session Commands (recording steps, undo, save, cancel) ---- */
    if (builder_active) {
        if (strstr(low, "save and run") || strstr(low, "save and test") ||
            strstr(low, "kaydet ve çalıştır") || strstr(low, "finish and run")) {
            cmd_out->action = ROSIE_WFB_SAVE_AND_RUN;
            free(low);
            return true;
        }
        if (rosie_str_ieq(low, "save") || rosie_str_ieq(low, "done") ||
            rosie_str_ieq(low, "finish") || rosie_str_ieq(low, "kaydet") ||
            rosie_str_ieq(low, "bitti") || strstr(low, "save workflow") ||
            strstr(low, "save it") || strstr(low, "finish workflow") ||
            strstr(low, "we're done") || strstr(low, "i'm done")) {
            cmd_out->action = ROSIE_WFB_SAVE;
            free(low);
            return true;
        }
        if (rosie_str_ieq(low, "cancel") || rosie_str_ieq(low, "discard") ||
            rosie_str_ieq(low, "abort") || rosie_str_ieq(low, "iptal") ||
            strstr(low, "cancel workflow") || strstr(low, "discard workflow")) {
            cmd_out->action = ROSIE_WFB_CANCEL;
            free(low);
            return true;
        }
        if (rosie_str_ieq(low, "undo") || strstr(low, "undo last") ||
            strstr(low, "remove last step") || strstr(low, "geri al")) {
            cmd_out->action = ROSIE_WFB_UNDO;
            free(low);
            return true;
        }
        if (strstr(low, "scroll down") || strstr(low, "aşağı kaydır")) {
            cmd_out->action = ROSIE_WFB_SCROLL;
            cmd_out->scroll_dy = 6;
            free(low);
            return true;
        }
        if (strstr(low, "scroll up") || strstr(low, "yukarı kaydır")) {
            cmd_out->action = ROSIE_WFB_SCROLL;
            cmd_out->scroll_dy = -6;
            free(low);
            return true;
        }

        char rest[256] = "";
        if (strip_prefix_ci(low, trimmed, "type ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "write ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "enter text ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "yaz ", rest, sizeof(rest))) {
            cmd_out->action = ROSIE_WFB_PICK_TYPE;
            char *rlow = rosie_utf8_tolower(rest);
            if (rlow && (strstr(rlow, " and submit") || strstr(rlow, " and press enter"))) {
                cmd_out->submit = true;
                char *cut = strstr(rlow, " and ");
                if (cut) rest[(size_t)(cut - rlow)] = '\0';
                rosie_str_trim_inplace(rest);
            }
            free(rlow);
            rosie_strlcpy(cmd_out->arg, rest, sizeof(cmd_out->arg));
            free(low);
            return true;
        }
        if (strip_prefix_ci(low, trimmed, "extract ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "read ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "copy ", rest, sizeof(rest))) {
            cmd_out->action = ROSIE_WFB_PICK_EXTRACT;
            rosie_workflow_slugify(rest[0] ? rest : "text", cmd_out->arg, sizeof(cmd_out->arg));
            free(low);
            return true;
        }
        if (strip_prefix_ci(low, trimmed, "wait ", rest, sizeof(rest)) ||
            rosie_str_ieq(low, "wait")) {
            cmd_out->action = ROSIE_WFB_WAIT;
            cmd_out->wait_ms = 1500;
            const char *p = rest;
            while (*p && !isdigit((unsigned char)*p)) p++;
            if (*p) {
                long secs = strtol(p, NULL, 10);
                if (secs >= 1 && secs <= 60) cmd_out->wait_ms = (int32_t)(secs * 1000L);
            } else if (strncmp(rest, "for ", 4) == 0 && rest[4]) {
                rosie_strlcpy(cmd_out->arg, rest + 4, sizeof(cmd_out->arg));
                rosie_str_trim_inplace(cmd_out->arg);
            }
            free(low);
            return true;
        }
        if (strip_prefix_ci(low, trimmed, "press key ", rest, sizeof(rest)) ||
            rosie_str_ieq(low, "press enter") || rosie_str_ieq(low, "hit enter") ||
            rosie_str_ieq(low, "press escape") || rosie_str_ieq(low, "press tab")) {
            cmd_out->action = ROSIE_WFB_KEY;
            if (rest[0]) rosie_strlcpy(cmd_out->arg, rest, sizeof(cmd_out->arg));
            else if (strstr(low, "escape")) rosie_strlcpy(cmd_out->arg, "Escape", sizeof(cmd_out->arg));
            else if (strstr(low, "tab"))    rosie_strlcpy(cmd_out->arg, "Tab", sizeof(cmd_out->arg));
            else                            rosie_strlcpy(cmd_out->arg, "Return", sizeof(cmd_out->arg));
            free(low);
            return true;
        }
        if (strip_prefix_ci(low, trimmed, "press ", rest, sizeof(rest)) &&
            (strchr(rest, '+') != NULL || rosie_str_ieq(rest, "return") ||
             rosie_str_ieq(rest, "enter") || rosie_str_ieq(rest, "escape") ||
             rosie_str_ieq(rest, "esc") || rosie_str_ieq(rest, "tab") ||
             rosie_str_ieq(rest, "space") || rosie_str_ieq(rest, "backspace") ||
             rosie_str_ieq(rest, "delete"))) {
            cmd_out->action = ROSIE_WFB_KEY;
            if (rosie_str_ieq(rest, "enter"))    rosie_strlcpy(cmd_out->arg, "Return", sizeof(cmd_out->arg));
            else if (rosie_str_ieq(rest, "esc")) rosie_strlcpy(cmd_out->arg, "Escape", sizeof(cmd_out->arg));
            else                                 rosie_strlcpy(cmd_out->arg, rest, sizeof(cmd_out->arg));
            free(low);
            return true;
        }
        if (strip_prefix_ci(low, trimmed, "click ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "press ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "pick ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "select ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "tap ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "like ", rest, sizeof(rest)) ||
            strip_prefix_ci(low, trimmed, "tıkla ", rest, sizeof(rest)) ||
            rosie_str_ieq(low, "pick") || rosie_str_ieq(low, "pick element") ||
            rosie_str_ieq(low, "pick on screen") || rosie_str_ieq(low, "crop")) {
            cmd_out->action = ROSIE_WFB_PICK_CLICK;
            rosie_strlcpy(cmd_out->arg, rest[0] ? rest : "Target button", sizeof(cmd_out->arg));
            free(low);
            return true;
        }
    }

    /* ---- 2) Workflow Lifecycle Commands (explicit "workflow" / "iş akışı" noun) ---- */
    if (has_wf_word) {
        if (strstr(low, "list ") || strstr(low, "show my ") || strstr(low, "what workflows") ||
            strstr(low, "which workflows") || strstr(low, "listele")) {
            cmd_out->action = ROSIE_WFB_LIST;
            free(low);
            return true;
        }
        if (strstr(low, "stop ") || strstr(low, "cancel ") || strstr(low, "durdur")) {
            cmd_out->action = ROSIE_WFB_STOP;
            const char *after = find_after_kw(low, trimmed, "workflow");
            if (!after || !*after) after = find_after_kw(low, trimmed, "stop ");
            if (!after || !*after) after = find_after_kw(low, trimmed, "cancel ");
            if (after && *after) {
                rosie_strlcpy(cmd_out->arg, after, sizeof(cmd_out->arg));
                strip_workflow_filler(cmd_out->arg);
                if (rosie_str_ieq(cmd_out->arg, "workflow") ||
                    rosie_str_ieq(cmd_out->arg, "workflows") ||
                    rosie_str_ieq(cmd_out->arg, "iş akışı") ||
                    rosie_str_ieq(cmd_out->arg, "is akisi") ||
                    rosie_str_ieq(cmd_out->arg, "all")) {
                    cmd_out->arg[0] = '\0';
                }
            }
            free(low);
            return true;
        }
        if (strstr(low, "resume ") || strstr(low, "continue ") || strstr(low, "devam")) {
            cmd_out->action = ROSIE_WFB_RESUME;
            const char *after = find_after_kw(low, trimmed, "workflow");
            if (!after || !*after) after = find_after_kw(low, trimmed, "resume ");
            if (!after || !*after) after = find_after_kw(low, trimmed, "continue ");
            if (after && *after) {
                rosie_strlcpy(cmd_out->arg, after, sizeof(cmd_out->arg));
                strip_workflow_filler(cmd_out->arg);
            }
            free(low);
            return true;
        }
        if (strstr(low, "dry run") || strstr(low, "dry-run") || strstr(low, "test ")) {
            cmd_out->action = ROSIE_WFB_DRY_RUN;
            const char *after = find_after_kw(low, trimmed, "workflow");
            if (!after || !*after) after = find_after_kw(low, trimmed, "dry run");
            if (!after || !*after) after = find_after_kw(low, trimmed, "dry-run");
            if (!after || !*after) after = find_after_kw(low, trimmed, "test ");
            if (after && *after) {
                rosie_strlcpy(cmd_out->arg, after, sizeof(cmd_out->arg));
                strip_workflow_filler(cmd_out->arg);
            }
            free(low);
            return true;
        }
        if (strstr(low, "create") || strstr(low, "make ") || strstr(low, "new ") ||
            strstr(low, "record") || strstr(low, "build") || strstr(low, "set up") ||
            strstr(low, "setup")  || strstr(low, "oluştur") || strstr(low, "yeni ")) {
            cmd_out->action = ROSIE_WFB_START;
            const char *after = find_after_kw(low, trimmed, "workflow");
            if (!after || !*after) after = find_after_kw(low, trimmed, "iş akışı");
            if (!after || !*after) after = find_after_kw(low, trimmed, "create ");
            if (!after || !*after) after = find_after_kw(low, trimmed, "record ");
            if (!after || !*after) after = find_after_kw(low, trimmed, "make ");
            if (!after || !*after) after = find_after_kw(low, trimmed, "new ");
            if (after && *after) {
                rosie_strlcpy(cmd_out->arg, after, sizeof(cmd_out->arg));
                strip_workflow_filler(cmd_out->arg);
                if (rosie_str_ieq(cmd_out->arg, "workflow") ||
                    rosie_str_ieq(cmd_out->arg, "iş akışı") ||
                    rosie_str_ieq(cmd_out->arg, "is akisi")) {
                    cmd_out->arg[0] = '\0';
                }
            }
            free(low);
            return true;
        }
        if (strstr(low, "run ") || strstr(low, "start ") || strstr(low, "execute ") ||
            strstr(low, "trigger ") || strstr(low, "çalıştır")) {
            cmd_out->action = ROSIE_WFB_RUN;
            const char *after = find_after_kw(low, trimmed, "workflow");
            if (!after || !*after) {
                /* Handle "run my <name> workflow" */
                after = find_after_kw(low, trimmed, "run ");
                if (!after) after = find_after_kw(low, trimmed, "start ");
            }
            if (after && *after) {
                rosie_strlcpy(cmd_out->arg, after, sizeof(cmd_out->arg));
                strip_workflow_filler(cmd_out->arg);
            }
            free(low);
            return true;
        }
    }

    /* ---- 3) Saved Workflow Voice Trigger Match (e.g. "run like youtube videos"!) ---- */
    if (!builder_active && store_opt && store_opt->count > 0u) {
        const RosieWorkflow *hit = rosie_workflow_match_trigger(store_opt, trimmed);
        if (hit) {
            cmd_out->action = (strstr(low, "dry run") || strstr(low, "dry-run"))
                            ? ROSIE_WFB_DRY_RUN : ROSIE_WFB_RUN;
            rosie_strlcpy(cmd_out->arg, hit->slug, sizeof(cmd_out->arg));
            free(low);
            return true;
        }
    }

    free(low);
    return false;
}

bool rosie_wf_builder_add_web_step(RosieWfBuilder            *b,
                                   RosieWorkflowStepKind      kind,
                                   const char                *page_url,
                                   const RosieSemanticAnchor *anchor,
                                   const char                *text_or_var,
                                   bool                       submit,
                                   char                      *summary_out,
                                   size_t                     summary_cap) {
    if (!b || !b->active || !anchor || !rosie_wf_semantic_anchor_valid(anchor)) return false;
    b->awaiting_name = false;
    RosieWorkflow *wf = &b->draft;

    char host[96] = "", alias[32] = "main";
    extract_host_alias(page_url, host, sizeof(host), alias, sizeof(alias));

    /* Auto-insert a deduplicated background `tab` step whenever the target host changes */
    if (page_url && *page_url &&
        (!b->last_tab_alias[0] || (host[0] && !rosie_str_ieq(b->last_tab_host, host)))) {
        if (wf->n_steps >= ROSIE_WF_MAX_STEPS) return false;
        RosieWorkflowStep *tst = &wf->steps[wf->n_steps++];
        init_builder_step(tst, ++b->step_seq, "open", ROSIE_WF_STEP_TAB);
        rosie_strlcpy(tst->tab_alias, alias, sizeof(tst->tab_alias));
        rosie_strlcpy(tst->url, page_url, sizeof(tst->url));
        tst->reuse_tab = true;
        tst->background = true;
        rosie_strlcpy(b->last_tab_alias, alias, sizeof(b->last_tab_alias));
        rosie_strlcpy(b->last_tab_host, host, sizeof(b->last_tab_host));
    }
    const char *use_alias = b->last_tab_alias[0] ? b->last_tab_alias : alias;

    if (wf->n_steps >= ROSIE_WF_MAX_STEPS) return false;
    RosieWorkflowStep *st = &wf->steps[wf->n_steps++];
    init_builder_step(st, ++b->step_seq, rosie_workflow_step_kind_name(kind), kind);
    rosie_strlcpy(st->tab_alias, use_alias, sizeof(st->tab_alias));
    st->has_semantic = true;
    st->semantic = *anchor;
    if (kind == ROSIE_WF_STEP_TYPE && text_or_var) {
        rosie_strlcpy(st->text, text_or_var, sizeof(st->text));
        st->submit = submit;
    } else if (kind == ROSIE_WF_STEP_EXTRACT && text_or_var) {
        rosie_strlcpy(st->into_var, text_or_var, sizeof(st->into_var));
    }
    b->last_target_is_native = false;
    refresh_lane(wf);

    if (summary_out && summary_cap > 0u) {
        const char *lbl = anchor->aria_label[0] ? anchor->aria_label
                        : (anchor->text_hint[0] ? anchor->text_hint
                        : (anchor->fallback_intent[0] ? anchor->fallback_intent : "element"));
        snprintf(summary_out, summary_cap, "Added %s on \"%.48s\"%s%s (%u steps total).",
                 rosie_workflow_step_kind_name(kind), lbl,
                 host[0] ? " in " : "", host, wf->n_steps);
    }
    return true;
}

bool rosie_wf_builder_add_native_step(RosieWfBuilder          *b,
                                      RosieWorkflowStepKind    kind,
                                      const RosieVisualAnchor *visual,
                                      const char              *text_or_var,
                                      bool                     submit,
                                      char                    *summary_out,
                                      size_t                   summary_cap) {
    if (!b || !b->active || !visual || !rosie_wf_visual_anchor_valid(visual)) return false;
    b->awaiting_name = false;
    RosieWorkflow *wf = &b->draft;

    if (visual->app_id[0] && !rosie_str_ieq(b->last_app_id, visual->app_id)) {
        if (wf->n_steps >= ROSIE_WF_MAX_STEPS) return false;
        RosieWorkflowStep *ast = &wf->steps[wf->n_steps++];
        init_builder_step(ast, ++b->step_seq, "focus", ROSIE_WF_STEP_APP);
        rosie_strlcpy(ast->app_id, visual->app_id, sizeof(ast->app_id));
        rosie_strlcpy(b->last_app_id, visual->app_id, sizeof(b->last_app_id));
    }

    if (wf->n_steps >= ROSIE_WF_MAX_STEPS) return false;
    RosieWorkflowStep *st = &wf->steps[wf->n_steps++];
    init_builder_step(st, ++b->step_seq, rosie_workflow_step_kind_name(kind), kind);
    st->has_visual = true;
    st->visual = *visual;
    if (kind == ROSIE_WF_STEP_TYPE && text_or_var) {
        rosie_strlcpy(st->text, text_or_var, sizeof(st->text));
        st->submit = submit;
    } else if (kind == ROSIE_WF_STEP_EXTRACT && text_or_var) {
        rosie_strlcpy(st->into_var, text_or_var, sizeof(st->into_var));
    }
    b->last_target_is_native = true;
    b->last_tab_alias[0] = '\0';
    b->last_tab_host[0] = '\0';
    refresh_lane(wf);

    if (summary_out && summary_cap > 0u) {
        const char *lbl = visual->ocr_label[0] ? visual->ocr_label
                        : (visual->intent[0] ? visual->intent : "screen region");
        snprintf(summary_out, summary_cap, "Added native %s on \"%.48s\" (%u steps total).",
                 rosie_workflow_step_kind_name(kind), lbl, wf->n_steps);
    }
    return true;
}

static void sync_active_lane_from_steps(RosieWfBuilder *b) {
    b->last_target_is_native = false;
    b->last_tab_alias[0] = '\0';
    b->last_tab_host[0] = '\0';
    b->last_app_id[0] = '\0';
    for (uint32_t i = 0u; i < b->draft.n_steps; i++) {
        const RosieWorkflowStep *st = &b->draft.steps[i];
        if (st->kind == ROSIE_WF_STEP_TAB || st->has_semantic) {
            b->last_target_is_native = false;
            if (st->tab_alias[0]) rosie_strlcpy(b->last_tab_alias, st->tab_alias, sizeof(b->last_tab_alias));
            if (st->url[0]) {
                char alias_tmp[32];
                extract_host_alias(st->url, b->last_tab_host, sizeof(b->last_tab_host), alias_tmp, sizeof(alias_tmp));
            }
        } else if (st->kind == ROSIE_WF_STEP_APP || st->has_visual) {
            b->last_target_is_native = true;
            b->last_tab_alias[0] = '\0';
            b->last_tab_host[0] = '\0';
            if (st->app_id[0]) rosie_strlcpy(b->last_app_id, st->app_id, sizeof(b->last_app_id));
            else if (st->visual.app_id[0]) rosie_strlcpy(b->last_app_id, st->visual.app_id, sizeof(b->last_app_id));
        }
    }
}

static void sanitize_var_name(const char *raw, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    rosie_workflow_slugify((raw && *raw) ? raw : "value", out, cap);
    for (char *p = out; *p; p++) {
        if (*p == '-') *p = '_';
    }
}

bool rosie_wf_builder_add_wait(RosieWfBuilder *b, const char *until_text, int32_t quiet_ms) {
    if (!b || !b->active || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "wait", ROSIE_WF_STEP_WAIT);
    if (!b->last_target_is_native && b->last_tab_alias[0]) {
        rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
    }
    if (until_text && *until_text) rosie_strlcpy(st->until_text, until_text, sizeof(st->until_text));
    st->quiet_ms = (quiet_ms > 0) ? quiet_ms : 1500;
    st->timeout_ms = (st->quiet_ms > 10000) ? (st->quiet_ms + 5000) : 15000;
    return true;
}

bool rosie_wf_builder_add_key(RosieWfBuilder *b, const char *key_combo) {
    if (!b || !b->active || !key_combo || !*key_combo || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "key", ROSIE_WF_STEP_KEY);
    if (!b->last_target_is_native && b->last_tab_alias[0]) {
        rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
    }
    rosie_strlcpy(st->key, key_combo, sizeof(st->key));
    return true;
}

bool rosie_wf_builder_add_scroll(RosieWfBuilder *b, int32_t dy) {
    if (!b || !b->active || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "scroll", ROSIE_WF_STEP_SCROLL);
    if (!b->last_target_is_native && b->last_tab_alias[0]) {
        rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
    }
    st->scroll_dy = (dy != 0) ? dy : 6;
    return true;
}

bool rosie_wf_builder_add_think(RosieWfBuilder *b, const char *prompt,
                                const char *into_var, const char *if_contains) {
    if (!b || !b->active || !prompt || !*prompt || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "think", ROSIE_WF_STEP_THINK);
    rosie_strlcpy(st->prompt, prompt, sizeof(st->prompt));
    sanitize_var_name((into_var && *into_var) ? into_var : "answer", st->into_var, sizeof(st->into_var));
    if (if_contains && *if_contains) {
        rosie_strlcpy(st->if_contains, if_contains, sizeof(st->if_contains));
        st->on_false = ROSIE_WF_ON_FAIL_STOP_QUIETLY;
    }
    return true;
}

bool rosie_wf_builder_add_gate(RosieWfBuilder *b, const char *prompt, RosieWorkflowGateMode mode) {
    if (!b || !b->active || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "gate", ROSIE_WF_STEP_GATE);
    rosie_strlcpy(st->prompt, (prompt && *prompt) ? prompt : "Approve before continuing?", sizeof(st->prompt));
    st->gate_mode = (mode == ROSIE_WF_GATE_AUTO || mode == ROSIE_WF_GATE_DRY_RUN) ? mode : ROSIE_WF_GATE_CONFIRM;
    return true;
}

bool rosie_wf_builder_undo(RosieWfBuilder *b) {
    if (!b || !b->active || b->draft.n_steps == 0u) return false;
    b->draft.n_steps--;
    sync_active_lane_from_steps(b);
    refresh_lane(&b->draft);
    return true;
}

/* ---------- Universal Language-Agnostic LLM Workflow Studio Interpreter ---------- */

static const RosieIntentActionSpec k_wfb_intent_actions[] = {
    { ROSIE_WFB_PICK_CLICK,   "pick_click",   "click|tap",
      "click/tap/select a UI element. arg=short human label. native=true ONLY for native desktop app / screen crop." },
    { ROSIE_WFB_PICK_TYPE,    "pick_type",    "type|write",
      "type/paste text into an input. arg=exact text; if user references a var in AVAILABLE_VARS, ALWAYS put {{var_name}} in arg! submit=true if also pressing Enter/Send." },
    { ROSIE_WFB_PICK_EXTRACT, "pick_extract", "extract|read|copy",
      "read/copy text from a UI element into a var. var=short snake_case name, arg=short element hint." },
    { ROSIE_WFB_WAIT,         "wait",         NULL,
      "wait for time, DOM calm, or literal text. wait_ms=ms (e.g. 3000). For waiting on an app/page/AI (like Claude) to finish generating, leave arg=\"\" and set wait_ms=2000. ONLY set arg for exact literal text." },
    { ROSIE_WFB_KEY,          "key",          "hotkey|shortcut",
      "press a keyboard key/shortcut (Return, Escape, Tab, Ctrl+V, Ctrl+C, Ctrl+Enter, Alt+Tab). NEVER put keyboard shortcuts in pick_click!" },
    { ROSIE_WFB_SCROLL,       "scroll",       NULL,
      "scroll page/window (scroll_dy=+6 down or -6 up)." },
    { ROSIE_WFB_THINK,        "think",        "ai|reason|draft",
      "local AI reasoning/drafting/decision step. arg=prompt (use {{var}} when helpful), var=output var, if_contains=optional keyword guard." },
    { ROSIE_WFB_GATE,         "gate",         "confirm|approval",
      "add user confirmation gate before a sensitive action (sending, deleting, paying). arg=clear confirmation question." },
    { ROSIE_WFB_UNDO,         "undo",         "remove_last",
      "remove the last recorded step." },
    { ROSIE_WFB_SAVE,         "save",         "done|finish",
      "save the draft workflow YAML and exit studio." },
    { ROSIE_WFB_SAVE_AND_RUN, "save_and_run", "save_and_test|finish_and_run",
      "save the draft workflow YAML and run it immediately." },
    { ROSIE_WFB_CANCEL,       "cancel",       "discard|abort",
      "discard draft and exit studio." },
    { ROSIE_WFB_CHAT,         "chat",         "reply|question",
      "user is asking a question or conversing without adding/editing a step; put a concise helpful answer in say." },
};

static const RosieIntentSchema k_wfb_intent_schema = {
    .role_line    = "You are Rosie's interactive Workflow Studio interpreter.",
    .action_key   = "action",
    .extra_fields = ",\"var\":\"\",\"if_contains\":\"\",\"native\":false,\"submit\":false,\"wait_ms\":0,\"scroll_dy\":0",
    .actions      = k_wfb_intent_actions,
    .n_actions    = ROSIE_ARRAY_LEN(k_wfb_intent_actions),
    .default_id   = -1,
    .include_say  = true,
};

static char g_wfb_sys_prompt[2048];
static bool g_wfb_sys_prompt_ready = false;

const char *rosie_wf_builder_llm_system_prompt(void) {
    if (!g_wfb_sys_prompt_ready) {
        (void)rosie_intent_build_system_prompt(&k_wfb_intent_schema, g_wfb_sys_prompt, sizeof(g_wfb_sys_prompt));
        g_wfb_sys_prompt_ready = true;
    }
    return g_wfb_sys_prompt;
}

size_t rosie_wf_builder_build_llm_prompt(const RosieWfBuilder *b,
                                         const char           *utterance,
                                         const char           *lang,
                                         char                 *out,
                                         size_t                cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!b || !utterance) return 0u;

    RosieStr ctx;
    rosie_str_init(&ctx, 512u);
    rosie_str_append_fmt(&ctx, "WORKFLOW: %s (%u steps)\n",
                         b->draft.name[0] ? b->draft.name : "Untitled",
                         (unsigned)b->draft.n_steps);
    if (b->last_target_is_native) {
        rosie_str_append_fmt(&ctx, "ACTIVE_LANE: native (%s)\n",
                             b->last_app_id[0] ? b->last_app_id : "desktop");
    } else if (b->last_tab_alias[0]) {
        rosie_str_append_fmt(&ctx, "ACTIVE_LANE: browser tab '%s' (%s)\n",
                             b->last_tab_alias, b->last_tab_host[0] ? b->last_tab_host : "active");
    } else {
        rosie_str_append(&ctx, "ACTIVE_LANE: none yet\n");
    }

    rosie_str_append(&ctx, "AVAILABLE_VARS: ");
    bool any_var = false;
    for (uint32_t i = 0u; i < b->draft.n_steps; i++) {
        const char *vn = b->draft.steps[i].into_var;
        if (vn && vn[0]) {
            if (any_var) rosie_str_append(&ctx, ", ");
            rosie_str_append_fmt(&ctx, "{{%s}}", vn);
            any_var = true;
        }
    }
    if (!any_var) rosie_str_append(&ctx, "(none)");
    rosie_str_append(&ctx, "\n");

    if (b->draft.n_steps > 0u) {
        rosie_str_append(&ctx, "RECENT_STEPS: ");
        uint32_t start = (b->draft.n_steps > 4u) ? (b->draft.n_steps - 4u) : 0u;
        for (uint32_t i = start; i < b->draft.n_steps; i++) {
            const RosieWorkflowStep *st = &b->draft.steps[i];
            if (i > start) rosie_str_append(&ctx, " -> ");
            rosie_str_append_fmt(&ctx, "%s", rosie_workflow_step_kind_name(st->kind));
            if (st->into_var[0]) rosie_str_append_fmt(&ctx, "(->%s)", st->into_var);
            else if (st->key[0]) rosie_str_append_fmt(&ctx, "(%s)", st->key);
            else if (st->text[0]) rosie_str_append_fmt(&ctx, "(\"%.24s\")", st->text);
        }
        rosie_str_append(&ctx, "\n");
    }

    size_t n = rosie_intent_build_user_prompt(ctx.data ? ctx.data : "", lang, utterance, out, cap);
    rosie_str_clear(&ctx);
    return n;
}

bool rosie_wf_builder_parse_llm_json(const char *raw, RosieWfBuilderCmd *cmd_out) {
    if (!raw || !*raw || !cmd_out) return false;
    memset(cmd_out, 0, sizeof(*cmd_out));

    RosieIntentResult res;
    if (!rosie_intent_parse_json(&k_wfb_intent_schema, raw, &res)) return false;

    cmd_out->action        = (RosieWfBuilderAction)res.action_id;
    cmd_out->prefer_native = res.flag_native;
    cmd_out->submit        = res.flag_submit;
    cmd_out->wait_ms       = res.num_ms;
    cmd_out->scroll_dy     = res.num_delta;
    rosie_strlcpy(cmd_out->arg, res.arg, sizeof(cmd_out->arg));
    rosie_strlcpy(cmd_out->if_contains, res.cond, sizeof(cmd_out->if_contains));
    rosie_strlcpy(cmd_out->say, res.say, sizeof(cmd_out->say));
    if (res.var_name[0]) {
        sanitize_var_name(res.var_name, cmd_out->var_name, sizeof(cmd_out->var_name));
    }

    if (cmd_out->action == ROSIE_WFB_PICK_EXTRACT && !cmd_out->var_name[0]) {
        sanitize_var_name(cmd_out->arg[0] ? cmd_out->arg : "text",
                          cmd_out->var_name, sizeof(cmd_out->var_name));
    } else if (cmd_out->action == ROSIE_WFB_WAIT && cmd_out->wait_ms <= 0) {
        cmd_out->wait_ms = 1500;
    } else if (cmd_out->action == ROSIE_WFB_SCROLL && cmd_out->scroll_dy == 0) {
        cmd_out->scroll_dy = 6;
    } else if (cmd_out->action == ROSIE_WFB_KEY && !cmd_out->arg[0]) {
        return false;
    } else if (cmd_out->action == ROSIE_WFB_THINK && !cmd_out->arg[0]) {
        return false;
    } else if (cmd_out->action == ROSIE_WFB_CHAT && !cmd_out->say[0]) {
        return false;
    }
    return true;
}

/* ---------- Portable OS-Agnostic Workflow Studio Orchestrator ---------- */

static inline void studio_lock(const RosieWfStudioHost *h, void *hctx) {
    if (h && h->lock) h->lock(hctx);
}
static inline void studio_unlock(const RosieWfStudioHost *h, void *hctx) {
    if (h && h->unlock) h->unlock(hctx);
}

static bool studio_pick_and_add_step(RosieWfBuilder          *b,
                                     const RosieWfStudioHost *host,
                                     void                    *hctx,
                                     RosieWorkflowStepKind    kind,
                                     const char              *target_hint,
                                     const char              *text_or_var,
                                     bool                     submit,
                                     bool                     prefer_native,
                                     const char              *announce_prefix,
                                     bool                     tr,
                                     char                    *say_out,
                                     size_t                   say_cap) {
    bool use_web = (!prefer_native && host && host->bridge_connected && host->bridge_connected(hctx) &&
                    host->pick_web != NULL);
    char cue[320] = "";
    if (use_web) {
        if (tr) {
            snprintf(cue, sizeof(cue), "%s%sTarayıcında hedef öğeye tıkla veya Escape'e bas.",
                     announce_prefix ? announce_prefix : "", announce_prefix ? " " : "");
        } else {
            snprintf(cue, sizeof(cue), "%s%sClick the target element in your browser, or press Escape.",
                     announce_prefix ? announce_prefix : "", announce_prefix ? " " : "");
        }
    } else {
        if (tr) {
            snprintf(cue, sizeof(cue), "%s%sEkranda hedef alanın etrafına kutu çiz veya Escape'e bas.",
                     announce_prefix ? announce_prefix : "", announce_prefix ? " " : "");
        } else {
            snprintf(cue, sizeof(cue), "%s%sDrag a box around the target on screen, or press Escape.",
                     announce_prefix ? announce_prefix : "", announce_prefix ? " " : "");
        }
    }
    if (host && host->speak_cue) host->speak_cue(hctx, cue);

    bool added = false;
    char summary[256] = "";
    if (use_web) {
        RosieSemanticAnchor anchor;
        memset(&anchor, 0, sizeof(anchor));
        char url[256] = "";
        const char *prompt = (target_hint && *target_hint) ? target_hint : "Select target element";
        if (host->pick_web(hctx, prompt, &anchor, url, sizeof(url))) {
            if (target_hint && *target_hint && !anchor.fallback_intent[0]) {
                rosie_strlcpy(anchor.fallback_intent, target_hint, sizeof(anchor.fallback_intent));
            }
            studio_lock(host, hctx);
            added = rosie_wf_builder_add_web_step(b, kind, url, &anchor,
                                                  text_or_var, submit, summary, sizeof(summary));
            studio_unlock(host, hctx);
        }
    } else if (host && host->pick_native) {
        RosieVisualAnchor va;
        memset(&va, 0, sizeof(va));
        if (host->pick_native(hctx, target_hint, &va)) {
            studio_lock(host, hctx);
            added = rosie_wf_builder_add_native_step(b, kind, &va,
                                                     text_or_var, submit, summary, sizeof(summary));
            studio_unlock(host, hctx);
        }
    }

    if (added) {
        if (tr) {
            snprintf(say_out, say_cap,
                     "%s Başka adım eklemek için 'tıkla', 'yaz' ya da bitirmek için 'kaydet ve çalıştır' diyebilirsin.",
                     summary);
        } else {
            snprintf(say_out, say_cap, "%s Say another step, or say 'save' or 'save and run'.", summary);
        }
    } else {
        if (tr) {
            rosie_strlcpy(say_out,
                          "Seçim atlandı, iş akışı taslağı hala açık. 'Tıkla', 'yaz', 'bekle', 'kaydet' veya 'iptal' diyebilirsin.",
                          say_cap);
        } else {
            rosie_strlcpy(say_out,
                          "No problem, skipped picking for now. Say 'click', 'type', 'wait', 'save', or 'cancel'.",
                          say_cap);
        }
    }
    return true;
}

static RosieWorkflowStore *studio_load_store(const RosieWfStudioHost *host) {
    RosieWorkflowStore *st = (RosieWorkflowStore *)calloc(1u, sizeof(RosieWorkflowStore));
    if (!st) return NULL;
    char *owned = NULL;
    const char *dir = (host && host->workflows_dir_opt && host->workflows_dir_opt[0])
                    ? host->workflows_dir_opt : NULL;
    if (!dir) {
        owned = rosie_workflow_default_dir();
        dir = owned;
    }
    if (dir && *dir) (void)rosie_workflow_load_dir(st, dir);
    free(owned);
    return st;
}

bool rosie_wf_studio_exec_cmd(RosieWfBuilder          *b,
                              const RosieWfStudioHost *host,
                              void                    *hctx,
                              const RosieWfBuilderCmd *cmd,
                              const char              *lang,
                              char                    *say_out,
                              size_t                   say_cap) {
    if (!b || !host || !cmd || !say_out || say_cap == 0u) return false;
    say_out[0] = '\0';
    bool tr = (lang && strncmp(lang, "tr", 2) == 0);
    const char *dir_opt = (host->workflows_dir_opt && host->workflows_dir_opt[0])
                        ? host->workflows_dir_opt : NULL;

    switch (cmd->action) {
        case ROSIE_WFB_START: {
            char wf_name[96] = "";
            bool awaiting = false;
            studio_lock(host, hctx);
            rosie_wf_builder_start(b, cmd->arg, dir_opt);
            rosie_strlcpy(wf_name, b->draft.name, sizeof(wf_name));
            awaiting = b->awaiting_name;
            studio_unlock(host, hctx);

            if (awaiting) {
                rosie_strlcpy(say_out,
                              tr ? "İş akışı stüdyosu hazır! Bu iş akışına ne ad verelim?"
                                 : "Workflow studio ready! What should we call this workflow?",
                              say_cap);
                return true;
            }
            bool bridge_ok = (host->bridge_connected && host->bridge_connected(hctx));
            if (bridge_ok || cmd->prefer_native) {
                char pfx[160];
                if (tr) snprintf(pfx, sizeof(pfx), "'%.80s' iş akışı başlatıldı.", wf_name);
                else    snprintf(pfx, sizeof(pfx), "Recording workflow '%.80s'.", wf_name);
                return studio_pick_and_add_step(b, host, hctx, ROSIE_WF_STEP_CLICK, wf_name, NULL, false,
                                                cmd->prefer_native, pfx, tr, say_out, say_cap);
            }
            if (tr) {
                snprintf(say_out, say_cap,
                         "'%.80s' iş akışı açıldı. Tarayıcı eklentisi bağlıyken 'tıkla', ya da masaüstü için 'ekrandan tıkla' de.",
                         wf_name);
            } else {
                snprintf(say_out, say_cap,
                         "Recording workflow '%.80s'. Open your browser with the Rosie extension and say 'click', or say 'click on screen' to crop a native button.",
                         wf_name);
            }
            return true;
        }
        case ROSIE_WFB_PICK_CLICK:
            return studio_pick_and_add_step(b, host, hctx, ROSIE_WF_STEP_CLICK, cmd->arg, NULL, false,
                                            cmd->prefer_native, NULL, tr, say_out, say_cap);
        case ROSIE_WFB_PICK_TYPE:
            return studio_pick_and_add_step(b, host, hctx, ROSIE_WF_STEP_TYPE, "text input field",
                                            cmd->arg, cmd->submit, cmd->prefer_native, NULL, tr, say_out, say_cap);
        case ROSIE_WFB_PICK_EXTRACT: {
            const char *var = cmd->var_name[0] ? cmd->var_name : cmd->arg;
            const char *hint = cmd->arg[0] ? cmd->arg : "element to read";
            return studio_pick_and_add_step(b, host, hctx, ROSIE_WF_STEP_EXTRACT, hint,
                                            var, false, cmd->prefer_native, NULL, tr, say_out, say_cap);
        }
        case ROSIE_WFB_THINK: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool added = rosie_wf_builder_add_think(b, cmd->arg, cmd->var_name, cmd->if_contains);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (added) {
                if (cmd->say[0]) rosie_strlcpy(say_out, cmd->say, say_cap);
                else snprintf(say_out, say_cap,
                              tr ? "Yerel AI düşünme adımı eklendi (%u adım)."
                                 : "Added an AI think step (%u steps total).", n);
            } else {
                rosie_strlcpy(say_out, tr ? "Düşünme adımı eklenemedi." : "Could not add think step.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_GATE: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool added = rosie_wf_builder_add_gate(b, cmd->arg, ROSIE_WF_GATE_CONFIRM);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (added) {
                if (cmd->say[0]) rosie_strlcpy(say_out, cmd->say, say_cap);
                else snprintf(say_out, say_cap,
                              tr ? "Onay kapısı eklendi (%u adım)."
                                 : "Added a confirmation gate (%u steps total).", n);
            } else {
                rosie_strlcpy(say_out, tr ? "Onay kapısı eklenemedi." : "Could not add confirmation gate.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_CHAT:
            if (cmd->say[0]) {
                rosie_strlcpy(say_out, cmd->say, say_cap);
                return true;
            }
            return false;
        case ROSIE_WFB_WAIT: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool added = rosie_wf_builder_add_wait(b, cmd->arg, cmd->wait_ms);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (added) {
                if (cmd->say[0]) rosie_strlcpy(say_out, cmd->say, say_cap);
                else snprintf(say_out, say_cap,
                              tr ? "Bekleme adımı eklendi (%u adım). Devam edebilir veya 'kaydet' diyebilirsin."
                                 : "Added a wait step (%u steps total). Say another step or 'save'.", n);
            } else {
                rosie_strlcpy(say_out, tr ? "Adım eklenemedi." : "Could not add wait step.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_KEY: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool added = rosie_wf_builder_add_key(b, cmd->arg);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (added) {
                if (cmd->say[0]) rosie_strlcpy(say_out, cmd->say, say_cap);
                else snprintf(say_out, say_cap,
                              tr ? "'%.32s' tuş adımı eklendi (%u adım)." : "Added key press '%.32s' (%u steps total).",
                              cmd->arg, n);
            } else {
                rosie_strlcpy(say_out, tr ? "Tuş adımı eklenemedi." : "Could not add key step.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_SCROLL: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool added = rosie_wf_builder_add_scroll(b, cmd->scroll_dy);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (added) {
                if (cmd->say[0]) rosie_strlcpy(say_out, cmd->say, say_cap);
                else snprintf(say_out, say_cap,
                              tr ? "Kaydırma adımı eklendi (%u adım)." : "Added scroll step (%u steps total).", n);
            } else {
                rosie_strlcpy(say_out, tr ? "Kaydırma eklenemedi." : "Could not add scroll step.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_UNDO: {
            uint32_t n = 0u;
            studio_lock(host, hctx);
            bool undone = rosie_wf_builder_undo(b);
            n = b->draft.n_steps;
            studio_unlock(host, hctx);
            if (undone) {
                snprintf(say_out, say_cap,
                         tr ? "Son adım geri alındı, şimdi %u adım var." : "Removed the last step, now at %u steps.", n);
            } else {
                rosie_strlcpy(say_out, tr ? "Geri alınacak adım yok." : "No steps to undo yet.", say_cap);
            }
            return true;
        }
        case ROSIE_WFB_SAVE:
        case ROSIE_WFB_SAVE_AND_RUN: {
            char slug[64] = "", name[96] = "", saved_path[512] = "";
            uint32_t n = 0u;
            bool saved = false;
            studio_lock(host, hctx);
            n = b->draft.n_steps;
            rosie_strlcpy(slug, b->draft.slug, sizeof(slug));
            rosie_strlcpy(name, b->draft.name, sizeof(name));
            if (n > 0u) saved = rosie_wf_builder_save(b, saved_path, sizeof(saved_path));
            studio_unlock(host, hctx);
            if (n == 0u) {
                rosie_strlcpy(say_out,
                              tr ? "Henüz hiç adım eklenmedi. Önce 'tıkla' deyip bir öğe seç, ya da 'iptal' de."
                                 : "This workflow has no steps yet. Say 'click' to pick an element first, or 'cancel' to discard.",
                              say_cap);
                return true;
            }
            if (!saved) {
                rosie_strlcpy(say_out,
                              tr ? "İş akışı dosyası kaydedilemedi." : "I couldn't save the workflow file to disk.",
                              say_cap);
                return true;
            }
            if (cmd->action == ROSIE_WFB_SAVE_AND_RUN) {
                bool ran = (host->run_workflow && host->run_workflow(hctx, slug, false));
                snprintf(say_out, say_cap,
                         tr ? "'%.64s' kaydedildi (%u adım)%s" : "Saved workflow '%.64s' (%u steps)%s",
                         name, n,
                         ran ? (tr ? " ve şimdi çalıştırıyorum." : " and running it now.")
                             : (tr ? ", ama başlatılamadı." : ", though I couldn't start it right now."));
            } else {
                snprintf(say_out, say_cap,
                         tr ? "'%.64s' iş akışını %u adımla kaydettim. İstediğin zaman 'çalıştır %.48s' diyebilirsin."
                            : "Saved workflow '%.64s' with %u steps. Anytime you want, just say 'run %.48s'.",
                         name, n, name);
            }
            return true;
        }
        case ROSIE_WFB_CANCEL:
            studio_lock(host, hctx);
            rosie_wf_builder_cancel(b);
            studio_unlock(host, hctx);
            rosie_strlcpy(say_out, tr ? "İş akışı taslağı iptal edildi." : "Discarded the workflow draft.", say_cap);
            return true;
        case ROSIE_WFB_RUN:
        case ROSIE_WFB_DRY_RUN:
        case ROSIE_WFB_RESUME: {
            char target[128] = "";
            rosie_strlcpy(target, cmd->arg, sizeof(target));
            if (!target[0]) {
                RosieWorkflowStore *st = studio_load_store(host);
                if (st && st->count == 1u) rosie_strlcpy(target, st->items[0].slug, sizeof(target));
                free(st);
            }
            if (!target[0]) {
                rosie_strlcpy(say_out,
                              tr ? "Hangi iş akışını çalıştırmamı istersin? 'İş akışlarını listele' diyebilirsin."
                                 : "Which workflow would you like to run? Say 'list my workflows' to hear them.",
                              say_cap);
                return true;
            }
            bool started = (cmd->action == ROSIE_WFB_RESUME)
                         ? (host->resume_workflow && host->resume_workflow(hctx, target))
                         : (host->run_workflow && host->run_workflow(hctx, target, cmd->action == ROSIE_WFB_DRY_RUN));
            if (started) {
                const char *verb = (cmd->action == ROSIE_WFB_RESUME) ? (tr ? "devam ettiriyorum" : "Resuming")
                                 : (cmd->action == ROSIE_WFB_DRY_RUN) ? (tr ? "test ediyorum" : "Dry-running")
                                 : (tr ? "çalıştırıyorum" : "Running");
                if (tr) snprintf(say_out, say_cap, "'%.64s' iş akışını %s.", target, verb);
                else    snprintf(say_out, say_cap, "%s workflow '%.64s' now.", verb, target);
            } else {
                if (tr) snprintf(say_out, say_cap, "'%.64s' adında kayıtlı bir iş akışı bulamadım.", target);
                else    snprintf(say_out, say_cap, "I couldn't find or start workflow '%.64s'. Say 'list my workflows' to check.", target);
            }
            return true;
        }
        case ROSIE_WFB_STOP: {
            uint32_t n = host->stop_workflow ? host->stop_workflow(hctx, cmd->arg[0] ? cmd->arg : NULL) : 0u;
            if (n > 0u) {
                snprintf(say_out, say_cap,
                         tr ? "%u aktif iş akışı durduruldu." : "Stopping %u running workflow%s.",
                         n, n == 1u ? "" : "s");
            } else {
                rosie_strlcpy(say_out,
                              tr ? "Şu an çalışan bir iş akışı yok." : "No workflows are running right now.",
                              say_cap);
            }
            return true;
        }
        case ROSIE_WFB_LIST: {
            RosieWorkflowStore *st = studio_load_store(host);
            if (!st || st->count == 0u) {
                rosie_strlcpy(say_out,
                              tr ? "Henüz kayıtlı iş akışın yok. 'Yeni iş akışı oluştur' diyerek hemen kaydedebilirsin."
                                 : "You don't have any saved workflows yet. Say 'create a workflow' followed by what it should do to record one.",
                              say_cap);
            } else {
                RosieStr list;
                rosie_str_init(&list, 256u);
                rosie_str_append_fmt(&list, tr ? "%u kayıtlı iş akışın var: " : "You have %u saved workflow%s: ",
                                     st->count, tr ? "" : (st->count == 1u ? "" : "s"));
                for (uint32_t i = 0u; i < st->count && i < 8u; i++) {
                    if (i > 0u) rosie_str_append(&list, ", ");
                    rosie_str_append(&list, st->items[i].name);
                }
                rosie_str_append(&list, ".");
                rosie_strlcpy(say_out, list.data ? list.data : "", say_cap);
                rosie_str_clear(&list);
            }
            free(st);
            return true;
        }
        case ROSIE_WFB_NONE:
            break;
    }
    return false;
}

bool rosie_wf_studio_handle_utterance(RosieWfBuilder          *b,
                                      const RosieWfStudioHost *host,
                                      void                    *hctx,
                                      const char              *utterance,
                                      const char              *lang,
                                      char                    *say_out,
                                      size_t                   say_cap) {
    if (!b || !host || !utterance || !*utterance || !say_out || say_cap == 0u) return false;
    say_out[0] = '\0';

    bool b_active = false, b_awaiting = false;
    studio_lock(host, hctx);
    b_active   = b->active;
    b_awaiting = b->awaiting_name;
    studio_unlock(host, hctx);

    const char *dir_opt = (host->workflows_dir_opt && host->workflows_dir_opt[0])
                        ? host->workflows_dir_opt : NULL;

    /* 1) 2-turn naming flow: Turn 1 "create a workflow" -> Turn 2 "<name>" */
    if (b_active && b_awaiting) {
        RosieWfBuilderCmd ctrl;
        if (rosie_wf_builder_parse_utterance(utterance, true, NULL, &ctrl) &&
            (ctrl.action == ROSIE_WFB_CANCEL || ctrl.action == ROSIE_WFB_LIST ||
             ctrl.action == ROSIE_WFB_STOP   || ctrl.action == ROSIE_WFB_SAVE)) {
            return rosie_wf_studio_exec_cmd(b, host, hctx, &ctrl, lang, say_out, say_cap);
        }
        bool tr = (lang && strncmp(lang, "tr", 2) == 0);
        char wf_name[96] = "";
        studio_lock(host, hctx);
        rosie_wf_builder_rename(b, utterance, dir_opt);
        rosie_strlcpy(wf_name, b->draft.name, sizeof(wf_name));
        studio_unlock(host, hctx);

        bool bridge_ok = (host->bridge_connected && host->bridge_connected(hctx));
        if (bridge_ok) {
            char pfx[160];
            if (tr) snprintf(pfx, sizeof(pfx), "'%.80s' adı verildi.", wf_name);
            else    snprintf(pfx, sizeof(pfx), "Named it '%.80s'.", wf_name);
            return studio_pick_and_add_step(b, host, hctx, ROSIE_WF_STEP_CLICK, wf_name, NULL, false, false,
                                            pfx, tr, say_out, say_cap);
        }
        if (tr) {
            snprintf(say_out, say_cap,
                     "'%.80s' adı verildi. Tarayıcıda öğe seçmek için 'tıkla', masaüstü için 'ekrandan tıkla' de.",
                     wf_name);
        } else {
            snprintf(say_out, say_cap,
                     "Named it '%.80s'. Say 'click' to pick an element, or 'click on screen' to crop a native app button.",
                     wf_name);
        }
        return true;
    }

    /* 2) Active Studio Session: Universal Language-Agnostic LLM Interpreter (`rosie_intent`)! */
    if (b_active) {
        char prompt[1536] = "";
        studio_lock(host, hctx);
        rosie_wf_builder_build_llm_prompt(b, utterance, lang, prompt, sizeof(prompt));
        studio_unlock(host, hctx);

        RosieWfBuilderCmd cmd;
        memset(&cmd, 0, sizeof(cmd));
        bool matched = false;
        char raw[1024] = "";
        if (prompt[0] && host->llm_decide &&
            host->llm_decide(hctx, rosie_wf_builder_llm_system_prompt(), prompt, raw, sizeof(raw)) &&
            rosie_wf_builder_parse_llm_json(raw, &cmd)) {
            matched = true;
        } else {
            matched = rosie_wf_builder_parse_utterance(utterance, true, NULL, &cmd);
        }
        if (!matched) return false;
        return rosie_wf_studio_exec_cmd(b, host, hctx, &cmd, lang, say_out, say_cap);
    }

    /* 3) Idle State: Fast-path ONLY exact saved workflow triggers (0 ms deterministic playback). */
    RosieWorkflowStore *st = studio_load_store(host);
    if (!st || st->count == 0u) {
        free(st);
        return false;
    }
    const RosieWorkflow *hit = rosie_workflow_match_trigger(st, utterance);
    if (!hit) {
        free(st);
        return false;
    }
    RosieWfBuilderCmd cmd;
    memset(&cmd, 0, sizeof(cmd));
    cmd.action = ROSIE_WFB_RUN;
    rosie_strlcpy(cmd.arg, hit->slug, sizeof(cmd.arg));
    free(st);
    return rosie_wf_studio_exec_cmd(b, host, hctx, &cmd, lang, say_out, say_cap);
}

bool rosie_wf_studio_handle_llm_op(RosieWfBuilder          *b,
                                   const RosieWfStudioHost *host,
                                   void                    *hctx,
                                   const char              *workflow_op,
                                   const char              *lang,
                                   char                    *say_out,
                                   size_t                   say_cap) {
    if (!b || !host || !workflow_op || !*workflow_op || !say_out || say_cap == 0u) return false;
    RosieWfBuilderCmd cmd;
    memset(&cmd, 0, sizeof(cmd));

    if (strncmp(workflow_op, "create:", 7) == 0) {
        cmd.action = ROSIE_WFB_START;
        rosie_strlcpy(cmd.arg, workflow_op + 7, sizeof(cmd.arg));
    } else if (rosie_str_ieq(workflow_op, "create")) {
        cmd.action = ROSIE_WFB_START;
    } else if (strncmp(workflow_op, "run:", 4) == 0) {
        cmd.action = ROSIE_WFB_RUN;
        rosie_strlcpy(cmd.arg, workflow_op + 4, sizeof(cmd.arg));
    } else if (strncmp(workflow_op, "dry_run:", 8) == 0) {
        cmd.action = ROSIE_WFB_DRY_RUN;
        rosie_strlcpy(cmd.arg, workflow_op + 8, sizeof(cmd.arg));
    } else if (strncmp(workflow_op, "resume:", 7) == 0) {
        cmd.action = ROSIE_WFB_RESUME;
        rosie_strlcpy(cmd.arg, workflow_op + 7, sizeof(cmd.arg));
    } else if (strncmp(workflow_op, "stop:", 5) == 0) {
        cmd.action = ROSIE_WFB_STOP;
        rosie_strlcpy(cmd.arg, workflow_op + 5, sizeof(cmd.arg));
        rosie_str_trim_inplace(cmd.arg);
        if (rosie_str_ieq(cmd.arg, "workflow") || rosie_str_ieq(cmd.arg, "all") ||
            rosie_str_ieq(cmd.arg, "workflows") || rosie_str_ieq(cmd.arg, "current")) {
            cmd.arg[0] = '\0';
        }
    } else if (rosie_str_ieq(workflow_op, "stop")) {
        cmd.action = ROSIE_WFB_STOP;
    } else if (rosie_str_ieq(workflow_op, "list")) {
        cmd.action = ROSIE_WFB_LIST;
    } else {
        return false;
    }
    rosie_str_trim_inplace(cmd.arg);
    return rosie_wf_studio_exec_cmd(b, host, hctx, &cmd, lang, say_out, say_cap);
}

bool rosie_wf_builder_save(RosieWfBuilder *b, char *saved_path_out, size_t path_cap) {
    if (!b || !b->active || b->draft.n_steps == 0u || !b->draft.path[0]) return false;
    char *dir = rosie_fs_dirname(b->draft.path);
    if (dir) {
        (void)rosie_fs_mkdir_p(dir);
        free(dir);
    }
    if (!rosie_workflow_save_file(&b->draft)) return false;
    if (saved_path_out && path_cap > 0u) {
        rosie_strlcpy(saved_path_out, b->draft.path, path_cap);
    }
    b->active = false;
    return true;
}
