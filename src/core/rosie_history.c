/* Pure C17 implementation of JSONL dictation history ring buffers (zero GLib / zero json-glib). */
#include "rosie_history.h"
#include "core/rosie_db.h"
#include "core/rosie_sqlite_stores.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

void rosie_history_entry_free(void *ptr) {
    RosieHistoryEntry *e = (RosieHistoryEntry *)ptr;
    if (!e) return;
    free(e->profile);
    free(e->text);
    free(e);
}

static void append_jsonl_ring(const char *path, const char *entry_line, int limit) {
    if (!path || !entry_line || limit <= 0) return;

    char *dir = rosie_fs_dirname(path);
    if (dir) {
        rosie_fs_mkdir_p(dir);
        free(dir);
    }

    RosieStr out;
    rosie_str_init(&out, 1024);

    char *old = rosie_fs_read_file(path, NULL);
    if (old) {
        RosieVec kept;
        rosie_vec_init(&kept, NULL); /* borrows slices inside `old` */
        char *cur = old;
        while (cur && *cur) {
            char *nl = strchr(cur, '\n');
            if (nl) *nl = '\0';
            if (*cur) rosie_vec_push(&kept, cur);
            cur = nl ? (nl + 1) : NULL;
        }
        size_t max_old = (size_t)(limit - 1);
        size_t start   = (kept.len > max_old) ? (kept.len - max_old) : 0;
        for (size_t i = start; i < kept.len; i++) {
            rosie_str_append(&out, (const char *)kept.items[i]);
            rosie_str_append_char(&out, '\n');
        }
        rosie_vec_clear(&kept);
        free(old);
    }

    rosie_str_append(&out, entry_line);
    rosie_str_append_char(&out, '\n');
    rosie_fs_write_atomic(path, out.data, out.len);
    rosie_str_clear(&out);
}

void rosie_history_append(
    const char        *ram_path,
    const char        *disk_path,
    const RosieConfig *cfg,
    const char        *text,
    const char        *app_profile
) {
    if (!text || !*text) return;

    int  ram_limit    = cfg ? cfg->history_ram_limit    : 20;
    bool disk_enabled = cfg ? cfg->history_disk_enabled : false;
    int  disk_limit   = cfg ? cfg->history_disk_limit   : 100;
    if (ram_limit <= 0 && (!disk_enabled || disk_limit <= 0)) return;

    RosieStr line;
    rosie_str_init(&line, strlen(text) + 96);
    rosie_str_append_fmt(&line, "{\"ts\":%" PRId64 ",\"profile\":\"", rosie_time_wall_secs());
    rosie_json_append_escaped(&line, app_profile ? app_profile : "prose");
    rosie_str_append(&line, "\",\"text\":\"");
    rosie_json_append_escaped(&line, text);
    rosie_str_append(&line, "\"}");

    if (ram_limit > 0 && ram_path) {
        append_jsonl_ring(ram_path, line.data, ram_limit);
    }
    if (disk_enabled && disk_limit > 0) {
        RosieDb *sdb = rosie_db_shared();
        if (sdb) {
            (void)rosie_histdb_append(sdb, text, app_profile ? app_profile : "prose",
                                      rosie_time_wall_secs(), (size_t)disk_limit);
        }
        if (disk_path) {
            append_jsonl_ring(disk_path, line.data, disk_limit);
        }
    }
    rosie_str_clear(&line);
}

static void load_jsonl_into(const char *path, RosieVec *out_vec, RosieMap *seen) {
    char *raw = path ? rosie_fs_read_file(path, NULL) : NULL;
    if (!raw || !*raw) {
        free(raw);
        return;
    }

    char *cur = raw;
    while (cur && *cur) {
        char *nl = strchr(cur, '\n');
        if (nl) *nl = '\0';
        if (*cur) {
            char *text = rosie_json_extract_string(cur, "text");
            if (text && *text) {
                int64_t ts = 0;
                (void)rosie_json_extract_int64(cur, "ts", &ts);
                char *prof = rosie_json_extract_string(cur, "profile");

                char *dedupe = rosie_asprintf("%" PRId64 "|%s", ts, text);
                if (dedupe && !rosie_map_has(seen, dedupe)) {
                    rosie_map_set(seen, dedupe, (void *)1);
                    RosieHistoryEntry *e = (RosieHistoryEntry *)calloc(1, sizeof(RosieHistoryEntry));
                    if (e) {
                        e->ts      = ts;
                        e->profile = prof ? prof : rosie_strdup("prose");
                        e->text    = text;
                        prof = NULL;
                        text = NULL;
                        rosie_vec_push(out_vec, e);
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
    const RosieHistoryEntry *ea = *(const RosieHistoryEntry *const *)a;
    const RosieHistoryEntry *eb = *(const RosieHistoryEntry *const *)b;
    if (ea->ts > eb->ts) return -1;
    if (ea->ts < eb->ts) return 1;
    return 0;
}

void rosie_history_load(
    const char        *ram_path,
    const char        *disk_path,
    const RosieConfig *cfg,
    RosieVec          *out_vec
) {
    rosie_vec_init(out_vec, rosie_history_entry_free);
    RosieMap seen;
    rosie_map_init(&seen, NULL);

    if (ram_path) load_jsonl_into(ram_path, out_vec, &seen);
    if (!cfg || cfg->history_disk_enabled) {
        RosieDb *sdb = rosie_db_shared();
        if (sdb) {
            RosieVec db_vec;
            size_t lim = (cfg && cfg->history_disk_limit > 0) ? (size_t)cfg->history_disk_limit : 100u;
            rosie_histdb_load(sdb, lim, &db_vec);
            for (size_t i = 0u; i < db_vec.len; i++) {
                RosieHistoryEntry *src = (RosieHistoryEntry *)db_vec.items[i];
                if (!src || !src->text) continue;
                char *dedupe = rosie_asprintf("%" PRId64 "|%s", src->ts, src->text);
                if (dedupe && !rosie_map_has(&seen, dedupe)) {
                    rosie_map_set(&seen, dedupe, (void *)1);
                    RosieHistoryEntry *cp = (RosieHistoryEntry *)calloc(1u, sizeof(*cp));
                    if (cp) {
                        cp->ts      = src->ts;
                        cp->profile = rosie_strdup(src->profile ? src->profile : "prose");
                        cp->text    = rosie_strdup(src->text);
                        rosie_vec_push(out_vec, cp);
                    }
                }
                free(dedupe);
            }
            rosie_vec_clear(&db_vec);
        }
        if (disk_path) {
            load_jsonl_into(disk_path, out_vec, &seen);
        }
    }
    rosie_map_clear(&seen);

    if (out_vec->len > 1) {
        qsort(out_vec->items, out_vec->len, sizeof(void *), cmp_history_newest_first);
    }
}

void rosie_history_clear(const char *ram_path, const char *disk_path, bool include_disk) {
    if (ram_path) rosie_fs_unlink(ram_path);
    if (include_disk) {
        RosieDb *sdb = rosie_db_shared();
        if (sdb) (void)rosie_histdb_clear(sdb);
        if (disk_path) rosie_fs_unlink(disk_path);
    }
}
