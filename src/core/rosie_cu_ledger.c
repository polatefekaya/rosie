/* Pure C17 Long-Horizon World Ledger, Auto-Fact Indexer, Anti-Cycle Graph & Drift Detector. */
#include "core/rosie_cu_ledger.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static uint64_t fnv1a_str(const char *s) {
    uint64_t h = 14695981039346656037ULL;
    if (!s) return h;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        h ^= (uint64_t)(*p);
        h *= 1099511628211ULL;
    }
    return h;
}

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

void rosie_cu_ledger_init(RosieCuLedger *l) {
    if (!l) return;
    memset(l, 0, sizeof(*l));
}

void rosie_cu_ledger_add_milestone(RosieCuLedger *l, const char *title) {
    if (!l || !title || !*title || l->n_milestones >= ROSIE_LEDGER_MAX_MILESTONES) return;
    uint32_t idx = l->n_milestones++;
    RosieLedgerMilestone *m = &l->milestones[idx];
    memset(m, 0, sizeof(*m));
    m->status = (idx == l->active_idx) ? ROSIE_MS_ACTIVE : ROSIE_MS_PENDING;
    rosie_strlcpy(m->title, title, sizeof(m->title));
}

void rosie_cu_ledger_complete_active(RosieCuLedger *l, const char *evidence, const RosieSceneGraph *sc) {
    if (!l || l->n_milestones == 0u || l->active_idx >= l->n_milestones) return;
    RosieLedgerMilestone *m = &l->milestones[l->active_idx];
    m->status = ROSIE_MS_VERIFIED;
    if (evidence && *evidence) {
        rosie_strlcpy(m->evidence, evidence, sizeof(m->evidence));
    } else if (sc && sc->url[0]) {
        snprintf(m->evidence, sizeof(m->evidence), "url=%.120s", sc->url);
    } else if (sc && sc->title[0]) {
        snprintf(m->evidence, sizeof(m->evidence), "title=%.120s", sc->title);
    }
    if (sc) {
        m->checkpoint_hash = sc->structural_hash;
        rosie_strlcpy(m->checkpoint_url, sc->url, sizeof(m->checkpoint_url));
        rosie_strlcpy(m->checkpoint_app, sc->app_id, sizeof(m->checkpoint_app));
    }
    l->active_idx++;
    if (l->active_idx < l->n_milestones) {
        l->milestones[l->active_idx].status = ROSIE_MS_ACTIVE;
    }
}

void rosie_cu_ledger_rewind(RosieCuLedger *l, uint32_t steps_back) {
    if (!l || l->n_milestones == 0u) return;
    if (steps_back == 0u) steps_back = 1u;
    uint32_t target = (l->active_idx > steps_back) ? (l->active_idx - steps_back) : 0u;
    for (uint32_t i = target; i < l->n_milestones; i++) {
        l->milestones[i].status = (i == target) ? ROSIE_MS_ACTIVE : ROSIE_MS_PENDING;
        l->milestones[i].evidence[0] = '\0';
    }
    l->active_idx = target;
}

void rosie_cu_ledger_set_fact(RosieCuLedger *l, const char *key, const char *value, const char *source) {
    if (!l || !key || !*key || !value || !*value) return;
    char clean_val[128];
    rosie_strlcpy(clean_val, value, sizeof(clean_val));
    for (char *p = clean_val; *p; p++) {
        if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    }
    rosie_str_trim_inplace(clean_val);
    if (!clean_val[0]) return;

    /* Update existing key in place (deduplicated) */
    for (uint32_t i = 0u; i < l->n_facts; i++) {
        if (rosie_str_ieq(l->facts[i].key, key)) {
            rosie_strlcpy(l->facts[i].value, clean_val, sizeof(l->facts[i].value));
            if (source && *source) rosie_strlcpy(l->facts[i].source, source, sizeof(l->facts[i].source));
            return;
        }
    }

    /* Append or evict oldest fact */
    uint32_t slot = l->n_facts;
    if (slot >= ROSIE_LEDGER_MAX_FACTS) {
        memmove(&l->facts[0], &l->facts[1], (ROSIE_LEDGER_MAX_FACTS - 1u) * sizeof(RosieLedgerFact));
        slot = ROSIE_LEDGER_MAX_FACTS - 1u;
    } else {
        l->n_facts++;
    }
    rosie_strlcpy(l->facts[slot].key, key, sizeof(l->facts[slot].key));
    rosie_strlcpy(l->facts[slot].value, clean_val, sizeof(l->facts[slot].value));
    rosie_strlcpy(l->facts[slot].source, (source && *source) ? source : "auto", sizeof(l->facts[slot].source));
}

static bool is_id_char(unsigned char c) {
    return isalnum(c) || c == '-' || c == '_' || c == '.';
}

/* Extract high-signal tokens deterministically: error lines, IDs/tokens (`TOKEN-123`, `BLD-2026-884`,
 * `CODE-7719`, `E0425`), semver (`v3.8.2`), currency totals (`$80.00`), URLs, and short raw outputs. */
uint32_t rosie_cu_ledger_ingest_text(RosieCuLedger *l, const char *source, const char *text) {
    if (!l || !text || !*text) return 0u;
    uint32_t added = 0u;
    const char *src = (source && *source) ? source : "obs";

    /* 1. Short crisp output (e.g. shell stdout `TOKEN-9482` or `BLD-2026-884`) -> store directly */
    size_t tlen = strlen(text);
    if (tlen > 0u && tlen <= 110u) {
        char kbuf[40];
        snprintf(kbuf, sizeof(kbuf), "last_%s", src);
        for (char *p = kbuf; *p; p++) *p = (char)tolower((unsigned char)*p);
        rosie_cu_ledger_set_fact(l, kbuf, text, src);
        added++;
    }

    /* 2. Scan line-by-line for error lines (`error[`, `ERROR:`, `Exception`, `FAILED`) */
    const char *lp = text;
    while (lp && *lp) {
        const char *nl = strchr(lp, '\n');
        size_t ll = nl ? (size_t)(nl - lp) : strlen(lp);
        if (ll >= 6u) {
            char line[144];
            size_t cp = ll < sizeof(line) - 1u ? ll : sizeof(line) - 1u;
            memcpy(line, lp, cp);
            line[cp] = '\0';
            rosie_str_trim_inplace(line);
            if (ci_contains(line, "error[") || ci_contains(line, "error:") ||
                ci_contains(line, "exception") || ci_contains(line, "failed")) {
                rosie_cu_ledger_set_fact(l, "last_error", line, src);
                added++;
            }
        }
        if (!nl) break;
        lp = nl + 1;
    }

    /* 3. Scan tokens for structured codes/versions/prices/URLs */
    const char *p = text;
    while (*p) {
        while (*p && !is_id_char((unsigned char)*p) && *p != '$' && *p != 'h') p++;
        if (!*p) break;

        /* URL */
        if (strncmp(p, "https://", 8) == 0 || strncmp(p, "http://", 7) == 0) {
            char u[128];
            size_t n = 0u;
            while (p[n] && !isspace((unsigned char)p[n]) && p[n] != '"' && p[n] != '\'' &&
                   p[n] != ')' && n + 1u < sizeof(u)) {
                u[n] = p[n];
                n++;
            }
            u[n] = '\0';
            if (n > 10u) {
                rosie_cu_ledger_set_fact(l, "seen_url", u, src);
                added++;
            }
            p += n;
            continue;
        }

        /* Currency amount (`$80.00`, `$1,240.50`); skip bare shell prompts like `$ ` */
        if (*p == '$') {
            if (isdigit((unsigned char)p[1])) {
                char amt[32];
                size_t n = 0u;
                amt[n++] = *p++;
                while (*p && (isdigit((unsigned char)*p) || *p == '.' || *p == ',') && n + 1u < sizeof(amt)) {
                    amt[n++] = *p++;
                }
                amt[n] = '\0';
                rosie_cu_ledger_set_fact(l, "amount", amt, src);
                added++;
            } else {
                p++;
            }
            continue;
        }

        /* Identifier token (guaranteed forward progress!) */
        const char *start = p;
        while (*p && is_id_char((unsigned char)*p)) p++;
        size_t len = (size_t)(p - start);
        if (len == 0u) { p++; continue; }
        if (len < 4u || len > 48u) continue;

        char tok[56];
        memcpy(tok, start, len);
        tok[len] = '\0';

        /* Trim trailing punctuation `.` or `-` */
        while (len > 0u && (tok[len - 1u] == '.' || tok[len - 1u] == '-')) tok[--len] = '\0';
        if (len < 4u) continue;

        /* Semver (`v3.8.2`, `v12.0.1`) */
        if ((tok[0] == 'v' || tok[0] == 'V') && isdigit((unsigned char)tok[1]) && strchr(tok, '.') != NULL) {
            rosie_cu_ledger_set_fact(l, "version", tok, src);
            added++;
            continue;
        }

        /* Structured uppercase/hyphen ID or compiler error code (`E0425`, `TOKEN-9482`, `BLD-2026-884`, `CODE-7719`) */
        bool has_upper = false, has_digit = false, has_dash = false, all_upper_or_num = true;
        for (size_t i = 0u; i < len; i++) {
            unsigned char c = (unsigned char)tok[i];
            if (isupper(c)) has_upper = true;
            else if (isdigit(c)) has_digit = true;
            else if (c == '-' || c == '_') has_dash = true;
            else all_upper_or_num = false;
        }
        if (all_upper_or_num && has_upper && has_digit && (has_dash || (tok[0] == 'E' && len == 5u))) {
            char ckey[40] = "code";
            const char *sep = strpbrk(tok, "-_");
            if (sep && sep > tok) {
                size_t plen = (size_t)(sep - tok);
                if (plen > 16u) plen = 16u;
                snprintf(ckey, sizeof(ckey), "code_%.*s", (int)plen, tok);
                for (char *q = ckey; *q; q++) *q = (char)tolower((unsigned char)*q);
            } else if (tok[0] == 'E' && len == 5u) {
                rosie_strlcpy(ckey, "code_err", sizeof(ckey));
            }
            rosie_cu_ledger_set_fact(l, ckey, tok, src);
            added++;
        }
    }

    return added;
}

void rosie_cu_ledger_record_step(
    RosieCuLedger         *l,
    uint64_t               state_before,
    uint64_t               state_after,
    const char            *act_sig,
    bool                   ok,
    const RosieSceneGraph *after_scene
) {
    if (!l || !act_sig || !*act_sig) return;
    uint64_t sh = fnv1a_str(act_sig);

    /* Record in mission ring */
    RosieLedgerVisit *v = &l->visits[l->visit_head];
    v->state_before = state_before;
    v->state_after  = state_after;
    v->sig_hash     = sh;
    v->ok           = ok;
    rosie_strlcpy(v->act_sig, act_sig, sizeof(v->act_sig));

    l->visit_head = (l->visit_head + 1u) % ROSIE_LEDGER_MAX_VISITS;
    l->visit_count++;

    if (l->active_idx < l->n_milestones) {
        l->milestones[l->active_idx].steps_spent++;
    }

    if (!ok) {
        /* Persist failed `(state_before, act_sig)` across the entire mission (never wiped!) */
        if (!rosie_cu_ledger_is_dead_at_state(l, state_before, act_sig)) {
            uint32_t slot = l->n_dead_pairs;
            if (slot >= ROSIE_LEDGER_MAX_DEAD_PAIRS) {
                memmove(&l->dead_pairs[0], &l->dead_pairs[1],
                        (ROSIE_LEDGER_MAX_DEAD_PAIRS - 1u) * sizeof(RosieLedgerDeadPair));
                slot = ROSIE_LEDGER_MAX_DEAD_PAIRS - 1u;
            } else {
                l->n_dead_pairs++;
            }
            l->dead_pairs[slot].state_hash = state_before;
            l->dead_pairs[slot].sig_hash   = sh;
            rosie_strlcpy(l->dead_pairs[slot].act_sig, act_sig, sizeof(l->dead_pairs[slot].act_sig));
        }
    } else if (after_scene) {
        l->last_good_hash = after_scene->structural_hash;
        if (after_scene->url[0]) {
            rosie_strlcpy(l->last_good_url, after_scene->url, sizeof(l->last_good_url));
            rosie_cu_ledger_set_fact(l, "cur_url", after_scene->url, "nav");
        }
        if (after_scene->app_id[0]) {
            rosie_strlcpy(l->last_good_app, after_scene->app_id, sizeof(l->last_good_app));
        }
    }
}

bool rosie_cu_ledger_is_dead_at_state(const RosieCuLedger *l, uint64_t state_hash, const char *act_sig) {
    if (!l || !act_sig || !*act_sig) return false;
    uint64_t sh = fnv1a_str(act_sig);
    for (uint32_t i = 0u; i < l->n_dead_pairs; i++) {
        if (l->dead_pairs[i].state_hash == state_hash &&
            l->dead_pairs[i].sig_hash == sh &&
            strcmp(l->dead_pairs[i].act_sig, act_sig) == 0) {
            return true;
        }
    }
    return false;
}

static const RosieLedgerVisit *visit_from_tail(const RosieCuLedger *l, uint32_t back) {
    uint32_t stored = l->visit_count < ROSIE_LEDGER_MAX_VISITS ? l->visit_count : ROSIE_LEDGER_MAX_VISITS;
    if (back >= stored) return NULL;
    uint32_t idx = (l->visit_head + ROSIE_LEDGER_MAX_VISITS - 1u - back) % ROSIE_LEDGER_MAX_VISITS;
    return &l->visits[idx];
}

/* Detect A->B->A->B (period-2) or A->B->C->A->B->C (period-3) oscillation cycles! */
bool rosie_cu_ledger_detect_cycle(const RosieCuLedger *l, char *reason_out, size_t reason_cap) {
    if (reason_out && reason_cap > 0u) reason_out[0] = '\0';
    if (!l) return false;

    uint32_t stored = l->visit_count < ROSIE_LEDGER_MAX_VISITS ? l->visit_count : ROSIE_LEDGER_MAX_VISITS;
    if (stored < 4u) return false;

    /* Check period 2 (`v[0]==v[2] && v[1]==v[3]`, where `v[0] != v[1]`) */
    const RosieLedgerVisit *v0 = visit_from_tail(l, 0u);
    const RosieLedgerVisit *v1 = visit_from_tail(l, 1u);
    const RosieLedgerVisit *v2 = visit_from_tail(l, 2u);
    const RosieLedgerVisit *v3 = visit_from_tail(l, 3u);
    if (v0 && v1 && v2 && v3 &&
        v0->sig_hash == v2->sig_hash && v1->sig_hash == v3->sig_hash &&
        v0->state_before == v2->state_before && v1->state_before == v3->state_before) {
        if (reason_out && reason_cap > 0u) {
            snprintf(reason_out, reason_cap, "2-step oscillation cycle detected (%.32s <-> %.32s)",
                     v1->act_sig, v0->act_sig);
        }
        return true;
    }

    /* Check period 3 (`v[0]==v[3] && v[1]==v[4] && v[2]==v[5]`) */
    if (stored >= 6u) {
        const RosieLedgerVisit *v4 = visit_from_tail(l, 4u);
        const RosieLedgerVisit *v5 = visit_from_tail(l, 5u);
        if (v0 && v1 && v2 && v3 && v4 && v5 &&
            v0->sig_hash == v3->sig_hash && v1->sig_hash == v4->sig_hash && v2->sig_hash == v5->sig_hash &&
            v0->state_before == v3->state_before && v1->state_before == v4->state_before) {
            if (reason_out && reason_cap > 0u) {
                snprintf(reason_out, reason_cap, "3-step oscillation cycle detected (%.28s -> %.28s -> %.28s)",
                         v2->act_sig, v1->act_sig, v0->act_sig);
            }
            return true;
        }
    }
    return false;
}

static void extract_url_host(const char *url, char *host_out, size_t cap) {
    host_out[0] = '\0';
    if (!url || !*url) return;
    const char *p = strstr(url, "://");
    p = p ? (p + 3) : url;
    size_t n = 0u;
    while (p[n] && p[n] != '/' && p[n] != '?' && p[n] != ':' && n + 1u < cap) {
        host_out[n] = (char)tolower((unsigned char)p[n]);
        n++;
    }
    host_out[n] = '\0';
}

static bool is_drift_stopword(const char *tok) {
    static const char *const k_stop[] = {
        "the", "and", "for", "with", "into", "from", "this", "that", "your", "then",
        "click", "open", "type", "enter", "press", "button", "link", "input", "field",
        "page", "tab", "box", "icon", "text", "read", "tell", "start", "app"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_stop); i++) {
        if (rosie_str_ieq(tok, k_stop[i])) return true;
    }
    return false;
}

static bool text_shares_intent_word(const char *intent, const char *dest_host, const char *dest_title) {
    if (!intent || !*intent) return false;
    const char *p = intent;
    while (*p) {
        while (*p && !isalpha((unsigned char)*p)) p++;
        const char *st = p;
        while (*p && isalpha((unsigned char)*p)) p++;
        size_t len = (size_t)(p - st);
        if (len < 3u || len > 31u) continue;
        char tok[32];
        for (size_t i = 0u; i < len; i++) tok[i] = (char)tolower((unsigned char)st[i]);
        tok[len] = '\0';
        if (is_drift_stopword(tok)) continue;
        if ((dest_host && ci_contains(dest_host, tok)) ||
            (dest_title && ci_contains(dest_title, tok))) {
            return true;
        }
        /* Match singular stem (e.g. "metrics" -> "metric", "reports" -> "report") */
        if (len >= 5u && tok[len - 1u] == 's') {
            tok[len - 1u] = '\0';
            if ((dest_host && ci_contains(dest_host, tok)) ||
                (dest_title && ci_contains(dest_title, tok))) {
                return true;
            }
        }
    }
    return false;
}

/* Semantic Drift Detector: catches accidental click derailment onto an unrelated external domain
 * (e.g. clicking an ad/external link while trying to interact with a form/search bar on the page!). */
RosieDriftVerdict rosie_cu_ledger_check_drift(
    const RosieCuLedger   *l,
    bool                   is_click_action,
    const char            *current_substep,
    const RosieSceneGraph *before,
    const RosieSceneGraph *after
) {
    (void)l;
    RosieDriftVerdict d;
    memset(&d, 0, sizeof(d));
    if (!is_click_action || !before || !after) return d;
    if (!before->url[0] || !after->url[0] || strcmp(before->url, after->url) == 0) return d;

    char h_before[96], h_after[96];
    extract_url_host(before->url, h_before, sizeof(h_before));
    extract_url_host(after->url, h_after, sizeof(h_after));

    /* Only flag cross-domain click drift if the new domain/title has ZERO semantic overlap with intent! */
    if (h_before[0] && h_after[0] && strcmp(h_before, h_after) != 0) {
        bool intentional = current_substep && (
            ci_contains(current_substep, h_after) ||
            ci_contains(current_substep, "external") ||
            ci_contains(current_substep, "sign in with") ||
            ci_contains(current_substep, "oauth") ||
            ci_contains(current_substep, "redirect") ||
            text_shares_intent_word(current_substep, after->url, after->title)
        );
        if (!intentional) {
            d.drifted     = true;
            d.can_go_back = true;
            snprintf(d.reason, sizeof(d.reason), "click drifted cross-domain (%.48s -> %.48s)", h_before, h_after);
            snprintf(d.recovery_hint, sizeof(d.recovery_hint),
                     "DRIFT GUARD: Click navigated off %.32s to %.32s! "
                     "Use GO_BACK or OPEN_URL \"%.72s\" to return.",
                     h_before, h_after, before->url);
            return d;
        }
    }
    return d;
}

size_t rosie_cu_ledger_format(const RosieCuLedger *l, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!l) return 0u;

    /* Enforce hard <= 900 byte budget so 50-step missions NEVER rot small-model context! */
    size_t budget = out_cap < 900u ? out_cap : 900u;
    RosieStr s;
    rosie_str_init(&s, budget);

    /* 1. Collapsed verified milestones (reserve >= 420 bytes for AUTO_FACTS when facts exist!) */
    uint32_t n_ver = 0u;
    for (uint32_t i = 0u; i < l->n_milestones; i++) {
        if (l->milestones[i].status == ROSIE_MS_VERIFIED) n_ver++;
    }
    size_t ver_cap = (l->n_facts > 0u && budget > 440u) ? (budget - 420u) : (budget - 32u);
    if (n_ver > 0u) {
        rosie_str_append(&s, "LEDGER_VERIFIED:\n");
        uint32_t skip = (n_ver > 5u) ? (n_ver - 5u) : 0u;
        if (skip > 0u) {
            rosie_str_append_fmt(&s, "  [x] M1..M%u completed\n", skip);
        }
        uint32_t seen = 0u;
        for (uint32_t i = 0u; i < l->n_milestones && s.len + 64u < ver_cap; i++) {
            const RosieLedgerMilestone *m = &l->milestones[i];
            if (m->status != ROSIE_MS_VERIFIED) continue;
            seen++;
            if (seen <= skip) continue;
            if (m->evidence[0]) {
                rosie_str_append_fmt(&s, "  [x] M%u: %.36s (%.32s)\n", i + 1u, m->title, m->evidence);
            } else {
                rosie_str_append_fmt(&s, "  [x] M%u: %.56s\n", i + 1u, m->title);
            }
        }
    }

    /* 2. Auto-indexed high-signal facts (deduplicated, newest preferred if tight) */
    if (l->n_facts > 0u && s.len + 48u < budget) {
        rosie_str_append(&s, "AUTO_FACTS:\n");
        uint32_t start = (l->n_facts > 10u) ? (l->n_facts - 10u) : 0u;
        for (uint32_t i = start; i < l->n_facts && s.len + 32u < budget; i++) {
            rosie_str_append_fmt(&s, "  - %.28s=%.64s\n", l->facts[i].key, l->facts[i].value);
        }
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}
