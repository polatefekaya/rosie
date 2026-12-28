/* Pure C17 Persistent Scoped Chat Store & Cross-Chat Memory (`src/core/rosie_chat_store.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers in public API.
 * Compiles identically across Linux, Windows (MinGW), and macOS.
 *
 * Architecture:
 *   - Open/Closed `RosieStoreOps` vtable (`read_blob`, `write_blob`, `delete_blob`, `exists`,
 *     optional `destroy`). Default implementation uses atomic files on disk (`rosie_fs_write_atomic`),
 *     allowing future SQLite or encrypted remote backends to drop in with zero caller changes.
 *   - Optional transparent AES-256-GCM at-rest encryption via `rosie_pqc_seal_envelope` /
 *     `rosie_pqc_open_envelope` with `rel_key` bound as AAD (prevents cross-identity blob swapping).
 *   - Scoped per-identity memory (`memory/<identity>.jsonl` + `memory/everyone.jsonl`), strictly
 *     gated by `ROSIE_CAP_MEMORY_PRIVATE` / `ROSIE_CAP_MEMORY_EVERYONE` and suppressed in incognito.
 *   - Persistent per-identity chat sessions (`chats/<identity>/<session_id>.jsonl` +
 *     `chats/<identity>/index.jsonl`) with instant "Forget that" turn pop, rolling summaries,
 *     Turkish+English UTF-8 BM25 cross-chat search, and portable Markdown / JSONL export.
 */
#ifndef ROSIE_CORE_CHAT_STORE_H
#define ROSIE_CORE_CHAT_STORE_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_pqc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Open/Closed Backing Store Vtable ---------- */

typedef struct {
    const char *name;
    /* Read raw blob for relative key `rel_key` (e.g. "memory/alice.jsonl").
     * Allocates `*out_data` (caller frees with `free()`) and sets `*out_len`.
     * Returns false if missing or unreadable. */
    bool (*read_blob)(void *ctx, const char *rel_key, uint8_t **out_data, size_t *out_len);
    /* Write `len` bytes atomically to `rel_key` (creates parent directories as needed). */
    bool (*write_blob)(void *ctx, const char *rel_key, const uint8_t *data, size_t len);
    /* Delete blob at `rel_key`. Returns true if removed or already absent. */
    bool (*delete_blob)(void *ctx, const char *rel_key);
    /* Return true if `rel_key` exists in the backing store. */
    bool (*exists)(void *ctx, const char *rel_key);
    /* Optional cleanup invoked by `rosie_chat_store_clear()` when `owns_ctx` is true. */
    void (*destroy)(void *ctx);
} RosieStoreOps;

typedef struct {
    RosieStoreOps ops;
    void         *ops_ctx;
    bool          owns_ctx;
    char          root_dir[512];
    uint8_t       enc_key[ROSIE_AES256_KEY_BYTES];
    bool          has_enc_key;
    RosieMutex    mu;
    bool          mu_inited;
} RosieChatStore;

/* Return the default atomic-file backing store vtable (`name = "fs"`). */
const RosieStoreOps *rosie_store_fs_ops(void);

/* Initialize `st`. When `ops_opt == NULL`, attaches the default atomic-file store rooted at
 * `root_dir`. When `ops_opt != NULL`, uses the caller-supplied vtable and `ops_ctx_opt`. */
bool rosie_chat_store_init(RosieChatStore *st,
                           const char *root_dir,
                           const RosieStoreOps *ops_opt,
                           void *ops_ctx_opt);

/* Enable transparent AES-256-GCM (`RSE1`) at-rest encryption when `enc_key_opt != NULL`,
 * or securely wipe and disable encryption when `enc_key_opt == NULL`. */
void rosie_chat_store_set_enc_key(RosieChatStore *st,
                                  const uint8_t enc_key_opt[ROSIE_AES256_KEY_BYTES]);

/* Load or create a persistent 32-byte master encryption key for RosieChatStore & Vault RAG.
 * Uses OS keyring (`secret-tool` on Linux desktop, DPAPI on Win32) when available, falling
 * back cleanly to a `0600` HKDF-stretched keyfile `<data_dir>/.rosie_master.key`
 * (`O_CREAT|O_NOFOLLOW|O_CLOEXEC`). Zeroes all temporary secrets with `rosie_secure_zero()`.
 * Returns 0 on success, -1 on failure. */
int rosie_chat_store_load_or_create_key(const char *data_dir, uint8_t key_out[32]);

/* Release store resources and securely wipe any encryption key material. Safe on zeroed structs. */
void rosie_chat_store_clear(RosieChatStore *st);

/* ---------- 2. Scoped Per-Identity Memory ---------- */

/* Upsert a durable fact into `memory/<identity>.jsonl` (PRIVATE) or `memory/everyone.jsonl`
 * (EVERYONE). Enforces `ROSIE_CAP_MEMORY_PRIVATE` / `ROSIE_CAP_MEMORY_EVERYONE`.
 * Skipped (returns true without writing) when `authz->incognito` is true. */
bool rosie_chat_store_mem_remember(RosieChatStore *st,
                                   const RosieAuthzCtx *authz,
                                   RosieScope scope,
                                   const char *key,
                                   const char *value);

/* Forget all facts matching `query` (UTF-8 Turkish+English case/diacritic-folded substring match
 * on key or value) in `scope`. Enforces matching memory capability; writes nothing in incognito.
 * Returns number of removed entries. */
size_t rosie_chat_store_mem_forget(RosieChatStore *st,
                                   const RosieAuthzCtx *authz,
                                   RosieScope scope,
                                   const char *query);

/* Format a prompt block containing ONLY `authz->identity_id`'s private memory (if permitted by
 * `ROSIE_CAP_MEMORY_PRIVATE`) and `everyone` memory (if permitted by `ROSIE_CAP_MEMORY_EVERYONE`).
 * Never reads or leaks another identity's private memory. Always NUL-terminates `out` when
 * `out && out_cap > 0`. Returns bytes written (excluding NUL). */
size_t rosie_chat_store_mem_format_prompt(RosieChatStore *st,
                                          const RosieAuthzCtx *authz,
                                          char *out,
                                          size_t out_cap);

/* ---------- 3. Persistent Scoped Chat Sessions & Cross-Chat Search ---------- */

typedef struct {
    char    session_id[64];
    char    title[96];
    char    speaker[64];
    char    snippet[256];
    int64_t ts;
    float   score;
} RosieChatSearchHit;

/* Create a new persistent chat session for `authz->identity_id` and write its ID to
 * `session_id_out`. Enforces `ROSIE_CAP_CHAT`. In incognito mode, generates an ephemeral ID and
 * returns true without writing to the backing store. */
bool rosie_chat_store_create_session(RosieChatStore *st,
                                     const RosieAuthzCtx *authz,
                                     const char *title,
                                     char session_id_out[64]);

/* Append one message turn to `chats/<identity>/<session_id>.jsonl` and update `index.jsonl`.
 * Enforces `ROSIE_CAP_CHAT`. Writes nothing (returns true) when `authz->incognito` is true. */
bool rosie_chat_store_append_msg(RosieChatStore *st,
                                 const RosieAuthzCtx *authz,
                                 const char *session_id,
                                 const char *role,
                                 const char *speaker,
                                 const char *content,
                                 const char *tool_opt);

/* Instant "Forget that": cleanly pops the last turn (trailing assistant/tool replies plus their
 * triggering user turn, or the last single user message) from `session_id`. Enforces
 * `ROSIE_CAP_CHAT`; writes nothing in incognito. Returns false if no message was popped. */
bool rosie_chat_store_forget_last(RosieChatStore *st,
                                  const RosieAuthzCtx *authz,
                                  const char *session_id);

/* Store or update the rolling summary for long chats in both session metadata and `index.jsonl`.
 * Enforces `ROSIE_CAP_CHAT`; writes nothing (returns true) in incognito. */
bool rosie_chat_store_set_summary(RosieChatStore *st,
                                  const RosieAuthzCtx *authz,
                                  const char *session_id,
                                  const char *summary);

/* BM25 Turkish+English UTF-8 case/diacritic-folded search strictly over `authz->identity_id`'s
 * own sessions (zero cross-identity access). Returns number of hits written (<= `max_hits`). */
size_t rosie_chat_store_search(RosieChatStore *st,
                               const RosieAuthzCtx *authz,
                               const char *query,
                               RosieChatSearchHit *hits_out,
                               size_t max_hits);

/* Export `session_id` (strictly scoped to `authz->identity_id`) as portable Markdown with YAML
 * frontmatter (`markdown_format == true`) or raw JSONL (`markdown_format == false`).
 * Caller owns `*out_text` and must free it with `free()`. */
bool rosie_chat_store_export(RosieChatStore *st,
                             const RosieAuthzCtx *authz,
                             const char *session_id,
                             bool markdown_format,
                             char **out_text);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CHAT_STORE_H */
