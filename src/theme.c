/* Material 3 dynamic color loader and borderless GTK4 CSS builder. */
#include "theme.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

char *vox_theme_colors_path(void) {
    const char *env = g_getenv("VOXGLOW_COLORS_CONF");
    if (env && *env) return g_strdup(env);
    return g_build_filename(g_get_user_config_dir(), "hypr", "colors.conf", NULL);
}

bool vox_rgb_parse_hex(const char *hex, VoxRgb *out) {
    if (!hex || !out) return false;
    if (*hex == '#') hex++;
    if (strlen(hex) < 6) return false;

    char buf[7];
    memcpy(buf, hex, 6);
    buf[6] = '\0';
    char *end = NULL;
    unsigned long val = strtoul(buf, &end, 16);
    if (!end || *end != '\0') return false;

    out->r = (double)((val >> 16) & 0xFF) / 255.0;
    out->g = (double)((val >> 8) & 0xFF) / 255.0;
    out->b = (double)(val & 0xFF) / 255.0;
    return true;
}

static void set_token(VoxRgb *rgb, char hex_out[8], const char *hex) {
    vox_rgb_parse_hex(hex, rgb);
    if (hex_out) {
        snprintf(hex_out, 8, "#%.6s", (*hex == '#') ? hex + 1 : hex);
    }
}

void vox_theme_load(VoxTheme *t, const char *colors_conf_path) {
    /* Material 3 dark defaults (used when Matugen is not installed). */
    set_token(&t->surface_container_high,    NULL,                      "#222928");
    set_token(&t->surface_container_highest, NULL,                      "#2d3433");
    set_token(&t->on_surface,                t->hex_on_surface,         "#e1e8e5");
    set_token(&t->on_surface_variant,        t->hex_on_surface_variant, "#bcc7c4");
    set_token(&t->primary,                   t->hex_primary,            "#82d5ca");
    set_token(&t->primary_container,         NULL,                      "#005049");
    set_token(&t->on_primary_container,      NULL,                      "#9ef2e6");
    set_token(&t->secondary,                 NULL,                      "#b1ccc7");
    set_token(&t->tertiary,                  NULL,                      "#aec9e6");
    set_token(&t->tertiary_container,        NULL,                      "#2e4961");
    set_token(&t->on_tertiary_container,     t->hex_on_tertiary_container, "#cde5ff");
    set_token(&t->error,                     t->hex_error,              "#ffb4ab");
    set_token(&t->error_container,           NULL,                      "#93000a");
    set_token(&t->on_error_container,        t->hex_on_error_container, "#ffdad6");

    g_autofree char *contents = NULL;
    if (!colors_conf_path || !g_file_get_contents(colors_conf_path, &contents, NULL, NULL)) {
        return;
    }

    /* Parse Matugen lines of the form: $primary = rgba(82d5caff) */
    g_auto(GStrv) lines = g_strsplit(contents, "\n", -1);
    for (size_t i = 0; lines && lines[i]; i++) {
        char *line = g_strstrip(lines[i]);
        if (line[0] != '$') continue;
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *name = g_strstrip(line + 1);
        char *rgba = strstr(eq + 1, "rgba(");
        if (!rgba) continue;
        rgba += 5;
        if (strlen(rgba) < 6) continue;

        char hex[8];
        snprintf(hex, sizeof(hex), "#%.6s", rgba);

        if      (g_strcmp0(name, "surface_container_high") == 0)    set_token(&t->surface_container_high, NULL, hex);
        else if (g_strcmp0(name, "surface_container_highest") == 0) set_token(&t->surface_container_highest, NULL, hex);
        else if (g_strcmp0(name, "on_surface") == 0)                set_token(&t->on_surface, t->hex_on_surface, hex);
        else if (g_strcmp0(name, "on_surface_variant") == 0)        set_token(&t->on_surface_variant, t->hex_on_surface_variant, hex);
        else if (g_strcmp0(name, "primary") == 0)                   set_token(&t->primary, t->hex_primary, hex);
        else if (g_strcmp0(name, "primary_container") == 0)         set_token(&t->primary_container, NULL, hex);
        else if (g_strcmp0(name, "on_primary_container") == 0)      set_token(&t->on_primary_container, NULL, hex);
        else if (g_strcmp0(name, "secondary") == 0)                 set_token(&t->secondary, NULL, hex);
        else if (g_strcmp0(name, "tertiary") == 0)                  set_token(&t->tertiary, NULL, hex);
        else if (g_strcmp0(name, "tertiary_container") == 0)        set_token(&t->tertiary_container, NULL, hex);
        else if (g_strcmp0(name, "on_tertiary_container") == 0)     set_token(&t->on_tertiary_container, t->hex_on_tertiary_container, hex);
        else if (g_strcmp0(name, "error") == 0)                     set_token(&t->error, t->hex_error, hex);
        else if (g_strcmp0(name, "error_container") == 0)           set_token(&t->error_container, NULL, hex);
        else if (g_strcmp0(name, "on_error_container") == 0)        set_token(&t->on_error_container, t->hex_on_error_container, hex);
    }
}

char *vox_theme_build_css(const VoxTheme *t) {
    /* Pure borderless Material 3 tonal surfaces + humanist sans-serif typography. */
    const char *sans = "\"Adwaita Sans\", \"Fira Sans\", \"Noto Sans\", sans-serif";
    return g_strdup_printf(
        "window { background-color: transparent; }\n"
        ".hud-shell {\n"
        "  background-color: rgba(%d, %d, %d, 0.92);\n"
        "  border: none;\n"
        "  border-radius: 999px;\n"
        "  padding: 10px 18px 10px 14px;\n"
        "  box-shadow: 0 8px 24px rgba(0, 0, 0, 0.28);\n"
        "  transition: background-color 260ms ease, border-radius 260ms ease;\n"
        "}\n"
        ".hud-shell.paused { border-radius: 999px; padding: 10px 18px 10px 14px; }\n"
        ".hud-shell.warning {\n"
        "  background-color: rgba(%d, %d, %d, 0.94);\n"
        "  border-radius: 24px;\n"
        "  padding: 12px 18px 10px 18px;\n"
        "}\n"
        ".hud-timer {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 14px;\n"
        "  font-weight: 500;\n"
        "  font-feature-settings: \"tnum\";\n"
        "  letter-spacing: 0.1px;\n"
        "}\n"
        ".hud-timer.warn-near { color: %s; font-weight: 600; }\n"
        ".hud-status {\n"
        "  color: %s;\n"
        "  font-family: %s;\n"
        "  font-size: 14px;\n"
        "  font-weight: 500;\n"
        "}\n"
        ".hud-status.transcribing { color: %s; }\n"
        ".hud-status.done { color: %s; font-size: 13px; font-weight: 600; }\n"
        ".hud-status.warning { color: %s; font-weight: 600; }\n"
        ".hud-chip {\n"
        "  color: %s;\n"
        "  background-color: rgba(%d, %d, %d, 0.88);\n"
        "  border: none;\n"
        "  border-radius: 999px;\n"
        "  padding: 3px 10px;\n"
        "  font-family: %s;\n"
        "  font-size: 11px;\n"
        "  font-weight: 500;\n"
        "}\n"
        ".hud-caption {\n"
        "  color: #f6f8f7;\n"
        "  background-color: transparent;\n"
        "  border: none;\n"
        "  font-family: %s;\n"
        "  font-size: 19px;\n"
        "  font-weight: 500;\n"
        "  letter-spacing: 0.1px;\n"
        "  padding: 2px 12px;\n"
        "  text-shadow: 0 2px 16px rgba(0, 0, 0, 0.95), 0 0 30px rgba(0, 0, 0, 0.82), 0 1px 4px rgba(0, 0, 0, 0.98);\n"
        "  transition: opacity 180ms ease;\n"
        "}\n"
        ".hud-caption.preview-live { opacity: 0.94; }\n"
        ".hud-caption.preview-settling { opacity: 0.72; }\n"
        ".hud-caption.preview-streaming { opacity: 1.0; }\n"
        ".hud-warning-banner {\n"
        "  color: %s;\n"
        "  background-color: rgba(%d, %d, %d, 0.88);\n"
        "  border: none;\n"
        "  border-radius: 14px;\n"
        "  padding: 6px 12px;\n"
        "  font-family: %s;\n"
        "  font-size: 13px;\n"
        "  font-weight: 500;\n"
        "  margin-top: 8px;\n"
        "}\n"
        ".hud-shell.warning .hud-warning-banner {\n"
        "  background-color: transparent;\n"
        "  padding: 0;\n"
        "  margin-top: 4px;\n"
        "}\n",
        (int)(t->surface_container_high.r * 255),
        (int)(t->surface_container_high.g * 255),
        (int)(t->surface_container_high.b * 255),
        (int)(t->error_container.r * 255),
        (int)(t->error_container.g * 255),
        (int)(t->error_container.b * 255),
        t->hex_on_surface, sans,
        t->hex_error,
        t->hex_on_surface, sans,
        t->hex_on_tertiary_container,
        t->hex_primary,
        t->hex_on_error_container,
        t->hex_on_surface_variant,
        (int)(t->surface_container_highest.r * 255),
        (int)(t->surface_container_highest.g * 255),
        (int)(t->surface_container_highest.b * 255),
        sans,
        sans,
        t->hex_on_error_container,
        (int)(t->error_container.r * 255),
        (int)(t->error_container.g * 255),
        (int)(t->error_container.b * 255),
        sans
    );
}
