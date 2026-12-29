/* Pure C17 Unified Pluggable Inference Router, Drivers & Vision Pipeline
 * (`src/core/rosie_infer.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 GUI headers.
 * Single unified entry point for EVERY LLM/VLM call across Rosie:
 *   - Chat Brain (token-by-token SSE streaming into HUD / TTS / Android VWP)
 *   - Agent Planner & Stuck Escalation
 *   - Visual UI Grounder (pure-C17 fast JPEG encoder + coordinate normalization)
 *   - Dictation Cleanup & Voice Edit
 *   - Meeting Synthesis & Live Q&A
 *
 * Guarantees:
 *   - Open/Closed wire drivers: `openai_compat` (Cerebras/Groq/xAI/OpenRouter/OpenAI/Ollama/vLLM),
 *     `anthropic`, `gemini`, and `local_llamacpp` callback bridge.
 *   - Universal `<think>...</think>` + `reasoning_content` stream splitter (thinking NEVER spoken).
 *   - Pre-first-token retries (`429` Retry-After / `502..504`), HTTP 400 param auto-downgrade
 *     self-healing, per-provider circuit breaker, and ordered Role fallback chains.
 *   - Non-negotiable Privacy Gate: Incognito / Auto-Hush hard-blocks `cloud` providers and
 *     automatically fails over to local fallback models.
 */
#ifndef ROSIE_CORE_INFER_H
#define ROSIE_CORE_INFER_H

#include "core/rosie_base.h"
#include "core/rosie_http.h"
#include "core/rosie_model_registry.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *role;    /* "user" | "assistant" */
    const char *content;
} RosieInferMessage;

typedef struct {
    const uint8_t *rgb;    /* RGB888 top-down buffer */
    int            width;
    int            height;
} RosieInferImage;

typedef void (*RosieInferTextCb)(const char *delta_utf8, void *userdata);
typedef void (*RosieInferThinkCb)(const char *delta_utf8, void *userdata);

typedef struct {
    const char              *system_prompt;
    const char              *user_prompt;      /* convenience single-turn prompt when messages == NULL */
    const RosieInferMessage *messages;         /* optional multi-turn history (ending in user turn) */
    size_t                   message_count;
    const RosieInferImage   *image;            /* optional screenshot for Vision models */
    float                    default_temp;     /* used when model & role override temp < 0 */
    int                      default_max_tokens;
    bool                     stream;
    bool                     want_json;
    bool                     incognito;        /* HARD privacy gate: blocks cloud providers! */
    bool                     auto_hush;        /* HARD privacy gate: sensitive window blocks cloud! */
    bool                     has_vault_data;   /* blocks cloud unless provider.allow_vault_to_cloud */
    const atomic_bool       *cancel;
    RosieInferTextCb         on_text;
    RosieInferThinkCb        on_thinking;
    void                    *cb_ud;
} RosieInferRequest;

typedef struct {
    bool    ok;
    bool    cancelled;
    bool    blocked_by_privacy;
    bool    used_fallback;
    char    used_provider_id[48];
    char    used_model_id[64];
    char    used_wire_model[160];
    int     sent_img_w;        /* actual width sent after downscale (for pixel coord mapping) */
    int     sent_img_h;        /* actual height sent after downscale */
    RosieCoordSpace coord_space;
    int64_t ttft_ms;
    int64_t total_ms;
    int     attempts;
    RosieStr text;             /* final clean visible answer (thinking stripped!) */
    RosieStr thinking;         /* optional captured reasoning text */
    char    error[256];
} RosieInferResult;

/* Callback bridging `ROSIE_DRV_LOCAL_LLAMACPP` models to Rosie's resident local GGUF engine. */
typedef bool (*RosieLocalInferFn)(const RosieModelSpec    *model,
                                  const RosieInferRequest *req,
                                  RosieInferResult        *res,
                                  void                    *userdata);

typedef struct {
    char    provider_id[48];
    int     consec_failures;
    int64_t open_until_us;
} RosieCircuitSlot;

typedef struct {
    RosieModelRegistry  reg;
    RosieHttpTransport *http;          /* owned */
    RosieLocalInferFn   local_fn;
    void               *local_ud;
    RosieCircuitSlot    breakers[ROSIE_MAX_PROVIDERS];
    size_t              breaker_count;
    RosieMutex          mu;
    bool                owns_http;
} RosieInferRouter;

void rosie_infer_result_init(RosieInferResult *r);
void rosie_infer_result_clear(RosieInferResult *r);

/* Initialize router; `http_opt == NULL` creates the native keep-alive transport. */
void rosie_infer_router_init(RosieInferRouter   *rt,
                             RosieHttpTransport *http_opt,
                             RosieLocalInferFn   local_fn,
                             void               *local_ud);
void rosie_infer_router_clear(RosieInferRouter *rt);

/* Execute inference for a Role (with Privacy Gate, Retries, Self-Healing & Fallback Chain). */
bool rosie_infer_run_role(RosieInferRouter        *rt,
                          RosieModelRole           role,
                          const RosieInferRequest *req,
                          RosieInferResult        *res);

/* Execute inference directly against a specific registered `model_id` (no role fallback). */
bool rosie_infer_run_model(RosieInferRouter        *rt,
                           const char              *model_id,
                           const RosieInferRequest *req,
                           RosieInferResult        *res);

/* True if the given role's primary (or any enabled candidate) points to a non-local remote provider. */
bool rosie_infer_role_uses_remote(RosieInferRouter *rt, RosieModelRole role);

/* Layer 1: Live `GET /models` discovery from an external provider. */
size_t rosie_infer_list_provider_models(RosieInferRouter *rt,
                                        const char       *provider_id,
                                        RosieModelSpec   *out,
                                        size_t            out_cap,
                                        char             *err_out,
                                        size_t            err_cap);

/* Layer 2: Fast ~1-token active model probe (verifies auth, TTFT, streaming, JSON, optional Vision). */
typedef struct {
    bool    ok;
    int     ttft_ms;
    bool    streaming_ok;
    bool    json_ok;
    bool    vision_ok;
    bool    thinking_ok;
    char    note[160];
} RosieProbeResult;

bool rosie_infer_probe_model(RosieInferRouter *rt,
                             const char       *model_id,
                             bool              test_vision,
                             RosieProbeResult *out);

/* Pure-C17 Baseline JPEG encoder (RGB888 -> JPEG bytes, quality 30..98) & Base64 helper. */
bool rosie_jpeg_encode_rgb(const uint8_t *rgb,
                           int            width,
                           int            height,
                           int            quality,
                           uint8_t      **out_bytes,
                           size_t        *out_len);

bool rosie_base64_encode_str(const uint8_t *data, size_t len, RosieStr *out);

/* Convert any VLM coordinate space (`NORM_1000`, `NORM_1`, `PIXELS`) cleanly into Rosie's 0..1000 grid. */
void rosie_infer_to_norm1000(RosieCoordSpace cs,
                             double          raw_x,
                             double          raw_y,
                             int             img_w,
                             int             img_h,
                             int            *out_x1000,
                             int            *out_y1000);

/* Exposed for direct unit/chaos testing of the universal `<think>` stream splitter. */
typedef struct {
    bool              in_think;
    char              hold[16];
    size_t            hold_len;
    RosieStr         *text_out;
    RosieStr         *think_out;
    RosieInferTextCb  on_text;
    RosieInferThinkCb on_think;
    void             *cb_ud;
    bool              emitted_visible;
} RosieThinkStream;

void rosie_think_stream_init(RosieThinkStream *ts,
                             RosieStr         *text_out,
                             RosieStr         *think_out,
                             RosieInferTextCb  on_text,
                             RosieInferThinkCb on_think,
                             void             *cb_ud);
void rosie_think_stream_feed(RosieThinkStream *ts, const char *chunk, size_t len);
void rosie_think_stream_flush(RosieThinkStream *ts);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_INFER_H */
