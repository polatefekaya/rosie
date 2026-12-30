/* Pure C17 Portable Vector Math & Pluggable Semantic Embedders (`src/core/rosie_embedder.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 GUI headers — compiles identically on Linux, Windows, macOS.
 * Implements the Open/Closed `RosieEmbedder` vtable (`src/core/rosie_vault_rag.h`):
 *   1. Pure-C17 Spectral N-Gram + Word-Hash Embedder (`dim = 64`, 0 external deps, 0 ms latency,
 *      Turkish+English folded signed feature hashing for instant morphological/typo-tolerant recall).
 *   2. OpenAI-Compatible HTTP `/v1/embeddings` Embedder (`llama.cpp`, Ollama, OpenAI, or mock
 *      `RosieHttpTransport` in unit tests) with fast fail-closed cooldown when offline.
 */
#ifndef ROSIE_CORE_EMBEDDER_H
#define ROSIE_CORE_EMBEDDER_H

#include "core/rosie_base.h"
#include "core/rosie_http.h"
#include "core/rosie_vault_rag.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_EMBED_SPECTRAL_DIM 64u
#define ROSIE_EMBED_MAX_DIM      2048u

/* ---------- 1. Portable Vector Math ---------- */

/* Normalize `v[0..dim)` in-place to unit L2 norm; returns original L2 norm (0 if zero vector). */
float rosie_vec_l2_normalize_f32(float *v, uint32_t dim);

/* Exact cosine similarity (dot product for unit-normalized vectors; safe on unnormalized too). */
float rosie_vec_cosine_f32(const float *a, const float *b, uint32_t dim);

/* ---------- 2. Built-in Pure-C17 Spectral Embedder (Zero Deps, Always Available) ---------- */

/* Populate `out` with the stateless 64-dim Turkish+English signed n-gram + word spectral embedder. */
void rosie_embedder_spectral_init(RosieEmbedder *out);

/* ---------- 3. Pluggable OpenAI-Compatible HTTP `/v1/embeddings` Embedder ---------- */

typedef struct {
    char                endpoint_url[256]; /* e.g. "http://127.0.0.1:11434/v1/embeddings" */
    char                model[128];        /* e.g. "nomic-embed-text" | "bge-m3" */
    char                api_key[192];      /* optional Bearer token */
    uint32_t            dim;               /* expected/detected embedding dimension */
    RosieHttpTransport *transport;         /* borrowed or owned transport */
    bool                owns_transport;
    int64_t             cooldown_until_s;  /* fail-fast backoff after transport failure */
    bool                fallback_spectral; /* if true, falls back to spectral when offline & dim==64 */
} RosieHttpEmbedder;

/* Initialize HTTP embedder. When `transport_opt == NULL`, creates a native platform transport. */
bool rosie_http_embedder_init(RosieHttpEmbedder *he,
                              const char *endpoint_url,
                              const char *model,
                              const char *api_key_opt,
                              uint32_t dim,
                              RosieHttpTransport *transport_opt);

void rosie_http_embedder_clear(RosieHttpEmbedder *he);

/* Expose `he` through the standard Open/Closed `RosieEmbedder` vtable. */
void rosie_http_embedder_as_vtable(RosieHttpEmbedder *he, RosieEmbedder *out);

/* Pure JSON parser for OpenAI `/v1/embeddings` response (`{"data":[{"embedding":[...]}]}`). */
bool rosie_embed_parse_openai_json(const char *json,
                                   float *vec_out,
                                   uint32_t max_dim,
                                   uint32_t *dim_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_EMBEDDER_H */
