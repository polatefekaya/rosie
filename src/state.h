/* Runtime state directory paths, atomic file writes, pause buffer, and RAM history.
 *
 * All runtime files live in $XDG_RUNTIME_DIR/voxtype/ (tmpfs / RAM-only), so
 * dictation transcripts and pause buffers are fast and automatically wiped on reboot.
 */
#ifndef VOXGLOW_STATE_H
#define VOXGLOW_STATE_H

#include <glib.h>
#include <stdbool.h>
#include <stdint.h>

typedef struct {
    char *dir;
    char *state_file;
    char *audio_sock;
    char *last_text;
    char *last_notice;
    char *paused_flag;
    char *pause_buffer;
    char *tap_timestamp;
    char *history_file;
    char *edit_selection;    /* Highlighted Wayland text captured by `voxglow edit` */
    char *live_preview;      /* Plain UTF-8 live partial speech preview while recording */
    char *live_preview_json; /* Structured word+loudness JSON for 60 FPS kinetic caption engine */
    char *stream_text;       /* Token-by-token cleaned LLM output streamed during post-process */
    char *auto_submit;       /* Flag set by Enter (`voxglow pause submit`) to press Return after paste */
} VoxPaths;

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

/* Append a cleaned dictation entry to RAM-only history (keeps last 20 entries). */
void vox_history_append(const VoxPaths *p, const char *text, const char *app_profile);

#endif /* VOXGLOW_STATE_H */
