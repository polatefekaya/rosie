/* Pure C17 Automatic Personal Memory Episode & Lightweight Knowledge Graph Extractor
 * (`src/core/rosie_kg_extract.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 headers — 100% portable C17 across Linux, Windows, macOS.
 *
 * Design:
 *   1. Deterministic high-precision pattern extractor (0 LLM cost, zero hallucination) supporting
 *      both English and Turkish explicit statements + structured Meeting action/participant triples.
 *   2. Optional pluggable LLM JSON extractor (`RosieKgLlmFn`) with strict resilient parser
 *      (tolerates `<think>` blocks, markdown code fences, and malformed fields without polluting DB).
 *   3. Strict RBAC & Incognito safety: never writes anything when `authz->incognito` is true or
 *      when `ROSIE_CAP_MEMORY_PRIVATE` is absent.
 */
#ifndef ROSIE_CORE_KG_EXTRACT_H
#define ROSIE_CORE_KG_EXTRACT_H

#include "core/rosie_authz.h"
#include "core/rosie_db.h"
#include "core/rosie_meeting.h"
#include "core/rosie_sqlite_stores.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Optional LLM callback for structured JSON extraction. Returns true on success. */
typedef bool (*RosieKgLlmFn)(void *ctx,
                             const char *system_prompt,
                             const char *user_prompt,
                             char *out_json,
                             size_t out_cap);

typedef struct {
    uint32_t facts_saved;
    uint32_t edges_saved;
    uint32_t episodes_saved;
} RosieKgExtractStats;

/* Extract deterministic high-precision facts & KG triples from a single user utterance or note. */
bool rosie_kg_extract_deterministic(RosieDb *db,
                                    const RosieAuthzCtx *authz,
                                    const char *source_kind,
                                    const char *source_id,
                                    const char *text,
                                    RosieKgExtractStats *stats_out);

/* Extract episodes, action-owner triples, and participant edges from a finished meeting record
 * (plus optional LLM-assisted structured extraction when `llm_opt != NULL`). */
bool rosie_kg_extract_from_meeting(RosieDb *db,
                                   const RosieAuthzCtx *authz,
                                   const RosieMeetingRecord *rec,
                                   RosieKgLlmFn llm_opt,
                                   void *llm_ctx,
                                   RosieKgExtractStats *stats_out);

/* Extract facts/KG triples from a chat turn (deterministic + optional LLM JSON pass). */
bool rosie_kg_extract_from_chat(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                const char *session_id,
                                const char *user_text,
                                const char *assistant_text_opt,
                                RosieKgLlmFn llm_opt,
                                void *llm_ctx,
                                RosieKgExtractStats *stats_out);

/* Parse & persist an LLM JSON extraction payload:
 *   {"episode":"...","facts":[{"key":"...","value":"...","category":"..."}],
 *    "edges":[{"src_kind":"person","src":"...","rel":"...","dst_kind":"project","dst":"..."}]}
 * Tolerates `<think>...</think>` and ```json ... ``` wrappers cleanly. */
bool rosie_kg_apply_llm_json(RosieDb *db,
                             const RosieAuthzCtx *authz,
                             const char *source_kind,
                             const char *source_id,
                             const char *raw_llm_output,
                             RosieKgExtractStats *stats_out);

/* Build the strict JSON extraction system prompt for optional LLM passes. */
const char *rosie_kg_extract_system_prompt(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_KG_EXTRACT_H */
