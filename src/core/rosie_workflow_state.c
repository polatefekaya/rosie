/* Pure C17 Durable Workflow State Store Implementation. */
#include "core/rosie_workflow_state.h"
#include "core/rosie_db.h"
#include "core/rosie_sqlite_stores.h"

#include "core/rosie_base.h"
#include "core/rosie_workflow_anchor.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_wf_state_init(RosieWorkflowState *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

uint64_t rosie_wf_fnv1a64_normalized(const char *text) {
    uint64_t h = UINT64_C(14695981039346656037);
    if (!text) return h;

    const unsigned char *p = (const unsigned char *)text;
    while (*p && isspace(*p)) p++;

    bool pending_space = false;
    while (*p) {
        if (isspace(*p)) {
            pending_space = true;
            p++;
            continue;
        }
        if (pending_space) {
            h ^= (uint64_t)' ';
            h *= UINT64_C(1099511628211);
            pending_space = false;
        }
        h ^= (uint64_t)(*p);
        h *= UINT64_C(1099511628211);
        p++;
    }
    return h;
}

bool rosie_wf_state_dedupe_seen(const RosieWorkflowState *st, uint64_t hash) {
    if (!st || hash == 0u) return false;
    uint32_t n = st->dedupe_count;
    if (n > ROSIE_WF_DEDUPE_RING_CAP) n = ROSIE_WF_DEDUPE_RING_CAP;
    for (uint32_t i = 0u; i < n; i++) {
        if (st->dedupe_hashes[i] == hash) return true;
    }
    return false;
}

void rosie_wf_state_dedupe_record(RosieWorkflowState *st, uint64_t hash) {
    if (!st || hash == 0u) return;
    if (rosie_wf_state_dedupe_seen(st, hash)) return;
    uint32_t slot = st->dedupe_head % ROSIE_WF_DEDUPE_RING_CAP;
    st->dedupe_hashes[slot] = hash;
    st->dedupe_head = (slot + 1u) % ROSIE_WF_DEDUPE_RING_CAP;
    if (st->dedupe_count < ROSIE_WF_DEDUPE_RING_CAP) {
        st->dedupe_count++;
    }
}

bool rosie_wf_state_circuit_allows(const RosieWorkflowState *st, bool triggered_by_schedule) {
    if (!st) return true;
    if (!triggered_by_schedule) return true;
    return !st->circuit_open;
}

void rosie_wf_state_record_success(RosieWorkflowState *st, int64_t now_us) {
    if (!st) return;
    st->consecutive_failures = 0u;
    st->circuit_open         = false;
    st->last_success_us      = now_us;
    st->last_error[0]        = '\0';
    rosie_wf_state_clear_checkpoint(st);
}

void rosie_wf_state_record_failure(RosieWorkflowState *st, const char *reason,
                                   int64_t now_us, uint32_t trip_threshold) {
    if (!st) return;
    if (trip_threshold == 0u) trip_threshold = ROSIE_WF_DEFAULT_BREAKER_THRESH;
    st->consecutive_failures++;
    st->last_failure_us = now_us;
    if (reason && *reason) {
        rosie_strlcpy(st->last_error, reason, sizeof(st->last_error));
    }
    if (st->consecutive_failures >= trip_threshold) {
        st->circuit_open = true;
    }
}

void rosie_wf_state_reset_health(RosieWorkflowState *st) {
    if (!st) return;
    st->consecutive_failures = 0u;
    st->circuit_open         = false;
    st->last_error[0]        = '\0';
    rosie_wf_state_clear_checkpoint(st);
}

void rosie_wf_state_save_checkpoint(RosieWorkflowState *st, uint32_t next_step_idx,
                                    const RosieWorkflowVars *vars, int64_t now_us) {
    if (!st) return;
    memset(&st->ckpt, 0, sizeof(st->ckpt));
    st->ckpt.valid         = true;
    st->ckpt.next_step_idx = next_step_idx;
    st->ckpt.saved_us      = now_us;
    if (vars) st->ckpt.vars = *vars;
}

void rosie_wf_state_clear_checkpoint(RosieWorkflowState *st) {
    if (!st) return;
    memset(&st->ckpt, 0, sizeof(st->ckpt));
}

char *rosie_wf_state_default_dir(void) {
    char *ddir = rosie_user_data_dir();
    if (!ddir) return NULL;
    char *rdir = rosie_fs_join(ddir, "rosie");
    free(ddir);
    if (!rdir) return NULL;
    char *sdir = rosie_fs_join(rdir, "workflow_state");
    free(rdir);
    return sdir;
}

char *rosie_wf_state_path_for_slug(const char *slug) {
    if (!slug || !*slug) return NULL;
    if (strcmp(slug, ".") == 0 || strcmp(slug, "..") == 0) return NULL;
    for (const char *p = slug; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '/' || c == '\\' || c < 0x20u || c == 0x7Fu) return NULL;
        if (p[0] == '.' && p[1] == '.') return NULL;
    }
    char *sdir = rosie_wf_state_default_dir();
    if (!sdir) return NULL;
    char fname[96];
    snprintf(fname, sizeof(fname), "%.64s.state", slug);
    char *full = rosie_fs_join(sdir, fname);
    free(sdir);
    return full;
}

/* ---------- Line-Oriented Atomic Serialization (Zero External Parser Deps) ---------- */

static void append_escaped_line(RosieStr *s, const char *val) {
    if (!val) return;
    for (const char *p = val; *p; p++) {
        if (*p == '\\')      rosie_str_append(s, "\\\\");
        else if (*p == '\n') rosie_str_append(s, "\\n");
        else if (*p == '\r') rosie_str_append(s, "\\r");
        else if (*p == '\t') rosie_str_append(s, "\\t");
        else                 rosie_str_append_char(s, *p);
    }
}

static void unescape_line(const char *src, char *dst, size_t cap) {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    size_t o = 0u;
    while (*src && o + 1u < cap) {
        if (*src == '\\' && src[1]) {
            src++;
            if (*src == 'n')      dst[o++] = '\n';
            else if (*src == 'r') dst[o++] = '\r';
            else if (*src == 't') dst[o++] = '\t';
            else                  dst[o++] = *src;
            src++;
        } else {
            dst[o++] = *src++;
        }
    }
    dst[o] = '\0';
}

size_t rosie_wf_state_format(const RosieWorkflowState *st, char *out, size_t out_cap) {
    if (!st || !out || out_cap == 0u) return 0u;
    out[0] = '\0';

    RosieStr s;
    rosie_str_init(&s, 2048u);
    rosie_str_append_fmt(&s,
        "version=1\n"
        "consecutive_failures=%u\n"
        "circuit_open=%d\n"
        "last_failure_us=%lld\n"
        "last_success_us=%lld\n"
        "last_error=",
        st->consecutive_failures,
        st->circuit_open ? 1 : 0,
        (long long)st->last_failure_us,
        (long long)st->last_success_us
    );
    append_escaped_line(&s, st->last_error);
    rosie_str_append_char(&s, '\n');

    /* Emit dedupe ring in oldest->newest chronological order so reloads preserve FIFO eviction! */
    uint32_t n = st->dedupe_count;
    if (n > ROSIE_WF_DEDUPE_RING_CAP) n = ROSIE_WF_DEDUPE_RING_CAP;
    uint32_t oldest = (n < ROSIE_WF_DEDUPE_RING_CAP)
                    ? 0u
                    : (st->dedupe_head % ROSIE_WF_DEDUPE_RING_CAP);
    for (uint32_t i = 0u; i < n; i++) {
        uint64_t h = st->dedupe_hashes[(oldest + i) % ROSIE_WF_DEDUPE_RING_CAP];
        if (h == 0u) continue;
        char hex[17];
        rosie_wf_hex64_format(h, hex);
        rosie_str_append_fmt(&s, "dedupe=%s\n", hex);
    }

    if (st->ckpt.valid) {
        rosie_str_append_fmt(&s, "ckpt_valid=1\nckpt_next_step=%u\nckpt_saved_us=%lld\n",
                             st->ckpt.next_step_idx, (long long)st->ckpt.saved_us);
        for (uint32_t i = 0u; i < st->ckpt.vars.count && i < ROSIE_WF_MAX_VARS; i++) {
            rosie_str_append_fmt(&s, "ckpt_var=%s=", st->ckpt.vars.items[i].key);
            append_escaped_line(&s, st->ckpt.vars.items[i].value);
            rosie_str_append_char(&s, '\n');
        }
    }

    size_t len = s.len;
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    rosie_str_clear(&s);
    return (len < out_cap) ? len : (out_cap - 1u);
}

bool rosie_wf_state_parse(const char *text, RosieWorkflowState *out) {
    if (!out) return false;
    rosie_wf_state_init(out);
    if (!text || !*text) return false;

    bool saw_any = false;
    const char *p = text;
    while (*p) {
        const char *eol = strchr(p, '\n');
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        char line[4200];
        size_t take = (llen < sizeof(line) - 1u) ? llen : (sizeof(line) - 1u);
        memcpy(line, p, take);
        line[take] = '\0';
        p = eol ? (eol + 1) : (p + llen);
        if (take > 0u && line[take - 1u] == '\r') line[--take] = '\0';
        if (line[0] == '\0' || line[0] == '#') continue;

        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *k = line;
        const char *v = eq + 1;

        if (strcmp(k, "version") == 0) {
            saw_any = true;
        } else if (strcmp(k, "consecutive_failures") == 0) {
            out->consecutive_failures = (uint32_t)strtoul(v, NULL, 10);
            saw_any = true;
        } else if (strcmp(k, "circuit_open") == 0) {
            out->circuit_open = (atoi(v) != 0);
            saw_any = true;
        } else if (strcmp(k, "last_failure_us") == 0) {
            out->last_failure_us = strtoll(v, NULL, 10);
        } else if (strcmp(k, "last_success_us") == 0) {
            out->last_success_us = strtoll(v, NULL, 10);
        } else if (strcmp(k, "last_error") == 0) {
            unescape_line(v, out->last_error, sizeof(out->last_error));
        } else if (strcmp(k, "dedupe") == 0) {
            uint64_t h = 0u;
            if (rosie_wf_hex64_parse(v, &h) && h != 0u) {
                rosie_wf_state_dedupe_record(out, h);
                saw_any = true;
            }
        } else if (strcmp(k, "ckpt_valid") == 0) {
            out->ckpt.valid = (atoi(v) != 0);
            saw_any = true;
        } else if (strcmp(k, "ckpt_next_step") == 0) {
            out->ckpt.next_step_idx = (uint32_t)strtoul(v, NULL, 10);
        } else if (strcmp(k, "ckpt_saved_us") == 0) {
            out->ckpt.saved_us = strtoll(v, NULL, 10);
        } else if (strcmp(k, "ckpt_var") == 0) {
            const char *veq = strchr(v, '=');
            if (veq && veq > v && (size_t)(veq - v) < 48u) {
                char vk[48];
                size_t vkl = (size_t)(veq - v);
                memcpy(vk, v, vkl);
                vk[vkl] = '\0';
                char vv[ROSIE_WF_VAR_VAL_CAP];
                unescape_line(veq + 1, vv, sizeof(vv));
                (void)rosie_wf_vars_set(&out->ckpt.vars, vk, vv);
            }
        }
    }
    return saw_any;
}

static bool wf_slug_from_path(const char *path, char *slug_out, size_t cap) {
    if (!path || !*path || !slug_out || cap < 2u) return false;
    const char *s1 = strrchr(path, '/');
    const char *s2 = strrchr(path, '\\');
    const char *base = (s1 && s2) ? (s1 > s2 ? s1 + 1 : s2 + 1) : (s1 ? s1 + 1 : (s2 ? s2 + 1 : path));
    size_t n = strlen(base);
    if (n > 6u && strcmp(base + n - 6u, ".state") == 0) n -= 6u;
    if (n == 0u) return false;
    if (n >= cap) n = cap - 1u;
    memcpy(slug_out, base, n);
    slug_out[n] = '\0';
    return true;
}

bool rosie_wf_state_load(RosieWorkflowState *st, const char *path) {
    if (!st) return false;
    rosie_wf_state_init(st);
    if (!path || !*path) return false;
    RosieDb *sdb = rosie_db_shared();
    char slug[128];
    if (sdb && wf_slug_from_path(path, slug, sizeof(slug))) {
        if (rosie_wfdb_load_state(sdb, slug, st)) return true;
    }
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;
    bool ok = rosie_wf_state_parse(raw, st);
    free(raw);
    return ok;
}

bool rosie_wf_state_save(const RosieWorkflowState *st, const char *path) {
    if (!st || !path || !*path) return false;
    RosieDb *sdb = rosie_db_shared();
    char slug[128];
    if (sdb && wf_slug_from_path(path, slug, sizeof(slug))) {
        (void)rosie_wfdb_save_state(sdb, slug, st);
    }
    /* Ensure parent directory exists cleanly */
    char dir[512];
    rosie_strlcpy(dir, path, sizeof(dir));
    char *slash = strrchr(dir, '/');
    char *bslash = strrchr(dir, '\\');
    char *sep = (slash && bslash) ? (slash > bslash ? slash : bslash) : (slash ? slash : bslash);
    if (sep && sep > dir) {
        *sep = '\0';
        (void)rosie_fs_mkdir_p(dir);
    }

    char *buf = (char *)malloc(65536u);
    if (!buf) return false;
    size_t n = rosie_wf_state_format(st, buf, 65536u);
    bool ok = (n > 0u) && rosie_fs_write_atomic(path, buf, n);
    free(buf);
    return ok;
}
