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
    /* Preserve caller's chosen install_dir across preset switches so clicking Full / Stream / Custom
     * NEVER wipes the install directory back to ""! */
    char saved_dir[260];
    rosie_strlcpy(saved_dir, plan->install_dir, sizeof(saved_dir));
    memset(plan, 0, sizeof(*plan));
    rosie_strlcpy(plan->install_dir, saved_dir, sizeof(plan->install_dir));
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
        plan->install_wake           = false;
        plan->install_browser_bridge = false;
    } else {
        plan->model                  = rosie_inst_recommend_model(hw);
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
    if (plan->install_wake)                       total += 3ULL;
    if (plan->install_vdd   && !(hw && hw->has_vdd))         total += 4ULL;
    if (plan->install_vigem && !(hw && hw->has_vigem))       total += 11ULL;
    if (plan->install_vmic  && !(hw && hw->has_vmic_driver)) total += 2ULL;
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

size_t rosie_inst_generate_config_toml(const RosieInstallPlan *plan, char *out, size_t cap) {
    if (!plan || !out || cap < 64u) return 0u;
    const char *model_tag = (plan->model == ROSIE_INST_MODEL_E4B) ? "gemma4:e4b" :
                            (plan->model == ROSIE_INST_MODEL_E2B) ? "gemma4:e2b" : "";
    const char *plang = safe_ident_token(plan->primary_lang, 7u)   ? plan->primary_lang   : "en";
    const char *slang = safe_ident_token(plan->secondary_lang, 7u) ? plan->secondary_lang : "tr";
    const char *pal   = safe_ident_token(plan->palette, 23u)       ? plan->palette        : "rose";

    int n = snprintf(out, cap,
        "# Rosie configuration (generated by Rosie Installer)\n\n"
        "[hud]\n"
        "position = \"bottom-center\"\n"
        "palette = \"%s\"\n"
        "glow_intensity = 1.0\n\n"
        "[server]\n"
        "enabled = %s\n"
        "port = 7878\n\n"
        "[llm]\n"
        "model = \"%s\"\n"
        "cleanup_mode = \"faithful\"\n"
        "idle_unload_secs = 300\n"
        "app_aware = true\n\n"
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
