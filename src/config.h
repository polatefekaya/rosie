/* Compatibility bridge to pure-C17 core/rosie_config.h (zero GLib in core!). */
#ifndef ROSIE_CONFIG_H
#define ROSIE_CONFIG_H

#include "core/rosie_config.h"

#define VOX_MAX_CUSTOM_COLORS ROSIE_MAX_CUSTOM_COLORS
#define VOX_MAX_VOCAB_ITEMS   ROSIE_MAX_VOCAB_ITEMS

#define VOX_POS_BOTTOM_CENTER ROSIE_POS_BOTTOM_CENTER
#define VOX_POS_BOTTOM_LEFT   ROSIE_POS_BOTTOM_LEFT
#define VOX_POS_BOTTOM_RIGHT  ROSIE_POS_BOTTOM_RIGHT
#define VOX_POS_TOP_CENTER    ROSIE_POS_TOP_CENTER
#define VOX_POS_TOP_LEFT      ROSIE_POS_TOP_LEFT
#define VOX_POS_TOP_RIGHT     ROSIE_POS_TOP_RIGHT
#define VOX_POS_CENTER        ROSIE_POS_CENTER

#define VOX_PAL_ROSE          ROSIE_PAL_ROSE
#define VOX_PAL_GEMINI        ROSIE_PAL_GEMINI
#define VOX_PAL_MATUGEN       ROSIE_PAL_MATUGEN
#define VOX_PAL_AURORA        ROSIE_PAL_AURORA
#define VOX_PAL_SUNSET        ROSIE_PAL_SUNSET
#define VOX_PAL_CUSTOM        ROSIE_PAL_CUSTOM

#define VOX_CLEANUP_FAITHFUL  ROSIE_CLEANUP_FAITHFUL
#define VOX_CLEANUP_MINIMAL   ROSIE_CLEANUP_MINIMAL
#define VOX_CLEANUP_OFF       ROSIE_CLEANUP_OFF
#define VOX_CLEANUP_POLISHED  ROSIE_CLEANUP_POLISHED

#define VOX_EXPR_CHAR         ROSIE_EXPR_CHAR
#define VOX_EXPR_WORD         ROSIE_EXPR_WORD
#define VOX_EXPR_OFF          ROSIE_EXPR_OFF

#define VOX_MASCOT_HUD_OFF       ROSIE_MASCOT_HUD_OFF
#define VOX_MASCOT_HUD_PLAYFUL   ROSIE_MASCOT_HUD_PLAYFUL
#define VOX_MASCOT_HUD_CALM      ROSIE_MASCOT_HUD_CALM
#define VOX_MASCOT_COLOR_THEME   ROSIE_MASCOT_COLOR_THEME
#define VOX_MASCOT_COLOR_ROSE    ROSIE_MASCOT_COLOR_ROSE
#define VOX_MASCOT_COLOR_INK     ROSIE_MASCOT_COLOR_INK

typedef RosiePosition        VoxPosition;
typedef RosiePalette         VoxPalette;
typedef RosieCleanupMode     VoxCleanupMode;
typedef RosieExpressiveMode  VoxExpressiveMode;
typedef RosieMascotHudMode   VoxMascotHudMode;
typedef RosieMascotColorMode VoxMascotColorMode;
typedef RosieNamedTheme      VoxNamedTheme;
typedef RosieConfig          VoxConfig;

#define vox_config_load          rosie_config_load
#define vox_config_clear         rosie_config_clear
#define vox_config_clone         rosie_config_clone
#define vox_config_default_path  rosie_config_default_path
#define vox_config_match_snippet rosie_config_match_snippet
#define vox_position_parse       rosie_position_parse
#define vox_position_name        rosie_position_name
#define vox_palette_parse        rosie_palette_parse
#define vox_palette_name         rosie_palette_name
#define vox_cleanup_mode_parse   rosie_cleanup_mode_parse
#define vox_cleanup_mode_name    rosie_cleanup_mode_name
#define vox_expressive_parse     rosie_expressive_parse
#define vox_expressive_name      rosie_expressive_name
#define vox_mascot_hud_parse     rosie_mascot_hud_parse
#define vox_mascot_hud_name      rosie_mascot_hud_name
#define vox_mascot_color_parse   rosie_mascot_color_parse
#define vox_mascot_color_name    rosie_mascot_color_name

#endif /* ROSIE_CONFIG_H */
