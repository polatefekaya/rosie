/* Pure C17 Meeting Session Store, Crash-Safe JSONL + Obsidian Markdown, Vault Search & Prompts. */
#include "rosie_meeting.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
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
        "3. Open Questions\n"
        "4. Action Items (checkboxes `- [ ] Owner: task`)"
    },
    {
        "engineering", "Engineering",
        "Summarize as a senior software engineer into:\n"
        "1. Architecture & Technical Decisions (preserve exact APIs, libraries, filenames, metrics)\n"
        "2. Bugs / Blockers & Root Causes\n"
        "3. Follow-Up Tasks (`- [ ] Owner: concrete engineering task`)"
    },
    {
        "standup", "Standup",
        "Summarize as a tight daily standup:\n"
        "1. Completed\n"
        "2. In Progress / Next\n"
        "3. Blockers\n"
        "4. Action Items (`- [ ]`)"
    },
    {
        "one_on_one", "1-on-1",
        "Summarize as a supportive 1-on-1 check-in:\n"
        "1. Topics Discussed & Feedback\n"
        "2. Growth / Goals\n"
        "3. Commitments & Next Steps (`- [ ]`)"
    },
    {
        "client", "Client Call",
        "Summarize as a crisp client call recap suitable to share externally:\n"
        "1. Executive Summary\n"
        "2. Requirements & Scope Agreed\n"
        "3. Timeline & Deliverables\n"
        "4. Action Items (`- [ ]`)"
    },
    {
        "lecture", "Lecture",
        "Summarize as structured study notes (ideal for lectures, podcasts, and YouTube videos):\n"
        "1. Core Concepts & Definitions\n"
        "2. Key Insights & Examples\n"
        "3. Further Study / Follow-Up (`- [ ]`)"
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

void rosie_meeting_record_init(RosieMeetingRecord *r) {
    if (!r) return;
    memset(r, 0, sizeof(*r));
    rosie_vec_init(&r->segments, segment_free);
    rosie_vec_init(&r->notes, note_free);
    rosie_vec_init(&r->bookmarks, bookmark_free);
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
    return dir;
}

char *rosie_meeting_md_path(const char *vault_dir, const char *id) {
    if (!vault_dir || !id) return NULL;
    char *name = rosie_asprintf("%s.md", id);
    char *full = rosie_fs_join(vault_dir, name);
    free(name);
    return full;
}

char *rosie_meeting_jsonl_path(const char *vault_dir, const char *id) {
    if (!vault_dir || !id) return NULL;
    char *name = rosie_asprintf("%s.jsonl", id);
    char *full = rosie_fs_join(vault_dir, name);
    free(name);
    return full;
}

char *rosie_meeting_audio_path(const char *vault_dir, const RosieMeetingRecord *r) {
    if (!vault_dir || !r || !r->audio_rel || !*r->audio_rel) return NULL;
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
    FILE *fp = fopen(path, "ab");
    free(path);
    if (!fp) return false;
    size_t len = strlen(line);
    bool ok = (fwrite(line, 1, len, fp) == len && fputc('\n', fp) != EOF);
    fflush(fp);
    fclose(fp);
    return ok;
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
    RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1, sizeof(RosieMeetingSegment));
    if (!seg) return false;
    seg->offset_ms   = offset_ms < 0 ? 0 : offset_ms;
    seg->duration_ms = duration_ms < 0 ? 0 : duration_ms;
    seg->speaker     = rosie_strdup((speaker && *speaker) ? speaker : "Other");
    seg->text        = rosie_strdup(text);
    rosie_vec_push(&r->segments, seg);
    if (seg->offset_ms + seg->duration_ms > r->duration_ms) {
        r->duration_ms = seg->offset_ms + seg->duration_ms;
    }

    RosieStr line;
    rosie_str_init(&line, strlen(text) + 128);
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

    rosie_str_append(&md, "## Transcript\n\n");
    if (r->segments.len == 0) {
        rosie_str_append(&md, "_No speech segments recorded yet._\n");
    } else {
        for (size_t i = 0; i < r->segments.len; i++) {
            const RosieMeetingSegment *s = (const RosieMeetingSegment *)r->segments.items[i];
            char tb[24];
            rosie_meeting_fmt_time(s->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&md, "- `[%s]` **%s:** %s\n", tb, s->speaker, s->text);
        }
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
    if (!vault_dir || !id || !*id) return false;
    RosieMeetingRecord rec = {0};
    if (rosie_meeting_load(vault_dir, id, &rec)) {
        if (rec.audio_rel) {
            char *ap = rosie_fs_join(vault_dir, rec.audio_rel);
            if (ap) { rosie_fs_unlink(ap); free(ap); }
        }
        for (size_t i = 0; i < rec.bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)rec.bookmarks.items[i];
            if (b->image_rel && *b->image_rel) {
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
        "- [ ] <Owner>: <action item> (or write 'None' if there are no concrete actions)\n\n"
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
    /* Keep within ~24 KB (~6K tokens) so Gemma 4 E4B fits comfortably in local context */
    size_t budget = 24000;
    size_t start_idx = 0;
    size_t total_chars = 0;
    for (size_t i = r->segments.len; i > 0; i--) {
        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i - 1];
        size_t need = strlen(seg->text) + 28;
        if (total_chars + need > budget) {
            start_idx = i;
            break;
        }
        total_chars += need;
    }
    if (start_idx > 0) {
        rosie_str_append(&s, "[...earlier segments omitted for context length...]\n");
    }
    for (size_t i = start_idx; i < r->segments.len; i++) {
        const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
        char tb[24];
        rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
        rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
    }
    return rosie_str_take(&s);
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

        if (title.len == 0 && (rosie_str_starts_with(trim, "TITLE:") || rosie_str_starts_with(trim, "Title:"))) {
            const char *t = trim + 6;
            while (*t && isspace((unsigned char)*t)) t++;
            rosie_str_append(&title, t);
            rosie_str_trim_inplace(title.data);
        } else if (rosie_str_ieq(trim, "SUMMARY:") || rosie_str_ieq(trim, "## Summary")) {
            mode = 1;
        } else if (rosie_str_ieq(trim, "ACTIONS:") || rosie_str_ieq(trim, "ACTION ITEMS:") ||
                   rosie_str_ieq(trim, "## Action Items")) {
            mode = 2;
        } else if (mode == 2) {
            if (*trim && !rosie_str_ieq(trim, "None") && !rosie_str_ieq(trim, "- None")) {
                if (actions.len > 0) rosie_str_append_char(&actions, '\n');
                rosie_str_append(&actions, cursor);
            }
        } else {
            if (summary.len > 0 || *trim) {
                if (summary.len > 0) rosie_str_append_char(&summary, '\n');
                rosie_str_append(&summary, cursor);
            }
        }
        cursor = nl ? (nl + 1) : NULL;
    }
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

char *rosie_meeting_build_qa_user(
    const RosieMeetingRecord *r,
    const char               *question,
    int64_t                   recent_only_ms
) {
    RosieStr s;
    rosie_str_init(&s, 4096);
    int64_t cutoff = 0;
    if (r && recent_only_ms > 0 && r->duration_ms > recent_only_ms) {
        cutoff = r->duration_ms - recent_only_ms;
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
    if (r) {
        for (size_t i = 0; i < r->segments.len; i++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
            if (seg->offset_ms < cutoff) continue;
            char tb[24];
            rosie_meeting_fmt_time(seg->offset_ms, tb, sizeof(tb));
            rosie_str_append_fmt(&s, "[%s] %s: %s\n", tb, seg->speaker, seg->text);
        }
    }
    rosie_str_append(&s, "\nQUESTION: ");
    rosie_str_append(&s, (question && *question) ? question : "Summarize what I just missed in 3 short bullets.");
    return rosie_str_take(&s);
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
