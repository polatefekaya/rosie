/* Linux Live Meeting Engine, Vision Bookmarks, Mid-Call Q&A, Subtitles, Opus Playback & File Transcribe.
 *
 * Wraps the portable pure-C17 core (`rosie_meeting`, `rosie_meeting_dsp`, `rosie_loopback`,
 * `rosie_screen`, `rosie_sound`, `rosie_gemma_ctx`) with threaded PipeWire capture and async
 * Gemma 4 inference so the 144 Hz Wayland HUD never blocks.
 */
#ifndef ROSIE_MEETING_ENGINE_H
#define ROSIE_MEETING_ENGINE_H

#include "config.h"
#include "core/rosie_meeting.h"
#include "state.h"

#include <stdbool.h>
#include <stdint.h>

typedef struct VoxMeetingEngine VoxMeetingEngine;

typedef struct {
    bool                    active;
    bool                    paused;
    bool                    summarizing;
    bool                    asking;
    bool                    bookmarking;
    RosieMeetingCaptureMode capture_mode;
    RosieSubtitleMode       subtitle_mode;
    int64_t                 elapsed_ms;
    float                   you_level;      /* [0..1] mic visual level */
    float                   other_level;    /* [0..1] system audio visual level */
    size_t                  segment_count;
    size_t                  note_count;
    size_t                  bookmark_count;
    char                    meeting_id[64];
    char                    title[128];
    char                    subtitle_text[512];
    char                    subtitle_speaker[32];
    int64_t                 subtitle_updated_us;
    char                    last_answer[2048];
    char                    last_question[256];
    int64_t                 answer_updated_us;
    char                    flash_msg[128]; /* brief corner confirmation ("★ Bookmark saved", etc.) */
    int64_t                 flash_until_us;
} VoxMeetingSnapshot;

/* Lifecycle */
VoxMeetingEngine *vox_meeting_engine_new(const VoxConfig *cfg, const VoxPaths *paths);
void              vox_meeting_engine_free(VoxMeetingEngine *eng);
void              vox_meeting_engine_reload_config(VoxMeetingEngine *eng, const VoxConfig *cfg);

/* Session controls (thread-safe, return immediately) */
bool vox_meeting_start(VoxMeetingEngine *eng, RosieMeetingCaptureMode mode_override, bool use_override);
bool vox_meeting_start_subtitles(VoxMeetingEngine *eng);
void vox_meeting_toggle_pause(VoxMeetingEngine *eng);
void vox_meeting_set_dictation_duck(VoxMeetingEngine *eng, bool active);
void vox_meeting_cycle_subtitles(VoxMeetingEngine *eng);
void vox_meeting_set_subtitles(VoxMeetingEngine *eng, RosieSubtitleMode mode);

/* Live superpowers (run asynchronously on worker thread, update snapshot + tactile SFX) */
void vox_meeting_add_note(VoxMeetingEngine *eng, const char *note_text);
void vox_meeting_trigger_bookmark(VoxMeetingEngine *eng);
void vox_meeting_ask(VoxMeetingEngine *eng, const char *question, int64_t recent_only_ms);
void vox_meeting_clear_answer(VoxMeetingEngine *eng);

/* Finish meeting & run structured summary with chosen template (`NULL` = config default, `"raw"` = skip LLM).
 * Optional `on_done` invoked on GLib main loop when summary completes.
 */
typedef void (*VoxMeetingDoneCb)(const char *meeting_id, const char *title, const char *md_path, void *userdata);
void vox_meeting_finish(VoxMeetingEngine *eng, const char *template_name, VoxMeetingDoneCb on_done, void *userdata);
void vox_meeting_cancel(VoxMeetingEngine *eng);

/* Background file transcription triggered from UI File Chooser (zero terminal needed!). */
void vox_meeting_transcribe_file_async(
    VoxMeetingEngine *eng,
    const char       *file_path,
    const char       *template_name,
    VoxMeetingDoneCb  on_done,
    void             *userdata
);

/* Thread-safe 144 Hz UI snapshot read */
void vox_meeting_snapshot(VoxMeetingEngine *eng, VoxMeetingSnapshot *out);
bool vox_meeting_is_active(VoxMeetingEngine *eng);

/* Vault operations (used by Upgraded History Picker & CLI) */
char *vox_meeting_vault_ask(const VoxConfig *cfg, const RosieMeetingRecord *rec, const char *question);
bool  vox_meeting_vault_resummarize(const VoxConfig *cfg, const char *vault_dir, RosieMeetingRecord *rec, const char *template_name);
bool  vox_meeting_vault_play_slice(const char *vault_dir, const RosieMeetingRecord *rec, int64_t start_ms, int64_t duration_ms);

/* Standalone CLI: transcribe any local WAV/MP3/M4A/OGG/MP4/MKV file into the Meeting Vault + summarize. */
int vox_meeting_transcribe_file(const VoxConfig *cfg, const char *file_path, const char *template_name);

#endif /* ROSIE_MEETING_ENGINE_H */
