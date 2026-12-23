/* Compatibility bridge to pure-C17 core/volly_config.h (zero GLib in core!). */
#ifndef VOLLY_CONFIG_H
#define VOLLY_CONFIG_H

#include "core/volly_config.h"

#define VOX_MAX_CUSTOM_COLORS VOLLY_MAX_CUSTOM_COLORS
#define VOX_MAX_VOCAB_ITEMS   VOLLY_MAX_VOCAB_ITEMS

#define VOX_POS_BOTTOM_CENTER VOLLY_POS_BOTTOM_CENTER
#define VOX_POS_BOTTOM_LEFT   VOLLY_POS_BOTTOM_LEFT
#define VOX_POS_BOTTOM_RIGHT  VOLLY_POS_BOTTOM_RIGHT
#define VOX_POS_TOP_CENTER    VOLLY_POS_TOP_CENTER
#define VOX_POS_TOP_LEFT      VOLLY_POS_TOP_LEFT
#define VOX_POS_TOP_RIGHT     VOLLY_POS_TOP_RIGHT
#define VOX_POS_CENTER        VOLLY_POS_CENTER

#define VOX_PAL_ROSE          VOLLY_PAL_ROSE
#define VOX_PAL_GEMINI        VOLLY_PAL_GEMINI
#define VOX_PAL_MATUGEN       VOLLY_PAL_MATUGEN
#define VOX_PAL_AURORA        VOLLY_PAL_AURORA
#define VOX_PAL_SUNSET        VOLLY_PAL_SUNSET
#define VOX_PAL_CUSTOM        VOLLY_PAL_CUSTOM

#define VOX_CLEANUP_FAITHFUL  VOLLY_CLEANUP_FAITHFUL
#define VOX_CLEANUP_MINIMAL   VOLLY_CLEANUP_MINIMAL
#define VOX_CLEANUP_OFF       VOLLY_CLEANUP_OFF
#define VOX_CLEANUP_POLISHED  VOLLY_CLEANUP_POLISHED

#define VOX_EXPR_CHAR         VOLLY_EXPR_CHAR
#define VOX_EXPR_WORD         VOLLY_EXPR_WORD
#define VOX_EXPR_OFF          VOLLY_EXPR_OFF

#define VOX_MASCOT_HUD_OFF       VOLLY_MASCOT_HUD_OFF
#define VOX_MASCOT_HUD_PLAYFUL   VOLLY_MASCOT_HUD_PLAYFUL
#define VOX_MASCOT_HUD_CALM      VOLLY_MASCOT_HUD_CALM
#define VOX_MASCOT_COLOR_THEME   VOLLY_MASCOT_COLOR_THEME
#define VOX_MASCOT_COLOR_ROSE    VOLLY_MASCOT_COLOR_ROSE
#define VOX_MASCOT_COLOR_INK     VOLLY_MASCOT_COLOR_INK

typedef VollyPosition        VoxPosition;
typedef VollyPalette         VoxPalette;
typedef VollyCleanupMode     VoxCleanupMode;
typedef VollyExpressiveMode  VoxExpressiveMode;
typedef VollyMascotHudMode   VoxMascotHudMode;
typedef VollyMascotColorMode VoxMascotColorMode;
typedef VollyNamedTheme      VoxNamedTheme;
typedef VollyConfig          VoxConfig;

#define vox_config_load          volly_config_load
#define vox_config_clear         volly_config_clear
#define vox_config_default_path  volly_config_default_path
#define vox_config_match_snippet volly_config_match_snippet
#define vox_position_parse       volly_position_parse
#define vox_position_name        volly_position_name
#define vox_palette_parse        volly_palette_parse
#define vox_palette_name         volly_palette_name
#define vox_cleanup_mode_parse   volly_cleanup_mode_parse
#define vox_cleanup_mode_name    volly_cleanup_mode_name
#define vox_expressive_parse     volly_expressive_parse
#define vox_expressive_name      volly_expressive_name
#define vox_mascot_hud_parse     volly_mascot_hud_parse
#define vox_mascot_hud_name      volly_mascot_hud_name
#define vox_mascot_color_parse   volly_mascot_color_parse
#define vox_mascot_color_name    volly_mascot_color_name

#endif /* VOLLY_CONFIG_H */
