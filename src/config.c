/* Minimalist, leak-free TOML configuration reader for volly. */
#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef VOLLY_DEFAULT_POSITION
#define VOLLY_DEFAULT_POSITION "bottom-center"
#endif
#ifndef VOLLY_DEFAULT_PALETTE
#define VOLLY_DEFAULT_PALETTE "gemini"
#endif
#ifndef VOLLY_DEFAULT_LLM_URL
#define VOLLY_DEFAULT_LLM_URL "http://127.0.0.1:11434/v1/chat/completions"
#endif
#ifndef VOLLY_DEFAULT_LLM_MODEL
#define VOLLY_DEFAULT_LLM_MODEL "gemma4:e2b"
#endif
#ifndef VOLLY_DEFAULT_PREVIEW_MODEL
#define VOLLY_DEFAULT_PREVIEW_MODEL "small"
#endif

static const char *const kPositionNames[] = {
    [VOX_POS_BOTTOM_CENTER] = "bottom-center",
    [VOX_POS_BOTTOM_LEFT]   = "bottom-left",
    [VOX_POS_BOTTOM_RIGHT]  = "bottom-right",
    [VOX_POS_TOP_CENTER]    = "top-center",
    [VOX_POS_TOP_LEFT]      = "top-left",
    [VOX_POS_TOP_RIGHT]     = "top-right",
    [VOX_POS_CENTER]        = "center",
};

static const char *const kPaletteNames[] = {
    [VOX_PAL_GEMINI]  = "gemini",
    [VOX_PAL_MATUGEN] = "matugen",
    [VOX_PAL_AURORA]  = "aurora",
    [VOX_PAL_SUNSET]  = "sunset",
    [VOX_PAL_CUSTOM]  = "custom",
};

static const char *const kCleanupModeNames[] = {
    [VOX_CLEANUP_FAITHFUL] = "faithful",
    [VOX_CLEANUP_MINIMAL]  = "minimal",
    [VOX_CLEANUP_OFF]      = "off",
};

static const char *const kExpressiveNames[] = {
    [VOX_EXPR_CHAR] = "char",
    [VOX_EXPR_WORD] = "word",
    [VOX_EXPR_OFF]  = "off",
};

bool vox_position_parse(const char *name, VoxPosition *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < G_N_ELEMENTS(kPositionNames); i++) {
        if (g_ascii_strcasecmp(name, kPositionNames[i]) == 0) {
            *out = (VoxPosition)i;
            return true;
        }
    }
    return false;
}

const char *vox_position_name(VoxPosition pos) {
    if ((size_t)pos < G_N_ELEMENTS(kPositionNames)) {
        return kPositionNames[pos];
    }
    return "bottom-center";
}

bool vox_palette_parse(const char *name, VoxPalette *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < G_N_ELEMENTS(kPaletteNames); i++) {
        if (g_ascii_strcasecmp(name, kPaletteNames[i]) == 0) {
            *out = (VoxPalette)i;
            return true;
        }
    }
    return false;
}

const char *vox_palette_name(VoxPalette pal) {
    if ((size_t)pal < G_N_ELEMENTS(kPaletteNames)) {
        return kPaletteNames[pal];
    }
    return "gemini";
}

bool vox_cleanup_mode_parse(const char *name, VoxCleanupMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < G_N_ELEMENTS(kCleanupModeNames); i++) {
        if (g_ascii_strcasecmp(name, kCleanupModeNames[i]) == 0) {
            *out = (VoxCleanupMode)i;
            return true;
        }
    }
    return false;
}

const char *vox_cleanup_mode_name(VoxCleanupMode mode) {
    if ((size_t)mode < G_N_ELEMENTS(kCleanupModeNames)) {
        return kCleanupModeNames[mode];
    }
    return "faithful";
}

bool vox_expressive_parse(const char *name, VoxExpressiveMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < G_N_ELEMENTS(kExpressiveNames); i++) {
        if (g_ascii_strcasecmp(name, kExpressiveNames[i]) == 0) {
            *out = (VoxExpressiveMode)i;
            return true;
        }
    }
    return false;
}

const char *vox_expressive_name(VoxExpressiveMode mode) {
    if ((size_t)mode < G_N_ELEMENTS(kExpressiveNames)) {
        return kExpressiveNames[mode];
    }
    return "char";
}

char *vox_config_default_path(void) {
    const char *env = g_getenv("VOLLY_CONFIG");
    if (env && *env) return g_strdup(env);
    return g_build_filename(g_get_user_config_dir(), "volly", "config.toml", NULL);
}

/* Strip inline # comments outside double/single quotes and trim whitespace in-place. */
static char *strip_comment_and_trim(char *line) {
    bool in_double = false;
    bool in_single = false;
    for (char *p = line; *p; p++) {
        if (*p == '"' && !in_single && (p == line || p[-1] != '\\')) {
            in_double = !in_double;
        } else if (*p == '\'' && !in_double) {
            in_single = !in_single;
        } else if (*p == '#' && !in_double && !in_single) {
            *p = '\0';
            break;
        }
    }
    return g_strstrip(line);
}

/* Return a newly allocated unquoted copy of a TOML string literal (unescaping \n, \t, \", \\). */
static char *unquote_string(const char *raw) {
    size_t len = strlen(raw);
    if (len >= 2 && raw[0] == '\'' && raw[len - 1] == '\'') {
        return g_strndup(raw + 1, len - 2);
    }
    if (len >= 2 && raw[0] == '"' && raw[len - 1] == '"') {
        g_autoptr(GString) out = g_string_sized_new(len);
        for (size_t i = 1; i + 1 < len; i++) {
            if (raw[i] == '\\' && i + 2 < len) {
                char next = raw[++i];
                if (next == 'n')       g_string_append_c(out, '\n');
                else if (next == 't')  g_string_append_c(out, '\t');
                else if (next == '"')  g_string_append_c(out, '"');
                else if (next == '\\') g_string_append_c(out, '\\');
                else {
                    g_string_append_c(out, '\\');
                    g_string_append_c(out, next);
                }
            } else {
                g_string_append_c(out, raw[i]);
            }
        }
        return g_string_free(g_steal_pointer(&out), FALSE);
    }
    return g_strdup(raw);
}

/* Normalize a snippet trigger: UTF-8 lowercase, collapse spaces, strip outer punctuation. */
static void named_theme_free(gpointer ptr) {
    VoxNamedTheme *nt = (VoxNamedTheme *)ptr;
    if (!nt) return;
    for (size_t i = 0; i < VOX_MAX_CUSTOM_COLORS; i++) {
        g_free(nt->colors[i]);
    }
    g_free(nt);
}

static char *normalize_trigger(const char *raw) {
    if (!raw) return g_strdup("");
    g_autofree char *lower = g_utf8_strdown(raw, -1);
    g_autoptr(GString) out = g_string_new(NULL);
    bool prev_space = true;
    for (const char *p = lower; *p; p = g_utf8_next_char(p)) {
        gunichar ch = g_utf8_get_char(p);
        if (g_unichar_isspace(ch)) {
            if (!prev_space) {
                g_string_append_c(out, ' ');
                prev_space = true;
            }
        } else if (g_unichar_ispunct(ch)) {
            /* Ignore punctuation so "my email." and "my email!" both match "my email". */
            continue;
        } else {
            g_string_append_unichar(out, ch);
            prev_space = false;
        }
    }
    g_strstrip(out->str);
    return g_string_free(g_steal_pointer(&out), FALSE);
}

const char *vox_config_match_snippet(const VoxConfig *cfg, const char *spoken) {
    if (!cfg || !cfg->snippets || !spoken || !*spoken) return NULL;
    g_autofree char *norm = normalize_trigger(spoken);
    if (!*norm) return NULL;
    return (const char *)g_hash_table_lookup(cfg->snippets, norm);
}

/* Parse a simple TOML string array like `["foo", "bar"]` into a GPtrArray. */
static void parse_string_array(const char *val, GPtrArray *dest, size_t max_items) {
    const char *p = strchr(val, '[');
    if (!p) return;
    p++;
    while (*p && *p != ']' && dest->len < max_items) {
        while (*p && (isspace((unsigned char)*p) || *p == ',')) p++;
        if (*p == ']' || *p == '\0') break;
        char quote = (*p == '"' || *p == '\'') ? *p++ : '\0';
        const char *start = p;
        if (quote) {
            while (*p && *p != quote) {
                if (*p == '\\' && quote == '"' && p[1]) p++;
                p++;
            }
        } else {
            while (*p && *p != ',' && *p != ']' && !isspace((unsigned char)*p)) p++;
        }
        if (p > start) {
            g_ptr_array_add(dest, g_strndup(start, (size_t)(p - start)));
        }
        if (quote && *p == quote) p++;
    }
}

static void apply_kv(VoxConfig *cfg, const char *section, const char *key, const char *val) {
    if (g_strcmp0(section, "") == 0 || g_strcmp0(section, "hud") == 0) {
        if (g_strcmp0(key, "position") == 0) {
            g_autofree char *s = unquote_string(val);
            vox_position_parse(s, &cfg->position);
        } else if (g_strcmp0(key, "palette") == 0) {
            g_autofree char *s = unquote_string(val);
            vox_palette_parse(s, &cfg->palette);
        } else if (g_strcmp0(key, "glow_intensity") == 0) {
            cfg->glow_intensity = CLAMP(g_ascii_strtod(val, NULL), 0.0, 1.8);
        } else if (g_strcmp0(key, "edge_margin_px") == 0) {
            cfg->edge_margin_px = CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (g_strcmp0(key, "side_margin_px") == 0) {
            cfg->side_margin_px = CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (g_strcmp0(key, "auto_hide_secs") == 0) {
            cfg->auto_hide_secs = CLAMP(g_ascii_strtod(val, NULL), 1.0, 15.0);
        } else if (g_strcmp0(key, "double_tap_ms") == 0) {
            cfg->double_tap_ms = CLAMP((int)strtol(val, NULL, 10), 150, 900);
        } else if (g_strcmp0(key, "custom_colors") == 0) {
            g_autoptr(GPtrArray) tmp = g_ptr_array_new_with_free_func(g_free);
            parse_string_array(val, tmp, VOX_MAX_CUSTOM_COLORS);
            for (size_t i = 0; i < cfg->custom_color_count; i++) {
                g_clear_pointer(&cfg->custom_colors[i], g_free);
            }
            cfg->custom_color_count = tmp->len;
            for (size_t i = 0; i < tmp->len; i++) {
                cfg->custom_colors[i] = g_strdup((const char *)g_ptr_array_index(tmp, i));
            }
        }
    }

    if (g_strcmp0(section, "llm") == 0 || g_strcmp0(section, "postprocess") == 0) {
        if (g_strcmp0(key, "url") == 0) {
            g_free(cfg->llm_url);
            cfg->llm_url = unquote_string(val);
        } else if (g_strcmp0(key, "model") == 0) {
            g_free(cfg->llm_model);
            cfg->llm_model = unquote_string(val);
        } else if (g_strcmp0(key, "cleanup_mode") == 0) {
            g_autofree char *s = unquote_string(val);
            vox_cleanup_mode_parse(s, &cfg->cleanup_mode);
        } else if (g_strcmp0(key, "timeout_ms") == 0) {
            cfg->llm_timeout_ms = CLAMP((int)strtol(val, NULL, 10), 1000, 60000);
        } else if (g_strcmp0(key, "disable_thinking") == 0) {
            cfg->llm_disable_thinking = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "app_aware") == 0) {
            cfg->app_aware = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "vocabulary") == 0) {
            g_ptr_array_set_size(cfg->vocabulary, 0);
            parse_string_array(val, cfg->vocabulary, VOX_MAX_VOCAB_ITEMS);
        }
    }

    if (g_strcmp0(section, "audio") == 0) {
        if (g_strcmp0(key, "noise_gate_db") == 0) {
            cfg->audio_noise_gate_db = CLAMP(g_ascii_strtod(val, NULL), -70.0, -10.0);
        } else if (g_strcmp0(key, "ceiling_db") == 0) {
            cfg->audio_ceiling_db = CLAMP(g_ascii_strtod(val, NULL), -24.0, 0.0);
        } else if (g_strcmp0(key, "gain") == 0) {
            cfg->audio_gain = CLAMP(g_ascii_strtod(val, NULL), 0.2, 4.0);
        }
    }

    if (g_strcmp0(section, "asr") == 0) {
        if (g_strcmp0(key, "model") == 0) {
            g_free(cfg->asr_model);
            cfg->asr_model = unquote_string(val);
        } else if (g_strcmp0(key, "max_duration_secs") == 0) {
            cfg->asr_max_duration_secs = CLAMP((int)strtol(val, NULL, 10), 15, 3600);
        } else if (g_strcmp0(key, "threads") == 0) {
            cfg->asr_threads = CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (g_strcmp0(key, "use_gpu") == 0) {
            cfg->asr_use_gpu = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "on_demand_loading") == 0) {
            cfg->asr_on_demand_loading = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "restore_clipboard") == 0) {
            cfg->asr_restore_clipboard = (g_ascii_strcasecmp(val, "true") == 0);
        }
    }

    if (g_strcmp0(section, "preview") == 0) {
        if (g_strcmp0(key, "enabled") == 0) {
            cfg->preview_enabled = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "model") == 0) {
            g_free(cfg->preview_model);
            cfg->preview_model = unquote_string(val);
        } else if (g_strcmp0(key, "language") == 0) {
            g_free(cfg->preview_language);
            cfg->preview_language = unquote_string(val);
        } else if (g_strcmp0(key, "expressive_text") == 0) {
            g_autofree char *s = unquote_string(val);
            vox_expressive_parse(s, &cfg->preview_expressive);
        } else if (g_strcmp0(key, "interval_ms") == 0) {
            cfg->preview_interval_ms = CLAMP((int)strtol(val, NULL, 10), 250, 3000);
        } else if (g_strcmp0(key, "threads") == 0) {
            cfg->preview_threads = CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (g_strcmp0(key, "use_gpu") == 0) {
            cfg->preview_use_gpu = (g_ascii_strcasecmp(val, "true") == 0);
        }
    }

    if (g_strcmp0(section, "language") == 0) {
        if (g_strcmp0(key, "primary") == 0) {
            g_free(cfg->primary_language);
            cfg->primary_language = unquote_string(val);
        } else if (g_strcmp0(key, "secondary") == 0) {
            g_free(cfg->secondary_language);
            cfg->secondary_language = unquote_string(val);
        }
    }

    if (g_strcmp0(section, "themes") == 0) {
        g_autofree char *raw_name = unquote_string(key);
        char *name = g_utf8_strdown(raw_name, -1);
        g_strstrip(name);
        g_autoptr(GPtrArray) tmp = g_ptr_array_new_with_free_func(g_free);
        parse_string_array(val, tmp, VOX_MAX_CUSTOM_COLORS);
        if (*name && tmp->len > 0) {
            VoxNamedTheme *nt = g_new0(VoxNamedTheme, 1);
            nt->count = tmp->len;
            for (size_t i = 0; i < tmp->len; i++) {
                nt->colors[i] = g_strdup((const char *)g_ptr_array_index(tmp, i));
            }
            g_hash_table_replace(cfg->named_themes, name, nt);
        } else {
            g_free(name);
        }
    }

    if (g_strcmp0(section, "language.themes") == 0) {
        g_autofree char *raw_lang = unquote_string(key);
        g_autofree char *raw_thm  = unquote_string(val);
        char *lang = g_utf8_strdown(raw_lang, -1);
        char *thm  = g_utf8_strdown(raw_thm, -1);
        g_strstrip(lang);
        g_strstrip(thm);
        if (*lang && *thm) {
            g_hash_table_replace(cfg->lang_themes, lang, thm);
        } else {
            g_free(lang);
            g_free(thm);
        }
    }

    if (g_strcmp0(section, "history") == 0) {
        if (g_strcmp0(key, "ram_limit") == 0) {
            cfg->history_ram_limit = CLAMP((int)strtol(val, NULL, 10), 0, 10000);
        } else if (g_strcmp0(key, "disk_enabled") == 0) {
            cfg->history_disk_enabled = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "disk_limit") == 0) {
            cfg->history_disk_limit = CLAMP((int)strtol(val, NULL, 10), 0, 50000);
        }
    }

    if (g_strcmp0(section, "wake") == 0) {
        if (g_strcmp0(key, "enabled") == 0) {
            cfg->wake_enabled = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "model") == 0) {
            g_free(cfg->wake_model);
            cfg->wake_model = unquote_string(val);
        } else if (g_strcmp0(key, "threshold") == 0) {
            cfg->wake_threshold = CLAMP(g_ascii_strtod(val, NULL), 0.10, 0.99);
        } else if (g_strcmp0(key, "cooldown_ms") == 0) {
            cfg->wake_cooldown_ms = CLAMP((int)strtol(val, NULL, 10), 500, 10000);
        } else if (g_strcmp0(key, "auto_stop") == 0 || g_strcmp0(key, "auto_stop_enabled") == 0) {
            cfg->auto_stop_enabled = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "auto_stop_silence_ms") == 0) {
            cfg->auto_stop_silence_ms = CLAMP((int)strtol(val, NULL, 10), 400, 15000);
        } else if (g_strcmp0(key, "auto_stop_max_wait_ms") == 0) {
            cfg->auto_stop_max_wait_ms = CLAMP((int)strtol(val, NULL, 10), 1500, 30000);
        } else if (g_strcmp0(key, "auto_stop_on_toggle") == 0) {
            cfg->auto_stop_on_toggle = (g_ascii_strcasecmp(val, "true") == 0);
        }
    }

    if (g_strcmp0(section, "commands") == 0) {
        if (g_strcmp0(key, "enabled") == 0) {
            cfg->commands_enabled = (g_ascii_strcasecmp(val, "true") == 0);
        } else if (g_strcmp0(key, "trailing_send") == 0) {
            cfg->commands_trailing_send = (g_ascii_strcasecmp(val, "true") == 0);
        }
    }

    if (g_strcmp0(section, "snippets") == 0) {
        g_autofree char *raw_key = unquote_string(key);
        char *norm_key = normalize_trigger(raw_key);
        char *expanded = unquote_string(val);
        if (*norm_key && *expanded) {
            g_hash_table_replace(cfg->snippets, norm_key, expanded);
        } else {
            g_free(norm_key);
            g_free(expanded);
        }
    }
}

void vox_config_clear(VoxConfig *cfg) {
    if (!cfg) return;
    for (size_t i = 0; i < VOX_MAX_CUSTOM_COLORS; i++) {
        g_clear_pointer(&cfg->custom_colors[i], g_free);
    }
    cfg->custom_color_count = 0;
    g_clear_pointer(&cfg->llm_url, g_free);
    g_clear_pointer(&cfg->llm_model, g_free);
    g_clear_pointer(&cfg->asr_model, g_free);
    g_clear_pointer(&cfg->preview_model, g_free);
    g_clear_pointer(&cfg->preview_language, g_free);
    g_clear_pointer(&cfg->primary_language, g_free);
    g_clear_pointer(&cfg->secondary_language, g_free);
    g_clear_pointer(&cfg->wake_model, g_free);
    g_clear_pointer(&cfg->named_themes, g_hash_table_unref);
    g_clear_pointer(&cfg->lang_themes, g_hash_table_unref);
    g_clear_pointer(&cfg->vocabulary, g_ptr_array_unref);
    g_clear_pointer(&cfg->snippets, g_hash_table_unref);
}

void vox_config_load(
    VoxConfig  *cfg,
    const char *config_path,
    const char *position_override,
    const char *palette_override
) {
    vox_config_clear(cfg);
    *cfg = (VoxConfig){
        .position             = VOX_POS_BOTTOM_CENTER,
        .palette              = VOX_PAL_GEMINI,
        .cleanup_mode         = VOX_CLEANUP_FAITHFUL,
        .preview_expressive   = VOX_EXPR_CHAR,
        .glow_intensity       = 1.0,
        .edge_margin_px       = 26,
        .side_margin_px       = 28,
        .auto_hide_secs       = 4.0,
        .double_tap_ms        = 420,
        .app_aware            = true,
        .llm_url              = g_strdup(VOLLY_DEFAULT_LLM_URL),
        .llm_model            = g_strdup(VOLLY_DEFAULT_LLM_MODEL),
        .llm_timeout_ms       = 15000,
        .llm_disable_thinking = true,
        .audio_noise_gate_db   = -32.0,
        .audio_ceiling_db      = -8.0,
        .audio_gain            = 1.0,
        .asr_model             = g_strdup("large-v3-turbo"),
        .asr_max_duration_secs = 600,
        .asr_threads           = 0,
        .asr_use_gpu           = true,
        .asr_on_demand_loading = false,
        .asr_restore_clipboard = true,
        .preview_enabled       = true,
        .preview_model        = g_strdup(VOLLY_DEFAULT_PREVIEW_MODEL),
        .preview_language     = g_strdup("auto"),
        .preview_interval_ms  = 550,
        .preview_threads      = 0,
        .preview_use_gpu      = true,
        .primary_language     = g_strdup("en"),
        .secondary_language   = g_strdup("tr"),
        .named_themes         = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, named_theme_free),
        .lang_themes          = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
        .history_ram_limit    = 20,
        .history_disk_enabled = false,
        .history_disk_limit   = 100,
        .wake_enabled           = false,
        .wake_model             = g_strdup("hey_volly"),
        .wake_threshold         = 0.60,
        .wake_cooldown_ms       = 2000,
        .auto_stop_enabled      = true,
        .auto_stop_silence_ms   = 3200,
        .auto_stop_max_wait_ms  = 8000,
        .auto_stop_on_toggle    = false,
        .commands_enabled       = false,
        .commands_trailing_send = true,
        .vocabulary           = g_ptr_array_new_with_free_func(g_free),
        .snippets             = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free),
    };
    vox_position_parse(VOLLY_DEFAULT_POSITION, &cfg->position);
    vox_palette_parse(VOLLY_DEFAULT_PALETTE, &cfg->palette);

    g_autofree char *contents = NULL;
    if (config_path && g_file_get_contents(config_path, &contents, NULL, NULL)) {
        g_auto(GStrv) lines = g_strsplit(contents, "\n", -1);
        char section[64] = "";
        for (size_t i = 0; lines && lines[i]; i++) {
            char *line = strip_comment_and_trim(lines[i]);
            if (*line == '\0') continue;

            if (line[0] == '[') {
                char *end = strchr(line, ']');
                if (end) {
                    *end = '\0';
                    g_strlcpy(section, g_strstrip(line + 1), sizeof(section));
                }
                continue;
            }

            /* Find first '=' outside quotes so quoted snippet keys can contain spaces. */
            bool in_q = false;
            char qch = '\0';
            char *eq = NULL;
            for (char *p = line; *p; p++) {
                if (!in_q && (*p == '"' || *p == '\'')) {
                    in_q = true;
                    qch = *p;
                } else if (in_q && *p == qch && (p == line || p[-1] != '\\')) {
                    in_q = false;
                } else if (!in_q && *p == '=') {
                    eq = p;
                    break;
                }
            }
            if (!eq) continue;
            *eq = '\0';
            char *key = g_strstrip(line);
            char *val = g_strstrip(eq + 1);
            apply_kv(cfg, section, key, val);
        }
    }

    /* Environment overrides */
    const char *env_pos = g_getenv("VOLLY_POSITION");
    if (env_pos && *env_pos) vox_position_parse(env_pos, &cfg->position);

    const char *env_pal = g_getenv("VOLLY_PALETTE");
    if (env_pal && *env_pal) vox_palette_parse(env_pal, &cfg->palette);

    const char *env_mode = g_getenv("VOLLY_CLEANUP_MODE");
    if (env_mode && *env_mode) vox_cleanup_mode_parse(env_mode, &cfg->cleanup_mode);

    const char *env_url = g_getenv("VOLLY_OLLAMA_URL");
    if (env_url && *env_url) {
        g_free(cfg->llm_url);
        cfg->llm_url = g_strdup(env_url);
    }

    const char *env_model = g_getenv("VOLLY_OLLAMA_MODEL");
    if (env_model && *env_model) {
        g_free(cfg->llm_model);
        cfg->llm_model = g_strdup(env_model);
    }

    const char *env_dt = g_getenv("VOLLY_DOUBLE_TAP_MS");
    if (env_dt && *env_dt) {
        cfg->double_tap_ms = CLAMP((int)strtol(env_dt, NULL, 10), 150, 900);
    }

    const char *env_prev_model = g_getenv("VOLLY_PREVIEW_MODEL");
    if (env_prev_model && *env_prev_model) {
        g_free(cfg->preview_model);
        cfg->preview_model = g_strdup(env_prev_model);
    }

    const char *env_prev_en = g_getenv("VOLLY_PREVIEW_ENABLED");
    if (env_prev_en && *env_prev_en) {
        cfg->preview_enabled = (g_ascii_strcasecmp(env_prev_en, "true") == 0 ||
                                strcmp(env_prev_en, "1") == 0);
    }

    const char *env_gate = g_getenv("VOLLY_NOISE_GATE_DB");
    if (env_gate && *env_gate) {
        cfg->audio_noise_gate_db = CLAMP(g_ascii_strtod(env_gate, NULL), -70.0, -10.0);
    }

    /* Explicit CLI flag overrides win last */
    if (position_override) vox_position_parse(position_override, &cfg->position);
    if (palette_override) vox_palette_parse(palette_override, &cfg->palette);
}
