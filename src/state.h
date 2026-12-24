/* Runtime state directory paths, atomic file writes, pause buffer, and RAM/disk history.
 *
 * Runtime files live in $XDG_RUNTIME_DIR/voxtype/ (tmpfs / RAM-only), so transient
 * state and RAM history are fast and wiped automatically on reboot. Optional persistent
 * disk history lives in $XDG_DATA_HOME/rosie/history.jsonl (enabled via [history]).
 */
#ifndef ROSIE_STATE_H
#define ROSIE_STATE_H

#include "config.h"

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char *dir;
    char *state_file;
    char *ctl_sock;          /* Unix control socket for built-in ASR daemon (start/stop/toggle/cancel) */
    char *audio_sock;
    char *last_text;
    char *last_notice;
    char *paused_flag;
    char *pause_buffer;
    char *tap_timestamp;
    char *history_file;      /* RAM-only session history (tmpfs) */
    char *disk_history_file; /* Optional persistent disk history (~/.local/share/rosie/history.jsonl) */
    char *edit_selection;    /* Highlighted Wayland text captured by `rosie edit` */
    char *translate_mode;    /* Flag set by `rosie translate` for one-pass speech-to-translated-text */
    char *live_preview;      /* Plain UTF-8 live partial speech preview while recording */
    char *live_preview_json; /* Structured word+loudness JSON for 144 Hz kinetic caption engine */
    char *stream_text;       /* Token-by-token cleaned LLM output streamed during post-process */
    char *auto_submit;       /* Flag set by Enter (`rosie pause submit`) to press Return after paste */
    char *active_lang;       /* Active spoken language code ("en" / "tr") set by `rosie lang` */
    char *lang_chord;        /* Monotonic timestamp (us) of latest 3-key language chord (chord disambiguation) */
    char *ptt_release;       /* Monotonic timestamp (us) of latest PTT key release */
    char *wake_session;      /* Flag set while recording was started hands-free by wake-word */
    char *wake_muted;        /* Flag set by `rosie wake off|toggle` to mute wake-word listening */
    char *meeting_cmd;       /* Atomic IPC command file for live Meeting Mode (`rosie meeting ...`) */
    char *agent_cmd;         /* Atomic IPC command file for live Hybrid Agent (`rosie agent ...`) */
    char *agent_state;       /* Current live agent state (`idle|running|confirming|asking|...`) */
    char *agent_status_json; /* Live JSON status snapshot for `rosie agent status` */
    char *chat_state;        /* `"active"` while continuous hands-free voice chat mode is active */
} VoxPaths;

typedef struct {
    int64_t ts;
    char   *profile;
    char   *text;
} VoxHistoryEntry;

/* Populate all runtime paths and ensure the runtime directory exists. */
void vox_paths_init(VoxPaths *p);
void vox_paths_clear(VoxPaths *p);

/* Atomic write (<path>.tmp + rename) so concurrent readers never see partial files. */
bool vox_write_atomic(const char *path, const char *data);

/* Read and trim a text file. Returns NULL if missing/empty; caller frees with g_free(). */
char *vox_read_trimmed(const char *path);

/* Return file modification time in microseconds, or 0 if missing. */
int64_t vox_file_mtime_us(const char *path);

/* Pause helpers */
bool vox_is_paused(const VoxPaths *p);
bool vox_append_pause_buffer(const VoxPaths *p, const char *segment);

/* Active language helpers (defaults to cfg->primary_language when unset). */
char       *vox_active_language(const VoxPaths *p, const VoxConfig *cfg);
const char *vox_language_display_name(const char *code);

/* History helpers (configurable RAM + optional persistent disk ring buffers). */
void       vox_history_entry_free(gpointer ptr);
void       vox_history_append(const VoxPaths *p, const VoxConfig *cfg, const char *text, const char *app_profile);
GPtrArray *vox_history_load(const VoxPaths *p, const VoxConfig *cfg); /* newest-first VoxHistoryEntry* */
void       vox_history_clear(const VoxPaths *p, bool include_disk);

#endif /* ROSIE_STATE_H */
