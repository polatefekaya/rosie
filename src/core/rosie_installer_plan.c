/* Pure C17 OS-Agnostic Installer Hardware Recommender & Plan Engine implementation. */
#include "core/rosie_installer_plan.h"
#include "core/rosie_base.h"
#include "core/rosie_pqc.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* Data-driven Open/Closed pinned component catalog (add/update a driver in one row!). */
static const RosieDriverArtifact k_driver_catalog[] = {
    {
        .id             = "vdd",
        .label          = "Virtual 2nd Monitor Driver (MTT Virtual Display)",
        .version        = "24.12.24",
        .url            = "https://github.com/VirtualDrivers/Virtual-Display-Driver/releases/latest/download/Virtual.Display.Driver.x64.zip",
        .sha256_hex     = "",
        .cache_filename = "mtt-vdd-x64.zip",
        .size_mb        = 4u,
        .needs_admin    = true,
    },
    {
        .id             = "vigem",
        .label          = "Virtual Gamepad Driver (ViGEmBus Xbox 360 / DS4)",
        .version        = "1.22.0",
        .url            = "https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe",
        .sha256_hex     = "",
        .cache_filename = "ViGEmBus_1.22.0_setup.exe",
        .size_mb        = 11u,
        .needs_admin    = true,
    },
    {
        .id             = "vmic",
        .label          = "Virtual PC Microphone Driver (VB-Cable Audio Bridge)",
        .version        = "43",
        .url            = "https://download.vb-audio.com/Download_CABLE/VBCABLE_Driver_Pack43.zip",
        .sha256_hex     = "",
        .cache_filename = "vbcable-pack43.zip",
        .size_mb        = 2u,
        .needs_admin    = true,
    },
    {
        .id             = "wake_onnx",
        .label          = "Hey Rosie Local Wake Word (CPU-only ONNX)",
        .version        = "1.0",
        .url            = "https://github.com/polatefekaya/rosie/releases/latest/download/hey_rosie.onnx",
        .sha256_hex     = "",
        .cache_filename = "hey_rosie.onnx",
        .size_mb        = 3u,
        .needs_admin    = false,
    },
};

const RosieDriverArtifact *rosie_inst_driver_catalog(size_t *count_out) {
    if (count_out) *count_out = sizeof(k_driver_catalog) / sizeof(k_driver_catalog[0]);
    return k_driver_catalog;
}

const RosieDriverArtifact *rosie_inst_driver_by_id(const char *id) {
    if (!id || !*id) return NULL;
    size_t n = sizeof(k_driver_catalog) / sizeof(k_driver_catalog[0]);
    for (size_t i = 0u; i < n; i++) {
        if (strcmp(k_driver_catalog[i].id, id) == 0) return &k_driver_catalog[i];
    }
    return NULL;
}

RosieInstallModelChoice rosie_inst_recommend_model(const RosieHostHardware *hw) {
    if (!hw) return ROSIE_INST_MODEL_E2B;
    if (hw->vram_mb >= 10240u) return ROSIE_INST_MODEL_E4B;
    if (hw->vram_mb >= 6144u)  return ROSIE_INST_MODEL_E2B;
    return ROSIE_INST_MODEL_NONE;
}

void rosie_inst_plan_from_preset(RosieInstallPlan        *plan,
                                 RosieInstallPreset       preset,
                                 const RosieHostHardware *hw) {
    if (!plan) return;
    /* Preserve caller's chosen install_dir and custom browsed model paths across preset switches */
    char saved_dir[260], saved_dict[260], saved_tts[260], saved_chat[260], saved_vis[260];
    rosie_strlcpy(saved_dir,  plan->install_dir,    sizeof(saved_dir));
    rosie_strlcpy(saved_dict, plan->dictation_path, sizeof(saved_dict));
    rosie_strlcpy(saved_tts,  plan->tts_path,       sizeof(saved_tts));
    rosie_strlcpy(saved_chat, plan->chat_path,      sizeof(saved_chat));
    rosie_strlcpy(saved_vis,  plan->vision_path,    sizeof(saved_vis));
    memset(plan, 0, sizeof(*plan));
    rosie_strlcpy(plan->install_dir,    saved_dir,  sizeof(plan->install_dir));
    rosie_strlcpy(plan->dictation_path, saved_dict, sizeof(plan->dictation_path));
    rosie_strlcpy(plan->tts_path,       saved_tts,  sizeof(plan->tts_path));
    rosie_strlcpy(plan->chat_path,      saved_chat, sizeof(plan->chat_path));
    rosie_strlcpy(plan->vision_path,    saved_vis,  sizeof(plan->vision_path));
    if (preset != ROSIE_INST_PRESET_FULL &&
        preset != ROSIE_INST_PRESET_STREAM_HOST &&
        preset != ROSIE_INST_PRESET_CUSTOM) {
        preset = ROSIE_INST_PRESET_FULL;
    }
    plan->preset = preset;
    rosie_strlcpy(plan->primary_lang, "en", sizeof(plan->primary_lang));
    rosie_strlcpy(plan->secondary_lang, "tr", sizeof(plan->secondary_lang));
    rosie_strlcpy(plan->palette, "rose", sizeof(plan->palette));
    plan->configure_firewall    = true;
    plan->autostart             = true;
    plan->enable_server_on_boot = true;
    plan->install_vdd           = !(hw && hw->has_vdd);
    plan->install_vigem         = !(hw && hw->has_vigem);
    plan->install_vmic          = false; /* Opt-in unless user checks PC Mic bridge */

    if (preset == ROSIE_INST_PRESET_STREAM_HOST) {
        plan->model                  = ROSIE_INST_MODEL_NONE;
        plan->tts                    = ROSIE_INST_TTS_OFF;
        plan->chat_model             = ROSIE_INST_CHAT_NONE;
        plan->vision_model           = ROSIE_INST_VISION_OFF;
        plan->install_wake           = false;
        plan->install_browser_bridge = false;
    } else {
        plan->model                  = rosie_inst_recommend_model(hw);
        plan->tts                    = ROSIE_INST_TTS_SUPERTONIC3;
        plan->chat_model             = (hw && hw->vram_mb >= 14336u)
                                         ? ROSIE_INST_CHAT_QWEN35_9B
                                         : ROSIE_INST_CHAT_SHARED;
        plan->vision_model           = ROSIE_INST_VISION_AUTO;
        plan->install_wake           = true;
        plan->install_browser_bridge = (hw == NULL || hw->browsers_mask != 0u);
    }
}

bool rosie_inst_plan_needs_elevation(const RosieInstallPlan  *plan,
                                     const RosieHostHardware *hw) {
    if (!plan) return false;
    if (plan->configure_firewall) return true;
    if (plan->install_vdd   && !(hw && hw->has_vdd))         return true;
    if (plan->install_vigem && !(hw && hw->has_vigem))       return true;
    if (plan->install_vmic  && !(hw && hw->has_vmic_driver)) return true;
    return false;
}

uint64_t rosie_inst_plan_estimate_mb(const RosieInstallPlan  *plan,
                                     const RosieHostHardware *hw) {
    if (!plan) return 0ULL;
    uint64_t total = 6ULL; /* Standalone rosie.exe with static TLS 1.3 + Opus */
    if (plan->model == ROSIE_INST_MODEL_E4B)      total += 6650ULL;
    else if (plan->model == ROSIE_INST_MODEL_E2B) total += 4300ULL;
    if (plan->chat_model == ROSIE_INST_CHAT_QWEN35_9B && plan->chat_path[0] == '\0') total += 6100ULL;
    if (plan->vision_model == ROSIE_INST_VISION_QWEN3_VL_8B && plan->vision_path[0] == '\0') total += 5400ULL;
    if (plan->tts == ROSIE_INST_TTS_CHATTERBOX && plan->tts_path[0] == '\0') total += 1900ULL;
    else if (plan->tts == ROSIE_INST_TTS_QWEN3_TTS && plan->tts_path[0] == '\0') total += 2800ULL;
    if (plan->install_wake)                       total += 3ULL;
    if (plan->install_vdd   && !(hw && hw->has_vdd))         total += 4ULL;
    if (plan->install_vigem && !(hw && hw->has_vigem))       total += 11ULL;
    if (plan->install_vmic  && !(hw && hw->has_vmic_driver)) total += 2ULL;
    return total;
}

uint64_t rosie_inst_plan_estimate_vram_mb(const RosieInstallPlan *plan) {
    if (!plan) return 0ULL;
    /* Resident dictation model (stays warm for instant voice capture). */
    uint64_t resident = 0ULL;
    if (plan->model == ROSIE_INST_MODEL_E4B)      resident = 6800ULL;
    else if (plan->model == ROSIE_INST_MODEL_E2B) resident = 4400ULL;
    else if (plan->dictation_path[0] != '\0')     resident = 4400ULL;

    /* Cooperative dynamic specialist slot (Chat Brain & Vision share one slot and
     * evict each other cleanly via rosie_hw_vram_should_evict_peer). */
    uint64_t chat_vram = 0ULL;
    if (plan->chat_model == ROSIE_INST_CHAT_QWEN35_9B)       chat_vram = 6500ULL;
    else if (plan->chat_model == ROSIE_INST_CHAT_GEMMA4_E4B) chat_vram = (plan->model == ROSIE_INST_MODEL_E4B) ? 0ULL : 6800ULL;
    else if (plan->chat_path[0] != '\0')                     chat_vram = 5500ULL;

    uint64_t vis_vram = 0ULL;
    if (plan->vision_model == ROSIE_INST_VISION_QWEN3_VL_8B) vis_vram = 5800ULL;
    else if (plan->vision_path[0] != '\0')                   vis_vram = 5200ULL;

    uint64_t dyn_slot = (chat_vram > vis_vram) ? chat_vram : vis_vram;

    /* TTS VRAM (Supertonic 3 is 0 MB CPU ONNX!). */
    uint64_t tts_vram = 0ULL;
    if (plan->tts == ROSIE_INST_TTS_CHATTERBOX)     tts_vram = 2200ULL;
    else if (plan->tts == ROSIE_INST_TTS_QWEN3_TTS) tts_vram = 3200ULL;

    uint64_t total = resident + dyn_slot + tts_vram;
    if (total > 0ULL) total += 640ULL; /* KV cache + runtime compute scratch */
    return total;
}

bool rosie_inst_validate_dir(const char *path) {
    if (!path || !*path) return false;
    size_t len = strlen(path);
    if (len < 3u || len >= 240u) return false;

    /* Reject UNC paths (\\server\share or //server/share) */
    if ((path[0] == '\\' && path[1] == '\\') || (path[0] == '/' && path[1] == '/')) return false;

    /* Require absolute path: Windows "C:\..." / "C:/..." or POSIX "/..." */
    bool is_win_abs = isalpha((unsigned char)path[0]) && path[1] == ':' &&
                      (path[2] == '\\' || path[2] == '/');
    bool is_posix_abs = (path[0] == '/');
    if (!is_win_abs && !is_posix_abs) return false;

    /* Reject path traversal ("..") and illegal Windows / shell characters */
    for (size_t i = 0u; i < len; i++) {
        unsigned char c = (unsigned char)path[i];
        if (c < 0x20u || c == 0x7Fu) return false;
        if (c == '<' || c == '>' || c == '"' || c == '|' || c == '?' || c == '*' ||
            c == ';' || c == '&' || c == '`' || c == '$') {
            return false;
        }
        /* Reject ':' anywhere except Windows drive letter at index 1 */
        if (c == ':' && !(is_win_abs && i == 1u)) return false;
        if (c == '.' && i + 1u < len && path[i + 1u] == '.') {
            bool prev_sep = (i == 0u || path[i - 1u] == '/' || path[i - 1u] == '\\');
            bool next_sep = (i + 2u == len || path[i + 2u] == '/' || path[i + 2u] == '\\');
            if (prev_sep && next_sep) return false;
        }
    }
    return true;
}

bool rosie_inst_verify_sha256_hex(const uint8_t *data, size_t len, const char *expected_hex) {
    if (!expected_hex || strlen(expected_hex) != 64u) return false;
    if (!data && len > 0u) return false;

    char expected_low[65];
    for (size_t i = 0u; i < 64u; i++) {
        unsigned char c = (unsigned char)expected_hex[i];
        if (!isxdigit(c)) return false;
        expected_low[i] = (char)tolower(c);
    }
    expected_low[64] = '\0';

    char actual[65];
    rosie_sha256_hex(data ? data : (const uint8_t *)"", len, actual);

    /* Constant-time byte comparison */
    unsigned diff = 0u;
    for (size_t i = 0u; i < 64u; i++) {
        diff |= (unsigned)((unsigned char)actual[i] ^ (unsigned char)expected_low[i]);
    }
    return diff == 0u;
}

static bool safe_ident_token(const char *s, size_t max_len) {
    if (!s || !*s) return false;
    size_t n = strlen(s);
    if (n == 0u || n > max_len) return false;
    for (size_t i = 0u; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (!(isalnum(c) || c == '-' || c == '_')) return false;
    }
    return true;
}

static void escape_toml_str(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    size_t j = 0u;
    for (const char *p = src ? src : ""; *p && j + 2u < cap; p++) {
        if (*p == '\\' || *p == '"') {
            if (j + 3u >= cap) break;
            out[j++] = '\\';
            out[j++] = *p;
        } else if ((unsigned char)*p >= 0x20u) {
            out[j++] = *p;
        }
    }
    out[j] = '\0';
}

size_t rosie_inst_generate_config_toml(const RosieInstallPlan *plan, char *out, size_t cap) {
    if (!plan || !out || cap < 64u) return 0u;
    const char *model_tag = (plan->model == ROSIE_INST_MODEL_E4B) ? "gemma4:e4b" :
                            (plan->model == ROSIE_INST_MODEL_E2B) ? "gemma4:e2b" : "";
    const char *plang = safe_ident_token(plan->primary_lang, 7u)   ? plan->primary_lang   : "en";
    const char *slang = safe_ident_token(plan->secondary_lang, 7u) ? plan->secondary_lang : "tr";
    const char *pal   = safe_ident_token(plan->palette, 23u)       ? plan->palette        : "rose";

    const char *tts_eng = "supertonic3";
    bool tts_on = true;
    if (plan->tts == ROSIE_INST_TTS_CHATTERBOX)    tts_eng = "chatterbox";
    else if (plan->tts == ROSIE_INST_TTS_QWEN3_TTS) tts_eng = "qwen3-tts";
    else if (plan->tts == ROSIE_INST_TTS_OFF)      { tts_eng = "supertonic3"; tts_on = false; }

    char esc_dict[320] = "", esc_tts[320] = "", esc_chat[320] = "", esc_vis[320] = "";
    escape_toml_str(plan->dictation_path, esc_dict, sizeof(esc_dict));
    escape_toml_str(plan->tts_path,       esc_tts,  sizeof(esc_tts));
    if (plan->chat_path[0]) {
        escape_toml_str(plan->chat_path, esc_chat, sizeof(esc_chat));
    } else if (plan->chat_model == ROSIE_INST_CHAT_QWEN35_9B) {
        rosie_strlcpy(esc_chat, "qwen3.5:9b", sizeof(esc_chat));
    } else if (plan->chat_model == ROSIE_INST_CHAT_GEMMA4_E4B) {
        rosie_strlcpy(esc_chat, "gemma4:e4b", sizeof(esc_chat));
    } else {
        rosie_strlcpy(esc_chat, "off", sizeof(esc_chat));
    }

    if (plan->vision_path[0]) {
        escape_toml_str(plan->vision_path, esc_vis, sizeof(esc_vis));
    } else if (plan->vision_model == ROSIE_INST_VISION_QWEN3_VL_8B) {
        rosie_strlcpy(esc_vis, "qwen3-vl:8b", sizeof(esc_vis));
    } else if (plan->vision_model == ROSIE_INST_VISION_GEMMA4) {
        rosie_strlcpy(esc_vis, "gemma4", sizeof(esc_vis));
    } else if (plan->vision_model == ROSIE_INST_VISION_OFF) {
        rosie_strlcpy(esc_vis, "off", sizeof(esc_vis));
    } else {
        rosie_strlcpy(esc_vis, "auto", sizeof(esc_vis));
    }

    int n = snprintf(out, cap,
        "# Rosie configuration (generated by Rosie Setup)\n\n"
        "[hud]\n"
        "position = \"bottom-center\"\n"
        "palette = \"%s\"\n"
        "glow_intensity = 1.0\n\n"
        "[server]\n"
        "enabled = %s\n"
        "port = 7878\n\n"
        "[llm]\n"
        "model = \"%s\"\n"
        "gguf_path = \"%s\"\n"
        "cleanup_mode = \"faithful\"\n"
        "idle_unload_secs = 300\n"
        "app_aware = true\n\n"
        "[tts]\n"
        "enabled = %s\n"
        "engine = \"%s\"\n"
        "model_dir = \"%s\"\n\n"
        "[agent]\n"
        "enabled = true\n"
        "brain_model = \"%s\"\n"
        "vision_model = \"%s\"\n\n"
        "[language]\n"
        "primary = \"%s\"\n"
        "secondary = \"%s\"\n\n"
        "[wake]\n"
        "enabled = %s\n"
        "model = \"hey_rosie\"\n"
        "threshold = 0.50\n"
        "auto_stop = true\n"
        "auto_stop_silence_ms = 2200\n\n"
        "[game_mode]\n"
        "enabled = true\n"
        "vram_pressure_pct = 75\n",
        pal,
        plan->enable_server_on_boot ? "true" : "false",
        model_tag,
        esc_dict,
        tts_on ? "true" : "false",
        tts_eng,
        esc_tts,
        esc_chat,
        esc_vis,
        plang,
        slang,
        plan->install_wake ? "true" : "false"
    );
    if (n <= 0 || (size_t)n >= cap) {
        out[0] = '\0';
        return 0u;
    }
    return (size_t)n;
}
