/* Pure C17 Meeting Session Store, Crash-Safe JSONL + Obsidian Markdown, Vault Search & Prompts. */
#ifndef _WIN32
#  ifndef _POSIX_C_SOURCE
#    define _POSIX_C_SOURCE 200809L
#  endif
#endif
#include "rosie_meeting.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* =========================================================================
 * Built-in Structured Summary Templates
 * ========================================================================= */

typedef struct {
    const char *name;
    const char *label;
    const char *guidance;
} BuiltinTemplate;

static const BuiltinTemplate kBuiltinTemplates[] = {
    {
        "general", "General",
        "Summarize the conversation cleanly into:\n"
        "1. Key Takeaways (3-6 crisp bullet points)\n"
        "2. Decisions Made\n"
        "3. Open Questions"
    },
    {
        "engineering", "Engineering",
        "Summarize as a senior software engineer into:\n"
        "1. Architecture & Technical Decisions (preserve exact APIs, libraries, filenames, metrics)\n"
        "2. Bugs / Blockers & Root Causes"
    },
    {
        "standup", "Standup",
        "Summarize as a tight daily standup:\n"
        "1. Completed\n"
        "2. In Progress / Next\n"
        "3. Blockers"
    },
    {
        "one_on_one", "1-on-1",
        "Summarize as a supportive 1-on-1 check-in:\n"
        "1. Topics Discussed & Feedback\n"
        "2. Growth / Goals"
    },
    {
        "client", "Client Call",
        "Summarize as a crisp client call recap suitable to share externally:\n"
        "1. Executive Summary\n"
        "2. Requirements & Scope Agreed\n"
        "3. Timeline & Deliverables"
    },
    {
        "lecture", "Lecture",
        "Summarize as structured study notes (ideal for lectures, podcasts, and YouTube videos):\n"
        "1. Core Concepts & Definitions\n"
        "2. Key Insights & Examples"
    },
};

size_t rosie_meeting_builtin_template_count(void) {
    return ROSIE_ARRAY_LEN(kBuiltinTemplates);
}

const char *rosie_meeting_builtin_template_name(size_t idx) {
    return idx < ROSIE_ARRAY_LEN(kBuiltinTemplates) ? kBuiltinTemplates[idx].name : "general";
}

const char *rosie_meeting_builtin_template_label(size_t idx) {
    return idx < ROSIE_ARRAY_LEN(kBuiltinTemplates) ? kBuiltinTemplates[idx].label : "General";
}

static const char *resolve_template_guidance(const RosieConfig *cfg, const char *name) {
    if (cfg && name && *name) {
        char *low = rosie_utf8_tolower(name);
        const char *custom = low ? (const char *)rosie_map_get(&cfg->meeting_templates, low) : NULL;
        free(low);
        if (custom && *custom) return custom;
    }
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kBuiltinTemplates); i++) {
        if (name && rosie_str_ieq(kBuiltinTemplates[i].name, name)) {
            return kBuiltinTemplates[i].guidance;
        }
    }
    return kBuiltinTemplates[0].guidance;
}

/* =========================================================================
 * Lifecycle & Paths
 * ========================================================================= */

static void segment_free(void *ptr) {
    RosieMeetingSegment *s = (RosieMeetingSegment *)ptr;
    if (!s) return;
    free(s->speaker);
    free(s->text);
    free(s);
}

static void note_free(void *ptr) {
    RosieMeetingNote *n = (RosieMeetingNote *)ptr;
    if (!n) return;
    free(n->text);
    free(n);
}

static void bookmark_free(void *ptr) {
    RosieMeetingBookmark *b = (RosieMeetingBookmark *)ptr;
    if (!b) return;
    free(b->image_rel);
    free(b->caption);
    free(b);
}

static void qa_free(void *ptr) {
    RosieMeetingQa *q = (RosieMeetingQa *)ptr;
    if (!q) return;
    free(q->question);
    free(q->answer);
    free(q);
}

void rosie_meeting_record_init(RosieMeetingRecord *r) {
    if (!r) return;
    memset(r, 0, sizeof(*r));
    rosie_vec_init(&r->segments, segment_free);
    rosie_vec_init(&r->notes, note_free);
    rosie_vec_init(&r->bookmarks, bookmark_free);
    rosie_vec_init(&r->qas, qa_free);
}

void rosie_meeting_record_clear(RosieMeetingRecord *r) {
    if (!r) return;
    free(r->id);
    free(r->title);
    free(r->template_name);
    free(r->audio_rel);
    free(r->summary_md);
    free(r->action_items_md);
    rosie_vec_clear(&r->segments);
    rosie_vec_clear(&r->notes);
    rosie_vec_clear(&r->bookmarks);
    rosie_vec_clear(&r->qas);
    memset(r, 0, sizeof(*r));
}

void rosie_meeting_record_free(void *ptr) {
    RosieMeetingRecord *r = (RosieMeetingRecord *)ptr;
    if (!r) return;
    rosie_meeting_record_clear(r);
    free(r);
}

char *rosie_meeting_vault_dir(const RosieConfig *cfg) {
    if (cfg && cfg->meeting_export_dir && *cfg->meeting_export_dir) {
        if (cfg->meeting_export_dir[0] == '~' &&
            (cfg->meeting_export_dir[1] == '/' || cfg->meeting_export_dir[1] == '\0')) {
            const char *home = rosie_env("HOME");
            if (!home) home = rosie_env("USERPROFILE");
            if (home) {
                return rosie_asprintf("%s%s", home, cfg->meeting_export_dir + 1);
            }
        }
        return rosie_strdup(cfg->meeting_export_dir);
    }
    char *data = rosie_user_data_dir();
    char *dir = rosie_fs_join3(data, "rosie", "meetings");
    free(data);
#ifndef _WIN32
    if (dir) {
        (void)rosie_fs_mkdir_p(dir);
        (void)chmod(dir, (mode_t)0700);
    }
#endif
    return dir;
}

static bool is_safe_meeting_id(const char *id) {
    if (!id || !*id) return false;
    size_t len = strlen(id);
    if (len == 0u || len >= 128u) return false;
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)id[i];
        if (!(isalnum(c) || c == '_' || c == '-')) return false;
    }
    return true;
}

static bool is_safe_vault_rel_path(const char *rel) {
    if (!rel || !*rel) return false;
    if (rel[0] == '/' || rel[0] == '\\') return false;
    if (isalpha((unsigned char)rel[0]) && rel[1] == ':') return false;
    if (strstr(rel, "..") != NULL) return false;
    for (const char *p = rel; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (c < 0x20u || c == '\\') return false;
    }
    return true;
}

char *rosie_meeting_md_path(const char *vault_dir, const char *id) {
    if (!vault_dir || !is_safe_meeting_id(id)) return NULL;
    char *name = rosie_asprintf("%s.md", id);
    char *full = rosie_fs_join(vault_dir, name);
    free(name);
    return full;
}

char *rosie_meeting_jsonl_path(const char *vault_dir, const char *id) {
    if (!vault_dir || !is_safe_meeting_id(id)) return NULL;
    char *name = rosie_asprintf("%s.jsonl", id);
    char *full = rosie_fs_join(vault_dir, name);
    free(name);
    return full;
}

char *rosie_meeting_audio_path(const char *vault_dir, const RosieMeetingRecord *r) {
    if (!vault_dir || !r || !is_safe_vault_rel_path(r->audio_rel)) return NULL;
    return rosie_fs_join(vault_dir, r->audio_rel);
}

void rosie_meeting_fmt_time(int64_t ms, char *buf, size_t cap) {
    if (!buf || cap == 0) return;
    if (ms < 0) ms = 0;
    int64_t total_s = ms / 1000;
    int64_t h = total_s / 3600;
    int64_t m = (total_s % 3600) / 60;
    int64_t s = total_s % 60;
    if (h > 0) {
        snprintf(buf, cap, "%lld:%02lld:%02lld", (long long)h, (long long)m, (long long)s);
    } else {
        snprintf(buf, cap, "%02lld:%02lld", (long long)m, (long long)s);
    }
}

/* =========================================================================
 * Crash-Safe Append-Only JSONL + Obsidian Markdown Writer
 * ========================================================================= */

static void append_json_str(RosieStr *s, const char *raw) {
    rosie_str_append_char(s, '"');
    rosie_json_append_escaped(s, raw ? raw : "");
    rosie_str_append_char(s, '"');
}

static bool append_jsonl_line(const char *vault_dir, const char *id, const char *line) {
    if (!vault_dir || !id || !line) return false;
    rosie_fs_mkdir_p(vault_dir);
    char *path = rosie_meeting_jsonl_path(vault_dir, id);
    if (!path) return false;
    FILE *fp = NULL;
#ifndef _WIN32
    {
        int oflags = O_WRONLY | O_CREAT | O_APPEND;
#  ifdef O_NOFOLLOW
        oflags |= O_NOFOLLOW;
#  endif
#  ifdef O_CLOEXEC
        oflags |= O_CLOEXEC;
#  endif
        int fd = -1;
        do { fd = open(path, oflags, (mode_t)0600); } while (fd < 0 && errno == EINTR);
        if (fd >= 0) {
            (void)fchmod(fd, (mode_t)0600);
            fp = fdopen(fd, "ab");
            if (!fp) close(fd);
        }
    }
#else
    fp = fopen(path, "ab");
#endif
    free(path);
    if (!fp) return false;
    size_t len = strlen(line);
    bool ok = (fwrite(line, 1, len, fp) == len && fputc('\n', fp) != EOF);
    fflush(fp);
    fclose(fp);
    return ok;
}

typedef struct {
    char  *norm;
    size_t start_off;
    size_t end_off;
} OverlapTok;

static size_t split_overlap_tokens(const char *s, OverlapTok *out, size_t max_tok) {
    if (!s || !out || max_tok == 0u) return 0u;
    size_t n = 0u;
    const char *p = s;
    while (*p && n < max_tok) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *ws = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        const char *we = p;

        /* Normalize UTF-8 lowercase alphanumeric core of token (strips punctuation). */
        char *raw = rosie_strndup(ws, (size_t)(we - ws));
        char *low = raw ? rosie_utf8_tolower(raw) : NULL;
        free(raw);
        if (!low) continue;

        RosieStr norm;
        rosie_str_init(&norm, strlen(low) + 4u);
        const char *q = low;
        uint32_t cp = 0u;
        while ((cp = rosie_utf8_next(&q)) != 0u) {
            if (rosie_unichar_is_alnum(cp)) rosie_str_append_utf8(&norm, cp);
        }
        free(low);

        char *nt = rosie_str_take(&norm);
        if (nt && nt[0]) {
            out[n].norm      = nt;
            out[n].start_off = (size_t)(ws - s);
            out[n].end_off   = (size_t)(we - s);
            n++;
        } else {
            free(nt);
        }
    }
    return n;
}

/* H-13: Deduplicate 1..12 repeated boundary words caused by 1.2 s chunker pre-roll. */
char *rosie_meeting_strip_overlap_prefix(
    const char *prev_text,
    const char *next_text,
    bool        temporal_overlap
) {
    if (!next_text) return rosie_strdup("");
    if (!prev_text || !*prev_text || !*next_text) return rosie_strdup(next_text);

    OverlapTok prev_toks[128];
    OverlapTok next_toks[128];
    size_t np = split_overlap_tokens(prev_text, prev_toks, ROSIE_ARRAY_LEN(prev_toks));
    size_t nn = split_overlap_tokens(next_text, next_toks, ROSIE_ARRAY_LEN(next_toks));

    size_t max_k = 12u;
    if (np < max_k) max_k = np;
    if (nn < max_k) max_k = nn;

    size_t best_k = 0u;
    for (size_t k = max_k; k >= 1u; k--) {
        if (k == 1u) {
            /* Single-word dedup requires genuine temporal overlap AND a >= 4-byte word
             * so intentional short replies ("Yes. Yes.") are never stripped. */
            if (!temporal_overlap || strlen(next_toks[0].norm) < 4u) break;
        }
        bool match = true;
        for (size_t i = 0u; i < k; i++) {
            if (strcmp(prev_toks[np - k + i].norm, next_toks[i].norm) != 0) {
                match = false;
                break;
            }
        }
        if (match) {
            best_k = k;
            break;
        }
    }

    char *result = NULL;
    if (best_k == 0u) {
        result = rosie_strdup(next_text);
    } else if (best_k >= nn) {
        result = rosie_strdup("");
    } else {
        const char *rem = next_text + next_toks[best_k - 1u].end_off;
        while (*rem && (isspace((unsigned char)*rem) || *rem == ',' || *rem == ';' || *rem == '-')) {
            rem++;
        }
        result = rosie_strdup(rem);
    }

    for (size_t i = 0u; i < np; i++) free(prev_toks[i].norm);
    for (size_t i = 0u; i < nn; i++) free(next_toks[i].norm);
    return result;
}

bool rosie_meeting_create(
    const char             *vault_dir,
    RosieMeetingCaptureMode capture_mode,
    const char             *template_name,
    bool                    archive_audio,
    RosieMeetingRecord     *out
) {
    if (!vault_dir || !out) return false;
    rosie_fs_mkdir_p(vault_dir);
    rosie_meeting_record_clear(out);
    rosie_meeting_record_init(out);

    time_t now = (time_t)rosie_time_wall_secs();
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &now);
#else
    localtime_r(&now, &tm_buf);
#endif
    char id_base[48];
    strftime(id_base, sizeof(id_base), "%Y-%m-%d_%H-%M-%S", &tm_buf);

    /* Ensure uniqueness if two meetings start within the same second (e.g. unit tests) */
    char *id = rosie_strdup(id_base);
    for (int suffix = 1; suffix < 100; suffix++) {
        char *probe = rosie_meeting_jsonl_path(vault_dir, id);
        bool exists = probe && rosie_fs_exists(probe);
        free(probe);
        if (!exists) break;
        free(id);
        id = rosie_asprintf("%s_%02d", id_base, suffix);
    }

    char title_buf[64];
    strftime(title_buf, sizeof(title_buf), "Meeting %Y-%m-%d %H:%M", &tm_buf);

    out->id            = id;
    out->title         = rosie_strdup(title_buf);
    out->created_ts    = (int64_t)now;
    out->duration_ms   = 0;
    out->template_name = rosie_strdup((template_name && *template_name) ? template_name : "general");
    out->capture_mode  = capture_mode;
    out->audio_rel     = archive_audio ? rosie_asprintf("%s.vma", out->id) : NULL;

    RosieStr line;
    rosie_str_init(&line, 256);
    rosie_str_append(&line, "{\"type\":\"meta\",\"id\":");
    append_json_str(&line, out->id);
    rosie_str_append(&line, ",\"title\":");
    append_json_str(&line, out->title);
    rosie_str_append_fmt(&line, ",\"ts\":%lld,\"capture\":", (long long)out->created_ts);
    append_json_str(&line, rosie_meeting_capture_name(out->capture_mode));
    rosie_str_append(&line, ",\"template\":");
    append_json_str(&line, out->template_name);
    if (out->audio_rel) {
        rosie_str_append(&line, ",\"audio\":");
        append_json_str(&line, out->audio_rel);
    }
    rosie_str_append_char(&line, '}');

    bool ok = append_jsonl_line(vault_dir, out->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, out);
    return ok;
}

bool rosie_meeting_append_segment(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    int64_t             duration_ms,
    const char         *speaker,
    const char         *text
) {
    if (!vault_dir || !r || !r->id || !text || !*text) return false;

    const char *eff_speaker = (speaker && *speaker) ? speaker : "Other";
    int64_t eff_off = offset_ms < 0 ? 0 : offset_ms;
    int64_t eff_dur = duration_ms < 0 ? 0 : duration_ms;

    /* H-13: Deduplicate repeated boundary words against the immediately preceding same-speaker
     * segment when chunks overlap (1.2 s pre-roll) or abut cleanly (< 2.5 s gap). */
    char *deduped = NULL;
    const char *use_text = text;
    if (r->segments.len > 0u) {
        const RosieMeetingSegment *prev = NULL;
        for (size_t i = r->segments.len; i > 0u; i--) {
            const RosieMeetingSegment *cand = (const RosieMeetingSegment *)r->segments.items[i - 1u];
            if (!cand || !cand->text || !cand->speaker) continue;
            if (rosie_str_ieq(cand->speaker, eff_speaker)) {
                prev = cand;
                break;
            }
            if (r->segments.len - i >= 2u) break;
        }
        if (prev) {
            int64_t prev_end = prev->offset_ms + prev->duration_ms;
            bool temporal_overlap = (eff_off < prev_end + 300);
            bool adjacent = (eff_off >= prev->offset_ms - 500 && eff_off <= prev_end + 2500);
            if (adjacent) {
                deduped = rosie_meeting_strip_overlap_prefix(prev->text, text, temporal_overlap);
                if (deduped) {
                    rosie_str_trim_inplace(deduped);
                    if (!deduped[0]) {
                        free(deduped);
                        return true; /* Entire chunk was duplicate overlap pre-roll */
                    }
                    use_text = deduped;
                }
            }
        }
    }

    RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1, sizeof(RosieMeetingSegment));
    if (!seg) { free(deduped); return false; }
    seg->offset_ms   = eff_off;
    seg->duration_ms = eff_dur;
    seg->speaker     = rosie_strdup(eff_speaker);
    seg->text        = deduped ? deduped : rosie_strdup(use_text);
    rosie_vec_push(&r->segments, seg);
    if (seg->offset_ms + seg->duration_ms > r->duration_ms) {
        r->duration_ms = seg->offset_ms + seg->duration_ms;
    }

    RosieStr line;
    rosie_str_init(&line, strlen(seg->text) + 128);
    rosie_str_append_fmt(&line, "{\"type\":\"seg\",\"ms\":%lld,\"dur\":%lld,\"speaker\":",
                         (long long)seg->offset_ms, (long long)seg->duration_ms);
    append_json_str(&line, seg->speaker);
    rosie_str_append(&line, ",\"text\":");
    append_json_str(&line, seg->text);
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}


bool rosie_meeting_append_note(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *text
) {
    if (!vault_dir || !r || !r->id || !text || !*text) return false;
    RosieMeetingNote *n = (RosieMeetingNote *)calloc(1, sizeof(RosieMeetingNote));
    if (!n) return false;
    n->offset_ms = offset_ms < 0 ? 0 : offset_ms;
    n->text      = rosie_strdup(text);
    rosie_vec_push(&r->notes, n);
    if (n->offset_ms > r->duration_ms) r->duration_ms = n->offset_ms;

    RosieStr line;
    rosie_str_init(&line, strlen(text) + 96);
    rosie_str_append_fmt(&line, "{\"type\":\"note\",\"ms\":%lld,\"text\":", (long long)n->offset_ms);
    append_json_str(&line, n->text);
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}


bool rosie_meeting_append_bookmark(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *image_rel,
    const char         *caption
) {
    if (!vault_dir || !r || !r->id) return false;
    RosieMeetingBookmark *b = (RosieMeetingBookmark *)calloc(1, sizeof(RosieMeetingBookmark));
    if (!b) return false;
    b->offset_ms = offset_ms < 0 ? 0 : offset_ms;
    b->image_rel = (image_rel && *image_rel) ? rosie_strdup(image_rel) : NULL;
    b->caption   = rosie_strdup((caption && *caption) ? caption : "Slide / screen highlight");
    rosie_vec_push(&r->bookmarks, b);
    if (b->offset_ms > r->duration_ms) r->duration_ms = b->offset_ms;

    RosieStr line;
    rosie_str_init(&line, 256);
    rosie_str_append_fmt(&line, "{\"type\":\"bookmark\",\"ms\":%lld", (long long)b->offset_ms);
    if (b->image_rel) {
        rosie_str_append(&line, ",\"image\":");
        append_json_str(&line, b->image_rel);
    }
    rosie_str_append(&line, ",\"caption\":");
    append_json_str(&line, b->caption);
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}


bool rosie_meeting_set_summary(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    const char         *template_name,
    const char         *title,
    const char         *summary_md,
    const char         *action_items_md
) {
    if (!vault_dir || !r || !r->id) return false;
    if (template_name && *template_name) {
        free(r->template_name);
        r->template_name = rosie_strdup(template_name);
    }
    if (title && *title) {
        free(r->title);
        r->title = rosie_strdup(title);
    }
    free(r->summary_md);
    r->summary_md = (summary_md && *summary_md) ? rosie_strdup(summary_md) : NULL;
    free(r->action_items_md);
    r->action_items_md = (action_items_md && *action_items_md) ? rosie_strdup(action_items_md) : NULL;

    RosieStr line;
    rosie_str_init(&line, 512);
    rosie_str_append(&line, "{\"type\":\"summary\",\"template\":");
    append_json_str(&line, r->template_name ? r->template_name : "general");
    rosie_str_append(&line, ",\"title\":");
    append_json_str(&line, r->title ? r->title : "");
    rosie_str_append_fmt(&line, ",\"dur\":%lld", (long long)r->duration_ms);
    if (r->summary_md) {
        rosie_str_append(&line, ",\"summary\":");
        append_json_str(&line, r->summary_md);
    }
    if (r->action_items_md) {
        rosie_str_append(&line, ",\"actions\":");
        append_json_str(&line, r->action_items_md);
    }
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}

bool rosie_meeting_append_qa(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *question,
    const char         *answer
) {
    if (!vault_dir || !r || !r->id || !answer || !*answer) return false;
    RosieMeetingQa *q = (RosieMeetingQa *)calloc(1, sizeof(RosieMeetingQa));
    if (!q) return false;
    q->offset_ms = offset_ms < 0 ? 0 : offset_ms;
    q->question  = rosie_strdup((question && *question) ? question : "What did I miss?");
    q->answer    = rosie_strdup(answer);
    rosie_vec_push(&r->qas, q);

    RosieStr line;
    rosie_str_init(&line, strlen(answer) + 160);
    rosie_str_append_fmt(&line, "{\"type\":\"qa\",\"ms\":%lld,\"q\":", (long long)q->offset_ms);
    append_json_str(&line, q->question);
    rosie_str_append(&line, ",\"a\":");
    append_json_str(&line, q->answer);
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}

static bool ascii_strncaseeq(const char *a, const char *b, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        if (!a[i] || !b[i]) return false;
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) return false;
    }
    return true;
}

static bool speaker_name_matches_rename(const char *speaker, const char *old_name) {
    if (!speaker || !old_name || !*old_name) return false;
    if (rosie_str_ieq(speaker, old_name)) return true;
    size_t olen = strlen(old_name);
    size_t slen = strlen(speaker);
    if (slen == olen + 1u && speaker[olen] == '?' && ascii_strncaseeq(speaker, old_name, olen)) {
        return true;
    }
    return false;
}

static bool action_line_is_real_task(const char *sp, size_t len) {
    if (!sp || len < 5u) return false;
    if (strncmp(sp, "- [", 3) != 0 ||
        (sp[3] != ' ' && sp[3] != 'x' && sp[3] != 'X') ||
        sp[4] != ']') {
        return false;
    }
    const char *body = sp + 5;
    size_t blen = len - 5u;
    while (blen > 0u && (*body == ' ' || *body == '\t')) { body++; blen--; }

    const char *colon = memchr(body, ':', blen < 42u ? blen : 42u);
    if (colon && colon > body) {
        size_t olen = (size_t)(colon - body);
        bool ok_owner = true;
        for (size_t i = 0u; i < olen; i++) {
            if (body[i] == '.' || body[i] == ',' || body[i] == '?') { ok_owner = false; break; }
        }
        if (ok_owner) {
            body = colon + 1;
            blen = (size_t)((sp + len) - body);
            while (blen > 0u && (*body == ' ' || *body == '\t')) { body++; blen--; }
        }
    }
    char txt[256];
    size_t tcpy = (blen < sizeof(txt) - 1u) ? blen : (sizeof(txt) - 1u);
    memcpy(txt, body, tcpy);
    txt[tcpy] = '\0';
    rosie_str_trim_inplace(txt);
    if (!txt[0] ||
        rosie_str_ieq(txt, "none") ||
        rosie_str_ieq(txt, "n/a") ||
        rosie_str_ieq(txt, "none.") ||
        rosie_str_ieq(txt, "none mentioned") ||
        rosie_str_ieq(txt, "none mentioned.")) {
        return false;
    }
    return true;
}

static char *replace_speaker_text_alloc(const char *src, const char *old_name, const char *new_name) {
    if (!src || !old_name || !*old_name || !new_name) return src ? rosie_strdup(src) : NULL;
    size_t olen = strlen(old_name);
    RosieStr out;
    rosie_str_init(&out, strlen(src) + 64);
    const char *p = src;
    while (*p) {
        if (ascii_strncaseeq(p, old_name, olen)) {
            bool left_ok = (p == src || !isalnum((unsigned char)p[-1]));
            size_t consume = olen;
            if (p[olen] == '?' && !isalnum((unsigned char)p[olen + 1u])) {
                consume = olen + 1u;
            }
            bool right_ok = (!isalnum((unsigned char)p[consume]));
            if (left_ok && right_ok) {
                rosie_str_append(&out, new_name);
                p += consume;
                continue;
            }
        }
        rosie_str_append_char(&out, *p++);
    }
    return rosie_str_take(&out);
}

size_t rosie_meeting_rename_speaker(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    const char         *old_name,
    const char         *new_name
) {
    if (!vault_dir || !r || !r->id || !old_name || !*old_name || !new_name || !*new_name) return 0u;
    size_t updated = 0u;
    for (size_t i = 0u; i < r->segments.len; i++) {
        RosieMeetingSegment *seg = (RosieMeetingSegment *)r->segments.items[i];
        if (seg && seg->speaker && speaker_name_matches_rename(seg->speaker, old_name)) {
            free(seg->speaker);
            seg->speaker = rosie_strdup(new_name);
            updated++;
        }
    }
    for (size_t i = 0u; i < r->notes.len; i++) {
        RosieMeetingNote *n = (RosieMeetingNote *)r->notes.items[i];
        if (n && n->text && *n->text) {
            char *nn = replace_speaker_text_alloc(n->text, old_name, new_name);
            if (nn) { free(n->text); n->text = nn; }
        }
    }
    if (r->summary_md && *r->summary_md) {
        char *ns = replace_speaker_text_alloc(r->summary_md, old_name, new_name);
        if (ns) { free(r->summary_md); r->summary_md = ns; }
    }
    if (r->action_items_md && *r->action_items_md) {
        char *na = replace_speaker_text_alloc(r->action_items_md, old_name, new_name);
        if (na) { free(r->action_items_md); r->action_items_md = na; }
    }
    if (updated > 0u) {
        RosieStr line;
        rosie_str_init(&line, 160);
        rosie_str_append(&line, "{\"type\":\"rename_speaker\",\"old\":");
        append_json_str(&line, old_name);
        rosie_str_append(&line, ",\"new\":");
        append_json_str(&line, new_name);
        rosie_str_append_char(&line, '}');
        (void)append_jsonl_line(vault_dir, r->id, line.data);
        rosie_str_clear(&line);
        (void)rosie_meeting_export_markdown(vault_dir, r);
    }
    return updated;
}

bool rosie_meeting_relabel_segment(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    size_t              seg_idx,
    const char         *new_speaker
) {
    if (!vault_dir || !r || !r->id || seg_idx >= r->segments.len || !new_speaker || !*new_speaker) {
        return false;
    }
    RosieMeetingSegment *seg = (RosieMeetingSegment *)r->segments.items[seg_idx];
    if (!seg || (seg->speaker && strcmp(seg->speaker, new_speaker) == 0)) return false;
    free(seg->speaker);
    seg->speaker = rosie_strdup(new_speaker);

    RosieStr line;
    rosie_str_init(&line, 128);
    rosie_str_append_fmt(&line, "{\"type\":\"relabel_seg\",\"idx\":%zu,\"speaker\":", seg_idx);
    append_json_str(&line, new_speaker);
    rosie_str_append_char(&line, '}');
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    return ok;
}

typedef struct {
    int64_t offset_ms;
    size_t  orig_idx;
} RosieSegOrderEntry;

static int cmp_seg_order(const void *a, const void *b) {
    const RosieSegOrderEntry *ea = (const RosieSegOrderEntry *)a;
    const RosieSegOrderEntry *eb = (const RosieSegOrderEntry *)b;
    if (ea->offset_ms < eb->offset_ms) return -1;
    if (ea->offset_ms > eb->offset_ms) return  1;
    return (ea->orig_idx < eb->orig_idx) ? -1 : ((ea->orig_idx > eb->orig_idx) ? 1 : 0);
}

static size_t *build_chronological_seg_order(const RosieMeetingRecord *r) {
    if (!r || r->segments.len == 0u) return NULL;
    RosieSegOrderEntry *ord = (RosieSegOrderEntry *)malloc(r->segments.len * sizeof(RosieSegOrderEntry));
    size_t *out = (size_t *)malloc(r->segments.len * sizeof(size_t));
    if (!ord || !out) { free(ord); free(out); return NULL; }
    for (size_t i = 0u; i < r->segments.len; i++) {
        const RosieMeetingSegment *s = (const RosieMeetingSegment *)r->segments.items[i];
        ord[i].offset_ms = s ? s->offset_ms : 0;
        ord[i].orig_idx  = i;
    }
    qsort(ord, r->segments.len, sizeof(RosieSegOrderEntry), cmp_seg_order);
    for (size_t i = 0u; i < r->segments.len; i++) out[i] = ord[i].orig_idx;
    free(ord);
    return out;
}

bool rosie_meeting_export_markdown(const char *vault_dir, const RosieMeetingRecord *r) {
    if (!vault_dir || !r || !r->id) return false;
    char *md_path = rosie_meeting_md_path(vault_dir, r->id);
    if (!md_path) return false;

    char dur_buf[32];
    rosie_meeting_fmt_time(r->duration_ms, dur_buf, sizeof(dur_buf));
    char date_buf[32];
    time_t ts = (time_t)r->created_ts;
    struct tm tm_buf;
#ifdef _WIN32
    localtime_s(&tm_buf, &ts);
#else
    localtime_r(&ts, &tm_buf);
#endif
    strftime(date_buf, sizeof(date_buf), "%Y-%m-%d %H:%M", &tm_buf);

    RosieStr md;
    rosie_str_init(&md, 4096);
    rosie_str_append_fmt(
        &md,
        "---\n"
        "id: %s\n"
        "date: %s\n"
        "duration: %s\n"
        "template: %s\n"
        "capture: %s\n"
        "tags: [rosie-meeting]\n"
        "---\n\n"
        "# %s\n\n",
        r->id,
        date_buf,
        dur_buf,
        r->template_name ? r->template_name : "general",
        rosie_meeting_capture_name(r->capture_mode),
        (r->title && *r->title) ? r->title : r->id
    );

    if (r->summary_md && *r->summary_md) {
        rosie_str_append(&md, "## Summary\n\n");
        rosie_str_append(&md, r->summary_md);
        rosie_str_append(&md, "\n\n");
    }

    if (r->action_items_md && *r->action_items_md) {
        rosie_str_append(&md, "## Action Items\n\n");
        rosie_str_append(&md, r->action_items_md);
        rosie_str_append(&md, "\n\n");
    }

    if (r->notes.len > 0) {
        rosie_str_append(&md, "## Your Notes\n\n");
        for (size_t i = 0; i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            char tb[24];
            rosie_meeting_fmt_time(n->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&md, "- `[%s]` %s\n", tb, n->text);
        }
        rosie_str_append_char(&md, '\n');
    }

    if (r->bookmarks.len > 0) {
        rosie_str_append(&md, "## ★ Highlights\n\n");
        for (size_t i = 0; i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            char tb[24];
            rosie_meeting_fmt_time(b->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&md, "### `[%s]` Highlight %zu\n\n", tb, i + 1);
            if (b->image_rel && *b->image_rel) {
                rosie_str_append_fmt(&md, "![](%s)\n\n", b->image_rel);
            }
            if (b->caption && *b->caption) {
                rosie_str_append_fmt(&md, "%s\n\n", b->caption);
            }
        }
    }

    if (r->qas.len > 0) {
        rosie_str_append(&md, "## Q&A\n\n");
        for (size_t i = 0; i < r->qas.len; i++) {
            const RosieMeetingQa *q = (const RosieMeetingQa *)r->qas.items[i];
            char tb[24];
            rosie_meeting_fmt_time(q->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&md, "- `[%s]` **Q:** %s\n  - **A:** %s\n",
                                 tb, q->question ? q->question : "", q->answer ? q->answer : "");
        }
        rosie_str_append_char(&md, '\n');
    }

    rosie_str_append(&md, "## Transcript\n\n");
    if (r->segments.len == 0) {
        rosie_str_append(&md, "_No speech segments recorded yet._\n");
    } else {
        size_t *order = build_chronological_seg_order(r);
        for (size_t i = 0; i < r->segments.len; i++) {
            size_t si = order ? order[i] : i;
            const RosieMeetingSegment *s = (const RosieMeetingSegment *)r->segments.items[si];
            char tb[24];
            rosie_meeting_fmt_time(s->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&md, "- `[%s]` **%s:** %s\n", tb, s->speaker, s->text);
        }
        free(order);
    }

    bool ok = rosie_fs_write_atomic(md_path, md.data ? md.data : "", md.len);
    rosie_str_clear(&md);
    free(md_path);
    return ok;
}

/* =========================================================================
 * Vault Loader, Search & Deletion
 * ========================================================================= */

bool rosie_meeting_load(const char *vault_dir, const char *id, RosieMeetingRecord *out) {
    if (!vault_dir || !id || !*id || !out) return false;
    char *path = rosie_meeting_jsonl_path(vault_dir, id);
    if (!path) return false;
    char *contents = rosie_fs_read_file(path, NULL);
    free(path);
    if (!contents) return false;

    rosie_meeting_record_clear(out);
    rosie_meeting_record_init(out);
    out->id = rosie_strdup(id);

    char *cursor = contents;
    while (cursor && *cursor) {
        char *nl = strchr(cursor, '\n');
        if (nl) *nl = '\0';
        char *line = rosie_str_trim_inplace(cursor);
        cursor = nl ? (nl + 1) : NULL;
        if (*line != '{') continue;

        char *type = rosie_json_extract_string(line, "type");
        if (!type) continue;

        if (rosie_str_eq(type, "meta")) {
            char *t = rosie_json_extract_string(line, "title");
            if (t) { free(out->title); out->title = t; }
            int64_t ts = 0;
            if (rosie_json_extract_int64(line, "ts", &ts)) out->created_ts = ts;
            char *cap = rosie_json_extract_string(line, "capture");
            if (cap) { rosie_meeting_capture_parse(cap, &out->capture_mode); free(cap); }
            char *tpl = rosie_json_extract_string(line, "template");
            if (tpl) { free(out->template_name); out->template_name = tpl; }
            char *aud = rosie_json_extract_string(line, "audio");
            if (aud) { free(out->audio_rel); out->audio_rel = aud; }
        } else if (rosie_str_eq(type, "seg")) {
            char *txt = rosie_json_extract_string(line, "text");
            if (txt && *txt) {
                RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1, sizeof(RosieMeetingSegment));
                if (seg) {
                    int64_t ms = 0, dur = 0;
                    rosie_json_extract_int64(line, "ms", &ms);
                    rosie_json_extract_int64(line, "dur", &dur);
                    seg->offset_ms   = ms;
                    seg->duration_ms = dur;
                    seg->speaker     = rosie_json_extract_string(line, "speaker");
                    if (!seg->speaker) seg->speaker = rosie_strdup("Other");
                    seg->text        = txt;
                    rosie_vec_push(&out->segments, seg);
                    if (ms + dur > out->duration_ms) out->duration_ms = ms + dur;
                } else {
                    free(txt);
                }
            } else {
                free(txt);
            }
        } else if (rosie_str_eq(type, "note")) {
            char *txt = rosie_json_extract_string(line, "text");
            if (txt && *txt) {
                RosieMeetingNote *n = (RosieMeetingNote *)calloc(1, sizeof(RosieMeetingNote));
                if (n) {
                    int64_t ms = 0;
                    rosie_json_extract_int64(line, "ms", &ms);
                    n->offset_ms = ms;
                    n->text      = txt;
                    rosie_vec_push(&out->notes, n);
                    if (ms > out->duration_ms) out->duration_ms = ms;
                } else {
                    free(txt);
                }
            } else {
                free(txt);
            }
        } else if (rosie_str_eq(type, "bookmark")) {
            RosieMeetingBookmark *b = (RosieMeetingBookmark *)calloc(1, sizeof(RosieMeetingBookmark));
            if (b) {
                int64_t ms = 0;
                rosie_json_extract_int64(line, "ms", &ms);
                b->offset_ms = ms;
                b->image_rel = rosie_json_extract_string(line, "image");
                b->caption   = rosie_json_extract_string(line, "caption");
                if (!b->caption) b->caption = rosie_strdup("");
                rosie_vec_push(&out->bookmarks, b);
                if (ms > out->duration_ms) out->duration_ms = ms;
            }
        } else if (rosie_str_eq(type, "summary")) {
            char *tpl = rosie_json_extract_string(line, "template");
            if (tpl) { free(out->template_name); out->template_name = tpl; }
            char *t = rosie_json_extract_string(line, "title");
            if (t && *t) { free(out->title); out->title = t; } else free(t);
            int64_t dur = 0;
            if (rosie_json_extract_int64(line, "dur", &dur) && dur > out->duration_ms) {
                out->duration_ms = dur;
            }
            char *sm = rosie_json_extract_string(line, "summary");
            if (sm) { free(out->summary_md); out->summary_md = sm; }
            char *ac = rosie_json_extract_string(line, "actions");
            if (ac) { free(out->action_items_md); out->action_items_md = ac; }
        } else if (rosie_str_eq(type, "qa")) {
            char *a = rosie_json_extract_string(line, "a");
            if (a && *a) {
                RosieMeetingQa *q = (RosieMeetingQa *)calloc(1, sizeof(RosieMeetingQa));
                if (q) {
                    int64_t ms = 0;
                    rosie_json_extract_int64(line, "ms", &ms);
                    q->offset_ms = ms;
                    q->question  = rosie_json_extract_string(line, "q");
                    if (!q->question) q->question = rosie_strdup("Question");
                    q->answer    = a;
                    rosie_vec_push(&out->qas, q);
                } else {
                    free(a);
                }
            } else {
                free(a);
            }
        } else if (rosie_str_eq(type, "rename_speaker")) {
            char *on = rosie_json_extract_string(line, "old");
            char *nn = rosie_json_extract_string(line, "new");
            if (on && *on && nn && *nn) {
                for (size_t i = 0u; i < out->segments.len; i++) {
                    RosieMeetingSegment *seg = (RosieMeetingSegment *)out->segments.items[i];
                    if (seg && seg->speaker && speaker_name_matches_rename(seg->speaker, on)) {
                        free(seg->speaker);
                        seg->speaker = rosie_strdup(nn);
                    }
                }
                for (size_t i = 0u; i < out->notes.len; i++) {
                    RosieMeetingNote *n = (RosieMeetingNote *)out->notes.items[i];
                    if (n && n->text && *n->text) {
                        char *nt = replace_speaker_text_alloc(n->text, on, nn);
                        if (nt) { free(n->text); n->text = nt; }
                    }
                }
                if (out->summary_md) {
                    char *ns = replace_speaker_text_alloc(out->summary_md, on, nn);
                    if (ns) { free(out->summary_md); out->summary_md = ns; }
                }
                if (out->action_items_md) {
                    char *na = replace_speaker_text_alloc(out->action_items_md, on, nn);
                    if (na) { free(out->action_items_md); out->action_items_md = na; }
                }
            }
            free(on);
            free(nn);
        } else if (rosie_str_eq(type, "relabel_seg")) {
            int64_t sidx = -1;
            char *spk = rosie_json_extract_string(line, "speaker");
            if (rosie_json_extract_int64(line, "idx", &sidx) && sidx >= 0 &&
                (size_t)sidx < out->segments.len && spk && *spk) {
                RosieMeetingSegment *seg = (RosieMeetingSegment *)out->segments.items[(size_t)sidx];
                if (seg) { free(seg->speaker); seg->speaker = spk; spk = NULL; }
            }
            free(spk);
        } else if (rosie_str_eq(type, "action_toggle")) {
            int64_t aidx = -1, done_v = 0;
            if (rosie_json_extract_int64(line, "idx", &aidx) && aidx >= 0 &&
                rosie_json_extract_int64(line, "done", &done_v) && out->action_items_md) {
                /* Flip checkbox on the `aidx`-th real (non-placeholder) checkbox line in memory */
                size_t cur_idx = 0u;
                char *p = out->action_items_md;
                while (p && *p) {
                    char *anl = strchr(p, '\n');
                    size_t llen = anl ? (size_t)(anl - p) : strlen(p);
                    while (llen > 0u && (p[llen - 1u] == '\r' || p[llen - 1u] == ' ')) llen--;
                    char *sp = p;
                    while (llen > 0u && (*sp == ' ' || *sp == '\t')) { sp++; llen--; }
                    if (action_line_is_real_task(sp, llen)) {
                        if (cur_idx == (size_t)aidx) {
                            sp[3] = done_v ? 'x' : ' ';
                            break;
                        }
                        cur_idx++;
                    }
                    p = anl ? (anl + 1) : NULL;
                }
            }
        }
        free(type);
    }
    free(contents);

    if (!out->title)         out->title         = rosie_strdup(id);
    if (!out->template_name) out->template_name = rosie_strdup("general");
    return true;
}

static int cmp_meeting_newest(const void *a, const void *b) {
    const RosieMeetingRecord *ra = *(const RosieMeetingRecord *const *)a;
    const RosieMeetingRecord *rb = *(const RosieMeetingRecord *const *)b;
    if (rb->created_ts != ra->created_ts) {
        return (rb->created_ts > ra->created_ts) ? 1 : -1;
    }
    return strcmp(rb->id ? rb->id : "", ra->id ? ra->id : "");
}

void rosie_meeting_vault_list(const char *vault_dir, RosieVec *out_records) {
    if (!vault_dir || !out_records) return;
    rosie_vec_init(out_records, rosie_meeting_record_free);

#ifdef _WIN32
    char *pat = rosie_asprintf("%s\\*.jsonl", vault_dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = pat ? FindFirstFileA(pat, &fd) : INVALID_HANDLE_VALUE;
    free(pat);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            size_t len = strlen(fd.cFileName);
            if (len > 6 && rosie_str_ends_with(fd.cFileName, ".jsonl")) {
                char *id = rosie_strndup(fd.cFileName, len - 6);
                RosieMeetingRecord *r = (RosieMeetingRecord *)calloc(1, sizeof(RosieMeetingRecord));
                if (r && rosie_meeting_load(vault_dir, id, r)) {
                    rosie_vec_push(out_records, r);
                } else {
                    rosie_meeting_record_free(r);
                }
                free(id);
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
#else
    DIR *dp = opendir(vault_dir);
    if (dp) {
        struct dirent *de = NULL;
        while ((de = readdir(dp)) != NULL) {
            size_t len = strlen(de->d_name);
            if (len > 6 && rosie_str_ends_with(de->d_name, ".jsonl")) {
                char *id = rosie_strndup(de->d_name, len - 6);
                RosieMeetingRecord *r = (RosieMeetingRecord *)calloc(1, sizeof(RosieMeetingRecord));
                if (r && rosie_meeting_load(vault_dir, id, r)) {
                    rosie_vec_push(out_records, r);
                } else {
                    rosie_meeting_record_free(r);
                }
                free(id);
            }
        }
        closedir(dp);
    }
#endif

    if (out_records->len > 1) {
        qsort(out_records->items, out_records->len, sizeof(void *), cmp_meeting_newest);
    }
}

static bool haystack_contains_ci(const char *hay, const char *needle_lower) {
    if (!hay || !*hay || !needle_lower || !*needle_lower) return false;
    char *hl = rosie_utf8_tolower(hay);
    bool found = (hl && strstr(hl, needle_lower) != NULL);
    free(hl);
    return found;
}

bool rosie_meeting_matches_query(const RosieMeetingRecord *r, const char *query) {
    if (!r) return false;
    if (!query || !*query) return true;
    char *ql = rosie_utf8_tolower(query);
    if (!ql) return true;
    rosie_str_trim_inplace(ql);
    if (!*ql) { free(ql); return true; }

    /* Every space-separated token must match somewhere in the meeting record */
    bool all_match = true;
    char *p = ql;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        char *tok_start = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        char saved = *p;
        *p = '\0';

        bool hit =
            haystack_contains_ci(r->title, tok_start) ||
            haystack_contains_ci(r->template_name, tok_start) ||
            haystack_contains_ci(r->summary_md, tok_start) ||
            haystack_contains_ci(r->action_items_md, tok_start);
        for (size_t i = 0; !hit && i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            if (haystack_contains_ci(n->text, tok_start)) hit = true;
        }
        for (size_t i = 0; !hit && i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            if (haystack_contains_ci(b->caption, tok_start)) hit = true;
        }
        for (size_t i = 0; !hit && i < r->segments.len; i++) {
            const RosieMeetingSegment *s = (const RosieMeetingSegment *)r->segments.items[i];
            if (haystack_contains_ci(s->text, tok_start) ||
                haystack_contains_ci(s->speaker, tok_start)) {
                hit = true;
            }
        }

        *p = saved;
        if (!hit) {
            all_match = false;
            break;
        }
    }
    free(ql);
    return all_match;
}

bool rosie_meeting_delete(const char *vault_dir, const char *id) {
    if (!vault_dir || !is_safe_meeting_id(id)) return false;
    RosieMeetingRecord rec = {0};
    if (rosie_meeting_load(vault_dir, id, &rec)) {
        if (is_safe_vault_rel_path(rec.audio_rel)) {
            char *ap = rosie_fs_join(vault_dir, rec.audio_rel);
            if (ap) { rosie_fs_unlink(ap); free(ap); }
        }
        for (size_t i = 0; i < rec.bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)rec.bookmarks.items[i];
            if (b && is_safe_vault_rel_path(b->image_rel)) {
                char *ip = rosie_fs_join(vault_dir, b->image_rel);
                if (ip) { rosie_fs_unlink(ip); free(ip); }
            }
        }
        rosie_meeting_record_clear(&rec);
    }
    char *jp = rosie_meeting_jsonl_path(vault_dir, id);
    char *mp = rosie_meeting_md_path(vault_dir, id);
    bool ok = false;
    if (jp) { if (rosie_fs_unlink(jp)) ok = true; free(jp); }
    if (mp) { if (rosie_fs_unlink(mp)) ok = true; free(mp); }
    return ok;
}

/* =========================================================================
 * Pure-C17 Meeting Prompt Builders & Output Parser
 * ========================================================================= */

char *rosie_meeting_build_summary_system(const RosieConfig *cfg, const char *template_name) {
    const char *guidance = resolve_template_guidance(cfg, template_name);
    RosieStr s;
    rosie_str_init(&s, 1024);
    rosie_str_append(
        &s,
        "You are Rosie, a crisp local meeting synthesizer. Never invent facts not present in the transcript.\n"
        "Output format (strict):\n"
        "TITLE: <concise 3-7 word title>\n"
        "SUMMARY:\n"
        "<structured concise Markdown bullets following the template>\n"
        "ACTIONS:\n"
        "- [ ] <Owner>: <action item>\n\n"
        "If there are no concrete action items, write None under ACTIONS. Do NOT repeat Action Items inside SUMMARY.\n\n"
        "Template instructions:\n"
    );
    rosie_str_append(&s, guidance);
    rosie_str_append(
        &s,
        "\n\nIf the user wrote private Quick Notes during the call, treat them as high-priority anchors "
        "and weave their context into the summary and action items. Write in the dominant language of the meeting."
    );
    if (cfg && cfg->vocabulary.len > 0) {
        rosie_str_append(&s, "\nPreferred spellings: ");
        for (size_t i = 0; i < cfg->vocabulary.len && i < 40; i++) {
            if (i > 0) rosie_str_append(&s, ", ");
            rosie_str_append(&s, (const char *)cfg->vocabulary.items[i]);
        }
    }
    return rosie_str_take(&s);
}

char *rosie_meeting_build_summary_user(const RosieMeetingRecord *r) {
    if (!r) return rosie_strdup("");
    RosieStr s;
    rosie_str_init(&s, 4096);

    if (r->notes.len > 0) {
        rosie_str_append(&s, "=== USER QUICK NOTES (HIGH PRIORITY) ===\n");
        for (size_t i = 0; i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            char tb[24];
            rosie_meeting_fmt_time(n->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s\n", tb, n->text);
        }
        rosie_str_append_char(&s, '\n');
    }

    if (r->bookmarks.len > 0) {
        rosie_str_append(&s, "=== VISUAL SLIDE HIGHLIGHTS ===\n");
        for (size_t i = 0; i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            char tb[24];
            rosie_meeting_fmt_time(b->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s\n", tb, b->caption);
        }
        rosie_str_append_char(&s, '\n');
    }

    rosie_str_append(&s, "=== TRANSCRIPT ===\n");
    /* H-13: Keep within ~24 KB (~6K tokens) WITHOUT silently dropping meeting openings!
     * For short/medium meetings (<= 24 KB), include every segment chronologically.
     * For long meetings (> 24 KB), allocate Head (25% opening) + Middle (40% key moments &
     * evenly spaced chronological anchors) + Tail (35% closing decisions/actions). */
    const size_t budget = 24000u;
    size_t nseg = r->segments.len;
    size_t total_all = 0u;
    for (size_t i = 0u; i < nseg; i++) {
        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
        total_all += strlen(seg->text) + 28u;
    }

    if (total_all <= budget || nseg == 0u) {
        for (size_t i = 0u; i < nseg; i++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
            char tb[24];
            rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
        }
    } else {
        bool *sel = (bool *)calloc(nseg, sizeof(bool));
        if (sel) {
            const size_t head_budget = (budget * 25u) / 100u; /* ~6,000 B opening context */
            const size_t tail_budget = (budget * 35u) / 100u; /* ~8,400 B closing wrap-up */
            const size_t mid_budget  = budget - head_budget - tail_budget; /* ~9,600 B middle */

            size_t head_used = 0u;
            size_t head_end = 0u;
            for (size_t i = 0u; i < nseg; i++) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                size_t need = strlen(seg->text) + 28u;
                if (head_used > 0u && head_used + need > head_budget) break;
                sel[i] = true;
                head_used += need;
                head_end = i + 1u;
            }

            size_t tail_used = 0u;
            size_t tail_start = nseg;
            for (size_t i = nseg; i > head_end; i--) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i - 1u];
                size_t need = strlen(seg->text) + 28u;
                if (tail_used > 0u && tail_used + need > tail_budget) break;
                sel[i - 1u] = true;
                tail_used += need;
                tail_start = i - 1u;
            }

            /* Middle pass 1: prioritize high-signal key moments (decisions, deadlines, commitments) */
            size_t mid_used = 0u;
            for (size_t i = head_end; i < tail_start; i++) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                if (!rosie_meeting_detect_key_moment(seg->text)) continue;
                size_t need = strlen(seg->text) + 28u;
                if (mid_used + need > mid_budget) continue;
                sel[i] = true;
                mid_used += need;
            }

            /* Middle pass 2: evenly spaced chronological anchors across remaining middle budget */
            size_t mid_span = (tail_start > head_end) ? (tail_start - head_end) : 0u;
            if (mid_span > 0u && mid_used + 80u < mid_budget) {
                size_t stride = mid_span / 24u;
                if (stride < 1u) stride = 1u;
                for (size_t i = head_end; i < tail_start; i += stride) {
                    if (sel[i]) continue;
                    const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                    size_t need = strlen(seg->text) + 28u;
                    if (mid_used + need > mid_budget) break;
                    sel[i] = true;
                    mid_used += need;
                }
            }

            size_t omitted = 0u;
            for (size_t i = 0u; i < nseg; i++) {
                if (!sel[i]) {
                    omitted++;
                    continue;
                }
                if (omitted > 0u) {
                    rosie_str_append_fmt(&s, "[...%zu middle segments omitted for context length...]\n", omitted);
                    omitted = 0u;
                }
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                char tb[24];
                rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
                rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
            }
            if (omitted > 0u) {
                rosie_str_append_fmt(&s, "[...%zu segments omitted for context length...]\n", omitted);
            }
            free(sel);
        }
    }
    return rosie_str_take(&s);
}

/* Normalize a Markdown/numbered heading line by stripping leading `#`, `*`, `-`, `_`,
 * numbered prefixes (`4.`, `3)`), whitespace, and trailing `*`, `_`, `:`, `#`. */
static void normalize_summary_heading(const char *trim, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!trim || !*trim) return;

    const char *p = trim;
    for (;;) {
        const char *before = p;
        while (*p && (isspace((unsigned char)*p) || *p == '#' || *p == '*' || *p == '-' || *p == '_')) {
            p++;
        }
        if (isdigit((unsigned char)*p)) {
            const char *q = p;
            while (isdigit((unsigned char)*q)) q++;
            if (*q == '.' || *q == ')') {
                q++;
                while (*q && isspace((unsigned char)*q)) q++;
                p = q;
            }
        }
        if (p == before) break;
    }

    size_t len = strlen(p);
    while (len > 0u) {
        char c = p[len - 1u];
        if (isspace((unsigned char)c) || c == '*' || c == '_' || c == ':' || c == '#') {
            len--;
        } else {
            break;
        }
    }

    size_t w = 0u;
    bool prev_sp = false;
    for (size_t i = 0u; i < len && w + 1u < cap; i++) {
        unsigned char c = (unsigned char)p[i];
        if (isspace(c)) {
            if (!prev_sp && w > 0u) out[w++] = ' ';
            prev_sp = true;
        } else {
            out[w++] = (char)tolower(c);
            prev_sp = false;
        }
    }
    while (w > 0u && out[w - 1u] == ' ') w--;
    out[w] = '\0';
}

static bool is_actions_heading_norm(const char *norm) {
    if (!norm || !*norm) return false;
    return strcmp(norm, "actions") == 0 ||
           strcmp(norm, "action items") == 0 ||
           strcmp(norm, "follow-up tasks") == 0 ||
           strcmp(norm, "follow up tasks") == 0 ||
           strcmp(norm, "follow-up") == 0 ||
           strcmp(norm, "follow up") == 0 ||
           strcmp(norm, "commitments") == 0 ||
           strcmp(norm, "commitments & next steps") == 0 ||
           strcmp(norm, "commitments and next steps") == 0 ||
           strcmp(norm, "next steps") == 0 ||
           strcmp(norm, "further study / follow-up") == 0 ||
           strcmp(norm, "further study") == 0;
}

/* Build a canonical lowercase key for an action item line to prevent duplicate `- [ ]` lines. */
static char *normalize_action_dedupe_key(const char *trim) {
    if (!trim || !*trim) return NULL;
    const char *p = trim;
    while (*p && isspace((unsigned char)*p)) p++;
    if (*p == '-' || *p == '*') {
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    if (p[0] == '[' && (p[1] == ' ' || p[1] == 'x' || p[1] == 'X') && p[2] == ']') {
        p += 3;
        while (*p && isspace((unsigned char)*p)) p++;
    }
    char *low = rosie_utf8_tolower(p);
    if (!low) return NULL;
    RosieStr key;
    rosie_str_init(&key, strlen(low) + 8u);
    bool prev_sp = false;
    for (const char *q = low; *q; q++) {
        unsigned char c = (unsigned char)*q;
        if (isspace(c)) {
            if (!prev_sp && key.len > 0u) rosie_str_append_char(&key, ' ');
            prev_sp = true;
        } else {
            rosie_str_append_char(&key, (char)c);
            prev_sp = false;
        }
    }
    free(low);
    while (key.len > 0u && (key.data[key.len - 1u] == ' ' ||
                            key.data[key.len - 1u] == '.' ||
                            key.data[key.len - 1u] == ';')) {
        key.data[--key.len] = '\0';
    }
    return rosie_str_take(&key);
}

void rosie_meeting_parse_summary_output(
    const char *raw_llm,
    char      **title_out,
    char      **summary_out,
    char      **actions_out
) {
    if (title_out)   *title_out   = NULL;
    if (summary_out) *summary_out = NULL;
    if (actions_out) *actions_out = NULL;
    if (!raw_llm || !*raw_llm) return;

    RosieStr title, summary, actions;
    rosie_str_init(&title, 64);
    rosie_str_init(&summary, 512);
    rosie_str_init(&actions, 256);

    RosieVec seen_actions;
    rosie_vec_init(&seen_actions, free);

    int mode = 1; /* 1 = summary, 2 = actions */
    char *copy = rosie_strdup(raw_llm);
    char *cursor = copy;
    while (cursor && *cursor) {
        char *nl = strchr(cursor, '\n');
        if (nl) *nl = '\0';
        size_t raw_len = strlen(cursor);
        if (raw_len > 0 && cursor[raw_len - 1] == '\r') cursor[raw_len - 1] = '\0';

        char *trim = cursor;
        while (*trim && isspace((unsigned char)*trim)) trim++;

        char norm_hdr[96];
        normalize_summary_heading(trim, norm_hdr, sizeof(norm_hdr));

        if (title.len == 0 && (rosie_str_starts_with(trim, "TITLE:") || rosie_str_starts_with(trim, "Title:"))) {
            const char *t = trim + 6;
            while (*t && isspace((unsigned char)*t)) t++;
            rosie_str_append(&title, t);
            rosie_str_trim_inplace(title.data);
        } else if (strcmp(norm_hdr, "summary") == 0) {
            mode = 1;
        } else if (is_actions_heading_norm(norm_hdr)) {
            mode = 2;
        } else if (mode == 2) {
            /* Strip any accidental prompt hint echo like "(or write 'None' ...)" */
            char *hint_p = strstr(cursor, "(or write 'None'");
            if (!hint_p) hint_p = strstr(cursor, "(or write \"None\"");
            if (hint_p) {
                *hint_p = '\0';
                rosie_str_trim_inplace(cursor);
                trim = cursor;
                while (*trim && isspace((unsigned char)*trim)) trim++;
            }
            /* Filter out empty/placeholder action items like "- [ ] None: None", "- [ ] N/A", "None mentioned" */
            char *low_a = rosie_utf8_tolower(trim);
            bool is_empty_act = !*trim || !low_a ||
                rosie_str_ieq(trim, "none") || rosie_str_ieq(trim, "- none") ||
                rosie_str_ieq(trim, "* none") || rosie_str_ieq(trim, "none.") ||
                rosie_str_ieq(trim, "n/a") || rosie_str_ieq(trim, "- n/a") ||
                strstr(low_a, "none: none") != NULL ||
                rosie_str_ieq(low_a, "- [ ] none") ||
                rosie_str_ieq(low_a, "- [ ] n/a") ||
                rosie_str_ieq(low_a, "- [ ] none.") ||
                rosie_str_ieq(low_a, "none mentioned") ||
                rosie_str_ieq(low_a, "none mentioned.") ||
                rosie_str_ieq(low_a, "- none mentioned") ||
                rosie_str_ieq(low_a, "no action items") ||
                rosie_str_ieq(low_a, "no action items.");
            free(low_a);
            if (!is_empty_act) {
                char *dkey = normalize_action_dedupe_key(trim);
                bool dup = false;
                if (dkey && dkey[0]) {
                    for (size_t i = 0u; i < seen_actions.len; i++) {
                        if (strcmp((const char *)seen_actions.items[i], dkey) == 0) {
                            dup = true;
                            break;
                        }
                    }
                }
                if (!dup) {
                    if (dkey && dkey[0]) {
                        if (!rosie_vec_push(&seen_actions, dkey)) free(dkey);
                    } else {
                        free(dkey);
                    }
                    if (actions.len > 0) rosie_str_append_char(&actions, '\n');
                    rosie_str_append(&actions, cursor);
                } else {
                    free(dkey);
                }
            }
        } else {
            if (summary.len > 0 || *trim) {
                if (summary.len > 0) rosie_str_append_char(&summary, '\n');
                rosie_str_append(&summary, cursor);
            }
        }
        cursor = nl ? (nl + 1) : NULL;
    }
    rosie_vec_clear(&seen_actions);
    free(copy);

    char *t_str = rosie_str_take(&title);
    char *s_str = rosie_str_take(&summary);
    char *a_str = rosie_str_take(&actions);
    rosie_str_trim_inplace(t_str);
    rosie_str_trim_inplace(s_str);
    rosie_str_trim_inplace(a_str);

    if (title_out)   *title_out   = *t_str ? t_str : (free(t_str), NULL); else free(t_str);
    if (summary_out) *summary_out = *s_str ? s_str : (free(s_str), NULL); else free(s_str);
    if (actions_out) *actions_out = *a_str ? a_str : (free(a_str), NULL); else free(a_str);
}

char *rosie_meeting_build_qa_system(void) {
    return rosie_strdup(
        "You are Rosie's local meeting assistant. Answer strictly from the provided meeting transcript, "
        "user notes, and slide highlights. Be ultra-concise (2-5 short sentences or crisp bullets). "
        "Include [MM:SS] timestamps when helpful. Never fabricate details."
    );
}

char *rosie_meeting_build_qa_user_at(
    const RosieMeetingRecord *r,
    const char               *question,
    int64_t                   recent_only_ms,
    int64_t                   live_now_ms
) {
    RosieStr s;
    rosie_str_init(&s, 4096);

    int64_t ref_ms = live_now_ms;
    if (r) {
        if (r->duration_ms > ref_ms) ref_ms = r->duration_ms;
        if (r->segments.len > 0) {
            const RosieMeetingSegment *last = (const RosieMeetingSegment *)r->segments.items[r->segments.len - 1];
            int64_t end_ms = last->offset_ms + last->duration_ms;
            if (end_ms > ref_ms) ref_ms = end_ms;
        }
    }
    int64_t cutoff = 0;
    if (recent_only_ms > 0 && ref_ms > recent_only_ms) {
        cutoff = ref_ms - recent_only_ms;
    }

    if (r && r->summary_md && *r->summary_md && recent_only_ms <= 0) {
        rosie_str_append(&s, "=== SUMMARY ===\n");
        rosie_str_append(&s, r->summary_md);
        rosie_str_append(&s, "\n\n");
    }
    if (r && r->notes.len > 0) {
        rosie_str_append(&s, "=== NOTES ===\n");
        for (size_t i = 0; i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            if (n->offset_ms < cutoff) continue;
            char tb[24];
            rosie_meeting_fmt_time(n->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s\n", tb, n->text);
        }
        rosie_str_append_char(&s, '\n');
    }
    if (r && r->bookmarks.len > 0) {
        rosie_str_append(&s, "=== HIGHLIGHTS ===\n");
        for (size_t i = 0; i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            if (b->offset_ms < cutoff) continue;
            char tb[24];
            rosie_meeting_fmt_time(b->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s\n", tb, b->caption);
        }
        rosie_str_append_char(&s, '\n');
    }
    rosie_str_append(&s, "=== TRANSCRIPT ===\n");
    if (r && r->segments.len > 0) {
        const size_t budget = 20000u;
        size_t nseg = r->segments.len;
        if (cutoff > 0) {
            /* Recent-window Q&A ("What did I miss?"): keep trailing segments since cutoff up to 20 KB */
            size_t start_idx = nseg;
            size_t acc = 0u;
            for (size_t i = nseg; i > 0u; i--) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i - 1u];
                if (seg->offset_ms + seg->duration_ms < cutoff) break;
                size_t need = strlen(seg->text) + 32u;
                if (acc + need > budget && start_idx < nseg) break;
                acc += need;
                start_idx = i - 1u;
            }
            for (size_t i = start_idx; i < nseg; i++) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                if (seg->offset_ms + seg->duration_ms < cutoff) continue;
                char tb[24];
                rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
                rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
            }
        } else {
            /* H-13: Full-meeting Vault Q&A preserves opening context + keyword-retrieved matches
             * across the ENTIRE timeline + closing context when transcript > 20 KB! */
            size_t total_all = 0u;
            for (size_t i = 0u; i < nseg; i++) {
                const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                total_all += strlen(seg->text) + 32u;
            }
            if (total_all <= budget) {
                for (size_t i = 0u; i < nseg; i++) {
                    const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                    char tb[24];
                    rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
                    rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
                }
            } else {
                bool *sel = (bool *)calloc(nseg, sizeof(bool));
                int  *scores = (int *)calloc(nseg, sizeof(int));
                if (sel && scores) {
                    size_t used = 0u;
                    /* 1. Opening context (~3.5 KB from segment 0 forward) */
                    const size_t head_cap = 3500u;
                    for (size_t i = 0u; i < nseg; i++) {
                        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                        size_t need = strlen(seg->text) + 32u;
                        if (used > 0u && used + need > head_cap) break;
                        sel[i] = true;
                        used += need;
                    }
                    /* 2. Closing context (~5.5 KB from the end backwards) */
                    const size_t tail_cap = 5500u;
                    size_t tail_used = 0u;
                    for (size_t i = nseg; i > 0u; i--) {
                        if (sel[i - 1u]) break;
                        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i - 1u];
                        size_t need = strlen(seg->text) + 32u;
                        if (tail_used > 0u && tail_used + need > tail_cap) break;
                        sel[i - 1u] = true;
                        tail_used += need;
                        used += need;
                    }
                    /* 3. Query-relevant retrieval across the full timeline (~11 KB remaining) */
                    char *qlow = (question && *question) ? rosie_utf8_tolower(question) : NULL;
                    char *qtoks[16];
                    size_t n_qt = 0u;
                    if (qlow) {
                        char *qp = qlow;
                        while (*qp && n_qt < 16u) {
                            while (*qp && (isspace((unsigned char)*qp) || ispunct((unsigned char)*qp))) qp++;
                            if (!*qp) break;
                            char *ts = qp;
                            while (*qp && !isspace((unsigned char)*qp) && !ispunct((unsigned char)*qp)) qp++;
                            if (*qp) *qp++ = '\0';
                            if (strlen(ts) >= 3u) qtoks[n_qt++] = ts;
                        }
                    }
                    for (size_t i = 0u; i < nseg; i++) {
                        if (sel[i]) continue;
                        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                        int sc = 0;
                        for (size_t t = 0u; t < n_qt; t++) {
                            if (haystack_contains_ci(seg->text, qtoks[t])) sc += 3;
                            if (haystack_contains_ci(seg->speaker, qtoks[t])) sc += 2;
                        }
                        if (rosie_meeting_detect_key_moment(seg->text)) sc += 1;
                        scores[i] = sc;
                    }
                    free(qlow);

                    /* Greedily pick highest-scoring remaining segments (plus +/-1 neighbor context) */
                    while (used + 64u < budget) {
                        size_t best_i = nseg;
                        int best_sc = 0;
                        for (size_t i = 0u; i < nseg; i++) {
                            if (!sel[i] && scores[i] > best_sc) {
                                best_sc = scores[i];
                                best_i = i;
                            }
                        }
                        if (best_i >= nseg) break;
                        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[best_i];
                        size_t need = strlen(seg->text) + 32u;
                        scores[best_i] = -1;
                        if (used + need > budget) continue;
                        sel[best_i] = true;
                        used += need;
                        /* Pull immediate next segment as reply context if room allows */
                        if (best_i + 1u < nseg && !sel[best_i + 1u]) {
                            const RosieMeetingSegment *nxt = (const RosieMeetingSegment *)r->segments.items[best_i + 1u];
                            size_t nneed = strlen(nxt->text) + 32u;
                            if (used + nneed <= budget) {
                                sel[best_i + 1u] = true;
                                used += nneed;
                            }
                        }
                    }

                    size_t omitted = 0u;
                    for (size_t i = 0u; i < nseg; i++) {
                        if (!sel[i]) {
                            omitted++;
                            continue;
                        }
                        if (omitted > 0u) {
                            rosie_str_append_fmt(&s, "[...%zu segments omitted for context length...]\n", omitted);
                            omitted = 0u;
                        }
                        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
                        char tb[24];
                        rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
                        rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
                    }
                    if (omitted > 0u) {
                        rosie_str_append_fmt(&s, "[...%zu segments omitted for context length...]\n", omitted);
                    }
                }
                free(sel);
                free(scores);
            }
        }
    }
    rosie_str_append(&s, "\nQUESTION: ");
    rosie_str_append(&s, (question && *question) ? question : "Summarize what I just missed in 3 short bullets.");
    return rosie_str_take(&s);
}

char *rosie_meeting_build_qa_user(
    const RosieMeetingRecord *r,
    const char               *question,
    int64_t                   recent_only_ms
) {
    return rosie_meeting_build_qa_user_at(r, question, recent_only_ms, 0);
}

static bool is_rag_stopword(const char *tok) {
    static const char *const k_stop[] = {
        "the", "and", "for", "that", "this", "with", "what", "when", "where", "who",
        "did", "does", "was", "were", "are", "have", "has", "about", "from", "into",
        "last", "our", "meeting", "meetings", "call", "rosie", "say", "said", "tell",
        "bir", "ve", "ile", "ne", "neler", "toplantı", "toplantıda", "toplantıdaki", "hakkında"
    };
    if (!tok || strlen(tok) < 3u) return true;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_stop); i++) {
        if (strcmp(tok, k_stop[i]) == 0) return true;
    }
    return false;
}

size_t rosie_meeting_build_vault_rag_context(
    const char *vault_dir,
    const char *query,
    char       *out,
    size_t      out_cap
) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!vault_dir || !*vault_dir || !query || !*query) return 0u;

    /* Extract meaningful lowercase query tokens */
    char *qlow = rosie_utf8_tolower(query);
    if (!qlow) return 0u;
    /* Track whether the raw query explicitly referenced a meeting/call/transcript OR open tasks (EN/TR) */
    bool has_task_cue = (strstr(qlow, "task") != NULL || strstr(qlow, "todo") != NULL ||
                         strstr(qlow, "to-do") != NULL || strstr(qlow, "action item") != NULL ||
                         strstr(qlow, "owe") != NULL || strstr(qlow, "deadline") != NULL ||
                         strstr(qlow, "görev") != NULL || strstr(qlow, "yapılacak") != NULL ||
                         strstr(qlow, "promise") != NULL);
    bool has_meeting_cue = has_task_cue ||
                           (strstr(qlow, "meeting") != NULL || strstr(qlow, "call") != NULL ||
                            strstr(qlow, "transcript") != NULL || strstr(qlow, "toplant") != NULL ||
                            strstr(qlow, "vault") != NULL || strstr(qlow, "notes") != NULL);

    char *tokens[16];
    size_t n_tok = 0u;
    char *p = qlow;
    while (*p && n_tok < 16u) {
        while (*p && (isspace((unsigned char)*p) || ispunct((unsigned char)*p))) p++;
        if (!*p) break;
        char *s = p;
        while (*p && !isspace((unsigned char)*p) && !ispunct((unsigned char)*p)) p++;
        if (*p) *p++ = '\0';
        if (!is_rag_stopword(s)) tokens[n_tok++] = s;
    }

    if (n_tok == 0u && !has_meeting_cue) {
        free(qlow);
        return 0u;
    }

    RosieVec recs;
    rosie_meeting_vault_list(vault_dir, &recs);
    if (recs.len == 0u) {
        rosie_vec_clear(&recs);
        free(qlow);
        return 0u;
    }

    /* Score each meeting by token hits (title=4, summary/actions/notes=3, speaker/transcript=2) */
    size_t best_idx[3] = {0, 0, 0};
    int    best_sc[3]  = {0, 0, 0};
    size_t n_hits = 0u;

    for (size_t i = 0u; i < recs.len; i++) {
        const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[i];
        int sc = 0;
        if (n_tok == 0u) {
            /* Generic query like "summarize my last meeting" -> return newest meeting! */
            sc = (i == 0u) ? 5 : 0;
        } else {
            for (size_t t = 0u; t < n_tok; t++) {
                if (haystack_contains_ci(r->title, tokens[t]))           sc += 4;
                if (haystack_contains_ci(r->summary_md, tokens[t]))      sc += 3;
                if (haystack_contains_ci(r->action_items_md, tokens[t])) sc += 3;
                for (size_t ni = 0u; ni < r->notes.len; ni++) {
                    const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[ni];
                    if (haystack_contains_ci(n->text, tokens[t])) { sc += 3; break; }
                }
                for (size_t si = 0u; si < r->segments.len; si++) {
                    const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[si];
                    if (haystack_contains_ci(seg->text, tokens[t]) ||
                        haystack_contains_ci(seg->speaker, tokens[t])) {
                        sc += 2;
                        break;
                    }
                }
            }
        }
        int min_sc = has_meeting_cue ? 2 : 3;
        if (sc < min_sc) continue;
        /* Insert into top-3 sorted descending */
        for (size_t k = 0u; k < 3u; k++) {
            if (k >= n_hits || sc > best_sc[k]) {
                for (size_t m = 2u; m > k; m--) {
                    best_sc[m] = best_sc[m - 1u];
                    best_idx[m] = best_idx[m - 1u];
                }
                best_sc[k] = sc;
                best_idx[k] = i;
                if (n_hits < 3u) n_hits++;
                break;
            }
        }
    }

    if (n_hits == 0u && !has_task_cue) {
        rosie_vec_clear(&recs);
        free(qlow);
        return 0u;
    }

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    if (has_task_cue) {
        RosieMeetingTask tasks[16];
        size_t nt = rosie_meeting_collect_tasks(vault_dir, false, NULL, tasks, 16u);
        if (nt > 0u) {
            rosie_str_append(&sb, "OPEN ACTION ITEMS ACROSS MEETINGS:\n");
            for (size_t ti = 0u; ti < nt; ti++) {
                rosie_str_append_fmt(&sb, "- [ ] %s: %s (from: %s)\n",
                                     tasks[ti].owner[0] ? tasks[ti].owner : "Unassigned",
                                     tasks[ti].text, tasks[ti].meeting_title);
            }
            if (n_hits > 0u) rosie_str_append(&sb, "\n");
        }
    }
    if (n_hits > 0u) rosie_str_append(&sb, "RELEVANT SAVED MEETINGS:\n");
    for (size_t k = 0u; k < n_hits; k++) {
        const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[best_idx[k]];
        char dur[24];
        rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
        rosie_str_append_fmt(&sb, "- [%s | %s] %s\n", r->id, dur, r->title ? r->title : r->id);
        if (r->summary_md && r->summary_md[0]) {
            rosie_str_append_fmt(&sb, "  Summary: %.450s\n", r->summary_md);
        }
        if (r->action_items_md && r->action_items_md[0]) {
            rosie_str_append_fmt(&sb, "  Actions: %.260s\n", r->action_items_md);
        }
        if (r->notes.len > 0) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[0];
            rosie_str_append_fmt(&sb, "  Note: %.160s\n", n->text);
        }
        /* Include up to 2 matching transcript lines for concrete quotes */
        int shown = 0;
        for (size_t si = 0u; si < r->segments.len && shown < 2; si++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[si];
            bool match = (n_tok == 0u);
            for (size_t t = 0u; !match && t < n_tok; t++) {
                if (haystack_contains_ci(seg->text, tokens[t]) ||
                    haystack_contains_ci(seg->speaker, tokens[t])) match = true;
            }
            if (match) {
                char tb[24];
                rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
                rosie_str_append_fmt(&sb, "  [%s] %s: %.200s\n", tb, seg->speaker, seg->text);
                shown++;
            }
        }
    }

    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    size_t written = strlen(out);
    rosie_str_clear(&sb);
    rosie_vec_clear(&recs);
    free(qlow);
    return written;
}

bool rosie_meeting_detect_key_moment(const char *text) {
    if (!text || !*text) return false;
    char *low = rosie_utf8_tolower(text);
    if (!low) return false;
    static const char *const k_cues[] = {
        "i will ", "i'll ", "we decided", "let's ship", "deadline", "by friday",
        "by monday", "by tomorrow", "action item", "follow up", "commit to",
        "agreed to", "blocker", "critical bug", "karar verdik", "teslim", "yapacağım", "hallederim"
    };
    bool hit = false;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_cues); i++) {
        if (strstr(low, k_cues[i]) != NULL) { hit = true; break; }
    }
    free(low);
    return hit;
}

char *rosie_meeting_build_bookmark_system(const RosieConfig *cfg) {
    RosieStr s;
    rosie_str_init(&s, 512);
    rosie_str_append(
        &s,
        "You are capturing a Visual Highlight during a live meeting. "
        "You receive a screenshot of the active window/slide AND the last 20-30 seconds of meeting audio. "
        "Synthesize BOTH into 2-4 crisp bullet points capturing any key numbers, code, architecture, "
        "slide title, or decisions visible on screen and discussed in audio. Output Markdown bullets only."
    );
    if (cfg && cfg->vocabulary.len > 0) {
        rosie_str_append(&s, "\nPreferred spellings: ");
        for (size_t i = 0; i < cfg->vocabulary.len && i < 30; i++) {
            if (i > 0) rosie_str_append(&s, ", ");
            rosie_str_append(&s, (const char *)cfg->vocabulary.items[i]);
        }
    }
    return rosie_str_take(&s);
}

char *rosie_meeting_build_subtitle_system(const RosieConfig *cfg, bool translate, const char *target_lang) {
    RosieStr s;
    rosie_str_init(&s, 384);
    if (translate && target_lang && *target_lang) {
        rosie_str_append_fmt(
            &s,
            "You are a live subtitle translator. Listen to the audio and output ONLY clean, natural %s "
            "subtitles with punctuation. No prefixes, no timestamps, no explanations.",
            target_lang
        );
    } else {
        rosie_str_append(
            &s,
            "You are a live subtitle transcriber. Transcribe the spoken audio cleanly with punctuation "
            "in the spoken language. Output ONLY the subtitle text, no prefixes or timestamps."
        );
    }
    if (cfg && cfg->vocabulary.len > 0) {
        rosie_str_append(&s, " Terms: ");
        for (size_t i = 0; i < cfg->vocabulary.len && i < 20; i++) {
            if (i > 0) rosie_str_append(&s, ", ");
            rosie_str_append(&s, (const char *)cfg->vocabulary.items[i]);
        }
    }
    return rosie_str_take(&s);
}

/* =========================================================================
 * Milestone 61: Interactive Action Items, Cross-Meeting Tasks & Multi-Format Export
 * ========================================================================= */

size_t rosie_meeting_parse_actions(const RosieMeetingRecord *r,
                                   RosieMeetingTask         *out,
                                   size_t                    max_out) {
    if (!r || !r->action_items_md || !out || max_out == 0u) return 0u;
    size_t count = 0u;
    const char *p = r->action_items_md;
    while (p && *p && count < max_out) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        while (len > 0u && (p[len - 1u] == '\r' || p[len - 1u] == ' ')) len--;
        const char *sp = p;
        while (len > 0u && (*sp == ' ' || *sp == '\t')) { sp++; len--; }

        if (len >= 5u && strncmp(sp, "- [", 3) == 0 &&
            (sp[3] == ' ' || sp[3] == 'x' || sp[3] == 'X') && sp[4] == ']') {
            RosieMeetingTask *t = &out[count];
            memset(t, 0, sizeof(*t));
            rosie_strlcpy(t->meeting_id, r->id ? r->id : "", sizeof(t->meeting_id));
            rosie_strlcpy(t->meeting_title, (r->title && r->title[0]) ? r->title : t->meeting_id,
                          sizeof(t->meeting_title));
            t->action_idx = count;
            t->done       = (sp[3] == 'x' || sp[3] == 'X');

            const char *body = sp + 5;
            size_t blen = len - 5u;
            while (blen > 0u && (*body == ' ' || *body == '\t')) { body++; blen--; }

            /* Split optional "Owner: Task description" (owner <= 40 chars without sentence punct) */
            const char *colon = memchr(body, ':', blen < 42u ? blen : 42u);
            if (colon && colon > body) {
                size_t olen = (size_t)(colon - body);
                bool ok_owner = true;
                for (size_t i = 0u; i < olen; i++) {
                    if (body[i] == '.' || body[i] == ',' || body[i] == '?') { ok_owner = false; break; }
                }
                if (ok_owner) {
                    size_t cpy = (olen < sizeof(t->owner) - 1u) ? olen : (sizeof(t->owner) - 1u);
                    memcpy(t->owner, body, cpy);
                    t->owner[cpy] = '\0';
                    rosie_str_trim_inplace(t->owner);
                    body = colon + 1;
                    blen = (size_t)((sp + len) - body);
                    while (blen > 0u && (*body == ' ' || *body == '\t')) { body++; blen--; }
                }
            }
            size_t tcpy = (blen < sizeof(t->text) - 1u) ? blen : (sizeof(t->text) - 1u);
            memcpy(t->text, body, tcpy);
            t->text[tcpy] = '\0';
            rosie_str_trim_inplace(t->text);
            /* Skip legacy placeholder lines like "- [ ] None: None" or "- [ ] N/A" */
            bool is_placeholder = (!t->text[0] ||
                                   rosie_str_ieq(t->text, "none") ||
                                   rosie_str_ieq(t->text, "n/a") ||
                                   rosie_str_ieq(t->text, "none.") ||
                                   rosie_str_ieq(t->text, "none mentioned") ||
                                   rosie_str_ieq(t->text, "none mentioned."));
            if (!is_placeholder) count++;
        }
        p = nl ? (nl + 1) : NULL;
    }
    return count;
}

bool rosie_meeting_toggle_action(const char         *vault_dir,
                                 RosieMeetingRecord *r,
                                 size_t              action_idx,
                                 bool               *new_done_out) {
    if (!vault_dir || !r || !r->id || !r->action_items_md) return false;

    size_t cur_idx = 0u;
    bool found = false;
    bool new_done = false;
    char *p = r->action_items_md;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        size_t llen = nl ? (size_t)(nl - p) : strlen(p);
        while (llen > 0u && (p[llen - 1u] == '\r' || p[llen - 1u] == ' ')) llen--;
        char *sp = p;
        while (llen > 0u && (*sp == ' ' || *sp == '\t')) { sp++; llen--; }
        if (action_line_is_real_task(sp, llen)) {
            if (cur_idx == action_idx) {
                bool was_done = (sp[3] == 'x' || sp[3] == 'X');
                new_done = !was_done;
                sp[3] = new_done ? 'x' : ' ';
                found = true;
                break;
            }
            cur_idx++;
        }
        p = nl ? (nl + 1) : NULL;
    }
    if (!found) return false;
    if (new_done_out) *new_done_out = new_done;

    RosieStr line;
    rosie_str_init(&line, 96u);
    rosie_str_append_fmt(&line, "{\"type\":\"action_toggle\",\"idx\":%zu,\"done\":%d}",
                         action_idx, new_done ? 1 : 0);
    bool ok = append_jsonl_line(vault_dir, r->id, line.data);
    rosie_str_clear(&line);
    if (ok) (void)rosie_meeting_export_markdown(vault_dir, r);
    return ok;
}

size_t rosie_meeting_collect_tasks(const char       *vault_dir,
                                   bool              include_done,
                                   const char       *owner_filter,
                                   RosieMeetingTask *out,
                                   size_t            max_out) {
    if (!vault_dir || !*vault_dir || !out || max_out == 0u) return 0u;
    RosieVec recs;
    rosie_meeting_vault_list(vault_dir, &recs);
    size_t total = 0u;
    for (size_t i = 0u; i < recs.len && total < max_out; i++) {
        const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[i];
        RosieMeetingTask local[32];
        size_t n = rosie_meeting_parse_actions(r, local, 32u);
        for (size_t k = 0u; k < n && total < max_out; k++) {
            if (!include_done && local[k].done) continue;
            if (owner_filter && *owner_filter && !haystack_contains_ci(local[k].owner, owner_filter)) continue;
            out[total++] = local[k];
        }
    }
    rosie_vec_clear(&recs);
    return total;
}

bool rosie_meeting_parse_export_fmt(const char *s, RosieMeetingExportFmt *out) {
    if (!s || !*s || !out) return false;
    if (rosie_str_ieq(s, "md") || rosie_str_ieq(s, "markdown")) { *out = ROSIE_EXPORT_MD;    return true; }
    if (rosie_str_ieq(s, "srt"))                                 { *out = ROSIE_EXPORT_SRT;   return true; }
    if (rosie_str_ieq(s, "vtt") || rosie_str_ieq(s, "webvtt"))   { *out = ROSIE_EXPORT_VTT;   return true; }
    if (rosie_str_ieq(s, "slack") || rosie_str_ieq(s, "discord")){ *out = ROSIE_EXPORT_SLACK; return true; }
    if (rosie_str_ieq(s, "json"))                                { *out = ROSIE_EXPORT_JSON;  return true; }
    return false;
}

static void fmt_subtitle_ts(int64_t ms, char sep, char *buf, size_t cap) {
    if (ms < 0) ms = 0;
    int64_t hh = ms / 3600000;
    int64_t mm = (ms % 3600000) / 60000;
    int64_t ss = (ms % 60000) / 1000;
    int64_t rem = ms % 1000;
    snprintf(buf, cap, "%02lld:%02lld:%02lld%c%03lld",
             (long long)hh, (long long)mm, (long long)ss, sep, (long long)rem);
}

char *rosie_meeting_export_format(const RosieMeetingRecord *r, RosieMeetingExportFmt fmt) {
    if (!r) return NULL;
    RosieStr s;
    rosie_str_init(&s, 2048u);

    if (fmt == ROSIE_EXPORT_SRT || fmt == ROSIE_EXPORT_VTT) {
        char sep = (fmt == ROSIE_EXPORT_SRT) ? ',' : '.';
        if (fmt == ROSIE_EXPORT_VTT) rosie_str_append(&s, "WEBVTT\n\n");
        for (size_t i = 0u; i < r->segments.len; i++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
            int64_t t0 = seg->offset_ms;
            int64_t t1 = t0 + (seg->duration_ms > 500 ? seg->duration_ms : 3500);
            if (i + 1u < r->segments.len) {
                const RosieMeetingSegment *nxt = (const RosieMeetingSegment *)r->segments.items[i + 1u];
                if (nxt->offset_ms > t0 + 300 && t1 > nxt->offset_ms) t1 = nxt->offset_ms - 50;
            }
            char b0[32], b1[32];
            fmt_subtitle_ts(t0, sep, b0, sizeof(b0));
            fmt_subtitle_ts(t1, sep, b1, sizeof(b1));
            if (fmt == ROSIE_EXPORT_SRT) rosie_str_append_fmt(&s, "%zu\n", i + 1u);
            rosie_str_append_fmt(&s, "%s --> %s\n", b0, b1);
            if (seg->speaker && seg->speaker[0]) {
                rosie_str_append_fmt(&s, "%s: %s\n\n", seg->speaker, seg->text ? seg->text : "");
            } else {
                rosie_str_append_fmt(&s, "%s\n\n", seg->text ? seg->text : "");
            }
        }
        return rosie_str_take(&s);
    }

    if (fmt == ROSIE_EXPORT_SLACK) {
        char dur[24];
        rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
        rosie_str_append_fmt(&s, "*%s* (`%s` · %s)\n\n",
                             (r->title && r->title[0]) ? r->title : (r->id ? r->id : "Meeting"),
                             dur, r->template_name ? r->template_name : "general");
        if (r->summary_md && r->summary_md[0]) {
            rosie_str_append(&s, "*Summary*\n");
            rosie_str_append(&s, r->summary_md);
            rosie_str_append(&s, "\n\n");
        }
        if (r->action_items_md && r->action_items_md[0]) {
            rosie_str_append(&s, "*Action Items*\n");
            rosie_str_append(&s, r->action_items_md);
            rosie_str_append(&s, "\n");
        }
        if (r->notes.len > 0u) {
            rosie_str_append(&s, "\n*Key Moments & Notes*\n");
            for (size_t i = 0u; i < r->notes.len; i++) {
                const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
                char tb[24];
                rosie_meeting_fmt_time(n->offset_ms, tb, sizeof(tb));
                rosie_str_append_fmt(&s, "• `[%s]` %s\n", tb, n->text ? n->text : "");
            }
        }
        return rosie_str_take(&s);
    }

    if (fmt == ROSIE_EXPORT_JSON) {
        rosie_str_append(&s, "{\n  \"id\":\"");
        rosie_json_append_escaped(&s, r->id ? r->id : "");
        rosie_str_append(&s, "\",\n  \"title\":\"");
        rosie_json_append_escaped(&s, r->title ? r->title : "");
        rosie_str_append_fmt(&s, "\",\n  \"duration_ms\":%lld,\n  \"template\":\"",
                             (long long)r->duration_ms);
        rosie_json_append_escaped(&s, r->template_name ? r->template_name : "general");
        rosie_str_append(&s, "\",\n  \"summary\":\"");
        rosie_json_append_escaped(&s, r->summary_md ? r->summary_md : "");
        rosie_str_append(&s, "\",\n  \"action_items\":\"");
        rosie_json_append_escaped(&s, r->action_items_md ? r->action_items_md : "");
        rosie_str_append(&s, "\",\n  \"segments\":[\n");
        for (size_t i = 0u; i < r->segments.len; i++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
            rosie_str_append_fmt(&s, "    {\"ms\":%lld,\"dur\":%lld,\"speaker\":\"",
                                 (long long)seg->offset_ms, (long long)seg->duration_ms);
            rosie_json_append_escaped(&s, seg->speaker ? seg->speaker : "");
            rosie_str_append(&s, "\",\"text\":\"");
            rosie_json_append_escaped(&s, seg->text ? seg->text : "");
            rosie_str_append(&s, i + 1u < r->segments.len ? "\"},\n" : "\"}\n");
        }
        rosie_str_append(&s, "  ]\n}\n");
        return rosie_str_take(&s);
    }

    /* Default: Markdown */
    char dur[24];
    rosie_meeting_fmt_time(r->duration_ms, dur, sizeof(dur));
    rosie_str_append_fmt(&s, "# %s\n\nDuration: %s\n\n",
                         (r->title && r->title[0]) ? r->title : (r->id ? r->id : "Meeting"), dur);
    if (r->summary_md && r->summary_md[0]) rosie_str_append_fmt(&s, "## Summary\n\n%s\n\n", r->summary_md);
    if (r->action_items_md && r->action_items_md[0]) rosie_str_append_fmt(&s, "## Action Items\n\n%s\n\n", r->action_items_md);
    if (r->segments.len > 0u) {
        rosie_str_append(&s, "## Transcript\n\n");
        size_t *order = build_chronological_seg_order(r);
        for (size_t i = 0u; i < r->segments.len; i++) {
            size_t si = order ? order[i] : i;
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[si];
            char tb[24];
            rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "- `[%s]` **%s:** %s\n",
                                 tb, seg->speaker ? seg->speaker : "Speaker", seg->text ? seg->text : "");
        }
        free(order);
    }
    return rosie_str_take(&s);
}
