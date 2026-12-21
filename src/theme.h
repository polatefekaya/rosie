/* Material 3 dynamic color tokens (Matugen + dark fallback) and GTK4 CSS builder. */
#ifndef VOXGLOW_THEME_H
#define VOXGLOW_THEME_H

#include <stdbool.h>

typedef struct {
    double r;
    double g;
    double b;
} VoxRgb;

typedef struct {
    VoxRgb surface_container_high;
    VoxRgb surface_container_highest;
    VoxRgb on_surface;
    VoxRgb on_surface_variant;
    VoxRgb primary;
    VoxRgb primary_container;
    VoxRgb on_primary_container;
    VoxRgb secondary;
    VoxRgb tertiary;
    VoxRgb tertiary_container;
    VoxRgb on_tertiary_container;
    VoxRgb error;
    VoxRgb error_container;
    VoxRgb on_error_container;

    /* Hex strings kept alongside normalized RGB for crisp CSS generation. */
    char hex_on_surface[8];
    char hex_on_surface_variant[8];
    char hex_primary[8];
    char hex_on_tertiary_container[8];
    char hex_error[8];
    char hex_on_error_container[8];
} VoxTheme;

/* Resolve Matugen colors.conf path. Caller frees with g_free(). */
char *vox_theme_colors_path(void);

/* Parse a "#rrggbb" or "rrggbbaa" hex string into normalized 0..1 RGB. */
bool vox_rgb_parse_hex(const char *hex, VoxRgb *out);

/* Load Matugen Material 3 tokens from path (falling back to dark M3 defaults). */
void vox_theme_load(VoxTheme *theme, const char *colors_conf_path);

/* Build borderless humanist-sans GTK4 CSS. Caller frees with g_free(). */
char *vox_theme_build_css(const VoxTheme *theme);

#endif /* VOXGLOW_THEME_H */
