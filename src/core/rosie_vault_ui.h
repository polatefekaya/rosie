/* Pure C17 Shared Drop-Vault Desktop ViewModel & VWP Blob RPC Dispatcher (`src/core/rosie_vault_ui.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 headers — shared identically by Linux GTK4 (`src/settings.c`),
 * Windows Win32 (`src/win32/win_settings.c`), and Companion VWP server handlers (`agent_linux.c`,
 * `win_agent.c`, and pure-C17 tests).
 */
#ifndef ROSIE_CORE_VAULT_UI_H
#define ROSIE_CORE_VAULT_UI_H

#include "core/rosie_sqlite_stores.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_VUI_TAB_ALL     = 0,
    ROSIE_VUI_TAB_PRIVATE = 1,
    ROSIE_VUI_TAB_SHARED  = 2,
    ROSIE_VUI_TAB_TRASH   = 3,
    ROSIE_VUI_TAB_COUNT   = 4
} RosieVaultUiTab;

typedef struct {
    RosieVaultUiTab      active_tab;
    char                 search_query[128];
    RosieVaultFileRecord files[128];
    size_t               file_count;
    int                  selected_idx;
    char                 status_line[160];
} RosieVaultUiModel;

void rosie_dv_ui_init(RosieVaultUiModel *m);

/* Refresh `m->files` and `m->status_line` from `vs` for the active tab & search query. */
void rosie_dv_ui_refresh(RosieVaultUiModel *m,
                         RosieVaultStore *vs,
                         const RosieAuthzCtx *authz);

/* Hybrid Two-Channel RRF refresh (FTS5 + optional semantic embedder). */
void rosie_dv_ui_refresh_hybrid(RosieVaultUiModel *m,
                                RosieVaultStore *vs,
                                const RosieAuthzCtx *authz,
                                const RosieEmbedder *embedder_opt);

/* Compact human-readable SQLite v3 status badge (`"v3 · 5 files · 7 facts · 4 links"`). */
void rosie_dv_ui_format_db_status(const RosieDbStats *st, char *out, size_t cap);

/* Portable Personal Knowledge Snapshot shared across Linux, Windows, and CLI. */
typedef struct {
    RosieDbStats  stats;
    RosieMemFact  facts[32];
    size_t        fact_count;
    RosieKgTriple edges[32];
    size_t        edge_count;
} RosieKnowledgeSnap;

bool rosie_dv_ui_load_knowledge(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                RosieKnowledgeSnap *out);

/* Data-lossless local file ingest (reads `src_path`, runs transactional Saga + Stage 1/2 drain). */
bool rosie_vault_ingest_local_file(RosieVaultStore *vs,
                                   const RosieAuthzCtx *authz,
                                   const char *src_path,
                                   const char *scope,
                                   const char *link_kind_opt,
                                   const char *link_id_opt,
                                   char file_id_out[40],
                                   char err_out[192]);

/* Universal 1-call Drop-Vault reconcile + Stage 1/2 contextual/semantic indexing.
 * Uses `shared_db_opt` if non-NULL, else opens `<data_dir>/.rosie_index/rosie.sqlite` temporarily. */
bool rosie_vault_sync_and_index(RosieDb *shared_db_opt,
                                const char *data_dir,
                                bool encrypt_default,
                                const RosieAuthzCtx *authz,
                                RosieVaultReconcileStats *rec_out,
                                uint32_t *jobs_done_out);

/* Human-readable status badge (`"Indexed"`, `"Pending"`, `"Stored"`, `"Needs retry"`) */
const char *rosie_dv_ui_index_label(int index_state);

/* Compact human byte size formatter (`"1.4 MB"`, `"840 B"`, `"32 KB"`). */
void rosie_dv_ui_format_size(uint64_t bytes, char out[32]);

/* Pure-C17 universal VWP binary blob RPC handler (handles PUT_INIT, PUT_CHUNK, PUT_STATUS,
 * PUT_COMMIT, PUT_ABORT, GET_CHUNK). Used identically by Linux, Windows, and E2E tests! */
bool rosie_vault_handle_vwp_blob(RosieVaultStore *vs,
                                 const RosieAuthzCtx *authz,
                                 const VwpVaultBlobReqMsg *req,
                                 VwpVaultBlobRespMsg *resp_out);

/* Serialize active/trashed vault file list as compact JSON array for Companion `@sync:all` / `@op:vault_list`. */
size_t rosie_vault_format_files_json(RosieVaultStore *vs,
                                     const RosieAuthzCtx *authz,
                                     const char *scope_opt,
                                     bool include_trashed,
                                     char *out,
                                     size_t out_cap);

/* Serialize extracted Markdown + TOC sections + linked meetings for a single file as JSON (`@op:vault_read_text`). */
bool rosie_vault_format_reader_json(RosieVaultStore *vs,
                                    const RosieAuthzCtx *authz,
                                    const char *file_id,
                                    char *out,
                                    size_t out_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VAULT_UI_H */
