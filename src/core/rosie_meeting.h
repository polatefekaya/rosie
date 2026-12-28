/* Pure C17 Meeting Session Store, Crash-Safe JSONL + Obsidian Markdown, Vault Search & Prompts.
 *
 * ZERO GLib, ZERO GTK, ZERO OS-specific headers — shared across Linux, Windows, and macOS!
 */
#ifndef ROSIE_CORE_MEETING_H
#define ROSIE_CORE_MEETING_H

#include "rosie_base.h"
#include "rosie_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int64_t offset_ms;
    int64_t duration_ms;
    char   *speaker;    /* "You", "Other", "Speaker 1", ... */
    char   *text;
} RosieMeetingSegment;

typedef struct {
    int64_t offset_ms;
    char   *text;
} RosieMeetingNote;

typedef struct {
    int64_t offset_ms;
    char   *image_rel;  /* Relative path inside export_dir (e.g. "assets/2026-12-23_14-10_012340.png") */
    char   *caption;    /* Gemma 4 Audio+Vision slide highlight description */
} RosieMeetingBookmark;

typedef struct {
    int64_t offset_ms;
    char   *question;
    char   *answer;
} RosieMeetingQa;

typedef struct {
    char                   *id;             /* "YYYY-MM-DD_HH-MM-SS" */
    char                   *title;          /* Auto-generated or user title */
    int64_t                 created_ts;     /* Unix wall seconds */
    int64_t                 duration_ms;
    char                   *template_name;  /* "general" | "engineering" | ... */
    RosieMeetingCaptureMode capture_mode;
    char                   *audio_rel;      /* Optional relative .vma path (NULL if text-only) */
    char                   *summary_md;     /* Structured Markdown summary */
    char                   *action_items_md;/* Extracted `- [ ]` action items block */
    RosieVec                segments;       /* owns RosieMeetingSegment* */
    RosieVec                notes;          /* owns RosieMeetingNote* */
    RosieVec                bookmarks;      /* owns RosieMeetingBookmark* */
    RosieVec                qas;            /* owns RosieMeetingQa* (persisted mid-call Q&A!) */
} RosieMeetingRecord;

/* Resolve meeting vault directory (~/.local/share/rosie/meetings or cfg->meeting_export_dir).
 * Caller frees with free().
 */
char *rosie_meeting_vault_dir(const RosieConfig *cfg);

/* Lifecycle */
void rosie_meeting_record_init(RosieMeetingRecord *r);
void rosie_meeting_record_clear(RosieMeetingRecord *r);
void rosie_meeting_record_free(void *ptr);

/* Create a new meeting ID ("YYYY-MM-DD_HH-MM-SS", unique in vault_dir) and initialize record. */
bool rosie_meeting_create(
    const char             *vault_dir,
    RosieMeetingCaptureMode capture_mode,
    const char             *template_name,
    bool                    archive_audio,
    RosieMeetingRecord     *out
);

/* Strip 1..12 overlapping words repeated at the boundary between `prev_text` and `next_text`
 * (caused by the 1.2 s chunker pre-roll on hard-cut monologue boundaries).
 * Returns a newly allocated deduplicated string (caller frees with `free()`, may be empty ""). */
char *rosie_meeting_strip_overlap_prefix(
    const char *prev_text,
    const char *next_text,
    bool        temporal_overlap
);

/* Crash-safe incremental append helpers (append 1 JSONL line + sync Obsidian .md atomically). */
bool rosie_meeting_append_segment(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    int64_t             duration_ms,
    const char         *speaker,
    const char         *text
);

bool rosie_meeting_append_note(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *text
);

bool rosie_meeting_append_bookmark(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *image_rel,
    const char         *caption
);

bool rosie_meeting_append_qa(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    int64_t             offset_ms,
    const char         *question,
    const char         *answer
);

/* Retroactively rename every segment/summary/action occurrence of `old_name` to `new_name`
 * (appends crash-safe JSONL event + refreshes Obsidian Markdown atomically). Returns updated count. */
size_t rosie_meeting_rename_speaker(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    const char         *old_name,
    const char         *new_name
);

/* Retroactively relabel a single segment (used by AHC re-clustering). */
bool rosie_meeting_relabel_segment(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    size_t              seg_idx,
    const char         *new_speaker
);

bool rosie_meeting_set_summary(
    const char         *vault_dir,
    RosieMeetingRecord *r,
    const char         *template_name,
    const char         *title,
    const char         *summary_md,
    const char         *action_items_md
);

/* Write/refresh the Obsidian-ready `<vault_dir>/<id>.md` file atomically. */
bool rosie_meeting_export_markdown(const char *vault_dir, const RosieMeetingRecord *r);

/* Format `<vault_dir>/<id>.md` or `.jsonl` or `.vma` full path. Caller frees with free(). */
char *rosie_meeting_md_path(const char *vault_dir, const char *id);
char *rosie_meeting_jsonl_path(const char *vault_dir, const char *id);
char *rosie_meeting_audio_path(const char *vault_dir, const RosieMeetingRecord *r);

/* Load a single meeting record by ID from `<vault_dir>/<id>.jsonl`. */
bool rosie_meeting_load(const char *vault_dir, const char *id, RosieMeetingRecord *out);

/* Scan `<vault_dir>` and load all meetings sorted newest-first into `out_records` (RosieMeetingRecord*). */
void rosie_meeting_vault_list(const char *vault_dir, RosieVec *out_records);

/* Return true if `r` matches all whitespace-separated terms in `query` (UTF-8 case-insensitive)
 * across title, summary, action items, quick notes, bookmarks, and raw transcript.
 */
bool rosie_meeting_matches_query(const RosieMeetingRecord *r, const char *query);

/* Permanently delete `<id>.jsonl`, `<id>.md`, `<id>.vma`, and any bookmark PNGs in `assets/`. */
bool rosie_meeting_delete(const char *vault_dir, const char *id);

/* Built-in template catalog */
size_t      rosie_meeting_builtin_template_count(void);
const char *rosie_meeting_builtin_template_name(size_t idx);
const char *rosie_meeting_builtin_template_label(size_t idx);

/* ---------- Pure-C17 Meeting Prompt Builders (zero extra VRAM, reuse Gemma 4 E4B) ---------- */

/* Build system + user prompt to generate Title + Structured Summary + Action Items.
 * Weaves user's Granola-style Quick Notes as priority anchors alongside transcript & bookmarks.
 */
char *rosie_meeting_build_summary_system(const RosieConfig *cfg, const char *template_name);
char *rosie_meeting_build_summary_user(const RosieMeetingRecord *r);

/* Parse structured LLM summary output into clean title, summary body, and `- [ ]` action items. */
void rosie_meeting_parse_summary_output(
    const char *raw_llm,
    char      **title_out,
    char      **summary_out,
    char      **actions_out
);

/* Build Mid-Call / Vault Q&A prompt (`recent_only_ms > 0` scopes to last N ms for "What did I miss?"). */
char *rosie_meeting_build_qa_system(void);
char *rosie_meeting_build_qa_user(
    const RosieMeetingRecord *r,
    const char               *question,
    int64_t                   recent_only_ms
);
/* Live-clock variant: pass `live_now_ms` so "What did I miss?" slices accurately during active calls
 * even before `r->duration_ms` is finalized, with a safe 20 KB rolling context cap. */
char *rosie_meeting_build_qa_user_at(
    const RosieMeetingRecord *r,
    const char               *question,
    int64_t                   recent_only_ms,
    int64_t                   live_now_ms
);

/* Cross-Meeting Local Vault RAG: ranks saved meetings matching `query` and formats a crisp
 * `<= out_cap` grounded context block for Rosie Chat (returns bytes written, 0 if no match). */
size_t rosie_meeting_build_vault_rag_context(
    const char *vault_dir,
    const char *query,
    char       *out,
    size_t      out_cap
);

/* Lightweight pure-C17 detector for high-signal moments (decisions, deadlines, action commitments). */
bool rosie_meeting_detect_key_moment(const char *text);

/* Build 0-VRAM Vision Bookmark prompt (Gemma 4 Audio + Vision on active slide + recent 30 s audio). */
char *rosie_meeting_build_bookmark_system(const RosieConfig *cfg);

/* Build fast live subtitle / real-time translation prompt for System Audio subtitles. */
char *rosie_meeting_build_subtitle_system(const RosieConfig *cfg, bool translate, const char *target_lang);

/* Format milliseconds as "MM:SS" or "H:MM:SS" into `buf`. */
void rosie_meeting_fmt_time(int64_t ms, char *buf, size_t cap);

/* ---------- Milestone 61: Interactive Action Items, Cross-Meeting Task Aggregator & Multi-Format Export ---------- */
typedef struct {
    char   meeting_id[64];
    char   meeting_title[128];
    size_t action_idx;
    char   owner[64];
    char   text[256];
    bool   done;
} RosieMeetingTask;

/* Parse all `- [ ]` / `- [x]` action items from a single meeting record. Returns count written. */
size_t rosie_meeting_parse_actions(const RosieMeetingRecord *r,
                                   RosieMeetingTask         *out,
                                   size_t                    max_out);

/* Toggle action item `action_idx` (`[ ]` <-> `[x]`) in `r`, append crash-safe `"action_toggle"` JSONL
 * event, and refresh Obsidian Markdown atomically. */
bool rosie_meeting_toggle_action(const char         *vault_dir,
                                 RosieMeetingRecord *r,
                                 size_t              action_idx,
                                 bool               *new_done_out);

/* Collect open (or all) action items across EVERY saved meeting in `vault_dir`, optionally filtered by owner. */
size_t rosie_meeting_collect_tasks(const char       *vault_dir,
                                   bool              include_done,
                                   const char       *owner_filter,
                                   RosieMeetingTask *out,
                                   size_t            max_out);

typedef enum {
    ROSIE_EXPORT_MD = 0,
    ROSIE_EXPORT_SRT,
    ROSIE_EXPORT_VTT,
    ROSIE_EXPORT_SLACK,
    ROSIE_EXPORT_JSON
} RosieMeetingExportFmt;

bool  rosie_meeting_parse_export_fmt(const char *s, RosieMeetingExportFmt *out);
/* Render a meeting record into Markdown, SubRip (.srt), WebVTT (.vtt), Slack/Discord mrkdwn, or JSON.
 * Caller frees returned string with free(). */
char *rosie_meeting_export_format(const RosieMeetingRecord *r, RosieMeetingExportFmt fmt);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEETING_H */
