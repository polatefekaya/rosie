/* Pure C17 Semantic Markdown Skills Engine Implementation (`src/core/rosie_skills.c`). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_skills.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <unistd.h>
#endif

static const char *const k_skill_author_sys_prompt =
    "You write clean, portable Rosie Skill Markdown files for a cross-platform desktop agent.\n"
    "CRITICAL RULES (NON-DETERMINISTIC DESKTOP PRINCIPLE):\n"
    "- NEVER hardcode screen pixel coordinates (x, y) or monitor resolutions.\n"
    "- NEVER hardcode workspace numbers (e.g. 'workspace 1') unless the user explicitly demanded one.\n"
    "- NEVER lock to a specific browser/terminal brand unless explicitly requested; use adaptive intent ('focus the matching window', 'open URL in active browser', 'locate the text input field').\n"
    "- Turn variable user inputs (search terms, messages, app names, URLs) into `{slot}` placeholders like `{message}`, `{query}`, `{app}`.\n"
    "- Output ONLY the raw Markdown skill starting with `---` YAML frontmatter (no surrounding code fences, no commentary).\n"
    "Required format:\n"
    "---\n"
    "name: <Short Human Name>\n"
    "triggers:\n"
    "  - <natural trigger phrase with optional {slot}>\n"
    "  - <optional second trigger phrasing>\n"
    "description: <One crisp sentence explaining what this skill does>\n"
    "enabled: true\n"
    "---\n\n"
    "## Intent\n"
    "<1-2 sentences describing the goal>\n\n"
    "## Adaptive Steps\n"
    "1. <adaptive step using intent, never fixed coordinates>\n"
    "2. ...\n\n"
    "## Preferences\n"
    "- <concise user preference or guardrail>\n";

const char *rosie_skills_author_system_prompt(void) {
    return k_skill_author_sys_prompt;
}

char *rosie_skills_default_dir(void) {
    char *cfg = rosie_user_config_dir();
    if (!cfg) return NULL;
    char *rdir = rosie_fs_join(cfg, "rosie");
    free(cfg);
    if (!rdir) return NULL;
    char *dir = rosie_fs_join(rdir, "skills");
    free(rdir);
    return dir;
}

void rosie_skills_slugify(const char *name, char *slug_out, size_t cap) {
    if (!slug_out || cap == 0u) return;
    slug_out[0] = '\0';
    if (!name || !*name) {
        rosie_strlcpy(slug_out, "custom-skill", cap);
        return;
    }
    size_t w = 0u;
    bool prev_dash = true;
    for (const char *p = name; *p && w + 1u < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c)) {
            slug_out[w++] = (char)tolower(c);
            prev_dash = false;
        } else if (!prev_dash) {
            slug_out[w++] = '-';
            prev_dash = true;
        }
    }
    while (w > 0u && slug_out[w - 1u] == '-') w--;
    slug_out[w] = '\0';
    if (w == 0u) rosie_strlcpy(slug_out, "custom-skill", cap);
}

static void strip_quotes_inplace(char *s) {
    if (!s) return;
    rosie_str_trim_inplace(s);
    size_t n = strlen(s);
    if (n >= 2u && ((s[0] == '"' && s[n - 1u] == '"') || (s[0] == '\'' && s[n - 1u] == '\''))) {
        memmove(s, s + 1, n - 2u);
        s[n - 2u] = '\0';
        rosie_str_trim_inplace(s);
    }
}

bool rosie_skills_parse_md(const char *md_text, const char *slug_hint,
                           const char *path_hint, RosieSkill *out) {
    if (!md_text || !out) return false;
    memset(out, 0, sizeof(*out));
    out->enabled = true;
    if (slug_hint && *slug_hint) rosie_strlcpy(out->slug, slug_hint, sizeof(out->slug));
    if (path_hint && *path_hint) rosie_strlcpy(out->path, path_hint, sizeof(out->path));

    /* Skip leading BOM, whitespace, or accidental ```markdown fence */
    const char *p = md_text;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (*p && isspace((unsigned char)*p)) p++;
    if (strncmp(p, "```", 3) == 0) {
        const char *nl = strchr(p, '\n');
        if (nl) p = nl + 1;
        while (*p && isspace((unsigned char)*p)) p++;
    }

    const char *body_start = p;
    if (strncmp(p, "---", 3) == 0 && (p[3] == '\n' || p[3] == '\r' || p[3] == ' ')) {
        const char *nl = strchr(p, '\n');
        if (!nl) return false;
        p = nl + 1;

        bool in_triggers = false;
        while (*p) {
            const char *eol = strchr(p, '\n');
            size_t len = eol ? (size_t)(eol - p) : strlen(p);
            char line[256];
            if (len >= sizeof(line)) len = sizeof(line) - 1u;
            memcpy(line, p, len);
            line[len] = '\0';
            if (len > 0u && line[len - 1u] == '\r') line[len - 1u] = '\0';

            const char *next_p = eol ? (eol + 1) : (p + strlen(p));

            char trimmed[256];
            rosie_strlcpy(trimmed, line, sizeof(trimmed));
            rosie_str_trim_inplace(trimmed);

            if (strcmp(trimmed, "---") == 0) {
                body_start = next_p;
                break;
            }
            if (trimmed[0] == '\0' || trimmed[0] == '#') {
                p = next_p;
                continue;
            }

            if (in_triggers && trimmed[0] == '-' && (trimmed[1] == ' ' || trimmed[1] == '\t')) {
                if (out->n_triggers < ROSIE_SKILL_MAX_TRIGGERS) {
                    char tv[96];
                    rosie_strlcpy(tv, trimmed + 1, sizeof(tv));
                    strip_quotes_inplace(tv);
                    if (tv[0]) rosie_strlcpy(out->triggers[out->n_triggers++], tv, sizeof(out->triggers[0]));
                }
                p = next_p;
                continue;
            }

            char *colon = strchr(trimmed, ':');
            if (colon) {
                in_triggers = false;
                *colon = '\0';
                char key[48];
                char val[220];
                rosie_strlcpy(key, trimmed, sizeof(key));
                rosie_strlcpy(val, colon + 1, sizeof(val));
                rosie_str_trim_inplace(key);
                strip_quotes_inplace(val);

                if (rosie_str_ieq(key, "name")) {
                    rosie_strlcpy(out->name, val, sizeof(out->name));
                } else if (rosie_str_ieq(key, "description")) {
                    rosie_strlcpy(out->description, val, sizeof(out->description));
                } else if (rosie_str_ieq(key, "enabled")) {
                    out->enabled = !(rosie_str_ieq(val, "false") || strcmp(val, "0") == 0 || rosie_str_ieq(val, "no"));
                } else if (rosie_str_ieq(key, "triggers")) {
                    in_triggers = true;
                    /* Support inline YAML list: triggers: ["ask {app} {msg}", "tell {app} {msg}"] */
                    if (val[0] == '[') {
                        char *q = val + 1;
                        char *rb = strrchr(q, ']');
                        if (rb) *rb = '\0';
                        while (*q && out->n_triggers < ROSIE_SKILL_MAX_TRIGGERS) {
                            char *comma = strchr(q, ',');
                            if (comma) *comma = '\0';
                            strip_quotes_inplace(q);
                            if (*q) rosie_strlcpy(out->triggers[out->n_triggers++], q, sizeof(out->triggers[0]));
                            if (!comma) break;
                            q = comma + 1;
                        }
                        in_triggers = false;
                    } else if (val[0]) {
                        if (out->n_triggers < ROSIE_SKILL_MAX_TRIGGERS) {
                            rosie_strlcpy(out->triggers[out->n_triggers++], val, sizeof(out->triggers[0]));
                        }
                        in_triggers = false;
                    }
                }
            }
            p = next_p;
        }
    }

    while (*body_start && (*body_start == '\r' || *body_start == '\n')) body_start++;
    rosie_strlcpy(out->body, body_start, sizeof(out->body));

    /* Strip trailing markdown fence if an LLM wrapped the output in ``` */
    char *fence = strstr(out->body, "\n```");
    if (fence) *fence = '\0';
    rosie_str_trim_inplace(out->body);

    if (!out->name[0]) {
        if (out->slug[0]) rosie_strlcpy(out->name, out->slug, sizeof(out->name));
        else return false;
    }
    if (!out->slug[0]) {
        rosie_skills_slugify(out->name, out->slug, sizeof(out->slug));
    }
    return out->body[0] != '\0' || out->description[0] != '\0' || out->n_triggers > 0u;
}

size_t rosie_skills_format_md(const RosieSkill *skill, char *out, size_t out_cap) {
    if (!skill || !out || out_cap == 0u) return 0u;
    RosieStr s;
    rosie_str_init(&s, 1024);
    rosie_str_append(&s, "---\n");
    rosie_str_append_fmt(&s, "name: %s\n", skill->name[0] ? skill->name : skill->slug);
    if (skill->n_triggers > 0u) {
        rosie_str_append(&s, "triggers:\n");
        for (uint32_t i = 0u; i < skill->n_triggers && i < ROSIE_SKILL_MAX_TRIGGERS; i++) {
            rosie_str_append_fmt(&s, "  - %s\n", skill->triggers[i]);
        }
    }
    if (skill->description[0]) {
        rosie_str_append_fmt(&s, "description: %s\n", skill->description);
    }
    rosie_str_append_fmt(&s, "enabled: %s\n", skill->enabled ? "true" : "false");
    rosie_str_append(&s, "---\n\n");
    if (skill->body[0]) {
        rosie_str_append(&s, skill->body);
        rosie_str_append(&s, "\n");
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t len = strlen(out);
    rosie_str_clear(&s);
    return len;
}

bool rosie_skills_save_file(const RosieSkill *skill) {
    if (!skill || !skill->path[0]) return false;
    char *slash = strrchr((char *)skill->path, '/');
#ifdef _WIN32
    char *bslash = strrchr((char *)skill->path, '\\');
    if (bslash && (!slash || bslash > slash)) slash = bslash;
#endif
    if (slash) {
        char parent[512];
        size_t plen = (size_t)(slash - skill->path);
        if (plen > 0u && plen < sizeof(parent)) {
            memcpy(parent, skill->path, plen);
            parent[plen] = '\0';
            (void)rosie_fs_mkdir_p(parent);
        }
    }
    char buf[4096];
    size_t n = rosie_skills_format_md(skill, buf, sizeof(buf));
    if (n == 0u) return false;
    return rosie_fs_write_atomic(skill->path, buf, n);
}

bool rosie_skills_set_enabled(const char *path, bool enabled) {
    if (!path || !*path) return false;
    size_t len = 0u;
    char *raw = rosie_fs_read_file(path, &len);
    if (!raw) return false;
    RosieSkill sk;
    bool ok = rosie_skills_parse_md(raw, NULL, path, &sk);
    free(raw);
    if (!ok) return false;
    sk.enabled = enabled;
    return rosie_skills_save_file(&sk);
}

bool rosie_skills_delete(const char *path) {
    if (!path || !*path) return false;
    return remove(path) == 0;
}

static int cmp_skill_slug(const void *a, const void *b) {
    const RosieSkill *sa = (const RosieSkill *)a;
    const RosieSkill *sb = (const RosieSkill *)b;
    return strcmp(sa->slug, sb->slug);
}

uint32_t rosie_skills_load_dir(RosieSkillStore *store, const char *dir) {
    if (!store) return 0u;
    memset(store, 0, sizeof(*store));
    if (!dir || !*dir) return 0u;

#ifdef _WIN32
    char pat[540];
    snprintf(pat, sizeof(pat), "%s\\*.md", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0u;
    do {
        if (store->count >= ROSIE_SKILLS_MAX) break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        size_t fnlen = strlen(fd.cFileName);
        if (fnlen <= 3u || !rosie_str_ieq(fd.cFileName + fnlen - 3u, ".md")) continue;
        char slug[64];
        size_t sl = fnlen - 3u;
        if (sl >= sizeof(slug)) sl = sizeof(slug) - 1u;
        memcpy(slug, fd.cFileName, sl);
        slug[sl] = '\0';
        char *fp = rosie_fs_join(dir, fd.cFileName);
        if (!fp) continue;
        char *raw = rosie_fs_read_file(fp, NULL);
        if (raw) {
            RosieSkill sk;
            if (rosie_skills_parse_md(raw, slug, fp, &sk)) {
                store->items[store->count++] = sk;
            }
            free(raw);
        }
        free(fp);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return 0u;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && store->count < ROSIE_SKILLS_MAX) {
        size_t fnlen = strlen(ent->d_name);
        if (fnlen <= 3u || !rosie_str_ieq(ent->d_name + fnlen - 3u, ".md")) continue;
        char slug[64];
        size_t sl = fnlen - 3u;
        if (sl >= sizeof(slug)) sl = sizeof(slug) - 1u;
        memcpy(slug, ent->d_name, sl);
        slug[sl] = '\0';
        char *fp = rosie_fs_join(dir, ent->d_name);
        if (!fp) continue;
        char *raw = rosie_fs_read_file(fp, NULL);
        if (raw) {
            RosieSkill sk;
            if (rosie_skills_parse_md(raw, slug, fp, &sk)) {
                store->items[store->count++] = sk;
            }
            free(raw);
        }
        free(fp);
    }
    closedir(d);
#endif

    if (store->count > 1u) {
        qsort(store->items, store->count, sizeof(store->items[0]), cmp_skill_slug);
    }
    return store->count;
}

/* Normalize a spoken string or trigger pattern into clean lowercase space-separated words.
 * Keeps `{slot}` braces intact when `keep_braces` is true.
 */
static void normalize_match_str(const char *src, bool keep_braces, char *dst, size_t cap) {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src) return;
    size_t w = 0u;
    bool prev_sp = true;
    for (const char *p = src; *p && w + 1u < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c) || (keep_braces && (c == '{' || c == '}' || c == '_'))) {
            dst[w++] = (char)tolower(c);
            prev_sp = false;
        } else if (c >= 0x80u) {
            dst[w++] = (char)c;
            prev_sp = false;
        } else if (!prev_sp) {
            dst[w++] = ' ';
            prev_sp = true;
        }
    }
    while (w > 0u && dst[w - 1u] == ' ') w--;
    dst[w] = '\0';
}

/* Match pattern tokens (e.g. ["ask", "{app}", "{message}"]) against goal tokens.
 * Single non-final `{slot}` captures 1..2 words (smallest greedy match aligning with next literal);
 * final `{slot}` captures the remaining spoken phrase verbatim from the original string!
 */
static bool match_trigger_pattern(const char *pattern, const char *spoken_orig,
                                  RosieSkillSlot slots_out[ROSIE_SKILL_MAX_SLOTS],
                                  uint32_t *n_slots_out) {
    *n_slots_out = 0u;
    char pnorm[128], gnorm[512];
    normalize_match_str(pattern, true, pnorm, sizeof(pnorm));
    normalize_match_str(spoken_orig, false, gnorm, sizeof(gnorm));
    if (!pnorm[0] || !gnorm[0]) return false;

    /* Strip optional conversational lead-ins ("hey rosie ", "rosie ", "agent ", "please ") */
    const char *gp = gnorm;
    static const char *const kLeads[] = { "hey rosie ", "rosie ", "agent ", "please ", "can you " };
    bool stripped = true;
    while (stripped) {
        stripped = false;
        for (size_t i = 0; i < sizeof(kLeads) / sizeof(kLeads[0]); i++) {
            size_t ll = strlen(kLeads[i]);
            if (strncmp(gp, kLeads[i], ll) == 0) {
                gp += ll;
                stripped = true;
            }
        }
    }

    /* Split pattern and goal into words */
    char pbuf[128], gbuf[512];
    rosie_strlcpy(pbuf, pnorm, sizeof(pbuf));
    rosie_strlcpy(gbuf, gp, sizeof(gbuf));

    const char *pw[24];
    size_t np = 0u;
    for (char *s = pbuf; *s && np < 24u; ) {
        while (*s == ' ') s++;
        if (!*s) break;
        pw[np++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = '\0';
    }

    const char *gw[96];
    size_t ng = 0u;
    for (char *s = gbuf; *s && ng < 96u; ) {
        while (*s == ' ') s++;
        if (!*s) break;
        gw[ng++] = s;
        while (*s && *s != ' ') s++;
        if (*s) *s++ = '\0';
    }
    if (np == 0u || ng < np) return false;

    size_t gi = 0u;
    uint32_t ns = 0u;
    for (size_t pi = 0u; pi < np; pi++) {
        size_t plen = strlen(pw[pi]);
        bool is_slot = (plen >= 3u && pw[pi][0] == '{' && pw[pi][plen - 1u] == '}');
        if (!is_slot) {
            if (gi >= ng || strcmp(pw[pi], gw[gi]) != 0) return false;
            gi++;
            continue;
        }
        if (gi >= ng) return false;

        char skey[32];
        size_t kl = plen - 2u;
        if (kl >= sizeof(skey)) kl = sizeof(skey) - 1u;
        memcpy(skey, pw[pi] + 1, kl);
        skey[kl] = '\0';

        /* Determine how many goal words belong to this slot */
        size_t end_gi = ng;
        if (pi + 1u < np) {
            size_t nlen = strlen(pw[pi + 1u]);
            bool next_is_slot = (nlen >= 3u && pw[pi + 1u][0] == '{' && pw[pi + 1u][nlen - 1u] == '}');
            if (next_is_slot) {
                /* Two adjacent slots (e.g. `ask {app} {message}`): first slot takes 1 word! */
                end_gi = gi + 1u;
            } else {
                /* Scan forward for the next literal anchor word */
                size_t found = ng;
                for (size_t scan = gi + 1u; scan < ng; scan++) {
                    if (strcmp(gw[scan], pw[pi + 1u]) == 0) { found = scan; break; }
                }
                if (found == ng) return false;
                end_gi = found;
            }
        }

        if (ns < ROSIE_SKILL_MAX_SLOTS) {
            rosie_strlcpy(slots_out[ns].key, skey, sizeof(slots_out[ns].key));
            RosieStr val;
            rosie_str_init(&val, 128);
            for (size_t j = gi; j < end_gi; j++) {
                if (j > gi) rosie_str_append_char(&val, ' ');
                rosie_str_append(&val, gw[j]);
            }
            rosie_strlcpy(slots_out[ns].value, val.data ? val.data : "", sizeof(slots_out[ns].value));
            rosie_str_clear(&val);
            ns++;
        }
        gi = end_gi;
    }

    if (gi != ng) return false;
    *n_slots_out = ns;
    return true;
}

bool rosie_skills_match_trigger(const RosieSkillStore *store,
                                const char            *spoken_goal,
                                RosieSkillMatch       *match_out) {
    if (!store || !spoken_goal || !*spoken_goal || !match_out) return false;
    memset(match_out, 0, sizeof(*match_out));

    for (uint32_t i = 0u; i < store->count; i++) {
        const RosieSkill *sk = &store->items[i];
        if (!sk->enabled) continue;
        for (uint32_t t = 0u; t < sk->n_triggers; t++) {
            RosieSkillSlot slots[ROSIE_SKILL_MAX_SLOTS];
            uint32_t ns = 0u;
            if (match_trigger_pattern(sk->triggers[t], spoken_goal, slots, &ns)) {
                match_out->matched   = true;
                match_out->skill_idx = i;
                match_out->n_slots   = ns;
                for (uint32_t k = 0u; k < ns; k++) match_out->slots[k] = slots[k];
                rosie_strlcpy(match_out->matched_trigger, sk->triggers[t], sizeof(match_out->matched_trigger));
                return true;
            }
        }
    }
    return false;
}

size_t rosie_skills_render_playbook(const RosieSkill      *skill,
                                    const RosieSkillMatch *match_opt,
                                    char                  *out,
                                    size_t                 out_cap) {
    if (!skill || !out || out_cap == 0u) return 0u;
    RosieStr s;
    rosie_str_init(&s, 1024);
    rosie_str_append_fmt(&s, "SKILL: %s\n", skill->name);
    if (match_opt && match_opt->n_slots > 0u) {
        rosie_str_append(&s, "SLOTS:");
        for (uint32_t i = 0u; i < match_opt->n_slots; i++) {
            rosie_str_append_fmt(&s, " %s=\"%s\"", match_opt->slots[i].key, match_opt->slots[i].value);
        }
        rosie_str_append_char(&s, '\n');
    }

    /* Substitute `{key}` placeholders in skill->body with matched slot values */
    const char *p = skill->body;
    while (*p) {
        if (*p == '{' && match_opt && match_opt->n_slots > 0u) {
            const char *close = strchr(p + 1, '}');
            if (close && (size_t)(close - (p + 1)) < 32u) {
                char k[32];
                size_t kl = (size_t)(close - (p + 1));
                memcpy(k, p + 1, kl);
                k[kl] = '\0';
                bool replaced = false;
                for (uint32_t i = 0u; i < match_opt->n_slots; i++) {
                    if (rosie_str_ieq(match_opt->slots[i].key, k)) {
                        rosie_str_append(&s, match_opt->slots[i].value);
                        replaced = true;
                        break;
                    }
                }
                if (replaced) {
                    p = close + 1;
                    continue;
                }
            }
        }
        rosie_str_append_char(&s, *p++);
    }

    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t len = strlen(out);
    rosie_str_clear(&s);
    return len;
}

size_t rosie_skills_format_catalog(const RosieSkillStore *store, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!store || store->count == 0u) return 0u;

    RosieStr s;
    rosie_str_init(&s, 512);
    for (uint32_t i = 0u; i < store->count; i++) {
        const RosieSkill *sk = &store->items[i];
        if (!sk->enabled) continue;
        rosie_str_append_fmt(&s, "- %s (%s): %s\n",
                             sk->slug, sk->name,
                             sk->description[0] ? sk->description : "Reusable adaptive workflow");
    }
    rosie_strlcpy(out, s.data ? s.data : "", out_cap);
    size_t len = strlen(out);
    rosie_str_clear(&s);
    return len;
}

const RosieSkill *rosie_skills_find(const RosieSkillStore *store, const char *query) {
    if (!store || !query || !*query) return NULL;
    char qnorm[96];
    normalize_match_str(query, false, qnorm, sizeof(qnorm));
    if (!qnorm[0]) return NULL;

    /* Exact slug or name first */
    for (uint32_t i = 0u; i < store->count; i++) {
        char sn[96], nn[96];
        normalize_match_str(store->items[i].slug, false, sn, sizeof(sn));
        normalize_match_str(store->items[i].name, false, nn, sizeof(nn));
        if (strcmp(sn, qnorm) == 0 || strcmp(nn, qnorm) == 0) return &store->items[i];
    }
    /* Substring fallback */
    for (uint32_t i = 0u; i < store->count; i++) {
        char sn[96], nn[96];
        normalize_match_str(store->items[i].slug, false, sn, sizeof(sn));
        normalize_match_str(store->items[i].name, false, nn, sizeof(nn));
        if (strstr(nn, qnorm) || strstr(sn, qnorm) || strstr(qnorm, nn)) return &store->items[i];
    }
    return NULL;
}

void rosie_skills_build_distill_prompt(const char *last_goal,
                                       const char *last_trail_summary,
                                       const char *user_name_and_triggers,
                                       char       *user_prompt_out,
                                       size_t      out_cap) {
    if (!user_prompt_out || out_cap == 0u) return;
    snprintf(user_prompt_out, out_cap,
             "Create a generalized, coordinate-free, workspace-free Rosie Skill Markdown file.\n"
             "LAST_MISSION_GOAL: %s\n"
             "LAST_MISSION_STEPS: %s\n"
             "USER_REQUESTED_NAME_AND_TRIGGERS: %s\n"
             "Generalize variable parts into {slots} (like {message}, {query}, {app}) and output ONLY the Markdown skill file.",
             (last_goal && *last_goal) ? last_goal : "(user described from scratch)",
             (last_trail_summary && *last_trail_summary) ? last_trail_summary : "(none)",
             (user_name_and_triggers && *user_name_and_triggers) ? user_name_and_triggers : "Auto-name it cleanly");
}

void rosie_skills_build_refine_prompt(const RosieSkill *existing,
                                      const char       *user_refinement,
                                      char             *user_prompt_out,
                                      size_t            out_cap) {
    if (!existing || !user_prompt_out || out_cap == 0u) return;
    char cur_md[2600];
    rosie_skills_format_md(existing, cur_md, sizeof(cur_md));
    snprintf(user_prompt_out, out_cap,
             "Update this existing Rosie Skill Markdown file based on the user's requested refinement.\n"
             "Preserve its adaptive, coordinate-free, workspace-free nature.\n\n"
             "CURRENT_SKILL:\n%s\n\n"
             "USER_REFINEMENT: %s\n\n"
             "Output ONLY the complete updated Markdown skill file starting with `---`.",
             cur_md,
             (user_refinement && *user_refinement) ? user_refinement : "Make it clearer and more adaptive.");
}
