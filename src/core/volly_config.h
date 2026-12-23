/* Pure C17 Runtime Configuration for Volly (~/.config/volly/config.toml, zero GLib).
 *
 * Uses compile-time defaults from build.conf / CMake, then overlays config.toml and
 * environment / CLI overrides with zero external TOML library.
 */
#ifndef VOLLY_CORE_CONFIG_H
#define VOLLY_CORE_CONFIG_H

#include "volly_base.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_MAX_CUSTOM_COLORS 3
#define VOLLY_MAX_VOCAB_ITEMS   128

typedef enum {
    VOLLY_POS_BOTTOM_CENTER = 0,
    VOLLY_POS_BOTTOM_LEFT,
    VOLLY_POS_BOTTOM_RIGHT,
    VOLLY_POS_TOP_CENTER,
    VOLLY_POS_TOP_LEFT,
    VOLLY_POS_TOP_RIGHT,
    VOLLY_POS_CENTER,
} VollyPosition;

typedef enum {
    VOLLY_PAL_ROSE = 0, /* Signature Wild Rose botanical crimson -> velvet berry -> blush */
    VOLLY_PAL_GEMINI,
    VOLLY_PAL_MATUGEN,
    VOLLY_PAL_AURORA,
    VOLLY_PAL_SUNSET,
    VOLLY_PAL_CUSTOM,
} VollyPalette;

typedef enum {
    /* Strict copy-editor: never translates or paraphrases; fixes fillers, punctuation,
     * explicit self-corrections, and vocabulary spellings only.
     */
    VOLLY_CLEANUP_FAITHFUL = 0,
    /* Punctuation & capitalization only; leaves every spoken word untouched. */
    VOLLY_CLEANUP_MINIMAL,
    /* Bypass LLM completely for normal dictation (raw ASR output). */
    VOLLY_CLEANUP_OFF,
    /* Aggressive editorial polish: strictly removes fillers, stutters, repeated phrases,
     * verbal crutches ("like", "you know", "kind of thing", "so yeah", "the thing is"),
     * and broken restarts into crisp, publication-ready prose.
     */
    VOLLY_CLEANUP_POLISHED,
} VollyCleanupMode;

typedef enum {
    /* Smooth character-by-character font size & weight driven by vocal volume (default). */
    VOLLY_EXPR_CHAR = 0,
    /* Whole-word font size & weight driven by vocal volume. */
    VOLLY_EXPR_WORD,
    /* Uniform static typography for live preview. */
    VOLLY_EXPR_OFF,
} VollyExpressiveMode;

typedef enum {
    VOLLY_NET_CODEC_AUTO = 0, /* PCM16 on LAN/loopback, Opus over WAN */
    VOLLY_NET_CODEC_PCM16,    /* Uncompressed 16 kHz mono int16 LE (32 KB/s, 0 ms codec latency) */
    VOLLY_NET_CODEC_OPUS,     /* libopus 16 kHz mono VOIP (~24 kbps, ~12x smaller for WAN/5G) */
} VollyNetCodec;

typedef enum {
    VOLLY_MASCOT_HUD_OFF = 0, /* Classic frosted glass pill + 26-bar waveform (default) */
    VOLLY_MASCOT_HUD_PLAYFUL, /* Hidden dev toggle: pill-less Playful Soul v2 Wild Rose */
    VOLLY_MASCOT_HUD_CALM,    /* Hidden dev toggle: pill-less Calm Swiss Wild Rose */
} VollyMascotHudMode;

typedef enum {
    VOLLY_MASCOT_COLOR_THEME = 0, /* Match active HUD / language theme primary color cleanly */
    VOLLY_MASCOT_COLOR_ROSE,      /* Always signature Wild Rose Crimson (#E3576E) */
    VOLLY_MASCOT_COLOR_INK,       /* Pure Swiss Monochrome Chalk (#F2F5FA) over any glow */
} VollyMascotColorMode;

typedef struct {
    char  *colors[VOLLY_MAX_CUSTOM_COLORS];
    size_t count;
} VollyNamedTheme;

/* Per-app formatting & tone override ([apps.<class>] in config.toml). */
typedef struct {
    int   cleanup_mode;    /* -1 = inherit global, else VollyCleanupMode */
    int   trailing_space;  /* -1 = inherit, 0 = false, 1 = true */
    int   drop_end_period; /* -1 = inherit, 0 = false, 1 = true (casual chat style) */
    char *tone;            /* optional tone hint: "casual", "formal", "technical", "concise" */
    char *language;        /* optional per-app language override ("en", "tr", ...) */
} VollyAppRule;

typedef struct {
    VollyPosition       position;
    VollyPalette        palette;
    VollyCleanupMode    cleanup_mode;
    VollyExpressiveMode preview_expressive;
    double              glow_intensity;
    int                 edge_margin_px;
    int                 side_margin_px;
    double              auto_hide_secs;
    int                 double_tap_ms;
    bool                app_aware;

    char               *custom_colors[VOLLY_MAX_CUSTOM_COLORS];
    size_t              custom_color_count;

    /* LLM post-processing settings ([llm] in config.toml — shared by openai & llamacpp backends). */
    char               *llm_url;
    char               *llm_model;
    char               *llm_gguf_path;        /* optional explicit .gguf path for LLM_BACKEND=llamacpp */
    char               *llm_mmproj_path;      /* optional explicit audio mmproj path for Gemma 4 audio */
    int                 llm_timeout_ms;
    int                 llm_n_ctx;            /* context window for built-in llama.cpp (default 1536) */
    int                 llm_gpu_layers;       /* GPU layers for built-in llama.cpp (default 99 = all) */
    int                 llm_threads;          /* CPU threads for built-in llama.cpp (0 = auto) */
    int                 llm_idle_unload_secs; /* 0 = stay resident; >0 = auto-free VRAM after N idle secs */
    bool                llm_use_gpu;          /* default true (Vulkan/CUDA/Metal) */
    bool                llm_on_demand_loading;/* true = unload LLM VRAM after each dictation */
    bool                llm_disable_thinking;
    bool                llm_speculative;      /* default true: 94 MB Gemma 4 MTP shared-KV draft */
    char               *llm_kv_cache;         /* "f16" (default, 8/8 accuracy) | "q8_0" | "q4_0" */
    bool                llm_screen_context;   /* opt-in 0-VRAM active-window vision spelling context (default false) */

    /* Microphone visualization, device selection & VAD noise gate ([audio] in config.toml). */
    char               *audio_device;        /* "" / NULL = OS default capture device; substring match on Windows */
    double              audio_noise_gate_db;
    double              audio_ceiling_db;
    double              audio_gain;
    bool                audio_auto_pause_media; /* pause playing media (YouTube/Spotify) while dictating & resume after */
    bool                audio_sound_effects;    /* subtle pure-C17 synthesized tactile micro-sounds (default true) */
    double              audio_sound_volume;     /* tactile sound volume [0.0..1.0] (default 0.45) */

    /* Built-in native Whisper ASR settings ([asr] in config.toml). */
    char               *asr_model;
    int                 asr_max_duration_secs;
    int                 asr_threads;
    int                 asr_idle_unload_secs; /* 0 = stay resident; >0 = auto-free VRAM after N idle secs */
    bool                asr_use_gpu;
    bool                asr_on_demand_loading;
    bool                asr_restore_clipboard;
    bool                asr_trailing_space;   /* append single space after normal prose paste (default true) */

    /* Real-time live caption preview settings ([preview] in config.toml). */
    bool                preview_enabled;
    char               *preview_model;
    char               *preview_language;
    int                 preview_interval_ms;
    int                 preview_threads;
    bool                preview_use_gpu;
    double              preview_expr_min_px;   /* whisper font size in px (default 16.0) */
    double              preview_expr_max_px;   /* SHOUT font size in px (default 29.0) */
    double              preview_expr_curve;    /* loudness response curve (0.4..2.0, default 1.0) */

    /* Primary (default) & secondary spoken languages ([language] & [translate] in config.toml). */
    char               *primary_language;
    char               *secondary_language;
    char               *translate_target_lang; /* "auto" (flip primary<->secondary) or ISO code ("en","tr","de"...) */

    /* Per-app formatting & tone rules ([apps.<class>] in config.toml): lowercase key -> VollyAppRule* */
    VollyMap            app_rules;

    /* Reusable named 3-color themes ([themes]) & per-language theme assignments ([language.themes]). */
    VollyMap            named_themes; /* lowercase key -> VollyNamedTheme* */
    VollyMap            lang_themes;  /* lowercase lang -> char* theme/palette name */

    /* Dictation history retention ([history] in config.toml). */
    int                 history_ram_limit;
    bool                history_disk_enabled;
    int                 history_disk_limit;

    /* Opt-in Siri-style voice wake-word & auto-stop on silence ([wake] in config.toml). */
    bool                wake_enabled;
    char               *wake_model;
    double              wake_threshold;
    int                 wake_cooldown_ms;
    bool                wake_verify_audio;    /* Stage-2 resident Gemma 4 Audio wake confirmation (default true) */
    bool                auto_stop_enabled;
    int                 auto_stop_silence_ms;
    int                 auto_stop_max_wait_ms;
    bool                auto_stop_on_toggle;

    /* Opt-in hands-free voice commands ([commands] in config.toml). */
    bool                commands_enabled;
    bool                commands_trailing_send;

    /* Automatic VRAM-freeing Game Mode ([game_mode] in config.toml — especially on Windows). */
    bool                game_mode_enabled;
    int                 game_mode_vram_pressure_pct; /* unload if other apps push VRAM usage >= N% (default 75) */
    VollyVec            game_mode_processes;         /* optional extra process names (e.g. "valorant.exe") */

    /* Personal terms (project names, libraries, bilingual words) fed to ASR + LLM cleanup. */
    VollyVec            vocabulary; /* owns heap char* entries */

    /* Deterministic 0 ms voice macros: normalized trigger -> exact expansion string. */
    VollyMap            snippets;   /* owns heap char* values */

    /* Built-in TLS 1.3 binary WebSocket server ([server] in config.toml). */
    bool                server_enabled;
    char               *server_bind;              /* default "0.0.0.0" */
    char               *server_public_host;       /* optional explicit pairing host (domain/Tailscale/WG) */
    int                 server_port;              /* default 7878 */
    char               *server_token;             /* 256-bit hex pre-shared auth token */
    bool                server_allow_wake_from_idle; /* allow remote dictation to reload idle model */
    bool                server_pause_in_game_mode;/* reject/pause remote jobs while gaming */

    /* Thin-client remote Volly server connection ([remote] in config.toml). */
    bool                remote_enabled;           /* true -> 0 MB local VRAM, stream to remote server */
    char               *remote_host;              /* hostname or IP (e.g. "192.168.1.42" or "pc.ts.net") */
    int                 remote_port;              /* default 7878 */
    char               *remote_token;             /* server's pre-shared auth token */
    char               *remote_cert_pin;          /* expected SHA-256 hex fingerprint of server cert */
    VollyNetCodec       remote_codec;             /* "auto" | "pcm16" | "opus" */
    bool                remote_auto_fallback;     /* fall back to local model if remote unreachable */

    /* Undocumented developer-only debug flags ([debug] in config.toml, hidden in UI). */
    VollyMascotHudMode   debug_mascot_hud;
    VollyMascotColorMode debug_mascot_color;
} VollyConfig;

/* Populate cfg with compile-time defaults, then load file + env + CLI overrides. */
void volly_config_load(
    VollyConfig *cfg,
    const char  *config_path,
    const char  *position_override,
    const char  *palette_override
);

/* Release all heap memory inside cfg (safe to call on zero-initialized struct). */
void volly_config_clear(VollyConfig *cfg);

/* Resolve default config path (~/.config/volly/config.toml). Caller frees with free(). */
char *volly_config_default_path(void);

/* Comment-preserving atomic TOML updater: sets `key = toml_value` inside `[section]`
 * (or top-level when section is NULL/""), creating the section if absent.
 * Pass `toml_value` already formatted for TOML (e.g. `"\"gemini\""`, `"true"`, `"-32.0"`, `"100"`).
 */
bool volly_config_write_key(
    const char *config_path,
    const char *section,
    const char *key,
    const char *toml_value
);

/* Match spoken text against [snippets] (case-insensitive, ignores punctuation).
 * Returns borrowed pointer owned by cfg, or NULL if no snippet matched.
 */
const char *volly_config_match_snippet(const VollyConfig *cfg, const char *spoken);

/* Match active window app_id / title against [apps.<class>] rules (case-insensitive substring).
 * Returns borrowed pointer owned by cfg, or NULL if no rule matched.
 */
const VollyAppRule *volly_config_match_app_rule(
    const VollyConfig *cfg,
    const char        *app_id,
    const char        *window_title
);

/* Resolve effective one-pass translation target language ("auto" flips primary <-> secondary). */
const char *volly_config_resolve_translate_target(const VollyConfig *cfg, const char *active_lang);

/* Comment-preserving vocabulary & snippet persistence helpers (atomic TOML write). */
bool volly_config_add_vocab(const char *config_path, const char *word);
bool volly_config_remove_vocab(const char *config_path, const char *word);
bool volly_config_add_snippet(const char *config_path, const char *trigger, const char *expansion);
bool volly_config_remove_snippet(const char *config_path, const char *trigger);

/* Parse / stringify enums. */
bool        volly_position_parse(const char *name, VollyPosition *out);
const char *volly_position_name(VollyPosition pos);
bool        volly_palette_parse(const char *name, VollyPalette *out);
const char *volly_palette_name(VollyPalette pal);
bool        volly_cleanup_mode_parse(const char *name, VollyCleanupMode *out);
const char *volly_cleanup_mode_name(VollyCleanupMode mode);
bool        volly_expressive_parse(const char *name, VollyExpressiveMode *out);
const char *volly_expressive_name(VollyExpressiveMode mode);
bool        volly_net_codec_parse(const char *name, VollyNetCodec *out);
const char *volly_net_codec_name(VollyNetCodec codec);
bool        volly_mascot_hud_parse(const char *name, VollyMascotHudMode *out);
const char *volly_mascot_hud_name(VollyMascotHudMode mode);
bool        volly_mascot_color_parse(const char *name, VollyMascotColorMode *out);
const char *volly_mascot_color_name(VollyMascotColorMode mode);

/* Shared vocal-volume -> typography mapping used identically by Linux & Windows HUD/Settings! */
double volly_expressive_px(double u, double min_px, double max_px, double curve);
int    volly_expressive_weight(double u, double curve);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_CONFIG_H */
