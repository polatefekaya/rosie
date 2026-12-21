/* Implementation of XDG runtime state paths, atomic I/O, and RAM-only history. */
#include "state.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#define VOX_HISTORY_LIMIT 20

void vox_paths_init(VoxPaths *p) {
    const char *runtime = g_get_user_runtime_dir();
    p->dir            = g_build_filename(runtime, "voxtype", NULL);
    p->state_file     = g_build_filename(p->dir, "state", NULL);
    p->audio_sock     = g_build_filename(p->dir, "audio.sock", NULL);
    p->last_text      = g_build_filename(p->dir, "last_text", NULL);
    p->last_notice    = g_build_filename(p->dir, "last_notice.json", NULL);
    p->paused_flag    = g_build_filename(p->dir, "paused", NULL);
    p->pause_buffer   = g_build_filename(p->dir, "pause_buffer.txt", NULL);
    p->tap_timestamp  = g_build_filename(p->dir, "rctrl_tap_ms", NULL);
    p->history_file   = g_build_filename(p->dir, "history.jsonl", NULL);
    p->edit_selection      = g_build_filename(p->dir, "edit_selection.txt", NULL);
    p->live_preview        = g_build_filename(p->dir, "live_preview.txt", NULL);
    p->live_preview_markup = g_build_filename(p->dir, "live_preview.pango", NULL);
    p->stream_text         = g_build_filename(p->dir, "stream_text.txt", NULL);
    p->auto_submit         = g_build_filename(p->dir, "auto_submit", NULL);

    g_mkdir_with_parents(p->dir, 0700);
}

void vox_paths_clear(VoxPaths *p) {
    if (!p) return;
    g_clear_pointer(&p->dir, g_free);
    g_clear_pointer(&p->state_file, g_free);
    g_clear_pointer(&p->audio_sock, g_free);
    g_clear_pointer(&p->last_text, g_free);
    g_clear_pointer(&p->last_notice, g_free);
    g_clear_pointer(&p->paused_flag, g_free);
    g_clear_pointer(&p->pause_buffer, g_free);
    g_clear_pointer(&p->tap_timestamp, g_free);
    g_clear_pointer(&p->history_file, g_free);
    g_clear_pointer(&p->edit_selection, g_free);
    g_clear_pointer(&p->live_preview, g_free);
    g_clear_pointer(&p->live_preview_markup, g_free);
    g_clear_pointer(&p->stream_text, g_free);
    g_clear_pointer(&p->auto_submit, g_free);
}

bool vox_write_atomic(const char *path, const char *data) {
    if (!path || !data) return false;
    g_autofree char *tmp = g_strdup_printf("%s.tmp.%d", path, (int)getpid());
    if (!g_file_set_contents(tmp, data, -1, NULL)) {
        g_unlink(tmp);
        return false;
    }
    if (g_rename(tmp, path) != 0) {
        g_unlink(tmp);
        return false;
    }
    return true;
}

char *vox_read_trimmed(const char *path) {
    char *raw = NULL;
    if (!path || !g_file_get_contents(path, &raw, NULL, NULL)) {
        return NULL;
    }
    g_strstrip(raw);
    if (*raw == '\0') {
        g_free(raw);
        return NULL;
    }
    return raw;
}

int64_t vox_file_mtime_us(const char *path) {
    if (!path) return 0;
    struct stat st;
    if (stat(path, &st) != 0) return 0;
    return (int64_t)st.st_mtim.tv_sec * 1000000LL + (int64_t)(st.st_mtim.tv_nsec / 1000LL);
}

bool vox_is_paused(const VoxPaths *p) {
    return p && p->paused_flag && g_file_test(p->paused_flag, G_FILE_TEST_EXISTS);
}

bool vox_append_pause_buffer(const VoxPaths *p, const char *segment) {
    if (!p || !segment) return false;
    g_autofree char *trimmed = g_strdup(segment);
    g_strstrip(trimmed);
    if (*trimmed == '\0') return true;

    g_autofree char *existing = vox_read_trimmed(p->pause_buffer);
    g_autofree char *joined = existing
        ? g_strdup_printf("%s %s", existing, trimmed)
        : g_strdup(trimmed);
    return vox_write_atomic(p->pause_buffer, joined);
}

void vox_history_append(const VoxPaths *p, const char *text, const char *app_profile) {
    if (!p || !text || !*text) return;

    /* Encode one compact JSON line using json-glib so quotes/newlines escape safely. */
    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "ts");
    json_builder_add_int_value(b, g_get_real_time() / 1000000LL);
    json_builder_set_member_name(b, "profile");
    json_builder_add_string_value(b, app_profile ? app_profile : "prose");
    json_builder_set_member_name(b, "text");
    json_builder_add_string_value(b, text);
    json_builder_end_object(b);

    g_autoptr(JsonNode) root = json_builder_get_root(b);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    g_autofree char *entry = json_generator_to_data(gen, NULL);

    /* Keep only the most recent VOX_HISTORY_LIMIT lines in RAM. */
    g_autoptr(GString) out = g_string_new(NULL);
    g_autofree char *old = NULL;
    if (g_file_get_contents(p->history_file, &old, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(old, "\n", -1);
        size_t count = 0;
        while (lines && lines[count]) count++;
        /* Count non-empty lines */
        g_autoptr(GPtrArray) kept = g_ptr_array_new();
        for (size_t i = 0; i < count; i++) {
            if (*lines[i]) g_ptr_array_add(kept, lines[i]);
        }
        size_t start = (kept->len >= VOX_HISTORY_LIMIT) ? (kept->len - (VOX_HISTORY_LIMIT - 1)) : 0;
        for (size_t i = start; i < kept->len; i++) {
            g_string_append(out, (const char *)g_ptr_array_index(kept, i));
            g_string_append_c(out, '\n');
        }
    }
    g_string_append(out, entry);
    g_string_append_c(out, '\n');
    vox_write_atomic(p->history_file, out->str);
}
