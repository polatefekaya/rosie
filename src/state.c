/* Linux runtime state directory paths delegating atomic I/O & JSONL history to pure-C17 core. */
#include "state.h"

#include "core/rosie_base.h"
#include "core/rosie_history.h"
#include "core/rosie_voice_cmd.h"

#include <glib/gstdio.h>
#include <stdlib.h>
#include <string.h>

void vox_paths_init(VoxPaths *p) {
    const char *runtime = g_get_user_runtime_dir();
    const char *data    = g_get_user_data_dir();
#ifdef ROSIE_ASR_VOXTYPE
    p->dir               = g_build_filename(runtime, "voxtype", NULL);
#else
    p->dir               = g_build_filename(runtime, "rosie", NULL);
#endif
    p->state_file        = g_build_filename(p->dir, "state", NULL);
    p->ctl_sock          = g_build_filename(p->dir, "rosie-ctl.sock", NULL);
    p->audio_sock        = g_build_filename(p->dir, "audio.sock", NULL);
    p->last_text         = g_build_filename(p->dir, "last_text", NULL);
    p->last_notice       = g_build_filename(p->dir, "last_notice.json", NULL);
    p->paused_flag       = g_build_filename(p->dir, "paused", NULL);
    p->pause_buffer      = g_build_filename(p->dir, "pause_buffer.txt", NULL);
    p->tap_timestamp     = g_build_filename(p->dir, "rctrl_tap_ms", NULL);
    p->history_file      = g_build_filename(p->dir, "history.jsonl", NULL);
    p->disk_history_file = g_build_filename(data, "rosie", "history.jsonl", NULL);
    p->edit_selection    = g_build_filename(p->dir, "edit_selection.txt", NULL);
    p->translate_mode    = g_build_filename(p->dir, "translate_mode", NULL);
    p->live_preview      = g_build_filename(p->dir, "live_preview.txt", NULL);
    p->live_preview_json = g_build_filename(p->dir, "live_preview.json", NULL);
    p->stream_text       = g_build_filename(p->dir, "stream_text.txt", NULL);
    p->auto_submit       = g_build_filename(p->dir, "auto_submit", NULL);
    p->active_lang       = g_build_filename(p->dir, "active_lang", NULL);
    p->lang_chord        = g_build_filename(p->dir, "lang_chord_us", NULL);
    p->ptt_release       = g_build_filename(p->dir, "ptt_release_us", NULL);
    p->wake_session      = g_build_filename(p->dir, "wake_session", NULL);
    p->wake_muted        = g_build_filename(p->dir, "wake_muted", NULL);
    p->meeting_cmd       = g_build_filename(p->dir, "meeting.cmd", NULL);
    p->agent_cmd         = g_build_filename(p->dir, "agent.cmd", NULL);
    p->agent_state       = g_build_filename(p->dir, "agent_state", NULL);
    p->agent_status_json = g_build_filename(p->dir, "agent_status.json", NULL);
    p->chat_state        = g_build_filename(p->dir, "chat_state", NULL);

    g_mkdir_with_parents(p->dir, 0700);
}

void vox_paths_clear(VoxPaths *p) {
    if (!p) return;
    g_clear_pointer(&p->dir, g_free);
    g_clear_pointer(&p->state_file, g_free);
    g_clear_pointer(&p->ctl_sock, g_free);
    g_clear_pointer(&p->audio_sock, g_free);
    g_clear_pointer(&p->last_text, g_free);
    g_clear_pointer(&p->last_notice, g_free);
    g_clear_pointer(&p->paused_flag, g_free);
    g_clear_pointer(&p->pause_buffer, g_free);
    g_clear_pointer(&p->tap_timestamp, g_free);
    g_clear_pointer(&p->history_file, g_free);
    g_clear_pointer(&p->disk_history_file, g_free);
    g_clear_pointer(&p->edit_selection, g_free);
    g_clear_pointer(&p->translate_mode, g_free);
    g_clear_pointer(&p->live_preview, g_free);
    g_clear_pointer(&p->live_preview_json, g_free);
    g_clear_pointer(&p->stream_text, g_free);
    g_clear_pointer(&p->auto_submit, g_free);
    g_clear_pointer(&p->active_lang, g_free);
    g_clear_pointer(&p->lang_chord, g_free);
    g_clear_pointer(&p->ptt_release, g_free);
    g_clear_pointer(&p->wake_session, g_free);
    g_clear_pointer(&p->wake_muted, g_free);
    g_clear_pointer(&p->meeting_cmd, g_free);
    g_clear_pointer(&p->agent_cmd, g_free);
    g_clear_pointer(&p->agent_state, g_free);
    g_clear_pointer(&p->agent_status_json, g_free);
    g_clear_pointer(&p->chat_state, g_free);
}

bool vox_write_atomic(const char *path, const char *data) {
    if (!path || !data) return false;
    return rosie_fs_write_atomic(path, data, strlen(data));
}

char *vox_read_trimmed(const char *path) {
    char *raw = rosie_fs_read_file(path, NULL);
    if (!raw) return NULL;
    rosie_str_trim_inplace(raw);
    if (*raw == '\0') {
        free(raw);
        return NULL;
    }
    return raw;
}

int64_t vox_file_mtime_us(const char *path) {
    return rosie_fs_mtime_us(path);
}

bool vox_is_paused(const VoxPaths *p) {
    return p && p->paused_flag && rosie_fs_exists(p->paused_flag);
}

bool vox_append_pause_buffer(const VoxPaths *p, const char *segment) {
    if (!p || !segment) return false;
    char *trimmed = rosie_strdup(segment);
    if (!trimmed) return false;
    rosie_str_trim_inplace(trimmed);
    if (*trimmed == '\0') {
        free(trimmed);
        return true;
    }
    char *existing = vox_read_trimmed(p->pause_buffer);
    char *joined   = existing ? rosie_asprintf("%s %s", existing, trimmed) : rosie_strdup(trimmed);
    free(existing);
    free(trimmed);
    bool ok = vox_write_atomic(p->pause_buffer, joined);
    free(joined);
    return ok;
}

char *vox_active_language(const VoxPaths *p, const VoxConfig *cfg) {
    if (p && p->active_lang) {
        char *cur = vox_read_trimmed(p->active_lang);
        if (cur) return cur;
    }
    if (cfg && cfg->primary_language && *cfg->primary_language) {
        return rosie_strdup(cfg->primary_language);
    }
    return rosie_strdup("en");
}

const char *vox_language_display_name(const char *code) {
    return rosie_language_display_name(code);
}

void vox_history_entry_free(gpointer ptr) {
    rosie_history_entry_free(ptr);
}

void vox_history_append(
    const VoxPaths  *p,
    const VoxConfig *cfg,
    const char      *text,
    const char      *app_profile
) {
    if (!p) return;
    rosie_history_append(p->history_file, p->disk_history_file, cfg, text, app_profile);
}

GPtrArray *vox_history_load(const VoxPaths *p, const VoxConfig *cfg) {
    GPtrArray *arr = g_ptr_array_new_with_free_func(vox_history_entry_free);
    if (!p) return arr;

    RosieVec vec;
    rosie_history_load(p->history_file, p->disk_history_file, cfg, &vec);
    for (size_t i = 0; i < vec.len; i++) {
        RosieHistoryEntry *src = (RosieHistoryEntry *)vec.items[i];
        VoxHistoryEntry *dst   = (VoxHistoryEntry *)calloc(1, sizeof(VoxHistoryEntry));
        if (dst) {
            dst->ts      = src->ts;
            dst->profile = src->profile;
            dst->text    = src->text;
            src->profile = NULL;
            src->text    = NULL;
            g_ptr_array_add(arr, dst);
        }
    }
    rosie_vec_clear(&vec);
    return arr;
}

void vox_history_clear(const VoxPaths *p, bool include_disk) {
    if (!p) return;
    rosie_history_clear(p->history_file, p->disk_history_file, include_disk);
}
