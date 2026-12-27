/* Pure C17 Voice-Driven Workflow Builder State Machine Implementation. */
#include "core/rosie_workflow_builder.h"

#include "core/rosie_base.h"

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
    refresh_lane(wf);

    if (summary_out && summary_cap > 0u) {
        const char *lbl = visual->ocr_label[0] ? visual->ocr_label
                        : (visual->intent[0] ? visual->intent : "screen region");
        snprintf(summary_out, summary_cap, "Added native %s on \"%.48s\" (%u steps total).",
                 rosie_workflow_step_kind_name(kind), lbl, wf->n_steps);
    }
    return true;
}

bool rosie_wf_builder_add_wait(RosieWfBuilder *b, const char *until_text, int32_t quiet_ms) {
    if (!b || !b->active || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "wait", ROSIE_WF_STEP_WAIT);
    if (b->last_tab_alias[0]) rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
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
    if (b->last_tab_alias[0]) rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
    rosie_strlcpy(st->key, key_combo, sizeof(st->key));
    return true;
}

bool rosie_wf_builder_add_scroll(RosieWfBuilder *b, int32_t dy) {
    if (!b || !b->active || b->draft.n_steps >= ROSIE_WF_MAX_STEPS) return false;
    b->awaiting_name = false;
    RosieWorkflowStep *st = &b->draft.steps[b->draft.n_steps++];
    init_builder_step(st, ++b->step_seq, "scroll", ROSIE_WF_STEP_SCROLL);
    if (b->last_tab_alias[0]) rosie_strlcpy(st->tab_alias, b->last_tab_alias, sizeof(st->tab_alias));
    st->scroll_dy = (dy != 0) ? dy : 6;
    return true;
}

bool rosie_wf_builder_undo(RosieWfBuilder *b) {
    if (!b || !b->active || b->draft.n_steps == 0u) return false;
    b->draft.n_steps--;
    refresh_lane(&b->draft);
    return true;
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
