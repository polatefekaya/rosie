/* Pure C17 OS-Agnostic Installer Hardware Recommender & Plan Engine (`src/core/rosie_installer_plan.{h,c}`).
 *
 * ZERO OS/GUI headers — compiles identically across Linux (ASan/UBSan tests), Windows (RosieSetup.exe),
 * and macOS. Drives:
 *   - Hardware-aware AI model recommendation (VRAM >= 10 GB -> E4B, 6-9 GB -> E2B, < 6 GB -> None)
 *   - Presets (Full Rosie Suite, Ultra-Light Stream Host ~6 MB, Custom)
 *   - Open/Closed pinned driver/component catalog with strict SHA-256 verification
 *   - Smart least-privilege UAC elevation calculation (elevates ONLY if Drivers or Firewall need install)
 *   - Path-traversal-proof install directory validation & starter `config.toml` generation
 */
#ifndef ROSIE_CORE_INSTALLER_PLAN_H
#define ROSIE_CORE_INSTALLER_PLAN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_INST_PRESET_FULL        = 0, /* AI Voice + Agent + Live Desktop + 2nd Monitor + Wake Word */
    ROSIE_INST_PRESET_STREAM_HOST = 1, /* Ultra-light (~6 MB, zero AI models) Stream & 2nd Monitor Host */
    ROSIE_INST_PRESET_CUSTOM      = 2
} RosieInstallPreset;

typedef enum {
    ROSIE_INST_MODEL_NONE = 0, /* Skip local dictation GGUF (remote host / stream-only) */
    ROSIE_INST_MODEL_E2B  = 1, /* Gemma 4 E2B (~4.2 GB, ideal for 6-9 GB VRAM) */
    ROSIE_INST_MODEL_E4B  = 2  /* Gemma 4 E4B (~6.5 GB, ideal for >= 10 GB VRAM) */
} RosieInstallModelChoice;

typedef enum {
    ROSIE_INST_TTS_SUPERTONIC3 = 0, /* Supertonic 3 (CPU ONNX, 0 MB VRAM, ~90ms, EN/TR) */
    ROSIE_INST_TTS_CHATTERBOX  = 1, /* Chatterbox (GPU expressive TTS, ~2.2 GB VRAM) */
    ROSIE_INST_TTS_QWEN3_TTS   = 2, /* Qwen3-TTS (GPU multilingual TTS, ~3.2 GB VRAM) */
    ROSIE_INST_TTS_OFF         = 3  /* Disable local voice replies */
} RosieInstallTtsChoice;

typedef enum {
    ROSIE_INST_CHAT_SHARED     = 0, /* Share dictation model (0 extra VRAM) */
    ROSIE_INST_CHAT_QWEN35_9B  = 1, /* Qwen 3.5 9B local Chat & Agent (~6.4 GB VRAM) */
    ROSIE_INST_CHAT_GEMMA4_E4B = 2, /* Gemma 4 E4B local Chat & Agent (~6.5 GB VRAM) */
    ROSIE_INST_CHAT_NONE       = 3  /* API / cloud provider or disabled */
} RosieInstallChatChoice;

typedef enum {
    ROSIE_INST_VISION_AUTO        = 0, /* Auto (use Gemma 4 built-in SigLIP vision) */
    ROSIE_INST_VISION_QWEN3_VL_8B = 1, /* Qwen 3 VL 8B Specialist (~5.8 GB VRAM, dynamic slot) */
    ROSIE_INST_VISION_GEMMA4      = 2, /* Gemma 4 Vision (built-in) */
    ROSIE_INST_VISION_OFF         = 3  /* Disable local screen vision */
} RosieInstallVisionChoice;

#define ROSIE_BROWSER_CHROME  (1u << 0)
#define ROSIE_BROWSER_EDGE    (1u << 1)
#define ROSIE_BROWSER_BRAVE   (1u << 2)
#define ROSIE_BROWSER_FIREFOX (1u << 3)

typedef struct {
    char     gpu_name[128];
    uint32_t vram_mb;
    uint64_t ram_total_mb;         /* System RAM in MiB */
    uint8_t  hw_codec_mask;        /* VWP_SCODEC_BIT_* */
    uint8_t  browsers_mask;        /* ROSIE_BROWSER_* */
    bool     has_vdd;              /* Virtual Display Driver already installed */
    bool     has_vigem;            /* ViGEmBus already installed */
    bool     has_vmic_driver;      /* Virtual PC Mic loopback driver already installed */
    bool     has_existing_install; /* Prior Rosie install detected */
    bool     is_win11;             /* Windows 11+ (enables DWM Mica backdrop) */
} RosieHostHardware;

typedef struct {
    RosieInstallPreset       preset;
    RosieInstallModelChoice  model;              /* Dictation (ASR) model */
    RosieInstallTtsChoice    tts;                /* Text-to-speech engine */
    RosieInstallChatChoice   chat_model;         /* Local Chat & Agent model */
    RosieInstallVisionChoice vision_model;       /* Local Vision specialist */
    char                     dictation_path[260];/* Optional local .gguf path */
    char                     tts_path[260];      /* Optional local TTS folder */
    char                     chat_path[260];     /* Optional local Chat/Agent .gguf */
    char                     vision_path[260];   /* Optional local Vision .gguf */
    bool                     install_wake;
    bool                     install_vdd;
    bool                     install_vigem;
    bool                     install_vmic;
    bool                     configure_firewall;
    bool                     install_browser_bridge;
    bool                     autostart;
    bool                     enable_server_on_boot;
    char                     install_dir[260];
    char                     primary_lang[8];
    char                     secondary_lang[8];
    char                     palette[24];
} RosieInstallPlan;

typedef struct {
    const char *id;             /* Stable ID: "vdd", "vigem", "vmic", "wake_onnx" */
    const char *label;          /* Human label */
    const char *version;        /* Pinned upstream version */
    const char *url;            /* Official HTTPS download URL */
    const char *sha256_hex;     /* 64-char lowercase hex SHA-256 (empty = verify HTTPS + Authenticode) */
    const char *cache_filename; /* Safe filename inside %LOCALAPPDATA%\Rosie\cache\ */
    uint32_t    size_mb;
    bool        needs_admin;
} RosieDriverArtifact;

/* Recommend optimal local Gemma 4 Audio model from detected GPU VRAM. */
RosieInstallModelChoice rosie_inst_recommend_model(const RosieHostHardware *hw);

/* Populate `plan` deterministically from `preset` and detected `hw`. */
void rosie_inst_plan_from_preset(RosieInstallPlan        *plan,
                                 RosieInstallPreset       preset,
                                 const RosieHostHardware *hw);

/* Returns true ONLY when selected options genuinely require admin/UAC elevation
 * (skips elevation if drivers are already installed and firewall isn't requested!). */
bool rosie_inst_plan_needs_elevation(const RosieInstallPlan  *plan,
                                     const RosieHostHardware *hw);

/* Estimate total download & disk footprint in MB (overflow-safe, accounts for already-installed drivers). */
uint64_t rosie_inst_plan_estimate_mb(const RosieInstallPlan  *plan,
                                     const RosieHostHardware *hw);

/* Estimate peak active GPU VRAM usage in MiB for the selected dictation/TTS/chat/vision models. */
uint64_t rosie_inst_plan_estimate_vram_mb(const RosieInstallPlan *plan);

/* Strict install directory validation (blocks traversal "..", UNC "\\", control chars, shell metachars). */
bool rosie_inst_validate_dir(const char *path);

/* Constant-time lowercase/uppercase hex SHA-256 verification for downloaded artifacts. */
bool rosie_inst_verify_sha256_hex(const uint8_t *data, size_t len, const char *expected_hex);

/* Generate a clean, valid starter `config.toml` into `out` (returns bytes written, 0 on error). */
size_t rosie_inst_generate_config_toml(const RosieInstallPlan *plan, char *out, size_t cap);

/* Data-driven Open/Closed driver & component catalog. */
const RosieDriverArtifact *rosie_inst_driver_catalog(size_t *count_out);
const RosieDriverArtifact *rosie_inst_driver_by_id(const char *id);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_INSTALLER_PLAN_H */
