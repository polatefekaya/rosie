/* Pure C17 minimalist, leak-free TOML configuration reader for Rosie (zero GLib). */
#include "rosie_config.h"
#include "rosie_hw.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef ROSIE_DEFAULT_POSITION
#define ROSIE_DEFAULT_POSITION "bottom-center"
#endif
#ifndef ROSIE_DEFAULT_PALETTE
#define ROSIE_DEFAULT_PALETTE "rose"
#endif
#ifndef ROSIE_DEFAULT_LLM_URL
#define ROSIE_DEFAULT_LLM_URL "http://127.0.0.1:11434/v1/chat/completions"
#endif
#ifndef ROSIE_DEFAULT_LLM_MODEL
#define ROSIE_DEFAULT_LLM_MODEL "gemma4:e4b"
#endif
#ifndef ROSIE_DEFAULT_PREVIEW_MODEL
#define ROSIE_DEFAULT_PREVIEW_MODEL "small"
#endif

static const char *const kPositionNames[] = {
    [ROSIE_POS_BOTTOM_CENTER] = "bottom-center",
    [ROSIE_POS_BOTTOM_LEFT]   = "bottom-left",
    [ROSIE_POS_BOTTOM_RIGHT]  = "bottom-right",
    [ROSIE_POS_TOP_CENTER]    = "top-center",
    [ROSIE_POS_TOP_LEFT]      = "top-left",
    [ROSIE_POS_TOP_RIGHT]     = "top-right",
    [ROSIE_POS_CENTER]        = "center",
};

static const char *const kPaletteNames[] = {
    [ROSIE_PAL_ROSE]    = "rose",
    [ROSIE_PAL_GEMINI]  = "gemini",
    [ROSIE_PAL_MATUGEN] = "matugen",
    [ROSIE_PAL_AURORA]  = "aurora",
    [ROSIE_PAL_SUNSET]  = "sunset",
    [ROSIE_PAL_CUSTOM]  = "custom",
};

static const char *const kCleanupModeNames[] = {
    [ROSIE_CLEANUP_FAITHFUL] = "faithful",
    [ROSIE_CLEANUP_MINIMAL]  = "minimal",
    [ROSIE_CLEANUP_OFF]      = "off",
    [ROSIE_CLEANUP_POLISHED] = "polished",
};

static const char *const kExpressiveNames[] = {
    [ROSIE_EXPR_CHAR] = "char",
    [ROSIE_EXPR_WORD] = "word",
    [ROSIE_EXPR_OFF]  = "off",
};

static const char *const kNetCodecNames[] = {
    [ROSIE_NET_CODEC_AUTO]  = "auto",
    [ROSIE_NET_CODEC_PCM16] = "pcm16",
    [ROSIE_NET_CODEC_OPUS]  = "opus",
};

bool rosie_position_parse(const char *name, RosiePosition *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kPositionNames); i++) {
        if (rosie_str_ieq(name, kPositionNames[i])) {
            *out = (RosiePosition)i;
            return true;
        }
    }
    return false;
}

const char *rosie_position_name(RosiePosition pos) {
    return ((size_t)pos < ROSIE_ARRAY_LEN(kPositionNames)) ? kPositionNames[pos] : "bottom-center";
}

bool rosie_palette_parse(const char *name, RosiePalette *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kPaletteNames); i++) {
        if (rosie_str_ieq(name, kPaletteNames[i])) {
            *out = (RosiePalette)i;
            return true;
        }
    }
    return false;
}

const char *rosie_palette_name(RosiePalette pal) {
    return ((size_t)pal < ROSIE_ARRAY_LEN(kPaletteNames)) ? kPaletteNames[pal] : "gemini";
}

bool rosie_cleanup_mode_parse(const char *name, RosieCleanupMode *out) {
    if (!name || !out) return false;
    if (rosie_str_ieq(name, "strict")) {
        *out = ROSIE_CLEANUP_POLISHED;
        return true;
    }
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kCleanupModeNames); i++) {
        if (rosie_str_ieq(name, kCleanupModeNames[i])) {
            *out = (RosieCleanupMode)i;
            return true;
        }
    }
    return false;
}

const char *rosie_cleanup_mode_name(RosieCleanupMode mode) {
    return ((size_t)mode < ROSIE_ARRAY_LEN(kCleanupModeNames)) ? kCleanupModeNames[mode] : "faithful";
}

bool rosie_expressive_parse(const char *name, RosieExpressiveMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kExpressiveNames); i++) {
        if (rosie_str_ieq(name, kExpressiveNames[i])) {
            *out = (RosieExpressiveMode)i;
            return true;
        }
    }
    return false;
}

const char *rosie_expressive_name(RosieExpressiveMode mode) {
    return ((size_t)mode < ROSIE_ARRAY_LEN(kExpressiveNames)) ? kExpressiveNames[mode] : "char";
}

bool rosie_net_codec_parse(const char *name, RosieNetCodec *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kNetCodecNames); i++) {
        if (rosie_str_ieq(name, kNetCodecNames[i])) {
            *out = (RosieNetCodec)i;
            return true;
        }
    }
    return false;
}

const char *rosie_net_codec_name(RosieNetCodec codec) {
    return ((size_t)codec < ROSIE_ARRAY_LEN(kNetCodecNames)) ? kNetCodecNames[codec] : "auto";
}

static const char *const kMascotHudNames[]   = { "off", "playful", "calm" };
static const char *const kMascotColorNames[] = { "theme", "rose", "ink" };

bool rosie_mascot_hud_parse(const char *name, RosieMascotHudMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kMascotHudNames); i++) {
        if (rosie_str_ieq(name, kMascotHudNames[i])) {
            *out = (RosieMascotHudMode)i;
            return true;
        }
    }
    return false;
}

const char *rosie_mascot_hud_name(RosieMascotHudMode mode) {
    return ((size_t)mode < ROSIE_ARRAY_LEN(kMascotHudNames)) ? kMascotHudNames[mode] : "off";
}

bool rosie_mascot_color_parse(const char *name, RosieMascotColorMode *out) {
    if (!name || !out) return false;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kMascotColorNames); i++) {
        if (rosie_str_ieq(name, kMascotColorNames[i])) {
            *out = (RosieMascotColorMode)i;
            return true;
        }
    }
    return false;
}

const char *rosie_mascot_color_name(RosieMascotColorMode mode) {
    return ((size_t)mode < ROSIE_ARRAY_LEN(kMascotColorNames)) ? kMascotColorNames[mode] : "theme";
}

bool rosie_meeting_capture_parse(const char *name, RosieMeetingCaptureMode *out) {
    if (!name || !out) return false;
    if (rosie_str_ieq(name, "dual") || rosie_str_ieq(name, "both")) { *out = ROSIE_MEETING_DUAL; return true; }
    if (rosie_str_ieq(name, "system") || rosie_str_ieq(name, "sys") || rosie_str_ieq(name, "loopback")) {
        *out = ROSIE_MEETING_SYSTEM; return true;
    }
    return false;
}

const char *rosie_meeting_capture_name(RosieMeetingCaptureMode mode) {
    return (mode == ROSIE_MEETING_SYSTEM) ? "system" : "dual";
}

bool rosie_subtitle_mode_parse(const char *name, RosieSubtitleMode *out) {
    if (!name || !out) return false;
    if (rosie_str_ieq(name, "off") || rosie_str_ieq(name, "false")) { *out = ROSIE_SUB_OFF; return true; }
    if (rosie_str_ieq(name, "original") || rosie_str_ieq(name, "same") || rosie_str_ieq(name, "on")) {
        *out = ROSIE_SUB_ORIGINAL; return true;
    }
    if (rosie_str_ieq(name, "translate") || rosie_str_ieq(name, "tr")) {
        *out = ROSIE_SUB_TRANSLATE; return true;
    }
    return false;
}

const char *rosie_subtitle_mode_name(RosieSubtitleMode mode) {
    switch (mode) {
        case ROSIE_SUB_ORIGINAL:  return "original";
        case ROSIE_SUB_TRANSLATE: return "translate";
        case ROSIE_SUB_OFF:
        default:                  return "off";
    }
}

double rosie_expressive_px(double u, double min_px, double max_px, double curve) {
    double lo = ROSIE_CLAMP(min_px, 10.0, 26.0);
    double hi = ROSIE_CLAMP(max_px, lo + 2.0, 48.0);
    double cv = ROSIE_CLAMP(curve, 0.4, 2.0);
    double c  = ROSIE_CLAMP(u, 0.0, 1.0);
    double base_s = 0.55 * (log1p(2.5 * c) / log1p(2.5)) + 0.45 * pow(c, 1.35);
    double shaped = pow(ROSIE_CLAMP(base_s, 0.0, 1.0), cv);
    return lo + (hi - lo) * shaped;
}

int rosie_expressive_weight(double u, double curve) {
    double cv = ROSIE_CLAMP(curve, 0.4, 2.0);
    double c  = pow(ROSIE_CLAMP(u, 0.0, 1.0), 0.70 + 0.30 * cv);
    if (c >= 0.85) return 800;
    if (c >= 0.68) return 700;
    if (c >= 0.52) return 600;
    if (c >= 0.22) return 500;
    return 400;
}

char *rosie_config_default_path(void) {
    const char *env = rosie_env("ROSIE_CONFIG");
    if (env && *env) return rosie_strdup(env);
    char *cfg_dir = rosie_user_config_dir();
    char *path = rosie_fs_join3(cfg_dir, "rosie", "config.toml");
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
    return rosie_str_trim_inplace(line);
}

static char *unquote_string(const char *raw) {
    size_t len = strlen(raw);
    if (len >= 2 && raw[0] == '\'' && raw[len - 1] == '\'') {
        return rosie_strndup(raw + 1, len - 2);
    }
    if (len >= 2 && raw[0] == '"' && raw[len - 1] == '"') {
        RosieStr out;
        rosie_str_init(&out, len);
        for (size_t i = 1; i + 1 < len; i++) {
            if (raw[i] == '\\' && i + 2 < len) {
                char next = raw[++i];
                if (next == 'n')       rosie_str_append_char(&out, '\n');
                else if (next == 't')  rosie_str_append_char(&out, '\t');
                else if (next == '"')  rosie_str_append_char(&out, '"');
                else if (next == '\\') rosie_str_append_char(&out, '\\');
                else {
                    rosie_str_append_char(&out, '\\');
                    rosie_str_append_char(&out, next);
                }
            } else {
                rosie_str_append_char(&out, raw[i]);
            }
        }
        return rosie_str_take(&out);
    }
    return rosie_strdup(raw);
}

static void named_theme_free(void *ptr) {
    RosieNamedTheme *nt = (RosieNamedTheme *)ptr;
    if (!nt) return;
    for (size_t i = 0; i < ROSIE_MAX_CUSTOM_COLORS; i++) {
        free(nt->colors[i]);
    }
    free(nt);
}

static void app_rule_free(void *ptr) {
    RosieAppRule *r = (RosieAppRule *)ptr;
    if (!r) return;
    free(r->tone);
    free(r->language);
    free(r);
}

static bool ascii_strcasestr_has(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    char *hl = rosie_utf8_tolower(hay);
    char *nl = rosie_utf8_tolower(needle);
    bool found = (hl && nl && strstr(hl, nl) != NULL);
    free(hl);
    free(nl);
    return found;
}

const RosieAppRule *rosie_config_match_app_rule(
    const RosieConfig *cfg,
    const char        *app_id,
    const char        *window_title
) {
    if (!cfg || rosie_map_count(&cfg->app_rules) == 0) return NULL;
    if (app_id && *app_id) {
        char *low = rosie_utf8_tolower(app_id);
        const RosieAppRule *exact = low ? (const RosieAppRule *)rosie_map_get(&cfg->app_rules, low) : NULL;
        free(low);
        if (exact) return exact;
    }
    for (size_t i = 0; i < cfg->app_rules.cap; i++) {
        if (cfg->app_rules.slots[i].state != 1) continue;
        const char *k = cfg->app_rules.slots[i].key;
        if ((app_id && ascii_strcasestr_has(app_id, k)) ||
            (window_title && ascii_strcasestr_has(window_title, k))) {
            return (const RosieAppRule *)cfg->app_rules.slots[i].val;
        }
    }
    return NULL;
}

const char *rosie_config_resolve_translate_target(const RosieConfig *cfg, const char *active_lang) {
    const char *prim = (cfg && cfg->primary_language && *cfg->primary_language) ? cfg->primary_language : "en";
    const char *sec  = (cfg && cfg->secondary_language && *cfg->secondary_language) ? cfg->secondary_language : "tr";
    const char *tgt  = (cfg && cfg->translate_target_lang && *cfg->translate_target_lang)
        ? cfg->translate_target_lang : "auto";
    if (!rosie_str_ieq(tgt, "auto")) return tgt;
    const char *cur = (active_lang && *active_lang) ? active_lang : prim;
    return rosie_str_ieq(cur, prim) ? sec : prim;
}

static char *normalize_trigger(const char *raw) {
    if (!raw || !*raw) return rosie_strdup("");
    char *lower = rosie_utf8_tolower(raw);
    RosieStr out;
    rosie_str_init(&out, strlen(lower) + 8);
    bool prev_space = true;

    const char *p = lower;
    uint32_t cp = 0;
    while ((cp = rosie_utf8_next(&p)) != 0) {
        if (rosie_unichar_is_space(cp)) {
            if (!prev_space) {
                rosie_str_append_char(&out, ' ');
                prev_space = true;
            }
        } else if (rosie_unichar_is_punct(cp)) {
            continue;
        } else {
            rosie_str_append_utf8(&out, cp);
            prev_space = false;
        }
    }
    free(lower);
    char *res = rosie_str_take(&out);
    return rosie_str_trim_inplace(res);
}

const char *rosie_config_match_snippet(const RosieConfig *cfg, const char *spoken) {
    if (!cfg || !spoken || !*spoken || rosie_map_count(&cfg->snippets) == 0) return NULL;
    char *norm = normalize_trigger(spoken);
    if (!norm || !*norm) {
        free(norm);
        return NULL;
    }
    const char *found = (const char *)rosie_map_get(&cfg->snippets, norm);
    free(norm);
    return found;
}

static void parse_string_array(const char *val, RosieVec *dest, size_t max_items) {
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
            rosie_vec_push(dest, rosie_strndup(start, (size_t)(p - start)));
        }
        if (quote && *p == quote) p++;
    }
}

static int parse_gpu_layers_val(const char *val) {
    if (!val || !*val) return ROSIE_GPU_LAYERS_AUTO;
    char *s = unquote_string(val);
    int res = ROSIE_GPU_LAYERS_AUTO;
    if (s) {
        if (rosie_str_ieq(s, "auto"))      res = ROSIE_GPU_LAYERS_AUTO;
        else if (rosie_str_ieq(s, "all"))  res = ROSIE_GPU_LAYERS_ALL;
        else if (rosie_str_ieq(s, "cpu"))  res = 0;
        else {
            int n = (int)strtol(s, NULL, 10);
            if (n == ROSIE_GPU_LAYERS_AUTO)     res = ROSIE_GPU_LAYERS_AUTO;
            else if (n == ROSIE_GPU_LAYERS_ALL) res = ROSIE_GPU_LAYERS_ALL;
            else                                res = ROSIE_CLAMP(n, 0, 999);
        }
        free(s);
    }
    return res;
}

static void apply_kv(RosieConfig *cfg, const char *section, const char *key, const char *val) {
    if (rosie_str_eq(section, "") || rosie_str_eq(section, "hud")) {
        if (rosie_str_eq(key, "position")) {
            char *s = unquote_string(val);
            rosie_position_parse(s, &cfg->position);
            free(s);
        } else if (rosie_str_eq(key, "palette")) {
            char *s = unquote_string(val);
            rosie_palette_parse(s, &cfg->palette);
            free(s);
        } else if (rosie_str_eq(key, "glow_intensity")) {
            cfg->glow_intensity = ROSIE_CLAMP(rosie_parse_double_c(val), 0.0, 1.8);
        } else if (rosie_str_eq(key, "edge_margin_px")) {
            cfg->edge_margin_px = ROSIE_CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (rosie_str_eq(key, "side_margin_px")) {
            cfg->side_margin_px = ROSIE_CLAMP((int)strtol(val, NULL, 10), 8, 200);
        } else if (rosie_str_eq(key, "auto_hide_secs")) {
            cfg->auto_hide_secs = ROSIE_CLAMP(rosie_parse_double_c(val), 1.0, 15.0);
        } else if (rosie_str_eq(key, "double_tap_ms")) {
            cfg->double_tap_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 150, 900);
        } else if (rosie_str_eq(key, "custom_colors")) {
            RosieVec tmp;
            rosie_vec_init(&tmp, free);
            parse_string_array(val, &tmp, ROSIE_MAX_CUSTOM_COLORS);
            for (size_t i = 0; i < cfg->custom_color_count; i++) {
                free(cfg->custom_colors[i]);
                cfg->custom_colors[i] = NULL;
            }
            cfg->custom_color_count = tmp.len;
            for (size_t i = 0; i < tmp.len; i++) {
                cfg->custom_colors[i] = rosie_strdup((const char *)tmp.items[i]);
            }
            rosie_vec_clear(&tmp);
        }
    }

    if (rosie_str_eq(section, "llm") || rosie_str_eq(section, "postprocess")) {
        if (rosie_str_eq(key, "provider")) {
            char *s = unquote_string(val);
            if (s && *s) { free(cfg->llm_provider); cfg->llm_provider = s; }
            else free(s);
        } else if (rosie_str_eq(key, "url")) {
            free(cfg->llm_url);
            cfg->llm_url = unquote_string(val);
        } else if (rosie_str_eq(key, "model")) {
            free(cfg->llm_model);
            cfg->llm_model = unquote_string(val);
        } else if (rosie_str_eq(key, "gguf_path")) {
            free(cfg->llm_gguf_path);
            cfg->llm_gguf_path = unquote_string(val);
        } else if (rosie_str_eq(key, "mmproj_path")) {
            free(cfg->llm_mmproj_path);
            cfg->llm_mmproj_path = unquote_string(val);
        } else if (rosie_str_eq(key, "cleanup_mode")) {
            char *s = unquote_string(val);
            rosie_cleanup_mode_parse(s, &cfg->cleanup_mode);
            free(s);
        } else if (rosie_str_eq(key, "timeout_ms")) {
            cfg->llm_timeout_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 1000, 60000);
        } else if (rosie_str_eq(key, "n_ctx")) {
            cfg->llm_n_ctx = ROSIE_CLAMP((int)strtol(val, NULL, 10), 512, 32768);
        } else if (rosie_str_eq(key, "gpu_layers")) {
            cfg->llm_gpu_layers = parse_gpu_layers_val(val);
        } else if (rosie_str_eq(key, "ram_offload")) {
            cfg->llm_ram_offload = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vram_reserve_mb")) {
            cfg->llm_vram_reserve_mb = ROSIE_CLAMP((int)strtol(val, NULL, 10), 256, 8192);
        } else if (rosie_str_eq(key, "threads")) {
            cfg->llm_threads = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (rosie_str_eq(key, "idle_unload_secs")) {
            cfg->llm_idle_unload_secs = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 86400);
        } else if (rosie_str_eq(key, "use_gpu")) {
            cfg->llm_use_gpu = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "on_demand_loading")) {
            cfg->llm_on_demand_loading = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "disable_thinking")) {
            cfg->llm_disable_thinking = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "chat_thinking")) {
            cfg->llm_chat_thinking = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "speculative")) {
            cfg->llm_speculative = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "kv_cache")) {
            char *s = unquote_string(val);
            if (s && *s) {
                free(cfg->llm_kv_cache);
                cfg->llm_kv_cache = s;
            } else {
                free(s);
            }
        } else if (rosie_str_eq(key, "app_aware")) {
            cfg->app_aware = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "screen_context")) {
            cfg->llm_screen_context = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vocabulary")) {
            rosie_vec_reset(&cfg->vocabulary);
            parse_string_array(val, &cfg->vocabulary, ROSIE_MAX_VOCAB_ITEMS);
        }
    }

    if (rosie_str_eq(section, "audio")) {
        if (rosie_str_eq(key, "device")) {
            free(cfg->audio_device);
            cfg->audio_device = unquote_string(val);
        } else if (rosie_str_eq(key, "noise_gate_db")) {
            cfg->audio_noise_gate_db = ROSIE_CLAMP(rosie_parse_double_c(val), -70.0, -10.0);
        } else if (rosie_str_eq(key, "ceiling_db")) {
            cfg->audio_ceiling_db = ROSIE_CLAMP(rosie_parse_double_c(val), -24.0, 0.0);
        } else if (rosie_str_eq(key, "gain")) {
            cfg->audio_gain = ROSIE_CLAMP(rosie_parse_double_c(val), 0.2, 4.0);
        } else if (rosie_str_eq(key, "auto_pause_media")) {
            cfg->audio_auto_pause_media = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "sound_effects")) {
            cfg->audio_sound_effects = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "sound_volume")) {
            cfg->audio_sound_volume = ROSIE_CLAMP(rosie_parse_double_c(val), 0.0, 1.0);
        }
    }

    if (rosie_str_eq(section, "asr")) {
        if (rosie_str_eq(key, "model")) {
            free(cfg->asr_model);
            cfg->asr_model = unquote_string(val);
        } else if (rosie_str_eq(key, "max_duration_secs")) {
            cfg->asr_max_duration_secs = ROSIE_CLAMP((int)strtol(val, NULL, 10), 15, 3600);
        } else if (rosie_str_eq(key, "threads")) {
            cfg->asr_threads = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (rosie_str_eq(key, "idle_unload_secs")) {
            cfg->asr_idle_unload_secs = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 86400);
        } else if (rosie_str_eq(key, "use_gpu")) {
            cfg->asr_use_gpu = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "on_demand_loading")) {
            cfg->asr_on_demand_loading = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "restore_clipboard")) {
            cfg->asr_restore_clipboard = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "trailing_space")) {
            cfg->asr_trailing_space = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "preview")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->preview_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "model")) {
            free(cfg->preview_model);
            cfg->preview_model = unquote_string(val);
        } else if (rosie_str_eq(key, "language")) {
            free(cfg->preview_language);
            cfg->preview_language = unquote_string(val);
        } else if (rosie_str_eq(key, "expressive_text")) {
            char *s = unquote_string(val);
            rosie_expressive_parse(s, &cfg->preview_expressive);
            free(s);
        } else if (rosie_str_eq(key, "expressive_min_px")) {
            cfg->preview_expr_min_px = ROSIE_CLAMP(rosie_parse_double_c(val), 10.0, 24.0);
        } else if (rosie_str_eq(key, "expressive_max_px")) {
            cfg->preview_expr_max_px = ROSIE_CLAMP(rosie_parse_double_c(val), 18.0, 46.0);
        } else if (rosie_str_eq(key, "expressive_curve")) {
            cfg->preview_expr_curve = ROSIE_CLAMP(rosie_parse_double_c(val), 0.4, 2.0);
        } else if (rosie_str_eq(key, "interval_ms")) {
            cfg->preview_interval_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 250, 3000);
        } else if (rosie_str_eq(key, "threads")) {
            cfg->preview_threads = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 32);
        } else if (rosie_str_eq(key, "use_gpu")) {
            cfg->preview_use_gpu = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "language")) {
        if (rosie_str_eq(key, "primary")) {
            free(cfg->primary_language);
            cfg->primary_language = unquote_string(val);
        } else if (rosie_str_eq(key, "secondary")) {
            free(cfg->secondary_language);
            cfg->secondary_language = unquote_string(val);
        }
    }

    if (rosie_str_eq(section, "translate")) {
        if (rosie_str_eq(key, "target")) {
            free(cfg->translate_target_lang);
            cfg->translate_target_lang = unquote_string(val);
        }
    }

    if (rosie_str_starts_with(section, "apps.") && section[5] != '\0') {
        char *app_key = rosie_utf8_tolower(section + 5);
        if (app_key && *app_key) {
            RosieAppRule *r = (RosieAppRule *)rosie_map_get(&cfg->app_rules, app_key);
            if (!r) {
                r = (RosieAppRule *)calloc(1, sizeof(RosieAppRule));
                if (r) {
                    r->cleanup_mode    = -1;
                    r->trailing_space  = -1;
                    r->drop_end_period = -1;
                    rosie_map_set(&cfg->app_rules, app_key, r);
                }
            }
            if (r) {
                if (rosie_str_eq(key, "cleanup_mode")) {
                    char *s = unquote_string(val);
                    RosieCleanupMode cm = ROSIE_CLEANUP_FAITHFUL;
                    if (rosie_cleanup_mode_parse(s, &cm)) r->cleanup_mode = (int)cm;
                    free(s);
                } else if (rosie_str_eq(key, "trailing_space")) {
                    r->trailing_space = rosie_str_ieq(val, "true") ? 1 : 0;
                } else if (rosie_str_eq(key, "drop_end_period")) {
                    r->drop_end_period = rosie_str_ieq(val, "true") ? 1 : 0;
                } else if (rosie_str_eq(key, "tone")) {
                    free(r->tone);
                    r->tone = unquote_string(val);
                } else if (rosie_str_eq(key, "language")) {
                    free(r->language);
                    r->language = unquote_string(val);
                }
            }
        }
        free(app_key);
    }

    if (rosie_str_eq(section, "themes")) {
        char *raw_name = unquote_string(key);
        char *name = rosie_utf8_tolower(raw_name);
        free(raw_name);
        rosie_str_trim_inplace(name);

        RosieVec tmp;
        rosie_vec_init(&tmp, free);
        parse_string_array(val, &tmp, ROSIE_MAX_CUSTOM_COLORS);
        if (name && *name && tmp.len > 0) {
            RosieNamedTheme *nt = (RosieNamedTheme *)calloc(1, sizeof(RosieNamedTheme));
            if (nt) {
                nt->count = tmp.len;
                for (size_t i = 0; i < tmp.len; i++) {
                    nt->colors[i] = rosie_strdup((const char *)tmp.items[i]);
                }
                rosie_map_set(&cfg->named_themes, name, nt);
            }
        }
        rosie_vec_clear(&tmp);
        free(name);
    }

    if (rosie_str_eq(section, "language.themes")) {
        char *raw_lang = unquote_string(key);
        char *raw_thm  = unquote_string(val);
        char *lang = rosie_utf8_tolower(raw_lang);
        char *thm  = rosie_utf8_tolower(raw_thm);
        free(raw_lang);
        free(raw_thm);
        rosie_str_trim_inplace(lang);
        rosie_str_trim_inplace(thm);
        if (lang && *lang && thm && *thm) {
            rosie_map_set(&cfg->lang_themes, lang, thm);
        } else {
            free(thm);
        }
        free(lang);
    }

    if (rosie_str_eq(section, "history")) {
        if (rosie_str_eq(key, "ram_limit")) {
            cfg->history_ram_limit = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 10000);
        } else if (rosie_str_eq(key, "disk_enabled")) {
            cfg->history_disk_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "disk_limit")) {
            cfg->history_disk_limit = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 50000);
        }
    }

    if (rosie_str_eq(section, "wake")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->wake_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "model")) {
            free(cfg->wake_model);
            cfg->wake_model = unquote_string(val);
        } else if (rosie_str_eq(key, "threshold")) {
            cfg->wake_threshold = ROSIE_CLAMP(rosie_parse_double_c(val), 0.10, 0.99);
        } else if (rosie_str_eq(key, "cooldown_ms")) {
            cfg->wake_cooldown_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 500, 10000);
        } else if (rosie_str_eq(key, "verify_audio")) {
            cfg->wake_verify_audio = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "auto_stop") || rosie_str_eq(key, "auto_stop_enabled")) {
            cfg->auto_stop_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "auto_stop_silence_ms")) {
            cfg->auto_stop_silence_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 400, 15000);
        } else if (rosie_str_eq(key, "auto_stop_max_wait_ms")) {
            cfg->auto_stop_max_wait_ms = ROSIE_CLAMP((int)strtol(val, NULL, 10), 1500, 30000);
        } else if (rosie_str_eq(key, "auto_stop_on_toggle")) {
            cfg->auto_stop_on_toggle = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "commands")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->commands_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "trailing_send")) {
            cfg->commands_trailing_send = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "game_mode")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->game_mode_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vram_pressure_pct")) {
            cfg->game_mode_vram_pressure_pct = ROSIE_CLAMP((int)strtol(val, NULL, 10), 40, 98);
        } else if (rosie_str_eq(key, "processes")) {
            rosie_vec_reset(&cfg->game_mode_processes);
            parse_string_array(val, &cfg->game_mode_processes, 64);
        }
    }

    if (rosie_str_eq(section, "snippets")) {
        char *raw_key  = unquote_string(key);
        char *norm_key = normalize_trigger(raw_key);
        char *expanded = unquote_string(val);
        free(raw_key);
        if (norm_key && *norm_key && expanded && *expanded) {
            rosie_map_set(&cfg->snippets, norm_key, expanded);
        } else {
            free(expanded);
        }
        free(norm_key);
    }

    if (rosie_str_eq(section, "server")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->server_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "bind")) {
            free(cfg->server_bind);
            cfg->server_bind = unquote_string(val);
        } else if (rosie_str_eq(key, "public_host")) {
            free(cfg->server_public_host);
            cfg->server_public_host = unquote_string(val);
        } else if (rosie_str_eq(key, "port")) {
            cfg->server_port = ROSIE_CLAMP((int)strtol(val, NULL, 10), 1024, 65535);
        } else if (rosie_str_eq(key, "token")) {
            free(cfg->server_token);
            cfg->server_token = unquote_string(val);
        } else if (rosie_str_eq(key, "pq_pin")) {
            free(cfg->server_pq_pin);
            cfg->server_pq_pin = unquote_string(val);
        } else if (rosie_str_eq(key, "allow_wake_from_idle")) {
            cfg->server_allow_wake_from_idle = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "pause_in_game_mode")) {
            cfg->server_pause_in_game_mode = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "privacy")) {
        if (rosie_str_eq(key, "auto_hush")) {
            cfg->privacy_auto_hush = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "incognito")) {
            cfg->privacy_incognito = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "idle_lock_min")) {
            cfg->privacy_idle_lock_min = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 1440);
        } else if (rosie_str_eq(key, "quiet_hours")) {
            cfg->privacy_quiet_hours = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "quiet_start_hour")) {
            cfg->privacy_quiet_start_hour = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 23);
        } else if (rosie_str_eq(key, "quiet_end_hour")) {
            cfg->privacy_quiet_end_hour = ROSIE_CLAMP((int)strtol(val, NULL, 10), 0, 23);
        } else if (rosie_str_eq(key, "vault_encrypt_default")) {
            cfg->vault_encrypt_default = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "remote")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->remote_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "host")) {
            free(cfg->remote_host);
            cfg->remote_host = unquote_string(val);
        } else if (rosie_str_eq(key, "port")) {
            cfg->remote_port = ROSIE_CLAMP((int)strtol(val, NULL, 10), 1, 65535);
        } else if (rosie_str_eq(key, "token")) {
            free(cfg->remote_token);
            cfg->remote_token = unquote_string(val);
        } else if (rosie_str_eq(key, "cert_pin")) {
            free(cfg->remote_cert_pin);
            cfg->remote_cert_pin = unquote_string(val);
        } else if (rosie_str_eq(key, "codec")) {
            char *s = unquote_string(val);
            rosie_net_codec_parse(s, &cfg->remote_codec);
            free(s);
        } else if (rosie_str_eq(key, "auto_fallback")) {
            cfg->remote_auto_fallback = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "meeting")) {
        if (rosie_str_eq(key, "capture") || rosie_str_eq(key, "capture_mode")) {
            char *s = unquote_string(val);
            rosie_meeting_capture_parse(s, &cfg->meeting_capture_mode);
            free(s);
        } else if (rosie_str_eq(key, "archive_audio")) {
            cfg->meeting_archive_audio = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "template")) {
            free(cfg->meeting_template);
            cfg->meeting_template = unquote_string(val);
        } else if (rosie_str_eq(key, "call_nudge")) {
            cfg->meeting_call_nudge = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "subtitles")) {
            char *s = unquote_string(val);
            rosie_subtitle_mode_parse(s, &cfg->meeting_subtitles);
            free(s);
        } else if (rosie_str_eq(key, "diarize")) {
            cfg->meeting_diarize = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "live_indicator")) {
            cfg->meeting_indicator = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "export_dir")) {
            free(cfg->meeting_export_dir);
            char *s = unquote_string(val);
            cfg->meeting_export_dir = (s && *s) ? s : (free(s), NULL);
        }
    }

    if (rosie_str_eq(section, "meeting.templates")) {
        char *rk = unquote_string(key);
        char *tk = rosie_utf8_tolower(rk);
        free(rk);
        char *tv = unquote_string(val);
        if (tk && *tk && tv && *tv) {
            rosie_map_set(&cfg->meeting_templates, tk, tv);
        } else {
            free(tv);
        }
        free(tk);
    }

    if (rosie_str_eq(section, "shortcuts")) {
        RosieShortcutId sid = ROSIE_SC_MEETING_HUB;
        if (rosie_shortcut_id_from_key(key, &sid)) {
            free(cfg->shortcuts[sid]);
            cfg->shortcuts[sid] = unquote_string(val);
        }
    }

    if (rosie_str_eq(section, "agent")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->agent_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "max_steps")) {
            int ms = (int)strtol(val, NULL, 10);
            cfg->agent_max_steps = (ms <= 0) ? 0 : ROSIE_CLAMP(ms, 4, 80);
        } else if (rosie_str_eq(key, "ocr_enabled")) {
            cfg->agent_ocr_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_specialist")) {
            cfg->agent_vision_specialist = rosie_str_ieq(val, "true");
            free(cfg->agent_vision_model);
            cfg->agent_vision_model = rosie_strdup(cfg->agent_vision_specialist ? "auto" : "off");
        } else if (rosie_str_eq(key, "vision_model")) {
            char *s = unquote_string(val);
            if (s && *s) {
                free(cfg->agent_vision_model);
                cfg->agent_vision_model = s;
                cfg->agent_vision_specialist = !rosie_str_ieq(s, "off");
            } else {
                free(s);
            }
        } else if (rosie_str_eq(key, "vision_gpu_layers")) {
            cfg->agent_vision_gpu_layers = parse_gpu_layers_val(val);
        } else if (rosie_str_eq(key, "brain_model")) {
            char *s = unquote_string(val);
            if (s && *s) {
                free(cfg->agent_brain_model);
                cfg->agent_brain_model = s;
            } else {
                free(s);
            }
        } else if (rosie_str_eq(key, "brain_ctx")) {
            cfg->agent_brain_ctx = ROSIE_CLAMP((int)strtol(val, NULL, 10), 2048, 32768);
        } else if (rosie_str_eq(key, "brain_gpu_layers")) {
            cfg->agent_brain_gpu_layers = parse_gpu_layers_val(val);
        } else if (rosie_str_eq(key, "brain_idle_secs")) {
            cfg->agent_brain_idle_secs = ROSIE_CLAMP((int)strtol(val, NULL, 10), 15, 3600);
        } else if (rosie_str_eq(key, "vision_max_side")) {
            int ms = (int)strtol(val, NULL, 10);
            cfg->agent_vision_max_side = (ms <= 0) ? 0 : ROSIE_CLAMP(ms, 640, 4096);
        } else if (rosie_str_eq(key, "vision_max_tokens")) {
            int mt = (int)strtol(val, NULL, 10);
            cfg->agent_vision_max_tokens = (mt <= 0) ? 0 : ROSIE_CLAMP(mt, 70, 8192);
        } else if (rosie_str_eq(key, "vision_entropy_gate")) {
            cfg->agent_vision_entropy_gate = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_cascade")) {
            cfg->agent_vision_cascade = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_ocr_propose")) {
            cfg->agent_vision_ocr_propose = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_4k_quadrants")) {
            cfg->agent_vision_4k_quadrants = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_hover_verify")) {
            cfg->agent_vision_hover_verify = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_micro_zoom")) {
            cfg->agent_vision_micro_zoom = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_geom_router")) {
            cfg->agent_vision_geom_router = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_ocr_anchor")) {
            cfg->agent_vision_ocr_anchor = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_ocr_fastpath")) {
            cfg->agent_vision_ocr_fastpath = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_click_verify")) {
            cfg->agent_vision_click_verify = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_foveal_kv")) {
            cfg->agent_vision_foveal_kv = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_beam_search")) {
            cfg->agent_vision_beam_search = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_backtrack")) {
            cfg->agent_vision_backtrack = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "vision_prior_expand")) {
            cfg->agent_vision_prior_expand = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "uijit_enabled")) {
            cfg->agent_uijit_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "watch_notify")) {
            cfg->agent_watch_notify = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "safety_tier")) {
            char *s = unquote_string(val);
            if (s && *s) { free(cfg->agent_safety_tier); cfg->agent_safety_tier = s; }
            else free(s);
        } else if (rosie_str_eq(key, "bridge_enabled")) {
            cfg->agent_bridge_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "bridge_port")) {
            cfg->agent_bridge_port = ROSIE_CLAMP((int)strtol(val, NULL, 10), 1024, 65535);
        } else if (rosie_str_eq(key, "escalate_model")) {
            free(cfg->agent_escalate_model);
            cfg->agent_escalate_model = unquote_string(val);
        } else if (rosie_str_eq(key, "escalate_url")) {
            free(cfg->agent_escalate_url);
            cfg->agent_escalate_url = unquote_string(val);
        } else if (rosie_str_eq(key, "escalate_api_key")) {
            free(cfg->agent_escalate_api_key);
            cfg->agent_escalate_api_key = unquote_string(val);
        } else if (rosie_str_eq(key, "task_auto_split")) {
            cfg->agent_task_auto_split = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "task_checkpoints")) {
            cfg->agent_task_checkpoints = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "tts")) {
        if (rosie_str_eq(key, "enabled")) {
            cfg->tts_enabled = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "engine")) {
            char *s = unquote_string(val);
            if (s && *s) { free(cfg->tts_engine); cfg->tts_engine = s; }
            else free(s);
        } else if (rosie_str_eq(key, "model_dir")) {
            free(cfg->tts_model_dir);
            char *s = unquote_string(val);
            cfg->tts_model_dir = (s && *s) ? s : (free(s), NULL);
        } else if (rosie_str_eq(key, "voice")) {
            char *s = unquote_string(val);
            if (s && *s) { free(cfg->tts_voice); cfg->tts_voice = s; }
            else free(s);
        } else if (rosie_str_eq(key, "speed")) {
            cfg->tts_speed = ROSIE_CLAMP(rosie_parse_double_c(val), 0.75, 1.50);
        } else if (rosie_str_eq(key, "volume")) {
            cfg->tts_volume = ROSIE_CLAMP(rosie_parse_double_c(val), 0.10, 1.00);
        } else if (rosie_str_eq(key, "steps")) {
            cfg->tts_steps = ROSIE_CLAMP((int)strtol(val, NULL, 10), 2, 10);
        } else if (rosie_str_eq(key, "speak_ask")) {
            cfg->tts_speak_ask = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "speak_notify")) {
            cfg->tts_speak_notify = rosie_str_ieq(val, "true");
        } else if (rosie_str_eq(key, "auto_listen")) {
            cfg->tts_auto_listen = rosie_str_ieq(val, "true");
        }
    }

    if (rosie_str_eq(section, "debug")) {
        if (rosie_str_eq(key, "mascot_hud")) {
            char *s = unquote_string(val);
            rosie_mascot_hud_parse(s, &cfg->debug_mascot_hud);
            free(s);
        } else if (rosie_str_eq(key, "mascot_color")) {
            char *s = unquote_string(val);
            rosie_mascot_color_parse(s, &cfg->debug_mascot_color);
            free(s);
        } else if (rosie_str_eq(key, "cu_radar")) {
            cfg->debug_cu_radar = rosie_str_ieq(val, "true");
        }
    }
}

void rosie_config_clear(RosieConfig *cfg) {
    if (!cfg) return;
    for (size_t i = 0; i < ROSIE_MAX_CUSTOM_COLORS; i++) {
        free(cfg->custom_colors[i]);
        cfg->custom_colors[i] = NULL;
    }
    cfg->custom_color_count = 0;
    free(cfg->llm_provider);       cfg->llm_provider = NULL;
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
    free(cfg->server_pq_pin);      cfg->server_pq_pin = NULL;
    free(cfg->remote_host);        cfg->remote_host = NULL;
    free(cfg->remote_token);       cfg->remote_token = NULL;
    free(cfg->remote_cert_pin);    cfg->remote_cert_pin = NULL;
    free(cfg->meeting_template);   cfg->meeting_template = NULL;
    free(cfg->meeting_export_dir); cfg->meeting_export_dir = NULL;
    free(cfg->agent_vision_model); cfg->agent_vision_model = NULL;
    free(cfg->agent_brain_model);  cfg->agent_brain_model  = NULL;
    free(cfg->agent_safety_tier);  cfg->agent_safety_tier = NULL;
    free(cfg->agent_escalate_model);   cfg->agent_escalate_model = NULL;
    free(cfg->agent_escalate_url);     cfg->agent_escalate_url = NULL;
    free(cfg->agent_escalate_api_key); cfg->agent_escalate_api_key = NULL;
    free(cfg->tts_engine);         cfg->tts_engine = NULL;
    free(cfg->tts_model_dir);      cfg->tts_model_dir = NULL;
    free(cfg->tts_voice);          cfg->tts_voice = NULL;
    rosie_map_clear(&cfg->meeting_templates);
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        free(cfg->shortcuts[i]);
        cfg->shortcuts[i] = NULL;
    }
    rosie_map_clear(&cfg->named_themes);
    rosie_map_clear(&cfg->lang_themes);
    rosie_map_clear(&cfg->app_rules);
    rosie_vec_clear(&cfg->game_mode_processes);
    rosie_vec_clear(&cfg->vocabulary);
    rosie_map_clear(&cfg->snippets);
}

static char *cfg_dup_opt_str(const char *s) {
    return s ? rosie_strdup(s) : NULL;
}

static void cfg_clone_str_vec(RosieVec *dst, const RosieVec *src) {
    rosie_vec_init(dst, free);
    if (!src || !src->items) return;
    for (size_t i = 0; i < src->len; i++) {
        const char *item = (const char *)src->items[i];
        if (item) rosie_vec_push(dst, rosie_strdup(item));
    }
}

static void cfg_clone_str_map(RosieMap *dst, const RosieMap *src) {
    rosie_map_init(dst, free);
    if (!src || !src->slots) return;
    for (size_t i = 0; i < src->cap; i++) {
        if (src->slots[i].state != 1 || !src->slots[i].key) continue;
        const char *val = (const char *)src->slots[i].val;
        rosie_map_set(dst, src->slots[i].key, val ? rosie_strdup(val) : NULL);
    }
}

static void cfg_clone_named_themes(RosieMap *dst, const RosieMap *src) {
    rosie_map_init(dst, named_theme_free);
    if (!src || !src->slots) return;
    for (size_t i = 0; i < src->cap; i++) {
        if (src->slots[i].state != 1 || !src->slots[i].key) continue;
        const RosieNamedTheme *snt = (const RosieNamedTheme *)src->slots[i].val;
        if (!snt) continue;
        RosieNamedTheme *dnt = (RosieNamedTheme *)calloc(1u, sizeof(RosieNamedTheme));
        if (!dnt) continue;
        dnt->count = snt->count;
        for (size_t c = 0; c < ROSIE_MAX_CUSTOM_COLORS; c++) {
            dnt->colors[c] = cfg_dup_opt_str(snt->colors[c]);
        }
        rosie_map_set(dst, src->slots[i].key, dnt);
    }
}

static void cfg_clone_app_rules(RosieMap *dst, const RosieMap *src) {
    rosie_map_init(dst, app_rule_free);
    if (!src || !src->slots) return;
    for (size_t i = 0; i < src->cap; i++) {
        if (src->slots[i].state != 1 || !src->slots[i].key) continue;
        const RosieAppRule *sr = (const RosieAppRule *)src->slots[i].val;
        if (!sr) continue;
        RosieAppRule *dr = (RosieAppRule *)calloc(1u, sizeof(RosieAppRule));
        if (!dr) continue;
        dr->cleanup_mode    = sr->cleanup_mode;
        dr->trailing_space  = sr->trailing_space;
        dr->drop_end_period = sr->drop_end_period;
        dr->tone            = cfg_dup_opt_str(sr->tone);
        dr->language        = cfg_dup_opt_str(sr->language);
        rosie_map_set(dst, src->slots[i].key, dr);
    }
}

void rosie_config_clone(RosieConfig *dst, const RosieConfig *src) {
    if (!dst || dst == src) return;
    rosie_config_clear(dst);
    memset(dst, 0, sizeof(*dst));
    if (!src) return;

    /* Copy all scalar/enum/bool/numeric fields first. */
    *dst = *src;

    /* Immediately zero every pointer & collection slot so zero shallow pointers can survive. */
    for (size_t i = 0; i < ROSIE_MAX_CUSTOM_COLORS; i++) dst->custom_colors[i] = NULL;
    dst->llm_provider           = NULL;
    dst->llm_url                = NULL;
    dst->llm_model              = NULL;
    dst->llm_gguf_path          = NULL;
    dst->llm_mmproj_path        = NULL;
    dst->llm_kv_cache           = NULL;
    dst->audio_device           = NULL;
    dst->asr_model              = NULL;
    dst->preview_model          = NULL;
    dst->preview_language       = NULL;
    dst->primary_language       = NULL;
    dst->secondary_language     = NULL;
    dst->translate_target_lang  = NULL;
    memset(&dst->app_rules,           0, sizeof(dst->app_rules));
    memset(&dst->named_themes,        0, sizeof(dst->named_themes));
    memset(&dst->lang_themes,         0, sizeof(dst->lang_themes));
    dst->wake_model             = NULL;
    memset(&dst->game_mode_processes, 0, sizeof(dst->game_mode_processes));
    memset(&dst->vocabulary,          0, sizeof(dst->vocabulary));
    memset(&dst->snippets,            0, sizeof(dst->snippets));
    dst->server_bind            = NULL;
    dst->server_public_host     = NULL;
    dst->server_token           = NULL;
    dst->server_pq_pin          = NULL;
    dst->remote_host            = NULL;
    dst->remote_token           = NULL;
    dst->remote_cert_pin        = NULL;
    dst->meeting_template       = NULL;
    dst->meeting_export_dir     = NULL;
    memset(&dst->meeting_templates,   0, sizeof(dst->meeting_templates));
    for (int i = 0; i < ROSIE_SC_COUNT; i++) dst->shortcuts[i] = NULL;
    dst->agent_vision_model     = NULL;
    dst->agent_brain_model      = NULL;
    dst->agent_safety_tier      = NULL;
    dst->agent_escalate_model   = NULL;
    dst->agent_escalate_url     = NULL;
    dst->agent_escalate_api_key = NULL;
    dst->tts_engine             = NULL;
    dst->tts_model_dir          = NULL;
    dst->tts_voice              = NULL;

    /* Deep-copy every heap string, array, vector, and map field. */
    for (size_t i = 0; i < ROSIE_MAX_CUSTOM_COLORS; i++) {
        dst->custom_colors[i] = cfg_dup_opt_str(src->custom_colors[i]);
    }
    dst->llm_provider           = cfg_dup_opt_str(src->llm_provider);
    dst->llm_url                = cfg_dup_opt_str(src->llm_url);
    dst->llm_model              = cfg_dup_opt_str(src->llm_model);
    dst->llm_gguf_path          = cfg_dup_opt_str(src->llm_gguf_path);
    dst->llm_mmproj_path        = cfg_dup_opt_str(src->llm_mmproj_path);
    dst->llm_kv_cache           = cfg_dup_opt_str(src->llm_kv_cache);
    dst->audio_device           = cfg_dup_opt_str(src->audio_device);
    dst->asr_model              = cfg_dup_opt_str(src->asr_model);
    dst->preview_model          = cfg_dup_opt_str(src->preview_model);
    dst->preview_language       = cfg_dup_opt_str(src->preview_language);
    dst->primary_language       = cfg_dup_opt_str(src->primary_language);
    dst->secondary_language     = cfg_dup_opt_str(src->secondary_language);
    dst->translate_target_lang  = cfg_dup_opt_str(src->translate_target_lang);
    cfg_clone_app_rules(&dst->app_rules, &src->app_rules);
    cfg_clone_named_themes(&dst->named_themes, &src->named_themes);
    cfg_clone_str_map(&dst->lang_themes, &src->lang_themes);
    dst->wake_model             = cfg_dup_opt_str(src->wake_model);
    cfg_clone_str_vec(&dst->game_mode_processes, &src->game_mode_processes);
    cfg_clone_str_vec(&dst->vocabulary, &src->vocabulary);
    cfg_clone_str_map(&dst->snippets, &src->snippets);
    dst->server_bind            = cfg_dup_opt_str(src->server_bind);
    dst->server_public_host     = cfg_dup_opt_str(src->server_public_host);
    dst->server_token           = cfg_dup_opt_str(src->server_token);
    dst->server_pq_pin          = cfg_dup_opt_str(src->server_pq_pin);
    dst->remote_host            = cfg_dup_opt_str(src->remote_host);
    dst->remote_token           = cfg_dup_opt_str(src->remote_token);
    dst->remote_cert_pin        = cfg_dup_opt_str(src->remote_cert_pin);
    dst->meeting_template       = cfg_dup_opt_str(src->meeting_template);
    dst->meeting_export_dir     = cfg_dup_opt_str(src->meeting_export_dir);
    cfg_clone_str_map(&dst->meeting_templates, &src->meeting_templates);
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        dst->shortcuts[i] = cfg_dup_opt_str(src->shortcuts[i]);
    }
    dst->agent_vision_model     = cfg_dup_opt_str(src->agent_vision_model);
    dst->agent_brain_model      = cfg_dup_opt_str(src->agent_brain_model);
    dst->agent_safety_tier      = cfg_dup_opt_str(src->agent_safety_tier);
    dst->agent_escalate_model   = cfg_dup_opt_str(src->agent_escalate_model);
    dst->agent_escalate_url     = cfg_dup_opt_str(src->agent_escalate_url);
    dst->agent_escalate_api_key = cfg_dup_opt_str(src->agent_escalate_api_key);
    dst->tts_engine             = cfg_dup_opt_str(src->tts_engine);
    dst->tts_model_dir          = cfg_dup_opt_str(src->tts_model_dir);
    dst->tts_voice              = cfg_dup_opt_str(src->tts_voice);
}

void rosie_config_load(
    RosieConfig *cfg,
    const char  *config_path,
    const char  *position_override,
    const char  *palette_override
) {
    rosie_config_clear(cfg);
    *cfg = (RosieConfig){
        .position               = ROSIE_POS_BOTTOM_CENTER,
        .palette                = ROSIE_PAL_ROSE,
        .cleanup_mode           = ROSIE_CLEANUP_FAITHFUL,
        .preview_expressive     = ROSIE_EXPR_CHAR,
        .glow_intensity         = 1.0,
        .edge_margin_px         = 26,
        .side_margin_px         = 28,
        .auto_hide_secs         = 4.0,
        .double_tap_ms          = 420,
        .app_aware              = true,
        .llm_provider           = rosie_strdup("local"),
        .llm_url                = rosie_strdup(ROSIE_DEFAULT_LLM_URL),
        .llm_model              = rosie_strdup(ROSIE_DEFAULT_LLM_MODEL),
        .llm_gguf_path          = NULL,
        .llm_mmproj_path        = NULL,
        .llm_timeout_ms         = 15000,
        .llm_n_ctx              = 4096,
        .llm_gpu_layers              = ROSIE_GPU_LAYERS_AUTO,
        .llm_ram_offload             = true,
        .llm_vram_reserve_mb         = 1024,
        .llm_threads                 = 0,
#ifdef _WIN32
        .llm_idle_unload_secs        = 300,
#else
        .llm_idle_unload_secs        = 0,
#endif
        .llm_use_gpu                 = true,
        .llm_on_demand_loading  = false,
        .llm_disable_thinking        = true,
        .llm_chat_thinking           = true,
        .llm_speculative             = true,
        .llm_kv_cache                = rosie_strdup("f16"),
        .llm_screen_context          = false,
        .audio_device                = NULL,
        .audio_noise_gate_db         = -32.0,
        .audio_ceiling_db       = -8.0,
        .audio_gain             = 1.0,
        .audio_auto_pause_media = true,
        .audio_sound_effects    = true,
        .audio_sound_volume     = 0.45,
        .asr_model              = rosie_strdup("large-v3-turbo"),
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
        .preview_model          = rosie_strdup(ROSIE_DEFAULT_PREVIEW_MODEL),
        .preview_language       = rosie_strdup("auto"),
        .preview_interval_ms    = 550,
        .preview_threads        = 0,
        .preview_use_gpu        = true,
        .preview_expr_min_px    = 16.0,
        .preview_expr_max_px    = 29.0,
        .preview_expr_curve     = 1.0,
        .primary_language       = rosie_strdup("en"),
        .secondary_language     = rosie_strdup("tr"),
        .translate_target_lang  = rosie_strdup("auto"),
        .history_ram_limit      = 20,
        .history_disk_enabled   = false,
        .history_disk_limit     = 100,
        .wake_enabled           = false,
        .wake_model             = rosie_strdup("hey_rosie"),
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
        .server_bind                 = rosie_strdup("0.0.0.0"),
        .server_public_host          = rosie_strdup(""),
        .server_port                 = 7878,
        .server_token                = rosie_strdup(""),
        .server_pq_pin               = rosie_strdup(""),
        .server_allow_wake_from_idle = true,
        .server_pause_in_game_mode   = true,
        .privacy_auto_hush           = true,
        .privacy_incognito           = false,
        .privacy_idle_lock_min       = 10,
        .privacy_quiet_hours         = false,
        .privacy_quiet_start_hour    = 22,
        .privacy_quiet_end_hour      = 7,
        .vault_encrypt_default       = false,
        .remote_enabled              = false,
        .remote_host                 = rosie_strdup(""),
        .remote_port                 = 7878,
        .remote_token                = rosie_strdup(""),
        .remote_cert_pin             = rosie_strdup(""),
        .remote_codec                = ROSIE_NET_CODEC_AUTO,
        .remote_auto_fallback        = false,
        .meeting_capture_mode        = ROSIE_MEETING_DUAL,
        .meeting_archive_audio       = false,
        .meeting_template            = rosie_strdup("general"),
        .meeting_call_nudge          = false,
        .meeting_subtitles           = ROSIE_SUB_OFF,
        .meeting_diarize             = true,
        .meeting_indicator           = true,
        .meeting_export_dir          = NULL,
        .agent_enabled               = true,
        .agent_max_steps             = 20,
        .agent_ocr_enabled           = true,
        .agent_vision_specialist     = true,
        .agent_vision_model          = rosie_strdup("auto"),
        .agent_vision_gpu_layers     = ROSIE_GPU_LAYERS_AUTO,
        .agent_brain_model           = rosie_strdup("off"),
        .agent_brain_ctx             = 8192,
        .agent_brain_gpu_layers      = ROSIE_GPU_LAYERS_AUTO,
        .agent_brain_idle_secs       = 120,
        .agent_vision_max_side       = 2560,
        .agent_vision_max_tokens     = 0,
        .agent_vision_entropy_gate   = true,
        .agent_vision_cascade        = true,
        .agent_vision_ocr_propose    = true,
        .agent_vision_4k_quadrants   = true,
        .agent_vision_hover_verify   = true,
        .agent_vision_micro_zoom     = true,
        .agent_vision_geom_router    = true,
        .agent_vision_ocr_anchor     = true,
        .agent_vision_ocr_fastpath   = false,
        .agent_vision_click_verify   = true,
        .agent_vision_foveal_kv      = false,
        .agent_vision_beam_search    = false,
        .agent_vision_backtrack      = false,
        .agent_vision_prior_expand   = true,
        .agent_uijit_enabled         = true,
        .agent_watch_notify          = true,
        .agent_safety_tier           = rosie_strdup("balanced"),
        .agent_bridge_enabled        = true,
        .agent_bridge_port           = 7879,
        .agent_escalate_model        = rosie_strdup(""),
        .agent_escalate_url          = rosie_strdup(""),
        .agent_escalate_api_key      = rosie_strdup(""),
        .agent_task_auto_split       = true,
        .agent_task_checkpoints      = false,
        .tts_enabled                 = true,
        .tts_engine                  = rosie_strdup("supertonic3"),
        .tts_model_dir               = NULL,
        .tts_voice                   = rosie_strdup("F1"),
        .tts_speed                   = 1.08,
        .tts_volume                  = 0.85,
        .tts_steps                   = 5,
        .tts_speak_ask               = true,
        .tts_speak_notify            = true,
        .tts_auto_listen             = true,
    };
    rosie_map_init(&cfg->named_themes, named_theme_free);
    rosie_map_init(&cfg->lang_themes, free);
    rosie_map_init(&cfg->app_rules, app_rule_free);
    rosie_map_init(&cfg->meeting_templates, free);
    for (int i = 0; i < ROSIE_SC_COUNT; i++) {
        cfg->shortcuts[i] = rosie_strdup(rosie_shortcut_meta((RosieShortcutId)i)->default_combo);
    }
    rosie_vec_init(&cfg->game_mode_processes, free);
    rosie_vec_init(&cfg->vocabulary, free);
    rosie_map_init(&cfg->snippets, free);

    rosie_position_parse(ROSIE_DEFAULT_POSITION, &cfg->position);
    rosie_palette_parse(ROSIE_DEFAULT_PALETTE, &cfg->palette);

    char *contents = config_path ? rosie_fs_read_file(config_path, NULL) : NULL;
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
                    rosie_strlcpy(section, rosie_str_trim_inplace(line + 1), sizeof(section));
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
            char *key = rosie_str_trim_inplace(line);
            char *val = rosie_str_trim_inplace(eq + 1);
            apply_kv(cfg, section, key, val);
        }
        free(contents);
    }

    /* Environment overrides */
    const char *env_pos = rosie_env("ROSIE_POSITION");
    if (env_pos && *env_pos) rosie_position_parse(env_pos, &cfg->position);

    const char *env_pal = rosie_env("ROSIE_PALETTE");
    if (env_pal && *env_pal) rosie_palette_parse(env_pal, &cfg->palette);

    const char *env_mode = rosie_env("ROSIE_CLEANUP_MODE");
    if (env_mode && *env_mode) rosie_cleanup_mode_parse(env_mode, &cfg->cleanup_mode);

    const char *env_url = rosie_env("ROSIE_OLLAMA_URL");
    if (env_url && *env_url) {
        free(cfg->llm_url);
        cfg->llm_url = rosie_strdup(env_url);
    }

    const char *env_model = rosie_env("ROSIE_OLLAMA_MODEL");
    if (env_model && *env_model) {
        free(cfg->llm_model);
        cfg->llm_model = rosie_strdup(env_model);
    }

    const char *env_gguf = rosie_env("ROSIE_LLM_GGUF");
    if (env_gguf && *env_gguf) {
        free(cfg->llm_gguf_path);
        cfg->llm_gguf_path = rosie_strdup(env_gguf);
    }

    const char *env_mmproj = rosie_env("ROSIE_LLM_MMPROJ");
    if (env_mmproj && *env_mmproj) {
        free(cfg->llm_mmproj_path);
        cfg->llm_mmproj_path = rosie_strdup(env_mmproj);
    }

    const char *env_dt = rosie_env("ROSIE_DOUBLE_TAP_MS");
    if (env_dt && *env_dt) {
        cfg->double_tap_ms = ROSIE_CLAMP((int)strtol(env_dt, NULL, 10), 150, 900);
    }

    const char *env_prev_model = rosie_env("ROSIE_PREVIEW_MODEL");
    if (env_prev_model && *env_prev_model) {
        free(cfg->preview_model);
        cfg->preview_model = rosie_strdup(env_prev_model);
    }

    const char *env_prev_en = rosie_env("ROSIE_PREVIEW_ENABLED");
    if (env_prev_en && *env_prev_en) {
        cfg->preview_enabled = (rosie_str_ieq(env_prev_en, "true") || rosie_str_eq(env_prev_en, "1"));
    }

    const char *env_gate = rosie_env("ROSIE_NOISE_GATE_DB");
    if (env_gate && *env_gate) {
        cfg->audio_noise_gate_db = ROSIE_CLAMP(rosie_parse_double_c(env_gate), -70.0, -10.0);
    }

    const char *env_srv = rosie_env("ROSIE_SERVER_ENABLED");
    if (env_srv && *env_srv) {
        cfg->server_enabled = (rosie_str_ieq(env_srv, "true") || rosie_str_eq(env_srv, "1"));
    }

    const char *env_srv_port = rosie_env("ROSIE_SERVER_PORT");
    if (env_srv_port && *env_srv_port) {
        cfg->server_port = ROSIE_CLAMP((int)strtol(env_srv_port, NULL, 10), 1024, 65535);
    }

    const char *env_rem_host = rosie_env("ROSIE_REMOTE_HOST");
    if (env_rem_host && *env_rem_host) {
        free(cfg->remote_host);
        cfg->remote_host = rosie_strdup(env_rem_host);
    }

    const char *env_rem_port = rosie_env("ROSIE_REMOTE_PORT");
    if (env_rem_port && *env_rem_port) {
        cfg->remote_port = ROSIE_CLAMP((int)strtol(env_rem_port, NULL, 10), 1, 65535);
    }

    const char *env_rem_tok = rosie_env("ROSIE_REMOTE_TOKEN");
    if (env_rem_tok && *env_rem_tok) {
        free(cfg->remote_token);
        cfg->remote_token = rosie_strdup(env_rem_tok);
    }

    const char *env_rem_pin = rosie_env("ROSIE_REMOTE_CERT_PIN");
    if (env_rem_pin && *env_rem_pin) {
        free(cfg->remote_cert_pin);
        cfg->remote_cert_pin = rosie_strdup(env_rem_pin);
    }

    if (position_override) rosie_position_parse(position_override, &cfg->position);
    if (palette_override)  rosie_palette_parse(palette_override, &cfg->palette);
}

/* Comment-preserving atomic TOML key updater. */
bool rosie_config_write_key(
    const char *config_path,
    const char *section,
    const char *key,
    const char *toml_value
) {
    if (!config_path || !*config_path || !key || !*key || !toml_value) return false;
    const char *target_sec = (section && *section) ? section : "";

    char *contents = rosie_fs_read_file(config_path, NULL);
    RosieStr out;
    rosie_str_init(&out, contents ? strlen(contents) + 128 : 256);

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

            char *line_copy = rosie_strndup(cursor, clean_len);
            char *trimmed   = strip_comment_and_trim(line_copy);

            if (trimmed[0] == '[') {
                /* Leaving target section without having replaced the key? Insert right before next section! */
                if (in_target && !written) {
                    rosie_str_append_fmt(&out, "%s = %s\n", key, toml_value);
                    written = true;
                }
                char *end = strchr(trimmed, ']');
                if (end) {
                    *end = '\0';
                    rosie_strlcpy(cur_sec, rosie_str_trim_inplace(trimmed + 1), sizeof(cur_sec));
                }
                in_target = rosie_str_ieq(cur_sec, target_sec);
                if (in_target) found_sec = true;
                rosie_str_append_len(&out, cursor, clean_len);
                rosie_str_append_char(&out, '\n');
            } else if (in_target && !written && trimmed[0] != '\0') {
                char *eq = strchr(trimmed, '=');
                if (eq) {
                    *eq = '\0';
                    char *k = rosie_str_trim_inplace(trimmed);
                    if (rosie_str_ieq(k, key)) {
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
                            rosie_str_append_fmt(&out, "%s = %s ", key, toml_value);
                            rosie_str_append_len(&out, raw_comment, clean_len - (size_t)(raw_comment - cursor));
                            rosie_str_append_char(&out, '\n');
                        } else {
                            rosie_str_append_fmt(&out, "%s = %s\n", key, toml_value);
                        }
                        written = true;
                        free(line_copy);
                        cursor = nl ? (nl + 1) : NULL;
                        continue;
                    }
                }
                rosie_str_append_len(&out, cursor, clean_len);
                rosie_str_append_char(&out, '\n');
            } else {
                rosie_str_append_len(&out, cursor, clean_len);
                rosie_str_append_char(&out, '\n');
            }

            free(line_copy);
            cursor = nl ? (nl + 1) : NULL;
        }
        free(contents);
    }

    if (!written) {
        if (!found_sec && *target_sec) {
            if (out.len > 0 && out.data[out.len - 1] != '\n') rosie_str_append_char(&out, '\n');
            if (out.len > 0) rosie_str_append_char(&out, '\n');
            rosie_str_append_fmt(&out, "[%s]\n", target_sec);
        }
        rosie_str_append_fmt(&out, "%s = %s\n", key, toml_value);
    }

    char *dir = rosie_fs_dirname(config_path);
    if (dir && *dir && !rosie_str_eq(dir, ".")) {
        (void)rosie_fs_mkdir_p(dir);
    }
    free(dir);

    bool ok = rosie_fs_write_atomic(config_path, out.data ? out.data : "", out.len);
    rosie_str_clear(&out);
    return ok;
}

static char *format_toml_string(const char *s);

bool rosie_config_write_string(
    const char *config_path,
    const char *section,
    const char *key,
    const char *value
) {
    if (!config_path || !*config_path || !key || !*key) return false;
    char *qs = format_toml_string(value ? value : "");
    if (!qs) return false;
    bool ok = rosie_config_write_key(config_path, section, key, qs);
    free(qs);
    return ok;
}

bool rosie_config_save_privacy(const char *config_path, const RosieConfig *cfg) {
    if (!config_path || !*config_path || !cfg) return false;
    char num[32];
    bool ok = true;
    ok = ok && rosie_config_write_key(config_path, "privacy", "auto_hush",
                                      cfg->privacy_auto_hush ? "true" : "false");
    ok = ok && rosie_config_write_key(config_path, "privacy", "incognito",
                                      cfg->privacy_incognito ? "true" : "false");
    snprintf(num, sizeof(num), "%d", ROSIE_CLAMP(cfg->privacy_idle_lock_min, 0, 1440));
    ok = ok && rosie_config_write_key(config_path, "privacy", "idle_lock_min", num);
    ok = ok && rosie_config_write_key(config_path, "privacy", "quiet_hours",
                                      cfg->privacy_quiet_hours ? "true" : "false");
    snprintf(num, sizeof(num), "%d", ROSIE_CLAMP(cfg->privacy_quiet_start_hour, 0, 23));
    ok = ok && rosie_config_write_key(config_path, "privacy", "quiet_start_hour", num);
    snprintf(num, sizeof(num), "%d", ROSIE_CLAMP(cfg->privacy_quiet_end_hour, 0, 23));
    ok = ok && rosie_config_write_key(config_path, "privacy", "quiet_end_hour", num);
    ok = ok && rosie_config_write_key(config_path, "privacy", "vault_encrypt_default",
                                      cfg->vault_encrypt_default ? "true" : "false");
    return ok;
}

bool rosie_config_save_server_pq_pin(const char *config_path, const char *pq_pin) {
    return rosie_config_write_string(config_path, "server", "pq_pin", pq_pin ? pq_pin : "");
}

static char *format_toml_string(const char *s) {
    RosieStr out;
    rosie_str_init(&out, (s ? strlen(s) : 0) + 8);
    rosie_str_append_char(&out, '"');
    if (s) {
        for (const char *p = s; *p; p++) {
            if (*p == '"' || *p == '\\') rosie_str_append_char(&out, '\\');
            if (*p == '\n')      rosie_str_append(&out, "\\n");
            else if (*p == '\t') rosie_str_append(&out, "\\t");
            else if (*p != '\r') rosie_str_append_char(&out, *p);
        }
    }
    rosie_str_append_char(&out, '"');
    return rosie_str_take(&out);
}

static bool write_vocab_vec(const char *config_path, const RosieVec *v) {
    RosieStr arr;
    rosie_str_init(&arr, 128);
    rosie_str_append_char(&arr, '[');
    for (size_t i = 0; i < v->len; i++) {
        if (i > 0) rosie_str_append(&arr, ", ");
        char *qs = format_toml_string((const char *)v->items[i]);
        rosie_str_append(&arr, qs);
        free(qs);
    }
    rosie_str_append_char(&arr, ']');
    bool ok = rosie_config_write_key(config_path, "llm", "vocabulary", arr.data ? arr.data : "[]");
    rosie_str_clear(&arr);
    return ok;
}

bool rosie_config_add_vocab(const char *config_path, const char *word) {
    if (!config_path || !*config_path || !word || !*word) return false;
    char *trimmed = rosie_strdup(word);
    rosie_str_trim_inplace(trimmed);
    if (!*trimmed) { free(trimmed); return false; }

    RosieConfig cfg = {0};
    rosie_config_load(&cfg, config_path, NULL, NULL);
    bool exists = false;
    for (size_t i = 0; i < cfg.vocabulary.len; i++) {
        if (rosie_str_ieq((const char *)cfg.vocabulary.items[i], trimmed)) {
            free(cfg.vocabulary.items[i]);
            cfg.vocabulary.items[i] = rosie_strdup(trimmed);
            exists = true;
            break;
        }
    }
    if (!exists && cfg.vocabulary.len < ROSIE_MAX_VOCAB_ITEMS) {
        rosie_vec_push(&cfg.vocabulary, rosie_strdup(trimmed));
    }
    bool ok = write_vocab_vec(config_path, &cfg.vocabulary);
    rosie_config_clear(&cfg);
    free(trimmed);
    return ok;
}

bool rosie_config_remove_vocab(const char *config_path, const char *word) {
    if (!config_path || !*config_path || !word || !*word) return false;
    RosieConfig cfg = {0};
    rosie_config_load(&cfg, config_path, NULL, NULL);
    RosieVec kept;
    rosie_vec_init(&kept, free);
    bool removed = false;
    for (size_t i = 0; i < cfg.vocabulary.len; i++) {
        const char *cur = (const char *)cfg.vocabulary.items[i];
        if (rosie_str_ieq(cur, word)) {
            removed = true;
        } else {
            rosie_vec_push(&kept, rosie_strdup(cur));
        }
    }
    bool ok = removed ? write_vocab_vec(config_path, &kept) : false;
    rosie_vec_clear(&kept);
    rosie_config_clear(&cfg);
    return ok;
}

bool rosie_config_add_snippet(const char *config_path, const char *trigger, const char *expansion) {
    if (!config_path || !*config_path || !trigger || !*trigger || !expansion) return false;
    char *k = format_toml_string(trigger);
    char *v = format_toml_string(expansion);
    bool ok = (k && v) ? rosie_config_write_key(config_path, "snippets", k, v) : false;
    free(k);
    free(v);
    return ok;
}

bool rosie_config_remove_snippet(const char *config_path, const char *trigger) {
    if (!config_path || !*config_path || !trigger || !*trigger) return false;
    char *contents = rosie_fs_read_file(config_path, NULL);
    if (!contents) return false;
    char *target_norm = normalize_trigger(trigger);

    RosieStr out;
    rosie_str_init(&out, strlen(contents) + 32);
    char cur_sec[64] = "";
    bool removed = false;
    char *cursor = contents;
    while (cursor && *cursor) {
        char *nl = strchr(cursor, '\n');
        size_t line_len = nl ? (size_t)(nl - cursor) : strlen(cursor);
        bool has_cr = (line_len > 0 && cursor[line_len - 1] == '\r');
        size_t clean_len = has_cr ? (line_len - 1) : line_len;
        char *lc = rosie_strndup(cursor, clean_len);
        char *tr = strip_comment_and_trim(lc);
        bool drop = false;
        if (tr[0] == '[') {
            char *end = strchr(tr, ']');
            if (end) { *end = '\0'; rosie_strlcpy(cur_sec, rosie_str_trim_inplace(tr + 1), sizeof(cur_sec)); }
        } else if (rosie_str_ieq(cur_sec, "snippets") && tr[0] != '\0') {
            char *eq = strchr(tr, '=');
            if (eq) {
                *eq = '\0';
                char *rk = unquote_string(rosie_str_trim_inplace(tr));
                char *nk = normalize_trigger(rk);
                if (nk && target_norm && rosie_str_eq(nk, target_norm)) {
                    drop = true;
                    removed = true;
                }
                free(rk);
                free(nk);
            }
        }
        if (!drop) {
            rosie_str_append_len(&out, cursor, clean_len);
            rosie_str_append_char(&out, '\n');
        }
        free(lc);
        cursor = nl ? (nl + 1) : NULL;
    }
    free(target_norm);
    free(contents);
    bool ok = removed && rosie_fs_write_atomic(config_path, out.data ? out.data : "", out.len);
    rosie_str_clear(&out);
    return ok;
}
