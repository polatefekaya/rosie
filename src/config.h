/* Runtime configuration for voxglow (~/.config/voxglow/config.toml).
 *
 * Uses compile-time defaults from build.conf, then overlays config.toml and
 * environment/CLI overrides without any external TOML dependency.
 */
#ifndef VOXGLOW_CONFIG_H
#define VOXGLOW_CONFIG_H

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
    VOX_POS_CENTER_LEFT,
    VOX_POS_CENTER_RIGHT,
    VOX_POS_CENTER,
} VoxPosition;

typedef enum {
    VOX_PAL_GEMINI = 0,
    VOX_PAL_MATUGEN,
    VOX_PAL_AURORA,
    VOX_PAL_SUNSET,
    VOX_PAL_CUSTOM,
} VoxPalette;

typedef struct {
    VoxPosition position;
    VoxPalette  palette;
    double      glow_intensity;
    int         edge_margin_px;
    int         side_margin_px;
    double      auto_hide_secs;
    int         double_tap_ms;
    bool        app_aware;

    char       *custom_colors[VOX_MAX_CUSTOM_COLORS];
    size_t      custom_color_count;

    char       *llm_url;
    char       *llm_model;
    int         llm_timeout_ms;
    bool        llm_disable_thinking;

    /* Personal terms (project names, libraries, bilingual words) fed to LLM cleanup. */
    GPtrArray  *vocabulary; /* owns heap char* entries */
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

/* Resolve the default ~/.config/voxglow/config.toml path. Caller frees with g_free(). */
char *vox_config_default_path(void);

/* Parse/stringify position and palette names. */
bool        vox_position_parse(const char *name, VoxPosition *out);
const char *vox_position_name(VoxPosition pos);
bool        vox_palette_parse(const char *name, VoxPalette *out);
const char *vox_palette_name(VoxPalette pal);

#endif /* VOXGLOW_CONFIG_H */
