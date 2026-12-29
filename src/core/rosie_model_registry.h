/* Pure C17 Universal Pluggable Provider, Model & Role-Binding Registry
 * (`src/core/rosie_model_registry.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 GUI headers — 100% portable C17 shared
 * identically across Linux, Windows, macOS, and synced to Android Companion.
 *
 * Clean 3-Entity Separation:
 *   1. Providers (`RosieProvider`): endpoint, protocol driver, auth (`token` or `env:VAR`),
 *      custom headers, privacy zone (`local | lan | cloud`), timeouts & retry policy.
 *   2. Models (`RosieModelSpec`): display name, bound `provider_id` (freely re-bindable),
 *      wire `model_id` / local GGUF, auto-discovered capabilities (Text is ALWAYS implicit —
 *      never shown as a UI button!), thinking controls, vision controls, local GGUF knobs,
 *      learned unsupported-param constraints, and raw `extra_params_json`.
 *   3. Role Bindings (`RosieRoleBinding`): plugs any compatible Model + ordered Fallback
 *      chain + optional per-role overrides into Chat, Agent, Vision, Escalation, Dictation,
 *      and Meetings.
 *
 * 4-Layer Automatic Capability & Control Discovery:
 *   - Layer 1: Zero-VRAM `.gguf` binary header KV introspection + provider `/models` JSON parser
 *   - Layer 2: Active model probe metadata + runtime HTTP 400 parameter self-healing
 *   - Layer 3: Compact externalizable model-family ruleset (`qwen3*`, `o3/gpt-5*`, `claude-*`, ...)
 *   - Layer 4: Declarative `rosie_model_build_controls()` driving GTK4, Win32 & Android UIs
 */
#ifndef ROSIE_CORE_MODEL_REGISTRY_H
#define ROSIE_CORE_MODEL_REGISTRY_H

#include "core/rosie_base.h"
#include "core/rosie_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_MAX_PROVIDERS        16u
#define ROSIE_MAX_MODELS           64u
#define ROSIE_MAX_FALLBACKS        4u
#define ROSIE_MAX_EXTRA_HEADERS    4u
#define ROSIE_MAX_MODEL_CONTROLS   24u

/* ---------- 1. Protocol Drivers & Privacy Zones ---------- */

typedef enum {
    ROSIE_DRV_LOCAL_LLAMACPP = 0, /* Built-in local GGUF / llama.cpp engine */
    ROSIE_DRV_OPENAI_COMPAT,      /* Cerebras, Groq, xAI, OpenRouter, OpenAI, Ollama, vLLM, etc. */
    ROSIE_DRV_ANTHROPIC,          /* Native Anthropic Messages API */
    ROSIE_DRV_GEMINI,             /* Native Google Gemini generateContent REST API */
} RosieProviderDriver;

typedef enum {
    ROSIE_PRIV_LOCAL = 0, /* On-device process / 127.0.0.1 — allowed in Incognito & Auto-Hush */
    ROSIE_PRIV_LAN,       /* Private local network server (e.g. home GPU rig) */
    ROSIE_PRIV_CLOUD,     /* External internet API — strictly blocked by Incognito & Auto-Hush! */
} RosiePrivacyZone;

typedef struct {
    char key[48];
    char value[160];
} RosieKvHeader;

typedef struct {
    char                id[48];
    char                name[64];
    RosieProviderDriver driver;
    char                base_url[256];
    char                api_key[256]; /* raw token OR "env:VAR_NAME" */
    RosieKvHeader       extra_headers[ROSIE_MAX_EXTRA_HEADERS];
    size_t              extra_header_count;
    RosiePrivacyZone    privacy_zone;
    bool                allow_vault_to_cloud; /* opt-in before sending personal Drop-Vault context */
    int                 connect_timeout_ms;   /* default 5000 */
    int                 read_timeout_ms;      /* default 45000 */
    int                 max_retries;          /* default 2 */
    bool                enabled;
    bool                builtin;              /* true for built-in "local" provider */
} RosieProvider;

/* ---------- 2. Optional Model Capabilities & Atomic Parameters ---------- */
/* NOTE: Text capability is ALWAYS automatic/implicit — NEVER exposed as a capability toggle! */

typedef enum {
    ROSIE_MCAP_NONE       = 0u,
    ROSIE_MCAP_VISION     = (1u << 0),
    ROSIE_MCAP_AUDIO_IN   = (1u << 1),
    ROSIE_MCAP_STREAMING  = (1u << 2),
    ROSIE_MCAP_JSON_MODE  = (1u << 3),
    ROSIE_MCAP_TOOL_CALLS = (1u << 4),
    ROSIE_MCAP_THINKING   = (1u << 5),
    ROSIE_MCAP_GROUNDING  = (1u << 6),
} RosieModelCapBits;

/* Learned HTTP 400 / probe parameter rejections (self-healing cache per model) */
typedef enum {
    ROSIE_UPARAM_NONE             = 0u,
    ROSIE_UPARAM_TEMPERATURE      = (1u << 0),
    ROSIE_UPARAM_TOP_P            = (1u << 1),
    ROSIE_UPARAM_REASONING_EFFORT = (1u << 2),
    ROSIE_UPARAM_ENABLE_THINKING  = (1u << 3),
    ROSIE_UPARAM_JSON_FORMAT      = (1u << 4),
    ROSIE_UPARAM_VISION           = (1u << 5),
    ROSIE_UPARAM_SEED             = (1u << 6),
    ROSIE_UPARAM_PENALTIES        = (1u << 7),
} RosieUnsupportedParamBits;

typedef enum {
    ROSIE_THINK_OFF = 0,
    ROSIE_THINK_LOW,
    ROSIE_THINK_MEDIUM,
    ROSIE_THINK_HIGH,
    ROSIE_THINK_AUTO,
} RosieThinkingMode;

typedef enum {
    ROSIE_TWIRE_AUTO = 0,
    ROSIE_TWIRE_OPENAI_EFFORT,  /* "reasoning_effort": "low|medium|high|none" */
    ROSIE_TWIRE_QWEN_ENABLE,    /* "chat_template_kwargs": {"enable_thinking": bool} */
    ROSIE_TWIRE_ANTHROPIC,      /* "thinking": {"type":"enabled","budget_tokens":N} */
    ROSIE_TWIRE_GEMINI,         /* "thinkingConfig": {"thinkingBudget":N} */
    ROSIE_TWIRE_NONE,           /* Strip <think> tags passively; send no special field */
} RosieThinkingWireStyle;

typedef enum {
    ROSIE_IMGDETAIL_AUTO = 0,
    ROSIE_IMGDETAIL_LOW,
    ROSIE_IMGDETAIL_HIGH,
} RosieImageDetail;

typedef enum {
    ROSIE_COORD_NORM_1000 = 0, /* 0..1000 normalized box/point (Qwen-VL, Gemini, Rosie native) */
    ROSIE_COORD_NORM_1,        /* 0.0..1.0 normalized float */
    ROSIE_COORD_PIXELS,        /* Raw pixel coordinates matching sent image dimensions */
} RosieCoordSpace;

typedef struct {
    char                   id[64];
    char                   display_name[64];
    char                   provider_id[48];
    char                   model_id[160];       /* Remote API model ID OR local GGUF filename/path */
    char                   mmproj_path[256];    /* Optional local companion mmproj GGUF */
    char                   family[48];          /* Auto-detected family (e.g. "qwen3", "grok", "o3") */

    uint32_t               caps;                /* Auto-discovered RosieModelCapBits */
    uint32_t               caps_override_mask;  /* Bits explicitly overridden by user */
    uint32_t               caps_override_vals;  /* Explicit values for overridden bits */
    uint32_t               unsupported_params;  /* Learned RosieUnsupportedParamBits */

    /* Thinking / Reasoning controls */
    RosieThinkingMode      thinking_mode;
    int                    thinking_budget;     /* 0 = driver default, else token budget */
    RosieThinkingWireStyle thinking_wire;
    bool                   thinking_forbids_temp; /* True for o1/o3/o4/gpt-5/Claude thinking */

    /* Generation & sampling controls */
    float                  temperature;         /* < 0.0f = inherit role default */
    float                  top_p;               /* <= 0.0f = omit */
    int                    max_tokens;          /* 0 = inherit role default */
    int                    context_window;      /* Auto-discovered or user-set */
    int                    seed;                /* < 0 = omit */
    float                  presence_penalty;    /* 0.0f = omit */
    float                  frequency_penalty;   /* 0.0f = omit */
    int                    timeout_ms;          /* 0 = inherit provider timeout */

    /* Vision controls (active only when Vision cap is present) */
    int                    image_max_dim;       /* default 1280 */
    int                    image_jpeg_quality;  /* default 80 */
    RosieImageDetail       image_detail;
    RosieCoordSpace        coord_space;

    /* Local GGUF controls (active only when provider driver == LOCAL_LLAMACPP) */
    int                    gpu_layers;          /* -2=auto, -1=all, 0=CPU, >0=exact */
    char                   kv_cache[16];        /* "f16" | "q8_0" | "q4_0" */
    bool                   ram_offload;
    int                    idle_unload_secs;

    /* Escape hatch for any bleeding-edge provider-specific atomic JSON params */
    char                   extra_params_json[512];

    /* Probe & discovery diagnostics */
    bool                   probed;
    bool                   last_probe_ok;
    int                    last_ttft_ms;
    char                   last_probe_note[128];
    bool                   builtin;
} RosieModelSpec;

/* Effective capabilities combining auto-discovery + explicit user overrides (minus unsupported vision). */
uint32_t rosie_model_effective_caps(const RosieModelSpec *m);

/* ---------- 3. Role Bindings ---------- */

typedef enum {
    ROSIE_MROLE_CHAT = 0,  /* Conversational Voice & Companion Chat Brain */
    ROSIE_MROLE_AGENT,     /* Desktop Computer-Use Multi-Step Planner */
    ROSIE_MROLE_VISION,    /* Visual UI Grounder & Screen Q&A */
    ROSIE_MROLE_ESCALATE,  /* Stuck-Step Frontier Escalation */
    ROSIE_MROLE_DICTATION, /* Dictation Cleanup & Voice Edit */
    ROSIE_MROLE_MEETING,   /* Meeting Synthesis & Live Q&A */
    ROSIE_MROLE_COUNT
} RosieModelRole;

typedef struct {
    char   primary_model_id[64];
    char   fallback_ids[ROSIE_MAX_FALLBACKS][64];
    size_t fallback_count;
    int    override_thinking;   /* -1 = inherit model, else RosieThinkingMode */
    float  override_temp;       /* < 0.0f = inherit model */
    int    override_max_tokens; /* 0 = inherit model */
} RosieRoleBinding;

typedef struct {
    RosieProvider    providers[ROSIE_MAX_PROVIDERS];
    size_t           provider_count;
    RosieModelSpec   models[ROSIE_MAX_MODELS];
    size_t           model_count;
    RosieRoleBinding bindings[ROSIE_MROLE_COUNT];
    char             file_path[512];
    int64_t          last_mtime_us;
} RosieModelRegistry;

/* ---------- 4. Layer 1: Zero-VRAM Pure-C17 GGUF Binary Header Introspector ---------- */

typedef struct {
    bool     valid;
    uint32_t version;
    char     architecture[48];
    char     model_name[96];
    int      context_length;
    bool     has_thinking_template;
    bool     has_vision_encoder;
    bool     has_audio_encoder;
} RosieGgufInfo;

bool rosie_gguf_introspect_file(const char    *gguf_path,
                                const char    *mmproj_path_opt,
                                RosieGgufInfo *out);

/* ---------- 5. Layer 4: Declarative Adaptive Control Descriptor (GTK4 / Win32 / Android) ---------- */

typedef enum {
    ROSIE_CTRL_TOGGLE = 0,
    ROSIE_CTRL_ENUM,
    ROSIE_CTRL_FLOAT,
    ROSIE_CTRL_INT,
    ROSIE_CTRL_TEXT,
    ROSIE_CTRL_JSON,
} RosieControlWidget;

typedef enum {
    ROSIE_CTIER_BASIC = 0,
    ROSIE_CTIER_ADVANCED,
} RosieControlTier;

typedef struct {
    char               key[40];
    char               label[48];
    char               hint[96];
    RosieControlWidget widget;
    RosieControlTier   tier;
    char               value[128];
    char               options[160]; /* pipe-separated choices for ENUM, e.g. "off|low|medium|high|auto" */
    double             min_val;
    double             max_val;
    double             step;
    bool               read_only;
} RosieModelControl;

/* Build ONLY the atomic controls valid for `model` on its bound provider.
 * Strictly NEVER emits a "Text" capability button (text is always automatic).
 * Automatically hides temperature when reasoning forbids it, hides local GGUF knobs
 * on cloud providers, hides vision knobs on non-vision models, and hides learned 400 params. */
size_t rosie_model_build_controls(const RosieModelRegistry *reg,
                                  const RosieModelSpec     *model,
                                  bool                      include_advanced,
                                  RosieModelControl        *out,
                                  size_t                    out_cap);

/* Apply one atomic control update (`key` + `value`) cleanly to `model`. */
bool rosie_model_apply_control(RosieModelSpec *model, const char *key, const char *value);

/* ---------- 6. Registry Lifecycle, Templates, Family Rules & Persistence ---------- */

const char         *rosie_provider_driver_name(RosieProviderDriver d);
RosieProviderDriver rosie_provider_driver_parse(const char *s);
const char         *rosie_privacy_zone_name(RosiePrivacyZone z);
RosiePrivacyZone    rosie_privacy_zone_parse(const char *s);
const char         *rosie_thinking_mode_name(RosieThinkingMode m);
RosieThinkingMode   rosie_thinking_mode_parse(const char *s);
const char         *rosie_model_role_name(RosieModelRole r);
bool                rosie_model_role_parse(const char *s, RosieModelRole *out);
const char         *rosie_coord_space_name(RosieCoordSpace cs);
RosieCoordSpace     rosie_coord_space_parse(const char *s);

void rosie_model_registry_init(RosieModelRegistry *reg);
void rosie_model_spec_init_defaults(RosieModelSpec *m);
void rosie_provider_init_defaults(RosieProvider *p);

/* Pre-fill a generic RosieProvider from a quick-start template:
 * "cerebras", "groq", "xai", "openrouter", "openai", "anthropic", "gemini", "ollama", "custom" */
bool rosie_provider_template_apply(RosieProvider *p, const char *template_id);

/* Default file path: `~/.config/rosie/models.json` (caller frees). */
char *rosie_model_registry_default_path(void);

/* Load / save (`0600` atomic write) + hot-reload if mtime changed. */
bool rosie_model_registry_load(RosieModelRegistry *reg, const char *path_opt);
bool rosie_model_registry_save(const RosieModelRegistry *reg, const char *path_opt);
bool rosie_model_registry_reload_if_changed(RosieModelRegistry *reg);

/* Ensure built-in `local` provider & migrate legacy `config.toml` brain/vision/escalate slots. */
void rosie_model_registry_sync_from_config(RosieModelRegistry *reg, const RosieConfig *cfg);

/* Provider & Model CRUD + Re-binding */
RosieProvider       *rosie_model_registry_find_provider(RosieModelRegistry *reg, const char *id);
const RosieProvider *rosie_model_registry_find_provider_c(const RosieModelRegistry *reg, const char *id);
bool                 rosie_model_registry_upsert_provider(RosieModelRegistry *reg, const RosieProvider *p);
bool                 rosie_model_registry_delete_provider(RosieModelRegistry *reg, const char *id);

RosieModelSpec       *rosie_model_registry_find_model(RosieModelRegistry *reg, const char *id);
const RosieModelSpec *rosie_model_registry_find_model_c(const RosieModelRegistry *reg, const char *id);
bool                  rosie_model_registry_upsert_model(RosieModelRegistry *reg, const RosieModelSpec *m);
bool                  rosie_model_registry_delete_model(RosieModelRegistry *reg, const char *id);
bool                  rosie_model_registry_rebind_model_provider(RosieModelRegistry *reg,
                                                                 const char         *model_id,
                                                                 const char         *new_provider_id);

/* Role Binding CRUD (validates capability compatibility — e.g. Vision role requires Vision cap!) */
bool rosie_model_registry_set_binding(RosieModelRegistry     *reg,
                                      RosieModelRole          role,
                                      const RosieRoleBinding *binding,
                                      char                   *err_out,
                                      size_t                  err_cap);

/* Layer 3: Apply built-in + optional user family heuristics to `m`. */
void rosie_model_apply_family_defaults(RosieModelSpec *m, const RosieProvider *prov_opt);

/* Layer 1: Parse a provider `/models` JSON response (OpenAI, OpenRouter, Groq, Cerebras, xAI, Ollama, Gemini). */
size_t rosie_model_parse_provider_models_json(RosieProviderDriver driver,
                                              const char         *provider_id,
                                              const char         *json,
                                              RosieModelSpec     *out,
                                              size_t              out_cap);

/* Resolve `env:VAR_NAME` or literal API key cleanly at call time; never logs secrets. */
bool rosie_provider_resolve_api_key(const RosieProvider *p, char *out, size_t out_cap);

/* Mask an API key safely for UI & Companion sync (e.g. "csk-••••4f9a" or "env:CEREBRAS_API_KEY"). */
void rosie_provider_mask_api_key(const char *raw, char *out, size_t out_cap);

/* Serialize full registry (with masked keys + adaptive controls) into JSON for Desktop & Android `@sync:all`. */
void rosie_model_registry_to_public_json(const RosieModelRegistry *reg, RosieStr *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MODEL_REGISTRY_H */
