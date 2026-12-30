/* Pure C17 Portable SQLite3 WAL Core & Schema Migration Engine (`src/core/rosie_db.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers in public API.
 * Uses the vendored single-file SQLite amalgamation (`third_party/sqlite3.c`) with
 * guaranteed FTS5, WAL durability (`synchronous=FULL`), foreign keys, and `:memory:` support
 * for deterministic unit testing across Linux, Windows, and macOS.
 *
 * Schema v2 unifies ALL Rosie durable state into a single ACID database (`rosie.sqlite`):
 *   - Drop-Vault files, resumable uploads, TOC sections, FTS5 chunks, outbox jobs, entity_links
 *   - Scoped Chat Store (`kv_blobs` + `chat_sessions` + `chat_messages` + `chat_messages_fts`)
 *   - Meeting Vault (`meetings`, `meeting_segments/notes/bookmarks/qas/tasks`, `meetings_fts`)
 *   - 3-Layer Personal Memory & Knowledge Graph (`memory_facts/episodes`, `memory_facts_fts`, `kg_*`)
 *   - Dictation History (`dictation_history`, `dictation_history_fts`)
 *   - Voice Profiles (`speaker_profiles`, `speaker_cohort`)
 *   - Smart Home Registry (`iot_devices`, `iot_meta`)
 *   - Workflow Reliability State & Run Audit Log (`workflow_states`, `workflow_runs`)
 */
#ifndef ROSIE_CORE_DB_H
#define ROSIE_CORE_DB_H

#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Forward declarations so consumers don't need to pull in sqlite3.h unless binding statements. */
typedef struct sqlite3 sqlite3;
typedef struct sqlite3_stmt sqlite3_stmt;

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_DB_SCHEMA_VERSION 3

typedef struct {
    sqlite3   *handle;
    char       path[512];
    RosieMutex mu;
    bool       mu_inited;
    bool       is_memory;
} RosieDb;

/* Resolve default database path (`<data_dir>/.rosie_index/rosie.sqlite`).
 * When `data_dir_opt == NULL`, uses `rosie_fs_data_dir()` + `"rosie"`.
 * Caller owns returned string and must free with `free()`. */
char *rosie_db_default_path(const char *data_dir_opt);

/* Open (or create) the SQLite database at `path` (pass `":memory:"` for in-memory tests).
 * Configures WAL mode (for disk DBs), `synchronous=FULL`, `foreign_keys=ON`, `busy_timeout=5000`,
 * and runs idempotent forward-only schema migrations up to `ROSIE_DB_SCHEMA_VERSION`.
 * Returns true on success; on failure, `db` is left cleanly zeroed. */
bool rosie_db_open(RosieDb *db, const char *path);

/* Close the database cleanly and destroy its mutex. Safe no-op on NULL or zeroed struct. */
void rosie_db_close(RosieDb *db);

/* Optional process-wide shared DB registry (lock-free atomic pointer).
 * Defaults to NULL so isolated unit tests never cross-talk; daemons attach their opened
 * unified `rosie.sqlite` handle on startup and detach (`NULL`) before closing. */
void     rosie_db_set_shared(RosieDb *db_opt);
RosieDb *rosie_db_shared(void);

/* Lock/unlock the serialized DB mutex (guarding multi-statement transactions across threads). */
void rosie_db_lock(RosieDb *db);
void rosie_db_unlock(RosieDb *db);

/* Execute a single or multi-statement SQL script (no result rows). */
bool rosie_db_exec(RosieDb *db, const char *sql, char *err_out, size_t err_cap);

/* Transaction helpers (IMMEDIATE acquires write lock upfront to prevent SQLITE_BUSY upgrades). */
bool rosie_db_begin_immediate(RosieDb *db);
bool rosie_db_commit(RosieDb *db);
void rosie_db_rollback(RosieDb *db);

/* Query current PRAGMA user_version (returns -1 on error). */
int rosie_db_schema_version(RosieDb *db);

/* Verify database integrity via `PRAGMA quick_check` (returns true if "ok"). */
bool rosie_db_quick_check(RosieDb *db);

/* Shared DRY Turkish+English UTF-8 case & diacritic folding for FTS5 indexing & querying.
 * Caller owns returned string and frees with `free()`. */
char *rosie_db_fold_utf8(const char *s);

/* Build a safe FTS5 prefix MATCH expression from arbitrary user input (`"foo* bar*"`).
 * Returns false if input has no searchable alphanumeric tokens. */
bool rosie_db_build_fts_query(const char *raw_query, char *out, size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_DB_H */
