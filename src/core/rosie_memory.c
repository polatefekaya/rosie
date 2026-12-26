/* Pure C17 Persistent Cross-Session User Memory (`RosieUserMemory`). */
#include "core/rosie_memory.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static void normalize_mem_key(const char *raw, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!raw) return;
    size_t w = 0u;
    bool prev_sep = true;
    for (const unsigned char *p = (const unsigned char *)raw; *p && w + 1u < cap; p++) {
        if (isalnum(*p)) {
            out[w++] = (char)tolower(*p);
            prev_sep = false;
        } else if (!prev_sep && (*p == ' ' || *p == '_' || *p == '-' || *p == '.' || *p == '/')) {
            out[w++] = '_';
            prev_sep = true;
        }
    }
    while (w > 0u && out[w - 1u] == '_') w--;
    out[w] = '\0';
}

static void mem_append_json_escaped(RosieStr *s, const char *txt) {
    rosie_str_append_char(s, '"');
    if (txt) {
        for (const char *p = txt; *p; p++) {
            if (*p == '"' || *p == '\\') {
                rosie_str_append_char(s, '\\');
                rosie_str_append_char(s, *p);
            } else if (*p == '\n' || *p == '\r' || *p == '\t') {
                rosie_str_append_char(s, ' ');
            } else if ((unsigned char)*p >= 0x20u) {
                rosie_str_append_char(s, *p);
            }
        }
    }
    rosie_str_append_char(s, '"');
}

static bool mem_extract_json_str(const char *line, const char *field, char *out, size_t cap) {
    if (!line || !field || !out || cap == 0u) return false;
    out[0] = '\0';
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char *p = strstr(line, pat);
    if (!p) return false;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    if (*p != '"') return false;
    p++;
    size_t n = 0u;
    while (*p && *p != '"' && n + 1u < cap) {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n' || *p == 'r' || *p == 't') out[n++] = ' ';
            else out[n++] = *p;
        } else {
            out[n++] = *p;
        }
        p++;
    }
    out[n] = '\0';
    rosie_str_trim_inplace(out);
    return n > 0u;
}

static int64_t mem_extract_json_i64(const char *line, const char *field) {
    if (!line || !field) return 0;
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", field);
    const char *p = strstr(line, pat);
    if (!p) return 0;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == ':') p++;
    return (int64_t)strtoll(p, NULL, 10);
}

void rosie_usermem_init(RosieUserMemory *m, const char *path) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    if (path && *path) {
        rosie_strlcpy(m->path, path, sizeof(m->path));
    }
}

bool rosie_usermem_load(RosieUserMemory *m) {
    if (!m || !m->path[0]) return false;
    char *raw = rosie_fs_read_file(m->path, NULL);
    if (!raw) return false;
    m->count = 0u;

    const char *p = raw;
    while (*p && m->count < ROSIE_USERMEM_MAX_ENTRIES) {
        const char *eol = strchr(p, '\n');
        size_t len = eol ? (size_t)(eol - p) : strlen(p);
        if (len > 2u && len < 1024u) {
            char line[1024];
            memcpy(line, p, len);
            line[len] = '\0';
            RosieUserMemEntry e;
            memset(&e, 0, sizeof(e));
            if (mem_extract_json_str(line, "k", e.key, sizeof(e.key)) &&
                mem_extract_json_str(line, "v", e.value, sizeof(e.value))) {
                if (!mem_extract_json_str(line, "c", e.category, sizeof(e.category))) {
                    rosie_strlcpy(e.category, "fact", sizeof(e.category));
                }
                e.updated_s = mem_extract_json_i64(line, "t");
                m->entries[m->count++] = e;
            }
        }
        if (!eol) break;
        p = eol + 1;
    }
    free(raw);
    return true;
}

bool rosie_usermem_save(const RosieUserMemory *m) {
    if (!m || !m->path[0]) return false;
    RosieStr s;
    rosie_str_init(&s, 1024u);
    for (uint32_t i = 0u; i < m->count; i++) {
        const RosieUserMemEntry *e = &m->entries[i];
        if (!e->key[0] || !e->value[0]) continue;
        rosie_str_append(&s, "{\"k\":");
        mem_append_json_escaped(&s, e->key);
        rosie_str_append(&s, ",\"v\":");
        mem_append_json_escaped(&s, e->value);
        rosie_str_append(&s, ",\"c\":");
        mem_append_json_escaped(&s, e->category[0] ? e->category : "fact");
        rosie_str_append_fmt(&s, ",\"t\":%lld}\n", (long long)e->updated_s);
    }
    const char *data = s.data ? s.data : "";
    bool ok = rosie_fs_write_atomic(m->path, data, strlen(data));
    rosie_str_clear(&s);
    return ok;
}

bool rosie_usermem_upsert(RosieUserMemory *m, const char *key, const char *value,
                          const char *category) {
    if (!m || !key || !*key || !value || !*value) return false;
    char norm_k[ROSIE_USERMEM_KEY_CAP];
    normalize_mem_key(key, norm_k, sizeof(norm_k));
    if (!norm_k[0]) return false;

    char clean_v[ROSIE_USERMEM_VAL_CAP];
    rosie_strlcpy(clean_v, value, sizeof(clean_v));
    rosie_str_trim_inplace(clean_v);
    if (!clean_v[0]) return false;

    const char *cat = (category && *category) ? category : "fact";
    int64_t now_s = (int64_t)time(NULL);

    for (uint32_t i = 0u; i < m->count; i++) {
        if (strcmp(m->entries[i].key, norm_k) == 0) {
            rosie_strlcpy(m->entries[i].value, clean_v, sizeof(m->entries[i].value));
            rosie_strlcpy(m->entries[i].category, cat, sizeof(m->entries[i].category));
            m->entries[i].updated_s = now_s;
            return true;
        }
    }

    if (m->count >= ROSIE_USERMEM_MAX_ENTRIES) {
        /* Evict oldest entry (FIFO ring) so memory stays bounded cleanly */
        memmove(&m->entries[0], &m->entries[1],
                (ROSIE_USERMEM_MAX_ENTRIES - 1u) * sizeof(RosieUserMemEntry));
        m->count = ROSIE_USERMEM_MAX_ENTRIES - 1u;
    }

    RosieUserMemEntry *dst = &m->entries[m->count++];
    memset(dst, 0, sizeof(*dst));
    rosie_strlcpy(dst->key, norm_k, sizeof(dst->key));
    rosie_strlcpy(dst->value, clean_v, sizeof(dst->value));
    rosie_strlcpy(dst->category, cat, sizeof(dst->category));
    dst->updated_s = now_s;
    return true;
}

bool rosie_usermem_remember_note(RosieUserMemory *m, const char *note) {
    if (!m || !note || !*note) return false;
    char buf[256];
    rosie_strlcpy(buf, note, sizeof(buf));
    rosie_str_trim_inplace(buf);
    if (!buf[0]) return false;

    char *eq = strchr(buf, '=');
    if (eq && eq > buf && eq[1] != '\0') {
        *eq = '\0';
        char *k = buf;
        char *v = eq + 1;
        rosie_str_trim_inplace(k);
        rosie_str_trim_inplace(v);
        if (k[0] && v[0]) {
            return rosie_usermem_upsert(m, k, v, "preference");
        }
    }

    /* Freeform sentence: derive compact normalized key from first 32 chars so repeats deduplicate */
    char auto_k[36];
    rosie_strlcpy(auto_k, buf, sizeof(auto_k));
    return rosie_usermem_upsert(m, auto_k, buf, "fact");
}

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    char *hl = rosie_utf8_tolower(hay);
    char *nl = rosie_utf8_tolower(needle);
    bool hit = (hl && nl && strstr(hl, nl) != NULL);
    free(hl);
    free(nl);
    return hit;
}

uint32_t rosie_usermem_forget(RosieUserMemory *m, const char *query) {
    if (!m || !query || !*query || m->count == 0u) return 0u;
    char qclean[128];
    rosie_strlcpy(qclean, query, sizeof(qclean));
    rosie_str_trim_inplace(qclean);
    if (!qclean[0]) return 0u;

    uint32_t removed = 0u;
    uint32_t dst = 0u;
    for (uint32_t i = 0u; i < m->count; i++) {
        if (str_contains_ci(m->entries[i].key, qclean) ||
            str_contains_ci(m->entries[i].value, qclean)) {
            removed++;
            continue;
        }
        if (dst != i) m->entries[dst] = m->entries[i];
        dst++;
    }
    m->count = dst;
    return removed;
}

size_t rosie_usermem_format_prompt(const RosieUserMemory *m, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!m || m->count == 0u) return 0u;

    RosieStr s;
    rosie_str_init(&s, 512u);
    rosie_str_append(&s, "USER_MEMORY:\n");
    const size_t max_chars = (out_cap > 440u) ? 440u : (out_cap - 1u);

    /* Prefer newest facts first (tail of ring) while keeping chronological order in output */
    uint32_t start = 0u;
    size_t est = 14u;
    for (uint32_t rev = m->count; rev > 0u; rev--) {
        const RosieUserMemEntry *e = &m->entries[rev - 1u];
        size_t need = strlen(e->key) + strlen(e->value) + 10u;
        if (est + need > max_chars && rev < m->count) {
            start = rev;
            break;
        }
        est += need;
    }

    for (uint32_t i = start; i < m->count; i++) {
        const RosieUserMemEntry *e = &m->entries[i];
        rosie_str_append_fmt(&s, "  - %s: %s\n", e->key, e->value);
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&s);
    return written;
}
