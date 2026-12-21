/* Implementation of XDG runtime state paths, atomic I/O, and RAM/disk dictation history. */
#include "state.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

void vox_paths_init(VoxPaths *p) {
    const char *runtime = g_get_user_runtime_dir();
    const char *data    = g_get_user_data_dir();
    p->dir               = g_build_filename(runtime, "voxtype", NULL);
    p->state_file        = g_build_filename(p->dir, "state", NULL);
    p->ctl_sock          = g_build_filename(p->dir, "volly-ctl.sock", NULL);
    p->audio_sock        = g_build_filename(p->dir, "audio.sock", NULL);
    p->last_text         = g_build_filename(p->dir, "last_text", NULL);
    p->last_notice       = g_build_filename(p->dir, "last_notice.json", NULL);
    p->paused_flag       = g_build_filename(p->dir, "paused", NULL);
    p->pause_buffer      = g_build_filename(p->dir, "pause_buffer.txt", NULL);
    p->tap_timestamp     = g_build_filename(p->dir, "rctrl_tap_ms", NULL);
    p->history_file      = g_build_filename(p->dir, "history.jsonl", NULL);
    p->disk_history_file = g_build_filename(data, "volly", "history.jsonl", NULL);
    p->edit_selection    = g_build_filename(p->dir, "edit_selection.txt", NULL);
    p->live_preview      = g_build_filename(p->dir, "live_preview.txt", NULL);
    p->live_preview_json = g_build_filename(p->dir, "live_preview.json", NULL);
    p->stream_text       = g_build_filename(p->dir, "stream_text.txt", NULL);
    p->auto_submit       = g_build_filename(p->dir, "auto_submit", NULL);
    p->active_lang       = g_build_filename(p->dir, "active_lang", NULL);
    p->lang_chord        = g_build_filename(p->dir, "lang_chord_us", NULL);
    p->ptt_release       = g_build_filename(p->dir, "ptt_release_us", NULL);
    p->wake_session      = g_build_filename(p->dir, "wake_session", NULL);
    p->wake_muted        = g_build_filename(p->dir, "wake_muted", NULL);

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
    g_clear_pointer(&p->live_preview, g_free);
    g_clear_pointer(&p->live_preview_json, g_free);
    g_clear_pointer(&p->stream_text, g_free);
    g_clear_pointer(&p->auto_submit, g_free);
    g_clear_pointer(&p->active_lang, g_free);
    g_clear_pointer(&p->lang_chord, g_free);
    g_clear_pointer(&p->ptt_release, g_free);
    g_clear_pointer(&p->wake_session, g_free);
    g_clear_pointer(&p->wake_muted, g_free);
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

char *vox_active_language(const VoxPaths *p, const VoxConfig *cfg) {
    if (p && p->active_lang) {
        char *cur = vox_read_trimmed(p->active_lang);
        if (cur) return cur;
    }
    if (cfg && cfg->primary_language && *cfg->primary_language) {
        return g_strdup(cfg->primary_language);
    }
    return g_strdup("en");
}

const char *vox_language_display_name(const char *code) {
    if (!code || !*code) return "Auto";
    if (g_ascii_strcasecmp(code, "en") == 0) return "English";
    if (g_ascii_strcasecmp(code, "tr") == 0) return "Türkçe";
    if (g_ascii_strcasecmp(code, "de") == 0) return "Deutsch";
    if (g_ascii_strcasecmp(code, "fr") == 0) return "Français";
    if (g_ascii_strcasecmp(code, "es") == 0) return "Español";
    if (g_ascii_strcasecmp(code, "it") == 0) return "Italiano";
    if (g_ascii_strcasecmp(code, "pt") == 0) return "Português";
    if (g_ascii_strcasecmp(code, "ru") == 0) return "Русский";
    if (g_ascii_strcasecmp(code, "ja") == 0) return "日本語";
    if (g_ascii_strcasecmp(code, "ko") == 0) return "한국어";
    if (g_ascii_strcasecmp(code, "zh") == 0) return "中文";
    if (g_ascii_strcasecmp(code, "nl") == 0) return "Nederlands";
    if (g_ascii_strcasecmp(code, "pl") == 0) return "Polski";
    if (g_ascii_strcasecmp(code, "ar") == 0) return "العربية";
    return code;
}

void vox_history_entry_free(gpointer ptr) {
    VoxHistoryEntry *e = (VoxHistoryEntry *)ptr;
    if (!e) return;
    g_free(e->profile);
    g_free(e->text);
    g_free(e);
}

/* Append one serialized JSONL line to path, trimming to at most `limit` newest lines. */
static void append_jsonl_ring(const char *path, const char *entry_line, int limit) {
    if (!path || !entry_line || limit <= 0) return;

    g_autofree char *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);

    g_autoptr(GString) out = g_string_new(NULL);
    g_autofree char *old = NULL;
    if (g_file_get_contents(path, &old, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(old, "\n", -1);
        g_autoptr(GPtrArray) kept = g_ptr_array_new();
        for (size_t i = 0; lines && lines[i]; i++) {
            if (*lines[i]) g_ptr_array_add(kept, lines[i]);
        }
        size_t max_old = (size_t)(limit - 1);
        size_t start   = (kept->len > max_old) ? (kept->len - max_old) : 0;
        for (size_t i = start; i < kept->len; i++) {
            g_string_append(out, (const char *)g_ptr_array_index(kept, i));
            g_string_append_c(out, '\n');
        }
    }
    g_string_append(out, entry_line);
    g_string_append_c(out, '\n');
    vox_write_atomic(path, out->str);
}

void vox_history_append(
    const VoxPaths  *p,
    const VoxConfig *cfg,
    const char      *text,
    const char      *app_profile
) {
    if (!p || !text || !*text) return;

    int  ram_limit    = cfg ? cfg->history_ram_limit    : 20;
    bool disk_enabled = cfg ? cfg->history_disk_enabled : false;
    int  disk_limit   = cfg ? cfg->history_disk_limit   : 100;

    if (ram_limit <= 0 && (!disk_enabled || disk_limit <= 0)) return;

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

    if (ram_limit > 0) {
        append_jsonl_ring(p->history_file, entry, ram_limit);
    }
    if (disk_enabled && disk_limit > 0 && p->disk_history_file) {
        append_jsonl_ring(p->disk_history_file, entry, disk_limit);
    }
}

static void load_jsonl_into(const char *path, GPtrArray *arr, GHashTable *seen) {
    g_autofree char *raw = NULL;
    if (!path || !g_file_get_contents(path, &raw, NULL, NULL) || !*raw) return;

    g_auto(GStrv) lines = g_strsplit(raw, "\n", -1);
    for (size_t i = 0; lines && lines[i]; i++) {
        if (!*lines[i]) continue;
        g_autoptr(JsonParser) parser = json_parser_new();
        if (!json_parser_load_from_data(parser, lines[i], -1, NULL)) continue;
        JsonNode *root = json_parser_get_root(parser);
        if (!root || !JSON_NODE_HOLDS_OBJECT(root)) continue;
        JsonObject *o = json_node_get_object(root);
        const char *text = json_object_has_member(o, "text") ? json_object_get_string_member(o, "text") : NULL;
        if (!text || !*text) continue;
        int64_t ts = json_object_has_member(o, "ts") ? json_object_get_int_member(o, "ts") : 0;
        const char *prof = json_object_has_member(o, "profile") ? json_object_get_string_member(o, "profile") : "prose";

        g_autofree char *dedupe = g_strdup_printf("%" G_GINT64_FORMAT "|%s", ts, text);
        if (g_hash_table_contains(seen, dedupe)) continue;
        g_hash_table_add(seen, g_steal_pointer(&dedupe));

        VoxHistoryEntry *e = g_new0(VoxHistoryEntry, 1);
        e->ts      = ts;
        e->profile = g_strdup(prof ? prof : "prose");
        e->text    = g_strdup(text);
        g_ptr_array_add(arr, e);
    }
}

static gint cmp_history_newest_first(gconstpointer a, gconstpointer b) {
    const VoxHistoryEntry *ea = *(const VoxHistoryEntry *const *)a;
    const VoxHistoryEntry *eb = *(const VoxHistoryEntry *const *)b;
    if (ea->ts > eb->ts) return -1;
    if (ea->ts < eb->ts) return 1;
    return 0;
}

GPtrArray *vox_history_load(const VoxPaths *p, const VoxConfig *cfg) {
    GPtrArray *arr = g_ptr_array_new_with_free_func(vox_history_entry_free);
    if (!p) return arr;

    g_autoptr(GHashTable) seen = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, NULL);
    /* Load RAM first, then persistent disk history if enabled (or if file exists). */
    load_jsonl_into(p->history_file, arr, seen);
    if ((!cfg || cfg->history_disk_enabled) && p->disk_history_file) {
        load_jsonl_into(p->disk_history_file, arr, seen);
    }
    g_ptr_array_sort(arr, cmp_history_newest_first);
    return arr;
}

void vox_history_clear(const VoxPaths *p, bool include_disk) {
    if (!p) return;
    if (p->history_file) g_unlink(p->history_file);
    if (include_disk && p->disk_history_file) g_unlink(p->disk_history_file);
}
