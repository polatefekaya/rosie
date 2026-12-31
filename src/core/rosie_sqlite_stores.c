/* Pure C17 Unified SQLite Persistence Stores, Lossless Migrator & Cross-Everything FTS5 Search. */
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_embedder.h"

#include <ctype.h>
#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <dirent.h>
#  include <sys/stat.h>
#endif

/* ---------- Shared Internal Helpers ---------- */

static const char *col_str(sqlite3_stmt *st, int idx) {
    const unsigned char *t = sqlite3_column_text(st, idx);
    return t ? (const char *)t : "";
}

static bool has_suffix_ci(const char *s, const char *suf) {
    if (!s || !suf) return false;
    size_t ns = strlen(s), nf = strlen(suf);
    if (ns < nf) return false;
    return rosie_str_ieq(s + ns - nf, suf);
}

static void normalize_key(const char *in, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!in) return;
    char *folded = rosie_db_fold_utf8(in);
    if (!folded) return;
    size_t w = 0u;
    bool prev_sep = true;
    for (const char *p = folded; *p && w + 1u < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c)) {
            out[w++] = (char)c;
            prev_sep = false;
        } else if (!prev_sep && w + 1u < cap) {
            out[w++] = '_';
            prev_sep = true;
        }
    }
    while (w > 0u && out[w - 1u] == '_') w--;
    out[w] = '\0';
    free(folded);
}

static void compact_snippet(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    out[0] = '\0';
    if (!src) return;
    size_t w = 0u;
    bool prev_sp = true;
    for (const char *p = src; *p && w + 1u < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '\r' || c == '\n' || c == '\t' || c == ' ') {
            if (!prev_sp) {
                out[w++] = ' ';
                prev_sp = true;
            }
        } else if (c >= 0x20u) {
            out[w++] = (char)c;
            prev_sp = false;
        }
    }
    while (w > 0u && out[w - 1u] == ' ') w--;
    out[w] = '\0';
}

/* Portable directory file enumerator (non-recursive) calling `cb(name, full_path, ud)`. */
typedef void (*DirFileCb)(const char *name, const char *full_path, bool is_dir, void *ud);

static void iterate_dir(const char *dir, DirFileCb cb, void *ud) {
    if (!dir || !*dir || !cb) return;
#ifdef _WIN32
    char *pat = rosie_fs_join(dir, "*");
    if (!pat) return;
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    free(pat);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        bool is_d = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        char *full = rosie_fs_join(dir, fd.cFileName);
        if (full) {
            cb(fd.cFileName, full, is_d, ud);
            free(full);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char *full = rosie_fs_join(dir, de->d_name);
        if (!full) continue;
        struct stat st;
        bool is_d = (stat(full, &st) == 0 && S_ISDIR(st.st_mode));
        cb(de->d_name, full, is_d, ud);
        free(full);
    }
    closedir(d);
#endif
}

static bool kv_get_blob_locked(RosieDb *db, const char *ns, const char *key,
                               uint8_t **out_data, size_t *out_len) {
    if (out_data) *out_data = NULL;
    if (out_len)  *out_len  = 0u;
    if (!db || !db->handle || !ns || !key) return false;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT payload FROM kv_blobs WHERE namespace = ? AND rel_key = ?;",
            -1, &st, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st, 1, ns, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, key, -1, SQLITE_TRANSIENT);
    bool found = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const void *p = sqlite3_column_blob(st, 0);
        int n = sqlite3_column_bytes(st, 0);
        if (n >= 0) {
            uint8_t *buf = (uint8_t *)malloc((size_t)n + 1u);
            if (buf) {
                if (n > 0 && p) memcpy(buf, p, (size_t)n);
                buf[n] = 0u;
                if (out_data) *out_data = buf;
                else free(buf);
                if (out_len) *out_len = (size_t)n;
                found = true;
            }
        }
    }
    sqlite3_finalize(st);
    return found;
}

static bool kv_put_blob_locked(RosieDb *db, const char *ns, const char *key,
                               const uint8_t *data, size_t len) {
    if (!db || !db->handle || !ns || !key) return false;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "INSERT INTO kv_blobs(namespace, rel_key, payload, updated_s) VALUES(?, ?, ?, ?) "
            "ON CONFLICT(namespace, rel_key) DO UPDATE SET payload = excluded.payload, updated_s = excluded.updated_s;",
            -1, &st, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st, 1, ns, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, key, -1, SQLITE_TRANSIENT);
    sqlite3_bind_blob(st, 3, data ? (const void *)data : (const void *)"", (int)len, SQLITE_TRANSIENT);
    sqlite3_bind_int64(st, 4, (sqlite3_int64)rosie_time_wall_secs());
    bool ok = (sqlite3_step(st) == SQLITE_DONE);
    sqlite3_finalize(st);
    return ok;
}

static bool kv_exists_locked(RosieDb *db, const char *ns, const char *key) {
    if (!db || !db->handle || !ns || !key) return false;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT 1 FROM kv_blobs WHERE namespace = ? AND rel_key = ?;",
            -1, &st, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(st, 1, ns, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(st, 2, key, -1, SQLITE_TRANSIENT);
    bool ex = (sqlite3_step(st) == SQLITE_ROW);
    sqlite3_finalize(st);
    return ex;
}

/* =========================================================================
 * 1. Chat Store SQLite Vtable (`rosie_store_sqlite_ops()`) + FTS5 Index
 * ========================================================================= */

static bool sq_chat_read_blob(void *ctx, const char *rel_key, uint8_t **out_data, size_t *out_len) {
    RosieDb *db = (RosieDb *)ctx;
    if (!db || !db->handle || !rel_key) return false;
    rosie_db_lock(db);
    bool ok = kv_get_blob_locked(db, "chat_store", rel_key, out_data, out_len);
    rosie_db_unlock(db);
    return ok;
}

static bool sq_chat_write_blob(void *ctx, const char *rel_key, const uint8_t *data, size_t len) {
    RosieDb *db = (RosieDb *)ctx;
    if (!db || !db->handle || !rel_key) return false;
    rosie_db_lock(db);
    bool ok = kv_put_blob_locked(db, "chat_store", rel_key, data, len);
    rosie_db_unlock(db);
    return ok;
}

static bool sq_chat_delete_blob(void *ctx, const char *rel_key) {
    RosieDb *db = (RosieDb *)ctx;
    if (!db || !db->handle || !rel_key) return false;
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db->handle,
            "DELETE FROM kv_blobs WHERE namespace = 'chat_store' AND rel_key = ?;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, rel_key, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(st) == SQLITE_DONE);
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return ok;
}

static bool sq_chat_exists(void *ctx, const char *rel_key) {
    RosieDb *db = (RosieDb *)ctx;
    if (!db || !db->handle || !rel_key) return false;
    rosie_db_lock(db);
    bool ex = kv_exists_locked(db, "chat_store", rel_key);
    rosie_db_unlock(db);
    return ex;
}

static const RosieStoreOps k_sqlite_store_ops = {
    .name        = "sqlite",
    .read_blob   = sq_chat_read_blob,
    .write_blob  = sq_chat_write_blob,
    .delete_blob = sq_chat_delete_blob,
    .exists      = sq_chat_exists,
    .destroy     = NULL /* Caller owns shared RosieDb* */
};

const RosieStoreOps *rosie_store_sqlite_ops(void) {
    return &k_sqlite_store_ops;
}

bool rosie_chatdb_index_msg(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *session_id,
                            const char *title_opt,
                            const char *role,
                            const char *speaker,
                            const char *content,
                            const char *tool_opt,
                            int64_t ts_opt) {
    if (!db || !db->handle || !authz || !session_id || !*session_id || !content || !*content) return false;
    if ((authz->caps_mask & ROSIE_CAP_CHAT) == 0u) return false;
    if (authz->incognito) return true;

    const char *ident = authz->identity_id[0] ? authz->identity_id : "owner";
    int64_t ts = (ts_opt > 0) ? ts_opt : rosie_time_wall_secs();
    char *folded = rosie_db_fold_utf8(content);
    char *folded_title = rosie_db_fold_utf8(title_opt ? title_opt : "");
    if (!folded || !folded_title) {
        free(folded);
        free(folded_title);
        return false;
    }

    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) {
        sqlite3_stmt *ss = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO chat_sessions(identity_id, session_id, title, summary, created_s, updated_s, msg_count) "
                "VALUES(?, ?, ?, '', ?, ?, 1) "
                "ON CONFLICT(identity_id, session_id) DO UPDATE SET "
                "title = CASE WHEN excluded.title != '' THEN excluded.title ELSE chat_sessions.title END, "
                "updated_s = excluded.updated_s, msg_count = chat_sessions.msg_count + 1;",
                -1, &ss, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ss, 1, ident, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ss, 2, session_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ss, 3, title_opt ? title_opt : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(ss, 4, (sqlite3_int64)ts);
            sqlite3_bind_int64(ss, 5, (sqlite3_int64)ts);
            ok = (sqlite3_step(ss) == SQLITE_DONE);
            sqlite3_finalize(ss);
        } else {
            ok = false;
        }
    }
    int64_t msg_id = 0;
    if (ok) {
        sqlite3_stmt *ms = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO chat_messages(identity_id, session_id, role, speaker, content, folded_text, tool_name, ts) "
                "VALUES(?, ?, ?, ?, ?, ?, ?, ?);",
                -1, &ms, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ms, 1, ident, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 2, session_id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 3, role ? role : "user", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 4, speaker ? speaker : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 5, content, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 6, folded, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ms, 7, tool_opt ? tool_opt : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(ms, 8, (sqlite3_int64)ts);
            ok = (sqlite3_step(ms) == SQLITE_DONE);
            if (ok) msg_id = (int64_t)sqlite3_last_insert_rowid(db->handle);
            sqlite3_finalize(ms);
        } else {
            ok = false;
        }
    }
    if (ok && msg_id > 0) {
        sqlite3_stmt *fs = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO chat_messages_fts(rowid, title, speaker, folded_text) VALUES(?, ?, ?, ?);",
                -1, &fs, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(fs, 1, (sqlite3_int64)msg_id);
            sqlite3_bind_text(fs, 2, folded_title, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(fs, 3, speaker ? speaker : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(fs, 4, folded, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(fs) == SQLITE_DONE);
            sqlite3_finalize(fs);
        } else {
            ok = false;
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);

    free(folded);
    free(folded_title);
    return ok;
}

size_t rosie_chatdb_search(RosieDb *db,
                           const RosieAuthzCtx *authz,
                           const char *query,
                           RosieChatSearchHit *hits_out,
                           size_t max_hits) {
    if (!db || !db->handle || !authz || !query || !hits_out || max_hits == 0u) return 0u;
    if ((authz->caps_mask & ROSIE_CAP_CHAT) == 0u) return 0u;

    char fts_q[256];
    if (!rosie_db_build_fts_query(query, fts_q, sizeof(fts_q))) return 0u;
    const char *ident = authz->identity_id[0] ? authz->identity_id : "owner";

    size_t count = 0u;
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT m.session_id, COALESCE(s.title, ''), m.speaker, m.content, m.ts, "
            "       (-bm25(chat_messages_fts)) AS sc "
            "FROM chat_messages_fts "
            "JOIN chat_messages m ON m.msg_id = chat_messages_fts.rowid "
            "LEFT JOIN chat_sessions s ON s.identity_id = m.identity_id AND s.session_id = m.session_id "
            "WHERE chat_messages_fts MATCH ? AND m.identity_id = ? "
            "ORDER BY bm25(chat_messages_fts) ASC, m.ts DESC LIMIT ?;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(st, 2, ident, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 3, (int)max_hits);
        while (count < max_hits && sqlite3_step(st) == SQLITE_ROW) {
            RosieChatSearchHit *h = &hits_out[count++];
            memset(h, 0, sizeof(*h));
            rosie_strlcpy(h->session_id, col_str(st, 0), sizeof(h->session_id));
            rosie_strlcpy(h->title, col_str(st, 1), sizeof(h->title));
            rosie_strlcpy(h->speaker, col_str(st, 2), sizeof(h->speaker));
            compact_snippet(col_str(st, 3), h->snippet, sizeof(h->snippet));
            h->ts    = (int64_t)sqlite3_column_int64(st, 4);
            h->score = (float)sqlite3_column_double(st, 5);
            if (h->score <= 0.0f) h->score = 1.0f;
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return count;
}

typedef struct {
    RosieDb   *db;
    const char *prefix;
    uint32_t   imported;
} ChatImportCtx;

static void chat_import_file_cb(const char *name, const char *full_path, bool is_dir, void *ud) {
    ChatImportCtx *c = (ChatImportCtx *)ud;
    if (!c || !name || !full_path) return;
    char rel[320];
    snprintf(rel, sizeof(rel), "%s/%s", c->prefix, name);
    if (is_dir) {
        ChatImportCtx sub = { .db = c->db, .prefix = rel, .imported = 0u };
        iterate_dir(full_path, chat_import_file_cb, &sub);
        c->imported += sub.imported;
        return;
    }
    if (!has_suffix_ci(name, ".jsonl")) return;
    rosie_db_lock(c->db);
    bool exists = kv_exists_locked(c->db, "chat_store", rel);
    rosie_db_unlock(c->db);
    if (exists) return;

    size_t len = 0u;
    char *raw = rosie_fs_read_file(full_path, &len);
    if (!raw) return;
    rosie_db_lock(c->db);
    bool ok = kv_put_blob_locked(c->db, "chat_store", rel, (const uint8_t *)raw, len);
    rosie_db_unlock(c->db);
    free(raw);
    if (ok) c->imported++;
}

uint32_t rosie_chatdb_import_legacy_dir(RosieDb *db, const char *root_dir) {
    if (!db || !db->handle || !root_dir || !*root_dir) return 0u;
    uint32_t total = 0u;
    const char *subs[2] = { "memory", "chats" };
    for (size_t i = 0u; i < 2u; i++) {
        char *sub = rosie_fs_join(root_dir, subs[i]);
        if (!sub) continue;
        ChatImportCtx ctx = { .db = db, .prefix = subs[i], .imported = 0u };
        iterate_dir(sub, chat_import_file_cb, &ctx);
        total += ctx.imported;
        free(sub);
    }
    return total;
}

/* =========================================================================
 * 2. Meeting Vault SQLite Store
 * ========================================================================= */

static bool meeting_db_upsert_locked(RosieDb *db, const RosieMeetingRecord *r) {
    if (!db || !db->handle || !r || !r->id || !*r->id) return false;
    int64_t now_s = rosie_time_wall_secs();
    const char *title = (r->title && *r->title) ? r->title : r->id;

    sqlite3_stmt *ms = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "INSERT INTO meetings(id, title, created_ts, duration_ms, template_name, capture_mode, "
            "                     audio_rel, summary_md, action_items_md, updated_s) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(id) DO UPDATE SET "
            "title=excluded.title, created_ts=excluded.created_ts, duration_ms=excluded.duration_ms, "
            "template_name=excluded.template_name, capture_mode=excluded.capture_mode, "
            "audio_rel=excluded.audio_rel, summary_md=excluded.summary_md, "
            "action_items_md=excluded.action_items_md, updated_s=excluded.updated_s;",
            -1, &ms, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(ms, 1, r->id, -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ms, 2, title, -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(ms, 3, (sqlite3_int64)r->created_ts);
    sqlite3_bind_int64(ms, 4, (sqlite3_int64)r->duration_ms);
    sqlite3_bind_text(ms, 5, r->template_name ? r->template_name : "general", -1, SQLITE_TRANSIENT);
    sqlite3_bind_int(ms, 6, (int)r->capture_mode);
    sqlite3_bind_text(ms, 7, r->audio_rel ? r->audio_rel : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ms, 8, r->summary_md ? r->summary_md : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(ms, 9, r->action_items_md ? r->action_items_md : "", -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(ms, 10, (sqlite3_int64)now_s);
    bool ok = (sqlite3_step(ms) == SQLITE_DONE);
    sqlite3_finalize(ms);
    if (!ok) return false;

    /* Replace child rows cleanly inside the ACID transaction */
    static const char *const k_del_children[] = {
        "DELETE FROM meeting_segments WHERE meeting_id = ?;",
        "DELETE FROM meeting_notes WHERE meeting_id = ?;",
        "DELETE FROM meeting_bookmarks WHERE meeting_id = ?;",
        "DELETE FROM meeting_qas WHERE meeting_id = ?;",
        "DELETE FROM meeting_tasks WHERE meeting_id = ?;",
        "DELETE FROM meetings_fts WHERE meeting_id = ?;"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_del_children); i++) {
        sqlite3_stmt *ds = NULL;
        if (sqlite3_prepare_v2(db->handle, k_del_children[i], -1, &ds, NULL) != SQLITE_OK) return false;
        sqlite3_bind_text(ds, 1, r->id, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(ds) == SQLITE_DONE);
        sqlite3_finalize(ds);
        if (!ok) return false;
    }

    RosieStr fts_body;
    rosie_str_init(&fts_body, 1024u);
    if (r->summary_md && *r->summary_md) {
        rosie_str_append(&fts_body, r->summary_md);
        rosie_str_append_char(&fts_body, '\n');
    }
    if (r->action_items_md && *r->action_items_md) {
        rosie_str_append(&fts_body, r->action_items_md);
        rosie_str_append_char(&fts_body, '\n');
    }

    if (r->segments.len > 0u) {
        sqlite3_stmt *ss = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO meeting_segments(meeting_id, seq, offset_ms, duration_ms, speaker, text) "
                "VALUES(?, ?, ?, ?, ?, ?);", -1, &ss, NULL) != SQLITE_OK) {
            rosie_str_clear(&fts_body);
            return false;
        }
        for (size_t i = 0u; i < r->segments.len; i++) {
            const RosieMeetingSegment *seg = (const RosieMeetingSegment *)r->segments.items[i];
            if (!seg) continue;
            sqlite3_reset(ss);
            sqlite3_bind_text(ss, 1, r->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ss, 2, (int)i);
            sqlite3_bind_int64(ss, 3, (sqlite3_int64)seg->offset_ms);
            sqlite3_bind_int64(ss, 4, (sqlite3_int64)seg->duration_ms);
            sqlite3_bind_text(ss, 5, seg->speaker ? seg->speaker : "Speaker", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ss, 6, seg->text ? seg->text : "", -1, SQLITE_TRANSIENT);
            if (sqlite3_step(ss) != SQLITE_DONE) {
                sqlite3_finalize(ss);
                rosie_str_clear(&fts_body);
                return false;
            }
            if (seg->speaker) { rosie_str_append(&fts_body, seg->speaker); rosie_str_append(&fts_body, ": "); }
            if (seg->text)    { rosie_str_append(&fts_body, seg->text);    rosie_str_append_char(&fts_body, '\n'); }
        }
        sqlite3_finalize(ss);
    }

    if (r->notes.len > 0u) {
        sqlite3_stmt *ns = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO meeting_notes(meeting_id, offset_ms, text) VALUES(?, ?, ?);",
                -1, &ns, NULL) != SQLITE_OK) {
            rosie_str_clear(&fts_body);
            return false;
        }
        for (size_t i = 0u; i < r->notes.len; i++) {
            const RosieMeetingNote *n = (const RosieMeetingNote *)r->notes.items[i];
            if (!n) continue;
            sqlite3_reset(ns);
            sqlite3_bind_text(ns, 1, r->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(ns, 2, (sqlite3_int64)n->offset_ms);
            sqlite3_bind_text(ns, 3, n->text ? n->text : "", -1, SQLITE_TRANSIENT);
            if (sqlite3_step(ns) != SQLITE_DONE) { sqlite3_finalize(ns); rosie_str_clear(&fts_body); return false; }
            if (n->text) { rosie_str_append(&fts_body, n->text); rosie_str_append_char(&fts_body, '\n'); }
        }
        sqlite3_finalize(ns);
    }

    if (r->bookmarks.len > 0u) {
        sqlite3_stmt *bs = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO meeting_bookmarks(meeting_id, offset_ms, image_rel, caption) VALUES(?, ?, ?, ?);",
                -1, &bs, NULL) != SQLITE_OK) {
            rosie_str_clear(&fts_body);
            return false;
        }
        for (size_t i = 0u; i < r->bookmarks.len; i++) {
            const RosieMeetingBookmark *b = (const RosieMeetingBookmark *)r->bookmarks.items[i];
            if (!b) continue;
            sqlite3_reset(bs);
            sqlite3_bind_text(bs, 1, r->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(bs, 2, (sqlite3_int64)b->offset_ms);
            sqlite3_bind_text(bs, 3, b->image_rel ? b->image_rel : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(bs, 4, b->caption ? b->caption : "", -1, SQLITE_TRANSIENT);
            if (sqlite3_step(bs) != SQLITE_DONE) { sqlite3_finalize(bs); rosie_str_clear(&fts_body); return false; }
            if (b->caption) { rosie_str_append(&fts_body, b->caption); rosie_str_append_char(&fts_body, '\n'); }
        }
        sqlite3_finalize(bs);
    }

    if (r->qas.len > 0u) {
        sqlite3_stmt *qs = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO meeting_qas(meeting_id, offset_ms, question, answer) VALUES(?, ?, ?, ?);",
                -1, &qs, NULL) != SQLITE_OK) {
            rosie_str_clear(&fts_body);
            return false;
        }
        for (size_t i = 0u; i < r->qas.len; i++) {
            const RosieMeetingQa *q = (const RosieMeetingQa *)r->qas.items[i];
            if (!q) continue;
            sqlite3_reset(qs);
            sqlite3_bind_text(qs, 1, r->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(qs, 2, (sqlite3_int64)q->offset_ms);
            sqlite3_bind_text(qs, 3, q->question ? q->question : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(qs, 4, q->answer ? q->answer : "", -1, SQLITE_TRANSIENT);
            if (sqlite3_step(qs) != SQLITE_DONE) { sqlite3_finalize(qs); rosie_str_clear(&fts_body); return false; }
            if (q->question) { rosie_str_append(&fts_body, q->question); rosie_str_append_char(&fts_body, ' '); }
            if (q->answer)   { rosie_str_append(&fts_body, q->answer);   rosie_str_append_char(&fts_body, '\n'); }
        }
        sqlite3_finalize(qs);
    }

    /* Populate indexed meeting_tasks for O(1) cross-meeting task dashboard */
    RosieMeetingTask tasks[64];
    size_t nt = rosie_meeting_parse_actions(r, tasks, 64u);
    if (nt > 0u) {
        sqlite3_stmt *ts = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO meeting_tasks(meeting_id, action_idx, owner, text, done) VALUES(?, ?, ?, ?, ?);",
                -1, &ts, NULL) != SQLITE_OK) {
            rosie_str_clear(&fts_body);
            return false;
        }
        for (size_t i = 0u; i < nt; i++) {
            sqlite3_reset(ts);
            sqlite3_bind_text(ts, 1, r->id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ts, 2, (int)tasks[i].action_idx);
            sqlite3_bind_text(ts, 3, tasks[i].owner, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(ts, 4, tasks[i].text, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(ts, 5, tasks[i].done ? 1 : 0);
            if (sqlite3_step(ts) != SQLITE_DONE) { sqlite3_finalize(ts); rosie_str_clear(&fts_body); return false; }
        }
        sqlite3_finalize(ts);
    }

    /* Insert folded document into meetings_fts */
    char *ft_title = rosie_db_fold_utf8(title);
    char *ft_body  = rosie_db_fold_utf8(fts_body.data ? fts_body.data : "");
    rosie_str_clear(&fts_body);

    sqlite3_stmt *fs = NULL;
    ok = false;
    if (ft_title && ft_body &&
        sqlite3_prepare_v2(db->handle,
            "INSERT INTO meetings_fts(meeting_id, title, folded_body) VALUES(?, ?, ?);",
            -1, &fs, NULL) == SQLITE_OK) {
        sqlite3_bind_text(fs, 1, r->id, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(fs, 2, ft_title, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(fs, 3, ft_body, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(fs) == SQLITE_DONE);
        sqlite3_finalize(fs);
    }
    free(ft_title);
    free(ft_body);
    return ok;
}

bool rosie_meeting_db_upsert(RosieDb *db, const RosieMeetingRecord *r) {
    if (!db || !db->handle || !r || !r->id || !*r->id) return false;
    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) ok = meeting_db_upsert_locked(db, r);
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    return ok;
}

static bool meeting_db_load_locked(RosieDb *db, const char *id, RosieMeetingRecord *out) {
    if (!db || !db->handle || !id || !*id || !out) return false;
    rosie_meeting_record_clear(out);
    rosie_meeting_record_init(out);

    sqlite3_stmt *ms = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT id, title, created_ts, duration_ms, template_name, capture_mode, "
            "       audio_rel, summary_md, action_items_md FROM meetings WHERE id = ?;",
            -1, &ms, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(ms, 1, id, -1, SQLITE_TRANSIENT);
    if (sqlite3_step(ms) != SQLITE_ROW) {
        sqlite3_finalize(ms);
        return false;
    }
    out->id            = rosie_strdup(col_str(ms, 0));
    out->title         = rosie_strdup(col_str(ms, 1));
    out->created_ts    = (int64_t)sqlite3_column_int64(ms, 2);
    out->duration_ms   = (int64_t)sqlite3_column_int64(ms, 3);
    out->template_name = rosie_strdup(col_str(ms, 4));
    out->capture_mode  = (RosieMeetingCaptureMode)sqlite3_column_int(ms, 5);
    const char *ar     = col_str(ms, 6);
    if (*ar) out->audio_rel = rosie_strdup(ar);
    const char *sm     = col_str(ms, 7);
    if (*sm) out->summary_md = rosie_strdup(sm);
    const char *am     = col_str(ms, 8);
    if (*am) out->action_items_md = rosie_strdup(am);
    sqlite3_finalize(ms);

    /* Segments */
    sqlite3_stmt *ss = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT offset_ms, duration_ms, speaker, text FROM meeting_segments "
            "WHERE meeting_id = ? ORDER BY seq ASC;", -1, &ss, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ss, 1, id, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(ss) == SQLITE_ROW) {
            RosieMeetingSegment *seg = (RosieMeetingSegment *)calloc(1u, sizeof(*seg));
            if (!seg) break;
            seg->offset_ms   = (int64_t)sqlite3_column_int64(ss, 0);
            seg->duration_ms = (int64_t)sqlite3_column_int64(ss, 1);
            seg->speaker     = rosie_strdup(col_str(ss, 2));
            seg->text        = rosie_strdup(col_str(ss, 3));
            rosie_vec_push(&out->segments, seg);
        }
        sqlite3_finalize(ss);
    }

    /* Notes */
    sqlite3_stmt *ns = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT offset_ms, text FROM meeting_notes WHERE meeting_id = ? ORDER BY note_id ASC;",
            -1, &ns, NULL) == SQLITE_OK) {
        sqlite3_bind_text(ns, 1, id, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(ns) == SQLITE_ROW) {
            RosieMeetingNote *n = (RosieMeetingNote *)calloc(1u, sizeof(*n));
            if (!n) break;
            n->offset_ms = (int64_t)sqlite3_column_int64(ns, 0);
            n->text      = rosie_strdup(col_str(ns, 1));
            rosie_vec_push(&out->notes, n);
        }
        sqlite3_finalize(ns);
    }

    /* Bookmarks */
    sqlite3_stmt *bs = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT offset_ms, image_rel, caption FROM meeting_bookmarks WHERE meeting_id = ? ORDER BY bm_id ASC;",
            -1, &bs, NULL) == SQLITE_OK) {
        sqlite3_bind_text(bs, 1, id, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(bs) == SQLITE_ROW) {
            RosieMeetingBookmark *b = (RosieMeetingBookmark *)calloc(1u, sizeof(*b));
            if (!b) break;
            b->offset_ms = (int64_t)sqlite3_column_int64(bs, 0);
            b->image_rel = rosie_strdup(col_str(bs, 1));
            b->caption   = rosie_strdup(col_str(bs, 2));
            rosie_vec_push(&out->bookmarks, b);
        }
        sqlite3_finalize(bs);
    }

    /* QAs */
    sqlite3_stmt *qs = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT offset_ms, question, answer FROM meeting_qas WHERE meeting_id = ? ORDER BY qa_id ASC;",
            -1, &qs, NULL) == SQLITE_OK) {
        sqlite3_bind_text(qs, 1, id, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(qs) == SQLITE_ROW) {
            RosieMeetingQa *q = (RosieMeetingQa *)calloc(1u, sizeof(*q));
            if (!q) break;
            q->offset_ms = (int64_t)sqlite3_column_int64(qs, 0);
            q->question  = rosie_strdup(col_str(qs, 1));
            q->answer    = rosie_strdup(col_str(qs, 2));
            rosie_vec_push(&out->qas, q);
        }
        sqlite3_finalize(qs);
    }

    return true;
}

bool rosie_meeting_db_load(RosieDb *db, const char *id, RosieMeetingRecord *out) {
    if (!db || !db->handle || !id || !out) return false;
    rosie_db_lock(db);
    bool ok = meeting_db_load_locked(db, id, out);
    rosie_db_unlock(db);
    return ok;
}

void rosie_meeting_db_list(RosieDb *db, RosieVec *out_records) {
    if (!out_records) return;
    rosie_vec_init(out_records, rosie_meeting_record_free);
    if (!db || !db->handle) return;

    RosieVec ids;
    rosie_vec_init(&ids, free);
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT id FROM meetings ORDER BY created_ts DESC, id DESC LIMIT 200;",
            -1, &st, NULL) == SQLITE_OK) {
        while (sqlite3_step(st) == SQLITE_ROW) {
            rosie_vec_push(&ids, rosie_strdup(col_str(st, 0)));
        }
        sqlite3_finalize(st);
    }
    for (size_t i = 0u; i < ids.len; i++) {
        RosieMeetingRecord *rec = (RosieMeetingRecord *)calloc(1u, sizeof(*rec));
        if (!rec) break;
        rosie_meeting_record_init(rec);
        if (meeting_db_load_locked(db, (const char *)ids.items[i], rec)) {
            rosie_vec_push(out_records, rec);
        } else {
            rosie_meeting_record_free(rec);
        }
    }
    rosie_db_unlock(db);
    rosie_vec_clear(&ids);
}

bool rosie_meeting_db_delete(RosieDb *db, const char *id) {
    if (!db || !db->handle || !id || !*id) return false;
    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle, "DELETE FROM meetings_fts WHERE meeting_id = ?;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_TRANSIENT);
            (void)sqlite3_step(st);
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db->handle,
                "DELETE FROM entity_links WHERE (src_kind = 'meeting' AND src_id = ?) OR (dst_kind = 'meeting' AND dst_id = ?);",
                -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, id, -1, SQLITE_TRANSIENT);
            (void)sqlite3_step(st);
            sqlite3_finalize(st);
        }
        if (sqlite3_prepare_v2(db->handle, "DELETE FROM meetings WHERE id = ?;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, id, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        } else {
            ok = false;
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    return ok;
}

bool rosie_meeting_db_toggle_action(RosieDb *db,
                                    const char *vault_dir_opt,
                                    const char *meeting_id,
                                    size_t action_idx,
                                    bool *new_done_out) {
    if (!db || !db->handle || !meeting_id || !*meeting_id) return false;
    RosieMeetingRecord rec;
    rosie_meeting_record_init(&rec);
    if (!rosie_meeting_db_load(db, meeting_id, &rec)) {
        rosie_meeting_record_clear(&rec);
        return false;
    }
    bool ok = rosie_meeting_toggle_action(vault_dir_opt, &rec, action_idx, new_done_out);
    if (ok) ok = rosie_meeting_db_upsert(db, &rec);
    rosie_meeting_record_clear(&rec);
    return ok;
}

size_t rosie_meeting_db_rename_speaker(RosieDb *db,
                                       const char *vault_dir_opt,
                                       const char *meeting_id,
                                       const char *old_name,
                                       const char *new_name) {
    if (!db || !db->handle || !meeting_id || !old_name || !new_name) return 0u;
    RosieMeetingRecord rec;
    rosie_meeting_record_init(&rec);
    if (!rosie_meeting_db_load(db, meeting_id, &rec)) {
        rosie_meeting_record_clear(&rec);
        return 0u;
    }
    size_t n = rosie_meeting_rename_speaker(vault_dir_opt, &rec, old_name, new_name);
    if (n > 0u) (void)rosie_meeting_db_upsert(db, &rec);
    rosie_meeting_record_clear(&rec);
    return n;
}

size_t rosie_meeting_db_collect_tasks(RosieDb *db,
                                      bool include_done,
                                      const char *owner_filter,
                                      RosieMeetingTask *out,
                                      size_t max_out) {
    if (!db || !db->handle || !out || max_out == 0u) return 0u;
    size_t count = 0u;
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    const char *sql = include_done
        ? "SELECT t.meeting_id, COALESCE(m.title, t.meeting_id), t.action_idx, t.owner, t.text, t.done "
          "FROM meeting_tasks t JOIN meetings m ON m.id = t.meeting_id "
          "ORDER BY t.done ASC, m.created_ts DESC, t.action_idx ASC LIMIT ?;"
        : "SELECT t.meeting_id, COALESCE(m.title, t.meeting_id), t.action_idx, t.owner, t.text, t.done "
          "FROM meeting_tasks t JOIN meetings m ON m.id = t.meeting_id "
          "WHERE t.done = 0 ORDER BY m.created_ts DESC, t.action_idx ASC LIMIT ?;";
    if (sqlite3_prepare_v2(db->handle, sql, -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, (int)(max_out * 2u + 32u));
        while (count < max_out && sqlite3_step(st) == SQLITE_ROW) {
            const char *owner = col_str(st, 3);
            if (owner_filter && *owner_filter && !rosie_str_contains_ci(owner, owner_filter)) {
                continue;
            }
            RosieMeetingTask *k = &out[count++];
            memset(k, 0, sizeof(*k));
            rosie_strlcpy(k->meeting_id, col_str(st, 0), sizeof(k->meeting_id));
            rosie_strlcpy(k->meeting_title, col_str(st, 1), sizeof(k->meeting_title));
            k->action_idx = (size_t)sqlite3_column_int(st, 2);
            rosie_strlcpy(k->owner, owner, sizeof(k->owner));
            rosie_strlcpy(k->text, col_str(st, 4), sizeof(k->text));
            k->done = (sqlite3_column_int(st, 5) != 0);
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return count;
}

size_t rosie_meeting_db_search_rag(RosieDb *db,
                                   const char *query,
                                   char *out,
                                   size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!db || !db->handle || !query || !*query) return 0u;

    char fts_q[256];
    if (!rosie_db_build_fts_query(query, fts_q, sizeof(fts_q))) return 0u;

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    size_t hits = 0u;

    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT m.id, m.title, m.summary_md, m.action_items_md "
            "FROM meetings_fts f JOIN meetings m ON m.id = f.meeting_id "
            "WHERE meetings_fts MATCH ? ORDER BY bm25(meetings_fts) ASC, m.created_ts DESC LIMIT 3;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(st) == SQLITE_ROW) {
            if (hits == 0u) rosie_str_append(&sb, "MEETING_VAULT_CONTEXT:\n");
            const char *mid = col_str(st, 0);
            const char *ttl = col_str(st, 1);
            const char *sum = col_str(st, 2);
            const char *act = col_str(st, 3);
            char snip[320];
            compact_snippet(*sum ? sum : (*act ? act : ttl), snip, sizeof(snip));
            rosie_str_append_fmt(&sb, "- [%s | %s] %s\n", mid, ttl, snip);
            hits++;
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);

    if (hits > 0u && sb.data) {
        rosie_strlcpy(out, sb.data, out_cap);
    }
    rosie_str_clear(&sb);
    return strlen(out);
}

uint32_t rosie_meeting_db_import_dir(RosieDb *db, const char *vault_dir) {
    if (!db || !db->handle || !vault_dir || !*vault_dir) return 0u;
    RosieVec recs;
    rosie_meeting_vault_list(vault_dir, &recs);
    uint32_t imported = 0u;
    for (size_t i = 0u; i < recs.len; i++) {
        const RosieMeetingRecord *r = (const RosieMeetingRecord *)recs.items[i];
        if (!r || !r->id || !*r->id) continue;
        /* Idempotent: only import meetings not already present in SQLite */
        rosie_db_lock(db);
        sqlite3_stmt *chk = NULL;
        bool exists = false;
        if (sqlite3_prepare_v2(db->handle, "SELECT 1 FROM meetings WHERE id = ?;", -1, &chk, NULL) == SQLITE_OK) {
            sqlite3_bind_text(chk, 1, r->id, -1, SQLITE_TRANSIENT);
            exists = (sqlite3_step(chk) == SQLITE_ROW);
            sqlite3_finalize(chk);
        }
        bool ok = false;
        if (!exists && rosie_db_begin_immediate(db)) {
            ok = meeting_db_upsert_locked(db, r);
            if (ok) ok = rosie_db_commit(db);
            if (!ok) rosie_db_rollback(db);
        }
        rosie_db_unlock(db);
        if (ok) imported++;
    }
    rosie_vec_clear(&recs);
    return imported;
}

/* =========================================================================
 * 3. 3-Layer Personal Memory & Lightweight Knowledge Graph
 * ========================================================================= */

static bool mem_check_cap(const RosieAuthzCtx *authz, RosieScope scope) {
    if (!authz) return false;
    if (scope == ROSIE_SCOPE_EVERYONE) {
        return (authz->caps_mask & ROSIE_CAP_MEMORY_EVERYONE) != 0u;
    }
    return (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) != 0u;
}

bool rosie_memdb_upsert_fact(RosieDb *db,
                             const RosieAuthzCtx *authz,
                             RosieScope scope,
                             const char *category_opt,
                             const char *key,
                             const char *value,
                             const char *source_kind_opt,
                             const char *source_id_opt,
                             bool pinned) {
    if (!db || !db->handle || !authz || !key || !*key || !value || !*value) return false;
    if (!mem_check_cap(authz, scope)) return false;
    if (authz->incognito) return true;

    const char *owner = (scope == ROSIE_SCOPE_EVERYONE)
                        ? "everyone"
                        : (authz->identity_id[0] ? authz->identity_id : "owner");
    const char *scope_s = (scope == ROSIE_SCOPE_EVERYONE) ? "shared" : "private";
    const char *cat     = (category_opt && *category_opt) ? category_opt : "fact";
    char nk[64];
    normalize_key(key, nk, sizeof(nk));
    if (!nk[0]) return false;

    char *folded_val = rosie_db_fold_utf8(value);
    if (!folded_val) return false;
    int64_t now_s = rosie_time_wall_secs();

    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    int64_t fid = 0;
    if (ok) {
        /* Look up existing fact_id if updating so FTS stays 100% consistent */
        sqlite3_stmt *q = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT fact_id, norm_key, fact_value, category FROM memory_facts "
                "WHERE owner_id = ? AND scope = ? AND norm_key = ?;",
                -1, &q, NULL) == SQLITE_OK) {
            sqlite3_bind_text(q, 1, owner, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(q, 2, scope_s, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(q, 3, nk, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(q) == SQLITE_ROW) {
                fid = (int64_t)sqlite3_column_int64(q, 0);
                char *old_fval = rosie_db_fold_utf8(col_str(q, 2));
                sqlite3_stmt *df = NULL;
                if (sqlite3_prepare_v2(db->handle,
                        "INSERT INTO memory_facts_fts(memory_facts_fts, rowid, norm_key, folded_val, category) "
                        "VALUES('delete', ?, ?, ?, ?);", -1, &df, NULL) == SQLITE_OK) {
                    sqlite3_bind_int64(df, 1, (sqlite3_int64)fid);
                    sqlite3_bind_text(df, 2, col_str(q, 1), -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(df, 3, old_fval ? old_fval : "", -1, SQLITE_TRANSIENT);
                    sqlite3_bind_text(df, 4, col_str(q, 3), -1, SQLITE_TRANSIENT);
                    (void)sqlite3_step(df);
                    sqlite3_finalize(df);
                }
                free(old_fval);
            }
            sqlite3_finalize(q);
        }

        sqlite3_stmt *up = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO memory_facts(owner_id, scope, category, norm_key, fact_value, "
                "                         source_kind, source_id, pinned, created_s, updated_s) "
                "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?) "
                "ON CONFLICT(owner_id, scope, norm_key) DO UPDATE SET "
                "category=excluded.category, fact_value=excluded.fact_value, "
                "source_kind=excluded.source_kind, source_id=excluded.source_id, "
                "pinned=MAX(memory_facts.pinned, excluded.pinned), updated_s=excluded.updated_s;",
                -1, &up, NULL) == SQLITE_OK) {
            sqlite3_bind_text(up, 1, owner, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 2, scope_s, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 3, cat, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 4, nk, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 5, value, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 6, source_kind_opt ? source_kind_opt : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(up, 7, source_id_opt ? source_id_opt : "", -1, SQLITE_TRANSIENT);
            sqlite3_bind_int(up, 8, pinned ? 1 : 0);
            sqlite3_bind_int64(up, 9, (sqlite3_int64)now_s);
            sqlite3_bind_int64(up, 10, (sqlite3_int64)now_s);
            ok = (sqlite3_step(up) == SQLITE_DONE);
            if (ok && fid == 0) fid = (int64_t)sqlite3_last_insert_rowid(db->handle);
            sqlite3_finalize(up);
        } else {
            ok = false;
        }
    }
    if (ok && fid > 0) {
        sqlite3_stmt *fi = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO memory_facts_fts(rowid, norm_key, folded_val, category) VALUES(?, ?, ?, ?);",
                -1, &fi, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(fi, 1, (sqlite3_int64)fid);
            sqlite3_bind_text(fi, 2, nk, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(fi, 3, folded_val, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(fi, 4, cat, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(fi) == SQLITE_DONE);
            sqlite3_finalize(fi);
        } else {
            ok = false;
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    free(folded_val);
    return ok;
}

size_t rosie_memdb_forget_fact(RosieDb *db,
                               const RosieAuthzCtx *authz,
                               int64_t fact_id_opt,
                               const char *query_opt) {
    if (!db || !db->handle || !authz) return 0u;
    if (authz->incognito) return 0u;
    bool allow_priv = mem_check_cap(authz, ROSIE_SCOPE_PRIVATE);
    bool allow_shr  = mem_check_cap(authz, ROSIE_SCOPE_EVERYONE);
    if (!allow_priv && !allow_shr) return 0u;

    const char *ident = authz->identity_id[0] ? authz->identity_id : "owner";
    char *fq = (query_opt && *query_opt) ? rosie_db_fold_utf8(query_opt) : NULL;

    typedef struct { int64_t id; char nk[64]; char val[256]; char cat[24]; } Victim;
    Victim victims[64];
    size_t nv = 0u;

    rosie_db_lock(db);
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT fact_id, owner_id, scope, norm_key, fact_value, category FROM memory_facts;",
            -1, &q, NULL) == SQLITE_OK) {
        while (nv < 64u && sqlite3_step(q) == SQLITE_ROW) {
            int64_t fid = (int64_t)sqlite3_column_int64(q, 0);
            const char *own = col_str(q, 1);
            const char *sc  = col_str(q, 2);
            const char *nk  = col_str(q, 3);
            const char *val = col_str(q, 4);
            const char *cat = col_str(q, 5);
            bool is_shr = (strcmp(sc, "shared") == 0);
            if (is_shr && !allow_shr) continue;
            if (!is_shr && (!allow_priv || strcmp(own, ident) != 0)) continue;

            bool match = false;
            if (fact_id_opt > 0) {
                match = (fid == fact_id_opt);
            } else if (fq && *fq) {
                char *fv = rosie_db_fold_utf8(val);
                if (strstr(nk, fq) != NULL || (fv && strstr(fv, fq) != NULL)) match = true;
                free(fv);
            }
            if (match) {
                victims[nv].id = fid;
                rosie_strlcpy(victims[nv].nk, nk, sizeof(victims[nv].nk));
                rosie_strlcpy(victims[nv].val, val, sizeof(victims[nv].val));
                rosie_strlcpy(victims[nv].cat, cat, sizeof(victims[nv].cat));
                nv++;
            }
        }
        sqlite3_finalize(q);
    }

    size_t removed = 0u;
    if (nv > 0u && rosie_db_begin_immediate(db)) {
        for (size_t i = 0u; i < nv; i++) {
            char *fv = rosie_db_fold_utf8(victims[i].val);
            sqlite3_stmt *df = NULL;
            if (sqlite3_prepare_v2(db->handle,
                    "INSERT INTO memory_facts_fts(memory_facts_fts, rowid, norm_key, folded_val, category) "
                    "VALUES('delete', ?, ?, ?, ?);", -1, &df, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(df, 1, (sqlite3_int64)victims[i].id);
                sqlite3_bind_text(df, 2, victims[i].nk, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(df, 3, fv ? fv : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(df, 4, victims[i].cat, -1, SQLITE_TRANSIENT);
                (void)sqlite3_step(df);
                sqlite3_finalize(df);
            }
            free(fv);
            sqlite3_stmt *dm = NULL;
            if (sqlite3_prepare_v2(db->handle, "DELETE FROM memory_facts WHERE fact_id = ?;", -1, &dm, NULL) == SQLITE_OK) {
                sqlite3_bind_int64(dm, 1, (sqlite3_int64)victims[i].id);
                if (sqlite3_step(dm) == SQLITE_DONE) removed++;
                sqlite3_finalize(dm);
            }
        }
        (void)rosie_db_commit(db);
    }
    rosie_db_unlock(db);
    free(fq);
    return removed;
}

size_t rosie_memdb_list_facts(RosieDb *db,
                              const RosieAuthzCtx *authz,
                              RosieMemFact *out,
                              size_t max_out) {
    if (!db || !db->handle || !authz || !out || max_out == 0u) return 0u;
    bool allow_priv = mem_check_cap(authz, ROSIE_SCOPE_PRIVATE);
    bool allow_shr  = mem_check_cap(authz, ROSIE_SCOPE_EVERYONE);
    if (!allow_priv && !allow_shr) return 0u;

    const char *ident = authz->identity_id[0] ? authz->identity_id : "owner";
    size_t count = 0u;

    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT fact_id, owner_id, scope, category, norm_key, fact_value, "
            "       source_kind, source_id, pinned, updated_s "
            "FROM memory_facts ORDER BY pinned DESC, updated_s DESC LIMIT 256;",
            -1, &st, NULL) == SQLITE_OK) {
        while (count < max_out && sqlite3_step(st) == SQLITE_ROW) {
            const char *own = col_str(st, 1);
            const char *sc  = col_str(st, 2);
            bool is_shr = (strcmp(sc, "shared") == 0);
            if (is_shr && !allow_shr) continue;
            if (!is_shr && (!allow_priv || strcmp(own, ident) != 0)) continue;

            RosieMemFact *f = &out[count++];
            memset(f, 0, sizeof(*f));
            f->fact_id = (int64_t)sqlite3_column_int64(st, 0);
            rosie_strlcpy(f->owner_id, own, sizeof(f->owner_id));
            rosie_strlcpy(f->scope, sc, sizeof(f->scope));
            rosie_strlcpy(f->category, col_str(st, 3), sizeof(f->category));
            rosie_strlcpy(f->norm_key, col_str(st, 4), sizeof(f->norm_key));
            rosie_strlcpy(f->value, col_str(st, 5), sizeof(f->value));
            rosie_strlcpy(f->source_kind, col_str(st, 6), sizeof(f->source_kind));
            rosie_strlcpy(f->source_id, col_str(st, 7), sizeof(f->source_id));
            f->pinned    = (sqlite3_column_int(st, 8) != 0);
            f->updated_s = (int64_t)sqlite3_column_int64(st, 9);
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return count;
}

size_t rosie_memdb_format_prompt(RosieDb *db,
                                 const RosieAuthzCtx *authz,
                                 const char *query_opt,
                                 char *out,
                                 size_t out_cap) {
    if (!out || out_cap == 0u) return 0u;
    out[0] = '\0';
    if (!db || !db->handle || !authz || authz->incognito) return 0u;

    RosieMemFact facts[24];
    size_t nf = rosie_memdb_list_facts(db, authz, facts, 24u);
    RosieKgTriple kgs[8];
    size_t nk = (query_opt && *query_opt)
              ? rosie_memdb_kg_query(db, authz, query_opt, kgs, 8u)
              : 0u;
    if (nf == 0u && nk == 0u) return 0u;

    RosieStr sb;
    rosie_str_init(&sb, 512u);
    if (nf > 0u) {
        rosie_str_append(&sb, "USER_MEMORY:\n");
        for (size_t i = 0u; i < nf; i++) {
            rosie_str_append_fmt(&sb, "  - [%s] %s = %s\n",
                                 facts[i].category, facts[i].norm_key, facts[i].value);
            if (sb.len + 128u >= out_cap) break;
        }
    }
    if (nk > 0u && sb.len + 96u < out_cap) {
        rosie_str_append(&sb, "KNOWLEDGE_GRAPH:\n");
        for (size_t i = 0u; i < nk; i++) {
            rosie_str_append_fmt(&sb, "  - %s (%s) --%s--> %s (%s)\n",
                                 kgs[i].src_name, kgs[i].src_kind,
                                 kgs[i].relation,
                                 kgs[i].dst_name, kgs[i].dst_kind);
            if (sb.len + 96u >= out_cap) break;
        }
    }
    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

size_t rosie_memdb_format_facts_json(RosieDb *db,
                                     const RosieAuthzCtx *authz,
                                     char *out,
                                     size_t out_cap) {
    if (!out || out_cap < 4u) return 0u;
    rosie_strlcpy(out, "[]", out_cap);
    if (!db || !db->handle || !authz) return 2u;

    RosieMemFact facts[48];
    size_t nf = rosie_memdb_list_facts(db, authz, facts, 48u);
    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append_char(&sb, '[');
    for (size_t i = 0u; i < nf; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_fmt(&sb, "{\"id\":%lld,\"scope\":\"", (long long)facts[i].fact_id);
        rosie_json_append_escaped(&sb, facts[i].scope);
        rosie_str_append(&sb, "\",\"category\":\"");
        rosie_json_append_escaped(&sb, facts[i].category);
        rosie_str_append(&sb, "\",\"key\":\"");
        rosie_json_append_escaped(&sb, facts[i].norm_key);
        rosie_str_append(&sb, "\",\"value\":\"");
        rosie_json_append_escaped(&sb, facts[i].value);
        rosie_str_append_fmt(&sb, "\",\"pinned\":%s,\"updated_s\":%lld}",
                             facts[i].pinned ? "true" : "false",
                             (long long)facts[i].updated_s);
    }
    rosie_str_append_char(&sb, ']');
    rosie_strlcpy(out, sb.data ? sb.data : "[]", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

size_t rosie_memdb_format_kg_json(RosieDb *db,
                                  const RosieAuthzCtx *authz,
                                  char *out,
                                  size_t out_cap) {
    if (!out || out_cap < 4u) return 0u;
    rosie_strlcpy(out, "[]", out_cap);
    if (!db || !db->handle || !authz) return 2u;

    RosieKgTriple kgs[48];
    size_t n = rosie_memdb_kg_query(db, authz, NULL, kgs, 48u);
    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append_char(&sb, '[');
    for (size_t i = 0u; i < n; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_fmt(&sb, "{\"id\":%lld,\"src_kind\":\"", (long long)kgs[i].edge_id);
        rosie_json_append_escaped(&sb, kgs[i].src_kind);
        rosie_str_append(&sb, "\",\"src\":\"");
        rosie_json_append_escaped(&sb, kgs[i].src_name);
        rosie_str_append(&sb, "\",\"rel\":\"");
        rosie_json_append_escaped(&sb, kgs[i].relation);
        rosie_str_append(&sb, "\",\"dst_kind\":\"");
        rosie_json_append_escaped(&sb, kgs[i].dst_kind);
        rosie_str_append(&sb, "\",\"dst\":\"");
        rosie_json_append_escaped(&sb, kgs[i].dst_name);
        rosie_str_append(&sb, "\",\"source_kind\":\"");
        rosie_json_append_escaped(&sb, kgs[i].source_kind);
        rosie_str_append(&sb, "\",\"source_id\":\"");
        rosie_json_append_escaped(&sb, kgs[i].source_id);
        rosie_str_append_fmt(&sb, "\",\"confidence\":%.2f,\"updated_s\":%lld}",
                             (double)kgs[i].confidence, (long long)kgs[i].updated_s);
    }
    rosie_str_append_char(&sb, ']');
    rosie_strlcpy(out, sb.data ? sb.data : "[]", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

size_t rosie_memdb_format_episodes_json(RosieDb *db,
                                        const RosieAuthzCtx *authz,
                                        char *out,
                                        size_t out_cap) {
    if (!out || out_cap < 4u) return 0u;
    rosie_strlcpy(out, "[]", out_cap);
    if (!db || !db->handle || !authz || !mem_check_cap(authz, ROSIE_SCOPE_PRIVATE)) return 2u;

    const char *owner = authz->identity_id[0] ? authz->identity_id : "owner";
    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append_char(&sb, '[');
    size_t count = 0u;
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT episode_id, source_kind, source_id, summary, created_s FROM memory_episodes "
            "WHERE owner_id = ? ORDER BY created_s DESC, episode_id DESC LIMIT 24;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, owner, -1, SQLITE_TRANSIENT);
        while (sqlite3_step(st) == SQLITE_ROW) {
            if (count > 0u) rosie_str_append_char(&sb, ',');
            rosie_str_append_fmt(&sb, "{\"id\":%lld,\"source_kind\":\"",
                                 (long long)sqlite3_column_int64(st, 0));
            rosie_json_append_escaped(&sb, col_str(st, 1));
            rosie_str_append(&sb, "\",\"source_id\":\"");
            rosie_json_append_escaped(&sb, col_str(st, 2));
            rosie_str_append(&sb, "\",\"summary\":\"");
            rosie_json_append_escaped(&sb, col_str(st, 3));
            rosie_str_append_fmt(&sb, "\",\"created_s\":%lld}",
                                 (long long)sqlite3_column_int64(st, 4));
            count++;
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    rosie_str_append_char(&sb, ']');
    rosie_strlcpy(out, sb.data ? sb.data : "[]", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

bool rosie_memdb_kg_forget_edge(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                int64_t edge_id) {
    if (!db || !db->handle || !authz || edge_id <= 0 || authz->incognito) return false;
    if (!mem_check_cap(authz, ROSIE_SCOPE_PRIVATE)) return false;
    const char *owner = authz->identity_id[0] ? authz->identity_id : "owner";
    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db->handle,
            "DELETE FROM kg_edges WHERE edge_id = ? AND owner_id = ?;", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int64(st, 1, (sqlite3_int64)edge_id);
        sqlite3_bind_text(st, 2, owner, -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(st) == SQLITE_DONE && sqlite3_changes(db->handle) > 0);
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return ok;
}

bool rosie_memdb_add_episode(RosieDb *db,
                             const RosieAuthzCtx *authz,
                             const char *source_kind,
                             const char *source_id,
                             const char *summary) {
    if (!db || !db->handle || !authz || !source_kind || !summary || !*summary) return false;
    if (!mem_check_cap(authz, ROSIE_SCOPE_PRIVATE)) return false;
    if (authz->incognito) return true;

    const char *owner = authz->identity_id[0] ? authz->identity_id : "owner";
    const char *sid   = source_id ? source_id : "";
    rosie_db_lock(db);
    bool ok = false;
    /* Idempotent upsert for keyed meeting episodes so re-imports never duplicate rows. */
    if (strcmp(source_kind, "meeting") == 0 && sid[0] != '\0') {
        sqlite3_stmt *upd = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "UPDATE memory_episodes SET summary = ?, created_s = ? "
                "WHERE owner_id = ? AND source_kind = 'meeting' AND source_id = ?;",
                -1, &upd, NULL) == SQLITE_OK) {
            sqlite3_bind_text(upd, 1, summary, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(upd, 2, (sqlite3_int64)rosie_time_wall_secs());
            sqlite3_bind_text(upd, 3, owner, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(upd, 4, sid, -1, SQLITE_TRANSIENT);
            if (sqlite3_step(upd) == SQLITE_DONE && sqlite3_changes(db->handle) > 0) ok = true;
            sqlite3_finalize(upd);
        }
    }
    if (!ok) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO memory_episodes(owner_id, source_kind, source_id, summary, created_s) "
                "VALUES(?, ?, ?, ?, ?);", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, owner, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, source_kind, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, sid, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, summary, -1, SQLITE_TRANSIENT);
            sqlite3_bind_int64(st, 5, (sqlite3_int64)rosie_time_wall_secs());
            ok = (sqlite3_step(st) == SQLITE_DONE);
            sqlite3_finalize(st);
        }
    }
    rosie_db_unlock(db);
    return ok;
}

static int64_t kg_ensure_entity_locked(RosieDb *db, const char *owner, const char *kind, const char *display) {
    char nk[96];
    normalize_key(display, nk, sizeof(nk));
    if (!nk[0]) return 0;
    int64_t now_s = rosie_time_wall_secs();
    sqlite3_stmt *up = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "INSERT INTO kg_entities(owner_id, kind, norm_name, display_name, updated_s) VALUES(?, ?, ?, ?, ?) "
            "ON CONFLICT(owner_id, kind, norm_name) DO UPDATE SET display_name=excluded.display_name, updated_s=excluded.updated_s;",
            -1, &up, NULL) == SQLITE_OK) {
        sqlite3_bind_text(up, 1, owner, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(up, 2, kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(up, 3, nk, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(up, 4, display, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(up, 5, (sqlite3_int64)now_s);
        (void)sqlite3_step(up);
        sqlite3_finalize(up);
    }
    int64_t id = 0;
    sqlite3_stmt *q = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT entity_id FROM kg_entities WHERE owner_id = ? AND kind = ? AND norm_name = ?;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, owner, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, kind, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 3, nk, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) id = (int64_t)sqlite3_column_int64(q, 0);
        sqlite3_finalize(q);
    }
    return id;
}

bool rosie_memdb_kg_upsert_edge(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                const char *src_kind,
                                const char *src_name,
                                const char *relation,
                                const char *dst_kind,
                                const char *dst_name,
                                const char *source_kind_opt,
                                const char *source_id_opt,
                                float confidence) {
    if (!db || !db->handle || !authz || !src_kind || !src_name || !relation || !dst_kind || !dst_name) {
        return false;
    }
    if (!mem_check_cap(authz, ROSIE_SCOPE_PRIVATE)) return false;
    if (authz->incognito) return true;

    const char *owner = authz->identity_id[0] ? authz->identity_id : "owner";
    char rel_n[48];
    normalize_key(relation, rel_n, sizeof(rel_n));
    if (!rel_n[0]) return false;

    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) {
        int64_t s_id = kg_ensure_entity_locked(db, owner, src_kind, src_name);
        int64_t d_id = kg_ensure_entity_locked(db, owner, dst_kind, dst_name);
        ok = (s_id > 0 && d_id > 0);
        if (ok) {
            sqlite3_stmt *st = NULL;
            if (sqlite3_prepare_v2(db->handle,
                    "INSERT INTO kg_edges(owner_id, src_entity, relation, dst_entity, "
                    "                     source_kind, source_id, confidence, updated_s) "
                    "VALUES(?, ?, ?, ?, ?, ?, ?, ?) "
                    "ON CONFLICT(owner_id, src_entity, relation, dst_entity) DO UPDATE SET "
                    "confidence=MAX(kg_edges.confidence, excluded.confidence), "
                    "source_kind=excluded.source_kind, source_id=excluded.source_id, updated_s=excluded.updated_s;",
                    -1, &st, NULL) == SQLITE_OK) {
                sqlite3_bind_text(st, 1, owner, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(st, 2, (sqlite3_int64)s_id);
                sqlite3_bind_text(st, 3, rel_n, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(st, 4, (sqlite3_int64)d_id);
                sqlite3_bind_text(st, 5, source_kind_opt ? source_kind_opt : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(st, 6, source_id_opt ? source_id_opt : "", -1, SQLITE_TRANSIENT);
                sqlite3_bind_double(st, 7, (double)confidence);
                sqlite3_bind_int64(st, 8, (sqlite3_int64)rosie_time_wall_secs());
                ok = (sqlite3_step(st) == SQLITE_DONE);
                sqlite3_finalize(st);
            } else {
                ok = false;
            }
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    return ok;
}

size_t rosie_memdb_kg_query(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *entity_query,
                            RosieKgTriple *out,
                            size_t max_out) {
    if (!db || !db->handle || !authz || !out || max_out == 0u) return 0u;
    if (!mem_check_cap(authz, ROSIE_SCOPE_PRIVATE)) return 0u;

    const char *owner = authz->identity_id[0] ? authz->identity_id : "owner";
    char *fq = (entity_query && *entity_query) ? rosie_db_fold_utf8(entity_query) : NULL;
    char nq[128] = "";
    if (entity_query && *entity_query) normalize_key(entity_query, nq, sizeof(nq));
    size_t count = 0u;

    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT e.edge_id, s.kind, s.display_name, e.relation, d.kind, d.display_name, "
            "       e.source_kind, e.source_id, e.confidence, e.updated_s, s.norm_name, d.norm_name "
            "FROM kg_edges e "
            "JOIN kg_entities s ON s.entity_id = e.src_entity "
            "JOIN kg_entities d ON d.entity_id = e.dst_entity "
            "WHERE e.owner_id = ? ORDER BY e.confidence DESC, e.updated_s DESC LIMIT 128;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, owner, -1, SQLITE_TRANSIENT);
        while (count < max_out && sqlite3_step(st) == SQLITE_ROW) {
            if ((fq && *fq) || nq[0]) {
                const char *sn = col_str(st, 10);
                const char *dn = col_str(st, 11);
                const char *rn = col_str(st, 3);
                char *sd = rosie_db_fold_utf8(col_str(st, 2));
                char *dd = rosie_db_fold_utf8(col_str(st, 5));
                bool hit = false;
                if (nq[0]) {
                    hit = (sn[0] && (strstr(nq, sn) || strstr(sn, nq))) ||
                          (dn[0] && (strstr(nq, dn) || strstr(dn, nq))) ||
                          (rn[0] && strstr(nq, rn));
                }
                if (!hit && fq && *fq) {
                    hit = (sd && *sd && (strstr(fq, sd) || strstr(sd, fq))) ||
                          (dd && *dd && (strstr(fq, dd) || strstr(dd, fq))) ||
                          (rn[0] && strstr(fq, rn));
                }
                free(sd);
                free(dd);
                if (!hit) continue;
            }
            RosieKgTriple *t = &out[count++];
            memset(t, 0, sizeof(*t));
            t->edge_id = (int64_t)sqlite3_column_int64(st, 0);
            rosie_strlcpy(t->src_kind, col_str(st, 1), sizeof(t->src_kind));
            rosie_strlcpy(t->src_name, col_str(st, 2), sizeof(t->src_name));
            rosie_strlcpy(t->relation, col_str(st, 3), sizeof(t->relation));
            rosie_strlcpy(t->dst_kind, col_str(st, 4), sizeof(t->dst_kind));
            rosie_strlcpy(t->dst_name, col_str(st, 5), sizeof(t->dst_name));
            rosie_strlcpy(t->source_kind, col_str(st, 6), sizeof(t->source_kind));
            rosie_strlcpy(t->source_id, col_str(st, 7), sizeof(t->source_id));
            t->confidence = (float)sqlite3_column_double(st, 8);
            t->updated_s  = (int64_t)sqlite3_column_int64(st, 9);
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    free(fq);
    return count;
}

uint32_t rosie_memdb_import_legacy_jsonl(RosieDb *db,
                                         const RosieAuthzCtx *owner_authz,
                                         const char *memory_jsonl_path) {
    if (!db || !db->handle || !owner_authz || !memory_jsonl_path || !rosie_fs_exists(memory_jsonl_path)) {
        return 0u;
    }
    RosieUserMemory legacy;
    rosie_usermem_init(&legacy, memory_jsonl_path);
    if (!rosie_usermem_load(&legacy)) return 0u;
    uint32_t imported = 0u;
    for (uint32_t i = 0u; i < legacy.count; i++) {
        const RosieUserMemEntry *e = &legacy.entries[i];
        if (rosie_memdb_upsert_fact(db, owner_authz, ROSIE_SCOPE_PRIVATE,
                                    e->category[0] ? e->category : "fact",
                                    e->key, e->value, "legacy_import", "memory.jsonl", false)) {
            imported++;
        }
    }
    return imported;
}

/* =========================================================================
 * 4. Dictation History SQLite Store
 * ========================================================================= */

bool rosie_histdb_append(RosieDb *db,
                         const char *text,
                         const char *profile,
                         int64_t ts_opt,
                         size_t max_entries) {
    if (!db || !db->handle || !text || !*text) return false;
    int64_t ts = (ts_opt > 0) ? ts_opt : rosie_time_wall_secs();
    char *folded = rosie_db_fold_utf8(text);
    if (!folded) return false;

    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    int64_t hid = 0;
    if (ok) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO dictation_history(ts, profile, text, folded_text) VALUES(?, ?, ?, ?);",
                -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(st, 1, (sqlite3_int64)ts);
            sqlite3_bind_text(st, 2, profile ? profile : "prose", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 3, text, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 4, folded, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(st) == SQLITE_DONE);
            if (ok) hid = (int64_t)sqlite3_last_insert_rowid(db->handle);
            sqlite3_finalize(st);
        } else {
            ok = false;
        }
    }
    if (ok && hid > 0) {
        sqlite3_stmt *fs = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO dictation_history_fts(rowid, profile, folded_text) VALUES(?, ?, ?);",
                -1, &fs, NULL) == SQLITE_OK) {
            sqlite3_bind_int64(fs, 1, (sqlite3_int64)hid);
            sqlite3_bind_text(fs, 2, profile ? profile : "prose", -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(fs, 3, folded, -1, SQLITE_TRANSIENT);
            ok = (sqlite3_step(fs) == SQLITE_DONE);
            sqlite3_finalize(fs);
        } else {
            ok = false;
        }
    }
    /* Optional ring-cap trim (keeps DB compact while honoring max_entries > 0) */
    if (ok && max_entries > 0u) {
        sqlite3_stmt *tr = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "DELETE FROM dictation_history WHERE hist_id NOT IN "
                "(SELECT hist_id FROM dictation_history ORDER BY ts DESC, hist_id DESC LIMIT ?);",
                -1, &tr, NULL) == SQLITE_OK) {
            sqlite3_bind_int(tr, 1, (int)max_entries);
            (void)sqlite3_step(tr);
            sqlite3_finalize(tr);
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    free(folded);
    return ok;
}

void rosie_histdb_load(RosieDb *db, size_t limit, RosieVec *out_vec) {
    if (!out_vec) return;
    rosie_vec_init(out_vec, rosie_history_entry_free);
    if (!db || !db->handle) return;
    if (limit == 0u) limit = 60u;

    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT ts, profile, text FROM dictation_history ORDER BY ts DESC, hist_id DESC LIMIT ?;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_int(st, 1, (int)limit);
        while (sqlite3_step(st) == SQLITE_ROW) {
            RosieHistoryEntry *e = (RosieHistoryEntry *)calloc(1u, sizeof(*e));
            if (!e) break;
            e->ts      = (int64_t)sqlite3_column_int64(st, 0);
            e->profile = rosie_strdup(col_str(st, 1));
            e->text    = rosie_strdup(col_str(st, 2));
            rosie_vec_push(out_vec, e);
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
}

size_t rosie_histdb_search(RosieDb *db, const char *query, RosieVec *out_vec, size_t limit) {
    if (!out_vec) return 0u;
    rosie_vec_init(out_vec, rosie_history_entry_free);
    if (!db || !db->handle || !query || !*query) return 0u;
    if (limit == 0u) limit = 30u;

    char fts_q[256];
    if (!rosie_db_build_fts_query(query, fts_q, sizeof(fts_q))) return 0u;

    rosie_db_lock(db);
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT h.ts, h.profile, h.text FROM dictation_history_fts f "
            "JOIN dictation_history h ON h.hist_id = f.rowid "
            "WHERE dictation_history_fts MATCH ? ORDER BY bm25(dictation_history_fts) ASC, h.ts DESC LIMIT ?;",
            -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(st, 2, (int)limit);
        while (sqlite3_step(st) == SQLITE_ROW) {
            RosieHistoryEntry *e = (RosieHistoryEntry *)calloc(1u, sizeof(*e));
            if (!e) break;
            e->ts      = (int64_t)sqlite3_column_int64(st, 0);
            e->profile = rosie_strdup(col_str(st, 1));
            e->text    = rosie_strdup(col_str(st, 2));
            rosie_vec_push(out_vec, e);
        }
        sqlite3_finalize(st);
    }
    rosie_db_unlock(db);
    return out_vec->len;
}

bool rosie_histdb_clear(RosieDb *db) {
    if (!db || !db->handle) return false;
    rosie_db_lock(db);
    bool ok = rosie_db_exec(db,
        "BEGIN IMMEDIATE; DELETE FROM dictation_history; "
        "INSERT INTO dictation_history_fts(dictation_history_fts) VALUES('delete-all'); COMMIT;",
        NULL, 0u);
    rosie_db_unlock(db);
    return ok;
}

uint32_t rosie_histdb_import_jsonl(RosieDb *db, const char *jsonl_path) {
    if (!db || !db->handle || !jsonl_path || !rosie_fs_exists(jsonl_path)) return 0u;
    RosieConfig cfg = {0};
    cfg.history_disk_enabled = true;
    cfg.history_disk_limit   = 500;
    RosieVec legacy;
    rosie_history_load(NULL, jsonl_path, &cfg, &legacy);
    uint32_t imported = 0u;
    /* Insert oldest -> newest so autoincrement IDs preserve chronological order */
    for (size_t i = legacy.len; i > 0u; i--) {
        const RosieHistoryEntry *e = (const RosieHistoryEntry *)legacy.items[i - 1u];
        if (!e || !e->text || !*e->text) continue;
        if (rosie_histdb_append(db, e->text, e->profile, e->ts, 0u)) imported++;
    }
    rosie_vec_clear(&legacy);
    return imported;
}

/* =========================================================================
 * 5. Speaker Profiles SQLite Store (Exact float32 BLOB Embeddings)
 * ========================================================================= */

bool rosie_spkdb_save(RosieDb *db, const RosieSpeakerVault *vault) {
    if (!db || !db->handle || !vault) return false;
    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) {
        ok = rosie_db_exec(db, "DELETE FROM speaker_profiles; DELETE FROM speaker_cohort;", NULL, 0u);
    }
    if (ok && vault->count > 0u) {
        sqlite3_stmt *ps = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO speaker_profiles(name, backend, dim, n_protos, protos_blob, counts_blob, "
                "  anchor_locked, total_samples, created_ts, updated_ts, role, preferred_lang, tts_voice, agent_prompt) "
                "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);",
                -1, &ps, NULL) == SQLITE_OK) {
            for (size_t i = 0u; i < vault->count; i++) {
                const RosieSpeakerProfile *p = &vault->items[i];
                if (!p->name[0]) continue;
                sqlite3_reset(ps);
                sqlite3_bind_text(ps, 1, p->name, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ps, 2, p->backend, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(ps, 3, (int)p->dim);
                sqlite3_bind_int(ps, 4, (int)p->n_protos);
                sqlite3_bind_blob(ps, 5, p->protos, (int)sizeof(p->protos), SQLITE_TRANSIENT);
                sqlite3_bind_blob(ps, 6, p->counts, (int)sizeof(p->counts), SQLITE_TRANSIENT);
                uint32_t amask = p->anchor_mask ? p->anchor_mask : (p->anchor_locked ? 1u : 0u);
                sqlite3_bind_int(ps, 7, (int)amask);
                sqlite3_bind_int(ps, 8, (int)p->total_samples);
                sqlite3_bind_int64(ps, 9, (sqlite3_int64)p->created_ts);
                sqlite3_bind_int64(ps, 10, (sqlite3_int64)p->updated_ts);
                sqlite3_bind_int(ps, 11, (int)p->role);
                sqlite3_bind_text(ps, 12, p->preferred_lang, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ps, 13, p->tts_voice, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ps, 14, p->agent_prompt, -1, SQLITE_TRANSIENT);
                if (sqlite3_step(ps) != SQLITE_DONE) { ok = false; break; }
            }
            sqlite3_finalize(ps);
        } else {
            ok = false;
        }
    }
    if (ok && vault->cohort_count > 0u) {
        sqlite3_stmt *cs = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO speaker_cohort(backend, dim, emb_blob) VALUES(?, ?, ?);",
                -1, &cs, NULL) == SQLITE_OK) {
            for (size_t i = 0u; i < vault->cohort_count; i++) {
                const RosieSpkCohortEntry *c = &vault->cohort[i];
                size_t bytes = (size_t)c->dim * sizeof(float);
                if (bytes > sizeof(c->emb)) bytes = sizeof(c->emb);
                sqlite3_reset(cs);
                sqlite3_bind_text(cs, 1, c->backend, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(cs, 2, (int)c->dim);
                sqlite3_bind_blob(cs, 3, c->emb, (int)bytes, SQLITE_TRANSIENT);
                if (sqlite3_step(cs) != SQLITE_DONE) { ok = false; break; }
            }
            sqlite3_finalize(cs);
        } else {
            ok = false;
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    return ok;
}

bool rosie_spkdb_load(RosieDb *db, RosieSpeakerVault *vault) {
    if (!db || !db->handle || !vault) return false;
    rosie_spk_vault_clear(vault);
    rosie_spk_vault_init(vault);

    rosie_db_lock(db);
    sqlite3_stmt *ps = NULL;
    size_t loaded = 0u;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT name, backend, dim, n_protos, protos_blob, counts_blob, anchor_locked, "
            "       total_samples, created_ts, updated_ts, role, preferred_lang, tts_voice, agent_prompt "
            "FROM speaker_profiles ORDER BY rowid ASC LIMIT ?;",
            -1, &ps, NULL) == SQLITE_OK) {
        sqlite3_bind_int(ps, 1, ROSIE_SPK_MAX_PROFILES);
        while (sqlite3_step(ps) == SQLITE_ROW) {
            if (vault->count >= vault->cap) {
                size_t nc = vault->cap ? vault->cap * 2u : 8u;
                RosieSpeakerProfile *np = (RosieSpeakerProfile *)realloc(vault->items, nc * sizeof(*np));
                if (!np) break;
                vault->items = np;
                vault->cap   = nc;
            }
            RosieSpeakerProfile *p = &vault->items[vault->count];
            memset(p, 0, sizeof(*p));
            rosie_strlcpy(p->name, col_str(ps, 0), sizeof(p->name));
            rosie_strlcpy(p->backend, col_str(ps, 1), sizeof(p->backend));
            p->dim      = (uint32_t)sqlite3_column_int(ps, 2);
            p->n_protos = (uint32_t)sqlite3_column_int(ps, 3);
            const void *pb = sqlite3_column_blob(ps, 4);
            int pbn        = sqlite3_column_bytes(ps, 4);
            if (pb && pbn > 0) {
                size_t cp = (size_t)pbn < sizeof(p->protos) ? (size_t)pbn : sizeof(p->protos);
                memcpy(p->protos, pb, cp);
            }
            const void *cb = sqlite3_column_blob(ps, 5);
            int cbn        = sqlite3_column_bytes(ps, 5);
            if (cb && cbn > 0) {
                size_t cp = (size_t)cbn < sizeof(p->counts) ? (size_t)cbn : sizeof(p->counts);
                memcpy(p->counts, cb, cp);
            }
            int amask = sqlite3_column_int(ps, 6);
            p->anchor_locked = (amask != 0);
            p->anchor_mask   = (amask > 0) ? ((uint32_t)amask & ((1u << ROSIE_SPK_MAX_PROTOS) - 1u)) : 0u;
            p->total_samples = (uint32_t)sqlite3_column_int(ps, 7);
            p->created_ts    = (int64_t)sqlite3_column_int64(ps, 8);
            p->updated_ts    = (int64_t)sqlite3_column_int64(ps, 9);
            p->role          = (RosieRole)sqlite3_column_int(ps, 10);
            rosie_strlcpy(p->preferred_lang, col_str(ps, 11), sizeof(p->preferred_lang));
            rosie_strlcpy(p->tts_voice, col_str(ps, 12), sizeof(p->tts_voice));
            rosie_strlcpy(p->agent_prompt, col_str(ps, 13), sizeof(p->agent_prompt));
            vault->count++;
            loaded++;
        }
        sqlite3_finalize(ps);
    }

    sqlite3_stmt *cs = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT backend, dim, emb_blob FROM speaker_cohort ORDER BY seq ASC LIMIT ?;",
            -1, &cs, NULL) == SQLITE_OK) {
        sqlite3_bind_int(cs, 1, ROSIE_SPK_MAX_COHORT);
        while (sqlite3_step(cs) == SQLITE_ROW) {
            const char *bk = col_str(cs, 0);
            uint32_t dim   = (uint32_t)sqlite3_column_int(cs, 1);
            const void *eb = sqlite3_column_blob(cs, 2);
            int ebn        = sqlite3_column_bytes(cs, 2);
            if (eb && dim > 0u && dim <= ROSIE_SPK_MAX_DIM &&
                (size_t)ebn >= (size_t)dim * sizeof(float)) {
                (void)rosie_spk_vault_add_cohort(vault, bk, (const float *)eb, dim);
            }
        }
        sqlite3_finalize(cs);
    }
    rosie_db_unlock(db);
    return loaded > 0u;
}

uint32_t rosie_spkdb_import_json(RosieDb *db, const char *speakers_json_path) {
    if (!db || !db->handle || !speakers_json_path || !rosie_fs_exists(speakers_json_path)) return 0u;
    RosieSpeakerVault v;
    rosie_spk_vault_init(&v);
    uint32_t n = 0u;
    if (rosie_spk_vault_load(&v, speakers_json_path) && v.count > 0u) {
        if (rosie_spkdb_save(db, &v)) n = (uint32_t)v.count;
    }
    rosie_spk_vault_clear(&v);
    return n;
}

/* =========================================================================
 * 6. Smart Home & Workflow Reliability State + Run Audit Log
 * ========================================================================= */

bool rosie_iotdb_save(RosieDb *db, const RosieIotHub *hub) {
    if (!db || !db->handle || !hub) return false;
    int64_t now_s = rosie_time_wall_secs();
    rosie_db_lock(db);
    bool ok = rosie_db_begin_immediate(db);
    if (ok) ok = rosie_db_exec(db, "DELETE FROM iot_devices;", NULL, 0u);
    if (ok) {
        sqlite3_stmt *ms = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO iot_meta(meta_key, meta_value) VALUES('enabled', ?) "
                "ON CONFLICT(meta_key) DO UPDATE SET meta_value=excluded.meta_value;",
                -1, &ms, NULL) == SQLITE_OK) {
            sqlite3_bind_text(ms, 1, hub->enabled ? "1" : "0", -1, SQLITE_STATIC);
            ok = (sqlite3_step(ms) == SQLITE_DONE);
            sqlite3_finalize(ms);
        } else {
            ok = false;
        }
    }
    if (ok && hub->count > 0u) {
        sqlite3_stmt *ds = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "INSERT INTO iot_devices(id, name, room, mqtt_cmd_topic, ha_entity_id, "
                "                        kind, state_on, state_str, updated_s) "
                "VALUES(?, ?, ?, ?, ?, ?, ?, ?, ?);",
                -1, &ds, NULL) == SQLITE_OK) {
            for (size_t i = 0u; i < hub->count && i < 64u; i++) {
                const RosieIotDevice *d = &hub->devices[i];
                if (!d->id[0]) continue;
                sqlite3_reset(ds);
                sqlite3_bind_text(ds, 1, d->id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ds, 2, d->name, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ds, 3, d->room, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ds, 4, d->mqtt_cmd_topic, -1, SQLITE_TRANSIENT);
                sqlite3_bind_text(ds, 5, d->ha_entity_id, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int(ds, 6, (int)d->kind);
                sqlite3_bind_int(ds, 7, d->state_on ? 1 : 0);
                sqlite3_bind_text(ds, 8, d->state_str, -1, SQLITE_TRANSIENT);
                sqlite3_bind_int64(ds, 9, (sqlite3_int64)now_s);
                if (sqlite3_step(ds) != SQLITE_DONE) { ok = false; break; }
            }
            sqlite3_finalize(ds);
        } else {
            ok = false;
        }
    }
    if (ok) ok = rosie_db_commit(db);
    if (!ok) rosie_db_rollback(db);
    rosie_db_unlock(db);
    return ok;
}

bool rosie_iotdb_load(RosieDb *db, RosieIotHub *hub) {
    if (!db || !db->handle || !hub) return false;
    bool has_meta = false;
    hub->count = 0u;

    rosie_db_lock(db);
    sqlite3_stmt *ms = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT meta_value FROM iot_meta WHERE meta_key = 'enabled';", -1, &ms, NULL) == SQLITE_OK) {
        if (sqlite3_step(ms) == SQLITE_ROW) {
            hub->enabled = (strcmp(col_str(ms, 0), "1") == 0);
            has_meta = true;
        }
        sqlite3_finalize(ms);
    }
    sqlite3_stmt *ds = NULL;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT id, name, room, mqtt_cmd_topic, ha_entity_id, kind, state_on, state_str "
            "FROM iot_devices ORDER BY rowid ASC LIMIT 64;", -1, &ds, NULL) == SQLITE_OK) {
        while (hub->count < 64u && sqlite3_step(ds) == SQLITE_ROW) {
            RosieIotDevice *d = &hub->devices[hub->count++];
            memset(d, 0, sizeof(*d));
            rosie_strlcpy(d->id, col_str(ds, 0), sizeof(d->id));
            rosie_strlcpy(d->name, col_str(ds, 1), sizeof(d->name));
            rosie_strlcpy(d->room, col_str(ds, 2), sizeof(d->room));
            rosie_strlcpy(d->mqtt_cmd_topic, col_str(ds, 3), sizeof(d->mqtt_cmd_topic));
            rosie_strlcpy(d->ha_entity_id, col_str(ds, 4), sizeof(d->ha_entity_id));
            d->kind     = (RosieIotDevKind)sqlite3_column_int(ds, 5);
            d->state_on = (sqlite3_column_int(ds, 6) != 0);
            rosie_strlcpy(d->state_str, col_str(ds, 7), sizeof(d->state_str));
        }
        sqlite3_finalize(ds);
    }
    rosie_db_unlock(db);
    return has_meta || hub->count > 0u;
}

bool rosie_wfdb_save_state(RosieDb *db, const char *slug, const RosieWorkflowState *st) {
    if (!db || !db->handle || !slug || !*slug || !st) return false;
    char *buf = (char *)malloc(16384u);
    if (!buf) return false;
    size_t n = rosie_wf_state_format(st, buf, 16384u);
    if (n == 0u) {
        free(buf);
        return false;
    }

    rosie_db_lock(db);
    sqlite3_stmt *q = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db->handle,
            "INSERT INTO workflow_states(slug, payload, consecutive_failures, circuit_open, "
            "                            last_failure_us, last_success_us, last_error, updated_s) "
            "VALUES(?, ?, ?, ?, ?, ?, ?, ?) "
            "ON CONFLICT(slug) DO UPDATE SET payload=excluded.payload, "
            "  consecutive_failures=excluded.consecutive_failures, circuit_open=excluded.circuit_open, "
            "  last_failure_us=excluded.last_failure_us, last_success_us=excluded.last_success_us, "
            "  last_error=excluded.last_error, updated_s=excluded.updated_s;",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, slug, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, buf, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int(q, 3, (int)st->consecutive_failures);
        sqlite3_bind_int(q, 4, st->circuit_open ? 1 : 0);
        sqlite3_bind_int64(q, 5, (sqlite3_int64)st->last_failure_us);
        sqlite3_bind_int64(q, 6, (sqlite3_int64)st->last_success_us);
        sqlite3_bind_text(q, 7, st->last_error, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(q, 8, (sqlite3_int64)rosie_time_wall_secs());
        ok = (sqlite3_step(q) == SQLITE_DONE);
        sqlite3_finalize(q);
    }
    rosie_db_unlock(db);
    free(buf);
    return ok;
}

bool rosie_wfdb_load_state(RosieDb *db, const char *slug, RosieWorkflowState *st) {
    if (!st) return false;
    rosie_wf_state_init(st);
    if (!db || !db->handle || !slug || !*slug) return false;

    rosie_db_lock(db);
    sqlite3_stmt *q = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db->handle,
            "SELECT payload FROM workflow_states WHERE slug = ?;", -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, slug, -1, SQLITE_TRANSIENT);
        if (sqlite3_step(q) == SQLITE_ROW) {
            ok = rosie_wf_state_parse(col_str(q, 0), st);
        }
        sqlite3_finalize(q);
    }
    rosie_db_unlock(db);
    return ok;
}

bool rosie_wfdb_record_run(RosieDb *db,
                           const char *slug,
                           const char *status,
                           int64_t started_us,
                           int64_t finished_us,
                           const char *detail) {
    if (!db || !db->handle || !slug || !*slug || !status) return false;
    rosie_db_lock(db);
    sqlite3_stmt *q = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(db->handle,
            "INSERT INTO workflow_runs(slug, status, started_us, finished_us, detail) VALUES(?, ?, ?, ?, ?);",
            -1, &q, NULL) == SQLITE_OK) {
        sqlite3_bind_text(q, 1, slug, -1, SQLITE_TRANSIENT);
        sqlite3_bind_text(q, 2, status, -1, SQLITE_TRANSIENT);
        sqlite3_bind_int64(q, 3, (sqlite3_int64)started_us);
        sqlite3_bind_int64(q, 4, (sqlite3_int64)finished_us);
        sqlite3_bind_text(q, 5, detail ? detail : "", -1, SQLITE_TRANSIENT);
        ok = (sqlite3_step(q) == SQLITE_DONE);
        sqlite3_finalize(q);
    }
    rosie_db_unlock(db);
    return ok;
}

typedef struct { RosieDb *db; uint32_t imported; } WfImportCtx;

static void wf_import_cb(const char *name, const char *full_path, bool is_dir, void *ud) {
    WfImportCtx *c = (WfImportCtx *)ud;
    if (!c || is_dir || !has_suffix_ci(name, ".state")) return;
    char slug[128];
    size_t n = strlen(name) - 6u;
    if (n == 0u) return;
    if (n >= sizeof(slug)) n = sizeof(slug) - 1u;
    memcpy(slug, name, n);
    slug[n] = '\0';

    RosieWorkflowState st;
    if (rosie_wf_state_load(&st, full_path)) {
        if (rosie_wfdb_save_state(c->db, slug, &st)) c->imported++;
    }
}

uint32_t rosie_wfdb_import_dir(RosieDb *db, const char *wf_state_dir) {
    if (!db || !db->handle || !wf_state_dir || !*wf_state_dir) return 0u;
    WfImportCtx ctx = { .db = db, .imported = 0u };
    iterate_dir(wf_state_dir, wf_import_cb, &ctx);
    return ctx.imported;
}

/* =========================================================================
 * 7. Unified Cross-Everything Search, Health Stats & Startup Migrator
 * ========================================================================= */

static int cmp_unified_hit(const void *a, const void *b) {
    const RosieUnifiedHit *ha = (const RosieUnifiedHit *)a;
    const RosieUnifiedHit *hb = (const RosieUnifiedHit *)b;
    if (hb->score > ha->score) return 1;
    if (hb->score < ha->score) return -1;
    if (hb->ts > ha->ts) return 1;
    if (hb->ts < ha->ts) return -1;
    return 0;
}

size_t rosie_unified_search(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *query,
                            RosieUnifiedHit *hits_out,
                            size_t max_hits) {
    if (!db || !db->handle || !authz || !query || !hits_out || max_hits == 0u) return 0u;
    char fts_q[256];
    if (!rosie_db_build_fts_query(query, fts_q, sizeof(fts_q))) return 0u;

    const char *ident = authz->identity_id[0] ? authz->identity_id : "owner";
    bool allow_files_priv = (authz->caps_mask & ROSIE_CAP_FILES_PRIVATE) != 0u;
    bool allow_files_shr  = (authz->caps_mask & ROSIE_CAP_FILES_EVERYONE) != 0u;
    bool allow_chat       = (authz->caps_mask & ROSIE_CAP_CHAT) != 0u;
    bool allow_mem_priv   = (authz->caps_mask & ROSIE_CAP_MEMORY_PRIVATE) != 0u;
    bool allow_mem_shr    = (authz->caps_mask & ROSIE_CAP_MEMORY_EVERYONE) != 0u;

    RosieUnifiedHit pool[48];
    size_t np = 0u;

    rosie_db_lock(db);

    /* 1. Drop-Vault files (RBAC enforced) */
    if (allow_files_priv || allow_files_shr) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT f.file_id, f.scope, f.owner_id, f.title, c.raw_text, f.updated_s, "
                "       (-bm25(vault_chunks_fts, 4.0, 2.0, 1.0, 1.5)) AS sc "
                "FROM vault_chunks_fts "
                "JOIN vault_chunks c ON c.chunk_id = vault_chunks_fts.rowid "
                "JOIN vault_files f ON f.file_id = c.file_id "
                "WHERE vault_chunks_fts MATCH ? AND f.deleted_at = 0 "
                "ORDER BY sc DESC LIMIT 16;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
            while (np < 48u && sqlite3_step(st) == SQLITE_ROW) {
                const char *fid = col_str(st, 0);
                const char *sc  = col_str(st, 1);
                const char *own = col_str(st, 2);
                bool is_shr = (strcmp(sc, "shared") == 0);
                if (is_shr && !allow_files_shr) continue;
                if (!is_shr && (!allow_files_priv || strcmp(own, ident) != 0)) continue;
                /* Dedupe by file_id */
                bool dup = false;
                for (size_t k = 0u; k < np; k++) {
                    if (strcmp(pool[k].kind, "file") == 0 && strcmp(pool[k].id, fid) == 0) { dup = true; break; }
                }
                if (dup) continue;
                RosieUnifiedHit *h = &pool[np++];
                memset(h, 0, sizeof(*h));
                rosie_strlcpy(h->kind, "file", sizeof(h->kind));
                rosie_strlcpy(h->id, fid, sizeof(h->id));
                rosie_strlcpy(h->title, col_str(st, 3), sizeof(h->title));
                compact_snippet(col_str(st, 4), h->snippet, sizeof(h->snippet));
                rosie_strlcpy(h->scope, is_shr ? "shared" : "private", sizeof(h->scope));
                h->ts    = (int64_t)sqlite3_column_int64(st, 5);
                h->score = (float)sqlite3_column_double(st, 6) + 2.0f;
            }
            sqlite3_finalize(st);
        }
    }

    /* 2. Meetings (private files/owner capability required) */
    if (allow_files_priv) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT m.id, m.title, m.summary_md, m.created_ts, (-bm25(meetings_fts)) AS sc "
                "FROM meetings_fts f JOIN meetings m ON m.id = f.meeting_id "
                "WHERE meetings_fts MATCH ? ORDER BY sc DESC LIMIT 10;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
            while (np < 48u && sqlite3_step(st) == SQLITE_ROW) {
                RosieUnifiedHit *h = &pool[np++];
                memset(h, 0, sizeof(*h));
                rosie_strlcpy(h->kind, "meeting", sizeof(h->kind));
                rosie_strlcpy(h->id, col_str(st, 0), sizeof(h->id));
                rosie_strlcpy(h->title, col_str(st, 1), sizeof(h->title));
                compact_snippet(col_str(st, 2), h->snippet, sizeof(h->snippet));
                if (!h->snippet[0]) rosie_strlcpy(h->snippet, "Meeting transcript match", sizeof(h->snippet));
                rosie_strlcpy(h->scope, "private", sizeof(h->scope));
                h->ts    = (int64_t)sqlite3_column_int64(st, 3);
                h->score = (float)sqlite3_column_double(st, 4) + 1.8f;
            }
            sqlite3_finalize(st);
        }
    }

    /* 3. Indexed Chat Messages (strictly caller's identity_id) */
    if (allow_chat) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT m.session_id, COALESCE(s.title, 'Chat'), m.content, m.ts, (-bm25(chat_messages_fts)) AS sc "
                "FROM chat_messages_fts "
                "JOIN chat_messages m ON m.msg_id = chat_messages_fts.rowid "
                "LEFT JOIN chat_sessions s ON s.identity_id = m.identity_id AND s.session_id = m.session_id "
                "WHERE chat_messages_fts MATCH ? AND m.identity_id = ? "
                "ORDER BY sc DESC LIMIT 8;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
            sqlite3_bind_text(st, 2, ident, -1, SQLITE_TRANSIENT);
            while (np < 48u && sqlite3_step(st) == SQLITE_ROW) {
                RosieUnifiedHit *h = &pool[np++];
                memset(h, 0, sizeof(*h));
                rosie_strlcpy(h->kind, "chat", sizeof(h->kind));
                rosie_strlcpy(h->id, col_str(st, 0), sizeof(h->id));
                rosie_strlcpy(h->title, col_str(st, 1), sizeof(h->title));
                compact_snippet(col_str(st, 2), h->snippet, sizeof(h->snippet));
                rosie_strlcpy(h->scope, "private", sizeof(h->scope));
                h->ts    = (int64_t)sqlite3_column_int64(st, 3);
                h->score = (float)sqlite3_column_double(st, 4) + 1.4f;
            }
            sqlite3_finalize(st);
        }
    }

    /* 4. Personal Memory Facts (RBAC enforced) */
    if (allow_mem_priv || allow_mem_shr) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT m.fact_id, m.owner_id, m.scope, m.norm_key, m.fact_value, m.updated_s, "
                "       (-bm25(memory_facts_fts)) AS sc "
                "FROM memory_facts_fts f JOIN memory_facts m ON m.fact_id = f.rowid "
                "WHERE memory_facts_fts MATCH ? ORDER BY sc DESC LIMIT 8;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
            while (np < 48u && sqlite3_step(st) == SQLITE_ROW) {
                const char *own = col_str(st, 1);
                const char *sc  = col_str(st, 2);
                bool is_shr = (strcmp(sc, "shared") == 0);
                if (is_shr && !allow_mem_shr) continue;
                if (!is_shr && (!allow_mem_priv || strcmp(own, ident) != 0)) continue;
                RosieUnifiedHit *h = &pool[np++];
                memset(h, 0, sizeof(*h));
                rosie_strlcpy(h->kind, "memory", sizeof(h->kind));
                snprintf(h->id, sizeof(h->id), "%lld", (long long)sqlite3_column_int64(st, 0));
                rosie_strlcpy(h->title, col_str(st, 3), sizeof(h->title));
                compact_snippet(col_str(st, 4), h->snippet, sizeof(h->snippet));
                rosie_strlcpy(h->scope, is_shr ? "shared" : "private", sizeof(h->scope));
                h->ts    = (int64_t)sqlite3_column_int64(st, 5);
                h->score = (float)sqlite3_column_double(st, 6) + 1.6f;
            }
            sqlite3_finalize(st);
        }
    }

    /* 5. Dictation History (owner/private files capability) */
    if (allow_files_priv) {
        sqlite3_stmt *st = NULL;
        if (sqlite3_prepare_v2(db->handle,
                "SELECT h.hist_id, h.profile, h.text, h.ts, (-bm25(dictation_history_fts)) AS sc "
                "FROM dictation_history_fts f JOIN dictation_history h ON h.hist_id = f.rowid "
                "WHERE dictation_history_fts MATCH ? ORDER BY sc DESC LIMIT 6;", -1, &st, NULL) == SQLITE_OK) {
            sqlite3_bind_text(st, 1, fts_q, -1, SQLITE_TRANSIENT);
            while (np < 48u && sqlite3_step(st) == SQLITE_ROW) {
                RosieUnifiedHit *h = &pool[np++];
                memset(h, 0, sizeof(*h));
                rosie_strlcpy(h->kind, "history", sizeof(h->kind));
                snprintf(h->id, sizeof(h->id), "%lld", (long long)sqlite3_column_int64(st, 0));
                rosie_strlcpy(h->title, col_str(st, 1), sizeof(h->title));
                compact_snippet(col_str(st, 2), h->snippet, sizeof(h->snippet));
                rosie_strlcpy(h->scope, "private", sizeof(h->scope));
                h->ts    = (int64_t)sqlite3_column_int64(st, 3);
                h->score = (float)sqlite3_column_double(st, 4) + 1.0f;
            }
            sqlite3_finalize(st);
        }
    }

    rosie_db_unlock(db);

    if (np > 1u) qsort(pool, np, sizeof(pool[0]), cmp_unified_hit);
    size_t take = (np < max_hits) ? np : max_hits;
    if (take > 0u) memcpy(hits_out, pool, take * sizeof(hits_out[0]));
    return take;
}

size_t rosie_unified_search_hybrid(RosieDb *db,
                                   const RosieAuthzCtx *authz,
                                   const RosieEmbedder *embedder_opt,
                                   const char *query,
                                   RosieUnifiedHit *hits_out,
                                   size_t max_hits) {
    if (!db || !db->handle || !authz || !query || !hits_out || max_hits == 0u) return 0u;
    RosieUnifiedHit pool[64];
    size_t np = rosie_unified_search(db, authz, query, pool, 48u);

    /* Semantic vector fusion over precomputed `vault_chunk_vecs` (catches typos & synonyms!) */
    bool allow_files_priv = (authz->caps_mask & ROSIE_CAP_FILES_PRIVATE) != 0u;
    bool allow_files_shr  = (authz->caps_mask & ROSIE_CAP_FILES_EVERYONE) != 0u;
    const char *ident     = authz->identity_id[0] ? authz->identity_id : "owner";
    if (embedder_opt && embedder_opt->embed && embedder_opt->dim > 0u &&
        embedder_opt->dim <= ROSIE_EMBED_MAX_DIM && (allow_files_priv || allow_files_shr)) {
        float *qv = (float *)calloc(embedder_opt->dim, sizeof(float));
        if (qv && embedder_opt->embed(embedder_opt->ctx, query, qv, embedder_opt->dim)) {
            (void)rosie_vec_l2_normalize_f32(qv, embedder_opt->dim);
            rosie_db_lock(db);
            sqlite3_stmt *vq = NULL;
            if (sqlite3_prepare_v2(db->handle,
                    "SELECT f.file_id, f.scope, f.owner_id, f.title, c.raw_text, f.updated_s, v.vec "
                    "FROM vault_chunk_vecs v "
                    "JOIN vault_chunks c ON c.chunk_id = v.chunk_id "
                    "JOIN vault_files f ON f.file_id = c.file_id "
                    "WHERE v.dim = ? AND f.deleted_at = 0;", -1, &vq, NULL) == SQLITE_OK) {
                sqlite3_bind_int(vq, 1, (int)embedder_opt->dim);
                while (sqlite3_step(vq) == SQLITE_ROW) {
                    const void *vb = sqlite3_column_blob(vq, 6);
                    int vbytes     = sqlite3_column_bytes(vq, 6);
                    if (!vb || (size_t)vbytes < (size_t)embedder_opt->dim * sizeof(float)) continue;
                    const char *fid = col_str(vq, 0);
                    const char *sc  = col_str(vq, 1);
                    const char *own = col_str(vq, 2);
                    bool is_shr = (strcmp(sc, "shared") == 0);
                    if (is_shr && !allow_files_shr) continue;
                    if (!is_shr && (!allow_files_priv || strcmp(own, ident) != 0)) continue;

                    float sim = rosie_vec_cosine_f32(qv, (const float *)vb, embedder_opt->dim);
                    if (sim < 0.22f) continue;

                    size_t existing = (size_t)-1;
                    for (size_t k = 0u; k < np; k++) {
                        if (strcmp(pool[k].kind, "file") == 0 && strcmp(pool[k].id, fid) == 0) {
                            existing = k;
                            break;
                        }
                    }
                    if (existing != (size_t)-1) {
                        pool[existing].score += sim * 2.5f;
                    } else if (np < 64u) {
                        RosieUnifiedHit *h = &pool[np++];
                        memset(h, 0, sizeof(*h));
                        rosie_strlcpy(h->kind, "file", sizeof(h->kind));
                        rosie_strlcpy(h->id, fid, sizeof(h->id));
                        rosie_strlcpy(h->title, col_str(vq, 3), sizeof(h->title));
                        compact_snippet(col_str(vq, 4), h->snippet, sizeof(h->snippet));
                        rosie_strlcpy(h->scope, is_shr ? "shared" : "private", sizeof(h->scope));
                        h->ts    = (int64_t)sqlite3_column_int64(vq, 5);
                        h->score = sim * 2.5f;
                    }
                }
                sqlite3_finalize(vq);
            }
            rosie_db_unlock(db);
        }
        free(qv);
    }

    if (np > 1u) qsort(pool, np, sizeof(pool[0]), cmp_unified_hit);
    size_t take = (np < max_hits) ? np : max_hits;
    if (take > 0u) memcpy(hits_out, pool, take * sizeof(hits_out[0]));
    return take;
}

size_t rosie_unified_search_hybrid_json(RosieDb *db,
                                        const RosieAuthzCtx *authz,
                                        const RosieEmbedder *embedder_opt,
                                        const char *query,
                                        char *out,
                                        size_t out_cap) {
    if (!out || out_cap < 16u) return 0u;
    rosie_strlcpy(out, "{\"ok\":true,\"hits\":[]}", out_cap);
    if (!db || !db->handle || !authz || !query) return strlen(out);

    RosieUnifiedHit hits[32];
    size_t n = rosie_unified_search_hybrid(db, authz, embedder_opt, query, hits, 32u);

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append(&sb, "{\"ok\":true,\"hits\":[");
    for (size_t i = 0u; i < n; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append(&sb, "{\"kind\":\"");
        rosie_json_append_escaped(&sb, hits[i].kind);
        rosie_str_append(&sb, "\",\"id\":\"");
        rosie_json_append_escaped(&sb, hits[i].id);
        rosie_str_append(&sb, "\",\"title\":\"");
        rosie_json_append_escaped(&sb, hits[i].title);
        rosie_str_append(&sb, "\",\"snippet\":\"");
        rosie_json_append_escaped(&sb, hits[i].snippet);
        rosie_str_append(&sb, "\",\"scope\":\"");
        rosie_json_append_escaped(&sb, hits[i].scope);
        rosie_str_append_fmt(&sb, "\",\"ts\":%lld}", (long long)hits[i].ts);
    }
    rosie_str_append(&sb, "]}");
    rosie_strlcpy(out, sb.data ? sb.data : "{\"ok\":true,\"hits\":[]}", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

size_t rosie_unified_search_json(RosieDb *db,
                                 const RosieAuthzCtx *authz,
                                 const char *query,
                                 char *out,
                                 size_t out_cap) {
    return rosie_unified_search_hybrid_json(db, authz, NULL, query, out, out_cap);
}

static uint32_t query_u32_locked(RosieDb *db, const char *sql) {
    sqlite3_stmt *st = NULL;
    uint32_t v = 0u;
    if (sqlite3_prepare_v2(db->handle, sql, -1, &st, NULL) == SQLITE_OK) {
        if (sqlite3_step(st) == SQLITE_ROW) v = (uint32_t)sqlite3_column_int(st, 0);
        sqlite3_finalize(st);
    }
    return v;
}

bool rosie_db_get_stats(RosieDb *db, RosieDbStats *out) {
    if (!db || !db->handle || !out) return false;
    memset(out, 0, sizeof(*out));
    rosie_db_lock(db);
    out->schema_version   = rosie_db_schema_version(db);
    out->healthy          = rosie_db_quick_check(db);
    out->vault_files      = query_u32_locked(db, "SELECT COUNT(*) FROM vault_files WHERE deleted_at = 0;");
    out->vault_trash      = query_u32_locked(db, "SELECT COUNT(*) FROM vault_files WHERE deleted_at > 0;");
    out->meetings         = query_u32_locked(db, "SELECT COUNT(*) FROM meetings;");
    out->open_tasks       = query_u32_locked(db, "SELECT COUNT(*) FROM meeting_tasks WHERE done = 0;");
    out->chat_sessions    = query_u32_locked(db, "SELECT COUNT(*) FROM chat_sessions;");
    out->chat_messages    = query_u32_locked(db, "SELECT COUNT(*) FROM chat_messages;");
    out->memory_facts     = query_u32_locked(db, "SELECT COUNT(*) FROM memory_facts;");
    out->kg_edges         = query_u32_locked(db, "SELECT COUNT(*) FROM kg_edges;");
    out->history_entries  = query_u32_locked(db, "SELECT COUNT(*) FROM dictation_history;");
    out->speaker_profiles = query_u32_locked(db, "SELECT COUNT(*) FROM speaker_profiles;");
    out->iot_devices      = query_u32_locked(db, "SELECT COUNT(*) FROM iot_devices;");
    out->workflow_runs    = query_u32_locked(db, "SELECT COUNT(*) FROM workflow_runs;");
    rosie_db_unlock(db);
    return true;
}

size_t rosie_db_format_stats_json(RosieDb *db, char *out, size_t out_cap) {
    if (!out || out_cap < 4u) return 0u;
    rosie_strlcpy(out, "{}", out_cap);
    RosieDbStats st;
    if (!rosie_db_get_stats(db, &st)) return 2u;
    snprintf(out, out_cap,
             "{\"schemaVersion\":%d,\"healthy\":%s,\"vaultFiles\":%u,\"vaultTrash\":%u,"
             "\"meetings\":%u,\"openTasks\":%u,\"chatSessions\":%u,\"chatMessages\":%u,"
             "\"memoryFacts\":%u,\"kgEdges\":%u,\"historyEntries\":%u,"
             "\"speakerProfiles\":%u,\"iotDevices\":%u,\"workflowRuns\":%u}",
             st.schema_version, st.healthy ? "true" : "false",
             st.vault_files, st.vault_trash, st.meetings, st.open_tasks,
             st.chat_sessions, st.chat_messages, st.memory_facts, st.kg_edges,
             st.history_entries, st.speaker_profiles, st.iot_devices, st.workflow_runs);
    return strlen(out);
}

static bool migration_marker_done(RosieDb *db, const char *marker) {
    rosie_db_lock(db);
    bool done = kv_exists_locked(db, "migration", marker);
    rosie_db_unlock(db);
    return done;
}

static void migration_marker_set(RosieDb *db, const char *marker) {
    static const uint8_t one[1] = { '1' };
    rosie_db_lock(db);
    (void)kv_put_blob_locked(db, "migration", marker, one, sizeof(one));
    rosie_db_unlock(db);
}

bool rosie_db_migrate_legacy_all(RosieDb *db,
                                 const RosieAuthzCtx *owner_authz,
                                 const char *data_dir_opt,
                                 const char *meeting_vault_dir_opt,
                                 const char *speakers_json_path_opt,
                                 const char *history_jsonl_path_opt,
                                 const char *memory_jsonl_path_opt,
                                 const char *wf_state_dir_opt) {
    if (!db || !db->handle) return false;

    if (data_dir_opt && *data_dir_opt && !migration_marker_done(db, "v2_chat_blobs")) {
        (void)rosie_chatdb_import_legacy_dir(db, data_dir_opt);
        migration_marker_set(db, "v2_chat_blobs");
    }
    if (meeting_vault_dir_opt && *meeting_vault_dir_opt && !migration_marker_done(db, "v2_meetings")) {
        (void)rosie_meeting_db_import_dir(db, meeting_vault_dir_opt);
        migration_marker_set(db, "v2_meetings");
    }
    if (speakers_json_path_opt && *speakers_json_path_opt && !migration_marker_done(db, "v2_speakers")) {
        (void)rosie_spkdb_import_json(db, speakers_json_path_opt);
        migration_marker_set(db, "v2_speakers");
    }
    if (history_jsonl_path_opt && *history_jsonl_path_opt && !migration_marker_done(db, "v2_history")) {
        (void)rosie_histdb_import_jsonl(db, history_jsonl_path_opt);
        migration_marker_set(db, "v2_history");
    }
    if (owner_authz && memory_jsonl_path_opt && *memory_jsonl_path_opt && !migration_marker_done(db, "v2_memory")) {
        (void)rosie_memdb_import_legacy_jsonl(db, owner_authz, memory_jsonl_path_opt);
        migration_marker_set(db, "v2_memory");
    }
    if (wf_state_dir_opt && *wf_state_dir_opt && !migration_marker_done(db, "v2_workflows")) {
        (void)rosie_wfdb_import_dir(db, wf_state_dir_opt);
        migration_marker_set(db, "v2_workflows");
    }
    return true;
}
