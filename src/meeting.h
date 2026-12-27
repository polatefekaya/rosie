/* Linux Live Meeting Engine, Neural Speaker ID + AHC, Vision Bookmarks, Mid-Call Q&A,
 * Live Subtitles, Opus Playback, Warm Daemon RPC & File Transcribe.
 *
 * Wraps the portable pure-C17 core (`rosie_meeting`, `rosie_meeting_dsp`, `rosie_speaker`,
 * `rosie_loopback`, `rosie_screen`, `rosie_sound`, `rosie_gemma_ctx`) with threaded PipeWire
 * capture, 2-tier priority inference, and optional dynamic Brain (`Qwen3.5-9B`) synthesis.
 */
#ifndef ROSIE_MEETING_ENGINE_H
#define ROSIE_MEETING_ENGINE_H

#include "config.h"
#include "core/rosie_meeting.h"
#include "state.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct VoxMeetingEngine VoxMeetingEngine;

/* Optional external Brain text inference hook (e.g. Qwen3.5-9B via RosieLinuxAgent, 0 duplicate VRAM). */
typedef bool (*VoxMeetingBrainFn)(const char *sys_prompt, const char *user_prompt,
                                  int max_tokens, char *out, size_t out_cap, void *userdata);
/* Optional HUD capture-veil hook so Vision Bookmarks never screenshot Rosie's own overlays. */
typedef bool (*VoxMeetingVeilFn)(bool veiled, void *userdata);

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
    char                    subtitle_speaker[64];
    int64_t                 subtitle_updated_us;
    char                    last_transcript[256];
    char                    last_answer[2048];
    char                    last_question[256];
    int64_t                 answer_updated_us;
    char                    flash_msg[128];
    int64_t                 flash_until_us;
} VoxMeetingSnapshot;

/* Lifecycle */
VoxMeetingEngine *vox_meeting_engine_new(const VoxConfig *cfg, const VoxPaths *paths);
void              vox_meeting_engine_free(VoxMeetingEngine *eng);
void              vox_meeting_engine_reload_config(VoxMeetingEngine *eng, const VoxConfig *cfg);
void              vox_meeting_engine_set_brain(VoxMeetingEngine *eng, VoxMeetingBrainFn fn, void *userdata);
void              vox_meeting_engine_set_veil(VoxMeetingEngine *eng, VoxMeetingVeilFn fn, void *userdata);

/* Session controls (thread-safe, return immediately) */
bool vox_meeting_start(VoxMeetingEngine *eng, RosieMeetingCaptureMode mode_override, bool use_override);
bool vox_meeting_start_subtitles(VoxMeetingEngine *eng);
void vox_meeting_toggle_pause(VoxMeetingEngine *eng);
void vox_meeting_set_dictation_duck(VoxMeetingEngine *eng, bool active);
void vox_meeting_cycle_subtitles(VoxMeetingEngine *eng);
void vox_meeting_set_subtitles(VoxMeetingEngine *eng, RosieSubtitleMode mode);

/* Live superpowers (high-priority worker queue; never blocked behind transcription backlog) */
void   vox_meeting_add_note(VoxMeetingEngine *eng, const char *note_text);
void   vox_meeting_trigger_bookmark(VoxMeetingEngine *eng);
void   vox_meeting_ask(VoxMeetingEngine *eng, const char *question, int64_t recent_only_ms);
void   vox_meeting_clear_answer(VoxMeetingEngine *eng);
size_t vox_meeting_rename_speaker(VoxMeetingEngine *eng, const char *old_name, const char *new_name);

/* Silent background owner ("You") voiceprint learning from regular dictation (0 ms latency, 0 MB VRAM). */
void vox_meeting_learn_owner_voice_async(VoxMeetingEngine *eng, const float *pcm, size_t n_samples);

/* Thread-safe 1:N + 1:1 owner voice verification reusing the daemon's warm CPU speaker encoder. */
bool vox_meeting_verify_owner_pcm(VoxMeetingEngine *eng, const float *pcm, size_t n_samples,
                                  float *sim_out, float *margin_out);

/* Finish meeting & run structured summary with chosen template (`NULL` = config default, `"raw"` = skip LLM). */
typedef void (*VoxMeetingDoneCb)(const char *meeting_id, const char *title, const char *md_path, void *userdata);
void vox_meeting_finish(VoxMeetingEngine *eng, const char *template_name, VoxMeetingDoneCb on_done, void *userdata);
void vox_meeting_cancel(VoxMeetingEngine *eng);

/* Background file transcription triggered from UI File Chooser or daemon RPC. */
void vox_meeting_transcribe_file_async(
    VoxMeetingEngine *eng,
    const char       *file_path,
    const char       *template_name,
    VoxMeetingDoneCb  on_done,
    void             *userdata
);

/* Warm Daemon RPC handlers (eliminates 16 s duplicate Gemma 4 cold-loads from CLI & Vault!).
 * `vox_meeting_rpc_transcribe_via_daemon` returns: 1 = OK, -1 = daemon rejected (e.g. missing/silent), 0 = daemon offline. */
void vox_meeting_handle_rpc(VoxMeetingEngine *eng, const char *rpc_cmd, const char *arg);
int  vox_meeting_rpc_transcribe_via_daemon(const char *file_path, const char *tpl_opt,
                                           char *out_buf, size_t out_cap);
char *vox_meeting_rpc_vault_ask_via_daemon(const char *meeting_id, const char *question);
bool vox_meeting_rpc_vault_resummarize_via_daemon(const char *meeting_id, const char *tpl);

/* Atomic status JSON path (`$XDG_RUNTIME_DIR/rosie/meeting_status.json`). Caller frees with free(). */
char *vox_meeting_status_path(void);

/* Thread-safe 144 Hz UI snapshot read */
void vox_meeting_snapshot(VoxMeetingEngine *eng, VoxMeetingSnapshot *out);
bool vox_meeting_is_active(VoxMeetingEngine *eng);

/* Vault operations (used by Meeting Vault & CLI) */
char *vox_meeting_vault_ask(const VoxConfig *cfg, const RosieMeetingRecord *rec, const char *question);
bool  vox_meeting_vault_resummarize(const VoxConfig *cfg, const char *vault_dir, RosieMeetingRecord *rec, const char *template_name);
bool  vox_meeting_vault_play_slice(const char *vault_dir, const RosieMeetingRecord *rec, int64_t start_ms, int64_t duration_ms);
bool  vox_meeting_vault_play_slice_cancellable(const char *vault_dir, const RosieMeetingRecord *rec,
                                               int64_t start_ms, int64_t duration_ms,
                                               const atomic_bool *cancel);

/* Standalone CLI: transcribe any local WAV/MP3/M4A/OGG/MP4/MKV file into the Meeting Vault + summarize. */
int vox_meeting_transcribe_file(const VoxConfig *cfg, const char *file_path, const char *template_name);

#endif /* ROSIE_MEETING_ENGINE_H */
