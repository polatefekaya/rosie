/* Runtime configuration for volly (~/.config/volly/config.toml).
 *
 * Uses compile-time defaults from build.conf, then overlays config.toml and
 * environment/CLI overrides without any external TOML dependency.
 */
#ifndef VOLLY_CONFIG_H
#define VOLLY_CONFIG_H

#include <glib.h>
#include <stdbool.h>
#include <stddef.h>

#define VOX_MAX_CUSTOM_COLORS 3
#define VOX_MAX_VOCAB_ITEMS   128

typedef enum {
    VOX_POS_BOTTOM_CENTER = 0,
    VOX_POS_BOTTOM_LEFT,
    VOX_POS_BOTTOM_RIGHT,
    VOX_POS_TOP_CENTER,
    VOX_POS_TOP_LEFT,
    VOX_POS_TOP_RIGHT,
    VOX_POS_CENTER,
} VoxPosition;

typedef enum {
    VOX_PAL_GEMINI = 0,
    VOX_PAL_MATUGEN,
    VOX_PAL_AURORA,
    VOX_PAL_SUNSET,
    VOX_PAL_CUSTOM,
} VoxPalette;

typedef enum {
    /* Strict copy-editor: never translates or paraphrases; fixes fillers, punctuation,
     * explicit self-corrections, and vocabulary spellings only.
     */
    VOX_CLEANUP_FAITHFUL = 0,
    /* Punctuation & capitalization only; leaves every spoken word untouched. */
    VOX_CLEANUP_MINIMAL,
    /* Bypass LLM completely for normal dictation (raw ASR output). */
    VOX_CLEANUP_OFF,
} VoxCleanupMode;

typedef enum {
    /* Smooth character-by-character font size & weight driven by vocal volume (default). */
    VOX_EXPR_CHAR = 0,
    /* Whole-word font size & weight driven by vocal volume. */
    VOX_EXPR_WORD,
    /* Uniform static typography for live preview. */
    VOX_EXPR_OFF,
} VoxExpressiveMode;

typedef struct {
    char  *colors[VOX_MAX_CUSTOM_COLORS];
    size_t count;
} VoxNamedTheme;

typedef struct {
    VoxPosition       position;
    VoxPalette        palette;
    VoxCleanupMode    cleanup_mode;
    VoxExpressiveMode preview_expressive;
    double         glow_intensity;
    int            edge_margin_px;
    int            side_margin_px;
    double         auto_hide_secs;
    int            double_tap_ms;
    bool           app_aware;

    char          *custom_colors[VOX_MAX_CUSTOM_COLORS];
    size_t         custom_color_count;

    char          *llm_url;
    char          *llm_model;
    int            llm_timeout_ms;
    bool           llm_disable_thinking;

    /* Microphone visualization & VAD noise gate ([audio] in config.toml). */
    double         audio_noise_gate_db; /* dBFS below which room noise gates to 0 (default -38.0) */
    double         audio_ceiling_db;    /* dBFS mapped to 100% bar height (default -8.0) */
    double         audio_gain;          /* visual sensitivity multiplier (default 1.0) */

    /* Built-in native Whisper ASR settings ([asr] in config.toml, used when ASR_BACKEND=builtin). */
    char          *asr_model;            /* "large-v3-turbo", "small", "base", or full .bin path */
    int            asr_max_duration_secs;/* max single recording length (default 600 = 10 min) */
    int            asr_threads;          /* 0 = auto */
    bool           asr_use_gpu;          /* default true (Vulkan/CUDA/Metal) */
    bool           asr_on_demand_loading;/* true = unload Whisper VRAM between recordings */
    bool           asr_restore_clipboard;/* true = restore user's clipboard after pasting */

    /* Real-time live caption preview settings ([preview] in config.toml). */
    bool           preview_enabled;
    char          *preview_model;       /* "tiny", "base", "small", or full path to .bin */
    char          *preview_language;    /* "auto", "en", "tr", etc. */
    int            preview_interval_ms; /* rolling inference cadence while speaking */
    int            preview_threads;     /* 0 = auto */
    bool           preview_use_gpu;

    /* Primary (default) & secondary spoken languages ([language] in config.toml). */
    char          *primary_language;   /* e.g. "en" */
    char          *secondary_language; /* e.g. "tr" */

    /* Reusable named 3-color themes ([themes]) & per-language theme assignments ([language.themes]). */
    GHashTable    *named_themes;       /* owns lowercase char* -> VoxNamedTheme* */
    GHashTable    *lang_themes;        /* owns lowercase char* lang -> char* theme/palette name */

    /* Dictation history retention ([history] in config.toml). */
    int            history_ram_limit;    /* RAM-only session entries (default 20, 0 disables) */
    bool           history_disk_enabled; /* Optional persistent disk history (default false) */
    int            history_disk_limit;   /* Max entries persisted to disk (default 100) */

    /* Opt-in Siri-style voice wake-word & auto-stop on silence ([wake] in config.toml). */
    bool           wake_enabled;          /* Default false (opt-in; preserves 0.00% idle CPU) */
    char          *wake_model;            /* Name in ~/.local/share/volly/wake/ or .onnx path */
    double         wake_threshold;        /* Trigger probability [0.10..0.99] (default 0.55) */
    int            wake_cooldown_ms;      /* Min ms between triggers (default 2000) */
    bool           auto_stop_enabled;     /* Auto-stop on trailing silence (default true for wake) */
    int            auto_stop_silence_ms;  /* Silence after speech before stopping (default 1800) */
    int            auto_stop_max_wait_ms; /* Cancel if woken and no speech starts (default 6000) */
    bool           auto_stop_on_toggle;   /* Also auto-stop keyboard toggle sessions (default false) */

    /* Opt-in hands-free voice commands ([commands] in config.toml). */
    bool           commands_enabled;       /* Default false (opt-in) */
    bool           commands_trailing_send; /* Strip trailing "send it"/"gönder bunu" & press Enter */

    /* Personal terms (project names, libraries, bilingual words) fed to LLM cleanup. */
    GPtrArray     *vocabulary; /* owns heap char* entries */

    /* Deterministic 0ms voice macros: normalized trigger -> exact expansion string. */
    GHashTable    *snippets;   /* owns heap char* keys & values */
} VoxConfig;

/* Populate cfg with compile-time defaults, then load file + env + CLI overrides. */
void vox_config_load(
    VoxConfig  *cfg,
    const char *config_path,
    const char *position_override,
    const char *palette_override
);

/* Release all heap strings inside cfg (safe to call on zero-initialized struct). */
void vox_config_clear(VoxConfig *cfg);

/* Resolve the default ~/.config/volly/config.toml path. Caller frees with g_free(). */
char *vox_config_default_path(void);

/* Match spoken text against [snippets] (case-insensitive, ignores trailing punctuation).
 * Returns borrowed pointer owned by cfg, or NULL if no snippet matched.
 */
const char *vox_config_match_snippet(const VoxConfig *cfg, const char *spoken);

/* Parse/stringify enums. */
bool        vox_position_parse(const char *name, VoxPosition *out);
const char *vox_position_name(VoxPosition pos);
bool        vox_palette_parse(const char *name, VoxPalette *out);
const char *vox_palette_name(VoxPalette pal);
bool        vox_cleanup_mode_parse(const char *name, VoxCleanupMode *out);
const char *vox_cleanup_mode_name(VoxCleanupMode mode);
bool        vox_expressive_parse(const char *name, VoxExpressiveMode *out);
const char *vox_expressive_name(VoxExpressiveMode mode);

#endif /* VOLLY_CONFIG_H */
