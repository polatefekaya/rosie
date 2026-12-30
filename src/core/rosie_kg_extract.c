/* Pure C17 Automatic Personal Memory Episode & Lightweight Knowledge Graph Extractor. */
#include "core/rosie_kg_extract.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void trim_clause(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!src) return;
    while (*src && (isspace((unsigned char)*src) || *src == ':' || *src == '-')) src++;
    size_t w = 0u;
    for (const char *p = src; *p && w + 1u < cap; p++) {
        if (*p == '.' || *p == '!' || *p == '?' || *p == '\n' || *p == '\r' || *p == ';') break;
        if (*p == ',' && w >= 12u) break;
        out[w++] = *p;
    }
    while (w > 0u && (isspace((unsigned char)out[w - 1u]) || out[w - 1u] == '"' || out[w - 1u] == '\'')) {
        w--;
    }
    out[w] = '\0';
}

/* Case-insensitive substring search returning pointer in original `haystack` (ASCII/UTF-8 safe). */
static const char *find_ci_ascii(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return NULL;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0u;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nl) {
            bool left_ok = (p == hay) || !isalnum((unsigned char)p[-1]);
            if (left_ok) return p + nl;
        }
    }
    return NULL;
}

typedef struct {
    const char *trigger;
    const char *relation;
    const char *dst_kind;
    const char *fact_cat;
    const char *fact_key;
} DetRule;

static const DetRule k_det_rules[] = {
    { "i work on ",       "works_on",  "project",    "project",    "current_project" },
    { "i am building ",   "builds",    "project",    "project",    "current_project" },
    { "i'm building ",    "builds",    "project",    "project",    "current_project" },
    { "i use ",           "uses",      "tool",       "preference", "preferred_tool"  },
    { "i prefer ",        "prefers",   "preference", "preference", "preference"      },
    { "i live in ",       "lives_in",  "place",      "fact",       "location"        },
    { "my favorite ",     "likes",     "preference", "preference", "favorite"        },
    { "we decided to ",   "decided",   "decision",   "decision",   "decision"        },
    { "kullanıyorum: ",   "uses",      "tool",       "preference", "preferred_tool"  },
    { "tercih ediyorum: ","prefers",   "preference", "preference", "preference"      }
};

bool rosie_kg_extract_deterministic(RosieDb *db,
                                    const RosieAuthzCtx *authz,
                                    const char *source_kind,
                                    const char *source_id,
                                    const char *text,
                                    RosieKgExtractStats *stats_out) {
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!db || !db->handle || !authz || !text || !*text) return false;
    if (authz->incognito || (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) == 0u) return false;

    const char *subject = authz->identity_id[0] ? authz->identity_id : "Owner";
    const char *sk      = (source_kind && *source_kind) ? source_kind : "text";
    const char *sid     = (source_id && *source_id) ? source_id : "";

    RosieKgExtractStats st = {0};
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_det_rules); i++) {
        const char *hit = find_ci_ascii(text, k_det_rules[i].trigger);
        if (!hit) continue;
        char obj[128];
        trim_clause(hit, obj, sizeof(obj));
        if (strlen(obj) < 2u || strlen(obj) > 96u) continue;

        /* Skip interrogatives / negated noise */
        if (rosie_str_contains_ci(obj, "?") || rosie_str_ieq(obj, "nothing") || rosie_str_ieq(obj, "it")) {
            continue;
        }

        if (rosie_memdb_kg_upsert_edge(db, authz, "person", subject,
                                       k_det_rules[i].relation,
                                       k_det_rules[i].dst_kind, obj,
                                       sk, sid, 0.85f)) {
            st.edges_saved++;
        }
        char fkey[64];
        snprintf(fkey, sizeof(fkey), "%s_%zu", k_det_rules[i].fact_key, i);
        if (rosie_memdb_upsert_fact(db, authz, ROSIE_SCOPE_PRIVATE,
                                    k_det_rules[i].fact_cat, fkey, obj,
                                    sk, sid, false)) {
            st.facts_saved++;
        }
    }

    /* Turkish suffix pattern: "<Object> kullanıyorum" / "<City> şehrinde yaşıyorum" */
    const char *tr_use = strstr(text, " kullan\xC4\xB1yorum");
    if (tr_use && tr_use > text) {
        const char *s = tr_use;
        while (s > text && s[-1] != '.' && s[-1] != '\n' && s[-1] != ',') s--;
        while (s < tr_use && isspace((unsigned char)*s)) s++;
        if (strncmp(s, "Ben ", 4) == 0 || strncmp(s, "ben ", 4) == 0) s += 4;
        size_t len = (size_t)(tr_use - s);
        if (len >= 2u && len < 80u) {
            char obj[96];
            memcpy(obj, s, len);
            obj[len] = '\0';
            if (rosie_memdb_kg_upsert_edge(db, authz, "person", subject, "uses",
                                           "tool", obj, sk, sid, 0.85f)) {
                st.edges_saved++;
            }
            if (rosie_memdb_upsert_fact(db, authz, ROSIE_SCOPE_PRIVATE,
                                        "preference", "preferred_tool_tr", obj, sk, sid, false)) {
                st.facts_saved++;
            }
        }
    }

    if (stats_out) *stats_out = st;
    return true;
}

const char *rosie_kg_extract_system_prompt(void) {
    return "Extract durable personal facts, relationships, and a 1-sentence episode summary. "
           "Reply strictly with compact JSON: "
           "{\"episode\":\"...\",\"facts\":[{\"key\":\"...\",\"value\":\"...\",\"category\":\"fact|preference|project\"}],"
           "\"edges\":[{\"src_kind\":\"person|project|tool|org\",\"src\":\"...\",\"rel\":\"uses|builds|works_on|decided|lives_in\","
           "\"dst_kind\":\"person|project|tool|org|place\",\"dst\":\"...\"}]}. "
           "Omit speculative or temporary chit-chat; return empty arrays if nothing durable.";
}

/* Strip `<think>...</think>` and locate the outer JSON object `{ ... }`. */
static const char *locate_json_object(const char *raw) {
    if (!raw) return NULL;
    const char *p = raw;
    const char *end_think = strstr(p, "</think>");
    if (end_think) p = end_think + 8;
    const char *brace = strchr(p, '{');
    return brace;
}

/* Walk a JSON array of objects under `array_key`, invoking a simple slice loop. */
static const char *find_array_start(const char *json, const char *array_key) {
    char pat[64];
    snprintf(pat, sizeof(pat), "\"%s\"", array_key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p = strchr(p + strlen(pat), '[');
    return p ? (p + 1) : NULL;
}

static const char *next_object_slice(const char *cursor, char *obj_out, size_t cap) {
    if (!cursor || !obj_out || cap < 4u) return NULL;
    const char *p = cursor;
    while (*p && *p != '{' && *p != ']') p++;
    if (*p != '{') return NULL;
    const char *start = p;
    int depth = 0;
    bool in_str = false;
    while (*p) {
        if (*p == '"' && (p == start || p[-1] != '\\')) in_str = !in_str;
        else if (!in_str) {
            if (*p == '{') depth++;
            else if (*p == '}') {
                depth--;
                if (depth == 0) {
                    size_t len = (size_t)(p - start + 1);
                    if (len >= cap) len = cap - 1u;
                    memcpy(obj_out, start, len);
                    obj_out[len] = '\0';
                    return p + 1;
                }
            }
        }
        p++;
    }
    return NULL;
}

bool rosie_kg_apply_llm_json(RosieDb *db,
                             const RosieAuthzCtx *authz,
                             const char *source_kind,
                             const char *source_id,
                             const char *raw_llm_output,
                             RosieKgExtractStats *stats_out) {
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!db || !db->handle || !authz || !raw_llm_output) return false;
    if (authz->incognito || (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) == 0u) return false;

    const char *json = locate_json_object(raw_llm_output);
    if (!json) return false;

    const char *sk  = (source_kind && *source_kind) ? source_kind : "llm";
    const char *sid = (source_id && *source_id) ? source_id : "";
    RosieKgExtractStats st = {0};

    /* 1. Optional episode summary */
    char ep[320] = "";
    if (rosie_json_get_str(json, "episode", ep, sizeof(ep)) && strlen(ep) >= 8u) {
        if (rosie_memdb_add_episode(db, authz, sk, sid, ep)) st.episodes_saved++;
    }

    /* 2. Optional facts[] */
    const char *fa = find_array_start(json, "facts");
    if (fa) {
        char obj[512];
        const char *cur = fa;
        int lim = 0;
        while (lim < 12 && (cur = next_object_slice(cur, obj, sizeof(obj))) != NULL) {
            char k[64] = "", v[256] = "", cat[24] = "";
            if (rosie_json_get_str(obj, "key", k, sizeof(k)) &&
                rosie_json_get_str(obj, "value", v, sizeof(v)) &&
                k[0] && v[0]) {
                (void)rosie_json_get_str(obj, "category", cat, sizeof(cat));
                if (rosie_memdb_upsert_fact(db, authz, ROSIE_SCOPE_PRIVATE,
                                            cat[0] ? cat : "fact", k, v, sk, sid, false)) {
                    st.facts_saved++;
                }
            }
            lim++;
        }
    }

    /* 3. Optional edges[] */
    const char *ea = find_array_start(json, "edges");
    if (ea) {
        char obj[512];
        const char *cur = ea;
        int lim = 0;
        while (lim < 16 && (cur = next_object_slice(cur, obj, sizeof(obj))) != NULL) {
            char skind[24] = "", src[96] = "", rel[48] = "", dkind[24] = "", dst[96] = "";
            if (rosie_json_get_str(obj, "src", src, sizeof(src)) &&
                rosie_json_get_str(obj, "rel", rel, sizeof(rel)) &&
                rosie_json_get_str(obj, "dst", dst, sizeof(dst)) &&
                src[0] && rel[0] && dst[0]) {
                (void)rosie_json_get_str(obj, "src_kind", skind, sizeof(skind));
                (void)rosie_json_get_str(obj, "dst_kind", dkind, sizeof(dkind));
                if (rosie_memdb_kg_upsert_edge(db, authz,
                                               skind[0] ? skind : "entity", src,
                                               rel,
                                               dkind[0] ? dkind : "entity", dst,
                                               sk, sid, 0.90f)) {
                    st.edges_saved++;
                }
            }
            lim++;
        }
    }

    if (stats_out) *stats_out = st;
    return (st.facts_saved + st.edges_saved + st.episodes_saved) > 0u;
}

bool rosie_kg_extract_from_meeting(RosieDb *db,
                                   const RosieAuthzCtx *authz,
                                   const RosieMeetingRecord *rec,
                                   RosieKgLlmFn llm_opt,
                                   void *llm_ctx,
                                   RosieKgExtractStats *stats_out) {
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!db || !db->handle || !authz || !rec || !rec->id || !*rec->id) return false;
    if (authz->incognito || (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) == 0u) return false;

    RosieKgExtractStats st = {0};
    const char *mtitle = (rec->title && *rec->title) ? rec->title : rec->id;

    /* 1. Record structured meeting episode */
    char ep_sum[320];
    if (rec->summary_md && *rec->summary_md) {
        char clean[220];
        rosie_strlcpy(clean, rec->summary_md, sizeof(clean));
        for (char *p = clean; *p; p++) if (*p == '\n' || *p == '\r') *p = ' ';
        snprintf(ep_sum, sizeof(ep_sum), "Meeting '%s': %s", mtitle, clean);
    } else {
        snprintf(ep_sum, sizeof(ep_sum), "Meeting '%s' (%zu turns)", mtitle, rec->segments.len);
    }
    if (rosie_memdb_add_episode(db, authz, "meeting", rec->id, ep_sum)) st.episodes_saved++;

    /* 2. Action-item owner -> task KG edges (deterministic, 100% factual!) */
    RosieMeetingTask tasks[24];
    size_t nt = rosie_meeting_parse_actions(rec, tasks, 24u);
    for (size_t i = 0u; i < nt; i++) {
        const char *own = tasks[i].owner[0] ? tasks[i].owner
                        : (authz->identity_id[0] ? authz->identity_id : "Owner");
        if (tasks[i].text[0]) {
            char tname[96];
            rosie_strlcpy(tname, tasks[i].text, sizeof(tname));
            if (rosie_memdb_kg_upsert_edge(db, authz, "person", own, "owns_task",
                                           "task", tname, "meeting", rec->id, 0.95f)) {
                st.edges_saved++;
            }
        }
    }

    /* 3. Distinct named speakers -> participated_in -> meeting */
    char seen_spks[8][64];
    size_t n_seen = 0u;
    for (size_t i = 0u; i < rec->segments.len && n_seen < 8u; i++) {
        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)rec->segments.items[i];
        if (!seg || !seg->speaker || !*seg->speaker) continue;
        if (rosie_str_ieq(seg->speaker, "Other") || strncmp(seg->speaker, "Speaker ", 8) == 0) continue;
        bool dup = false;
        for (size_t j = 0u; j < n_seen; j++) {
            if (rosie_str_ieq(seen_spks[j], seg->speaker)) { dup = true; break; }
        }
        if (dup) continue;
        rosie_strlcpy(seen_spks[n_seen++], seg->speaker, sizeof(seen_spks[0]));
        if (rosie_memdb_kg_upsert_edge(db, authz, "person", seg->speaker, "participated_in",
                                       "meeting", mtitle, "meeting", rec->id, 0.95f)) {
            st.edges_saved++;
        }
    }

    /* 4. Optional LLM JSON extraction over meeting summary + notes */
    if (llm_opt && ((rec->summary_md && *rec->summary_md) || rec->notes.len > 0u)) {
        char usr[2048];
        snprintf(usr, sizeof(usr), "Meeting title: %s\nSummary:\n%.1400s",
                 mtitle, rec->summary_md ? rec->summary_md : "");
        char raw_json[2048] = "";
        if (llm_opt(llm_ctx, rosie_kg_extract_system_prompt(), usr, raw_json, sizeof(raw_json))) {
            RosieKgExtractStats lst = {0};
            if (rosie_kg_apply_llm_json(db, authz, "meeting", rec->id, raw_json, &lst)) {
                st.facts_saved    += lst.facts_saved;
                st.edges_saved    += lst.edges_saved;
                st.episodes_saved += lst.episodes_saved;
            }
        }
    }

    if (stats_out) *stats_out = st;
    return true;
}

bool rosie_kg_extract_from_chat(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                const char *session_id,
                                const char *user_text,
                                const char *assistant_text_opt,
                                RosieKgLlmFn llm_opt,
                                void *llm_ctx,
                                RosieKgExtractStats *stats_out) {
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!db || !db->handle || !authz || !user_text || !*user_text) return false;
    if (authz->incognito || (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) == 0u) return false;

    RosieKgExtractStats st = {0};
    (void)rosie_kg_extract_deterministic(db, authz, "chat", session_id, user_text, &st);

    if (llm_opt && strlen(user_text) >= 16u) {
        char usr[1536];
        snprintf(usr, sizeof(usr), "User: %.900s\nAssistant: %.400s",
                 user_text, assistant_text_opt ? assistant_text_opt : "");
        char raw_json[2048] = "";
        if (llm_opt(llm_ctx, rosie_kg_extract_system_prompt(), usr, raw_json, sizeof(raw_json))) {
            RosieKgExtractStats lst = {0};
            if (rosie_kg_apply_llm_json(db, authz, "chat", session_id, raw_json, &lst)) {
                st.facts_saved    += lst.facts_saved;
                st.edges_saved    += lst.edges_saved;
                st.episodes_saved += lst.episodes_saved;
            }
        }
    }
    if (stats_out) *stats_out = st;
    return true;
}
