/* Pure C17 Deterministic Hybrid Workflow Engine Implementation. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_workflow.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <dirent.h>
#endif

/* ---------- Enum Name Helpers ---------- */

const char *rosie_workflow_lane_name(RosieWorkflowLane lane) {
    switch (lane) {
        case ROSIE_WF_LANE_BROWSER_BG: return "browser_background";
        case ROSIE_WF_LANE_NATIVE_FG:  return "native_fg";
        case ROSIE_WF_LANE_HYBRID:     return "hybrid";
    }
    return "browser_background";
}

const char *rosie_workflow_gate_name(RosieWorkflowGateMode gate) {
    switch (gate) {
        case ROSIE_WF_GATE_AUTO:    return "auto";
        case ROSIE_WF_GATE_CONFIRM: return "confirm";
        case ROSIE_WF_GATE_DRY_RUN: return "dry_run";
    }
    return "auto";
}

const char *rosie_workflow_step_kind_name(RosieWorkflowStepKind kind) {
    switch (kind) {
        case ROSIE_WF_STEP_NONE:    return "none";
        case ROSIE_WF_STEP_TAB:     return "tab";
        case ROSIE_WF_STEP_APP:     return "app";
        case ROSIE_WF_STEP_CLICK:   return "click";
        case ROSIE_WF_STEP_TYPE:    return "type";
        case ROSIE_WF_STEP_KEY:     return "key";
        case ROSIE_WF_STEP_SCROLL:  return "scroll";
        case ROSIE_WF_STEP_WAIT:    return "wait";
        case ROSIE_WF_STEP_EXTRACT: return "extract";
        case ROSIE_WF_STEP_THINK:   return "think";
        case ROSIE_WF_STEP_GATE:    return "gate";
    }
    return "none";
}

const char *rosie_workflow_status_name(RosieWorkflowStatus status) {
    switch (status) {
        case ROSIE_WF_STATUS_OK:              return "ok";
        case ROSIE_WF_STATUS_STOPPED_QUIETLY: return "stopped_quietly";
        case ROSIE_WF_STATUS_DEFERRED:        return "deferred";
        case ROSIE_WF_STATUS_DENIED:          return "denied";
        case ROSIE_WF_STATUS_NEEDS_USER:      return "needs_user";
        case ROSIE_WF_STATUS_FAILED:          return "failed";
    }
    return "failed";
}

static RosieWorkflowLane parse_lane(const char *s) {
    if (!s) return ROSIE_WF_LANE_BROWSER_BG;
    if (rosie_str_ieq(s, "native_fg") || rosie_str_ieq(s, "native")) return ROSIE_WF_LANE_NATIVE_FG;
    if (rosie_str_ieq(s, "hybrid")) return ROSIE_WF_LANE_HYBRID;
    return ROSIE_WF_LANE_BROWSER_BG;
}

static RosieWorkflowGateMode parse_gate(const char *s) {
    if (!s) return ROSIE_WF_GATE_AUTO;
    if (rosie_str_ieq(s, "confirm") || rosie_str_ieq(s, "confirm_before_send")) return ROSIE_WF_GATE_CONFIRM;
    if (rosie_str_ieq(s, "dry_run") || rosie_str_ieq(s, "dry-run")) return ROSIE_WF_GATE_DRY_RUN;
    return ROSIE_WF_GATE_AUTO;
}

static RosieWorkflowStepKind parse_step_kind(const char *s) {
    if (!s) return ROSIE_WF_STEP_NONE;
    if (rosie_str_ieq(s, "tab"))     return ROSIE_WF_STEP_TAB;
    if (rosie_str_ieq(s, "app"))     return ROSIE_WF_STEP_APP;
    if (rosie_str_ieq(s, "click"))   return ROSIE_WF_STEP_CLICK;
    if (rosie_str_ieq(s, "type"))    return ROSIE_WF_STEP_TYPE;
    if (rosie_str_ieq(s, "key"))     return ROSIE_WF_STEP_KEY;
    if (rosie_str_ieq(s, "scroll"))  return ROSIE_WF_STEP_SCROLL;
    if (rosie_str_ieq(s, "wait"))    return ROSIE_WF_STEP_WAIT;
    if (rosie_str_ieq(s, "extract")) return ROSIE_WF_STEP_EXTRACT;
    if (rosie_str_ieq(s, "think"))   return ROSIE_WF_STEP_THINK;
    if (rosie_str_ieq(s, "gate"))    return ROSIE_WF_STEP_GATE;
    return ROSIE_WF_STEP_NONE;
}

static RosieWorkflowBranchPolicy parse_branch_policy(const char *s, RosieWorkflowBranchPolicy def_val) {
    if (!s || !*s) return def_val;
    if (rosie_str_ieq(s, "stop_quietly")) return ROSIE_WF_ON_FAIL_STOP_QUIETLY;
    if (rosie_str_ieq(s, "skip_next"))    return ROSIE_WF_ON_FAIL_SKIP_NEXT;
    if (rosie_str_ieq(s, "continue"))     return ROSIE_WF_ON_FAIL_CONTINUE;
    if (rosie_str_ieq(s, "fail") || rosie_str_ieq(s, "abort")) return ROSIE_WF_ON_FAIL_ABORT;
    return def_val;
}

static const char *branch_policy_name(RosieWorkflowBranchPolicy p) {
    switch (p) {
        case ROSIE_WF_ON_FAIL_ABORT:        return "fail";
        case ROSIE_WF_ON_FAIL_STOP_QUIETLY: return "stop_quietly";
        case ROSIE_WF_ON_FAIL_SKIP_NEXT:    return "skip_next";
        case ROSIE_WF_ON_FAIL_CONTINUE:     return "continue";
    }
    return "fail";
}

/* ---------- Variable Store & Safe `{{var}}` Interpolation ---------- */

void rosie_wf_vars_init(RosieWorkflowVars *vars) {
    if (vars) memset(vars, 0, sizeof(*vars));
}

bool rosie_wf_vars_set(RosieWorkflowVars *vars, const char *key, const char *value) {
    if (!vars || !key || !*key) return false;
    for (uint32_t i = 0u; i < vars->count; i++) {
        if (strcmp(vars->items[i].key, key) == 0) {
            rosie_strlcpy(vars->items[i].value, value ? value : "", sizeof(vars->items[i].value));
            return true;
        }
    }
    if (vars->count >= ROSIE_WF_MAX_VARS) return false;
    RosieWorkflowVar *v = &vars->items[vars->count++];
    rosie_strlcpy(v->key, key, sizeof(v->key));
    rosie_strlcpy(v->value, value ? value : "", sizeof(v->value));
    return true;
}

const char *rosie_wf_vars_get(const RosieWorkflowVars *vars, const char *key) {
    if (!vars || !key || !*key) return NULL;
    for (uint32_t i = 0u; i < vars->count; i++) {
        if (strcmp(vars->items[i].key, key) == 0) return vars->items[i].value;
    }
    return NULL;
}

size_t rosie_wf_expand_vars(const RosieWorkflowVars *vars, const char *tmpl,
                            char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!tmpl || !*tmpl) return 0u;

    size_t o = 0u;
    const char *p = tmpl;
    while (*p && o + 1u < out_cap) {
        if (p[0] == '{' && p[1] == '{') {
            const char *end = strstr(p + 2, "}}");
            if (end && end > p + 2 && (size_t)(end - (p + 2)) < 48u) {
                char k[48];
                size_t kl = (size_t)(end - (p + 2));
                memcpy(k, p + 2, kl);
                k[kl] = '\0';
                rosie_str_trim_inplace(k);
                const char *val = rosie_wf_vars_get(vars, k);
                if (val) {
                    size_t vl = strlen(val);
                    size_t take = (vl < out_cap - 1u - o) ? vl : (out_cap - 1u - o);
                    if (take > 0u) {
                        memcpy(out + o, val, take);
                        o += take;
                    }
                }
                p = end + 2;
                continue;
            }
        }
        out[o++] = *p++;
    }
    out[o] = '\0';
    return o;
}

/* ---------- Directory & Slug Helpers ---------- */

char *rosie_workflow_default_dir(void) {
    char *cfg = rosie_user_config_dir();
    if (!cfg) return NULL;
    char *rdir = rosie_fs_join(cfg, "rosie");
    free(cfg);
    if (!rdir) return NULL;
    char *dir = rosie_fs_join(rdir, "workflows");
    free(rdir);
    return dir;
}

void rosie_workflow_slugify(const char *name, char *slug_out, size_t cap) {
    if (!slug_out || cap == 0u) return;
    slug_out[0] = '\0';
    if (!name || !*name) {
        rosie_strlcpy(slug_out, "workflow", cap);
        return;
    }
    size_t o = 0u;
    bool prev_dash = true;
    for (const unsigned char *p = (const unsigned char *)name; *p && o + 1u < cap; p++) {
        if (isalnum(*p)) {
            slug_out[o++] = (char)tolower(*p);
            prev_dash = false;
        } else if (!prev_dash) {
            slug_out[o++] = '-';
            prev_dash = true;
        }
    }
    while (o > 0u && slug_out[o - 1u] == '-') o--;
    slug_out[o] = '\0';
    if (o == 0u) rosie_strlcpy(slug_out, "workflow", cap);
}

/* ---------- Zero-Dependency Declarative YAML Parser & Round-Trip Serializer ---------- */

static void unquote_yaml_val(const char *raw, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!raw) return;
    while (*raw && (*raw == ' ' || *raw == '\t')) raw++;
    size_t len = strlen(raw);
    while (len > 0u && (raw[len - 1u] == ' ' || raw[len - 1u] == '\t' ||
                        raw[len - 1u] == '\r' || raw[len - 1u] == '\n')) {
        len--;
    }
    if (len == 0u) return;

    if ((raw[0] == '"' && len >= 2u && raw[len - 1u] == '"') ||
        (raw[0] == '\'' && len >= 2u && raw[len - 1u] == '\'')) {
        char q = raw[0];
        size_t o = 0u;
        for (size_t i = 1u; i + 1u < len && o + 1u < cap; i++) {
            if (q == '"' && raw[i] == '\\' && i + 2u < len) {
                i++;
                if (raw[i] == 'n')      out[o++] = '\n';
                else if (raw[i] == 't') out[o++] = '\t';
                else if (raw[i] == 'r') out[o++] = '\r';
                else                    out[o++] = raw[i];
            } else {
                out[o++] = raw[i];
            }
        }
        out[o] = '\0';
        return;
    }

    /* Strip unquoted inline comment (` # ...`) */
    for (size_t i = 0u; i < len; i++) {
        if (raw[i] == '#' && (i == 0u || raw[i - 1u] == ' ' || raw[i - 1u] == '\t')) {
            len = i;
            while (len > 0u && (raw[len - 1u] == ' ' || raw[len - 1u] == '\t')) len--;
            break;
        }
    }
    size_t copy = (len < cap - 1u) ? len : (cap - 1u);
    memcpy(out, raw, copy);
    out[copy] = '\0';
}

static bool parse_bool_val(const char *s, bool def_v) {
    if (!s || !*s) return def_v;
    if (rosie_str_ieq(s, "true") || rosie_str_ieq(s, "yes") || strcmp(s, "1") == 0) return true;
    if (rosie_str_ieq(s, "false") || rosie_str_ieq(s, "no") || strcmp(s, "0") == 0) return false;
    return def_v;
}

static void init_step_defaults(RosieWorkflowStep *st) {
    memset(st, 0, sizeof(*st));
    st->reuse_tab  = true;
    st->background = true;
    st->quiet_ms   = 1500;
    st->timeout_ms = 15000;
    st->on_timeout = ROSIE_WF_ON_FAIL_ABORT;
    st->on_false   = ROSIE_WF_ON_FAIL_STOP_QUIETLY;
    st->gate_mode  = ROSIE_WF_GATE_CONFIRM;
}

static void assign_step_kv(RosieWorkflowStep *st, int sub_block, const char *key, const char *val) {
    if (!st || !key || !*key) return;
    if (sub_block == 1) { /* anchor: */
        st->has_semantic = true;
        if (strcmp(key, "role") == 0)            rosie_strlcpy(st->semantic.role, val, sizeof(st->semantic.role));
        else if (strcmp(key, "aria_label") == 0) rosie_strlcpy(st->semantic.aria_label, val, sizeof(st->semantic.aria_label));
        else if (strcmp(key, "test_id") == 0)    rosie_strlcpy(st->semantic.test_id, val, sizeof(st->semantic.test_id));
        else if (strcmp(key, "text_hint") == 0)  rosie_strlcpy(st->semantic.text_hint, val, sizeof(st->semantic.text_hint));
        else if (strcmp(key, "landmark") == 0)   rosie_strlcpy(st->semantic.landmark, val, sizeof(st->semantic.landmark));
        else if (strcmp(key, "near_text") == 0)  rosie_strlcpy(st->semantic.near_text, val, sizeof(st->semantic.near_text));
        else if (strcmp(key, "fallback_intent") == 0 || strcmp(key, "intent") == 0)
            rosie_strlcpy(st->semantic.fallback_intent, val, sizeof(st->semantic.fallback_intent));
        else if (strcmp(key, "contenteditable") == 0) st->semantic.contenteditable = parse_bool_val(val, false);
        else if (strcmp(key, "nth") == 0)             st->semantic.nth = (int32_t)strtol(val, NULL, 10);
        return;
    }
    if (sub_block == 2) { /* visual: */
        st->has_visual = true;
        if (strcmp(key, "app_id") == 0)          rosie_strlcpy(st->visual.app_id, val, sizeof(st->visual.app_id));
        else if (strcmp(key, "title_hint") == 0) rosie_strlcpy(st->visual.title_hint, val, sizeof(st->visual.title_hint));
        else if (strcmp(key, "norm_x") == 0)     st->visual.norm_x = strtof(val, NULL);
        else if (strcmp(key, "norm_y") == 0)     st->visual.norm_y = strtof(val, NULL);
        else if (strcmp(key, "norm_w") == 0)     st->visual.norm_w = strtof(val, NULL);
        else if (strcmp(key, "norm_h") == 0)     st->visual.norm_h = strtof(val, NULL);
        else if (strcmp(key, "dhash64") == 0)    (void)rosie_wf_hex64_parse(val, &st->visual.dhash64);
        else if (strcmp(key, "luma_mean") == 0)  st->visual.luma_mean = (uint8_t)strtoul(val, NULL, 10);
        else if (strcmp(key, "luma_contrast") == 0) st->visual.luma_contrast = (uint8_t)strtoul(val, NULL, 10);
        else if (strcmp(key, "ocr_label") == 0)  rosie_strlcpy(st->visual.ocr_label, val, sizeof(st->visual.ocr_label));
        else if (strcmp(key, "intent") == 0)     rosie_strlcpy(st->visual.intent, val, sizeof(st->visual.intent));
        return;
    }

    if (strcmp(key, "id") == 0)              rosie_strlcpy(st->id, val, sizeof(st->id));
    else if (strcmp(key, "action") == 0)     st->kind = parse_step_kind(val);
    else if (strcmp(key, "tab") == 0)        rosie_strlcpy(st->tab_alias, val, sizeof(st->tab_alias));
    else if (strcmp(key, "url") == 0)        rosie_strlcpy(st->url, val, sizeof(st->url));
    else if (strcmp(key, "reuse") == 0)      st->reuse_tab = parse_bool_val(val, true);
    else if (strcmp(key, "background") == 0) st->background = parse_bool_val(val, true);
    else if (strcmp(key, "app") == 0)        rosie_strlcpy(st->app_id, val, sizeof(st->app_id));
    else if (strcmp(key, "cmd") == 0)        rosie_strlcpy(st->app_cmd, val, sizeof(st->app_cmd));
    else if (strcmp(key, "text") == 0)       rosie_strlcpy(st->text, val, sizeof(st->text));
    else if (strcmp(key, "key") == 0)        rosie_strlcpy(st->key, val, sizeof(st->key));
    else if (strcmp(key, "submit") == 0)     st->submit = parse_bool_val(val, false);
    else if (strcmp(key, "scroll_dy") == 0)  st->scroll_dy = (int32_t)strtol(val, NULL, 10);
    else if (strcmp(key, "into") == 0)       rosie_strlcpy(st->into_var, val, sizeof(st->into_var));
    else if (strcmp(key, "until") == 0 || strcmp(key, "until_text") == 0)
        rosie_strlcpy(st->until_text, rosie_str_ieq(val, "dom_calm") ? "" : val, sizeof(st->until_text));
    else if (strcmp(key, "quiet_ms") == 0)   st->quiet_ms = (int32_t)strtol(val, NULL, 10);
    else if (strcmp(key, "timeout_ms") == 0) st->timeout_ms = (int32_t)strtol(val, NULL, 10);
    else if (strcmp(key, "on_timeout") == 0) st->on_timeout = parse_branch_policy(val, ROSIE_WF_ON_FAIL_ABORT);
    else if (strcmp(key, "prompt") == 0)     rosie_strlcpy(st->prompt, val, sizeof(st->prompt));
    else if (strcmp(key, "if_contains") == 0) rosie_strlcpy(st->if_contains, val, sizeof(st->if_contains));
    else if (strcmp(key, "if_equals") == 0)  rosie_strlcpy(st->if_equals, val, sizeof(st->if_equals));
    else if (strcmp(key, "on_false") == 0)   st->on_false = parse_branch_policy(val, ROSIE_WF_ON_FAIL_STOP_QUIETLY);
    else if (strcmp(key, "gate_mode") == 0 || strcmp(key, "mode") == 0) st->gate_mode = parse_gate(val);
}

bool rosie_workflow_parse_yaml(const char *yaml_text, const char *slug_hint,
                               const char *path_hint, RosieWorkflow *out) {
    if (!yaml_text || !*yaml_text || !out) return false;
    memset(out, 0, sizeof(*out));
    out->enabled      = true;
    out->lane         = ROSIE_WF_LANE_BROWSER_BG;
    out->default_gate = ROSIE_WF_GATE_AUTO;
    if (slug_hint && *slug_hint) rosie_strlcpy(out->slug, slug_hint, sizeof(out->slug));
    if (path_hint && *path_hint) rosie_strlcpy(out->path, path_hint, sizeof(out->path));

    enum { SEC_ROOT = 0, SEC_TRIGGERS, SEC_STEPS } section = SEC_ROOT;
    int sub_block = 0; /* 0 = step root, 1 = anchor, 2 = visual */
    int sub_indent = 0;

    const char *p = yaml_text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        char line[1024];
        size_t take = (llen < sizeof(line) - 1u) ? llen : (sizeof(line) - 1u);
        memcpy(line, p, take);
        line[take] = '\0';
        p = eol ? (eol + 1) : (p + llen);
        if (take > 0u && line[take - 1u] == '\r') line[--take] = '\0';

        int indent = 0;
        while (line[indent] == ' ') indent++;
        const char *tr = line + indent;
        if (*tr == '\0' || *tr == '#') continue;

        if (indent == 0) {
            sub_block = 0;
            const char *colon = strchr(tr, ':');
            if (!colon) continue;
            char k[64];
            size_t kl = (size_t)(colon - tr);
            if (kl >= sizeof(k)) kl = sizeof(k) - 1u;
            memcpy(k, tr, kl);
            k[kl] = '\0';
            rosie_str_trim_inplace(k);

            char v[512];
            unquote_yaml_val(colon + 1, v, sizeof(v));

            if (strcmp(k, "triggers") == 0)      { section = SEC_TRIGGERS; continue; }
            if (strcmp(k, "steps") == 0)         { section = SEC_STEPS;    continue; }
            section = SEC_ROOT;
            if (strcmp(k, "name") == 0)          rosie_strlcpy(out->name, v, sizeof(out->name));
            else if (strcmp(k, "description") == 0) rosie_strlcpy(out->description, v, sizeof(out->description));
            else if (strcmp(k, "lane") == 0)     out->lane = parse_lane(v);
            else if (strcmp(k, "gate") == 0)     out->default_gate = parse_gate(v);
            else if (strcmp(k, "schedule") == 0) rosie_strlcpy(out->schedule, v, sizeof(out->schedule));
            else if (strcmp(k, "enabled") == 0)  out->enabled = parse_bool_val(v, true);
            continue;
        }

        if (section == SEC_TRIGGERS) {
            if (tr[0] == '-' && (tr[1] == ' ' || tr[1] == '\t')) {
                if (out->n_triggers < ROSIE_WF_MAX_TRIGGERS) {
                    unquote_yaml_val(tr + 2, out->triggers[out->n_triggers], sizeof(out->triggers[0]));
                    if (out->triggers[out->n_triggers][0]) out->n_triggers++;
                }
            }
            continue;
        }

        if (section == SEC_STEPS) {
            if (tr[0] == '-' && (tr[1] == ' ' || tr[1] == '\t' || tr[1] == '\0')) {
                if (out->n_steps >= ROSIE_WF_MAX_STEPS) continue;
                RosieWorkflowStep *st = &out->steps[out->n_steps++];
                init_step_defaults(st);
                snprintf(st->id, sizeof(st->id), "step_%u", out->n_steps);
                sub_block = 0;
                const char *after = tr + 1;
                while (*after == ' ' || *after == '\t') after++;
                const char *colon = strchr(after, ':');
                if (colon) {
                    char k[64], v[512];
                    size_t kl = (size_t)(colon - after);
                    if (kl >= sizeof(k)) kl = sizeof(k) - 1u;
                    memcpy(k, after, kl);
                    k[kl] = '\0';
                    rosie_str_trim_inplace(k);
                    unquote_yaml_val(colon + 1, v, sizeof(v));
                    assign_step_kv(st, 0, k, v);
                }
                continue;
            }

            if (out->n_steps == 0u) continue;
            RosieWorkflowStep *st = &out->steps[out->n_steps - 1u];
            if (sub_block != 0 && indent <= sub_indent) sub_block = 0;

            const char *colon = strchr(tr, ':');
            if (!colon) continue;
            char k[64], v[512];
            size_t kl = (size_t)(colon - tr);
            if (kl >= sizeof(k)) kl = sizeof(k) - 1u;
            memcpy(k, tr, kl);
            k[kl] = '\0';
            rosie_str_trim_inplace(k);
            unquote_yaml_val(colon + 1, v, sizeof(v));

            if (sub_block == 0 && strcmp(k, "anchor") == 0 && v[0] == '\0') {
                sub_block = 1;
                sub_indent = indent;
                st->has_semantic = true;
                continue;
            }
            if (sub_block == 0 && strcmp(k, "visual") == 0 && v[0] == '\0') {
                sub_block = 2;
                sub_indent = indent;
                st->has_visual = true;
                continue;
            }
            assign_step_kv(st, sub_block, k, v);
        }
    }

    if (!out->name[0] && out->slug[0]) rosie_strlcpy(out->name, out->slug, sizeof(out->name));
    if (!out->slug[0] && out->name[0]) rosie_workflow_slugify(out->name, out->slug, sizeof(out->slug));
    return out->name[0] != '\0' && out->n_steps > 0u;
}

static void yaml_append_quoted(RosieStr *s, const char *val) {
    rosie_str_append_char(s, '"');
    if (val) {
        for (const char *p = val; *p; p++) {
            if (*p == '"' || *p == '\\') { rosie_str_append_char(s, '\\'); rosie_str_append_char(s, *p); }
            else if (*p == '\n')         rosie_str_append(s, "\\n");
            else if (*p == '\r')         rosie_str_append(s, "\\r");
            else if (*p == '\t')         rosie_str_append(s, "\\t");
            else                         rosie_str_append_char(s, *p);
        }
    }
    rosie_str_append_char(s, '"');
}

size_t rosie_workflow_format_yaml(const RosieWorkflow *wf, char *out, size_t out_cap) {
    if (!wf || !out || out_cap == 0u) return 0u;
    out[0] = '\0';

    RosieStr s;
    rosie_str_init(&s, 2048u);
    rosie_str_append(&s, "name: ");         yaml_append_quoted(&s, wf->name);        rosie_str_append_char(&s, '\n');
    if (wf->description[0]) {
        rosie_str_append(&s, "description: "); yaml_append_quoted(&s, wf->description); rosie_str_append_char(&s, '\n');
    }
    rosie_str_append_fmt(&s, "lane: %s\n", rosie_workflow_lane_name(wf->lane));
    rosie_str_append_fmt(&s, "gate: %s\n", rosie_workflow_gate_name(wf->default_gate));
    if (wf->schedule[0]) {
        rosie_str_append(&s, "schedule: "); yaml_append_quoted(&s, wf->schedule); rosie_str_append_char(&s, '\n');
    }
    rosie_str_append_fmt(&s, "enabled: %s\n", wf->enabled ? "true" : "false");

    if (wf->n_triggers > 0u) {
        rosie_str_append(&s, "triggers:\n");
        for (uint32_t i = 0u; i < wf->n_triggers; i++) {
            rosie_str_append(&s, "  - ");
            yaml_append_quoted(&s, wf->triggers[i]);
            rosie_str_append_char(&s, '\n');
        }
    }

    rosie_str_append(&s, "steps:\n");
    for (uint32_t i = 0u; i < wf->n_steps; i++) {
        const RosieWorkflowStep *st = &wf->steps[i];
        rosie_str_append(&s, "  - id: ");
        yaml_append_quoted(&s, st->id[0] ? st->id : "step");
        rosie_str_append_fmt(&s, "\n    action: %s\n", rosie_workflow_step_kind_name(st->kind));
        if (st->tab_alias[0]) { rosie_str_append(&s, "    tab: "); yaml_append_quoted(&s, st->tab_alias); rosie_str_append_char(&s, '\n'); }
        if (st->url[0])       { rosie_str_append(&s, "    url: "); yaml_append_quoted(&s, st->url);       rosie_str_append_char(&s, '\n'); }
        if (st->kind == ROSIE_WF_STEP_TAB) {
            rosie_str_append_fmt(&s, "    reuse: %s\n    background: %s\n",
                                 st->reuse_tab ? "true" : "false", st->background ? "true" : "false");
        }
        if (st->app_id[0])    { rosie_str_append(&s, "    app: "); yaml_append_quoted(&s, st->app_id);   rosie_str_append_char(&s, '\n'); }
        if (st->app_cmd[0])   { rosie_str_append(&s, "    cmd: "); yaml_append_quoted(&s, st->app_cmd);  rosie_str_append_char(&s, '\n'); }
        if (st->text[0])      { rosie_str_append(&s, "    text: "); yaml_append_quoted(&s, st->text);    rosie_str_append_char(&s, '\n'); }
        if (st->key[0])       { rosie_str_append(&s, "    key: "); yaml_append_quoted(&s, st->key);      rosie_str_append_char(&s, '\n'); }
        if (st->kind == ROSIE_WF_STEP_TYPE && st->submit) rosie_str_append(&s, "    submit: true\n");
        if (st->kind == ROSIE_WF_STEP_SCROLL && st->scroll_dy != 0)
            rosie_str_append_fmt(&s, "    scroll_dy: %d\n", (int)st->scroll_dy);
        if (st->into_var[0])  { rosie_str_append(&s, "    into: "); yaml_append_quoted(&s, st->into_var); rosie_str_append_char(&s, '\n'); }
        if (st->kind == ROSIE_WF_STEP_WAIT) {
            if (st->until_text[0]) { rosie_str_append(&s, "    until: "); yaml_append_quoted(&s, st->until_text); rosie_str_append_char(&s, '\n'); }
            else                   rosie_str_append(&s, "    until: dom_calm\n");
            rosie_str_append_fmt(&s, "    quiet_ms: %d\n    timeout_ms: %d\n    on_timeout: %s\n",
                                 (int)st->quiet_ms, (int)st->timeout_ms, branch_policy_name(st->on_timeout));
        }
        if (st->prompt[0])      { rosie_str_append(&s, "    prompt: ");      yaml_append_quoted(&s, st->prompt);      rosie_str_append_char(&s, '\n'); }
        if (st->if_contains[0]) { rosie_str_append(&s, "    if_contains: "); yaml_append_quoted(&s, st->if_contains); rosie_str_append_char(&s, '\n'); }
        if (st->if_equals[0])   { rosie_str_append(&s, "    if_equals: ");   yaml_append_quoted(&s, st->if_equals);   rosie_str_append_char(&s, '\n'); }
        if (st->kind == ROSIE_WF_STEP_THINK && (st->if_contains[0] || st->if_equals[0])) {
            rosie_str_append_fmt(&s, "    on_false: %s\n", branch_policy_name(st->on_false));
        }
        if (st->kind == ROSIE_WF_STEP_GATE) {
            rosie_str_append_fmt(&s, "    gate_mode: %s\n", rosie_workflow_gate_name(st->gate_mode));
        }

        if (st->has_semantic && rosie_wf_semantic_anchor_valid(&st->semantic)) {
            const RosieSemanticAnchor *a = &st->semantic;
            rosie_str_append(&s, "    anchor:\n");
            if (a->role[0])            { rosie_str_append(&s, "      role: ");            yaml_append_quoted(&s, a->role);            rosie_str_append_char(&s, '\n'); }
            if (a->aria_label[0])      { rosie_str_append(&s, "      aria_label: ");      yaml_append_quoted(&s, a->aria_label);      rosie_str_append_char(&s, '\n'); }
            if (a->test_id[0])         { rosie_str_append(&s, "      test_id: ");         yaml_append_quoted(&s, a->test_id);         rosie_str_append_char(&s, '\n'); }
            if (a->text_hint[0])       { rosie_str_append(&s, "      text_hint: ");       yaml_append_quoted(&s, a->text_hint);       rosie_str_append_char(&s, '\n'); }
            if (a->landmark[0])        { rosie_str_append(&s, "      landmark: ");        yaml_append_quoted(&s, a->landmark);        rosie_str_append_char(&s, '\n'); }
            if (a->near_text[0])       { rosie_str_append(&s, "      near_text: ");       yaml_append_quoted(&s, a->near_text);       rosie_str_append_char(&s, '\n'); }
            if (a->contenteditable)    rosie_str_append(&s, "      contenteditable: true\n");
            if (a->nth != 0)           rosie_str_append_fmt(&s, "      nth: %d\n", (int)a->nth);
            if (a->fallback_intent[0]) { rosie_str_append(&s, "      fallback_intent: "); yaml_append_quoted(&s, a->fallback_intent); rosie_str_append_char(&s, '\n'); }
        }

        if (st->has_visual && rosie_wf_visual_anchor_valid(&st->visual)) {
            const RosieVisualAnchor *v = &st->visual;
            char hex[17];
            rosie_wf_hex64_format(v->dhash64, hex);
            rosie_str_append(&s, "    visual:\n");
            if (v->app_id[0])     { rosie_str_append(&s, "      app_id: ");     yaml_append_quoted(&s, v->app_id);     rosie_str_append_char(&s, '\n'); }
            if (v->title_hint[0]) { rosie_str_append(&s, "      title_hint: "); yaml_append_quoted(&s, v->title_hint); rosie_str_append_char(&s, '\n'); }
            rosie_str_append_fmt(&s, "      norm_x: %.6f\n      norm_y: %.6f\n      norm_w: %.6f\n      norm_h: %.6f\n",
                                 (double)v->norm_x, (double)v->norm_y, (double)v->norm_w, (double)v->norm_h);
            rosie_str_append_fmt(&s, "      dhash64: \"%s\"\n      luma_mean: %u\n      luma_contrast: %u\n",
                                 hex, (unsigned)v->luma_mean, (unsigned)v->luma_contrast);
            if (v->ocr_label[0])  { rosie_str_append(&s, "      ocr_label: ");  yaml_append_quoted(&s, v->ocr_label);  rosie_str_append_char(&s, '\n'); }
            if (v->intent[0])     { rosie_str_append(&s, "      intent: ");     yaml_append_quoted(&s, v->intent);     rosie_str_append_char(&s, '\n'); }
        }
    }

    size_t len = s.len;
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    rosie_str_clear(&s);
    return (len < out_cap) ? len : (out_cap - 1u);
}

bool rosie_workflow_save_file(const RosieWorkflow *wf) {
    if (!wf || !wf->path[0]) return false;
    char *buf = (char *)malloc(32768u);
    if (!buf) return false;
    size_t n = rosie_workflow_format_yaml(wf, buf, 32768u);
    bool ok = (n > 0u) && rosie_fs_write_atomic(wf->path, buf, n);
    free(buf);
    return ok;
}

bool rosie_workflow_set_enabled(const char *path, bool enabled) {
    if (!path || !*path) return false;
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;
    RosieWorkflow wf;
    bool ok = rosie_workflow_parse_yaml(raw, NULL, path, &wf);
    free(raw);
    if (!ok) return false;
    wf.enabled = enabled;
    return rosie_workflow_save_file(&wf);
}

bool rosie_workflow_delete(const char *path) {
    if (!path || !*path) return false;
    return rosie_fs_unlink(path);
}

static int cmp_wf_slug(const void *a, const void *b) {
    const RosieWorkflow *wa = (const RosieWorkflow *)a;
    const RosieWorkflow *wb = (const RosieWorkflow *)b;
    return strcmp(wa->slug, wb->slug);
}

static bool has_yaml_ext(const char *name) {
    if (!name) return false;
    size_t n = strlen(name);
    return (n > 5u && rosie_str_ieq(name + n - 5u, ".yaml")) ||
           (n > 4u && rosie_str_ieq(name + n - 4u, ".yml"));
}

uint32_t rosie_workflow_load_dir(RosieWorkflowStore *store, const char *dir) {
    if (!store) return 0u;
    memset(store, 0, sizeof(*store));
    if (!dir || !*dir) return 0u;

#ifdef _WIN32
    char pattern[540];
    snprintf(pattern, sizeof(pattern), "%s\\*.y*ml", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0u;
    do {
        if (store->count >= ROSIE_WF_STORE_MAX) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (!has_yaml_ext(fd.cFileName)) continue;
        char *fpath = rosie_fs_join(dir, fd.cFileName);
        if (!fpath) continue;
        size_t flen = 0u;
        char *raw = rosie_fs_read_file(fpath, &flen);
        if (raw) {
            char slug[64];
            rosie_strlcpy(slug, fd.cFileName, sizeof(slug));
            char *dot = strrchr(slug, '.');
            if (dot) *dot = '\0';
            if (rosie_workflow_parse_yaml(raw, slug, fpath, &store->items[store->count])) {
                store->count++;
            }
            free(raw);
        }
        free(fpath);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0u;
    struct dirent *ent = NULL;
    while ((ent = readdir(d)) != NULL && store->count < ROSIE_WF_STORE_MAX) {
        if (ent->d_name[0] == '.' || !has_yaml_ext(ent->d_name)) continue;
        char *fpath = rosie_fs_join(dir, ent->d_name);
        if (!fpath) continue;
        size_t flen = 0u;
        char *raw = rosie_fs_read_file(fpath, &flen);
        if (raw) {
            char slug[64];
            rosie_strlcpy(slug, ent->d_name, sizeof(slug));
            char *dot = strrchr(slug, '.');
            if (dot) *dot = '\0';
            if (rosie_workflow_parse_yaml(raw, slug, fpath, &store->items[store->count])) {
                store->count++;
            }
            free(raw);
        }
        free(fpath);
    }
    closedir(d);
#endif
    if (store->count > 1u) {
        qsort(store->items, store->count, sizeof(RosieWorkflow), cmp_wf_slug);
    }
    return store->count;
}

const RosieWorkflow *rosie_workflow_find(const RosieWorkflowStore *store, const char *query) {
    if (!store || !query || !*query) return NULL;
    for (uint32_t i = 0u; i < store->count; i++) {
        if (rosie_str_ieq(store->items[i].slug, query) ||
            rosie_str_ieq(store->items[i].name, query)) {
            return &store->items[i];
        }
    }
    char *qlow = rosie_utf8_tolower(query);
    if (!qlow) return NULL;
    const RosieWorkflow *hit = NULL;
    for (uint32_t i = 0u; i < store->count && !hit; i++) {
        char *nlow = rosie_utf8_tolower(store->items[i].name);
        char *slow = rosie_utf8_tolower(store->items[i].slug);
        if ((nlow && strstr(nlow, qlow)) || (slow && strstr(slow, qlow))) {
            hit = &store->items[i];
        }
        free(nlow);
        free(slow);
    }
    free(qlow);
    return hit;
}

const RosieWorkflow *rosie_workflow_match_trigger(const RosieWorkflowStore *store, const char *spoken) {
    if (!store || !spoken || !*spoken) return NULL;
    char *low = rosie_utf8_tolower(spoken);
    if (!low) return NULL;
    const RosieWorkflow *hit = NULL;
    for (uint32_t i = 0u; i < store->count && !hit; i++) {
        if (!store->items[i].enabled) continue;
        for (uint32_t t = 0u; t < store->items[i].n_triggers; t++) {
            char *tlow = rosie_utf8_tolower(store->items[i].triggers[t]);
            if (tlow && tlow[0] && strstr(low, tlow) != NULL) {
                hit = &store->items[i];
                free(tlow);
                break;
            }
            free(tlow);
        }
    }
    free(low);
    return hit;
}

/* ---------- Deterministic Hybrid Execution Engine + 3-Tier Self-Healing ---------- */

typedef struct {
    char    alias[32];
    int32_t tab_id;
} TabBinding;

static int32_t lookup_tab(const TabBinding *tabs, uint32_t n_tabs, const char *alias) {
    if (!alias || !*alias) return 0;
    for (uint32_t i = 0u; i < n_tabs; i++) {
        if (strcmp(tabs[i].alias, alias) == 0) return tabs[i].tab_id;
    }
    return 0;
}

static void bind_tab(TabBinding *tabs, uint32_t *n_tabs, const char *alias, int32_t tab_id) {
    if (!alias || !*alias || tab_id <= 0) return;
    for (uint32_t i = 0u; i < *n_tabs; i++) {
        if (strcmp(tabs[i].alias, alias) == 0) {
            tabs[i].tab_id = tab_id;
            return;
        }
    }
    if (*n_tabs < ROSIE_WF_MAX_TABS) {
        rosie_strlcpy(tabs[*n_tabs].alias, alias, sizeof(tabs[*n_tabs].alias));
        tabs[*n_tabs].tab_id = tab_id;
        (*n_tabs)++;
    }
}

static void push_step_log(RosieWorkflowRunReport *rep, uint32_t idx, const char *id,
                          const char *tier, bool ok, bool healed, uint32_t ms, const char *note) {
    if (!rep || rep->log_count >= ROSIE_WF_MAX_STEPS) return;
    RosieWorkflowStepLog *l = &rep->log[rep->log_count++];
    memset(l, 0, sizeof(*l));
    l->step_index = idx;
    rosie_strlcpy(l->step_id, id ? id : "", sizeof(l->step_id));
    rosie_strlcpy(l->tier, tier ? tier : "Exec", sizeof(l->tier));
    l->ok = ok;
    l->healed = healed;
    l->elapsed_ms = ms;
    rosie_strlcpy(l->note, note ? note : "", sizeof(l->note));
}

/* 3-Tier Native Target Resolution:
 *   Tier 1: Visual Crop dHash + coarse-to-fine local search (<2 ms, 0 VRAM!)
 *   Tier 2: Live OCR match for `visual.ocr_label` (0 VRAM!)
 *   Tier 3: Vision Specialist self-heal (`visual.intent`) + auto-update normalized crop & dHash! */
static bool resolve_native_visual_target(RosieVisualAnchor *va,
                                         const RosieWorkflowHost *host, void *hctx,
                                         int32_t *cx_out, int32_t *cy_out,
                                         const char **tier_out, bool *healed_out) {
    *healed_out = false;
    *tier_out = "None";
    if (!va || !host || !cx_out || !cy_out) return false;

    uint8_t *rgb = NULL;
    int32_t W = 0, H = 0;
    bool got_rgb = host->capture_rgb && host->capture_rgb(hctx, &rgb, &W, &H) && rgb && W > 0 && H > 0;

    /* Tier 1: Perceptual dHash + local template search (<2 ms, 0 VRAM) */
    if (got_rgb && va->norm_w > 0.001f && va->norm_h > 0.001f) {
        uint32_t ham = 64u;
        if (rosie_wf_visual_locate(va, rgb, W, H, 48, 11u, cx_out, cy_out, &ham)) {
            *tier_out = "Patch-dHash";
            free(rgb);
            return true;
        }
    }

    /* Tier 2: OCR label fallback inside live frame (0 VRAM) */
    if (got_rgb && va->ocr_label[0] && host->ocr_find_label &&
        host->ocr_find_label(hctx, rgb, W, H, va->ocr_label, cx_out, cy_out)) {
        *tier_out = "OCR";
        free(rgb);
        return true;
    }

    /* Tier 3: Vision Specialist Self-Healing + Auto-Patch Visual Anchor! */
    if (va->intent[0] && host->vision_ground &&
        host->vision_ground(hctx, va->intent, cx_out, cy_out)) {
        *tier_out = "Self-Healed";
        *healed_out = true;
        if (got_rgb) {
            int32_t rw = (va->norm_w > 0.001f) ? (int32_t)(va->norm_w * (float)W + 0.5f) : 48;
            int32_t rh = (va->norm_h > 0.001f) ? (int32_t)(va->norm_h * (float)H + 0.5f) : 32;
            if (rw < 8) rw = 8;
            if (rh < 8) rh = 8;
            RosieCuRect nr = { *cx_out - rw / 2, *cy_out - rh / 2, rw, rh };
            RosieVisualAnchor updated;
            if (rosie_wf_visual_build_anchor(rgb, W, H, nr, va->app_id, va->title_hint,
                                             va->ocr_label, va->intent, &updated)) {
                *va = updated;
            }
        }
        free(rgb);
        return true;
    }

    free(rgb);
    return false;
}

static bool step_targets_browser(const RosieWorkflow *wf, const RosieWorkflowStep *st) {
    if (st->tab_alias[0] != '\0' || st->has_semantic) return true;
    if (st->has_visual || st->app_id[0] != '\0') return false;
    return wf->lane == ROSIE_WF_LANE_BROWSER_BG;
}

static void workflow_sleep(const RosieWorkflowHost *host, void *hctx, uint32_t ms) {
    if (host && host->sleep_ms) host->sleep_ms(hctx, ms);
    else rosie_sleep_ms((int)ms);
}

static const char *step_target_description(const RosieWorkflowStep *st) {
    if (!st) return "";
    if (st->has_semantic) {
        if (st->semantic.fallback_intent[0]) return st->semantic.fallback_intent;
        if (st->semantic.aria_label[0])      return st->semantic.aria_label;
        if (st->semantic.text_hint[0])       return st->semantic.text_hint;
        if (st->semantic.role[0])            return st->semantic.role;
    }
    if (st->has_visual) {
        if (st->visual.intent[0])    return st->visual.intent;
        if (st->visual.ocr_label[0]) return st->visual.ocr_label;
        if (st->visual.app_id[0])    return st->visual.app_id;
    }
    if (st->until_text[0]) return st->until_text;
    if (st->url[0])        return st->url;
    if (st->app_id[0])     return st->app_id;
    return st->id;
}

/* Execute ONE deterministic UI step (`click`, `type`, `extract`, or `wait`) — shared cleanly
 * between the initial happy-path attempt and post-obstacle-recovery retries (DRY!). */
static bool execute_ui_step(RosieWorkflowStep *st, bool is_browser, int32_t tab_id,
                            const RosieWorkflowHost *host, void *host_ctx,
                            RosieWorkflowVars *vars,
                            const char **tier_out, bool *healed_out,
                            char *note_out, size_t note_cap,
                            bool *stop_quietly_out) {
    *healed_out = false;
    if (stop_quietly_out) *stop_quietly_out = false;
    note_out[0] = '\0';

    switch (st->kind) {
        case ROSIE_WF_STEP_CLICK: {
            if (is_browser) {
                *tier_out = "Bridge-Anchor";
                if (host->browser_click && host->browser_click(host_ctx, tab_id, &st->semantic, 2500)) {
                    return true;
                }
                if (st->semantic.fallback_intent[0] && host->heal_browser_anchor) {
                    RosieSemanticAnchor new_a;
                    if (host->heal_browser_anchor(host_ctx, tab_id, st->semantic.fallback_intent, &new_a) &&
                        host->browser_click && host->browser_click(host_ctx, tab_id, &new_a, 2500)) {
                        if (!new_a.fallback_intent[0]) {
                            rosie_strlcpy(new_a.fallback_intent, st->semantic.fallback_intent,
                                          sizeof(new_a.fallback_intent));
                        }
                        st->semantic = new_a;
                        *tier_out = "Self-Healed";
                        *healed_out = true;
                        rosie_strlcpy(note_out, "healed browser anchor", note_cap);
                        return true;
                    }
                }
                return false;
            }
            int32_t cx = -1, cy = -1;
            if (resolve_native_visual_target(&st->visual, host, host_ctx, &cx, &cy, tier_out, healed_out) &&
                host->native_click && host->native_click(host_ctx, cx, cy)) {
                snprintf(note_out, note_cap, "clicked (%d,%d)", (int)cx, (int)cy);
                return true;
            }
            return false;
        }

        case ROSIE_WF_STEP_TYPE: {
            char payload[ROSIE_WF_VAR_VAL_CAP];
            rosie_wf_expand_vars(vars, st->text, payload, sizeof(payload));
            if (is_browser) {
                *tier_out = "Bridge-Anchor";
                if (host->browser_type &&
                    host->browser_type(host_ctx, tab_id, &st->semantic, payload, st->submit, 3000)) {
                    return true;
                }
                if (st->semantic.fallback_intent[0] && host->heal_browser_anchor) {
                    RosieSemanticAnchor new_a;
                    if (host->heal_browser_anchor(host_ctx, tab_id, st->semantic.fallback_intent, &new_a) &&
                        host->browser_type &&
                        host->browser_type(host_ctx, tab_id, &new_a, payload, st->submit, 3000)) {
                        if (!new_a.fallback_intent[0]) {
                            rosie_strlcpy(new_a.fallback_intent, st->semantic.fallback_intent,
                                          sizeof(new_a.fallback_intent));
                        }
                        st->semantic = new_a;
                        *tier_out = "Self-Healed";
                        *healed_out = true;
                        return true;
                    }
                }
                return false;
            }
            int32_t cx = -1, cy = -1;
            bool focused = !st->has_visual ||
                           (resolve_native_visual_target(&st->visual, host, host_ctx,
                                                         &cx, &cy, tier_out, healed_out) &&
                            host->native_click && host->native_click(host_ctx, cx, cy));
            return focused && host->native_type && host->native_type(host_ctx, payload, st->submit);
        }

        case ROSIE_WF_STEP_EXTRACT: {
            char extracted[ROSIE_WF_VAR_VAL_CAP] = "";
            bool ok = false;
            if (is_browser) {
                *tier_out = "Bridge-Extract";
                const RosieSemanticAnchor *aopt = st->has_semantic ? &st->semantic : NULL;
                ok = host->browser_extract &&
                     host->browser_extract(host_ctx, tab_id, aopt, extracted, sizeof(extracted), 3000);
                if (!ok && st->has_semantic && st->semantic.fallback_intent[0] && host->heal_browser_anchor) {
                    RosieSemanticAnchor new_a;
                    if (host->heal_browser_anchor(host_ctx, tab_id, st->semantic.fallback_intent, &new_a) &&
                        host->browser_extract &&
                        host->browser_extract(host_ctx, tab_id, &new_a, extracted, sizeof(extracted), 3000)) {
                        if (!new_a.fallback_intent[0]) {
                            rosie_strlcpy(new_a.fallback_intent, st->semantic.fallback_intent,
                                          sizeof(new_a.fallback_intent));
                        }
                        st->semantic = new_a;
                        *tier_out = "Self-Healed";
                        *healed_out = true;
                        ok = true;
                    }
                }
            } else {
                *tier_out = "Native-OCR";
                uint8_t *rgb = NULL;
                int32_t W = 0, H = 0;
                if (host->capture_rgb && host->ocr_read_rect &&
                    host->capture_rgb(host_ctx, &rgb, &W, &H) && rgb && W > 0 && H > 0) {
                    RosieCuRect r = { 0, 0, W, H };
                    if (st->has_visual && st->visual.norm_w > 0.001f && st->visual.norm_h > 0.001f) {
                        r.x = (int32_t)(st->visual.norm_x * (float)W + 0.5f);
                        r.y = (int32_t)(st->visual.norm_y * (float)H + 0.5f);
                        r.w = (int32_t)(st->visual.norm_w * (float)W + 0.5f);
                        r.h = (int32_t)(st->visual.norm_h * (float)H + 0.5f);
                    }
                    ok = host->ocr_read_rect(host_ctx, rgb, W, H, r, extracted, sizeof(extracted));
                    free(rgb);
                }
            }
            if (ok && st->into_var[0]) {
                rosie_wf_vars_set(vars, st->into_var, extracted);
                snprintf(note_out, note_cap, "%s = %zu chars", st->into_var, strlen(extracted));
            }
            return ok;
        }

        case ROSIE_WF_STEP_WAIT: {
            char needle[128];
            rosie_wf_expand_vars(vars, st->until_text, needle, sizeof(needle));
            int q_ms = st->quiet_ms > 0 ? st->quiet_ms : 1500;
            int t_ms = st->timeout_ms > 0 ? st->timeout_ms : 15000;
            bool ok = false;
            if (is_browser && host->browser_wait_calm) {
                *tier_out = "Bridge-Wait";
                ok = host->browser_wait_calm(host_ctx, tab_id, needle[0] ? needle : NULL, q_ms, t_ms);
            } else {
                *tier_out = "Wait";
                uint32_t wait_ms = (uint32_t)(q_ms < t_ms ? q_ms : t_ms);
                workflow_sleep(host, host_ctx, wait_ms);
                ok = true;
            }
            if (!ok) {
                if (st->on_timeout == ROSIE_WF_ON_FAIL_STOP_QUIETLY) {
                    if (stop_quietly_out) *stop_quietly_out = true;
                    return false;
                }
                if (st->on_timeout == ROSIE_WF_ON_FAIL_CONTINUE) {
                    rosie_strlcpy(note_out, "wait timed out (continuing)", note_cap);
                    return true;
                }
            }
            return ok;
        }

        default:
            return false;
    }
}

/* Execute ONE safety-verified obstacle clearance action (modal dismiss or safe nav hop). */
static bool execute_recovery_action(const RosieWfRecoveryPlan *plan, bool is_browser, int32_t tab_id,
                                    const RosieWorkflowHost *host, void *host_ctx) {
    if (!plan || !host) return false;
    switch (plan->action) {
        case ROSIE_WF_RACT_KEY:
            if (is_browser && host->browser_key) {
                return host->browser_key(host_ctx, tab_id, NULL, plan->key, 2000);
            }
            return host->native_key && host->native_key(host_ctx, plan->key);

        case ROSIE_WF_RACT_CLICK_ANCHOR:
            if (is_browser && host->browser_click) {
                return host->browser_click(host_ctx, tab_id, &plan->anchor, 2500);
            }
            return false;

        case ROSIE_WF_RACT_CLICK_TARGET: {
            if (is_browser && host->browser_click && plan->target[0]) {
                RosieSemanticAnchor tmp;
                memset(&tmp, 0, sizeof(tmp));
                rosie_strlcpy(tmp.text_hint, plan->target, sizeof(tmp.text_hint));
                rosie_strlcpy(tmp.aria_label, plan->target, sizeof(tmp.aria_label));
                return host->browser_click(host_ctx, tab_id, &tmp, 2500);
            }
            /* Native click: try 0-VRAM OCR label first, then Vision Specialist grounding! */
            int32_t cx = -1, cy = -1;
            bool found = false;
            if (host->capture_rgb && host->ocr_find_label && plan->target[0]) {
                uint8_t *rgb = NULL;
                int32_t W = 0, H = 0;
                if (host->capture_rgb(host_ctx, &rgb, &W, &H) && rgb && W > 0 && H > 0) {
                    found = host->ocr_find_label(host_ctx, rgb, W, H, plan->target, &cx, &cy);
                    free(rgb);
                }
            }
            if (!found && host->vision_ground && plan->target[0]) {
                found = host->vision_ground(host_ctx, plan->target, &cx, &cy);
            }
            return found && host->native_click && host->native_click(host_ctx, cx, cy);
        }

        case ROSIE_WF_RACT_NAVIGATE:
            return is_browser && host->browser_navigate &&
                   host->browser_navigate(host_ctx, tab_id, plan->target, 8000);

        case ROSIE_WF_RACT_NONE:
        default:
            return false;
    }
}

/* Bounded Stuck-Step Vision/Brain Escalator ("Bro, we're stuck — what's going on here?"):
 * Returns:
 *   1 -> obstacle cleared AND retrying the original deterministic step SUCCEEDED!
 *   2 -> NEEDS_USER (login/2FA/CAPTCHA/payment/safety block) — workflow must pause for human!
 *   0 -> still failed (unrecoverable or recovery budget exhausted; `diag_out` holds plain diagnosis) */
static int attempt_stuck_step_recovery(const RosieWorkflow *wf, RosieWorkflowStep *st,
                                       bool is_browser, int32_t tab_id,
                                       const RosieWorkflowHost *host, void *host_ctx,
                                       RosieWorkflowVars *vars,
                                       uint32_t max_step_rec, uint32_t *total_rec_io,
                                       uint32_t max_total_rec,
                                       const char **tier_io, bool *healed_io,
                                       char *diag_out, size_t diag_cap) {
    if (!wf || !st || !host || !host->diagnose_stuck_step) return 0;
    if (diag_out && diag_cap > 0u) diag_out[0] = '\0';

    const char *app_or_url = is_browser ? (st->tab_alias[0] ? st->tab_alias : "browser tab")
                                        : (st->visual.app_id[0] ? st->visual.app_id : "desktop app");

    for (uint32_t att = 1u; att <= max_step_rec && *total_rec_io < max_total_rec; att++) {
        char uprompt[2048];
        rosie_wf_recover_build_prompt(wf->name, st->id, rosie_workflow_step_kind_name(st->kind),
                                      step_target_description(st), app_or_url, NULL,
                                      att, max_step_rec, uprompt, sizeof(uprompt));
        char raw[1024] = "";
        if (!host->diagnose_stuck_step(host_ctx, is_browser, tab_id,
                                       rosie_wf_recover_system_prompt(), uprompt, raw, sizeof(raw))) {
            break;
        }
        RosieWfRecoveryPlan plan;
        if (!rosie_wf_recover_parse_plan(raw, &plan)) {
            break;
        }

        if (plan.kind == ROSIE_WF_OBS_NEEDS_USER) {
            if (diag_out && diag_cap > 0u) {
                rosie_strlcpy(diag_out, plan.diagnosis[0] ? plan.diagnosis : "Human intervention required",
                              diag_cap);
            }
            return 2;
        }
        if (plan.kind == ROSIE_WF_OBS_UNRECOVERABLE) {
            if (diag_out && diag_cap > 0u) {
                rosie_strlcpy(diag_out, plan.diagnosis[0] ? plan.diagnosis : "Unrecoverable obstacle",
                              diag_cap);
            }
            return 0;
        }

        /* Hard Deterministic Safety Gate: NEVER let LLM bypass auth/CAPTCHA/payments/destructive UI! */
        char safety_reason[160] = "";
        if (!rosie_wf_recover_is_safe_autonomous(&plan, safety_reason, sizeof(safety_reason))) {
            if (diag_out && diag_cap > 0u) {
                snprintf(diag_out, diag_cap, "%.96s (%.56s)",
                         plan.diagnosis[0] ? plan.diagnosis : "Needs human review", safety_reason);
            }
            return 2; /* Promote safely to NEEDS_USER without clicking! */
        }

        (*total_rec_io)++;
        if (!execute_recovery_action(&plan, is_browser, tab_id, host, host_ctx)) {
            if (diag_out && diag_cap > 0u) {
                rosie_strlcpy(diag_out, plan.diagnosis[0] ? plan.diagnosis : "Recovery action failed", diag_cap);
            }
            continue;
        }

        /* Brief settle for modal close / page redraw, then retry original deterministic step! */
        workflow_sleep(host, host_ctx, 250u);
        bool stop_q = false;
        char retry_note[160] = "";
        if (execute_ui_step(st, is_browser, tab_id, host, host_ctx, vars,
                            tier_io, healed_io, retry_note, sizeof(retry_note), &stop_q)) {
            *tier_io = "Obstacle-Cleared";
            if (diag_out && diag_cap > 0u) {
                snprintf(diag_out, diag_cap, "cleared: %.120s",
                         plan.diagnosis[0] ? plan.diagnosis : rosie_wf_obstacle_kind_name(plan.kind));
            }
            return 1;
        }
    }
    return 0;
}

RosieWorkflowStatus rosie_workflow_run(RosieWorkflow              *wf,
                                       const RosieWorkflowHost    *host,
                                       void                       *host_ctx,
                                       const RosieWorkflowRunOpts *opts_opt,
                                       RosieWorkflowVars          *vars_io,
                                       RosieWorkflowRunReport     *report_out) {
    RosieWorkflowRunReport local_rep;
    RosieWorkflowRunReport *rep = report_out ? report_out : &local_rep;
    memset(rep, 0, sizeof(*rep));

    if (!wf || !host || wf->n_steps == 0u) {
        rep->status = ROSIE_WF_STATUS_FAILED;
        rosie_strlcpy(rep->summary, "Invalid workflow or host.", sizeof(rep->summary));
        return rep->status;
    }

    RosieWorkflowRunOpts opts = {
        .triggered_by_schedule     = false,
        .dry_run                   = false,
        .persist_healed            = true,
        .disable_obstacle_recovery = false,
        .max_step_recoveries       = 2u,
        .max_total_recoveries      = 4u,
    };
    if (opts_opt) {
        opts = *opts_opt;
        if (opts.max_step_recoveries == 0u)  opts.max_step_recoveries  = 2u;
        if (opts.max_total_recoveries == 0u) opts.max_total_recoveries = 4u;
    }
    if (wf->default_gate == ROSIE_WF_GATE_DRY_RUN) opts.dry_run = true;

    /* Game-Guard / Presence Deferral:
     * Scheduled foreground native workflows NEVER hijack the user's PC while gaming or typing!
     * Pure `browser_background` workflows run silently in background tabs regardless of activity. */
    if (opts.triggered_by_schedule && wf->lane != ROSIE_WF_LANE_BROWSER_BG &&
        host->is_user_busy && host->is_user_busy(host_ctx)) {
        rep->status = ROSIE_WF_STATUS_DEFERRED;
        snprintf(rep->summary, sizeof(rep->summary),
                 "Deferred \"%s\" because user is currently active/fullscreen.", wf->name);
        return rep->status;
    }

    RosieWorkflowVars local_vars;
    RosieWorkflowVars *vars = vars_io ? vars_io : &local_vars;
    if (!vars_io) rosie_wf_vars_init(vars);

    TabBinding tabs[ROSIE_WF_MAX_TABS];
    uint32_t n_tabs = 0u;
    uint32_t total_recoveries = 0u;
    int64_t t_start = rosie_time_monotonic_us();
    bool skip_next = false;

    for (uint32_t i = 0u; i < wf->n_steps; i++) {
        RosieWorkflowStep *st = &wf->steps[i];
        int64_t s_t0 = rosie_time_monotonic_us();

        if (skip_next) {
            skip_next = false;
            push_step_log(rep, i, st->id, "Branch", true, false, 0u, "skipped by previous branch");
            continue;
        }

        if (host->on_step_progress) {
            host->on_step_progress(host_ctx, i + 1u, wf->n_steps, st->id,
                                   rosie_workflow_step_kind_name(st->kind));
        }

        bool ok = false;
        bool healed = false;
        const char *tier = "Exec";
        char note[160] = "";
        int32_t tab_id = lookup_tab(tabs, n_tabs, st->tab_alias);
        bool is_browser = step_targets_browser(wf, st);

        switch (st->kind) {
            case ROSIE_WF_STEP_TAB: {
                char url[320];
                rosie_wf_expand_vars(vars, st->url, url, sizeof(url));
                tier = "Bridge-BG";
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                    snprintf(note, sizeof(note), "would open/reuse bg tab %s -> %.80s", st->tab_alias, url);
                } else if (host->bg_tab && host->bg_tab(host_ctx, url, st->reuse_tab, &tab_id,
                                                        st->timeout_ms > 0 ? st->timeout_ms : 8000)) {
                    bind_tab(tabs, &n_tabs, st->tab_alias, tab_id);
                    ok = true;
                    snprintf(note, sizeof(note), "tab %s -> id=%d", st->tab_alias, (int)tab_id);
                } else {
                    snprintf(note, sizeof(note), "failed to open background tab %.80s", url);
                }
                break;
            }

            case ROSIE_WF_STEP_APP: {
                tier = "Native-App";
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                    snprintf(note, sizeof(note), "would focus/open app %s", st->app_id);
                } else if (host->focus_or_open_app &&
                           host->focus_or_open_app(host_ctx, st->app_id, st->app_cmd[0] ? st->app_cmd : NULL)) {
                    ok = true;
                    snprintf(note, sizeof(note), "focused %s", st->app_id);
                } else {
                    snprintf(note, sizeof(note), "could not focus/open %s", st->app_id);
                }
                break;
            }

            case ROSIE_WF_STEP_CLICK:
            case ROSIE_WF_STEP_TYPE:
            case ROSIE_WF_STEP_WAIT:
            case ROSIE_WF_STEP_EXTRACT: {
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                    if (st->kind == ROSIE_WF_STEP_EXTRACT && st->into_var[0]) {
                        rosie_wf_vars_set(vars, st->into_var, "(dry-run-sample)");
                    }
                    snprintf(note, sizeof(note), "would %s %.80s",
                             rosie_workflow_step_kind_name(st->kind), step_target_description(st));
                    break;
                }
                bool stop_quietly = false;
                ok = execute_ui_step(st, is_browser, tab_id, host, host_ctx, vars,
                                     &tier, &healed, note, sizeof(note), &stop_quietly);
                if (!ok && stop_quietly) {
                    uint32_t sms = (uint32_t)((rosie_time_monotonic_us() - s_t0) / 1000);
                    push_step_log(rep, i, st->id, tier, true, false, sms, "stopped quietly on wait timeout");
                    rep->steps_executed++;
                    rep->status = ROSIE_WF_STATUS_STOPPED_QUIETLY;
                    rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
                    snprintf(rep->summary, sizeof(rep->summary),
                             "Workflow \"%.64s\" stopped quietly at step %.32s (nothing new).", wf->name, st->id);
                    return rep->status;
                }
                /* Stuck-Step Obstacle Recovery Escalator (0 LLM calls on happy path!):
                 * When a deterministic step genuinely fails, ask Vision/Brain what modal, popup,
                 * splash screen, or login wall is blocking it — dismiss safely or pause for user! */
                if (!ok && !opts.disable_obstacle_recovery && host->diagnose_stuck_step) {
                    char diag[160] = "";
                    int rstat = attempt_stuck_step_recovery(wf, st, is_browser, tab_id, host, host_ctx,
                                                            vars, opts.max_step_recoveries,
                                                            &total_recoveries, opts.max_total_recoveries,
                                                            &tier, &healed, diag, sizeof(diag));
                    if (rstat == 1) {
                        ok = true;
                        rep->steps_recovered++;
                        rosie_strlcpy(note, diag[0] ? diag : "obstacle cleared", sizeof(note));
                    } else if (rstat == 2) {
                        uint32_t sms = (uint32_t)((rosie_time_monotonic_us() - s_t0) / 1000);
                        push_step_log(rep, i, st->id, "Needs-User", false, false, sms, diag);
                        rep->steps_executed++;
                        rep->status = ROSIE_WF_STATUS_NEEDS_USER;
                        rep->failed_step_idx = i;
                        rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
                        snprintf(rep->summary, sizeof(rep->summary),
                                 "Workflow \"%.64s\" needs your attention at %.32s: %.120s",
                                 wf->name, st->id, diag[0] ? diag : "login or verification required");
                        return rep->status;
                    } else if (diag[0]) {
                        tier = "Diagnosed";
                        rosie_strlcpy(note, diag, sizeof(note));
                    }
                }
                break;
            }

            case ROSIE_WF_STEP_KEY: {
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                    snprintf(note, sizeof(note), "would press %s", st->key);
                } else if (is_browser) {
                    tier = "Bridge-Key";
                    const RosieSemanticAnchor *aopt = st->has_semantic ? &st->semantic : NULL;
                    ok = host->browser_key && host->browser_key(host_ctx, tab_id, aopt, st->key, 2000);
                } else {
                    tier = "Native-Key";
                    ok = host->native_key && host->native_key(host_ctx, st->key);
                }
                break;
            }

            case ROSIE_WF_STEP_SCROLL: {
                int32_t dy = st->scroll_dy != 0 ? st->scroll_dy : 4;
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                } else if (is_browser) {
                    tier = "Bridge-Scroll";
                    ok = host->browser_scroll && host->browser_scroll(host_ctx, tab_id, dy, 1500);
                } else {
                    tier = "Native-Scroll";
                    ok = host->native_scroll && host->native_scroll(host_ctx, dy);
                }
                break;
            }

            case ROSIE_WF_STEP_THINK: {
                tier = "Think";
                char expanded_prompt[1024];
                rosie_wf_expand_vars(vars, st->prompt, expanded_prompt, sizeof(expanded_prompt));
                char thought_out[ROSIE_WF_VAR_VAL_CAP] = "";
                if (opts.dry_run) {
                    tier = "DryRun";
                    ok = true;
                    rosie_strlcpy(thought_out, st->if_equals[0] ? st->if_equals : "yes", sizeof(thought_out));
                } else if (host->think_local &&
                           host->think_local(host_ctx, expanded_prompt, thought_out, sizeof(thought_out))) {
                    rosie_str_trim_inplace(thought_out);
                    ok = true;
                }
                if (ok) {
                    if (st->into_var[0]) rosie_wf_vars_set(vars, st->into_var, thought_out);
                    bool cond_ok = true;
                    if (st->if_equals[0]) {
                        cond_ok = rosie_str_ieq(thought_out, st->if_equals);
                    } else if (st->if_contains[0]) {
                        char *tl = rosie_utf8_tolower(thought_out);
                        char *cl = rosie_utf8_tolower(st->if_contains);
                        cond_ok = (tl && cl && strstr(tl, cl) != NULL);
                        free(tl);
                        free(cl);
                    }
                    if (!cond_ok) {
                        uint32_t sms = (uint32_t)((rosie_time_monotonic_us() - s_t0) / 1000);
                        if (st->on_false == ROSIE_WF_ON_FAIL_STOP_QUIETLY) {
                            push_step_log(rep, i, st->id, tier, true, false, sms, "branch false -> stop quietly");
                            rep->steps_executed++;
                            rep->status = ROSIE_WF_STATUS_STOPPED_QUIETLY;
                            rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
                            snprintf(rep->summary, sizeof(rep->summary),
                                     "Workflow \"%s\" stopped quietly at branch %s.", wf->name, st->id);
                            return rep->status;
                        } else if (st->on_false == ROSIE_WF_ON_FAIL_SKIP_NEXT) {
                            skip_next = true;
                            rosie_strlcpy(note, "branch false -> skipping next step", sizeof(note));
                        } else if (st->on_false == ROSIE_WF_ON_FAIL_ABORT) {
                            ok = false;
                            rosie_strlcpy(note, "branch guard failed", sizeof(note));
                        }
                    }
                }
                break;
            }

            case ROSIE_WF_STEP_GATE: {
                tier = "Gate";
                RosieWorkflowGateMode eff = opts.dry_run ? ROSIE_WF_GATE_DRY_RUN
                                          : (wf->default_gate == ROSIE_WF_GATE_AUTO &&
                                             st->gate_mode == ROSIE_WF_GATE_AUTO)
                                            ? ROSIE_WF_GATE_AUTO : st->gate_mode;
                if (wf->default_gate == ROSIE_WF_GATE_CONFIRM) eff = ROSIE_WF_GATE_CONFIRM;
                if (opts.dry_run) eff = ROSIE_WF_GATE_DRY_RUN;

                char gprompt[512];
                rosie_wf_expand_vars(vars, st->prompt[0] ? st->prompt : "Proceed with next workflow step?",
                                     gprompt, sizeof(gprompt));
                if (eff == ROSIE_WF_GATE_AUTO || eff == ROSIE_WF_GATE_DRY_RUN) {
                    ok = true;
                    snprintf(note, sizeof(note), "%s: %.100s",
                             eff == ROSIE_WF_GATE_DRY_RUN ? "dry-run gate" : "auto-approved", gprompt);
                } else {
                    bool approved = host->confirm_gate && host->confirm_gate(host_ctx, gprompt);
                    uint32_t sms = (uint32_t)((rosie_time_monotonic_us() - s_t0) / 1000);
                    push_step_log(rep, i, st->id, tier, approved, false, sms,
                                  approved ? "user approved" : "user denied");
                    rep->steps_executed++;
                    if (!approved) {
                        rep->status = ROSIE_WF_STATUS_DENIED;
                        rep->failed_step_idx = i;
                        rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
                        snprintf(rep->summary, sizeof(rep->summary),
                                 "Workflow \"%s\" cancelled at confirmation gate %s.", wf->name, st->id);
                        return rep->status;
                    }
                    continue;
                }
                break;
            }

            default:
                ok = false;
                rosie_strlcpy(note, "unknown step kind", sizeof(note));
                break;
        }

        uint32_t sms = (uint32_t)((rosie_time_monotonic_us() - s_t0) / 1000);
        rep->steps_executed++;
        if (healed) rep->steps_healed++;
        push_step_log(rep, i, st->id, tier, ok, healed, sms, note);

        if (!ok) {
            rep->status = ROSIE_WF_STATUS_FAILED;
            rep->failed_step_idx = i;
            rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
            snprintf(rep->summary, sizeof(rep->summary),
                     "Workflow \"%.64s\" failed at step %u (%.32s): %.110s",
                     wf->name, i + 1u, st->id, note[0] ? note : rosie_workflow_step_kind_name(st->kind));
            return rep->status;
        }
    }

    if (rep->steps_healed > 0u && opts.persist_healed && !opts.dry_run && wf->path[0]) {
        rep->persisted_healed = rosie_workflow_save_file(wf);
    }

    rep->status = ROSIE_WF_STATUS_OK;
    rep->total_ms = (uint32_t)((rosie_time_monotonic_us() - t_start) / 1000);
    snprintf(rep->summary, sizeof(rep->summary),
             "Workflow \"%.64s\" completed %u/%u steps (%u healed, %u obstacles cleared) in %u ms.",
             wf->name, rep->steps_executed, wf->n_steps, rep->steps_healed,
             rep->steps_recovered, rep->total_ms);
    return rep->status;
}
