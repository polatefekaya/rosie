/* Pure C17 Data-Lossless Server-Centric Drop-Vault Service (`src/core/rosie_vault_store.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers in public API.
 * Compiles identically on Linux, Windows (MinGW/MSVC), and macOS.
 *
 * Durability & Architecture Guarantees:
 *   1. Single Source of Truth on Server: raw user files live cleanly on disk (`files/<id>/` and
 *      `files/everyone/`), never trapped inside DB BLOBs, with opt-in `RSE2` encryption at rest.
 *   2. Resumable Chunked Upload Saga: idempotent staging in `.rosie_stage/<upload_id>.part` ->
 *      SHA-256 verification -> `fsync` + atomic `rename` + parent-dir `fsync` -> single SQLite
 *      ACID transaction (`vault_files` + `entity_links` + `vault_outbox_jobs`).
 *   3. Transactional Outbox + Leases + Dead-Letter Queue: crash-safe background extraction into
 *      deterministic TOC trees (`vault_sections`) + FTS5 (`vault_chunks_fts`). Corrupted files
 *      move to `DEAD_LETTER` without ever losing the raw file or blocking the queue.
 *   4. Startup Reconciler: closes the FS <-> DB crash window and auto-adopts externally dropped files.
 *   5. Universal Cross-Entity Links: `entity_links` links any file <-> meeting <-> chat cleanly.
 *   6. Soft-Delete Trash & Restore: zero accidental data loss.
 */
#ifndef ROSIE_CORE_VAULT_STORE_H
#define ROSIE_CORE_VAULT_STORE_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_db.h"
#include "core/rosie_doc_extract.h"
#include "core/rosie_pqc.h"
#include "core/rosie_vault_rag.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_VINDEX_FAILED           = -1,
    ROSIE_VINDEX_PENDING          = 0,
    ROSIE_VINDEX_READY_LEXICAL    = 1,
    ROSIE_VINDEX_READY_SEMANTIC   = 2,
    ROSIE_VINDEX_READY_CONTEXTUAL = 3,
    ROSIE_VINDEX_METADATA_ONLY    = 4
} RosieVaultIndexState;

typedef struct {
    char     file_id[40];
    char     scope[16];     /* "private" | "shared" */
    char     owner_id[64];
    char     rel_path[256];
    char     title[192];
    char     mime[96];
    uint64_t size_bytes;
    char     sha256[65];
    int64_t  mtime_us;
    bool     is_encrypted;
    int      index_state;   /* RosieVaultIndexState */
    char     index_error[192];
    int64_t  created_s;
    int64_t  updated_s;
    int64_t  deleted_at;    /* 0 = active, >0 = trashed timestamp */
    int64_t  rev;
    uint32_t section_count;
    uint32_t link_count;
} RosieVaultFileRecord;

typedef struct {
    int64_t section_id;
    int     parent_ord;
    int     ord;
    int     level;
    char    title[192];
    int     page_start;
    int     page_end;
    uint32_t char_count;
} RosieVaultSectionMeta;

typedef struct {
    char    file_id[40];
    char    rel_path[256];
    char    title[192];
    char    breadcrumb[256];
    int64_t section_id;
    uint32_t chunk_idx;
    char    excerpt[384];
    float   score;
    bool    is_shared;
} RosieVaultSearchHit;

typedef struct {
    char    src_kind[24];
    char    src_id[96];
    char    dst_kind[24];
    char    dst_id[96];
    char    relation[32];
    int64_t created_s;
} RosieEntityLink;

typedef struct {
    uint32_t adopted;
    uint32_t updated;
    uint32_t missing;
    uint32_t stale_stages_cleaned;
    uint32_t leases_reclaimed;
} RosieVaultReconcileStats;

typedef bool (*RosieContextSummarizerFn)(void *userdata,
                                         const char *doc_title,
                                         const char *breadcrumb,
                                         const char *chunk_text,
                                         char *prefix_out,
                                         size_t prefix_cap);

typedef struct {
    RosieDb                   db;
    RosieDb                  *db_ptr; /* Points to &db when owned, or caller's shared RosieDb* */
    bool                      owns_db;
    char                      data_dir[512];
    uint8_t                   enc_key[ROSIE_AES256_KEY_BYTES];
    bool                      has_enc_key;
    bool                      encrypt_by_default; /* Default false (opt-in via Settings!) */
    RosieDocExtractorRegistry extractors;
    RosieEmbedder             embedder;
    bool                      has_embedder;
    RosieContextSummarizerFn  ctx_summarizer;
    void                     *ctx_summarizer_ud;
    bool                      opened;
} RosieVaultStore;

/* ---------- 1. Lifecycle & Configuration ---------- */

/* Open/initialize server vault rooted at `data_dir` (stores DB at `<data_dir>/.rosie_index/rosie.sqlite`,
 * or pass `db_path_opt = ":memory:"` for unit tests). */
bool rosie_vault_store_open(RosieVaultStore *vs, const char *data_dir, const char *db_path_opt);

/* Open/initialize server vault sharing an already-opened unified `RosieDb` handle.
 * Caller retains ownership of `shared_db` (not closed by `rosie_vault_store_close`). */
bool rosie_vault_store_open_shared(RosieVaultStore *vs, const char *data_dir, RosieDb *shared_db);

/* Return the active RosieDb* used by this vault store (either owned or shared). */
RosieDb *rosie_vault_store_db(RosieVaultStore *vs);

void rosie_vault_store_close(RosieVaultStore *vs);

void rosie_vault_store_set_enc_key(RosieVaultStore *vs, const uint8_t key_opt[ROSIE_AES256_KEY_BYTES]);
void rosie_vault_store_set_encrypt_default(RosieVaultStore *vs, bool enabled);

/* Attach an optional Open/Closed semantic embedder (enables Stage 2 EMBED_CHUNKS outbox + RRF search). */
void rosie_vault_store_set_embedder(RosieVaultStore *vs, const RosieEmbedder *embedder_opt);

/* Attach an optional contextual chunk prefix summarizer (enables Stage 2 CONTEXTUALIZE outbox). */
void rosie_vault_store_set_context_summarizer(RosieVaultStore *vs,
                                              RosieContextSummarizerFn fn_opt,
                                              void *userdata);

/* Built-in deterministic zero-LLM contextual prefix builder (fast TOC/document-hierarchy prefix). */
bool rosie_vault_default_context_prefix(void *userdata,
                                        const char *doc_title,
                                        const char *breadcrumb,
                                        const char *chunk_text,
                                        char *prefix_out,
                                        size_t prefix_cap);

/* ---------- 2. Resumable Chunked Upload Saga (Zero Lost/Corrupt Files) ---------- */

/* Start or resume an upload session. `encrypt_override`: -1 = follow server default, 0 = plain, 1 = RSE2. */
bool rosie_vault_put_init(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const char *upload_id,
                          const char *scope,
                          const char *rel_path,
                          const char *mime_opt,
                          uint64_t expected_size,
                          const char *expected_sha256_opt,
                          int encrypt_override,
                          const char *link_kind_opt,
                          const char *link_id_opt,
                          uint64_t *bytes_received_out);

/* Append a chunk at `offset`. Idempotent if `offset + len <= bytes_received`.
 * Rejects gaps (`offset > bytes_received`) so clients resume cleanly via `rosie_vault_put_status`. */
bool rosie_vault_put_chunk(RosieVaultStore *vs,
                           const char *upload_id,
                           uint64_t offset,
                           const uint8_t *data,
                           size_t len,
                           uint64_t *bytes_received_out);

bool rosie_vault_put_status(RosieVaultStore *vs,
                            const char *upload_id,
                            uint64_t *bytes_received_out,
                            char state_out[16]);

/* Verify SHA-256 + size -> fsync + atomic rename + dir fsync -> single ACID SQLite commit
 * (vault_files + optional entity_links + vault_outbox_jobs). Writes committed `file_id_out`. */
bool rosie_vault_put_commit(RosieVaultStore *vs,
                            const RosieAuthzCtx *authz,
                            const char *upload_id,
                            char file_id_out[40],
                            char err_out[192]);

bool rosie_vault_put_abort(RosieVaultStore *vs, const char *upload_id);

/* Convenience one-shot upload reusing the exact same Saga (DRY — for desktop drop & CLI). */
bool rosie_vault_ingest_bytes(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *scope,
                              const char *rel_path,
                              const char *mime_opt,
                              const uint8_t *bytes,
                              size_t len,
                              int encrypt_override,
                              const char *link_kind_opt,
                              const char *link_id_opt,
                              char file_id_out[40],
                              char err_out[192]);

/* ---------- 3. On-Demand Reading, TOC Navigation & Streaming Download ---------- */

/* List active or trashed files (`scope_opt`: NULL/"all", "private", "shared"; `include_trashed`). */
size_t rosie_vault_list_files(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *scope_opt,
                              bool include_trashed,
                              RosieVaultFileRecord *out,
                              size_t max_out);

bool rosie_vault_get_file(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const char *file_id,
                          RosieVaultFileRecord *out);

/* Read server-extracted Markdown + TOC outline tree (`*md_out` freed with `free()`,
 * `*sections_out` freed with `free()`). Instant & lightweight for mobile/desktop readers! */
bool rosie_vault_read_text(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           const char *file_id,
                           char **md_out,
                           RosieVaultSectionMeta **sections_out,
                           size_t *n_sections_out);

/* Deterministic PageIndex-style section reader (`*body_out` freed with `free()`). */
bool rosie_vault_read_section(RosieVaultStore *vs,
                              const RosieAuthzCtx *authz,
                              const char *file_id,
                              int64_t section_id,
                              char **body_out);

/* Stream original raw bytes on demand (transparently decrypts RSE2 if encrypted). */
bool rosie_vault_get_chunk(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           const char *file_id,
                           uint64_t offset,
                           uint8_t *buf_out,
                           size_t buf_cap,
                           size_t *n_read_out,
                           uint64_t *total_size_out);

/* ---------- 4. Transactional Outbox Worker, Reconciler & Retry ---------- */

/* Reclaim expired RUNNING leases after a crash (`now_s == 0` uses current wall clock). */
uint32_t rosie_vault_reclaim_expired_leases(RosieVaultStore *vs, int64_t now_s);

/* Claim & execute ONE ready outbox job (extract + TOC + FTS5 commit). Sets `*did_work_out`. */
bool rosie_vault_process_next_job(RosieVaultStore *vs,
                                  const RosieAuthzCtx *authz,
                                  int64_t now_s,
                                  bool *did_work_out);

/* Drain all currently ready outbox jobs (useful for tests & CLI `vault reindex`). Returns count done. */
uint32_t rosie_vault_drain_jobs(RosieVaultStore *vs, const RosieAuthzCtx *authz, uint32_t max_jobs);

/* Re-queue a failed/dead-lettered file for extraction retry. */
bool rosie_vault_retry_index(RosieVaultStore *vs, const char *file_id);

/* Startup Reconciler: adopts files on disk missing from DB, updates externally modified files,
 * flags missing disk files, cleans expired staging `.part` files, and reclaims stale leases. */
bool rosie_vault_reconcile(RosieVaultStore *vs,
                           const RosieAuthzCtx *authz,
                           RosieVaultReconcileStats *stats_out);

/* ---------- 5. Deterministic FTS5 + Optional RRF Hybrid Search ---------- */

size_t rosie_vault_search(RosieVaultStore *vs,
                          const RosieAuthzCtx *authz,
                          const RosieEmbedder *embedder_opt,
                          const char *query,
                          const char *scope_opt,
                          const char *linked_meeting_id_opt,
                          RosieVaultSearchHit *hits_out,
                          size_t max_hits);

/* Format top search hits into a concise prompt-ready Drop-Vault RAG excerpt block. */
size_t rosie_vault_format_rag_context(RosieVaultStore *vs,
                                      const RosieAuthzCtx *authz,
                                      const RosieEmbedder *embedder_opt,
                                      const char *query,
                                      const char *scope_opt,
                                      const char *linked_meeting_id_opt,
                                      char *out,
                                      size_t out_cap);

/* ---------- 6. Cross-Entity Links (File <-> Meeting <-> Chat) ---------- */

bool   rosie_vault_link(RosieVaultStore *vs,
                        const char *src_kind, const char *src_id,
                        const char *dst_kind, const char *dst_id,
                        const char *relation_opt);

bool   rosie_vault_unlink(RosieVaultStore *vs,
                          const char *src_kind, const char *src_id,
                          const char *dst_kind, const char *dst_id);

size_t rosie_vault_list_linked_files(RosieVaultStore *vs,
                                     const RosieAuthzCtx *authz,
                                     const char *entity_kind,
                                     const char *entity_id,
                                     RosieVaultFileRecord *out,
                                     size_t max_out);

size_t rosie_vault_list_file_links(RosieVaultStore *vs,
                                   const char *file_id,
                                   RosieEntityLink *out,
                                   size_t max_out);

/* Format a concise TOC + linked-file context digest for Meeting Ask / Summary prompts. */
size_t rosie_vault_format_meeting_context(RosieVaultStore *vs,
                                          const RosieAuthzCtx *authz,
                                          const char *meeting_id,
                                          char *out,
                                          size_t out_cap);

/* ---------- 7. Soft-Delete Trash & Restore ---------- */

bool     rosie_vault_trash_file(RosieVaultStore *vs, const RosieAuthzCtx *authz, const char *file_id);
bool     rosie_vault_restore_file(RosieVaultStore *vs, const RosieAuthzCtx *authz, const char *file_id);
uint32_t rosie_vault_purge_trashed(RosieVaultStore *vs,
                                   const RosieAuthzCtx *authz,
                                   const char *file_id_opt,
                                   int64_t retention_secs);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VAULT_STORE_H */
