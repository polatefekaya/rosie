/* Pure C17 Runtime Configuration for Rosie (~/.config/rosie/config.toml, zero GLib).
 *
 * Uses compile-time defaults from build.conf / CMake, then overlays config.toml and
 * environment / CLI overrides with zero external TOML library.
 */
#ifndef ROSIE_CORE_CONFIG_H
#define ROSIE_CORE_CONFIG_H

#include "rosie_base.h"
#include "rosie_shortcuts.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_DEFAULT_PORT      7878
#define ROSIE_MAX_CUSTOM_COLORS 3
#define ROSIE_MAX_VOCAB_ITEMS   128

typedef enum {
    ROSIE_POS_BOTTOM_CENTER = 0,
    ROSIE_POS_BOTTOM_LEFT,
    ROSIE_POS_BOTTOM_RIGHT,
    ROSIE_POS_TOP_CENTER,
    ROSIE_POS_TOP_LEFT,
    ROSIE_POS_TOP_RIGHT,
    ROSIE_POS_CENTER,
} RosiePosition;

typedef enum {
    ROSIE_PAL_ROSE = 0, /* Signature Wild Rose botanical crimson -> velvet berry -> blush */
    ROSIE_PAL_GEMINI,
    ROSIE_PAL_MATUGEN,
    ROSIE_PAL_AURORA,
    ROSIE_PAL_SUNSET,
    ROSIE_PAL_CUSTOM,
} RosiePalette;

typedef enum {
    /* Strict copy-editor: never translates or paraphrases; fixes fillers, punctuation,
     * explicit self-corrections, and vocabulary spellings only.
     */
    ROSIE_CLEANUP_FAITHFUL = 0,
    /* Punctuation & capitalization only; leaves every spoken word untouched. */
    ROSIE_CLEANUP_MINIMAL,
    /* Bypass LLM completely for normal dictation (raw ASR output). */
    ROSIE_CLEANUP_OFF,
    /* Aggressive editorial polish: strictly removes fillers, stutters, repeated phrases,
     * verbal crutches ("like", "you know", "kind of thing", "so yeah", "the thing is"),
     * and broken restarts into crisp, publication-ready prose.
     */
    ROSIE_CLEANUP_POLISHED,
} RosieCleanupMode;

typedef enum {
    /* Smooth character-by-character font size & weight driven by vocal volume (default). */
    ROSIE_EXPR_CHAR = 0,
    /* Whole-word font size & weight driven by vocal volume. */
    ROSIE_EXPR_WORD,
    /* Uniform static typography for live preview. */
    ROSIE_EXPR_OFF,
} RosieExpressiveMode;

typedef enum {
    ROSIE_NET_CODEC_AUTO = 0, /* PCM16 on LAN/loopback, Opus over WAN */
    ROSIE_NET_CODEC_PCM16,    /* Uncompressed 16 kHz mono int16 LE (32 KB/s, 0 ms codec latency) */
    ROSIE_NET_CODEC_OPUS,     /* libopus 16 kHz mono VOIP (~24 kbps, ~12x smaller for WAN/5G) */
} RosieNetCodec;

typedef enum {
    ROSIE_MASCOT_HUD_OFF = 0, /* Classic frosted glass pill + 26-bar waveform (default) */
    ROSIE_MASCOT_HUD_PLAYFUL, /* Hidden dev toggle: pill-less Playful Soul v2 Wild Rose */
    ROSIE_MASCOT_HUD_CALM,    /* Hidden dev toggle: pill-less Calm Swiss Wild Rose */
} RosieMascotHudMode;

typedef enum {
    ROSIE_MASCOT_COLOR_THEME = 0, /* Match active HUD / language theme primary color cleanly */
    ROSIE_MASCOT_COLOR_ROSE,      /* Always signature Wild Rose Crimson (#E3576E) */
    ROSIE_MASCOT_COLOR_INK,       /* Pure Swiss Monochrome Chalk (#F2F5FA) over any glow */
} RosieMascotColorMode;

typedef enum {
    ROSIE_MEETING_DUAL = 0,       /* Mic ("You") + System Audio ("Other") */
    ROSIE_MEETING_SYSTEM,         /* System Audio Only (YouTube / podcasts / lectures) */
} RosieMeetingCaptureMode;

typedef enum {
    ROSIE_SUB_OFF = 0,            /* Live subtitles off */
    ROSIE_SUB_ORIGINAL,           /* Live subtitles in spoken language */
    ROSIE_SUB_TRANSLATE,          /* Live subtitles translated to target language */
} RosieSubtitleMode;

typedef struct {
    char  *colors[ROSIE_MAX_CUSTOM_COLORS];
    size_t count;
} RosieNamedTheme;

/* Per-app formatting & tone override ([apps.<class>] in config.toml). */
typedef struct {
    int   cleanup_mode;    /* -1 = inherit global, else RosieCleanupMode */
    int   trailing_space;  /* -1 = inherit, 0 = false, 1 = true */
    int   drop_end_period; /* -1 = inherit, 0 = false, 1 = true (casual chat style) */
    char *tone;            /* optional tone hint: "casual", "formal", "technical", "concise" */
    char *language;        /* optional per-app language override ("en", "tr", ...) */
} RosieAppRule;

typedef struct {
    RosiePosition       position;
    RosiePalette        palette;
    RosieCleanupMode    cleanup_mode;
    RosieExpressiveMode preview_expressive;
    double              glow_intensity;
    int                 edge_margin_px;
    int                 side_margin_px;
    double              auto_hide_secs;
    int                 double_tap_ms;
    bool                app_aware;

    char               *custom_colors[ROSIE_MAX_CUSTOM_COLORS];
    size_t              custom_color_count;

    /* LLM post-processing settings ([llm] in config.toml — shared by openai & llamacpp backends). */
    char               *llm_provider;         /* "local" (default) | "openai" | "remote" */
    char               *llm_url;
    char               *llm_model;
    char               *llm_gguf_path;        /* optional explicit .gguf path for LLM_BACKEND=llamacpp */
    char               *llm_mmproj_path;      /* optional explicit audio mmproj path for Gemma 4 audio */
    int                 llm_timeout_ms;
    int                 llm_n_ctx;            /* context window for built-in llama.cpp (default 4096) */
    int                 llm_gpu_layers;       /* -2="auto" VRAM-aware RAM overflow, -1="all", 0=CPU, 1..999=exact */
    bool                llm_ram_offload;      /* auto overflow excess layers to RAM instead of OOM (default true) */
    int                 llm_vram_reserve_mb;  /* VRAM safety reserve in MiB kept free for OS/Vulkan (default 1024) */
    int                 llm_threads;          /* CPU threads for built-in llama.cpp (0 = auto) */
    int                 llm_idle_unload_secs; /* 0 = stay resident; >0 = auto-free VRAM after N idle secs */
    bool                llm_use_gpu;          /* default true (Vulkan/CUDA/Metal) */
    bool                llm_on_demand_loading;/* true = unload LLM VRAM after each dictation */
    bool                llm_disable_thinking;
    bool                llm_chat_thinking;    /* default true: brief native thinking in Voice Chat (never slows dictation!) */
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

    /* Per-app formatting & tone rules ([apps.<class>] in config.toml): lowercase key -> RosieAppRule* */
    RosieMap            app_rules;

    /* Reusable named 3-color themes ([themes]) & per-language theme assignments ([language.themes]). */
    RosieMap            named_themes; /* lowercase key -> RosieNamedTheme* */
    RosieMap            lang_themes;  /* lowercase lang -> char* theme/palette name */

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
    RosieVec            game_mode_processes;         /* optional extra process names (e.g. "valorant.exe") */

    /* Personal terms (project names, libraries, bilingual words) fed to ASR + LLM cleanup. */
    RosieVec            vocabulary; /* owns heap char* entries */

    /* Deterministic 0 ms voice macros: normalized trigger -> exact expansion string. */
    RosieMap            snippets;   /* owns heap char* values */

    /* Built-in TLS 1.3 binary WebSocket server ([server] in config.toml). */
    bool                server_enabled;
    char               *server_bind;              /* default "0.0.0.0" */
    char               *server_public_host;       /* optional explicit pairing host (domain/Tailscale/WG) */
    int                 server_port;              /* default 7878 */
    char               *server_token;             /* 256-bit hex pre-shared auth token */
    char               *server_pq_pin;            /* optional persistent PQ-E2EE pairing PIN ("" = unset) */
    bool                server_allow_wake_from_idle; /* allow remote dictation to reload idle model */
    bool                server_pause_in_game_mode;/* reject/pause remote jobs while gaming */

    /* Privacy Guard, Auto-Hush & Quiet Hours ([privacy] in config.toml — M64/M73). */
    bool                privacy_auto_hush;        /* auto-hush on password managers / private windows (default true) */
    bool                privacy_incognito;        /* ephemeral zero-disk-write incognito mode (default false) */
    int                 privacy_idle_lock_min;    /* idle auto-lock timeout in minutes (default 10; 0 = never) */
    bool                privacy_quiet_hours;      /* enable quiet-hours TTS attenuation (default false) */
    int                 privacy_quiet_start_hour; /* quiet hours start [0..23] (default 22) */
    int                 privacy_quiet_end_hour;   /* quiet hours end [0..23] (default 7) */
    bool                vault_encrypt_default;    /* opt-in RSE2 encryption for new Drop-Vault uploads (default false) */

    /* Thin-client remote Rosie server connection ([remote] in config.toml). */
    bool                remote_enabled;           /* true -> 0 MB local VRAM, stream to remote server */
    char               *remote_host;              /* hostname or IP (e.g. "192.168.1.42" or "pc.ts.net") */
    int                 remote_port;              /* default 7878 */
    char               *remote_token;             /* server's pre-shared auth token */
    char               *remote_cert_pin;          /* expected SHA-256 hex fingerprint of server cert */
    RosieNetCodec       remote_codec;             /* "auto" | "pcm16" | "opus" */
    bool                remote_auto_fallback;     /* fall back to local model if remote unreachable */

    /* Local Meeting & System-Audio Mode ([meeting] & [meeting.templates] in config.toml). */
    RosieMeetingCaptureMode meeting_capture_mode;  /* "dual" | "system" */
    bool                    meeting_archive_audio; /* false = Text-Only (default), true = seekable Opus .vma */
    char                   *meeting_template;      /* default summary template ("general","engineering",...) */
    bool                    meeting_call_nudge;    /* gentle toast when active Zoom/Meet/Discord call detected */
    RosieSubtitleMode       meeting_subtitles;     /* "off" | "original" | "translate" */
    bool                    meeting_diarize;       /* local Speaker 1/2/3 clustering on Other track (default true) */
    bool                    meeting_indicator;     /* optional subtle top-right mascot while recording (default true) */
    char                   *meeting_export_dir;    /* default ~/.local/share/rosie/meetings (or Obsidian vault) */
    RosieMap                meeting_templates;     /* lowercase template name -> char* prompt instructions */

    /* Customizable global keyboard shortcuts ([shortcuts] in config.toml, live-synced to compositor). */
    char                   *shortcuts[ROSIE_SC_COUNT]; /* "" = unbound, else e.g. "Ctrl+Alt+M" */

    /* Hybrid Desktop Agent settings ([agent] in config.toml — Milestone 13 & 17). */
    bool                    agent_enabled;           /* enable hybrid OS agent via voice/CLI (default true) */
    int                     agent_max_steps;         /* max steps per mission (0 = 80/unlimited, default 20) */
    bool                    agent_ocr_enabled;       /* local ONNX OCR text grounding (0 MB VRAM, default true) */
    bool                    agent_vision_specialist; /* legacy alias -> vision_model != "off" */
    char                   *agent_vision_model;      /* "auto" | "off" | <any local VLM GGUF filename/path> */
    int                     agent_vision_gpu_layers; /* -2="auto" VRAM->RAM overflow, -1="all", 0=CPU, 1..999 */
    char                   *agent_brain_model;       /* optional dynamic Chat+Agent brain: "off" | <GGUF name/path> */
    int                     agent_brain_ctx;         /* context window for dynamic brain slot (default 8192) */
    int                     agent_brain_gpu_layers;  /* -2="auto" VRAM->RAM overflow, -1="all", 0=CPU, 1..999 */
    int                     agent_brain_idle_secs;   /* auto-unload idle brain back to 0 MB VRAM (default 120s) */
    int                     agent_vision_max_side;   /* Stage-1 global scout max side px (0=auto 2560, default 2560) */
    int                     agent_vision_max_tokens; /* 0=auto architecture-aware (3072 dynamic / 1120 gemma4) */
    bool                    agent_vision_entropy_gate; /* white-box logit entropy gating (default true) */
    bool                    agent_vision_cascade;      /* post-Stage-2 confidence cascade (default true) */
    bool                    agent_vision_ocr_propose;  /* lazy native-res OCR spatial candidate fallback (default true) */
    bool                    agent_vision_4k_quadrants; /* 4K/5K 1:1 quadrant pyramid on severe uncertainty (default true) */
    bool                    agent_vision_hover_verify; /* live-OS tooltip verification for uncertain icons (default true) */
    bool                    agent_vision_micro_zoom;   /* 3.5x optical micro-zoom for tiny <=36px targets (default true) */
    bool                    agent_vision_geom_router;  /* universal 4-primitive geometric router (default true) */
    bool                    agent_vision_ocr_anchor;   /* OCR contradiction cross-check & landmark-anchored VISION2 (default true) */
    bool                    agent_vision_ocr_fastpath; /* allow upfront 4B ocr-som ahead of specialist (default false) */
    bool                    agent_vision_click_verify; /* live post-click 0.1ms visual diff & runner-up retry (default true) */
    bool                    agent_vision_foveal_kv;    /* persistent global KV + foveal crop append (default false) */
    bool                    agent_vision_beam_search;  /* experimental 2x2 collage tournament (default false) */
    bool                    agent_vision_backtrack;    /* Stage-2 absence verification + exclusion retry (default false) */
    bool                    agent_vision_prior_expand; /* post-Stage-2 vision-grounded conceptual cue (default true) */
    bool                    agent_uijit_enabled;     /* persistent UI-JIT SLAM workflow learning (default true) */
    bool                    agent_watch_notify;      /* OS/HUD notifications on settled WATCH deltas (default true) */
    char                   *agent_safety_tier;       /* "strict" | "balanced" (default) | "auto" */
    bool                    agent_bridge_enabled;    /* Universal Local Semantic UI Bridge WS server (default true) */
    int                     agent_bridge_port;       /* localhost WS port (default 7879) */
    char                   *agent_escalate_model;    /* optional stuck-only tiered planner model ("" = disabled) */
    char                   *agent_escalate_url;      /* optional OpenAI-compatible URL for stuck-only escalation */
    char                   *agent_escalate_api_key;  /* optional API key for stuck-only escalation endpoint */
    bool                    agent_task_auto_split;   /* auto-split complex long-horizon goals into phases (default true) */
    bool                    agent_task_checkpoints;  /* pause for approval between phases (default false) */

    /* Local Neural Text-to-Speech & Conversational Loop ([tts] in config.toml — Milestone 14+). */
    bool                    tts_enabled;             /* local neural ONNX TTS (0 MB VRAM, default true) */
    char                   *tts_engine;              /* "supertonic3" (default) | "chatterbox" | "qwen3-tts" | any folder */
    char                   *tts_model_dir;           /* optional custom TTS model folder (NULL = auto) */
    char                   *tts_voice;               /* "F1" (default) | "F2" | "F3" | "M1" | "M2" */
    double                  tts_speed;               /* natural speaking rate [0.75..1.50] (default 1.08) */
    double                  tts_volume;              /* playback volume [0.10..1.00] (default 0.85) */
    int                     tts_steps;               /* Supertonic flow-matching steps [2..10] (default 5) */
    bool                    tts_speak_ask;           /* speak ASK questions & Tier-2 confirms aloud (default true) */
    bool                    tts_speak_notify;        /* speak NOTIFY progress & DONE summaries aloud (default true) */
    bool                    tts_auto_listen;         /* hands-free: auto-open mic right after Rosie asks a question */

    /* Undocumented developer-only debug flags ([debug] in config.toml, hidden in UI). */
    RosieMascotHudMode   debug_mascot_hud;
    RosieMascotColorMode debug_mascot_color;
    bool                 debug_cu_radar;
} RosieConfig;

/* Populate cfg with compile-time defaults, then load file + env + CLI overrides. */
void rosie_config_load(
    RosieConfig *cfg,
    const char  *config_path,
    const char  *position_override,
    const char  *palette_override
);

/* Release all heap memory inside cfg (safe to call on zero-initialized struct). */
void rosie_config_clear(RosieConfig *cfg);

/* Deep-copy every scalar, string, array, and map field from `src` into `dst`.
 * Clears any existing contents of `dst` first (`dst` must be zero-initialized or previously loaded).
 * Owned snapshot is immune to hot-reload and freed with `rosie_config_clear(dst)`. */
void rosie_config_clone(RosieConfig *dst, const RosieConfig *src);

/* Resolve default config path (~/.config/rosie/config.toml). Caller frees with free(). */
char *rosie_config_default_path(void);

/* Comment-preserving atomic TOML updater: sets `key = toml_value` inside `[section]`
 * (or top-level when section is NULL/""), creating the section if absent.
 * Pass `toml_value` already formatted for TOML (e.g. `"\"gemini\""`, `"true"`, `"-32.0"`, `"100"`).
 */
bool rosie_config_write_key(
    const char *config_path,
    const char *section,
    const char *key,
    const char *toml_value
);

/* Convenience atomic TOML string writer (escapes and quotes `value` automatically). */
bool rosie_config_write_string(
    const char *config_path,
    const char *section,
    const char *key,
    const char *value
);

/* Atomically persist all [privacy] settings from `cfg` (preserving comments & other sections). */
bool rosie_config_save_privacy(const char *config_path, const RosieConfig *cfg);

/* Atomically persist `[server] pq_pin` (pass NULL or "" to clear). */
bool rosie_config_save_server_pq_pin(const char *config_path, const char *pq_pin);

/* Match spoken text against [snippets] (case-insensitive, ignores punctuation).
 * Returns borrowed pointer owned by cfg, or NULL if no snippet matched.
 */
const char *rosie_config_match_snippet(const RosieConfig *cfg, const char *spoken);

/* Match active window app_id / title against [apps.<class>] rules (case-insensitive substring).
 * Returns borrowed pointer owned by cfg, or NULL if no rule matched.
 */
const RosieAppRule *rosie_config_match_app_rule(
    const RosieConfig *cfg,
    const char        *app_id,
    const char        *window_title
);

/* Resolve effective one-pass translation target language ("auto" flips primary <-> secondary). */
const char *rosie_config_resolve_translate_target(const RosieConfig *cfg, const char *active_lang);

/* Comment-preserving vocabulary & snippet persistence helpers (atomic TOML write). */
bool rosie_config_add_vocab(const char *config_path, const char *word);
bool rosie_config_remove_vocab(const char *config_path, const char *word);
bool rosie_config_add_snippet(const char *config_path, const char *trigger, const char *expansion);
bool rosie_config_remove_snippet(const char *config_path, const char *trigger);

/* Parse / stringify enums. */
bool        rosie_position_parse(const char *name, RosiePosition *out);
const char *rosie_position_name(RosiePosition pos);
bool        rosie_palette_parse(const char *name, RosiePalette *out);
const char *rosie_palette_name(RosiePalette pal);
bool        rosie_cleanup_mode_parse(const char *name, RosieCleanupMode *out);
const char *rosie_cleanup_mode_name(RosieCleanupMode mode);
bool        rosie_expressive_parse(const char *name, RosieExpressiveMode *out);
const char *rosie_expressive_name(RosieExpressiveMode mode);
bool        rosie_net_codec_parse(const char *name, RosieNetCodec *out);
const char *rosie_net_codec_name(RosieNetCodec codec);
bool        rosie_mascot_hud_parse(const char *name, RosieMascotHudMode *out);
const char *rosie_mascot_hud_name(RosieMascotHudMode mode);
bool        rosie_mascot_color_parse(const char *name, RosieMascotColorMode *out);
const char *rosie_mascot_color_name(RosieMascotColorMode mode);
bool        rosie_meeting_capture_parse(const char *name, RosieMeetingCaptureMode *out);
const char *rosie_meeting_capture_name(RosieMeetingCaptureMode mode);
bool        rosie_subtitle_mode_parse(const char *name, RosieSubtitleMode *out);
const char *rosie_subtitle_mode_name(RosieSubtitleMode mode);

/* Shared vocal-volume -> typography mapping used identically by Linux & Windows HUD/Settings! */
double rosie_expressive_px(double u, double min_px, double max_px, double curve);
int    rosie_expressive_weight(double u, double curve);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CONFIG_H */
