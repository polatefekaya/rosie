/* Pure C17 minimalist, leak-free TOML configuration reader for Volly (zero GLib). */
#include "volly_config.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef VOLLY_DEFAULT_POSITION
#define VOLLY_DEFAULT_POSITION "bottom-center"
#endif
#ifndef VOLLY_DEFAULT_PALETTE
#define VOLLY_DEFAULT_PALETTE "rose"
#endif
#ifndef VOLLY_DEFAULT_LLM_URL
#define VOLLY_DEFAULT_LLM_URL "http://127.0.0.1:11434/v1/chat/completions"
#endif
#ifndef VOLLY_DEFAULT_LLM_MODEL
#define VOLLY_DEFAULT_LLM_MODEL "gemma4:e4b"
#endif
#ifndef VOLLY_DEFAULT_PREVIEW_MODEL
#define VOLLY_DEFAULT_PREVIEW_MODEL "small"
#endif

static const char *const kPositionNames[] = {
    [VOLLY_POS_BOTTOM_CENTER] = "bottom-center",
    [VOLLY_POS_BOTTOM_LEFT]   = "bottom-left",
    [VOLLY_POS_BOTTOM_RIGHT]  = "bottom-right",
    [VOLLY_POS_TOP_CENTER]    = "top-center",
    [VOLLY_POS_TOP_LEFT]      = "top-left",
    [VOLLY_POS_TOP_RIGHT]     = "top-right",
    [VOLLY_POS_CENTER]        = "center",
};

static const char *const kPaletteNames[] = {
    [VOLLY_PAL_ROSE]    = "rose",
    [VOLLY_PAL_GEMINI]  = "gemini",
    [VOLLY_PAL_MATUGEN] = "matugen",
    [VOLLY_PAL_AURORA]  = "aurora",
    [VOLLY_PAL_SUNSET]  = "sunset",
    [VOLLY_PAL_CUSTOM]  = "custom",
};

static const char *const kCleanupModeNames[] = {
    [VOLLY_CLEANUP_FAITHFUL] = "faithful",
    [VOLLY_CLEANUP_MINIMAL]  = "minimal",
    [VOLLY_CLEANUP_OFF]      = "off",
    [VOLLY_CLEANUP_POLISHED] = "polished",
};

static const char *const kExpressiveNames[] = {
    [VOLLY_EXPR_CHAR] = "char",
    [VOLLY_EXPR_WORD] = "word",
    [VOLLY_EXPR_OFF]  = "off",
};

static const char *const kNetCodecNames[] = {
    [VOLLY_NET_CODEC_AUTO]  = "auto",
    [VOLLY_NET_CODEC_PCM16] = "pcm16",
    [VOLLY_NET_CODEC_OPUS]  = "opus",
};

bool volly_position_parse(const char *name, VollyPosition *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kPositionNames); i++) {
        if (volly_str_ieq(name, kPositionNames[i])) {
            *out = (VollyPosition)i;
            return true;
        }
    }
    return false;
}

const char *volly_position_name(VollyPosition pos) {
    return ((size_t)pos < VOLLY_ARRAY_LEN(kPositionNames)) ? kPositionNames[pos] : "bottom-center";
}

bool volly_palette_parse(const char *name, VollyPalette *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kPaletteNames); i++) {
        if (volly_str_ieq(name, kPaletteNames[i])) {
            *out = (VollyPalette)i;
            return true;
        }
    }
    return false;
}

const char *volly_palette_name(VollyPalette pal) {
    return ((size_t)pal < VOLLY_ARRAY_LEN(kPaletteNames)) ? kPaletteNames[pal] : "gemini";
}

bool volly_cleanup_mode_parse(const char *name, VollyCleanupMode *out) {
    if (!name || !out) return false;
    if (volly_str_ieq(name, "strict")) {
        *out = VOLLY_CLEANUP_POLISHED;
        return true;
    }
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kCleanupModeNames); i++) {
        if (volly_str_ieq(name, kCleanupModeNames[i])) {
            *out = (VollyCleanupMode)i;
            return true;
        }
    }
    return false;
}

const char *volly_cleanup_mode_name(VollyCleanupMode mode) {
    return ((size_t)mode < VOLLY_ARRAY_LEN(kCleanupModeNames)) ? kCleanupModeNames[mode] : "faithful";
}

bool volly_expressive_parse(const char *name, VollyExpressiveMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kExpressiveNames); i++) {
        if (volly_str_ieq(name, kExpressiveNames[i])) {
            *out = (VollyExpressiveMode)i;
            return true;
        }
    }
    return false;
}

const char *volly_expressive_name(VollyExpressiveMode mode) {
    return ((size_t)mode < VOLLY_ARRAY_LEN(kExpressiveNames)) ? kExpressiveNames[mode] : "char";
}

bool volly_net_codec_parse(const char *name, VollyNetCodec *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kNetCodecNames); i++) {
        if (volly_str_ieq(name, kNetCodecNames[i])) {
            *out = (VollyNetCodec)i;
            return true;
        }
    }
    return false;
}

const char *volly_net_codec_name(VollyNetCodec codec) {
    return ((size_t)codec < VOLLY_ARRAY_LEN(kNetCodecNames)) ? kNetCodecNames[codec] : "auto";
}

static const char *const kMascotHudNames[]   = { "off", "playful", "calm" };
static const char *const kMascotColorNames[] = { "theme", "rose", "ink" };

bool volly_mascot_hud_parse(const char *name, VollyMascotHudMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kMascotHudNames); i++) {
        if (volly_str_ieq(name, kMascotHudNames[i])) {
            *out = (VollyMascotHudMode)i;
            return true;
        }
    }
    return false;
}

const char *volly_mascot_hud_name(VollyMascotHudMode mode) {
    return ((size_t)mode < VOLLY_ARRAY_LEN(kMascotHudNames)) ? kMascotHudNames[mode] : "off";
}

bool volly_mascot_color_parse(const char *name, VollyMascotColorMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(kMascotColorNames); i++) {
        if (volly_str_ieq(name, kMascotColorNames[i])) {
            *out = (VollyMascotColorMode)i;
            return true;
        }
    }
    return false;
}

const char *volly_mascot_color_name(VollyMascotColorMode mode) {
    return ((size_t)mode < VOLLY_ARRAY_LEN(kMascotColorNames)) ? kMascotColorNames[mode] : "theme";
}

double volly_expressive_px(double u, double min_px, double max_px, double curve) {
    double lo = VOLLY_CLAMP(min_px, 10.0, 26.0);
    double hi = VOLLY_CLAMP(max_px, lo + 2.0, 48.0);
    double cv = VOLLY_CLAMP(curve, 0.4, 2.0);
    double c  = VOLLY_CLAMP(u, 0.0, 1.0);
    double base_s = 0.55 * (log1p(2.5 * c) / log1p(2.5)) + 0.45 * pow(c, 1.35);
    double shaped = pow(VOLLY_CLAMP(base_s, 0.0, 1.0), cv);
    return lo + (hi - lo) * shaped;
}

int volly_expressive_weight(double u, double curve) {
    double cv = VOLLY_CLAMP(curve, 0.4, 2.0);
    double c  = pow(VOLLY_CLAMP(u, 0.0, 1.0), 0.70 + 0.30 * cv);
    if (c >= 0.85) return 800;
    if (c >= 0.68) return 700;
    if (c >= 0.52) return 600;
    if (c >= 0.22) return 500;
    return 400;
}

char *volly_config_default_path(void) {
    const char *env = volly_env("VOLLY_CONFIG");
    if (env && *env) return volly_strdup(env);
    char *cfg_dir = volly_user_config_dir();
    char *path = volly_fs_join3(cfg_dir, "volly", "config.toml");
    free(cfg_dir);
    return path;
}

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
    return volly_str_trim_inplace(line);
}

static char *unquote_string(const char *raw) {
    size_t len = strlen(raw);
    if (len >= 2 && raw[0] == '\'' && raw[len - 1] == '\'') {
        return volly_strndup(raw + 1, len - 2);
    }
    if (len >= 2 && raw[0] == '"' && raw[len - 1] == '"') {
        VollyStr out;
        volly_str_init(&out, len);
        for (size_t i = 1; i + 1 < len; i++) {
            if (raw[i] == '\\' && i + 2 < len) {
                char next = raw[++i];
                if (next == 'n')       volly_str_append_char(&out, '\n');
                else if (next == 't')  volly_str_append_char(&out, '\t');
                else if (next == '"')  volly_str_append_char(&out, '"');
                else if (next == '\\') volly_str_append_char(&out, '\\');
                else {
                    volly_str_append_char(&out, '\\');
                    volly_str_append_char(&out, next);
                }
            } else {
                volly_str_append_char(&out, raw[i]);
            }
        }
        return volly_str_take(&out);
    }
    return volly_strdup(raw);
}

static void named_theme_free(void *ptr) {
    VollyNamedTheme *nt = (VollyNamedTheme *)ptr;
    if (!nt) return;
    for (size_t i = 0; i < VOLLY_MAX_CUSTOM_COLORS; i++) {
        free(nt->colors[i]);
    }
    free(nt);
}

static void app_rule_free(void *ptr) {
    VollyAppRule *r = (VollyAppRule *)ptr;
    if (!r) return;
    free(r->tone);
    free(r->language);
    free(r);
}

static bool ascii_strcasestr_has(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    char *hl = volly_utf8_tolower(hay);
    char *nl = volly_utf8_tolower(needle);
    bool found = (hl && nl && strstr(hl, nl) != NULL);
    free(hl);
    free(nl);
    return found;
}

const VollyAppRule *volly_config_match_app_rule(
    const VollyConfig *cfg,
    const char        *app_id,
    const char        *window_title
) {
    if (!cfg || volly_map_count(&cfg->app_rules) == 0) return NULL;
    if (app_id && *app_id) {
        char *low = volly_utf8_tolower(app_id);
        const VollyAppRule *exact = low ? (const VollyAppRule *)volly_map_get(&cfg->app_rules, low) : NULL;
        free(low);
        if (exact) return exact;
    }
    for (size_t i = 0; i < cfg->app_rules.cap; i++) {
        if (cfg->app_rules.slots[i].state != 1) continue;
        const char *k = cfg->app_rules.slots[i].key;
        if ((app_id && ascii_strcasestr_has(app_id, k)) ||
            (window_title && ascii_strcasestr_has(window_title, k))) {
            return (const VollyAppRule *)cfg->app_rules.slots[i].val;
        }
    }
    return NULL;
}

const char *volly_config_resolve_translate_target(const VollyConfig *cfg, const char *active_lang) {
    const char *prim = (cfg && cfg->primary_language && *cfg->primary_language) ? cfg->primary_language : "en";
    const char *sec  = (cfg && cfg->secondary_language && *cfg->secondary_language) ? cfg->secondary_language : "tr";
    const char *tgt  = (cfg && cfg->translate_target_lang && *cfg->translate_target_lang)
        ? cfg->translate_target_lang : "auto";
    if (!volly_str_ieq(tgt, "auto")) return tgt;
    const char *cur = (active_lang && *active_lang) ? active_lang : prim;
    return volly_str_ieq(cur, prim) ? sec : prim;
}

static char *normalize_trigger(const char *raw) {
    if (!raw || !*raw) return volly_strdup("");
    char *lower = volly_utf8_tolower(raw);
    VollyStr out;
    volly_str_init(&out, strlen(lower) + 8);
    bool prev_space = true;

    const char *p = lower;
    uint32_t cp = 0;
    while ((cp = volly_utf8_next(&p)) != 0) {
        if (volly_unichar_is_space(cp)) {
            if (!prev_space) {
                volly_str_append_char(&out, ' ');
                prev_space = true;
            }
        } else if (volly_unichar_is_punct(cp)) {
            continue;
        } else {
            volly_str_append_utf8(&out, cp);
            prev_space = false;
        }
    }
    free(lower);
    char *res = volly_str_take(&out);
    return volly_str_trim_inplace(res);
}

const char *volly_config_match_snippet(const VollyConfig *cfg, const char *spoken) {
    if (!cfg || !spoken || !*spoken || volly_map_count(&cfg->snippets) == 0) return NULL;
    char *norm = normalize_trigger(spoken);
    if (!norm || !*norm) {
        free(norm);
        return NULL;
    }
    const char *found = (const char *)volly_map_get(&cfg->snippets, norm);
    free(norm);
    return found;
}

static void parse_string_array(const char *val, VollyVec *dest, size_t max_items) {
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
            volly_vec_push(dest, volly_strndup(start, (size_t)(p - start)));
        }
        if (quote && *p == quote) p++;
    }
}

static void apply_kv(VollyConfig *cfg, const char *section, const char *key, const char *val) {
    if (volly_str_eq(section, "") || volly_str_eq(section, "hud")) {
        if (volly_str_eq(key, "position")) {
            char *s = unquote_string(val);
            volly_position_parse(s, &cfg->position);
            free(s);
        } else if (volly_str_eq(key, "palette")) {
            char *s = unquote_string(val);
            volly_palette_parse(s, &cfg->palette);
            free(s);
        } else if (volly_str_eq(key, "glow_intensity")) {
            cfg->glow_intensity = VOLLY_CLAMP(volly_parse_double_c(val), 0.0, 1.8);
        } else if (volly_str_eq(key, "edge_margin_px")) {
            cfg->edge_margin_px = VOLLY_CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (volly_str_eq(key, "side_margin_px")) {
            cfg->side_margin_px = VOLLY_CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (volly_str_eq(key, "auto_hide_secs")) {
            cfg->auto_hide_secs = VOLLY_CLAMP(volly_parse_double_c(val), 1.0, 15.0);
        } else if (volly_str_eq(key, "double_tap_ms")) {
            cfg->double_tap_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 150, 900);
        } else if (volly_str_eq(key, "custom_colors")) {
            VollyVec tmp;
            volly_vec_init(&tmp, free);
            parse_string_array(val, &tmp, VOLLY_MAX_CUSTOM_COLORS);
            for (size_t i = 0; i < cfg->custom_color_count; i++) {
                free(cfg->custom_colors[i]);
                cfg->custom_colors[i] = NULL;
            }
            cfg->custom_color_count = tmp.len;
            for (size_t i = 0; i < tmp.len; i++) {
                cfg->custom_colors[i] = volly_strdup((const char *)tmp.items[i]);
            }
            volly_vec_clear(&tmp);
        }
    }

    if (volly_str_eq(section, "llm") || volly_str_eq(section, "postprocess")) {
        if (volly_str_eq(key, "url")) {
            free(cfg->llm_url);
            cfg->llm_url = unquote_string(val);
        } else if (volly_str_eq(key, "model")) {
            free(cfg->llm_model);
            cfg->llm_model = unquote_string(val);
        } else if (volly_str_eq(key, "gguf_path")) {
            free(cfg->llm_gguf_path);
            cfg->llm_gguf_path = unquote_string(val);
        } else if (volly_str_eq(key, "mmproj_path")) {
            free(cfg->llm_mmproj_path);
            cfg->llm_mmproj_path = unquote_string(val);
        } else if (volly_str_eq(key, "cleanup_mode")) {
            char *s = unquote_string(val);
            volly_cleanup_mode_parse(s, &cfg->cleanup_mode);
            free(s);
        } else if (volly_str_eq(key, "timeout_ms")) {
            cfg->llm_timeout_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 1000, 60000);
        } else if (volly_str_eq(key, "n_ctx")) {
            cfg->llm_n_ctx = VOLLY_CLAMP((int)strtol(val, NULL, 10), 512, 8192);
        } else if (volly_str_eq(key, "gpu_layers")) {
            cfg->llm_gpu_layers = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 999);
        } else if (volly_str_eq(key, "threads")) {
            cfg->llm_threads = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (volly_str_eq(key, "idle_unload_secs")) {
            cfg->llm_idle_unload_secs = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 86400);
        } else if (volly_str_eq(key, "use_gpu")) {
            cfg->llm_use_gpu = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "on_demand_loading")) {
            cfg->llm_on_demand_loading = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "disable_thinking")) {
            cfg->llm_disable_thinking = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "speculative")) {
            cfg->llm_speculative = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "kv_cache")) {
            char *s = unquote_string(val);
            if (s && *s) {
                free(cfg->llm_kv_cache);
                cfg->llm_kv_cache = s;
            } else {
                free(s);
            }
        } else if (volly_str_eq(key, "app_aware")) {
            cfg->app_aware = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "screen_context")) {
            cfg->llm_screen_context = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "vocabulary")) {
            volly_vec_reset(&cfg->vocabulary);
            parse_string_array(val, &cfg->vocabulary, VOLLY_MAX_VOCAB_ITEMS);
        }
    }

    if (volly_str_eq(section, "audio")) {
        if (volly_str_eq(key, "device")) {
            free(cfg->audio_device);
            cfg->audio_device = unquote_string(val);
        } else if (volly_str_eq(key, "noise_gate_db")) {
            cfg->audio_noise_gate_db = VOLLY_CLAMP(volly_parse_double_c(val), -70.0, -10.0);
        } else if (volly_str_eq(key, "ceiling_db")) {
            cfg->audio_ceiling_db = VOLLY_CLAMP(volly_parse_double_c(val), -24.0, 0.0);
        } else if (volly_str_eq(key, "gain")) {
            cfg->audio_gain = VOLLY_CLAMP(volly_parse_double_c(val), 0.2, 4.0);
        } else if (volly_str_eq(key, "auto_pause_media")) {
            cfg->audio_auto_pause_media = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "sound_effects")) {
            cfg->audio_sound_effects = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "sound_volume")) {
            cfg->audio_sound_volume = VOLLY_CLAMP(volly_parse_double_c(val), 0.0, 1.0);
        }
    }

    if (volly_str_eq(section, "asr")) {
        if (volly_str_eq(key, "model")) {
            free(cfg->asr_model);
            cfg->asr_model = unquote_string(val);
        } else if (volly_str_eq(key, "max_duration_secs")) {
            cfg->asr_max_duration_secs = VOLLY_CLAMP((int)strtol(val, NULL, 10), 15, 3600);
        } else if (volly_str_eq(key, "threads")) {
            cfg->asr_threads = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (volly_str_eq(key, "idle_unload_secs")) {
            cfg->asr_idle_unload_secs = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 86400);
        } else if (volly_str_eq(key, "use_gpu")) {
            cfg->asr_use_gpu = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "on_demand_loading")) {
            cfg->asr_on_demand_loading = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "restore_clipboard")) {
            cfg->asr_restore_clipboard = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "trailing_space")) {
            cfg->asr_trailing_space = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "preview")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->preview_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "model")) {
            free(cfg->preview_model);
            cfg->preview_model = unquote_string(val);
        } else if (volly_str_eq(key, "language")) {
            free(cfg->preview_language);
            cfg->preview_language = unquote_string(val);
        } else if (volly_str_eq(key, "expressive_text")) {
            char *s = unquote_string(val);
            volly_expressive_parse(s, &cfg->preview_expressive);
            free(s);
        } else if (volly_str_eq(key, "expressive_min_px")) {
            cfg->preview_expr_min_px = VOLLY_CLAMP(volly_parse_double_c(val), 10.0, 24.0);
        } else if (volly_str_eq(key, "expressive_max_px")) {
            cfg->preview_expr_max_px = VOLLY_CLAMP(volly_parse_double_c(val), 18.0, 46.0);
        } else if (volly_str_eq(key, "expressive_curve")) {
            cfg->preview_expr_curve = VOLLY_CLAMP(volly_parse_double_c(val), 0.4, 2.0);
        } else if (volly_str_eq(key, "interval_ms")) {
            cfg->preview_interval_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 250, 3000);
        } else if (volly_str_eq(key, "threads")) {
            cfg->preview_threads = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (volly_str_eq(key, "use_gpu")) {
            cfg->preview_use_gpu = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "language")) {
        if (volly_str_eq(key, "primary")) {
            free(cfg->primary_language);
            cfg->primary_language = unquote_string(val);
        } else if (volly_str_eq(key, "secondary")) {
            free(cfg->secondary_language);
            cfg->secondary_language = unquote_string(val);
        }
    }

    if (volly_str_eq(section, "translate")) {
        if (volly_str_eq(key, "target")) {
            free(cfg->translate_target_lang);
            cfg->translate_target_lang = unquote_string(val);
        }
    }

    if (volly_str_starts_with(section, "apps.") && section[5] != '\0') {
        char *app_key = volly_utf8_tolower(section + 5);
        if (app_key && *app_key) {
            VollyAppRule *r = (VollyAppRule *)volly_map_get(&cfg->app_rules, app_key);
            if (!r) {
                r = (VollyAppRule *)calloc(1, sizeof(VollyAppRule));
                if (r) {
                    r->cleanup_mode    = -1;
                    r->trailing_space  = -1;
                    r->drop_end_period = -1;
                    volly_map_set(&cfg->app_rules, app_key, r);
                }
            }
            if (r) {
                if (volly_str_eq(key, "cleanup_mode")) {
                    char *s = unquote_string(val);
                    VollyCleanupMode cm = VOLLY_CLEANUP_FAITHFUL;
                    if (volly_cleanup_mode_parse(s, &cm)) r->cleanup_mode = (int)cm;
                    free(s);
                } else if (volly_str_eq(key, "trailing_space")) {
                    r->trailing_space = volly_str_ieq(val, "true") ? 1 : 0;
                } else if (volly_str_eq(key, "drop_end_period")) {
                    r->drop_end_period = volly_str_ieq(val, "true") ? 1 : 0;
                } else if (volly_str_eq(key, "tone")) {
                    free(r->tone);
                    r->tone = unquote_string(val);
                } else if (volly_str_eq(key, "language")) {
                    free(r->language);
                    r->language = unquote_string(val);
                }
            }
        }
        free(app_key);
    }

    if (volly_str_eq(section, "themes")) {
        char *raw_name = unquote_string(key);
        char *name = volly_utf8_tolower(raw_name);
        free(raw_name);
        volly_str_trim_inplace(name);

        VollyVec tmp;
        volly_vec_init(&tmp, free);
        parse_string_array(val, &tmp, VOLLY_MAX_CUSTOM_COLORS);
        if (name && *name && tmp.len > 0) {
            VollyNamedTheme *nt = (VollyNamedTheme *)calloc(1, sizeof(VollyNamedTheme));
            if (nt) {
                nt->count = tmp.len;
                for (size_t i = 0; i < tmp.len; i++) {
                    nt->colors[i] = volly_strdup((const char *)tmp.items[i]);
                }
                volly_map_set(&cfg->named_themes, name, nt);
            }
        }
        volly_vec_clear(&tmp);
        free(name);
    }

    if (volly_str_eq(section, "language.themes")) {
        char *raw_lang = unquote_string(key);
        char *raw_thm  = unquote_string(val);
        char *lang = volly_utf8_tolower(raw_lang);
        char *thm  = volly_utf8_tolower(raw_thm);
        free(raw_lang);
        free(raw_thm);
        volly_str_trim_inplace(lang);
        volly_str_trim_inplace(thm);
        if (lang && *lang && thm && *thm) {
            volly_map_set(&cfg->lang_themes, lang, thm);
        } else {
            free(thm);
        }
        free(lang);
    }

    if (volly_str_eq(section, "history")) {
        if (volly_str_eq(key, "ram_limit")) {
            cfg->history_ram_limit = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 10000);
        } else if (volly_str_eq(key, "disk_enabled")) {
            cfg->history_disk_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "disk_limit")) {
            cfg->history_disk_limit = VOLLY_CLAMP((int)strtol(val, NULL, 10), 0, 50000);
        }
    }

    if (volly_str_eq(section, "wake")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->wake_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "model")) {
            free(cfg->wake_model);
            cfg->wake_model = unquote_string(val);
        } else if (volly_str_eq(key, "threshold")) {
            cfg->wake_threshold = VOLLY_CLAMP(volly_parse_double_c(val), 0.10, 0.99);
        } else if (volly_str_eq(key, "cooldown_ms")) {
            cfg->wake_cooldown_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 500, 10000);
        } else if (volly_str_eq(key, "verify_audio")) {
            cfg->wake_verify_audio = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "auto_stop") || volly_str_eq(key, "auto_stop_enabled")) {
            cfg->auto_stop_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "auto_stop_silence_ms")) {
            cfg->auto_stop_silence_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 400, 15000);
        } else if (volly_str_eq(key, "auto_stop_max_wait_ms")) {
            cfg->auto_stop_max_wait_ms = VOLLY_CLAMP((int)strtol(val, NULL, 10), 1500, 30000);
        } else if (volly_str_eq(key, "auto_stop_on_toggle")) {
            cfg->auto_stop_on_toggle = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "commands")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->commands_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "trailing_send")) {
            cfg->commands_trailing_send = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "game_mode")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->game_mode_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "vram_pressure_pct")) {
            cfg->game_mode_vram_pressure_pct = VOLLY_CLAMP((int)strtol(val, NULL, 10), 40, 98);
        } else if (volly_str_eq(key, "processes")) {
            volly_vec_reset(&cfg->game_mode_processes);
            parse_string_array(val, &cfg->game_mode_processes, 64);
        }
    }

    if (volly_str_eq(section, "snippets")) {
        char *raw_key  = unquote_string(key);
        char *norm_key = normalize_trigger(raw_key);
        char *expanded = unquote_string(val);
        free(raw_key);
        if (norm_key && *norm_key && expanded && *expanded) {
            volly_map_set(&cfg->snippets, norm_key, expanded);
        } else {
            free(expanded);
        }
        free(norm_key);
    }

    if (volly_str_eq(section, "server")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->server_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "bind")) {
            free(cfg->server_bind);
            cfg->server_bind = unquote_string(val);
        } else if (volly_str_eq(key, "public_host")) {
            free(cfg->server_public_host);
            cfg->server_public_host = unquote_string(val);
        } else if (volly_str_eq(key, "port")) {
            cfg->server_port = VOLLY_CLAMP((int)strtol(val, NULL, 10), 1024, 65535);
        } else if (volly_str_eq(key, "token")) {
            free(cfg->server_token);
            cfg->server_token = unquote_string(val);
        } else if (volly_str_eq(key, "allow_wake_from_idle")) {
            cfg->server_allow_wake_from_idle = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "pause_in_game_mode")) {
            cfg->server_pause_in_game_mode = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "remote")) {
        if (volly_str_eq(key, "enabled")) {
            cfg->remote_enabled = volly_str_ieq(val, "true");
        } else if (volly_str_eq(key, "host")) {
            free(cfg->remote_host);
            cfg->remote_host = unquote_string(val);
        } else if (volly_str_eq(key, "port")) {
            cfg->remote_port = VOLLY_CLAMP((int)strtol(val, NULL, 10), 1, 65535);
        } else if (volly_str_eq(key, "token")) {
            free(cfg->remote_token);
            cfg->remote_token = unquote_string(val);
        } else if (volly_str_eq(key, "cert_pin")) {
            free(cfg->remote_cert_pin);
            cfg->remote_cert_pin = unquote_string(val);
        } else if (volly_str_eq(key, "codec")) {
            char *s = unquote_string(val);
            volly_net_codec_parse(s, &cfg->remote_codec);
            free(s);
        } else if (volly_str_eq(key, "auto_fallback")) {
            cfg->remote_auto_fallback = volly_str_ieq(val, "true");
        }
    }

    if (volly_str_eq(section, "debug")) {
        if (volly_str_eq(key, "mascot_hud")) {
            char *s = unquote_string(val);
            volly_mascot_hud_parse(s, &cfg->debug_mascot_hud);
            free(s);
        } else if (volly_str_eq(key, "mascot_color")) {
            char *s = unquote_string(val);
            volly_mascot_color_parse(s, &cfg->debug_mascot_color);
            free(s);
        }
    }
}

void volly_config_clear(VollyConfig *cfg) {
    if (!cfg) return;
    for (size_t i = 0; i < VOLLY_MAX_CUSTOM_COLORS; i++) {
        free(cfg->custom_colors[i]);
        cfg->custom_colors[i] = NULL;
    }
    cfg->custom_color_count = 0;
    free(cfg->llm_url);            cfg->llm_url = NULL;
    free(cfg->llm_model);          cfg->llm_model = NULL;
    free(cfg->llm_gguf_path);      cfg->llm_gguf_path = NULL;
    free(cfg->llm_mmproj_path);    cfg->llm_mmproj_path = NULL;
    free(cfg->llm_kv_cache);       cfg->llm_kv_cache = NULL;
    free(cfg->audio_device);       cfg->audio_device = NULL;
    free(cfg->asr_model);          cfg->asr_model = NULL;
    free(cfg->preview_model);      cfg->preview_model = NULL;
    free(cfg->preview_language);   cfg->preview_language = NULL;
    free(cfg->primary_language);   cfg->primary_language = NULL;
    free(cfg->secondary_language);    cfg->secondary_language = NULL;
    free(cfg->translate_target_lang); cfg->translate_target_lang = NULL;
    free(cfg->wake_model);            cfg->wake_model = NULL;
    free(cfg->server_bind);        cfg->server_bind = NULL;
    free(cfg->server_public_host); cfg->server_public_host = NULL;
    free(cfg->server_token);       cfg->server_token = NULL;
    free(cfg->remote_host);        cfg->remote_host = NULL;
    free(cfg->remote_token);       cfg->remote_token = NULL;
    free(cfg->remote_cert_pin);    cfg->remote_cert_pin = NULL;
    volly_map_clear(&cfg->named_themes);
    volly_map_clear(&cfg->lang_themes);
    volly_map_clear(&cfg->app_rules);
    volly_vec_clear(&cfg->game_mode_processes);
    volly_vec_clear(&cfg->vocabulary);
    volly_map_clear(&cfg->snippets);
}

void volly_config_load(
    VollyConfig *cfg,
    const char  *config_path,
    const char  *position_override,
    const char  *palette_override
) {
    volly_config_clear(cfg);
    *cfg = (VollyConfig){
        .position               = VOLLY_POS_BOTTOM_CENTER,
        .palette                = VOLLY_PAL_ROSE,
        .cleanup_mode           = VOLLY_CLEANUP_FAITHFUL,
        .preview_expressive     = VOLLY_EXPR_CHAR,
        .glow_intensity         = 1.0,
        .edge_margin_px         = 26,
        .side_margin_px         = 28,
        .auto_hide_secs         = 4.0,
        .double_tap_ms          = 420,
        .app_aware              = true,
        .llm_url                = volly_strdup(VOLLY_DEFAULT_LLM_URL),
        .llm_model              = volly_strdup(VOLLY_DEFAULT_LLM_MODEL),
        .llm_gguf_path          = NULL,
        .llm_mmproj_path        = NULL,
        .llm_timeout_ms         = 15000,
        .llm_n_ctx              = 1536,
        .llm_gpu_layers              = 99,
        .llm_threads                 = 0,
#ifdef _WIN32
        .llm_idle_unload_secs        = 300,
#else
        .llm_idle_unload_secs        = 0,
#endif
        .llm_use_gpu                 = true,
        .llm_on_demand_loading  = false,
        .llm_disable_thinking        = true,
        .llm_speculative             = true,
        .llm_kv_cache                = volly_strdup("f16"),
        .llm_screen_context          = false,
        .audio_device                = NULL,
        .audio_noise_gate_db         = -32.0,
        .audio_ceiling_db       = -8.0,
        .audio_gain             = 1.0,
        .audio_auto_pause_media = true,
        .audio_sound_effects    = true,
        .audio_sound_volume     = 0.45,
        .asr_model              = volly_strdup("large-v3-turbo"),
        .asr_max_duration_secs  = 600,
        .asr_threads                 = 0,
#ifdef _WIN32
        .asr_idle_unload_secs        = 300,
#else
        .asr_idle_unload_secs        = 0,
#endif
        .asr_use_gpu                 = true,
        .asr_on_demand_loading  = false,
        .asr_restore_clipboard  = true,
        .asr_trailing_space     = true,
        .preview_enabled        = true,
        .preview_model          = volly_strdup(VOLLY_DEFAULT_PREVIEW_MODEL),
        .preview_language       = volly_strdup("auto"),
        .preview_interval_ms    = 550,
        .preview_threads        = 0,
        .preview_use_gpu        = true,
        .preview_expr_min_px    = 16.0,
        .preview_expr_max_px    = 29.0,
        .preview_expr_curve     = 1.0,
        .primary_language       = volly_strdup("en"),
        .secondary_language     = volly_strdup("tr"),
        .translate_target_lang  = volly_strdup("auto"),
        .history_ram_limit      = 20,
        .history_disk_enabled   = false,
        .history_disk_limit     = 100,
        .wake_enabled           = false,
        .wake_model             = volly_strdup("hey_volly"),
        .wake_threshold         = 0.60,
        .wake_cooldown_ms       = 2000,
        .wake_verify_audio      = true,
        .auto_stop_enabled      = true,
        .auto_stop_silence_ms   = 3200,
        .auto_stop_max_wait_ms  = 8000,
        .auto_stop_on_toggle    = false,
        .commands_enabled            = false,
        .commands_trailing_send      = true,
#ifdef _WIN32
        .game_mode_enabled           = true,
#else
        .game_mode_enabled           = false,
#endif
        .game_mode_vram_pressure_pct = 75,
        .server_enabled              = false,
        .server_bind                 = volly_strdup("0.0.0.0"),
        .server_public_host          = volly_strdup(""),
        .server_port                 = 7878,
        .server_token                = volly_strdup(""),
        .server_allow_wake_from_idle = true,
        .server_pause_in_game_mode   = true,
        .remote_enabled              = false,
        .remote_host                 = volly_strdup(""),
        .remote_port                 = 7878,
        .remote_token                = volly_strdup(""),
        .remote_cert_pin             = volly_strdup(""),
        .remote_codec                = VOLLY_NET_CODEC_AUTO,
        .remote_auto_fallback        = false,
    };
    volly_map_init(&cfg->named_themes, named_theme_free);
    volly_map_init(&cfg->lang_themes, free);
    volly_map_init(&cfg->app_rules, app_rule_free);
    volly_vec_init(&cfg->game_mode_processes, free);
    volly_vec_init(&cfg->vocabulary, free);
    volly_map_init(&cfg->snippets, free);

    volly_position_parse(VOLLY_DEFAULT_POSITION, &cfg->position);
    volly_palette_parse(VOLLY_DEFAULT_PALETTE, &cfg->palette);

    char *contents = config_path ? volly_fs_read_file(config_path, NULL) : NULL;
    if (contents) {
        char section[64] = "";
        char *cursor = contents;
        while (cursor && *cursor) {
            char *nl = strchr(cursor, '\n');
            if (nl) *nl = '\0';
            char *line = strip_comment_and_trim(cursor);
            cursor = nl ? (nl + 1) : NULL;

            if (*line == '\0') continue;
            if (line[0] == '[') {
                char *end = strchr(line, ']');
                if (end) {
                    *end = '\0';
                    volly_strlcpy(section, volly_str_trim_inplace(line + 1), sizeof(section));
                }
                continue;
            }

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
            char *key = volly_str_trim_inplace(line);
            char *val = volly_str_trim_inplace(eq + 1);
            apply_kv(cfg, section, key, val);
        }
        free(contents);
    }

    /* Environment overrides */
    const char *env_pos = volly_env("VOLLY_POSITION");
    if (env_pos && *env_pos) volly_position_parse(env_pos, &cfg->position);

    const char *env_pal = volly_env("VOLLY_PALETTE");
    if (env_pal && *env_pal) volly_palette_parse(env_pal, &cfg->palette);

    const char *env_mode = volly_env("VOLLY_CLEANUP_MODE");
    if (env_mode && *env_mode) volly_cleanup_mode_parse(env_mode, &cfg->cleanup_mode);

    const char *env_url = volly_env("VOLLY_OLLAMA_URL");
    if (env_url && *env_url) {
        free(cfg->llm_url);
        cfg->llm_url = volly_strdup(env_url);
    }

    const char *env_model = volly_env("VOLLY_OLLAMA_MODEL");
    if (env_model && *env_model) {
        free(cfg->llm_model);
        cfg->llm_model = volly_strdup(env_model);
    }

    const char *env_gguf = volly_env("VOLLY_LLM_GGUF");
    if (env_gguf && *env_gguf) {
        free(cfg->llm_gguf_path);
        cfg->llm_gguf_path = volly_strdup(env_gguf);
    }

    const char *env_mmproj = volly_env("VOLLY_LLM_MMPROJ");
    if (env_mmproj && *env_mmproj) {
        free(cfg->llm_mmproj_path);
        cfg->llm_mmproj_path = volly_strdup(env_mmproj);
    }

    const char *env_dt = volly_env("VOLLY_DOUBLE_TAP_MS");
    if (env_dt && *env_dt) {
        cfg->double_tap_ms = VOLLY_CLAMP((int)strtol(env_dt, NULL, 10), 150, 900);
    }

    const char *env_prev_model = volly_env("VOLLY_PREVIEW_MODEL");
    if (env_prev_model && *env_prev_model) {
        free(cfg->preview_model);
        cfg->preview_model = volly_strdup(env_prev_model);
    }

    const char *env_prev_en = volly_env("VOLLY_PREVIEW_ENABLED");
    if (env_prev_en && *env_prev_en) {
        cfg->preview_enabled = (volly_str_ieq(env_prev_en, "true") || volly_str_eq(env_prev_en, "1"));
    }

    const char *env_gate = volly_env("VOLLY_NOISE_GATE_DB");
    if (env_gate && *env_gate) {
        cfg->audio_noise_gate_db = VOLLY_CLAMP(volly_parse_double_c(env_gate), -70.0, -10.0);
    }

    const char *env_srv = volly_env("VOLLY_SERVER_ENABLED");
    if (env_srv && *env_srv) {
        cfg->server_enabled = (volly_str_ieq(env_srv, "true") || volly_str_eq(env_srv, "1"));
    }

    const char *env_srv_port = volly_env("VOLLY_SERVER_PORT");
    if (env_srv_port && *env_srv_port) {
        cfg->server_port = VOLLY_CLAMP((int)strtol(env_srv_port, NULL, 10), 1024, 65535);
    }

    const char *env_rem_host = volly_env("VOLLY_REMOTE_HOST");
    if (env_rem_host && *env_rem_host) {
        free(cfg->remote_host);
        cfg->remote_host = volly_strdup(env_rem_host);
    }

    const char *env_rem_port = volly_env("VOLLY_REMOTE_PORT");
    if (env_rem_port && *env_rem_port) {
        cfg->remote_port = VOLLY_CLAMP((int)strtol(env_rem_port, NULL, 10), 1, 65535);
    }

    const char *env_rem_tok = volly_env("VOLLY_REMOTE_TOKEN");
    if (env_rem_tok && *env_rem_tok) {
        free(cfg->remote_token);
        cfg->remote_token = volly_strdup(env_rem_tok);
    }

    const char *env_rem_pin = volly_env("VOLLY_REMOTE_CERT_PIN");
    if (env_rem_pin && *env_rem_pin) {
        free(cfg->remote_cert_pin);
        cfg->remote_cert_pin = volly_strdup(env_rem_pin);
    }

    if (position_override) volly_position_parse(position_override, &cfg->position);
    if (palette_override)  volly_palette_parse(palette_override, &cfg->palette);
}

/* Comment-preserving atomic TOML key updater. */
bool volly_config_write_key(
    const char *config_path,
    const char *section,
    const char *key,
    const char *toml_value
) {
    if (!config_path || !*config_path || !key || !*key || !toml_value) return false;
    const char *target_sec = (section && *section) ? section : "";

    char *contents = volly_fs_read_file(config_path, NULL);
    VollyStr out;
    volly_str_init(&out, contents ? strlen(contents) + 128 : 256);

    bool in_target = (*target_sec == '\0');
    bool found_sec = in_target;
    bool written   = false;

    if (contents) {
        char cur_sec[64] = "";
        char *cursor = contents;
        while (cursor && *cursor) {
            char *nl = strchr(cursor, '\n');
            size_t line_len = nl ? (size_t)(nl - cursor) : strlen(cursor);
            bool has_cr = (line_len > 0 && cursor[line_len - 1] == '\r');
            size_t clean_len = has_cr ? (line_len - 1) : line_len;

            char *line_copy = volly_strndup(cursor, clean_len);
            char *trimmed   = strip_comment_and_trim(line_copy);

            if (trimmed[0] == '[') {
                /* Leaving target section without having replaced the key? Insert right before next section! */
                if (in_target && !written) {
                    volly_str_append_fmt(&out, "%s = %s\n", key, toml_value);
                    written = true;
                }
                char *end = strchr(trimmed, ']');
                if (end) {
                    *end = '\0';
                    volly_strlcpy(cur_sec, volly_str_trim_inplace(trimmed + 1), sizeof(cur_sec));
                }
                in_target = volly_str_ieq(cur_sec, target_sec);
                if (in_target) found_sec = true;
                volly_str_append_len(&out, cursor, clean_len);
                volly_str_append_char(&out, '\n');
            } else if (in_target && !written && trimmed[0] != '\0') {
                char *eq = strchr(trimmed, '=');
                if (eq) {
                    *eq = '\0';
                    char *k = volly_str_trim_inplace(trimmed);
                    if (volly_str_ieq(k, key)) {
                        /* Preserve optional trailing inline comment if present outside quotes. */
                        const char *raw_comment = NULL;
                        bool in_q = false;
                        char qch = '\0';
                        for (size_t i = 0; i < clean_len; i++) {
                            char ch = cursor[i];
                            if (!in_q && (ch == '"' || ch == '\'')) { in_q = true; qch = ch; }
                            else if (in_q && ch == qch && (i == 0 || cursor[i - 1] != '\\')) { in_q = false; }
                            else if (!in_q && ch == '#') { raw_comment = cursor + i; break; }
                        }
                        if (raw_comment) {
                            volly_str_append_fmt(&out, "%s = %s ", key, toml_value);
                            volly_str_append_len(&out, raw_comment, clean_len - (size_t)(raw_comment - cursor));
                            volly_str_append_char(&out, '\n');
                        } else {
                            volly_str_append_fmt(&out, "%s = %s\n", key, toml_value);
                        }
                        written = true;
                        free(line_copy);
                        cursor = nl ? (nl + 1) : NULL;
                        continue;
                    }
                }
                volly_str_append_len(&out, cursor, clean_len);
                volly_str_append_char(&out, '\n');
            } else {
                volly_str_append_len(&out, cursor, clean_len);
                volly_str_append_char(&out, '\n');
            }

            free(line_copy);
            cursor = nl ? (nl + 1) : NULL;
        }
        free(contents);
    }

    if (!written) {
        if (!found_sec && *target_sec) {
            if (out.len > 0 && out.data[out.len - 1] != '\n') volly_str_append_char(&out, '\n');
            if (out.len > 0) volly_str_append_char(&out, '\n');
            volly_str_append_fmt(&out, "[%s]\n", target_sec);
        }
        volly_str_append_fmt(&out, "%s = %s\n", key, toml_value);
    }

    bool ok = volly_fs_write_atomic(config_path, out.data ? out.data : "", out.len);
    volly_str_clear(&out);
    return ok;
}

static char *format_toml_string(const char *s) {
    VollyStr out;
    volly_str_init(&out, (s ? strlen(s) : 0) + 8);
    volly_str_append_char(&out, '"');
    if (s) {
        for (const char *p = s; *p; p++) {
            if (*p == '"' || *p == '\\') volly_str_append_char(&out, '\\');
            if (*p == '\n')      volly_str_append(&out, "\\n");
            else if (*p == '\t') volly_str_append(&out, "\\t");
            else if (*p != '\r') volly_str_append_char(&out, *p);
        }
    }
    volly_str_append_char(&out, '"');
    return volly_str_take(&out);
}

static bool write_vocab_vec(const char *config_path, const VollyVec *v) {
    VollyStr arr;
    volly_str_init(&arr, 128);
    volly_str_append_char(&arr, '[');
    for (size_t i = 0; i < v->len; i++) {
        if (i > 0) volly_str_append(&arr, ", ");
        char *qs = format_toml_string((const char *)v->items[i]);
        volly_str_append(&arr, qs);
        free(qs);
    }
    volly_str_append_char(&arr, ']');
    bool ok = volly_config_write_key(config_path, "llm", "vocabulary", arr.data ? arr.data : "[]");
    volly_str_clear(&arr);
    return ok;
}

bool volly_config_add_vocab(const char *config_path, const char *word) {
    if (!config_path || !*config_path || !word || !*word) return false;
    char *trimmed = volly_strdup(word);
    volly_str_trim_inplace(trimmed);
    if (!*trimmed) { free(trimmed); return false; }

    VollyConfig cfg = {0};
    volly_config_load(&cfg, config_path, NULL, NULL);
    bool exists = false;
    for (size_t i = 0; i < cfg.vocabulary.len; i++) {
        if (volly_str_ieq((const char *)cfg.vocabulary.items[i], trimmed)) {
            free(cfg.vocabulary.items[i]);
            cfg.vocabulary.items[i] = volly_strdup(trimmed);
            exists = true;
            break;
        }
    }
    if (!exists && cfg.vocabulary.len < VOLLY_MAX_VOCAB_ITEMS) {
        volly_vec_push(&cfg.vocabulary, volly_strdup(trimmed));
    }
    bool ok = write_vocab_vec(config_path, &cfg.vocabulary);
    volly_config_clear(&cfg);
    free(trimmed);
    return ok;
}

bool volly_config_remove_vocab(const char *config_path, const char *word) {
    if (!config_path || !*config_path || !word || !*word) return false;
    VollyConfig cfg = {0};
    volly_config_load(&cfg, config_path, NULL, NULL);
    VollyVec kept;
    volly_vec_init(&kept, free);
    bool removed = false;
    for (size_t i = 0; i < cfg.vocabulary.len; i++) {
        const char *cur = (const char *)cfg.vocabulary.items[i];
        if (volly_str_ieq(cur, word)) {
            removed = true;
        } else {
            volly_vec_push(&kept, volly_strdup(cur));
        }
    }
    bool ok = removed ? write_vocab_vec(config_path, &kept) : false;
    volly_vec_clear(&kept);
    volly_config_clear(&cfg);
    return ok;
}

bool volly_config_add_snippet(const char *config_path, const char *trigger, const char *expansion) {
    if (!config_path || !*config_path || !trigger || !*trigger || !expansion) return false;
    char *k = format_toml_string(trigger);
    char *v = format_toml_string(expansion);
    bool ok = (k && v) ? volly_config_write_key(config_path, "snippets", k, v) : false;
    free(k);
    free(v);
    return ok;
}

bool volly_config_remove_snippet(const char *config_path, const char *trigger) {
    if (!config_path || !*config_path || !trigger || !*trigger) return false;
    char *contents = volly_fs_read_file(config_path, NULL);
    if (!contents) return false;
    char *target_norm = normalize_trigger(trigger);

    VollyStr out;
    volly_str_init(&out, strlen(contents) + 32);
    char cur_sec[64] = "";
    bool removed = false;
    char *cursor = contents;
    while (cursor && *cursor) {
        char *nl = strchr(cursor, '\n');
        size_t line_len = nl ? (size_t)(nl - cursor) : strlen(cursor);
        bool has_cr = (line_len > 0 && cursor[line_len - 1] == '\r');
        size_t clean_len = has_cr ? (line_len - 1) : line_len;
        char *lc = volly_strndup(cursor, clean_len);
        char *tr = strip_comment_and_trim(lc);
        bool drop = false;
        if (tr[0] == '[') {
            char *end = strchr(tr, ']');
            if (end) { *end = '\0'; volly_strlcpy(cur_sec, volly_str_trim_inplace(tr + 1), sizeof(cur_sec)); }
        } else if (volly_str_ieq(cur_sec, "snippets") && tr[0] != '\0') {
            char *eq = strchr(tr, '=');
            if (eq) {
                *eq = '\0';
                char *rk = unquote_string(volly_str_trim_inplace(tr));
                char *nk = normalize_trigger(rk);
                if (nk && target_norm && volly_str_eq(nk, target_norm)) {
                    drop = true;
                    removed = true;
                }
                free(rk);
                free(nk);
            }
        }
        if (!drop) {
            volly_str_append_len(&out, cursor, clean_len);
            volly_str_append_char(&out, '\n');
        }
        free(lc);
        cursor = nl ? (nl + 1) : NULL;
    }
    free(target_norm);
    free(contents);
    bool ok = removed && volly_fs_write_atomic(config_path, out.data ? out.data : "", out.len);
    volly_str_clear(&out);
    return ok;
}
