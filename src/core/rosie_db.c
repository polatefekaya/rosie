/* Pure C17 Portable SQLite3 WAL Core & Schema Migration implementation (v1 -> v2). */
#include "core/rosie_db.h"

#include <ctype.h>
#include <stdatomic.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static _Atomic uintptr_t g_shared_rosie_db = 0u;

void rosie_db_set_shared(RosieDb *db_opt) {
    atomic_store_explicit(&g_shared_rosie_db, (uintptr_t)db_opt, memory_order_release);
}

RosieDb *rosie_db_shared(void) {
    return (RosieDb *)atomic_load_explicit(&g_shared_rosie_db, memory_order_acquire);
}

static bool db_exec_raw(sqlite3 *h, const char *sql, char *err_out, size_t err_cap) {
    if (!h || !sql) return false;
    char *errmsg = NULL;
    int rc = sqlite3_exec(h, sql, NULL, NULL, &errmsg);
    if (rc != SQLITE_OK) {
        if (err_out && err_cap > 0u) {
            rosie_strlcpy(err_out, errmsg ? errmsg : sqlite3_errmsg(h), err_cap);
        }
        if (errmsg) sqlite3_free(errmsg);
        return false;
    }
    if (err_out && err_cap > 0u) err_out[0] = '\0';
    return true;
}

static int db_get_user_version_raw(sqlite3 *h) {
    if (!h) return -1;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(h, "PRAGMA user_version;", -1, &st, NULL) != SQLITE_OK) {
        return -1;
    }
    int ver = -1;
    if (sqlite3_step(st) == SQLITE_ROW) {
        ver = sqlite3_column_int(st, 0);
    }
    sqlite3_finalize(st);
    return ver;
}

/* Schema v1 statements (Drop-Vault + Memory/KG base tables) split under ISO C17 literal cap. */
static const char *const k_schema_v1_stmts[] = {
    "CREATE TABLE IF NOT EXISTS vault_files ("
    "  file_id        TEXT PRIMARY KEY,"
    "  scope          TEXT NOT NULL,"
    "  owner_id       TEXT NOT NULL,"
    "  rel_path       TEXT NOT NULL,"
    "  title          TEXT NOT NULL,"
    "  mime           TEXT NOT NULL,"
    "  size_bytes     INTEGER NOT NULL DEFAULT 0,"
    "  sha256         TEXT NOT NULL,"
    "  mtime_us       INTEGER NOT NULL DEFAULT 0,"
    "  is_encrypted   INTEGER NOT NULL DEFAULT 0,"
    "  index_state    INTEGER NOT NULL DEFAULT 0,"
    "  index_error    TEXT NOT NULL DEFAULT '',"
    "  extracted_md   TEXT NOT NULL DEFAULT '',"
    "  created_s      INTEGER NOT NULL,"
    "  updated_s      INTEGER NOT NULL,"
    "  deleted_at     INTEGER NOT NULL DEFAULT 0,"
    "  trash_path     TEXT NOT NULL DEFAULT '',"
    "  rev            INTEGER NOT NULL DEFAULT 1"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_vault_files_active"
    "  ON vault_files(scope, owner_id, deleted_at, updated_s DESC);"
    "CREATE INDEX IF NOT EXISTS idx_vault_files_path"
    "  ON vault_files(scope, owner_id, rel_path, deleted_at);"
    "CREATE INDEX IF NOT EXISTS idx_vault_files_sha"
    "  ON vault_files(sha256);",

    "CREATE TABLE IF NOT EXISTS vault_uploads ("
    "  upload_id       TEXT PRIMARY KEY,"
    "  scope           TEXT NOT NULL,"
    "  owner_id        TEXT NOT NULL,"
    "  target_rel_path TEXT NOT NULL,"
    "  mime            TEXT NOT NULL,"
    "  expected_size   INTEGER NOT NULL,"
    "  expected_sha256 TEXT NOT NULL,"
    "  bytes_received  INTEGER NOT NULL DEFAULT 0,"
    "  stage_path      TEXT NOT NULL,"
    "  encrypt_at_rest INTEGER NOT NULL DEFAULT 0,"
    "  link_kind       TEXT NOT NULL DEFAULT '',"
    "  link_id         TEXT NOT NULL DEFAULT '',"
    "  state           TEXT NOT NULL DEFAULT 'OPEN',"
    "  created_s       INTEGER NOT NULL,"
    "  updated_s       INTEGER NOT NULL"
    ");",

    "CREATE TABLE IF NOT EXISTS vault_sections ("
    "  section_id     INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  file_id        TEXT NOT NULL REFERENCES vault_files(file_id) ON DELETE CASCADE,"
    "  parent_ord     INTEGER NOT NULL DEFAULT -1,"
    "  ord            INTEGER NOT NULL,"
    "  level          INTEGER NOT NULL DEFAULT 1,"
    "  title          TEXT NOT NULL,"
    "  page_start     INTEGER NOT NULL DEFAULT 0,"
    "  page_end       INTEGER NOT NULL DEFAULT 0,"
    "  body_text      TEXT NOT NULL DEFAULT '',"
    "  context_prefix TEXT NOT NULL DEFAULT ''"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_vault_sections_file"
    "  ON vault_sections(file_id, ord);",

    "CREATE TABLE IF NOT EXISTS vault_chunks ("
    "  chunk_id       INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  file_id        TEXT NOT NULL REFERENCES vault_files(file_id) ON DELETE CASCADE,"
    "  section_id     INTEGER NOT NULL DEFAULT 0,"
    "  chunk_idx      INTEGER NOT NULL,"
    "  breadcrumb     TEXT NOT NULL DEFAULT '',"
    "  raw_text       TEXT NOT NULL,"
    "  folded_text    TEXT NOT NULL,"
    "  context_prefix TEXT NOT NULL DEFAULT ''"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_vault_chunks_file"
    "  ON vault_chunks(file_id, chunk_idx);"
    "CREATE VIRTUAL TABLE IF NOT EXISTS vault_chunks_fts USING fts5("
    "  title,"
    "  breadcrumb,"
    "  folded_text,"
    "  context_prefix,"
    "  content='',"
    "  tokenize='unicode61'"
    ");",

    "CREATE TABLE IF NOT EXISTS entity_links ("
    "  src_kind   TEXT NOT NULL,"
    "  src_id     TEXT NOT NULL,"
    "  dst_kind   TEXT NOT NULL,"
    "  dst_id     TEXT NOT NULL,"
    "  relation   TEXT NOT NULL DEFAULT 'references',"
    "  created_s  INTEGER NOT NULL,"
    "  PRIMARY KEY (src_kind, src_id, dst_kind, dst_id, relation)"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_entity_links_dst"
    "  ON entity_links(dst_kind, dst_id);"
    "CREATE TABLE IF NOT EXISTS vault_outbox_jobs ("
    "  job_id        INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  job_type      TEXT NOT NULL,"
    "  file_id       TEXT NOT NULL,"
    "  state         TEXT NOT NULL DEFAULT 'PENDING',"
    "  attempts      INTEGER NOT NULL DEFAULT 0,"
    "  max_attempts  INTEGER NOT NULL DEFAULT 3,"
    "  next_run_s    INTEGER NOT NULL DEFAULT 0,"
    "  lease_until_s INTEGER NOT NULL DEFAULT 0,"
    "  last_error    TEXT NOT NULL DEFAULT '',"
    "  created_s     INTEGER NOT NULL,"
    "  updated_s     INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_outbox_poll"
    "  ON vault_outbox_jobs(state, next_run_s, job_id);"
    "CREATE INDEX IF NOT EXISTS idx_outbox_file"
    "  ON vault_outbox_jobs(file_id, job_type);",

    "CREATE TABLE IF NOT EXISTS memory_facts ("
    "  fact_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  owner_id     TEXT NOT NULL,"
    "  scope        TEXT NOT NULL DEFAULT 'private',"
    "  category     TEXT NOT NULL DEFAULT 'fact',"
    "  norm_key     TEXT NOT NULL,"
    "  fact_value   TEXT NOT NULL,"
    "  source_kind  TEXT NOT NULL DEFAULT '',"
    "  source_id    TEXT NOT NULL DEFAULT '',"
    "  pinned       INTEGER NOT NULL DEFAULT 0,"
    "  created_s    INTEGER NOT NULL,"
    "  updated_s    INTEGER NOT NULL,"
    "  UNIQUE (owner_id, scope, norm_key)"
    ");"
    "CREATE TABLE IF NOT EXISTS memory_episodes ("
    "  episode_id   INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  owner_id     TEXT NOT NULL,"
    "  source_kind  TEXT NOT NULL,"
    "  source_id    TEXT NOT NULL,"
    "  summary      TEXT NOT NULL,"
    "  created_s    INTEGER NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS kg_entities ("
    "  entity_id    INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  owner_id     TEXT NOT NULL,"
    "  kind         TEXT NOT NULL,"
    "  norm_name    TEXT NOT NULL,"
    "  display_name TEXT NOT NULL,"
    "  updated_s    INTEGER NOT NULL,"
    "  UNIQUE (owner_id, kind, norm_name)"
    ");"
    "CREATE TABLE IF NOT EXISTS kg_edges ("
    "  edge_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  owner_id     TEXT NOT NULL,"
    "  src_entity   INTEGER NOT NULL REFERENCES kg_entities(entity_id) ON DELETE CASCADE,"
    "  relation     TEXT NOT NULL,"
    "  dst_entity   INTEGER NOT NULL REFERENCES kg_entities(entity_id) ON DELETE CASCADE,"
    "  source_kind  TEXT NOT NULL DEFAULT '',"
    "  source_id    TEXT NOT NULL DEFAULT '',"
    "  confidence   REAL NOT NULL DEFAULT 1.0,"
    "  updated_s    INTEGER NOT NULL,"
    "  UNIQUE (owner_id, src_entity, relation, dst_entity)"
    ");"
};

/* Schema v2 statements: unify Chat Store, Meetings, Memory FTS5, Dictation History,
 * Speaker Profiles, Smart Home Registry, Workflow Reliability State & Run Audit Log. */
static const char *const k_schema_v2_stmts[] = {
    /* 1. Generic transactional KV blob store (backs RosieChatStore SQLite vtable + migration markers) */
    "CREATE TABLE IF NOT EXISTS kv_blobs ("
    "  namespace TEXT NOT NULL,"
    "  rel_key   TEXT NOT NULL,"
    "  payload   BLOB NOT NULL,"
    "  updated_s INTEGER NOT NULL,"
    "  PRIMARY KEY (namespace, rel_key)"
    ");",

    /* 2. Indexed Chat Sessions & Messages + FTS5 */
    "CREATE TABLE IF NOT EXISTS chat_sessions ("
    "  identity_id TEXT NOT NULL,"
    "  session_id  TEXT NOT NULL,"
    "  title       TEXT NOT NULL DEFAULT '',"
    "  summary     TEXT NOT NULL DEFAULT '',"
    "  created_s   INTEGER NOT NULL,"
    "  updated_s   INTEGER NOT NULL,"
    "  msg_count   INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (identity_id, session_id)"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_chat_sessions_ident"
    "  ON chat_sessions(identity_id, updated_s DESC);"
    "CREATE TABLE IF NOT EXISTS chat_messages ("
    "  msg_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  identity_id TEXT NOT NULL,"
    "  session_id  TEXT NOT NULL,"
    "  role        TEXT NOT NULL,"
    "  speaker     TEXT NOT NULL DEFAULT '',"
    "  content     TEXT NOT NULL,"
    "  folded_text TEXT NOT NULL,"
    "  tool_name   TEXT NOT NULL DEFAULT '',"
    "  ts          INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_chat_messages_sess"
    "  ON chat_messages(identity_id, session_id, msg_id);"
    "CREATE VIRTUAL TABLE IF NOT EXISTS chat_messages_fts USING fts5("
    "  title,"
    "  speaker,"
    "  folded_text,"
    "  content='',"
    "  tokenize='unicode61'"
    ");",

    /* 3. Meeting Vault (metadata, segments, notes, bookmarks, Q&As, indexed tasks, FTS5) */
    "CREATE TABLE IF NOT EXISTS meetings ("
    "  id              TEXT PRIMARY KEY,"
    "  title           TEXT NOT NULL DEFAULT '',"
    "  created_ts      INTEGER NOT NULL,"
    "  duration_ms     INTEGER NOT NULL DEFAULT 0,"
    "  template_name   TEXT NOT NULL DEFAULT 'general',"
    "  capture_mode    INTEGER NOT NULL DEFAULT 0,"
    "  audio_rel       TEXT NOT NULL DEFAULT '',"
    "  summary_md      TEXT NOT NULL DEFAULT '',"
    "  action_items_md TEXT NOT NULL DEFAULT '',"
    "  updated_s       INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_meetings_created"
    "  ON meetings(created_ts DESC);"
    "CREATE TABLE IF NOT EXISTS meeting_segments ("
    "  seg_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  meeting_id  TEXT NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,"
    "  seq         INTEGER NOT NULL,"
    "  offset_ms   INTEGER NOT NULL,"
    "  duration_ms INTEGER NOT NULL DEFAULT 0,"
    "  speaker     TEXT NOT NULL,"
    "  text        TEXT NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_meeting_segments_mid"
    "  ON meeting_segments(meeting_id, seq);"
    "CREATE TABLE IF NOT EXISTS meeting_notes ("
    "  note_id    INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  meeting_id TEXT NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,"
    "  offset_ms  INTEGER NOT NULL,"
    "  text       TEXT NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS meeting_bookmarks ("
    "  bm_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  meeting_id TEXT NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,"
    "  offset_ms  INTEGER NOT NULL,"
    "  image_rel  TEXT NOT NULL DEFAULT '',"
    "  caption    TEXT NOT NULL DEFAULT ''"
    ");"
    "CREATE TABLE IF NOT EXISTS meeting_qas ("
    "  qa_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  meeting_id TEXT NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,"
    "  offset_ms  INTEGER NOT NULL,"
    "  question   TEXT NOT NULL,"
    "  answer     TEXT NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS meeting_tasks ("
    "  meeting_id TEXT NOT NULL REFERENCES meetings(id) ON DELETE CASCADE,"
    "  action_idx INTEGER NOT NULL,"
    "  owner      TEXT NOT NULL DEFAULT '',"
    "  text       TEXT NOT NULL,"
    "  done       INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (meeting_id, action_idx)"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_meeting_tasks_done"
    "  ON meeting_tasks(done, meeting_id, action_idx);"
    "CREATE VIRTUAL TABLE IF NOT EXISTS meetings_fts USING fts5("
    "  meeting_id UNINDEXED,"
    "  title,"
    "  folded_body,"
    "  tokenize='unicode61'"
    ");",

    /* 4. Personal Memory FTS5 + Dictation History + FTS5 */
    "CREATE VIRTUAL TABLE IF NOT EXISTS memory_facts_fts USING fts5("
    "  norm_key,"
    "  folded_val,"
    "  category,"
    "  content='',"
    "  tokenize='unicode61'"
    ");"
    "CREATE TABLE IF NOT EXISTS dictation_history ("
    "  hist_id     INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  ts          INTEGER NOT NULL,"
    "  profile     TEXT NOT NULL DEFAULT '',"
    "  text        TEXT NOT NULL,"
    "  folded_text TEXT NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_dictation_history_ts"
    "  ON dictation_history(ts DESC, hist_id DESC);"
    "CREATE VIRTUAL TABLE IF NOT EXISTS dictation_history_fts USING fts5("
    "  profile,"
    "  folded_text,"
    "  content='',"
    "  tokenize='unicode61'"
    ");",

    /* 5. Voice Profiles & Background Cohort (exact float32 BLOB embeddings + agent_prompt) */
    "CREATE TABLE IF NOT EXISTS speaker_profiles ("
    "  name           TEXT PRIMARY KEY,"
    "  backend        TEXT NOT NULL DEFAULT '',"
    "  dim            INTEGER NOT NULL DEFAULT 0,"
    "  n_protos       INTEGER NOT NULL DEFAULT 0,"
    "  protos_blob    BLOB NOT NULL,"
    "  counts_blob    BLOB NOT NULL,"
    "  anchor_locked  INTEGER NOT NULL DEFAULT 0,"
    "  total_samples  INTEGER NOT NULL DEFAULT 0,"
    "  created_ts     INTEGER NOT NULL DEFAULT 0,"
    "  updated_ts     INTEGER NOT NULL DEFAULT 0,"
    "  role           INTEGER NOT NULL DEFAULT 1,"
    "  preferred_lang TEXT NOT NULL DEFAULT '',"
    "  tts_voice      TEXT NOT NULL DEFAULT '',"
    "  agent_prompt   TEXT NOT NULL DEFAULT ''"
    ");"
    "CREATE TABLE IF NOT EXISTS speaker_cohort ("
    "  seq      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  backend  TEXT NOT NULL,"
    "  dim      INTEGER NOT NULL,"
    "  emb_blob BLOB NOT NULL"
    ");",

    /* 6. Smart Home Registry & Workflow Reliability State + Run Audit Log */
    "CREATE TABLE IF NOT EXISTS iot_devices ("
    "  id             TEXT PRIMARY KEY,"
    "  name           TEXT NOT NULL,"
    "  room           TEXT NOT NULL DEFAULT '',"
    "  mqtt_cmd_topic TEXT NOT NULL DEFAULT '',"
    "  ha_entity_id   TEXT NOT NULL DEFAULT '',"
    "  kind           INTEGER NOT NULL DEFAULT 0,"
    "  state_on       INTEGER NOT NULL DEFAULT 0,"
    "  state_str      TEXT NOT NULL DEFAULT '',"
    "  updated_s      INTEGER NOT NULL DEFAULT 0"
    ");"
    "CREATE TABLE IF NOT EXISTS iot_meta ("
    "  meta_key   TEXT PRIMARY KEY,"
    "  meta_value TEXT NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS workflow_states ("
    "  slug                 TEXT PRIMARY KEY,"
    "  payload              TEXT NOT NULL,"
    "  consecutive_failures INTEGER NOT NULL DEFAULT 0,"
    "  circuit_open         INTEGER NOT NULL DEFAULT 0,"
    "  last_failure_us      INTEGER NOT NULL DEFAULT 0,"
    "  last_success_us      INTEGER NOT NULL DEFAULT 0,"
    "  last_error           TEXT NOT NULL DEFAULT '',"
    "  updated_s            INTEGER NOT NULL"
    ");"
    "CREATE TABLE IF NOT EXISTS workflow_runs ("
    "  run_id      INTEGER PRIMARY KEY AUTOINCREMENT,"
    "  slug        TEXT NOT NULL,"
    "  status      TEXT NOT NULL,"
    "  started_us  INTEGER NOT NULL,"
    "  finished_us INTEGER NOT NULL DEFAULT 0,"
    "  detail      TEXT NOT NULL DEFAULT ''"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_workflow_runs_slug"
    "  ON workflow_runs(slug, started_us DESC);"
};

/* Schema v3 statements: L2-normalized float32 vector BLOB tables for hybrid semantic RRF search
 * across Drop-Vault chunks, Personal Memory facts, and Meetings (zero C++ extension deps!). */
static const char *const k_schema_v3_stmts[] = {
    "CREATE TABLE IF NOT EXISTS vault_chunk_vecs ("
    "  chunk_id  INTEGER PRIMARY KEY REFERENCES vault_chunks(chunk_id) ON DELETE CASCADE,"
    "  model     TEXT NOT NULL,"
    "  dim       INTEGER NOT NULL,"
    "  vec       BLOB NOT NULL,"
    "  updated_s INTEGER NOT NULL"
    ");"
    "CREATE INDEX IF NOT EXISTS idx_vault_chunk_vecs_model ON vault_chunk_vecs(model, dim);",

    "CREATE TABLE IF NOT EXISTS memory_fact_vecs ("
    "  fact_id   INTEGER PRIMARY KEY REFERENCES memory_facts(fact_id) ON DELETE CASCADE,"
    "  model     TEXT NOT NULL,"
    "  dim       INTEGER NOT NULL,"
    "  vec       BLOB NOT NULL,"
    "  updated_s INTEGER NOT NULL"
    ");",

    "CREATE TABLE IF NOT EXISTS meeting_vecs ("
    "  meeting_id TEXT PRIMARY KEY REFERENCES meetings(id) ON DELETE CASCADE,"
    "  model      TEXT NOT NULL,"
    "  dim        INTEGER NOT NULL,"
    "  vec        BLOB NOT NULL,"
    "  updated_s  INTEGER NOT NULL"
    ");"
};

static bool db_apply_migrations(sqlite3 *h) {
    int ver = db_get_user_version_raw(h);
    if (ver < 0) return false;
    if (ver == 0) {
        if (!db_exec_raw(h, "BEGIN IMMEDIATE;", NULL, 0u)) return false;
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_schema_v1_stmts); i++) {
            if (!db_exec_raw(h, k_schema_v1_stmts[i], NULL, 0u)) {
                (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
                return false;
            }
        }
        if (!db_exec_raw(h, "PRAGMA user_version = 1; COMMIT;", NULL, 0u)) {
            (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
            return false;
        }
        ver = 1;
    }
    if (ver == 1) {
        if (!db_exec_raw(h, "BEGIN IMMEDIATE;", NULL, 0u)) return false;
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_schema_v2_stmts); i++) {
            if (!db_exec_raw(h, k_schema_v2_stmts[i], NULL, 0u)) {
                (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
                return false;
            }
        }
        if (!db_exec_raw(h, "PRAGMA user_version = 2; COMMIT;", NULL, 0u)) {
            (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
            return false;
        }
        ver = 2;
    }
    if (ver == 2) {
        if (!db_exec_raw(h, "BEGIN IMMEDIATE;", NULL, 0u)) return false;
        for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_schema_v3_stmts); i++) {
            if (!db_exec_raw(h, k_schema_v3_stmts[i], NULL, 0u)) {
                (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
                return false;
            }
        }
        if (!db_exec_raw(h, "PRAGMA user_version = 3; COMMIT;", NULL, 0u)) {
            (void)db_exec_raw(h, "ROLLBACK;", NULL, 0u);
            return false;
        }
        ver = 3;
    }
    return ver == ROSIE_DB_SCHEMA_VERSION;
}

char *rosie_db_default_path(const char *data_dir_opt) {
    if (data_dir_opt && *data_dir_opt) {
        return rosie_fs_join3(data_dir_opt, ".rosie_index", "rosie.sqlite");
    }
    char *dd = rosie_user_data_dir();
    if (!dd) return NULL;
    char *rdir = rosie_fs_join(dd, "rosie");
    free(dd);
    if (!rdir) return NULL;
    char *res = rosie_fs_join3(rdir, ".rosie_index", "rosie.sqlite");
    free(rdir);
    return res;
}

bool rosie_db_open(RosieDb *db, const char *path) {
    if (!db || !path || !*path) return false;
    memset(db, 0, sizeof(*db));

    bool is_mem = (strcmp(path, ":memory:") == 0);
    if (!is_mem) {
        char *parent = rosie_fs_dirname(path);
        if (parent) {
            (void)rosie_fs_mkdir_p(parent);
            free(parent);
        }
    }

    sqlite3 *h = NULL;
    int flags = SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE | SQLITE_OPEN_FULLMUTEX;
    if (sqlite3_open_v2(path, &h, flags, NULL) != SQLITE_OK || !h) {
        if (h) sqlite3_close(h);
        return false;
    }

    (void)sqlite3_busy_timeout(h, 5000);
    if (!db_exec_raw(h, "PRAGMA foreign_keys = ON;", NULL, 0u)) {
        sqlite3_close(h);
        return false;
    }
    if (!is_mem) {
        /* WAL + synchronous=FULL provides true power-loss commit durability with fast readers. */
        if (!db_exec_raw(h, "PRAGMA journal_mode = WAL; PRAGMA synchronous = FULL;", NULL, 0u)) {
            sqlite3_close(h);
            return false;
        }
    }

    if (!db_apply_migrations(h)) {
        sqlite3_close(h);
        return false;
    }

    db->handle    = h;
    db->is_memory = is_mem;
    rosie_strlcpy(db->path, path, sizeof(db->path));
    rosie_mutex_init(&db->mu);
    db->mu_inited = true;
    return true;
}

void rosie_db_close(RosieDb *db) {
    if (!db) return;
    if (db->mu_inited) rosie_mutex_lock(&db->mu);
    if (db->handle) {
        (void)sqlite3_close_v2(db->handle);
        db->handle = NULL;
    }
    if (db->mu_inited) {
        rosie_mutex_unlock(&db->mu);
        rosie_mutex_destroy(&db->mu);
        db->mu_inited = false;
    }
    db->path[0] = '\0';
    db->is_memory = false;
}

void rosie_db_lock(RosieDb *db) {
    if (db && db->mu_inited) rosie_mutex_lock(&db->mu);
}

void rosie_db_unlock(RosieDb *db) {
    if (db && db->mu_inited) rosie_mutex_unlock(&db->mu);
}

bool rosie_db_exec(RosieDb *db, const char *sql, char *err_out, size_t err_cap) {
    if (!db || !db->handle || !sql) return false;
    return db_exec_raw(db->handle, sql, err_out, err_cap);
}

bool rosie_db_begin_immediate(RosieDb *db) {
    return rosie_db_exec(db, "BEGIN IMMEDIATE;", NULL, 0u);
}

bool rosie_db_commit(RosieDb *db) {
    return rosie_db_exec(db, "COMMIT;", NULL, 0u);
}

void rosie_db_rollback(RosieDb *db) {
    if (db && db->handle) {
        (void)db_exec_raw(db->handle, "ROLLBACK;", NULL, 0u);
    }
}

int rosie_db_schema_version(RosieDb *db) {
    if (!db || !db->handle) return -1;
    return db_get_user_version_raw(db->handle);
}

bool rosie_db_quick_check(RosieDb *db) {
    if (!db || !db->handle) return false;
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(db->handle, "PRAGMA quick_check;", -1, &st, NULL) != SQLITE_OK) {
        return false;
    }
    bool ok = false;
    if (sqlite3_step(st) == SQLITE_ROW) {
        const unsigned char *txt = sqlite3_column_text(st, 0);
        ok = (txt && strcmp((const char *)txt, "ok") == 0);
    }
    sqlite3_finalize(st);
    return ok;
}

char *rosie_db_fold_utf8(const char *s) {
    if (!s) return rosie_strdup("");
    char *low = rosie_utf8_tolower(s);
    if (!low) return rosie_strdup("");
    RosieStr out;
    rosie_str_init(&out, strlen(low) + 16u);
    const unsigned char *p = (const unsigned char *)low;
    while (*p) {
        if (*p < 0x80u) {
            rosie_str_append_char(&out, (char)*p);
            p++;
        } else if (p[0] == 0xC3u && p[1]) {
            switch (p[1]) {
            case 0xA7u: case 0x87u: rosie_str_append_char(&out, 'c'); break; /* ç/Ç */
            case 0xB6u: case 0x96u: rosie_str_append_char(&out, 'o'); break; /* ö/Ö */
            case 0xBCu: case 0x9Cu: rosie_str_append_char(&out, 'u'); break; /* ü/Ü */
            case 0xA4u: case 0x84u: rosie_str_append_char(&out, 'a'); break; /* ä/Ä */
            case 0xA9u: case 0xA8u: rosie_str_append_char(&out, 'e'); break; /* é/è */
            case 0xB1u:             rosie_str_append_char(&out, 'n'); break; /* ñ */
            case 0x9Fu:             rosie_str_append(&out, "ss");     break; /* ß */
            default: rosie_str_append_len(&out, (const char *)p, 2u); break;
            }
            p += 2;
        } else if (p[0] == 0xC4u && p[1]) {
            if (p[1] == 0x9Fu || p[1] == 0x9Eu) rosie_str_append_char(&out, 'g');      /* ğ/Ğ */
            else if (p[1] == 0xB1u || p[1] == 0xB0u) rosie_str_append_char(&out, 'i'); /* ı/İ */
            else rosie_str_append_len(&out, (const char *)p, 2u);
            p += 2;
        } else if (p[0] == 0xC5u && p[1]) {
            if (p[1] == 0x9Fu || p[1] == 0x9Eu) rosie_str_append_char(&out, 's');      /* ş/Ş */
            else rosie_str_append_len(&out, (const char *)p, 2u);
            p += 2;
        } else {
            rosie_str_append_char(&out, (char)*p);
            p++;
        }
    }
    free(low);
    char *res = out.data ? out.data : rosie_strdup("");
    return res;
}

bool rosie_db_build_fts_query(const char *raw_query, char *out, size_t out_cap) {
    if (!out || out_cap < 4u) return false;
    out[0] = '\0';
    if (!raw_query || !*raw_query) return false;

    char *folded = rosie_db_fold_utf8(raw_query);
    if (!folded) return false;

    RosieStr sb;
    rosie_str_init(&sb, 128u);
    const char *p = folded;
    int tokens = 0;
    while (*p && tokens < 12) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        if (!*p) break;
        const char *st = p;
        while (*p && (isalnum((unsigned char)*p) || *p == '_')) p++;
        size_t n = (size_t)(p - st);
        if (n >= 2u) {
            if (tokens > 0) rosie_str_append_char(&sb, ' ');
            rosie_str_append_len(&sb, st, n);
            rosie_str_append_char(&sb, '*');
            tokens++;
        }
    }
    free(folded);
    if (tokens == 0) {
        rosie_str_clear(&sb);
        return false;
    }
    rosie_strlcpy(out, sb.data ? sb.data : "", out_cap);
    rosie_str_clear(&sb);
    return out[0] != '\0';
}
