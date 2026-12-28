/* Pure C17 Per-Identity Personal File Vault Hybrid RAG (`src/core/rosie_vault_rag.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO OS-specific headers in public API.
 * Compiles identically across Linux, Windows (MinGW), and macOS.
 *
 * Architecture:
 *   - Pluggable `RosieEmbedder` Open/Closed vtable: works out-of-the-box with pure-C17 BM25
 *     lexical scoring (UTF-8 + Turkish diacritic folding) when `embedder_opt == NULL`, and
 *     blends `0.55 * BM25_norm + 0.45 * cosine(emb)` when an embedder (e.g. 0-VRAM ONNX) is set.
 *   - Scans `files/<identity>/` (private) and `files/everyone/` (shared) under `authz->data_dir`.
 *   - HARD SECURITY INVARIANT: invokes `rosie_authz_check_path(authz, full_path, ROSIE_OP_READ, ...)`
 *     on EVERY SINGLE FILE before reading, decrypting, indexing, or returning it — automatically
 *     enforcing `.access.toml` (`deny_agent`, `locked`, `visibility = "private"`), symlink jails,
 *     capability masks, and global sensitive-path deny-lists.
 *   - Supports plain text/code files and AES-256-GCM `.enc` vault envelopes when `enc_key_opt` is set.
 *   - Splits documents into ~350-word overlapping chunks (50-word overlap) with 1-based citations
 *     (`[filename.md §1]`, `[filename.md §2]`, ...).
 */
#ifndef ROSIE_CORE_VAULT_RAG_H
#define ROSIE_CORE_VAULT_RAG_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_pqc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Pluggable Embedder Vtable (Open/Closed Principle) ---------- */

typedef struct {
    const char *name;
    uint32_t    dim;
    void       *ctx;
    /* Compute a dense `dim`-dimensional embedding for UTF-8 `text` into `vec_out`.
     * Returns true on success; returning false falls back to lexical BM25 cleanly. */
    bool (*embed)(void *ctx, const char *text, float *vec_out, uint32_t dim);
} RosieEmbedder;

/* ---------- 2. Vault Search Hit & Retrieval API ---------- */

typedef struct {
    char     rel_path[256];
    char     citation[128];
    uint32_t chunk_idx; /* 1-based section index (§1, §2, ...) */
    char     excerpt[384];
    float    score;
    bool     is_shared;
} RosieRagHit;

/* Search `authz->data_dir/files/<identity>/` and `authz->data_dir/files/everyone/` for `query`.
 * Every file is authorized via `rosie_authz_check_path(..., ROSIE_OP_READ, ...)` before reading.
 * When `embedder_opt` is NULL, ranks with pure-C17 BM25 (Turkish+English UTF-8 folding);
 * when provided, blends `0.55 * BM25_norm + 0.45 * cosine(emb)`.
 * When `enc_key_opt` (32 bytes) is provided, `.enc` RSE1 vault files are decrypted in memory.
 * Returns number of hits written to `hits_out` (<= `max_hits`), sorted by descending score. */
size_t rosie_vault_rag_search(const RosieAuthzCtx *authz,
                              const RosieEmbedder *embedder_opt,
                              const uint8_t *enc_key_opt,
                              const char *query,
                              RosieRagHit *hits_out,
                              size_t max_hits);

typedef struct {
    char     rel_path[256];
    char     preview[160]; /* First heading / opening line (sanitized single line) */
    uint64_t size_bytes;
    bool     is_shared;
    bool     is_encrypted;
} RosieVaultFileInfo;

/* List all readable files in `authz`'s private (`files/owner/` + `files/<identity>/`) and shared
 * (`files/everyone/`) vaults. Enforces `rosie_authz_check_path(..., ROSIE_OP_READ, ...)` on EVERY
 * file before inspecting or returning metadata. Returns count written (<= `max_files`). */
size_t rosie_vault_rag_list_files(const RosieAuthzCtx *authz,
                                  const uint8_t *enc_key_opt,
                                  RosieVaultFileInfo *out,
                                  size_t max_files);

/* Format a compact `VAULT_FILES:` inventory block for Chat/Agent self-awareness into `out`.
 * Always NUL-terminates `out` when `out && out_cap > 0`. Returns bytes written (excluding NUL). */
size_t rosie_vault_rag_format_inventory(const RosieVaultFileInfo *files,
                                        size_t n_files,
                                        char *out,
                                        size_t out_cap);

/* Format a Chat/Agent prompt citation block (`[filename.md §2] ...`) into `out` (`<= out_cap`).
 * Always NUL-terminates `out` when `out && out_cap > 0`. Returns bytes written (excluding NUL). */
size_t rosie_vault_rag_format_prompt(const RosieRagHit *hits,
                                     size_t n_hits,
                                     char *out,
                                     size_t out_cap);

/* ---------- 3. RSE2 Vault Envelope (HKDF-SHA256 Per-File Subkey + Mandatory AAD) ---------- */

#define ROSIE_RSE2_SALT_BYTES     16u
#define ROSIE_RSE2_HDR_BYTES      36u /* "RSE2"(4) + flags(4) + salt(16) + nonce(12) */
#define ROSIE_RSE2_OVERHEAD_BYTES (ROSIE_RSE2_HDR_BYTES + ROSIE_GCM_TAG_BYTES) /* 52 B */

/* Seal `pt` into an `RSE2` envelope using HKDF-SHA256(master_key, random 16B salt) -> per-file
 * AES-256-GCM key, with mandatory non-empty `aad` (e.g. vault rel_path) bound to the header.
 * Rejects NULL or 0-length `aad`. Caller frees `*out_buf` with `free()`. */
bool rosie_vault_rag_seal_rse2(const uint8_t master_key[ROSIE_AES256_KEY_BYTES],
                               const uint8_t *aad, size_t aad_len,
                               const uint8_t *pt, size_t pt_len,
                               uint8_t **out_buf, size_t *out_len);

/* Open an `RSE2` envelope using HKDF-SHA256(master_key, salt) with mandatory non-empty `aad`.
 * Rejects NULL or 0-length `aad`. Caller wipes and frees `*out_pt` with `free()`. */
bool rosie_vault_rag_open_rse2(const uint8_t master_key[ROSIE_AES256_KEY_BYTES],
                               const uint8_t *aad, size_t aad_len,
                               const uint8_t *env, size_t env_len,
                               uint8_t **out_pt, size_t *out_pt_len);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VAULT_RAG_H */
