/* Pure C17 implementation of JSONL dictation history ring buffers (zero GLib / zero json-glib). */
#include "volly_history.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

void volly_history_entry_free(void *ptr) {
    VollyHistoryEntry *e = (VollyHistoryEntry *)ptr;
    if (!e) return;
    free(e->profile);
    free(e->text);
    free(e);
}

static void append_jsonl_ring(const char *path, const char *entry_line, int limit) {
    if (!path || !entry_line || limit <= 0) return;

    char *dir = volly_fs_dirname(path);
    if (dir) {
        volly_fs_mkdir_p(dir);
        free(dir);
    }

    VollyStr out;
    volly_str_init(&out, 1024);

    char *old = volly_fs_read_file(path, NULL);
    if (old) {
        VollyVec kept;
        volly_vec_init(&kept, NULL); /* borrows slices inside `old` */
        char *cur = old;
        while (cur && *cur) {
            char *nl = strchr(cur, '\n');
            if (nl) *nl = '\0';
            if (*cur) volly_vec_push(&kept, cur);
            cur = nl ? (nl + 1) : NULL;
        }
        size_t max_old = (size_t)(limit - 1);
        size_t start   = (kept.len > max_old) ? (kept.len - max_old) : 0;
        for (size_t i = start; i < kept.len; i++) {
            volly_str_append(&out, (const char *)kept.items[i]);
            volly_str_append_char(&out, '\n');
        }
        volly_vec_clear(&kept);
        free(old);
    }

    volly_str_append(&out, entry_line);
    volly_str_append_char(&out, '\n');
    volly_fs_write_atomic(path, out.data, out.len);
    volly_str_clear(&out);
}

void volly_history_append(
    const char        *ram_path,
    const char        *disk_path,
    const VollyConfig *cfg,
    const char        *text,
    const char        *app_profile
) {
    if (!text || !*text) return;

    int  ram_limit    = cfg ? cfg->history_ram_limit    : 20;
    bool disk_enabled = cfg ? cfg->history_disk_enabled : false;
    int  disk_limit   = cfg ? cfg->history_disk_limit   : 100;
    if (ram_limit <= 0 && (!disk_enabled || disk_limit <= 0)) return;

    VollyStr line;
    volly_str_init(&line, strlen(text) + 96);
    volly_str_append_fmt(&line, "{\"ts\":%" PRId64 ",\"profile\":\"", volly_time_wall_secs());
    volly_json_append_escaped(&line, app_profile ? app_profile : "prose");
    volly_str_append(&line, "\",\"text\":\"");
    volly_json_append_escaped(&line, text);
    volly_str_append(&line, "\"}");

    if (ram_limit > 0 && ram_path) {
        append_jsonl_ring(ram_path, line.data, ram_limit);
    }
    if (disk_enabled && disk_limit > 0 && disk_path) {
        append_jsonl_ring(disk_path, line.data, disk_limit);
    }
    volly_str_clear(&line);
}

static void load_jsonl_into(const char *path, VollyVec *out_vec, VollyMap *seen) {
    char *raw = path ? volly_fs_read_file(path, NULL) : NULL;
    if (!raw || !*raw) {
        free(raw);
        return;
    }

    char *cur = raw;
    while (cur && *cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = '\0';
        if (*cur) {
            char *text = volly_json_extract_string(cur, "text");
            if (text && *text) {
                int64_t ts = 0;
                (void)volly_json_extract_int64(cur, "ts", &ts);
                char *prof = volly_json_extract_string(cur, "profile");

                char *dedupe = volly_asprintf("%" PRId64 "|%s", ts, text);
                if (dedupe && !volly_map_has(seen, dedupe)) {
                    volly_map_set(seen, dedupe, (void *)1);
                    VollyHistoryEntry *e = (VollyHistoryEntry *)calloc(1, sizeof(VollyHistoryEntry));
                    if (e) {
                        e->ts      = ts;
                        e->profile = prof ? prof : volly_strdup("prose");
                        e->text    = text;
                        prof = NULL;
                        text = NULL;
                        volly_vec_push(out_vec, e);
                    }
                }
                free(dedupe);
                free(prof);
            }
            free(text);
        }
        cur = nl ? (nl + 1) : NULL;
    }
    free(raw);
}

static int cmp_history_newest_first(const void *a, const void *b) {
    const VollyHistoryEntry *ea = *(const VollyHistoryEntry *const *)a;
    const VollyHistoryEntry *eb = *(const VollyHistoryEntry *const *)b;
    if (ea->ts > eb->ts) return -1;
    if (ea->ts < eb->ts) return 1;
    return 0;
}

void volly_history_load(
    const char        *ram_path,
    const char        *disk_path,
    const VollyConfig *cfg,
    VollyVec          *out_vec
) {
    volly_vec_init(out_vec, volly_history_entry_free);
    VollyMap seen;
    volly_map_init(&seen, NULL);

    if (ram_path) load_jsonl_into(ram_path, out_vec, &seen);
    if ((!cfg || cfg->history_disk_enabled) && disk_path) {
        load_jsonl_into(disk_path, out_vec, &seen);
    }
    volly_map_clear(&seen);

    if (out_vec->len > 1) {
        qsort(out_vec->items, out_vec->len, sizeof(void *), cmp_history_newest_first);
    }
}

void volly_history_clear(const char *ram_path, const char *disk_path, bool include_disk) {
    if (ram_path) volly_fs_unlink(ram_path);
    if (include_disk && disk_path) volly_fs_unlink(disk_path);
}
