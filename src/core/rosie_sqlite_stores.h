/* Pure C17 Unified SQLite Persistence Stores, Lossless Migrator & Cross-Everything FTS5 Search
 * (`src/core/rosie_sqlite_stores.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers in public API — compiles identically across
 * Linux, Windows (MinGW), and macOS.
 *
 * Single Responsibility (SRP) + Open/Closed (OCP) + Dependency Inversion (DIP):
 *   Every store accepts an explicit `RosieDb *` pointer (enabling one shared `rosie.sqlite` WAL
 *   handle in production AND isolated `:memory:` databases in deterministic unit tests).
 *
 * Stores hosted inside unified `rosie.sqlite` (Schema v2):
 *   1. Chat Store SQLite Vtable (`rosie_store_sqlite_ops()`) + FTS5 indexed cross-chat search
 *   2. Meeting Vault Store (meetings, segments, notes, bookmarks, QAs, O(1) tasks, FTS5 RAG)
 *   3. 3-Layer Personal Memory & Lightweight Knowledge Graph (`memory_facts/episodes`, `kg_*`)
 *   4. Dictation History Store (newest-first + FTS5 search)
 *   5. Speaker Voiceprint Profiles (exact float32 BLOB embeddings + `agent_prompt` + cohort)
 *   6. Smart Home Device Registry (`iot_devices`, `iot_meta`)
 *   7. Workflow Reliability State & Execution Audit Log (`workflow_states`, `workflow_runs`)
 *   8. Unified Cross-Everything RBAC FTS5 Search + Database Health Stats + Lossless Legacy Migrator
 */
#ifndef ROSIE_CORE_SQLITE_STORES_H
#define ROSIE_CORE_SQLITE_STORES_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_db.h"
#include "core/rosie_history.h"
#include "core/rosie_iot.h"
#include "core/rosie_meeting.h"
#include "core/rosie_memory.h"
#include "core/rosie_speaker.h"
#include "core/rosie_vault_rag.h"
#include "core/rosie_workflow_state.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Chat Store SQLite Vtable & FTS5 Index ---------- */

/* Open/Closed `RosieStoreOps` backed by `kv_blobs(namespace='chat_store')` in `RosieDb`.
 * Pass `ops_ctx = (void *)db` to `rosie_chat_store_init(&cs, root_dir, rosie_store_sqlite_ops(), db)`.
 * Preserves transparent `RSE1` AES-256-GCM encryption and strict per-identity isolation! */
const RosieStoreOps *rosie_store_sqlite_ops(void);

/* Index a chat turn into `chat_sessions`, `chat_messages`, and `chat_messages_fts` for O(1) FTS5.
 * Respects `authz->incognito` (no-op when incognito). */
bool rosie_chatdb_index_msg(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *session_id,
                            const char *title_opt,
                            const char *role,
                            const char *speaker,
                            const char *content,
                            const char *tool_opt,
                            int64_t ts_opt);

/* Fast FTS5 search strictly over `authz->identity_id`'s own indexed chat messages. */
size_t rosie_chatdb_search(RosieDb *db,
                           const RosieAuthzCtx *authz,
                           const char *query,
                           RosieChatSearchHit *hits_out,
                           size_t max_hits);

/* Losslessly import legacy flat-file `chats/` and `memory/` blobs from `root_dir` into `kv_blobs`
 * (idempotent: skips keys already present in SQLite; never deletes legacy files). */
uint32_t rosie_chatdb_import_legacy_dir(RosieDb *db, const char *root_dir);

/* ---------- 2. Meeting Vault SQLite Store ---------- */

/* Atomically insert or replace a full `RosieMeetingRecord` (including segments, notes, bookmarks,
 * QAs, parsed `- [ ]`/`- [x]` action tasks, and `meetings_fts` search document) in one ACID tx. */
bool rosie_meeting_db_upsert(RosieDb *db, const RosieMeetingRecord *r);

/* Load a single meeting record by ID from SQLite into `out` (caller clears via `rosie_meeting_record_clear`). */
bool rosie_meeting_db_load(RosieDb *db, const char *id, RosieMeetingRecord *out);

/* Load all meetings sorted newest-first into `out_records` (element type `RosieMeetingRecord*`). */
void rosie_meeting_db_list(RosieDb *db, RosieVec *out_records);

/* Delete meeting + cascade children + remove from `meetings_fts` + unlink `entity_links`. */
bool rosie_meeting_db_delete(RosieDb *db, const char *id);

/* Atomically toggle action item `action_idx` inside SQLite (and refresh Obsidian `.md` if `vault_dir_opt`). */
bool rosie_meeting_db_toggle_action(RosieDb *db,
                                    const char *vault_dir_opt,
                                    const char *meeting_id,
                                    size_t action_idx,
                                    bool *new_done_out);

/* Atomically rename a speaker across segments/summary/actions/tasks inside SQLite. */
size_t rosie_meeting_db_rename_speaker(RosieDb *db,
                                       const char *vault_dir_opt,
                                       const char *meeting_id,
                                       const char *old_name,
                                       const char *new_name);

/* O(1) indexed SQL query collecting open (or all) action items across all meetings. */
size_t rosie_meeting_db_collect_tasks(RosieDb *db,
                                      bool include_done,
                                      const char *owner_filter,
                                      RosieMeetingTask *out,
                                      size_t max_out);

/* Turkish+English FTS5 cross-meeting RAG formatter (token-budgeted `<= out_cap`). */
size_t rosie_meeting_db_search_rag(RosieDb *db,
                                   const char *query,
                                   char *out,
                                   size_t out_cap);

/* Losslessly import all legacy meeting JSONL files from `vault_dir` not yet in SQLite. */
uint32_t rosie_meeting_db_import_dir(RosieDb *db, const char *vault_dir);

/* ---------- 3. 3-Layer Personal Memory & Lightweight Knowledge Graph ---------- */

typedef struct {
    int64_t fact_id;
    char    owner_id[64];
    char    scope[16];     /* "private" | "shared" */
    char    category[24];
    char    norm_key[64];
    char    value[256];
    char    source_kind[24];
    char    source_id[96];
    bool    pinned;
    int64_t updated_s;
} RosieMemFact;

typedef struct {
    int64_t edge_id;
    char    src_kind[24];
    char    src_name[96];
    char    relation[48];
    char    dst_kind[24];
    char    dst_name[96];
    char    source_kind[24];
    char    source_id[96];
    float   confidence;
    int64_t updated_s;
} RosieKgTriple;

bool   rosie_memdb_upsert_fact(RosieDb *db,
                               const RosieAuthzCtx *authz,
                               RosieScope scope,
                               const char *category_opt,
                               const char *key,
                               const char *value,
                               const char *source_kind_opt,
                               const char *source_id_opt,
                               bool pinned);

/* Forget by explicit `fact_id_opt > 0` OR substring match `query_opt` within authorized scope. */
size_t rosie_memdb_forget_fact(RosieDb *db,
                               const RosieAuthzCtx *authz,
                               int64_t fact_id_opt,
                               const char *query_opt);

size_t rosie_memdb_list_facts(RosieDb *db,
                              const RosieAuthzCtx *authz,
                              RosieMemFact *out,
                              size_t max_out);

size_t rosie_memdb_format_prompt(RosieDb *db,
                                 const RosieAuthzCtx *authz,
                                 const char *query_opt,
                                 char *out,
                                 size_t out_cap);

size_t rosie_memdb_format_facts_json(RosieDb *db,
                                     const RosieAuthzCtx *authz,
                                     char *out,
                                     size_t out_cap);

size_t rosie_memdb_format_kg_json(RosieDb *db,
                                  const RosieAuthzCtx *authz,
                                  char *out,
                                  size_t out_cap);

size_t rosie_memdb_format_episodes_json(RosieDb *db,
                                        const RosieAuthzCtx *authz,
                                        char *out,
                                        size_t out_cap);

bool   rosie_memdb_kg_forget_edge(RosieDb *db,
                                  const RosieAuthzCtx *authz,
                                  int64_t edge_id);

bool   rosie_memdb_add_episode(RosieDb *db,
                               const RosieAuthzCtx *authz,
                               const char *source_kind,
                               const char *source_id,
                               const char *summary);

bool   rosie_memdb_kg_upsert_edge(RosieDb *db,
                                  const RosieAuthzCtx *authz,
                                  const char *src_kind,
                                  const char *src_name,
                                  const char *relation,
                                  const char *dst_kind,
                                  const char *dst_name,
                                  const char *source_kind_opt,
                                  const char *source_id_opt,
                                  float confidence);

size_t rosie_memdb_kg_query(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *entity_query,
                            RosieKgTriple *out,
                            size_t max_out);

uint32_t rosie_memdb_import_legacy_jsonl(RosieDb *db,
                                         const RosieAuthzCtx *owner_authz,
                                         const char *memory_jsonl_path);

/* ---------- 4. Dictation History SQLite Store ---------- */

bool     rosie_histdb_append(RosieDb *db,
                             const char *text,
                             const char *profile,
                             int64_t ts_opt,
                             size_t max_entries);

void     rosie_histdb_load(RosieDb *db, size_t limit, RosieVec *out_vec);

size_t   rosie_histdb_search(RosieDb *db, const char *query, RosieVec *out_vec, size_t limit);

bool     rosie_histdb_clear(RosieDb *db);

uint32_t rosie_histdb_import_jsonl(RosieDb *db, const char *jsonl_path);

/* ---------- 5. Speaker Profiles SQLite Store ---------- */

bool     rosie_spkdb_save(RosieDb *db, const RosieSpeakerVault *vault);
bool     rosie_spkdb_load(RosieDb *db, RosieSpeakerVault *vault);
uint32_t rosie_spkdb_import_json(RosieDb *db, const char *speakers_json_path);

/* ---------- 6. Smart Home & Workflow Reliability State + Run Audit Log ---------- */

bool     rosie_iotdb_save(RosieDb *db, const RosieIotHub *hub);
bool     rosie_iotdb_load(RosieDb *db, RosieIotHub *hub);

bool     rosie_wfdb_save_state(RosieDb *db, const char *slug, const RosieWorkflowState *st);
bool     rosie_wfdb_load_state(RosieDb *db, const char *slug, RosieWorkflowState *st);
bool     rosie_wfdb_record_run(RosieDb *db,
                               const char *slug,
                               const char *status,
                               int64_t started_us,
                               int64_t finished_us,
                               const char *detail);
uint32_t rosie_wfdb_import_dir(RosieDb *db, const char *wf_state_dir);

/* ---------- 7. Unified Cross-Everything Search, Health Stats & Startup Migrator ---------- */

typedef struct {
    char    kind[16];     /* "file" | "meeting" | "chat" | "memory" | "history" */
    char    id[96];       /* file_id / meeting_id / session_id / fact_id / hist_id */
    char    title[192];
    char    snippet[320];
    char    scope[16];    /* "private" | "shared" */
    float   score;
    int64_t ts;
} RosieUnifiedHit;

/* Single RBAC-enforced FTS5 search across Drop-Vault files, Meetings, Chats, Memory & History! */
size_t rosie_unified_search(RosieDb *db,
                            const RosieAuthzCtx *authz,
                            const char *query,
                            RosieUnifiedHit *hits_out,
                            size_t max_hits);

/* Hybrid FTS5 + Semantic Vector RRF search across Drop-Vault files, Meetings, Chats, Memory & History! */
size_t rosie_unified_search_hybrid(RosieDb *db,
                                   const RosieAuthzCtx *authz,
                                   const RosieEmbedder *embedder_opt,
                                   const char *query,
                                   RosieUnifiedHit *hits_out,
                                   size_t max_hits);

size_t rosie_unified_search_json(RosieDb *db,
                                 const RosieAuthzCtx *authz,
                                 const char *query,
                                 char *out,
                                 size_t out_cap);

size_t rosie_unified_search_hybrid_json(RosieDb *db,
                                        const RosieAuthzCtx *authz,
                                        const RosieEmbedder *embedder_opt,
                                        const char *query,
                                        char *out,
                                        size_t out_cap);

typedef struct {
    int      schema_version;
    bool     healthy;
    uint32_t vault_files;
    uint32_t vault_trash;
    uint32_t meetings;
    uint32_t open_tasks;
    uint32_t chat_sessions;
    uint32_t chat_messages;
    uint32_t memory_facts;
    uint32_t kg_edges;
    uint32_t history_entries;
    uint32_t speaker_profiles;
    uint32_t iot_devices;
    uint32_t workflow_runs;
} RosieDbStats;

bool   rosie_db_get_stats(RosieDb *db, RosieDbStats *out);
size_t rosie_db_format_stats_json(RosieDb *db, char *out, size_t out_cap);

/* One-time idempotent lossless migration from legacy flat files into unified `rosie.sqlite`.
 * Records completion markers inside `kv_blobs(namespace='migration')` so subsequent boots are
 * O(1) no-ops and never clobber newer SQLite data. Legacy files remain untouched as backups. */
bool rosie_db_migrate_legacy_all(RosieDb *db,
                                 const RosieAuthzCtx *owner_authz,
                                 const char *data_dir_opt,
                                 const char *meeting_vault_dir_opt,
                                 const char *speakers_json_path_opt,
                                 const char *history_jsonl_path_opt,
                                 const char *memory_jsonl_path_opt,
                                 const char *wf_state_dir_opt);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SQLITE_STORES_H */
