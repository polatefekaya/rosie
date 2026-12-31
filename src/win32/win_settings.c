/* Native Windows 144 Hz GPU Modeless Quick-Settings HUD & Real-Time Custom Theme Studio (strict C17).
 *
 * Powered by `win_gpu.h` (DirectComposition + Direct2D + DirectWrite + Per-Monitor DPI v2):
 *  - Locked 125-144 Hz smooth animations, razor-sharp HiDPI rendering, zero GDI/UpdateLayeredWindow lag!
 *  - Continuous floating-point GPU `CLSID_D2D1GaussianBlur` horizontal DoF (zero binary stepping!).
 *  - Proportional edge-to-edge category spacing, liquid macOS Dock magnification wave (`cat_lens` 115/21.5),
 *    elastic pill stretch (`pill_kick` 120/18.5), clipped bottom-edge half-ellipse pill glow,
 *    non-wrapping 2D Position arrows + 7-dot mini-monitor, bezel margin ruler, baseline-aligned kinetic
 *    Captions demo, live WASAPI mic dB meter, full RAM/Disk history caps, and Real-Time HSL Custom Theme Studio!
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "win_settings.h"
#include "win_audio.h"
#include "win_deliver.h"
#include "win_gpu.h"

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_codec.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_glow.h"
#include "core/rosie_hub_model.h"
#include "core/rosie_hw.h"
#include "core/rosie_iot.h"
#include "core/rosie_model_registry.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_physics.h"
#include "core/rosie_pqc.h"
#include "core/rosie_qr.h"
#include "core/rosie_remote.h"
#include "core/rosie_speaker.h"
#include "core/rosie_tls.h"
#include "core/rosie_vault_ui.h"

#include <math.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SET_TIMER_ID           4
#define SET_FRAME_MS           8
#define SET_SURF_W             1440
#define SET_SURF_H             440
#define SET_GLOW_W             240
#define SET_GLOW_H             60
#define SET_PILL_HUB_W         540.0
#define SET_PILL_BROWSE_W      648.0
#define SET_PILL_SYS_BROWSE_W  420.0
#define SET_PILL_SLIDER_W      448.0
#define SET_PILL_CHOICE_W      486.0
#define SET_PILL_STUDIO_W      496.0
#define SET_PILL_POS_W         248.0
#define SET_PILL_H             46.0
#define SET_CAT_COUNT          10
#define SET_ROSIE_CAT_START    0
#define SET_ROSIE_CAT_COUNT    7
#define SET_SYS_CAT_START      7
#define SET_SYS_CAT_COUNT      3
#define SET_CAT_PRIVACY        5
#define SET_CAT_PROFILES       6
#define SET_CAT_MODEL          7
#define SET_CAT_NETWORK        8
#define SET_CAT_IOT            9
#define SET_MAX_OPTS           10
#define SET_OPT_SPACING        152.0
#define SET_HUB_OPT_SPACING    196.0
#define SET_CHOICE_SPACING     108.0
#define SET_VOICE_BARS         22
#define SET_ENROLL_MAX_SAMPLES (ROSIE_WIN_SAMPLE_RATE * 5) /* 5.0 s @ 16 kHz */

/* Background I/O worker job flags (serialized on `io_thread`, zero UI-thread disk I/O). */
enum {
    WIO_REFRESH_ALL        = (1u << 0),
    WIO_REFRESH_STATUS     = (1u << 1),
    WIO_VERIFY_AUDIT       = (1u << 2),
    WIO_SAVE_VAULT         = (1u << 3),
    WIO_SAVE_IOT           = (1u << 4),
    WIO_COPY_BRIDGE_TOK    = (1u << 5),
    WIO_OPEN_VAULT_PRIV    = (1u << 6),
    WIO_OPEN_VAULT_SHARED  = (1u << 7),
    WIO_OPEN_MEETING_VAULT = (1u << 8),
    WIO_OPEN_IOT_CFG       = (1u << 9),
    WIO_ENROLL_PCM         = (1u << 10),
    WIO_DISCOVER_IOT       = (1u << 11),
    WIO_OPEN_MODELS_CFG    = (1u << 12),
    WIO_RECONCILE_VAULT    = (1u << 13)
};

typedef enum { WOPT_BOOL = 0, WOPT_SLIDER, WOPT_CHOICE, WOPT_ACTION } WinOptKind;

typedef enum {
    WOID_NOISE_GATE = 0, WOID_PAUSE_MEDIA, WOID_MIC_GAIN, WOID_CEILING_DB, WOID_PREVIEW_ENABLED, WOID_PREVIEW_INTERVAL,
    WOID_POSITION, WOID_THEME, WOID_GLOW_INTENSITY, WOID_CAPTIONS, WOID_EDGE_MARGIN, WOID_SIDE_MARGIN, WOID_AUTO_HIDE,
    WOID_PRIMARY_LANG, WOID_SECONDARY_LANG, WOID_PRIMARY_THEME, WOID_SECONDARY_THEME,
    WOID_WAKE_ENABLED, WOID_WAKE_THRESHOLD, WOID_WAKE_VERIFY, WOID_WAKE_COOLDOWN, WOID_AUTO_STOP, WOID_SILENCE_MS, WOID_MAX_WAIT_MS, WOID_AUTO_STOP_TOGGLE,
    WOID_VOICE_CMDS, WOID_TRAILING_SEND, WOID_TRAILING_SPACE, WOID_RESTORE_CLIP, WOID_MAX_RECORD, WOID_DOUBLE_TAP, WOID_HIST_RAM, WOID_HIST_DISK,
    WOID_PRIV_INCOGNITO, WOID_PRIV_AUTO_HUSH, WOID_PRIV_IDLE_LOCK, WOID_PRIV_QUIET_HOURS, WOID_PRIV_VAULT_PRIV, WOID_PRIV_VAULT_SHARED, WOID_PRIV_VAULT_ENCRYPT, WOID_PRIV_VAULT_RECONCILE, WOID_PRIV_AUDIT_VERIFY,
    WOID_PROF_SELECT, WOID_PROF_RENAME, WOID_PROF_ENROLL, WOID_PROF_ROLE, WOID_PROF_LANG, WOID_PROF_VOICE, WOID_PROF_AGENT_PROMPT, WOID_PROF_REMOVE,
    WOID_MODEL_REGISTRY, WOID_HW_TIER, WOID_REMOVE_MODELS, WOID_CLEANUP_MODE, WOID_SPECULATIVE, WOID_KV_CACHE, WOID_APP_AWARE, WOID_IDLE_UNLOAD, WOID_ON_DEMAND, WOID_GAME_MODE,
    WOID_SRV_ENABLED, WOID_PAIR_HOST, WOID_PAIR_REMOTE, WOID_PQ_PIN, WOID_BRIDGE_TOKEN, WOID_SRV_PORT, WOID_REM_CODEC, WOID_SRV_WAKE, WOID_SRV_GAME_PAUSE, WOID_REM_FALLBACK,
    WOID_IOT_MQTT_ON, WOID_IOT_MQTT_HOST, WOID_IOT_MQTT_PORT, WOID_IOT_MQTT_PASS, WOID_IOT_HA_ON, WOID_IOT_HA_URL, WOID_IOT_HA_TOKEN, WOID_IOT_DISCOVER, WOID_IOT_DEVICES, WOID_IOT_OPEN_CFG,
} WinOptId;

typedef struct {
    WinOptId    id;
    const char *label;
    WinOptKind  kind;
    double      min_v, max_v, step_v;
    bool        uses_mic_meter;
} WinSettingOpt;

typedef struct {
    const char   *name;
    WinSettingOpt opts[SET_MAX_OPTS];
    int           opt_count;
} WinSettingCat;

static const WinSettingCat kCats[SET_CAT_COUNT] = {
    /* ---- Scope 0: Rosie UX Settings (indices 0..6) ---- */
    { "Audio", {
        { WOID_NOISE_GATE,        "Noise Gate",    WOPT_SLIDER, -60.0,  -10.0,   2.0, true  },
        { WOID_PAUSE_MEDIA,       "Pause Media",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_MIC_GAIN,          "Mic Gain",      WOPT_SLIDER,   0.5,    3.0,   0.1, true  },
        { WOID_CEILING_DB,        "Ceiling",       WOPT_SLIDER, -18.0,   -1.0,   1.0, true  },
        { WOID_PREVIEW_ENABLED,   "Live Preview",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PREVIEW_INTERVAL,  "Preview Rate",  WOPT_SLIDER, 250.0, 1000.0,  50.0, false },
    }, 6 },
    { "HUD", {
        { WOID_POSITION,          "Position",      WOPT_CHOICE,   0.0,    6.0,   1.0, false },
        { WOID_THEME,             "Theme",         WOPT_CHOICE,   0.0,    6.0,   1.0, false },
        { WOID_GLOW_INTENSITY,    "Glow",          WOPT_SLIDER,   0.0,    1.8,   0.1, false },
        { WOID_CAPTIONS,          "Captions",      WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_EDGE_MARGIN,       "Edge Margin",   WOPT_SLIDER,   8.0,   64.0,   4.0, false },
        { WOID_SIDE_MARGIN,       "Side Margin",   WOPT_SLIDER,   8.0,   96.0,   4.0, false },
        { WOID_AUTO_HIDE,         "Auto-Hide",     WOPT_SLIDER,   1.5,   10.0,   0.5, false },
    }, 7 },
    { "Language", {
        { WOID_PRIMARY_LANG,      "Primary",       WOPT_CHOICE,   0.0,    9.0,   1.0, false },
        { WOID_SECONDARY_LANG,    "Secondary",     WOPT_CHOICE,   0.0,    9.0,   1.0, false },
        { WOID_PRIMARY_THEME,     "Primary Glow",  WOPT_CHOICE,   0.0,    6.0,   1.0, false },
        { WOID_SECONDARY_THEME,   "Second Glow",   WOPT_CHOICE,   0.0,    6.0,   1.0, false },
    }, 4 },
    { "Wake", {
        { WOID_WAKE_ENABLED,      "Hey Rosie",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_WAKE_THRESHOLD,    "Sensitivity",   WOPT_SLIDER,  0.25,   0.85,  0.05, false },
        { WOID_WAKE_VERIFY,       "Wake Verify",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_WAKE_COOLDOWN,     "Cooldown",      WOPT_SLIDER,  500.,  6000., 250.0, false },
        { WOID_AUTO_STOP,         "Auto-Stop",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_SILENCE_MS,        "Silence Wait",  WOPT_SLIDER, 1200.,  6000., 200.0, false },
        { WOID_MAX_WAIT_MS,       "No-Speech Wait",WOPT_SLIDER, 3000., 20000., 500.0, false },
        { WOID_AUTO_STOP_TOGGLE,  "Toggle Stop",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 8 },
    { "Controls", {
        { WOID_VOICE_CMDS,        "Voice Cmds",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_TRAILING_SEND,     "Trailing Send", WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_TRAILING_SPACE,    "Trailing Space",WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_RESTORE_CLIP,      "Restore Clip",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_MAX_RECORD,        "Max Record",    WOPT_CHOICE,   0.0,    4.0,   1.0, false },
        { WOID_DOUBLE_TAP,        "Double-Tap",    WOPT_SLIDER, 200.0,  800.0,  20.0, false },
        { WOID_HIST_RAM,          "RAM History",   WOPT_CHOICE,   0.0,    7.0,   1.0, false },
        { WOID_HIST_DISK,         "Disk History",  WOPT_CHOICE,   0.0,    7.0,   1.0, false },
    }, 8 },
    { "Privacy", {
        { WOID_PRIV_INCOGNITO,      "Incognito",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PRIV_AUTO_HUSH,      "Auto-Hush",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PRIV_IDLE_LOCK,      "Idle Lock",     WOPT_CHOICE,   0.0,    4.0,   1.0, false },
        { WOID_PRIV_QUIET_HOURS,    "Quiet Hours",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PRIV_VAULT_PRIV,     "Private Vault", WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PRIV_VAULT_SHARED,   "Shared Vault",  WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PRIV_VAULT_ENCRYPT,  "Encrypt Vault", WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PRIV_VAULT_RECONCILE,"Sync Vault",    WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PRIV_AUDIT_VERIFY,   "Audit Log",     WOPT_ACTION,   0.0,    0.0,   1.0, false },
    }, 9 },
    { "Profiles", {
        { WOID_PROF_SELECT,       "Profile",       WOPT_CHOICE,   0.0,    0.0,   1.0, false },
        { WOID_PROF_RENAME,       "Rename",        WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PROF_ENROLL,       "Enroll",        WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PROF_ROLE,         "Role",          WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_PROF_LANG,         "Language",      WOPT_CHOICE,   0.0,   10.0,   1.0, false },
        { WOID_PROF_VOICE,        "Voice",         WOPT_CHOICE,   0.0,    5.0,   1.0, false },
        { WOID_PROF_AGENT_PROMPT, "Agent Prompt",  WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_PROF_REMOVE,       "Remove",        WOPT_ACTION,   0.0,    0.0,   1.0, false },
    }, 8 },
    /* ---- Scope 1: System Engine Settings (indices 7..9) ---- */
    { "Model", {
        { WOID_MODEL_REGISTRY,    "Model Studio",  WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_HW_TIER,           "Model",         WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_REMOVE_MODELS,     "Remove Models", WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_CLEANUP_MODE,      "Cleanup",       WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_SPECULATIVE,       "Fast Draft",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_KV_CACHE,          "KV Cache",      WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_APP_AWARE,         "App-Aware",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_IDLE_UNLOAD,       "Idle Unload",   WOPT_CHOICE,   0.0,    4.0,   1.0, false },
        { WOID_ON_DEMAND,         "On-Demand",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_GAME_MODE,         "Game Mode",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 10 },
    { "Network", {
        { WOID_SRV_ENABLED,       "Host Server",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PAIR_HOST,         "Pair Device",   WOPT_CHOICE,   0.0,    5.0,   1.0, false },
        { WOID_PAIR_REMOTE,       "Connect",       WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_PQ_PIN,            "PQ Key (Adv)",  WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_BRIDGE_TOKEN,      "Bridge Token",  WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_SRV_PORT,          "Port",          WOPT_SLIDER, 7000.0, 9000.0, 10.0, false },
        { WOID_REM_CODEC,         "Codec",         WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_SRV_WAKE,          "Remote Wake",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_SRV_GAME_PAUSE,    "Game Pause",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_REM_FALLBACK,      "Fallback",      WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 10 },
    { "Smart Home", {
        { WOID_IOT_MQTT_ON,       "MQTT",          WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_IOT_MQTT_HOST,     "MQTT Host",     WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_IOT_MQTT_PORT,     "MQTT Port",     WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_IOT_MQTT_PASS,     "MQTT Auth",     WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_IOT_HA_ON,         "Home Asst",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_IOT_HA_URL,        "HA URL",        WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_IOT_HA_TOKEN,      "HA Token",      WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_IOT_DISCOVER,      "Discover",      WOPT_ACTION,   0.0,    0.0,   1.0, false },
        { WOID_IOT_DEVICES,       "Devices",       WOPT_CHOICE,   0.0,    0.0,   1.0, false },
        { WOID_IOT_OPEN_CFG,      "IoT Config",    WOPT_ACTION,   0.0,    0.0,   1.0, false },
    }, 10 },
};

static const char *const kPosNames[]      = { "bottom-center", "bottom-left", "bottom-right", "top-center", "top-left", "top-right", "center" };
static const char *const kPosLabels[]     = { "Bottom", "Bot-Left", "Bot-Right", "Top", "Top-Left", "Top-Right", "Center" };
static const char *const kThemeNames[]    = { "rose", "gemini", "aurora", "sunset", "crimson", "matugen", "custom" };
static const char *const kThemeLabels[]   = { "Rose", "Gemini", "Aurora", "Sunset", "Crimson", "Matugen", "Custom" };
static const char *const kStopLabels[]    = { "Start", "Mid", "Glow" };
static const char *const kChanLabels[]    = { "Hue", "Sat", "Light" };
static const char *const kCapNames[]      = { "char", "word", "off" };
static const char *const kCapLabels[]     = { "Per-Char", "Per-Word", "Static" };
static const char *const kCapRowLabels[]  = { "Style", "Min", "Max", "Curve" };
static const RosieCleanupMode kCleanupModes[] = {
    ROSIE_CLEANUP_POLISHED, ROSIE_CLEANUP_FAITHFUL, ROSIE_CLEANUP_MINIMAL, ROSIE_CLEANUP_OFF
};
static const char *const kCleanupNames[]  = { "polished", "faithful", "minimal", "off" };
static const char *const kCleanupLabels[] = { "Polished", "Faithful", "Minimal", "Off" };
static const char *const kKvNames[]       = { "f16", "q8_0", "q4_0" };
static const char *const kKvLabels[]      = { "FP16", "Q8_0", "Q4_0" };
static const int         kIdleVals[]      = { 0, 60, 180, 300, 600 };
static const char *const kIdleLabels[]    = { "Never", "1 min", "3 min", "5 min", "10 min" };
static const int         kMaxRecVals[]    = { 60, 180, 300, 600, 1800 };
static const char *const kMaxRecLabels[]  = { "1 min", "3 min", "5 min", "10 min", "30 min" };
static const char *const kLangCodes[]     = { "en", "tr", "de", "fr", "es", "it", "pt", "ja", "ko", "zh" };
static const char *const kLangLabels[]    = { "EN", "TR", "DE", "FR", "ES", "IT", "PT", "JA", "KO", "ZH" };
static const char *const kTierLabels[]       = { "Gemma 4 E4B", "Gemma 4 E2B", "E2B \xC2\xB7 CPU", "Remote Server" };
static const char *const kRmModLabels[]      = { "Keep", "Delete Cached" };
static const char *const kCodecNames[]       = { "auto", "pcm16", "opus" };
static const char *const kCodecLabels[]      = { "Auto", "PCM16", "Opus" };
static const char *const kPairHostLabels[]   = {
    "Copy Link", "Copy Secret Key", "Copy Host Key", "Switch IP", "Rotate Secret", "Toggle Host"
};
static const char *const kPairRemoteLabels[] = { "Paste & Pair", "Test Link", "Disconnect" };
static const int         kRamVals[]       = { 0, 10, 20, 50, 100, 250, 500, 1000 };
static const char *const kRamLabels[]     = { "Off", "10", "20", "50", "100", "250", "500", "1000" };
static const int         kDiskVals[]      = { 0, 50, 100, 250, 500, 1000, 5000, 50000 };
static const char *const kDiskLabels[]    = { "Off", "50", "100", "250", "500", "1000", "5000", "50k" };

static const int         kIdleLockVals[]     = { 0, 5, 10, 30, 60 };
static const char *const kIdleLockLabels[]   = { "Off", "5m", "10m", "30m", "60m" };
static const RosieRole   kProfRoles[]        = { ROSIE_ROLE_OWNER, ROSIE_ROLE_TRUSTED, ROSIE_ROLE_CONTACT, ROSIE_ROLE_SANDBOX };
static const char *const kProfRoleLabels[]   = { "Owner", "Trusted", "Contact", "Sandbox" };
static const char *const kProfLangCodes[]    = { "", "en", "tr", "de", "fr", "es", "it", "pt", "ja", "ko", "zh" };
static const char *const kProfLangLabels[]   = { "Auto", "EN", "TR", "DE", "FR", "ES", "IT", "PT", "JA", "KO", "ZH" };
static const char *const kProfVoiceCodes[]   = { "", "F1", "F2", "F3", "M1", "M2" };
static const char *const kProfVoiceLabels[]  = { "Default", "F1", "F2", "F3", "M1", "M2" };
static const char *const kPqPinLabels[]      = { "Copy Key", "Rotate Key", "Clear Key" };
static const char *const kIotHostLabels[]    = { "Paste Clip", "Clear" };
static const int         kIotPortVals[]      = { 1883, 8883, 1884, 8884 };
static const char *const kIotPortLabels[]    = { "1883", "8883 (TLS)", "1884", "8884" };
static const char *const kIotTokenLabels[]   = { "Paste Clip", "Clear" };

typedef struct {
    HWND                      hwnd;
    HWND                      prev_fg;
    RosieWinGpu              *gpu;
    int                       logical_w;
    int                       logical_h;

    RosieConfig              *cfg;
    const char               *config_path;
    char                      active_lang[16];
    char                      active_mic[128];
    char                      net_action_msg[128];
    RosieQr                   pair_qr;
    bool                      pair_qr_valid;
    char                      pair_uri[512];
    char                      pair_ip[64];
    char                      pair_fp[65];
    int                       pair_host_idx;
    bool                      pair_use_lan;
    int                       pair_remote_idx;
    int                       pq_pin_idx;
    int                       prof_idx;
    bool                      prof_rm_armed;
    int                       iot_host_idx;
    int                       iot_tok_idx;
    int                       iot_dev_idx;

    RosieMutex                probe_mu;
    bool                      probe_inflight;
    char                      probe_status[160];
    HANDLE                    probe_thread;   /* joined on teardown (never detached) */
    /* Off-UI-thread cached-model disk scan / removal (guarded by probe_mu). */
    HANDLE                    models_thread;
    bool                      models_busy;
    bool                      models_valid;
    int                       models_cnt;
    uint64_t                  models_bytes;
    int64_t                   models_scan_us;
    char                      models_msg[128];
    char                      cached_local_ip[64];

    /* Single tracked background I/O worker for Hub status, Audit, Vault, Profiles & Smart Home. */
    HANDLE                    io_thread;
    HANDLE                    io_event;
    bool                      io_stop;
    uint32_t                  io_jobs;
    bool                      io_priv_incognito;
    bool                      io_priv_auto_hush;
    bool                      io_priv_quiet_hours;
    bool                      io_vault_encrypt_default;
    int                       io_priv_idle_lock_min;
    char                      io_meeting_export_dir[512];
    RosieHubStatus            io_status_out;
    bool                      io_status_dirty;
    RosieSpeakerVault         io_vault_out;
    bool                      io_vault_dirty;
    RosieIotConfig            io_iot_out;
    bool                      io_iot_dirty;
    RosieSpeakerVault         io_vault_to_save;
    RosieIotConfig            io_iot_to_save;
    float                    *io_enroll_pcm;
    size_t                    io_enroll_n;
    char                      io_enroll_name[64];
    char                      io_toast_out[192];
    bool                      io_toast_dirty;
    char                      pending_clip_secret[128];
    char                      pending_clip_toast[128];
    bool                      pending_clip_ready;
    char                      pending_open_dir[512];
    char                      pending_open_dir_toast[128];
    bool                      pending_open_dir_ready;
    char                      pending_open_file[512];
    char                      pending_open_file_toast[128];
    bool                      pending_open_file_ready;
    char                      io_local_ip_out[64];
    bool                      io_local_ip_dirty;

    /* Game-Style Hub Home + Settings model (shared `rosie_hub_model.h`, UI-thread copies). */
    RosieHubNavState          hub_nav;
    RosieHubStatus            hub_status;
    RosieSpeakerVault         spk_vault;
    RosieIotConfig            iot_cfg;
    bool                      hub_focus_rail;
    int                       hub_prev_pillar;
    double                    hub_prev_act_val;
    int                       hub_swap_dir;
    double                    hub_slot_cx[ROSIE_HUB_PILLAR_COUNT];
    double                    hub_base_w[ROSIE_HUB_PILLAR_COUNT];
    bool                      hub_w_measured;
    double                    hub_act_slot_cx[8];
    int                       hub_act_slot_cnt;
    double                    hub_act_slot_y;
    int                       last_rosie_cat;
    int                       last_sys_cat;
    char                      toast_msg[192];
    double                    toast_until;

    RosieWinSettingsChangedFn on_changed;
    RosieWinHubActionFn       on_hub_action;
    void                     *on_changed_ud;

    bool                      focus_rail;
    bool                      editing;
    bool                      closing;
    int                       cat_idx;
    int                       prev_cat_idx;
    double                    prev_opt_val;
    int                       cat_swap_dir;
    int                       opt_idx[SET_CAT_COUNT];
    double                    cat_slot_cx[SET_CAT_COUNT];
    double                    cat_base_w[SET_CAT_COUNT];
    bool                      cat_w_measured;
    double                    opt_slot_cx[SET_MAX_OPTS];
    int                       opt_slot_cnt;
    double                    opt_slot_y;
    double                    last_pill_x0, last_pill_y0, last_pill_w;

    bool                      custom_studio;
    int                       custom_stop;
    int                       custom_row;
    double                    custom_h[3], custom_s[3], custom_l[3];
    bool                      custom_dirty;
    double                    custom_save_at;

    /* Interactive Voice-Mapping Tuner inside HUD -> Captions (↑/↓: Style/Min/Max/Curve, ←/→: tune!) */
    int                       cap_row;
    bool                      cap_dirty;
    double                    cap_save_at;

    /* Live 5-second WASAPI mic voice enrollment inside the morphed glass pill. */
    RosieMutex                enroll_mu;
    bool                      enroll_active;
    double                    enroll_start_t;
    float                    *enroll_pcm;
    size_t                    enroll_len;
    size_t                    enroll_cap;

    double                    anim_time;
    int64_t                   last_tick_us;
    RosieSpring               enter_spring;
    RosieSpring               hub_spring; /* 0.0 = Hub Home, 1.0 = Settings */
    RosieSpring               hub_pillar_glow[ROSIE_HUB_PILLAR_COUNT];
    RosieSpring               hub_pillar_lens;
    RosieSpring               hub_focus_spring;
    RosieSpring               hub_act_spring;
    RosieSpring               hub_swap_spring;
    RosieSpring               cat_glow[SET_CAT_COUNT];
    RosieSpring               cat_lens;
    RosieSpring               cat_swap_spring;
    RosieSpring               focus_spring;
    RosieSpring               opt_spring;
    RosieSpring               edit_spring;
    RosieSpring               custom_studio_spring;
    RosieSpring               custom_stop_lens;
    RosieSpring               pill_w_spring;
    RosieSpring               pill_kick;
    RosieSpring               choice_spring;
    RosieSpring               meter_spring;

    RosieWinAudio            *mic_stream;
    atomic_int                mic_db_milli;
    double                    voice_bars[SET_VOICE_BARS];
    double                    voice_bar_accum;

    uint8_t                   glow_small[SET_GLOW_W * SET_GLOW_H * 4];
} WinSettings;

static WinSettings *g_settings = NULL;

static double dclamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }
static int    iclamp(int v, int lo, int hi)          { return v < lo ? lo : (v > hi ? hi : v); }

static void fmt_toml_double(char *buf, size_t cap, const char *fmt, double v) {
    snprintf(buf, cap, fmt, v);
    for (char *p = buf; *p; p++) if (*p == ',') *p = '.';
}

static bool parse_hex_rgb(const char *hex, RosieGlowRgb *out) {
    if (!hex || !out) return false;
    if (*hex == '#') hex++;
    if (strlen(hex) < 6) return false;
    unsigned int v = (unsigned int)strtoul(hex, NULL, 16);
    out->r = (double)((v >> 16) & 0xFF) / 255.0;
    out->g = (double)((v >> 8)  & 0xFF) / 255.0;
    out->b = (double)(v         & 0xFF) / 255.0;
    return true;
}

static void rgb_to_hex(RosieGlowRgb c, char out[8]) {
    snprintf(out, 8, "#%02x%02x%02x",
             iclamp((int)lrint(c.r * 255.0), 0, 255),
             iclamp((int)lrint(c.g * 255.0), 0, 255),
             iclamp((int)lrint(c.b * 255.0), 0, 255));
}

static void resolve_palette(const RosieConfig *cfg, const char *lang, RosieGlowRgb out[3]) {
    out[0] = (RosieGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (RosieGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (RosieGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;
    const char *tn = NULL;
    if (lang && *lang) {
        char *low = rosie_utf8_tolower(lang);
        tn = (const char *)rosie_map_get(&cfg->lang_themes, low);
        free(low);
    }
    if (tn && *tn) {
        char *tlow = rosie_utf8_tolower(tn);
        const RosieNamedTheme *nt = (const RosieNamedTheme *)rosie_map_get(&cfg->named_themes, tlow);
        free(tlow);
        if (nt && nt->count > 0) {
            for (size_t i = 0; i < 3; i++) parse_hex_rgb(nt->colors[i < nt->count ? i : nt->count - 1], &out[i]);
            return;
        }
        if (rosie_str_ieq(tn, "custom") && cfg->custom_color_count > 0) {
            for (size_t i = 0; i < 3; i++) parse_hex_rgb(cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1], &out[i]);
            return;
        }
        if (rosie_str_ieq(tn, "rose"))    { out[0]=(RosieGlowRgb){0.89,0.34,0.43}; out[1]=(RosieGlowRgb){0.76,0.22,0.44}; out[2]=(RosieGlowRgb){0.96,0.50,0.58}; return; }
        if (rosie_str_ieq(tn, "aurora"))  { out[0]=(RosieGlowRgb){0.08,0.90,0.66}; out[1]=(RosieGlowRgb){0.14,0.72,1.00}; out[2]=(RosieGlowRgb){0.54,0.34,1.00}; return; }
        if (rosie_str_ieq(tn, "sunset"))  { out[0]=(RosieGlowRgb){1.00,0.32,0.42}; out[1]=(RosieGlowRgb){0.96,0.28,0.68}; out[2]=(RosieGlowRgb){0.56,0.32,0.98}; return; }
        if (rosie_str_ieq(tn, "crimson")) { out[0]=(RosieGlowRgb){0.91,0.12,0.20}; out[1]=(RosieGlowRgb){1.00,0.30,0.35}; out[2]=(RosieGlowRgb){1.00,0.52,0.56}; return; }
        if (rosie_str_ieq(tn, "matugen")) { out[0]=(RosieGlowRgb){0.35,0.85,0.78}; out[1]=(RosieGlowRgb){0.56,0.75,0.95}; out[2]=(RosieGlowRgb){0.62,0.88,0.84}; return; }
        if (rosie_str_ieq(tn, "gemini"))  return;
    }
    if (cfg->palette == ROSIE_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) parse_hex_rgb(cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1], &out[i]);
    } else if (cfg->palette == ROSIE_PAL_ROSE) {
        out[0]=(RosieGlowRgb){0.89,0.34,0.43}; out[1]=(RosieGlowRgb){0.76,0.22,0.44}; out[2]=(RosieGlowRgb){0.96,0.50,0.58};
    } else if (cfg->palette == ROSIE_PAL_AURORA) {
        out[0]=(RosieGlowRgb){0.08,0.90,0.66}; out[1]=(RosieGlowRgb){0.14,0.72,1.00}; out[2]=(RosieGlowRgb){0.54,0.34,1.00};
    } else if (cfg->palette == ROSIE_PAL_SUNSET) {
        out[0]=(RosieGlowRgb){1.00,0.32,0.42}; out[1]=(RosieGlowRgb){0.96,0.28,0.68}; out[2]=(RosieGlowRgb){0.56,0.32,0.98};
    } else if (cfg->palette == ROSIE_PAL_MATUGEN) {
        out[0]=(RosieGlowRgb){0.35,0.85,0.78}; out[1]=(RosieGlowRgb){0.56,0.75,0.95}; out[2]=(RosieGlowRgb){0.62,0.88,0.84};
    }
}

static bool settings_places_above(const WinSettings *s) {
    RosiePosition pos = s->cfg ? s->cfg->position : ROSIE_POS_BOTTOM_CENTER;
    return !(pos == ROSIE_POS_TOP_CENTER || pos == ROSIE_POS_TOP_LEFT || pos == ROSIE_POS_TOP_RIGHT);
}

static const WinSettingOpt *current_opt(const WinSettings *s) {
    const WinSettingCat *c = &kCats[s->cat_idx];
    return &c->opts[iclamp(s->opt_idx[s->cat_idx], 0, c->opt_count - 1)];
}

static int find_str_idx(const char *const *arr, int count, const char *val) {
    if (!val) return 0;
    for (int i = 0; i < count; i++) if (rosie_str_ieq(arr[i], val)) return i;
    return 0;
}

static int current_hw_tier_idx(const RosieConfig *cfg) {
    if (!cfg) return 0;
    if (cfg->remote_enabled) return 3;
    if (!cfg->llm_use_gpu || cfg->llm_gpu_layers == 0) return 2;
    if (cfg->llm_model && strstr(cfg->llm_model, "e2b")) return 1;
    return 0;
}

static const char *lang_theme_for(const RosieConfig *cfg, const char *lang) {
    if (!cfg || !lang || !*lang) return "gemini";
    char *low = rosie_utf8_tolower(lang);
    const char *tn = (const char *)rosie_map_get(&cfg->lang_themes, low);
    free(low);
    return (tn && *tn) ? tn : rosie_palette_name(cfg->palette);
}

static void custom_theme_sync_cfg(WinSettings *s) {
    if (!s->cfg) return;
    s->cfg->palette = ROSIE_PAL_CUSTOM;
    s->cfg->custom_color_count = 3;
    for (int i = 0; i < 3; i++) {
        char hex[8];
        rgb_to_hex(rosie_gpu_hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]), hex);
        free(s->cfg->custom_colors[i]);
        s->cfg->custom_colors[i] = rosie_strdup(hex);
    }
    const char *lang = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
    if (lang && *lang) {
        char *lk = rosie_utf8_tolower(lang);
        rosie_map_set(&s->cfg->lang_themes, lk, rosie_strdup("custom"));
        free(lk);
    }
}

static void custom_theme_flush_save(WinSettings *s) {
    if (!s->custom_dirty || !s->cfg) return;
    s->custom_dirty = false;
    custom_theme_sync_cfg(s);
    if (s->config_path) {
        char arr[96];
        snprintf(arr, sizeof(arr), "[\"%s\", \"%s\", \"%s\"]",
                 s->cfg->custom_colors[0], s->cfg->custom_colors[1], s->cfg->custom_colors[2]);
        rosie_config_write_key(s->config_path, "hud", "palette", "\"custom\"");
        rosie_config_write_key(s->config_path, "hud", "custom_colors", arr);
        const char *lang = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
        if (lang && *lang) {
            char *lk = rosie_utf8_tolower(lang);
            rosie_config_write_key(s->config_path, "language.themes", lk, "\"custom\"");
            free(lk);
        }
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void custom_theme_seed_from_active(WinSettings *s) {
    RosieGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    for (int i = 0; i < 3; i++) rosie_gpu_rgb_to_hsl(cols[i], &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
}

static void custom_theme_enter(WinSettings *s) {
    if (s->cfg && s->cfg->palette == ROSIE_PAL_CUSTOM && s->cfg->custom_color_count >= 3) {
        for (int i = 0; i < 3; i++) {
            RosieGlowRgb rgb = { 0.24, 0.52, 1.0 };
            parse_hex_rgb(s->cfg->custom_colors[i], &rgb);
            rosie_gpu_rgb_to_hsl(rgb, &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
        }
    } else {
        custom_theme_seed_from_active(s);
    }
    s->custom_studio = true;
    s->custom_stop   = 0;
    s->custom_row    = 0;
    rosie_spring_reset(&s->custom_stop_lens, 0.0);
    custom_theme_sync_cfg(s);
    s->custom_dirty   = true;
    s->custom_save_at = s->anim_time + 0.18;
}

static void cap_tuner_flush_save(WinSettings *s) {
    if (!s || !s->cap_dirty || !s->cfg) return;
    s->cap_dirty = false;
    if (s->config_path) {
        char buf[32];
        snprintf(buf, sizeof(buf), "\"%s\"", kCapNames[iclamp((int)s->cfg->preview_expressive, 0, 2)]);
        rosie_config_write_key(s->config_path, "preview", "expressive_text", buf);
        fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg->preview_expr_min_px);
        rosie_config_write_key(s->config_path, "preview", "expressive_min_px", buf);
        fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg->preview_expr_max_px);
        rosie_config_write_key(s->config_path, "preview", "expressive_max_px", buf);
        fmt_toml_double(buf, sizeof(buf), "%.2f", s->cfg->preview_expr_curve);
        rosie_config_write_key(s->config_path, "preview", "expressive_curve", buf);
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void cap_tuner_step(WinSettings *s, int dir) {
    if (!s || !s->cfg) return;
    if (s->cap_row == 0) {
        int next = ((int)s->cfg->preview_expressive + dir + 3) % 3;
        s->cfg->preview_expressive = (RosieExpressiveMode)next;
    } else if (s->cap_row == 1) {
        double v = dclamp(s->cfg->preview_expr_min_px + (double)dir * 1.0, 10.0, 24.0);
        if (v > s->cfg->preview_expr_max_px - 3.0) v = s->cfg->preview_expr_max_px - 3.0;
        s->cfg->preview_expr_min_px = v;
    } else if (s->cap_row == 2) {
        double v = dclamp(s->cfg->preview_expr_max_px + (double)dir * 1.0, 18.0, 46.0);
        if (v < s->cfg->preview_expr_min_px + 3.0) v = s->cfg->preview_expr_min_px + 3.0;
        s->cfg->preview_expr_max_px = v;
    } else {
        s->cfg->preview_expr_curve = dclamp(round((s->cfg->preview_expr_curve + (double)dir * 0.1) * 10.0) / 10.0, 0.4, 2.0);
    }
    s->cap_dirty   = true;
    s->cap_save_at = s->anim_time + 0.16;
    s->pill_kick.velocity += 75.0;
}

static void on_win_mic_pcm(const float *samples, size_t count, void *ud) {
    WinSettings *s = (WinSettings *)ud;
    if (!s || !samples || count == 0) return;
    double sum = 0.0;
    for (size_t i = 0; i < count; i++) sum += (double)samples[i] * (double)samples[i];
    double rms  = sqrt(sum / (double)count);
    double gain = s->cfg ? s->cfg->audio_gain : 1.0;
    double db   = dclamp((rms > 1e-6) ? (20.0 * log10(rms * gain)) : -72.0, -72.0, 0.0);
    atomic_store(&s->mic_db_milli, (int)lrint(db * 100.0));

    if (s->enroll_active) {
        rosie_mutex_lock(&s->enroll_mu);
        if (s->enroll_active && s->enroll_pcm && s->enroll_len < s->enroll_cap) {
            size_t avail = s->enroll_cap - s->enroll_len;
            size_t take  = (count < avail) ? count : avail;
            memcpy(s->enroll_pcm + s->enroll_len, samples, take * sizeof(float));
            s->enroll_len += take;
        }
        rosie_mutex_unlock(&s->enroll_mu);
    }
}

static void sync_mic_meter(WinSettings *s) {
    const WinSettingOpt *opt = current_opt(s);
    bool in_settings = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS);
    bool want = !s->closing && (
        s->enroll_active ||
        (in_settings && s->editing && (
            s->custom_studio || opt->uses_mic_meter ||
            opt->id == WOID_THEME || opt->id == WOID_GLOW_INTENSITY ||
            opt->id == WOID_CAPTIONS ||
            opt->id == WOID_PRIMARY_THEME || opt->id == WOID_SECONDARY_THEME
        ))
    );
    if (want && !s->mic_stream) {
        atomic_store(&s->mic_db_milli, -7000);
        memset(s->voice_bars, 0, sizeof(s->voice_bars));
        s->voice_bar_accum = 0.0;
        s->mic_stream = rosie_win_audio_start(s->active_mic[0] ? s->active_mic : NULL, on_win_mic_pcm, s);
    } else if (!want && s->mic_stream) {
        rosie_win_audio_stop(s->mic_stream);
        s->mic_stream = NULL;
    }
}

static int scope_start(const WinSettings *s) {
    return (s && s->hub_nav.settings_system_tab) ? SET_SYS_CAT_START : SET_ROSIE_CAT_START;
}

static int scope_count(const WinSettings *s) {
    return (s && s->hub_nav.settings_system_tab) ? SET_SYS_CAT_COUNT : SET_ROSIE_CAT_COUNT;
}

static void win_set_toast(WinSettings *s, const char *msg) {
    if (!s || !msg) return;
    rosie_strlcpy(s->toast_msg, msg, sizeof(s->toast_msg));
    s->toast_until = s->anim_time + 3.6;
}

static const RosieSpeakerProfile *active_profile(const WinSettings *s) {
    if (!s || s->spk_vault.count == 0u) return NULL;
    int idx = iclamp(s->prof_idx, 0, (int)s->spk_vault.count - 1);
    return &s->spk_vault.items[idx];
}

static int role_to_choice_idx(RosieRole r) {
    for (int i = 0; i < 4; i++) if (kProfRoles[i] == r) return i;
    return 2;
}

static int opt_choice_count(const WinSettings *s, WinOptId id) {
    switch (id) {
        case WOID_POSITION: return 7;
        case WOID_THEME: case WOID_PRIMARY_THEME: case WOID_SECONDARY_THEME: return 7;
        case WOID_CAPTIONS: case WOID_KV_CACHE: case WOID_REM_CODEC: case WOID_PAIR_REMOTE:
        case WOID_PQ_PIN: return 3;
        case WOID_HW_TIER: case WOID_CLEANUP_MODE:
        case WOID_PROF_ROLE: case WOID_IOT_MQTT_PORT: return 4;
        case WOID_PAIR_HOST: return 6;
        case WOID_IDLE_UNLOAD: case WOID_MAX_RECORD: case WOID_PRIV_IDLE_LOCK: return 5;
        case WOID_PROF_VOICE: return 6;
        case WOID_PRIMARY_LANG: case WOID_SECONDARY_LANG: return 10;
        case WOID_PROF_LANG: return 11;
        case WOID_HIST_RAM: case WOID_HIST_DISK: return 8;
        case WOID_REMOVE_MODELS: case WOID_IOT_MQTT_HOST: case WOID_IOT_MQTT_PASS:
        case WOID_IOT_HA_URL: case WOID_IOT_HA_TOKEN: return 2;
        case WOID_PRIV_VAULT_PRIV: case WOID_PRIV_VAULT_SHARED: case WOID_PRIV_VAULT_RECONCILE: case WOID_PRIV_AUDIT_VERIFY:
        case WOID_PROF_RENAME: case WOID_PROF_ENROLL: case WOID_PROF_AGENT_PROMPT: case WOID_PROF_REMOVE:
        case WOID_BRIDGE_TOKEN: case WOID_IOT_DISCOVER: case WOID_IOT_OPEN_CFG: case WOID_MODEL_REGISTRY: return 1;
        case WOID_PROF_SELECT:
            return (s && s->spk_vault.count > 0u) ? (int)s->spk_vault.count : 1;
        case WOID_IOT_DEVICES:
            return (s && s->iot_cfg.device_count > 0u) ? (int)s->iot_cfg.device_count : 1;
        default: return 2;
    }
}

static void opt_choice_label(const WinSettings *s, WinOptId id, int idx, char *buf, size_t cap) {
    switch (id) {
        case WOID_POSITION: rosie_strlcpy(buf, kPosLabels[iclamp(idx, 0, 6)], cap); return;
        case WOID_THEME: case WOID_PRIMARY_THEME: case WOID_SECONDARY_THEME:
            rosie_strlcpy(buf, kThemeLabels[iclamp(idx, 0, 6)], cap); return;
        case WOID_CAPTIONS: rosie_strlcpy(buf, kCapLabels[iclamp(idx, 0, 2)], cap); return;
        case WOID_HW_TIER: rosie_strlcpy(buf, kTierLabels[iclamp(idx, 0, 3)], cap); return;
        case WOID_REMOVE_MODELS: rosie_strlcpy(buf, kRmModLabels[iclamp(idx, 0, 1)], cap); return;
        case WOID_CLEANUP_MODE: rosie_strlcpy(buf, kCleanupLabels[iclamp(idx, 0, 3)], cap); return;
        case WOID_KV_CACHE: rosie_strlcpy(buf, kKvLabels[iclamp(idx, 0, 2)], cap); return;
        case WOID_IDLE_UNLOAD: rosie_strlcpy(buf, kIdleLabels[iclamp(idx, 0, 4)], cap); return;
        case WOID_MAX_RECORD: rosie_strlcpy(buf, kMaxRecLabels[iclamp(idx, 0, 4)], cap); return;
        case WOID_PRIMARY_LANG: case WOID_SECONDARY_LANG:
            rosie_strlcpy(buf, kLangLabels[iclamp(idx, 0, 9)], cap); return;
        case WOID_HIST_RAM: rosie_strlcpy(buf, kRamLabels[iclamp(idx, 0, 7)], cap); return;
        case WOID_HIST_DISK: rosie_strlcpy(buf, kDiskLabels[iclamp(idx, 0, 7)], cap); return;
        case WOID_PAIR_HOST: rosie_strlcpy(buf, kPairHostLabels[iclamp(idx, 0, 5)], cap); return;
        case WOID_PAIR_REMOTE: rosie_strlcpy(buf, kPairRemoteLabels[iclamp(idx, 0, 2)], cap); return;
        case WOID_REM_CODEC: rosie_strlcpy(buf, kCodecLabels[iclamp(idx, 0, 2)], cap); return;
        case WOID_PRIV_IDLE_LOCK: rosie_strlcpy(buf, kIdleLockLabels[iclamp(idx, 0, 4)], cap); return;
        case WOID_PRIV_VAULT_PRIV:
        case WOID_PRIV_VAULT_SHARED: rosie_strlcpy(buf, "Open Folder", cap); return;
        case WOID_PRIV_VAULT_RECONCILE: rosie_strlcpy(buf, "Sync & Index", cap); return;
        case WOID_PRIV_AUDIT_VERIFY: rosie_strlcpy(buf, "Verify Chain", cap); return;
        case WOID_PROF_SELECT:
            if (s && s->spk_vault.count > 0u) {
                int pi = iclamp(idx, 0, (int)s->spk_vault.count - 1);
                rosie_strlcpy(buf, s->spk_vault.items[pi].name, cap);
            } else {
                rosie_strlcpy(buf, "None", cap);
            }
            return;
        case WOID_PROF_RENAME: rosie_strlcpy(buf, "Paste Name", cap); return;
        case WOID_PROF_AGENT_PROMPT: rosie_strlcpy(buf, "Paste Prompt", cap); return;
        case WOID_PROF_ENROLL: rosie_strlcpy(buf, "Record 5s Mic", cap); return;
        case WOID_PROF_ROLE: rosie_strlcpy(buf, kProfRoleLabels[iclamp(idx, 0, 3)], cap); return;
        case WOID_PROF_LANG: rosie_strlcpy(buf, kProfLangLabels[iclamp(idx, 0, 10)], cap); return;
        case WOID_PROF_VOICE: rosie_strlcpy(buf, kProfVoiceLabels[iclamp(idx, 0, 5)], cap); return;
        case WOID_PROF_REMOVE: rosie_strlcpy(buf, "Delete", cap); return;
        case WOID_PQ_PIN: rosie_strlcpy(buf, kPqPinLabels[iclamp(idx, 0, 2)], cap); return;
        case WOID_BRIDGE_TOKEN: rosie_strlcpy(buf, "Copy Token", cap); return;
        case WOID_IOT_MQTT_HOST:
        case WOID_IOT_HA_URL: rosie_strlcpy(buf, kIotHostLabels[iclamp(idx, 0, 1)], cap); return;
        case WOID_IOT_MQTT_PORT: rosie_strlcpy(buf, kIotPortLabels[iclamp(idx, 0, 3)], cap); return;
        case WOID_IOT_MQTT_PASS:
        case WOID_IOT_HA_TOKEN: rosie_strlcpy(buf, kIotTokenLabels[iclamp(idx, 0, 1)], cap); return;
        case WOID_IOT_DISCOVER: rosie_strlcpy(buf, "Auto-Sync", cap); return;
        case WOID_IOT_DEVICES:
            if (s && s->iot_cfg.device_count > 0u) {
                int di = iclamp(idx, 0, (int)s->iot_cfg.device_count - 1);
                const char *dn = s->iot_cfg.devices[di].name[0] ? s->iot_cfg.devices[di].name : s->iot_cfg.devices[di].id;
                rosie_strlcpy(buf, dn, cap);
            } else {
                rosie_strlcpy(buf, "No Devices", cap);
            }
            return;
        case WOID_IOT_OPEN_CFG: rosie_strlcpy(buf, "Open iot.json", cap); return;
        case WOID_MODEL_REGISTRY: rosie_strlcpy(buf, "Open models.json", cap); return;
        default: rosie_strlcpy(buf, idx ? "On" : "Off", cap); return;
    }
}

static double opt_get_value(const WinSettings *s, WinOptId id) {
    const RosieConfig *c = s->cfg;
    if (!c) return 0.0;
    switch (id) {
        case WOID_NOISE_GATE:       return c->audio_noise_gate_db;
        case WOID_PAUSE_MEDIA:      return c->audio_auto_pause_media ? 1.0 : 0.0;
        case WOID_MIC_GAIN:         return c->audio_gain;
        case WOID_CEILING_DB:       return c->audio_ceiling_db;
        case WOID_PREVIEW_ENABLED:  return c->preview_enabled ? 1.0 : 0.0;
        case WOID_PREVIEW_INTERVAL: return (double)c->preview_interval_ms;
        case WOID_POSITION:         return (double)c->position;
        case WOID_THEME:            return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, s->active_lang));
        case WOID_GLOW_INTENSITY:   return c->glow_intensity;
        case WOID_CAPTIONS:         return (double)c->preview_expressive;
        case WOID_EDGE_MARGIN:      return (double)c->edge_margin_px;
        case WOID_SIDE_MARGIN:      return (double)c->side_margin_px;
        case WOID_AUTO_HIDE:        return c->auto_hide_secs;
        case WOID_HW_TIER:          return (double)current_hw_tier_idx(c);
        case WOID_REMOVE_MODELS:    return 0.0;
        case WOID_CLEANUP_MODE: {
            for (int i = 0; i < 4; i++) {
                if (kCleanupModes[i] == c->cleanup_mode) return (double)i;
            }
            return 1.0;
        }
        case WOID_SPECULATIVE:      return c->llm_speculative ? 1.0 : 0.0;
        case WOID_KV_CACHE:         return (double)find_str_idx(kKvNames, 3, c->llm_kv_cache);
        case WOID_APP_AWARE:        return c->app_aware ? 1.0 : 0.0;
        case WOID_IDLE_UNLOAD: {
            int v = c->asr_idle_unload_secs > 0 ? c->asr_idle_unload_secs : c->llm_idle_unload_secs;
            int best = 0;
            for (int i = 0; i < 5; i++) if (abs(kIdleVals[i] - v) < abs(kIdleVals[best] - v)) best = i;
            return (double)best;
        }
        case WOID_ON_DEMAND:        return c->asr_on_demand_loading ? 1.0 : 0.0;
        case WOID_GAME_MODE:        return c->game_mode_enabled ? 1.0 : 0.0;
        case WOID_PRIMARY_LANG:     return (double)find_str_idx(kLangCodes, 10, c->primary_language);
        case WOID_SECONDARY_LANG:   return (double)find_str_idx(kLangCodes, 10, c->secondary_language);
        case WOID_PRIMARY_THEME:    return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, c->primary_language));
        case WOID_SECONDARY_THEME:  return (double)find_str_idx(kThemeNames, 7, lang_theme_for(c, c->secondary_language));
        case WOID_WAKE_ENABLED:     return c->wake_enabled ? 1.0 : 0.0;
        case WOID_WAKE_THRESHOLD:   return c->wake_threshold;
        case WOID_WAKE_VERIFY:      return c->wake_verify_audio ? 1.0 : 0.0;
        case WOID_WAKE_COOLDOWN:    return (double)c->wake_cooldown_ms;
        case WOID_AUTO_STOP:        return c->auto_stop_enabled ? 1.0 : 0.0;
        case WOID_SILENCE_MS:       return (double)c->auto_stop_silence_ms;
        case WOID_MAX_WAIT_MS:      return (double)c->auto_stop_max_wait_ms;
        case WOID_AUTO_STOP_TOGGLE: return c->auto_stop_on_toggle ? 1.0 : 0.0;
        case WOID_VOICE_CMDS:       return c->commands_enabled ? 1.0 : 0.0;
        case WOID_TRAILING_SEND:    return c->commands_trailing_send ? 1.0 : 0.0;
        case WOID_TRAILING_SPACE:   return c->asr_trailing_space ? 1.0 : 0.0;
        case WOID_RESTORE_CLIP:     return c->asr_restore_clipboard ? 1.0 : 0.0;
        case WOID_MAX_RECORD: {
            int best = 0;
            for (int i = 0; i < 5; i++) if (abs(kMaxRecVals[i] - c->asr_max_duration_secs) < abs(kMaxRecVals[best] - c->asr_max_duration_secs)) best = i;
            return (double)best;
        }
        case WOID_DOUBLE_TAP:       return (double)c->double_tap_ms;
        case WOID_HIST_RAM: {
            int best = 0;
            for (int i = 0; i < 8; i++) if (abs(kRamVals[i] - c->history_ram_limit) < abs(kRamVals[best] - c->history_ram_limit)) best = i;
            return (double)best;
        }
        case WOID_HIST_DISK: {
            if (!c->history_disk_enabled || c->history_disk_limit <= 0) return 0.0;
            int best = 1;
            for (int i = 1; i < 8; i++) if (abs(kDiskVals[i] - c->history_disk_limit) < abs(kDiskVals[best] - c->history_disk_limit)) best = i;
            return (double)best;
        }
        case WOID_PRIV_INCOGNITO:   return c->privacy_incognito ? 1.0 : 0.0;
        case WOID_PRIV_AUTO_HUSH:   return c->privacy_auto_hush ? 1.0 : 0.0;
        case WOID_PRIV_VAULT_ENCRYPT: return c->vault_encrypt_default ? 1.0 : 0.0;
        case WOID_PRIV_IDLE_LOCK: {
            int best = 0;
            for (int i = 0; i < 5; i++) {
                if (abs(kIdleLockVals[i] - c->privacy_idle_lock_min) < abs(kIdleLockVals[best] - c->privacy_idle_lock_min)) best = i;
            }
            return (double)best;
        }
        case WOID_PRIV_QUIET_HOURS: return c->privacy_quiet_hours ? 1.0 : 0.0;
        case WOID_PRIV_VAULT_PRIV:
        case WOID_PRIV_VAULT_SHARED:
        case WOID_PRIV_VAULT_RECONCILE:
        case WOID_PRIV_AUDIT_VERIFY: return 0.0;
        case WOID_PROF_SELECT:
            return (s->spk_vault.count > 0u) ? (double)iclamp(s->prof_idx, 0, (int)s->spk_vault.count - 1) : 0.0;
        case WOID_PROF_RENAME:      return 0.0;
        case WOID_PROF_AGENT_PROMPT: return 0.0;
        case WOID_PROF_ENROLL:      return 0.0;
        case WOID_PROF_ROLE: {
            const RosieSpeakerProfile *pr = active_profile(s);
            return pr ? (double)role_to_choice_idx(pr->role) : 0.0;
        }
        case WOID_PROF_LANG: {
            const RosieSpeakerProfile *pr = active_profile(s);
            if (!pr || !pr->preferred_lang[0]) return 0.0;
            for (int i = 1; i < 11; i++) if (rosie_str_ieq(kProfLangCodes[i], pr->preferred_lang)) return (double)i;
            return 0.0;
        }
        case WOID_PROF_VOICE: {
            const RosieSpeakerProfile *pr = active_profile(s);
            if (!pr || !pr->tts_voice[0]) return 0.0;
            for (int i = 1; i < 6; i++) if (rosie_str_ieq(kProfVoiceCodes[i], pr->tts_voice)) return (double)i;
            return 0.0;
        }
        case WOID_PROF_REMOVE:      return 0.0;
        case WOID_SRV_ENABLED:      return c->server_enabled ? 1.0 : 0.0;
        case WOID_PAIR_HOST:        return (double)iclamp(s->pair_host_idx, 0, 5);
        case WOID_PAIR_REMOTE:      return (double)iclamp(s->pair_remote_idx, 0, 2);
        case WOID_PQ_PIN:           return (double)iclamp(s->pq_pin_idx, 0, 2);
        case WOID_BRIDGE_TOKEN:     return 0.0;
        case WOID_SRV_PORT:         return (double)(c->server_port > 0 ? c->server_port : 7878);
        case WOID_REM_CODEC:        return (double)c->remote_codec;
        case WOID_SRV_WAKE:         return c->server_allow_wake_from_idle ? 1.0 : 0.0;
        case WOID_SRV_GAME_PAUSE:   return c->server_pause_in_game_mode ? 1.0 : 0.0;
        case WOID_REM_FALLBACK:     return c->remote_auto_fallback ? 1.0 : 0.0;
        case WOID_IOT_MQTT_ON:      return s->iot_cfg.mqtt_enabled ? 1.0 : 0.0;
        case WOID_IOT_MQTT_HOST:    return (double)iclamp(s->iot_host_idx, 0, 1);
        case WOID_IOT_MQTT_PORT: {
            int p = s->iot_cfg.mqtt_port > 0 ? s->iot_cfg.mqtt_port : 1883;
            int best = 0;
            for (int i = 0; i < 4; i++) if (abs(kIotPortVals[i] - p) < abs(kIotPortVals[best] - p)) best = i;
            return (double)best;
        }
        case WOID_IOT_MQTT_PASS:    return (double)iclamp(s->iot_tok_idx, 0, 1);
        case WOID_IOT_HA_ON:        return s->iot_cfg.ha_enabled ? 1.0 : 0.0;
        case WOID_IOT_HA_URL:       return (double)iclamp(s->iot_host_idx, 0, 1);
        case WOID_IOT_HA_TOKEN:     return (double)iclamp(s->iot_tok_idx, 0, 1);
        case WOID_IOT_DISCOVER:     return 0.0;
        case WOID_IOT_DEVICES:
            return (s->iot_cfg.device_count > 0u) ? (double)iclamp(s->iot_dev_idx, 0, (int)s->iot_cfg.device_count - 1) : 0.0;
        case WOID_IOT_OPEN_CFG:     return 0.0;
        case WOID_MODEL_REGISTRY:   return 0.0;
    }
    return 0.0;
}

static void opt_format_value(const WinSettings *s, const WinSettingOpt *opt, char *buf, size_t cap) {
    if (opt->id == WOID_PRIV_VAULT_RECONCILE) {
        if (s->hub_status.db_ok) {
            snprintf(buf, cap, "v%u \xC2\xB7 %u files",
                     s->hub_status.db_schema_ver, s->hub_status.db_vault_files);
        } else {
            rosie_strlcpy(buf, "Sync", cap);
        }
        return;
    }
    if (opt->id == WOID_PRIV_AUDIT_VERIFY) {
        if (!s->hub_status.audit_present) rosie_strlcpy(buf, "Clean", cap);
        else if (s->hub_status.audit_ok)  snprintf(buf, cap, "OK (%zu)", s->hub_status.audit_entries);
        else                              snprintf(buf, cap, "Alert L%zu", s->hub_status.audit_bad_line);
        return;
    }
    if (opt->id == WOID_PROF_SELECT) {
        const RosieSpeakerProfile *pr = active_profile(s);
        if (!pr) rosie_strlcpy(buf, "0 profiles", cap);
        else     snprintf(buf, cap, "%.14s \xC2\xB7 %s", pr->name, kProfRoleLabels[role_to_choice_idx(pr->role)]);
        return;
    }
    if (opt->id == WOID_PQ_PIN) {
        bool has_pin = (s->cfg && s->cfg->server_pq_pin && s->cfg->server_pq_pin[0] != '\0');
        rosie_strlcpy(buf, has_pin ? "Custom" : "Auto", cap);
        return;
    }
    if (opt->id == WOID_BRIDGE_TOKEN) {
        rosie_strlcpy(buf, s->hub_status.bridge_token_present ? "Copy" : "Missing", cap);
        return;
    }
    if (opt->id == WOID_PROF_RENAME) {
        const RosieSpeakerProfile *pr = active_profile(s);
        rosie_strlcpy(buf, pr ? pr->name : "—", cap);
        return;
    }
    if (opt->id == WOID_PROF_AGENT_PROMPT) {
        const RosieSpeakerProfile *pr = active_profile(s);
        if (!pr || !pr->agent_prompt[0]) rosie_strlcpy(buf, "Default", cap);
        else snprintf(buf, cap, "%.18s...", pr->agent_prompt);
        return;
    }
    if (opt->id == WOID_IOT_MQTT_HOST) {
        rosie_strlcpy(buf, s->iot_cfg.mqtt_host[0] ? s->iot_cfg.mqtt_host : "Unset", cap);
        return;
    }
    if (opt->id == WOID_IOT_MQTT_PASS) {
        rosie_strlcpy(buf, s->iot_cfg.mqtt_pass[0] ? "Saved" : "Unset", cap);
        return;
    }
    if (opt->id == WOID_IOT_HA_URL) {
        rosie_strlcpy(buf, s->iot_cfg.ha_url[0] ? s->iot_cfg.ha_url : "Unset", cap);
        return;
    }
    if (opt->id == WOID_IOT_HA_TOKEN) {
        rosie_strlcpy(buf, s->iot_cfg.ha_token[0] ? "Saved" : "Unset", cap);
        return;
    }
    if (opt->id == WOID_IOT_DISCOVER) {
        rosie_strlcpy(buf, "Sync", cap);
        return;
    }
    if (opt->id == WOID_IOT_DEVICES) {
        if (s->iot_cfg.device_count == 0u) rosie_strlcpy(buf, "0 Devices", cap);
        else snprintf(buf, cap, "%zu %s", s->iot_cfg.device_count, s->iot_cfg.device_count == 1u ? "Device" : "Devices");
        return;
    }
    if (opt->kind == WOPT_ACTION) {
        switch (opt->id) {
            case WOID_PRIV_VAULT_PRIV:
            case WOID_PRIV_VAULT_SHARED:
            case WOID_IOT_OPEN_CFG:
            case WOID_MODEL_REGISTRY: rosie_strlcpy(buf, "Open", cap); break;
            case WOID_PROF_ENROLL:  rosie_strlcpy(buf, "5s Mic", cap); break;
            case WOID_PROF_REMOVE:  rosie_strlcpy(buf, s->prof_rm_armed ? "Confirm" : "Delete", cap); break;
            default:                rosie_strlcpy(buf, "Run", cap); break;
        }
        return;
    }

    double v = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_BOOL)   { snprintf(buf, cap, "%s", v > 0.5 ? "On" : "Off"); return; }
    if (opt->kind == WOPT_CHOICE) { opt_choice_label(s, opt->id, (int)lrint(v), buf, cap); return; }
    switch (opt->id) {
        case WOID_NOISE_GATE:
        case WOID_CEILING_DB:       snprintf(buf, cap, "%.0f dB", v); break;
        case WOID_MIC_GAIN:         snprintf(buf, cap, "%.1f\xC3\x97", v); break;
        case WOID_PREVIEW_INTERVAL:
        case WOID_DOUBLE_TAP:       snprintf(buf, cap, "%.0f ms", v); break;
        case WOID_GLOW_INTENSITY:   snprintf(buf, cap, "%.0f%%", v * 100.0); break;
        case WOID_EDGE_MARGIN:
        case WOID_SIDE_MARGIN:      snprintf(buf, cap, "%.0f px", v); break;
        case WOID_AUTO_HIDE:        snprintf(buf, cap, "%.1f s", v); break;
        case WOID_WAKE_THRESHOLD:   snprintf(buf, cap, "%.2f", v); break;
        case WOID_WAKE_COOLDOWN:
        case WOID_SILENCE_MS:
        case WOID_MAX_WAIT_MS:      snprintf(buf, cap, "%.1f s", v / 1000.0); break;
        case WOID_SRV_PORT:         snprintf(buf, cap, "%.0f", v); break;
        default:                    snprintf(buf, cap, "%.1f", v); break;
    }
}

static void  settings_reposition(WinSettings *s);
static void  settings_begin_close(WinSettings *s);
static char *win_read_clipboard_utf8(void);

/* ---------- Privacy-Hardened Clipboard, Validated ShellExecuteW & Tracked I/O Worker ---------- */

static void win_set_clip_dword_fmt(UINT fmt, DWORD val) {
    if (fmt == 0u) return;
    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!hm) return;
    DWORD *p = (DWORD *)GlobalLock(hm);
    if (!p) { GlobalFree(hm); return; }
    *p = val;
    GlobalUnlock(hm);
    if (SetClipboardData(fmt, hm) == NULL) GlobalFree(hm);
}

/* Copy sensitive secret (Bridge Token, PQ Pairing PIN, Pairing URI) with Windows 10/11 Clipboard
 * History, Cloud Sync, and Monitor Processing unconditionally disabled! */
static bool win_copy_secret_utf8(HWND owner, const char *utf8_text) {
    if (!utf8_text || !*utf8_text) return false;
    int need = MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, NULL, 0);
    if (need <= 1) return false;
    size_t bytes = (size_t)need * sizeof(wchar_t);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hmem) return false;
    wchar_t *dst = (wchar_t *)GlobalLock(hmem);
    if (!dst) { GlobalFree(hmem); return false; }
    MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, dst, need);
    GlobalUnlock(hmem);

    static UINT cf_can_hist  = 0u;
    static UINT cf_can_cloud = 0u;
    static UINT cf_excl_mon  = 0u;
    if (cf_can_hist == 0u) {
        cf_can_hist  = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
        cf_can_cloud = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
        cf_excl_mon  = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    }

    bool ok = false;
    for (int tries = 0; tries < 8; tries++) {
        HWND try_hwnd = (tries < 4) ? owner : NULL;
        if (OpenClipboard(try_hwnd)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, hmem) != NULL) {
                ok = true;
                win_set_clip_dword_fmt(cf_can_hist,  0u);
                win_set_clip_dword_fmt(cf_can_cloud, 0u);
                win_set_clip_dword_fmt(cf_excl_mon,  0u);
            }
            CloseClipboard();
            break;
        }
        Sleep(12);
    }
    if (!ok) {
        wchar_t *p = (wchar_t *)GlobalLock(hmem);
        if (p) { rosie_secure_zero(p, bytes); GlobalUnlock(hmem); }
        GlobalFree(hmem);
    }
    return ok;
}

static bool win_path_is_safe_local(const char *utf8_path) {
    if (!utf8_path || !*utf8_path) return false;
    if (!rosie_fs_is_abs(utf8_path)) return false;
    if (strstr(utf8_path, "://") || strstr(utf8_path, "..")) return false;
    if ((utf8_path[0] == '\\' && utf8_path[1] == '\\') ||
        (utf8_path[0] == '/'  && utf8_path[1] == '/')) return false;
    for (const unsigned char *q = (const unsigned char *)utf8_path; *q; q++) {
        if (*q < 0x20u) return false;
    }
    return true;
}

static bool win_open_local_file(const char *utf8_file) {
    if (!win_path_is_safe_local(utf8_file)) return false;
    int wl = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_file, -1, NULL, 0);
    if (wl <= 1) return false;
    wchar_t *wf = (wchar_t *)malloc((size_t)wl * sizeof(wchar_t));
    if (!wf) return false;
    bool ok = false;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, utf8_file, -1, wf, wl) > 0) {
        DWORD attrs = GetFileAttributesW(wf);
        if (attrs != INVALID_FILE_ATTRIBUTES &&
            (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0u &&
            (attrs & FILE_ATTRIBUTE_REPARSE_POINT) == 0u) {
            HINSTANCE hi = ShellExecuteW(NULL, L"open", wf, NULL, NULL, SW_SHOWNORMAL);
            ok = ((INT_PTR)hi > 32);
        }
    }
    free(wf);
    return ok;
}

static bool win_generate_pq_pin(char out[24]) {
    static const char kAlpha[] = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    uint8_t rnd[12];
    if (!rosie_csprng(rnd, sizeof(rnd))) return false;
    size_t pos = 0;
    for (size_t i = 0; i < 12; i++) {
        if (i == 4 || i == 8) out[pos++] = '-';
        out[pos++] = kAlpha[rnd[i] & 31u];
    }
    out[pos] = '\0';
    rosie_secure_zero(rnd, sizeof(rnd));
    return true;
}

static void win_io_sync_cfg_snap_locked(WinSettings *s) {
    if (!s || !s->cfg) return;
    s->io_priv_incognito     = s->cfg->privacy_incognito;
    s->io_priv_auto_hush     = s->cfg->privacy_auto_hush;
    s->io_priv_quiet_hours   = s->cfg->privacy_quiet_hours;
    s->io_vault_encrypt_default = s->cfg->vault_encrypt_default;
    s->io_priv_idle_lock_min = s->cfg->privacy_idle_lock_min;
    rosie_strlcpy(s->io_meeting_export_dir,
                  (s->cfg->meeting_export_dir && *s->cfg->meeting_export_dir) ? s->cfg->meeting_export_dir : "",
                  sizeof(s->io_meeting_export_dir));
}

static void win_io_post(WinSettings *s, uint32_t job_flags) {
    if (!s || s->closing || !s->io_event) return;
    rosie_mutex_lock(&s->probe_mu);
    win_io_sync_cfg_snap_locked(s);
    s->io_jobs |= job_flags;
    rosie_mutex_unlock(&s->probe_mu);
    SetEvent(s->io_event);
}

static void win_io_queue_save_vault(WinSettings *s) {
    if (!s || s->closing || !s->io_event) return;
    rosie_mutex_lock(&s->probe_mu);
    win_io_sync_cfg_snap_locked(s);
    rosie_spk_vault_copy(&s->io_vault_to_save, &s->spk_vault);
    s->io_jobs |= WIO_SAVE_VAULT;
    rosie_mutex_unlock(&s->probe_mu);
    SetEvent(s->io_event);
}

static void win_io_queue_save_iot(WinSettings *s) {
    if (!s || s->closing || !s->io_event) return;
    rosie_mutex_lock(&s->probe_mu);
    win_io_sync_cfg_snap_locked(s);
    rosie_iot_config_clear(&s->io_iot_to_save);
    s->io_iot_to_save = s->iot_cfg;
    s->io_jobs |= WIO_SAVE_IOT;
    rosie_mutex_unlock(&s->probe_mu);
    SetEvent(s->io_event);
}

/* Single tracked background I/O worker: executes ALL Hub status, audit verification, vault/profile
 * reads & saves, IoT config persistence, bridge token loading, and 5s voice enrollment off-UI-thread. */
static DWORD WINAPI win_io_worker(LPVOID arg) {
    WinSettings *s = (WinSettings *)arg;
    RosieHubStatus cached_st;
    rosie_hub_status_init(&cached_st);

    for (;;) {
        WaitForSingleObject(s->io_event, INFINITE);

        for (;;) {
            rosie_mutex_lock(&s->probe_mu);
            bool stop = s->io_stop;
            uint32_t jobs = s->io_jobs;
            s->io_jobs = 0u;

            RosieConfig snap_cfg;
            memset(&snap_cfg, 0, sizeof(snap_cfg));
            snap_cfg.privacy_incognito     = s->io_priv_incognito;
            snap_cfg.privacy_auto_hush     = s->io_priv_auto_hush;
            snap_cfg.privacy_quiet_hours   = s->io_priv_quiet_hours;
            snap_cfg.vault_encrypt_default = s->io_vault_encrypt_default;
            snap_cfg.privacy_idle_lock_min = s->io_priv_idle_lock_min;

            char meet_dir_cfg[512];
            rosie_strlcpy(meet_dir_cfg, s->io_meeting_export_dir, sizeof(meet_dir_cfg));

            RosieSpeakerVault vault_save;
            rosie_spk_vault_init(&vault_save);
            if (jobs & WIO_SAVE_VAULT) {
                rosie_spk_vault_copy(&vault_save, &s->io_vault_to_save);
            }

            RosieIotConfig iot_save;
            rosie_iot_config_init(&iot_save);
            if (jobs & WIO_SAVE_IOT) {
                iot_save = s->io_iot_to_save;
                rosie_iot_config_clear(&s->io_iot_to_save);
            }

            float *enroll_pcm = NULL;
            size_t enroll_n = 0u;
            char enroll_name[64] = "";
            if (jobs & WIO_ENROLL_PCM) {
                enroll_pcm = s->io_enroll_pcm;
                enroll_n   = s->io_enroll_n;
                rosie_strlcpy(enroll_name, s->io_enroll_name, sizeof(enroll_name));
                s->io_enroll_pcm = NULL;
                s->io_enroll_n   = 0u;
            }
            rosie_mutex_unlock(&s->probe_mu);

            if (stop) {
                rosie_spk_vault_clear(&vault_save);
                rosie_iot_config_clear(&iot_save);
                free(enroll_pcm);
                return 0;
            }
            if (jobs == 0u) break;

            bool need_status = (jobs & (WIO_REFRESH_ALL | WIO_REFRESH_STATUS)) != 0u;

            if (jobs & WIO_REFRESH_ALL) {
                char ip[64] = "127.0.0.1";
                rosie_net_local_ipv4(ip, sizeof(ip));
                rosie_mutex_lock(&s->probe_mu);
                rosie_strlcpy(s->io_local_ip_out, ip, sizeof(s->io_local_ip_out));
                s->io_local_ip_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);

                RosieSpeakerVault lv;
                rosie_spk_vault_init(&lv);
                char *spath = rosie_spk_vault_default_path();
                if (spath) {
                    (void)rosie_spk_vault_load(&lv, spath);
                    free(spath);
                }
                rosie_mutex_lock(&s->probe_mu);
                rosie_spk_vault_copy(&s->io_vault_out, &lv);
                s->io_vault_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                rosie_spk_vault_clear(&lv);

                RosieIotConfig lic;
                rosie_iot_config_init(&lic);
                (void)rosie_iot_config_load(NULL, &lic);
                rosie_mutex_lock(&s->probe_mu);
                rosie_iot_config_clear(&s->io_iot_out);
                s->io_iot_out = lic;
                s->io_iot_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                rosie_iot_config_clear(&lic);
            }

            if (jobs & WIO_SAVE_VAULT) {
                char *spath = rosie_spk_vault_default_path();
                if (spath) {
                    (void)rosie_spk_vault_save(&vault_save, spath);
                    free(spath);
                }
                need_status = true;
            }
            rosie_spk_vault_clear(&vault_save);

            if (jobs & WIO_SAVE_IOT) {
                (void)rosie_iot_config_save(NULL, &iot_save);
                need_status = true;
            }
            if (jobs & WIO_DISCOVER_IOT) {
                RosieIotConfig dcfg;
                rosie_iot_config_init(&dcfg);
                (void)rosie_iot_config_load(NULL, &dcfg);
                char msg[192] = "";
                int found = rosie_iot_discover_live(&dcfg, msg, sizeof(msg));
                if (found >= 0) {
                    (void)rosie_iot_config_save(NULL, &dcfg);
                    if (!msg[0]) snprintf(msg, sizeof(msg), "Synced %zu devices", dcfg.device_count);
                } else if (!msg[0]) {
                    rosie_strlcpy(msg, "No Smart Home broker/API reachable", sizeof(msg));
                }
                rosie_mutex_lock(&s->probe_mu);
                rosie_iot_config_clear(&s->io_iot_out);
                s->io_iot_out = dcfg;
                s->io_iot_dirty = true;
                rosie_strlcpy(s->io_toast_out, msg, sizeof(s->io_toast_out));
                s->io_toast_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                need_status = true;
            }
            rosie_iot_config_clear(&iot_save);

            if (jobs & WIO_ENROLL_PCM) {
                char msg[192] = "Voice enrollment failed — speak clearly into mic";
                if (enroll_pcm && enroll_n >= (size_t)(ROSIE_WIN_SAMPLE_RATE / 2)) {
                    RosieSpeakerVault ev;
                    rosie_spk_vault_init(&ev);
                    char *spath = rosie_spk_vault_default_path();
                    if (spath) (void)rosie_spk_vault_load(&ev, spath);

                    RosieSpeakerEncoder *enc = rosie_spk_encoder_new(NULL);
                    size_t added = rosie_spk_enroll_pcm(enc, &ev, enroll_name[0] ? enroll_name : "You",
                                                        enroll_pcm, enroll_n);
                    rosie_spk_encoder_free(enc);

                    if (added > 0u && spath && rosie_spk_vault_save(&ev, spath)) {
                        snprintf(msg, sizeof(msg), "Enrolled '%s' (%zu voiceprint%s)",
                                 enroll_name[0] ? enroll_name : "You",
                                 added, added == 1u ? "" : "s");
                        rosie_mutex_lock(&s->probe_mu);
                        rosie_spk_vault_copy(&s->io_vault_out, &ev);
                        s->io_vault_dirty = true;
                        rosie_mutex_unlock(&s->probe_mu);
                    } else if (added == 0u) {
                        rosie_strlcpy(msg, "Too quiet or short — try speaking for 5s", sizeof(msg));
                    }
                    free(spath);
                    rosie_spk_vault_clear(&ev);
                }
                free(enroll_pcm);
                rosie_mutex_lock(&s->probe_mu);
                rosie_strlcpy(s->io_toast_out, msg, sizeof(s->io_toast_out));
                s->io_toast_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                need_status = true;
            }

            if (jobs & WIO_RECONCILE_VAULT) {
                char *dd = rosie_user_data_dir();
                char *rdir = dd ? rosie_fs_join(dd, "rosie") : NULL;
                free(dd);
                RosieAuthzCtx az;
                const char *own = cached_st.owner_name[0] ? cached_st.owner_name : "You";
                rosie_authz_ctx_init(&az, own, ROSIE_ROLE_OWNER, rdir ? rdir : "");
                bool enc_def = s->cfg ? s->cfg->vault_encrypt_default : false;
                RosieVaultReconcileStats rs = {0};
                uint32_t jdone = 0u;
                bool ok = rdir && rosie_vault_sync_and_index(rosie_db_shared(), rdir,
                                                             enc_def, &az, &rs, &jdone);
                free(rdir);
                char msg[192];
                if (ok) {
                    snprintf(msg, sizeof(msg),
                             "Vault Synced  \xC2\xB7  %u adopted, %u updated, %u jobs indexed",
                             rs.adopted, rs.updated, jdone);
                } else {
                    rosie_strlcpy(msg, "Vault Sync Failed", sizeof(msg));
                }
                rosie_mutex_lock(&s->probe_mu);
                rosie_strlcpy(s->io_toast_out, msg, sizeof(s->io_toast_out));
                s->io_toast_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                need_status = true;
            }

            if (jobs & WIO_VERIFY_AUDIT) {
                rosie_hub_status_invalidate_cache(&cached_st);
                char *dd = rosie_user_data_dir();
                char *ap = dd ? rosie_fs_join3(dd, "rosie", "audit.jsonl") : NULL;
                free(dd);
                char msg[192];
                if (!ap || !rosie_fs_exists(ap)) {
                    rosie_strlcpy(msg, "Audit Log  \xC2\xB7  No entries recorded yet (clean)", sizeof(msg));
                } else {
                    size_t entries = 0u, bad_line = 0u;
                    bool ok = rosie_audit_verify_file(ap, &entries, &bad_line);
                    if (ok) {
                        snprintf(msg, sizeof(msg), "Audit OK  \xC2\xB7  %zu hash-chained %s verified",
                                 entries, entries == 1u ? "entry" : "entries");
                    } else {
                        snprintf(msg, sizeof(msg), "Audit Alert  \xC2\xB7  Chain mismatch at line %zu", bad_line);
                    }
                }
                free(ap);
                rosie_mutex_lock(&s->probe_mu);
                rosie_strlcpy(s->io_toast_out, msg, sizeof(s->io_toast_out));
                s->io_toast_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
                need_status = true;
            }

            if (jobs & WIO_COPY_BRIDGE_TOK) {
                char *tp = rosie_cu_bridge_default_token_path();
                size_t tlen = 0u;
                char *raw = (tp && rosie_fs_exists(tp)) ? rosie_fs_read_file(tp, &tlen) : NULL;
                free(tp);
                if (raw) {
                    char *trim = rosie_str_trim_inplace(raw);
                    if (trim && trim[0]) {
                        rosie_mutex_lock(&s->probe_mu);
                        rosie_secure_zero(s->pending_clip_secret, sizeof(s->pending_clip_secret));
                        rosie_strlcpy(s->pending_clip_secret, trim, sizeof(s->pending_clip_secret));
                        rosie_strlcpy(s->pending_clip_toast,
                                      "Bridge token copied (clipboard history excluded)",
                                      sizeof(s->pending_clip_toast));
                        s->pending_clip_ready = true;
                        rosie_mutex_unlock(&s->probe_mu);
                    } else {
                        rosie_mutex_lock(&s->probe_mu);
                        rosie_strlcpy(s->io_toast_out, "bridge.token is empty — enable Agent Bridge",
                                      sizeof(s->io_toast_out));
                        s->io_toast_dirty = true;
                        rosie_mutex_unlock(&s->probe_mu);
                    }
                    rosie_secure_zero(raw, tlen);
                    free(raw);
                } else {
                    rosie_mutex_lock(&s->probe_mu);
                    rosie_strlcpy(s->io_toast_out, "No bridge.token yet — enable Agent Bridge",
                                  sizeof(s->io_toast_out));
                    s->io_toast_dirty = true;
                    rosie_mutex_unlock(&s->probe_mu);
                }
            }

            if (jobs & (WIO_OPEN_VAULT_PRIV | WIO_OPEN_VAULT_SHARED | WIO_OPEN_MEETING_VAULT)) {
                char dir[512] = "";
                const char *lbl = "Vault";
                bool ok = false;
                if (jobs & WIO_OPEN_VAULT_PRIV) {
                    ok = rosie_hub_vault_dir(NULL, false, dir, sizeof(dir));
                    lbl = "Opened Private Vault";
                } else if (jobs & WIO_OPEN_VAULT_SHARED) {
                    ok = rosie_hub_vault_dir(NULL, true, dir, sizeof(dir));
                    lbl = "Opened Shared Vault";
                } else {
                    if (meet_dir_cfg[0]) {
                        rosie_strlcpy(dir, meet_dir_cfg, sizeof(dir));
                        ok = rosie_fs_mkdir_p(dir);
                    } else {
                        char *dd = rosie_user_data_dir();
                        char *md = dd ? rosie_fs_join3(dd, "rosie", "meetings") : NULL;
                        free(dd);
                        if (md) {
                            ok = rosie_fs_mkdir_p(md);
                            rosie_strlcpy(dir, md, sizeof(dir));
                            free(md);
                        }
                    }
                    lbl = "Opened Meeting Vault";
                }
                rosie_mutex_lock(&s->probe_mu);
                if (ok && dir[0]) {
                    rosie_strlcpy(s->pending_open_dir, dir, sizeof(s->pending_open_dir));
                    rosie_strlcpy(s->pending_open_dir_toast, lbl, sizeof(s->pending_open_dir_toast));
                    s->pending_open_dir_ready = true;
                } else {
                    rosie_strlcpy(s->io_toast_out, "Could not resolve vault folder", sizeof(s->io_toast_out));
                    s->io_toast_dirty = true;
                }
                rosie_mutex_unlock(&s->probe_mu);
            }

            if (jobs & WIO_OPEN_MODELS_CFG) {
                char *mp = rosie_model_registry_default_path();
                if (mp) {
                    if (!rosie_fs_exists(mp)) {
                        RosieModelRegistry defr;
                        rosie_model_registry_init(&defr);
                        rosie_model_registry_sync_from_config(&defr, &snap_cfg);
                        (void)rosie_model_registry_save(&defr, mp);
                    }
                    rosie_mutex_lock(&s->probe_mu);
                    rosie_strlcpy(s->pending_open_file, mp, sizeof(s->pending_open_file));
                    rosie_strlcpy(s->pending_open_file_toast, "Opened models.json", sizeof(s->pending_open_file_toast));
                    s->pending_open_file_ready = true;
                    rosie_mutex_unlock(&s->probe_mu);
                    free(mp);
                }
            }
            if (jobs & WIO_OPEN_IOT_CFG) {
                char *ip = rosie_iot_config_default_path();
                if (ip) {
                    if (!rosie_fs_exists(ip)) {
                        RosieIotConfig defc;
                        rosie_iot_config_init(&defc);
                        (void)rosie_iot_config_save(ip, &defc);
                        rosie_iot_config_clear(&defc);
                    }
                    rosie_mutex_lock(&s->probe_mu);
                    rosie_strlcpy(s->pending_open_file, ip, sizeof(s->pending_open_file));
                    rosie_strlcpy(s->pending_open_file_toast, "Opened iot.json", sizeof(s->pending_open_file_toast));
                    s->pending_open_file_ready = true;
                    rosie_mutex_unlock(&s->probe_mu);
                    free(ip);
                }
            }

            if (need_status) {
                rosie_hub_status_refresh(&cached_st, &snap_cfg, NULL, NULL);
                rosie_mutex_lock(&s->probe_mu);
                s->io_status_out   = cached_st;
                s->io_status_dirty = true;
                rosie_mutex_unlock(&s->probe_mu);
            }
        }
    }
}

static void win_start_enroll(WinSettings *s) {
    if (!s || s->closing || s->enroll_active) return;
    float *buf = (float *)calloc(SET_ENROLL_MAX_SAMPLES, sizeof(float));
    if (!buf) {
        win_set_toast(s, "Out of memory for voice enrollment");
        return;
    }
    s->editing = false;
    s->custom_studio = false;
    rosie_mutex_lock(&s->enroll_mu);
    free(s->enroll_pcm);
    s->enroll_pcm     = buf;
    s->enroll_len     = 0u;
    s->enroll_cap     = SET_ENROLL_MAX_SAMPLES;
    s->enroll_active  = true;
    s->enroll_start_t = s->anim_time;
    rosie_mutex_unlock(&s->enroll_mu);

    sync_mic_meter(s);
    if (!s->mic_stream) {
        rosie_mutex_lock(&s->enroll_mu);
        s->enroll_active = false;
        free(s->enroll_pcm);
        s->enroll_pcm = NULL;
        s->enroll_len = 0u;
        s->enroll_cap = 0u;
        rosie_mutex_unlock(&s->enroll_mu);
        win_set_toast(s, "Could not open microphone for enrollment");
        return;
    }
    win_set_toast(s, "Speak naturally for 5 seconds (Esc to cancel)");
}

static void win_finish_enroll(WinSettings *s, bool cancelled) {
    if (!s || !s->enroll_active) return;

    rosie_mutex_lock(&s->enroll_mu);
    s->enroll_active = false;
    float *pcm = s->enroll_pcm;
    size_t len = s->enroll_len;
    s->enroll_pcm = NULL;
    s->enroll_len = 0u;
    s->enroll_cap = 0u;
    rosie_mutex_unlock(&s->enroll_mu);

    sync_mic_meter(s);

    if (cancelled || !pcm || len < (size_t)(ROSIE_WIN_SAMPLE_RATE / 2)) {
        free(pcm);
        win_set_toast(s, cancelled ? "Voice enrollment cancelled" : "Recording too short — try again");
        return;
    }

    /* Enroll "You" if no owner exists yet, else pick the next unused "Guest N" slot. */
    char ename[64] = "You";
    bool has_owner = false;
    for (size_t i = 0u; i < s->spk_vault.count; i++) {
        if (s->spk_vault.items[i].role == ROSIE_ROLE_OWNER) { has_owner = true; break; }
    }
    if (has_owner) {
        for (int n = 1; n <= 64; n++) {
            snprintf(ename, sizeof(ename), "Guest %d", n);
            if (!rosie_spk_vault_find(&s->spk_vault, ename, NULL)) break;
        }
    }

    rosie_mutex_lock(&s->probe_mu);
    free(s->io_enroll_pcm);
    s->io_enroll_pcm = pcm;
    s->io_enroll_n   = len;
    rosie_strlcpy(s->io_enroll_name, ename, sizeof(s->io_enroll_name));
    win_io_sync_cfg_snap_locked(s);
    s->io_jobs |= WIO_ENROLL_PCM;
    rosie_mutex_unlock(&s->probe_mu);
    if (s->io_event) SetEvent(s->io_event);
    win_set_toast(s, "Computing voiceprint\xE2\x80\xA6");
}

static void win_enter_settings_scope(WinSettings *s, bool system_engine, int explicit_cat, bool keep_return_pillar) {
    if (!s) return;
    RosieHubPillar prev_pillar = s->hub_nav.selected_pillar;
    rosie_hub_nav_enter_settings_tab(&s->hub_nav, system_engine);
    if (keep_return_pillar) {
        s->hub_nav.selected_pillar = prev_pillar;
    }
    int target = explicit_cat;
    if (target < 0) {
        target = system_engine ? s->last_sys_cat : s->last_rosie_cat;
    }
    int s0 = scope_start(s), sc = scope_count(s);
    target = iclamp(target, s0, s0 + sc - 1);
    if (system_engine) s->last_sys_cat   = target;
    else               s->last_rosie_cat = target;

    s->cat_idx       = target;
    s->prev_cat_idx  = target;
    s->editing       = false;
    s->custom_studio = false;
    s->focus_rail    = false;
    s->prof_rm_armed = false;
    s->pill_kick.velocity += 95.0;
    rosie_spring_reset(&s->cat_lens, (double)(target - s0));
    rosie_spring_reset(&s->opt_spring, (double)s->opt_idx[target]);
    for (int i = 0; i < SET_CAT_COUNT; i++) {
        rosie_spring_reset(&s->cat_glow[i], (i == target) ? 1.0 : 0.0);
    }
    sync_mic_meter(s);
}

static void win_switch_hub_pillar(WinSettings *s, RosieHubPillar next_pillar, int dir) {
    if (!s) return;
    if (next_pillar == s->hub_nav.selected_pillar) return;
    s->hub_prev_pillar  = (int)s->hub_nav.selected_pillar;
    s->hub_prev_act_val = s->hub_act_spring.value;
    s->hub_swap_dir     = (dir >= 0) ? +1 : -1;
    rosie_hub_nav_select_pillar(&s->hub_nav, next_pillar);
    s->pill_kick.velocity += 105.0;
    rosie_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
    rosie_spring_reset(&s->hub_swap_spring, 0.0);
}

static void win_exec_pq_pin(WinSettings *s) {
    if (!s || !s->cfg) return;
    if (s->pq_pin_idx == 0) {
        if (s->cfg->server_pq_pin && s->cfg->server_pq_pin[0]) {
            if (win_copy_secret_utf8(s->hwnd, s->cfg->server_pq_pin)) {
                win_set_toast(s, "Post-Quantum Key copied (clipboard history excluded)");
            } else {
                win_set_toast(s, "Clipboard busy — try again");
            }
        } else {
            win_set_toast(s, "Auto PQ Key active — choose Rotate Key for a custom key");
        }
    } else if (s->pq_pin_idx == 1) {
        char pin[24] = "";
        if (win_generate_pq_pin(pin)) {
            if (s->config_path) rosie_config_save_server_pq_pin(s->config_path, pin);
            if (s->cfg->server_pq_pin) rosie_secure_zero(s->cfg->server_pq_pin, strlen(s->cfg->server_pq_pin));
            free(s->cfg->server_pq_pin);
            s->cfg->server_pq_pin = rosie_strdup(pin);
            bool copied = win_copy_secret_utf8(s->hwnd, pin);
            rosie_secure_zero(pin, sizeof(pin));
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
            win_set_toast(s, copied ? "Post-Quantum Key rotated & copied" : "Post-Quantum Key rotated");
        }
    } else {
        if (s->config_path) rosie_config_save_server_pq_pin(s->config_path, "");
        if (s->cfg->server_pq_pin) rosie_secure_zero(s->cfg->server_pq_pin, strlen(s->cfg->server_pq_pin));
        free(s->cfg->server_pq_pin);
        s->cfg->server_pq_pin = rosie_strdup("");
        if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        win_set_toast(s, "Post-Quantum Key reset to Auto (uses Secret Key)");
    }
}

static void win_exec_prof_remove(WinSettings *s) {
    if (!s) return;
    const RosieSpeakerProfile *pr = active_profile(s);
    if (!pr) {
        s->prof_rm_armed = false;
        win_set_toast(s, "No profile selected");
        return;
    }
    if (!s->prof_rm_armed) {
        s->prof_rm_armed = true;
        char msg[128];
        snprintf(msg, sizeof(msg), "Press again to remove %.40s", pr->name);
        win_set_toast(s, msg);
        return;
    }
    char pname[64];
    rosie_strlcpy(pname, pr->name, sizeof(pname));
    s->prof_rm_armed = false;
    if (rosie_spk_vault_delete(&s->spk_vault, pname)) {
        if (s->prof_idx >= (int)s->spk_vault.count && s->prof_idx > 0) s->prof_idx--;
        win_io_queue_save_vault(s);
        char msg[128];
        snprintf(msg, sizeof(msg), "Removed \xC2\xB7 %s", pname);
        win_set_toast(s, msg);
    }
}

static void win_exec_prof_agent_prompt(WinSettings *s) {
    if (!s) return;
    const RosieSpeakerProfile *pr = active_profile(s);
    if (!pr) {
        win_set_toast(s, "No profiles yet — enroll your voice first");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    const char *txt = clip ? rosie_str_trim_inplace(clip) : "";
    if (rosie_spk_vault_set_agent_prompt(&s->spk_vault, pr->name, txt ? txt : "")) {
        win_io_queue_save_vault(s);
        win_set_toast(s, (txt && *txt) ? "Saved profile agent instructions" : "Cleared profile agent instructions");
    }
    free(clip);
}

static void win_exec_prof_rename(WinSettings *s) {
    if (!s) return;
    const RosieSpeakerProfile *pr = active_profile(s);
    if (!pr) {
        win_set_toast(s, "No profiles yet — enroll your voice first");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    if (!clip) {
        win_set_toast(s, "Copy your desired name to clipboard, then press Rename");
        return;
    }
    char *trim = rosie_str_trim_inplace(clip);
    if (!trim || !*trim) {
        free(clip);
        win_set_toast(s, "Copy your desired name to clipboard, then press Rename");
        return;
    }
    char old_nm[64];
    rosie_strlcpy(old_nm, pr->name, sizeof(old_nm));
    if (rosie_spk_vault_rename(&s->spk_vault, old_nm, trim)) {
        win_io_queue_save_vault(s);
        char msg[128];
        snprintf(msg, sizeof(msg), "Renamed profile -> %.64s", trim);
        win_set_toast(s, msg);
    } else {
        win_set_toast(s, "Rename failed (duplicate or reserved name)");
    }
    free(clip);
}

static void win_exec_iot_mqtt_host(WinSettings *s) {
    if (!s) return;
    if (s->iot_host_idx == 1) {
        s->iot_cfg.mqtt_host[0] = '\0';
        win_io_queue_save_iot(s);
        win_set_toast(s, "Cleared MQTT Host");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    if (!clip) { win_set_toast(s, "Clipboard empty — copy MQTT broker IP/host first"); return; }
    char *trim = rosie_str_trim_inplace(clip);
    if (!trim || !*trim) { free(clip); win_set_toast(s, "Clipboard empty"); return; }
    rosie_strlcpy(s->iot_cfg.mqtt_host, trim, sizeof(s->iot_cfg.mqtt_host));
    s->iot_cfg.mqtt_enabled = true;
    rosie_iot_config_sync_flags(&s->iot_cfg);
    free(clip);
    win_io_queue_save_iot(s);
    win_set_toast(s, "Saved MQTT Host (0600)");
}

static void win_exec_iot_mqtt_pass(WinSettings *s) {
    if (!s) return;
    if (s->iot_tok_idx == 1) {
        rosie_secure_zero(s->iot_cfg.mqtt_pass, sizeof(s->iot_cfg.mqtt_pass));
        win_io_queue_save_iot(s);
        win_set_toast(s, "Cleared MQTT Password");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    if (!clip) { win_set_toast(s, "Clipboard empty — copy MQTT password first"); return; }
    size_t clen = strlen(clip);
    char *trim = rosie_str_trim_inplace(clip);
    if (trim && *trim) {
        rosie_secure_zero(s->iot_cfg.mqtt_pass, sizeof(s->iot_cfg.mqtt_pass));
        rosie_strlcpy(s->iot_cfg.mqtt_pass, trim, sizeof(s->iot_cfg.mqtt_pass));
        win_io_queue_save_iot(s);
        win_set_toast(s, "Saved MQTT Password (0600)");
    }
    rosie_secure_zero(clip, clen);
    free(clip);
}

static void win_exec_iot_ha_url(WinSettings *s) {
    if (!s) return;
    if (s->iot_host_idx == 1) {
        s->iot_cfg.ha_url[0] = '\0';
        win_io_queue_save_iot(s);
        win_set_toast(s, "Cleared Home Assistant URL");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    if (!clip) { win_set_toast(s, "Clipboard empty — copy Home Assistant URL first"); return; }
    char *trim = rosie_str_trim_inplace(clip);
    if (!trim || !*trim) { free(clip); win_set_toast(s, "Clipboard empty"); return; }
    if (!rosie_str_starts_with_ci(trim, "http://") && !rosie_str_starts_with_ci(trim, "https://")) {
        snprintf(s->iot_cfg.ha_url, sizeof(s->iot_cfg.ha_url), "http://%s", trim);
    } else {
        rosie_strlcpy(s->iot_cfg.ha_url, trim, sizeof(s->iot_cfg.ha_url));
    }
    s->iot_cfg.ha_enabled = true;
    rosie_iot_config_sync_flags(&s->iot_cfg);
    free(clip);
    win_io_queue_save_iot(s);
    win_set_toast(s, "Saved Home Assistant URL (0600)");
}

static void win_exec_iot_ha_token(WinSettings *s) {
    if (!s) return;
    if (s->iot_tok_idx == 1) {
        rosie_secure_zero(s->iot_cfg.ha_token, sizeof(s->iot_cfg.ha_token));
        win_io_queue_save_iot(s);
        win_set_toast(s, "Cleared Home Assistant Token");
        return;
    }
    char *clip = win_read_clipboard_utf8();
    if (!clip) { win_set_toast(s, "Clipboard empty — copy Home Assistant token first"); return; }
    size_t clen = strlen(clip);
    char *trim = rosie_str_trim_inplace(clip);
    if (trim && *trim) {
        rosie_secure_zero(s->iot_cfg.ha_token, sizeof(s->iot_cfg.ha_token));
        rosie_strlcpy(s->iot_cfg.ha_token, trim, sizeof(s->iot_cfg.ha_token));
        win_io_queue_save_iot(s);
        win_set_toast(s, "Saved Home Assistant Token (0600)");
    }
    rosie_secure_zero(clip, clen);
    free(clip);
}

static bool win_exec_single_action_opt(WinSettings *s, WinOptId id) {
    switch (id) {
        case WOID_PRIV_VAULT_PRIV:      win_io_post(s, WIO_OPEN_VAULT_PRIV);   return true;
        case WOID_PRIV_VAULT_SHARED:    win_io_post(s, WIO_OPEN_VAULT_SHARED); return true;
        case WOID_PRIV_VAULT_RECONCILE: win_io_post(s, WIO_RECONCILE_VAULT);   return true;
        case WOID_PRIV_AUDIT_VERIFY:    win_io_post(s, WIO_VERIFY_AUDIT);      return true;
        case WOID_PROF_RENAME:       win_exec_prof_rename(s);               return true;
        case WOID_PROF_AGENT_PROMPT: win_exec_prof_agent_prompt(s);         return true;
        case WOID_PROF_ENROLL:       win_start_enroll(s);                   return true;
        case WOID_PROF_REMOVE:       win_exec_prof_remove(s);               return true;
        case WOID_BRIDGE_TOKEN:      win_io_post(s, WIO_COPY_BRIDGE_TOK);   return true;
        case WOID_IOT_DISCOVER:
            win_set_toast(s, "Discovering Smart Home devices\xE2\x80\xA6");
            win_io_post(s, WIO_DISCOVER_IOT);
            return true;
        case WOID_IOT_OPEN_CFG:      win_io_post(s, WIO_OPEN_IOT_CFG);      return true;
        case WOID_MODEL_REGISTRY:    win_io_post(s, WIO_OPEN_MODELS_CFG);   return true;
        default:                     return false;
    }
}

static void win_exec_hub_action(WinSettings *s, RosieHubActionId act) {
    if (!s) return;
    s->pill_kick.velocity += 70.0;
    switch (act) {
        case ROSIE_HUB_ACT_CHAT_START:
        case ROSIE_HUB_ACT_CHAT_SCREEN:
            if (s->on_hub_action) s->on_hub_action(act, s->on_changed_ud);
            settings_begin_close(s);
            break;
        case ROSIE_HUB_ACT_CHAT_INCOGNITO:
            if (s->cfg) {
                s->cfg->privacy_incognito = !s->cfg->privacy_incognito;
                if (s->config_path) rosie_config_save_privacy(s->config_path, s->cfg);
                if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
                win_io_post(s, WIO_REFRESH_STATUS);
                win_set_toast(s, s->cfg->privacy_incognito ? "Incognito \xC2\xB7 On" : "Incognito \xC2\xB7 Off");
            }
            break;
        case ROSIE_HUB_ACT_MEETING_LIVE:
            if (s->on_hub_action) s->on_hub_action(act, s->on_changed_ud);
            settings_begin_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_START:
        case ROSIE_HUB_ACT_MEETING_SYSTEM:
            if (s->cfg) {
                s->cfg->meeting_capture_mode = (act == ROSIE_HUB_ACT_MEETING_SYSTEM)
                    ? ROSIE_MEETING_SYSTEM : ROSIE_MEETING_DUAL;
                if (s->config_path) {
                    rosie_config_write_string(s->config_path, "meeting", "capture_mode",
                                              rosie_meeting_capture_name(s->cfg->meeting_capture_mode));
                }
                if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
            }
            if (s->on_hub_action) s->on_hub_action(act, s->on_changed_ud);
            settings_begin_close(s);
            break;
        case ROSIE_HUB_ACT_MEETING_SUBTITLES:
            if (s->cfg) {
                s->cfg->meeting_subtitles = (RosieSubtitleMode)(((int)s->cfg->meeting_subtitles + 1) % 3);
                const char *mname = rosie_subtitle_mode_name(s->cfg->meeting_subtitles);
                if (s->config_path) rosie_config_write_string(s->config_path, "meeting", "subtitles", mname);
                if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
                char msg[96];
                snprintf(msg, sizeof(msg), "Subtitles \xC2\xB7 %s", mname);
                win_set_toast(s, msg);
            }
            break;
        case ROSIE_HUB_ACT_MEETING_VAULT:
            win_io_post(s, WIO_OPEN_MEETING_VAULT);
            break;
        case ROSIE_HUB_ACT_VAULT_PRIVATE:
            win_io_post(s, WIO_OPEN_VAULT_PRIV);
            break;
        case ROSIE_HUB_ACT_VAULT_SHARED:
            win_io_post(s, WIO_OPEN_VAULT_SHARED);
            break;
        case ROSIE_HUB_ACT_VAULT_RECONCILE:
            win_io_post(s, WIO_RECONCILE_VAULT);
            break;
        case ROSIE_HUB_ACT_VAULT_VERIFY_AUDIT:
            win_io_post(s, WIO_VERIFY_AUDIT);
            break;
        case ROSIE_HUB_ACT_PROFILE_MANAGE:
            s->opt_idx[SET_CAT_PROFILES] = 0;
            win_enter_settings_scope(s, false, SET_CAT_PROFILES, true);
            break;
        case ROSIE_HUB_ACT_PROFILE_ENROLL:
            win_start_enroll(s);
            break;
        case ROSIE_HUB_ACT_SETTINGS_ROSIE:
            win_enter_settings_scope(s, false, -1, false);
            break;
        default:
            break;
    }
}

/* ---------- Windows Interactive QR & Paste-to-Pair Studio Helpers ---------- */

static void win_settings_refresh_pair_qr(WinSettings *s) {
    if (!s || !s->cfg) return;
    char *cert_dir = rosie_tls_default_cert_dir();
    char cp[512] = "", kp[512] = "";
    bool cert_ok = cert_dir && rosie_tls_ensure_server_cert(cert_dir, cp, sizeof(cp), kp, sizeof(kp), s->pair_fp);
    free(cert_dir);
    if (!cert_ok) { s->pair_qr_valid = false; return; }

    if (!s->cfg->server_token || !*s->cfg->server_token) {
        char gen[65] = "";
        if (rosie_tls_generate_token(gen)) {
            char qbuf[80];
            snprintf(qbuf, sizeof(qbuf), "\"%s\"", gen);
            if (s->config_path) rosie_config_write_key(s->config_path, "server", "token", qbuf);
            free(s->cfg->server_token);
            s->cfg->server_token = rosie_strdup(gen);
            /* Immediately push freshly generated token into the live TLS server so QR / Secret Key
             * can NEVER drift out of sync with the running server's auth_token! */
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        }
    }

    rosie_net_best_pair_host(s->cfg->server_public_host, !s->pair_use_lan, s->pair_ip, sizeof(s->pair_ip));
    int port = s->cfg->server_port > 0 ? s->cfg->server_port : 7878;
    if (rosie_remote_build_pair_uri(s->pair_ip, port,
                                    s->cfg->server_token ? s->cfg->server_token : "",
                                    s->pair_fp, s->pair_uri, sizeof(s->pair_uri))) {
        s->pair_qr_valid = rosie_qr_encode_str(s->pair_uri, &s->pair_qr);
    } else {
        s->pair_qr_valid = false;
    }
}

static char *win_read_clipboard_utf8(void) {
    if (!OpenClipboard(NULL)) return NULL;
    char *res = NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        const wchar_t *ws = (const wchar_t *)GlobalLock(h);
        if (ws) {
            int need = WideCharToMultiByte(CP_UTF8, 0, ws, -1, NULL, 0, NULL, NULL);
            if (need > 1) {
                res = (char *)malloc((size_t)need);
                if (res) WideCharToMultiByte(CP_UTF8, 0, ws, -1, res, need, NULL, NULL);
            }
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return res;
}

typedef struct {
    WinSettings      *s;
    RosieRemoteParams params;
} WinProbeJob;

static DWORD WINAPI win_probe_thread(LPVOID arg) {
    WinProbeJob *pj = (WinProbeJob *)arg;
    RosieRemoteProbeResult res;
    rosie_remote_probe(&pj->params, 2500, &res);

    /* `pj->s` stays alive until settings_finish_destroy() joins this thread. */
    rosie_mutex_lock(&pj->s->probe_mu);
    if (res.ok) {
        snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                 "Connected  \xC2\xB7  %s  \xC2\xB7  %.1f ms  \xC2\xB7  %s",
                 res.tls_version[0] ? res.tls_version : "TLSv1.3",
                 res.rtt_ms,
                 res.server_model[0] ? res.server_model : "Rosie");
    } else {
        snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                 "Offline  \xC2\xB7  %s", res.error[0] ? res.error : "Cannot reach server");
    }
    pj->s->probe_inflight = false;
    rosie_mutex_unlock(&pj->s->probe_mu);
    free(pj);
    return 0;
}

/* Close a finished worker handle (non-blocking). Returns true if the slot is free. */
static bool reap_finished_thread(HANDLE *th) {
    if (!th || !*th) return true;
    if (WaitForSingleObject(*th, 0) == WAIT_OBJECT_0) {
        CloseHandle(*th);
        *th = NULL;
        return true;
    }
    return false;
}

static void join_thread(HANDLE *th) {
    if (!th || !*th) return;
    WaitForSingleObject(*th, INFINITE);
    CloseHandle(*th);
    *th = NULL;
}

typedef struct {
    WinSettings *s;
    bool         remove;
} WinModelsJob;

static DWORD WINAPI win_models_thread(LPVOID arg) {
    WinModelsJob *mj = (WinModelsJob *)arg;
    WinSettings *s = mj->s;
    char msg[128] = "";
    if (mj->remove) {
        uint64_t freed = 0;
        int n = rosie_hw_models_remove_local(&freed);
        snprintf(msg, sizeof(msg),
                 n > 0 ? "Removed %d file(s)  \xC2\xB7  Freed %.2f GB" : "No local cached GGUFs found",
                 n, (double)freed / (1024.0 * 1024.0 * 1024.0));
    }
    int cnt = 0;
    uint64_t bytes = rosie_hw_models_disk_bytes(&cnt);

    rosie_mutex_lock(&s->probe_mu);
    s->models_cnt     = cnt;
    s->models_bytes   = bytes;
    s->models_valid   = true;
    s->models_scan_us = rosie_time_monotonic_us();
    if (mj->remove) rosie_strlcpy(s->models_msg, msg, sizeof(s->models_msg));
    s->models_busy    = false;
    rosie_mutex_unlock(&s->probe_mu);
    free(mj);
    return 0;
}

/* Launch blocking filesystem scan / VRAM-model removal OFF the Win32 UI thread. */
static void win_start_models_job(WinSettings *s, bool remove) {
    if (!s || s->closing) return;
    rosie_mutex_lock(&s->probe_mu);
    bool busy = s->models_busy;
    rosie_mutex_unlock(&s->probe_mu);
    if (busy || !reap_finished_thread(&s->models_thread)) return;

    WinModelsJob *mj = (WinModelsJob *)calloc(1, sizeof(*mj));
    if (!mj) return;
    mj->s = s;
    mj->remove = remove;
    rosie_mutex_lock(&s->probe_mu);
    s->models_busy = true;
    if (remove) rosie_strlcpy(s->models_msg, "Removing cached GGUFs\xE2\x80\xA6", sizeof(s->models_msg));
    rosie_mutex_unlock(&s->probe_mu);

    s->models_thread = CreateThread(NULL, 0, win_models_thread, mj, 0, NULL);
    if (!s->models_thread) {
        free(mj);
        rosie_mutex_lock(&s->probe_mu);
        s->models_busy = false;
        rosie_mutex_unlock(&s->probe_mu);
    }
}

static void win_start_remote_probe(WinSettings *s) {
    if (!s || !s->cfg || !s->cfg->remote_host || !*s->cfg->remote_host) {
        if (s) {
            rosie_mutex_lock(&s->probe_mu);
            snprintf(s->probe_status, sizeof(s->probe_status), "Not paired yet  \xC2\xB7  Select Paste & Pair (or Ctrl+V)");
            rosie_mutex_unlock(&s->probe_mu);
        }
        return;
    }
    rosie_mutex_lock(&s->probe_mu);
    if (s->probe_inflight || s->closing) { rosie_mutex_unlock(&s->probe_mu); return; }
    s->probe_inflight = true;
    snprintf(s->probe_status, sizeof(s->probe_status), "Testing TLS 1.3 -> %s:%d ...",
             s->cfg->remote_host, s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878);
    rosie_mutex_unlock(&s->probe_mu);
    /* Previous probe finished (probe_inflight == false) -> its handle is safe to close. */
    join_thread(&s->probe_thread);

    WinProbeJob *pj = (WinProbeJob *)calloc(1, sizeof(*pj));
    if (!pj) {
        rosie_mutex_lock(&s->probe_mu);
        s->probe_inflight = false;
        rosie_mutex_unlock(&s->probe_mu);
        return;
    }
    pj->s = s;
    rosie_strlcpy(pj->params.host, s->cfg->remote_host, sizeof(pj->params.host));
    pj->params.port = s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878;
    rosie_strlcpy(pj->params.token, s->cfg->remote_token ? s->cfg->remote_token : "", sizeof(pj->params.token));
    rosie_strlcpy(pj->params.cert_pin, s->cfg->remote_cert_pin ? s->cfg->remote_cert_pin : "", sizeof(pj->params.cert_pin));
    rosie_strlcpy(pj->params.device_name, "rosie-win-settings", sizeof(pj->params.device_name));
    pj->params.codec_pref = s->cfg->remote_codec;

    HANDLE th = CreateThread(NULL, 0, win_probe_thread, pj, 0, NULL);
    if (th) {
        s->probe_thread = th;
    } else {
        free(pj);
        rosie_mutex_lock(&s->probe_mu);
        s->probe_inflight = false;
        rosie_mutex_unlock(&s->probe_mu);
    }
}

static void win_paste_and_pair(WinSettings *s) {
    if (!s || !s->cfg) return;
    char *clip = win_read_clipboard_utf8();
    if (!clip || !*clip) {
        free(clip);
        rosie_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard is empty — copy pairing link on host first");
        rosie_mutex_unlock(&s->probe_mu);
        return;
    }
    char host[128] = "", tok[128] = "", pin[65] = "";
    int port = 7878;
    bool ok = rosie_remote_parse_pair_uri(clip, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin));
    free(clip);
    if (!ok) {
        rosie_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard has no valid rosie:// pairing link");
        rosie_mutex_unlock(&s->probe_mu);
        return;
    }

    char qbuf[256];
    s->cfg->remote_enabled = true;
    free(s->cfg->remote_host);     s->cfg->remote_host     = rosie_strdup(host);
    s->cfg->remote_port = port;
    free(s->cfg->remote_token);    s->cfg->remote_token    = rosie_strdup(tok);
    free(s->cfg->remote_cert_pin); s->cfg->remote_cert_pin = rosie_strdup(pin);

    if (s->config_path) {
        rosie_config_write_key(s->config_path, "remote", "enabled", "true");
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", host);
        rosie_config_write_key(s->config_path, "remote", "host", qbuf);
        snprintf(qbuf, sizeof(qbuf), "%d", port);
        rosie_config_write_key(s->config_path, "remote", "port", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", tok);
        rosie_config_write_key(s->config_path, "remote", "token", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", pin);
        rosie_config_write_key(s->config_path, "remote", "cert_pin", qbuf);
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
    win_start_remote_probe(s);
}

static void win_exec_pair_host(WinSettings *s) {
    if (!s || !s->cfg) return;
    if (!s->pair_qr_valid) win_settings_refresh_pair_qr(s);
    if (s->pair_host_idx == 0 || s->pair_host_idx == 1 || s->pair_host_idx == 2) {
        if (!s->cfg->server_enabled) {
            s->cfg->server_enabled = true;
            if (s->config_path) rosie_config_write_key(s->config_path, "server", "enabled", "true");
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        }
    }
    if (s->pair_host_idx == 0) {
        if (!s->pair_uri[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg),
                     "TLS cert unavailable (build with win32-release)");
        } else if (win_copy_secret_utf8(s->hwnd, s->pair_uri)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied pairing link!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard busy — try again");
        }
    } else if (s->pair_host_idx == 1) {
        const char *sec = (s->cfg->server_token && s->cfg->server_token[0]) ? s->cfg->server_token : "";
        if (!sec[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Secret Key not generated yet");
        } else if (win_copy_secret_utf8(s->hwnd, sec)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied Secret Key!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard busy — try again");
        }
    } else if (s->pair_host_idx == 2) {
        if (!s->pair_fp[0]) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Host Key unavailable (TLS cert missing)");
        } else if (win_copy_secret_utf8(s->hwnd, s->pair_fp)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied Host Key!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Clipboard busy — try again");
        }
    } else if (s->pair_host_idx == 3) {
        s->pair_use_lan = !s->pair_use_lan;
        win_settings_refresh_pair_qr(s);
        snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Host IP: %s", s->pair_ip);
    } else if (s->pair_host_idx == 4) {
        char new_tok[65] = "";
        if (rosie_tls_generate_token(new_tok)) {
            char qtok[80];
            snprintf(qtok, sizeof(qtok), "\"%s\"", new_tok);
            if (s->config_path) rosie_config_write_key(s->config_path, "server", "token", qtok);
            free(s->cfg->server_token);
            s->cfg->server_token = rosie_strdup(new_tok);
            win_settings_refresh_pair_qr(s);
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Secret Key rotated");
        }
    } else {
        s->cfg->server_enabled = !s->cfg->server_enabled;
        if (s->config_path) rosie_config_write_key(s->config_path, "server", "enabled",
                                                   s->cfg->server_enabled ? "true" : "false");
        if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        snprintf(s->net_action_msg, sizeof(s->net_action_msg),
                 s->cfg->server_enabled ? "Host enabled" : "Host paused");
    }
}

static void win_exec_pair_remote(WinSettings *s) {
    if (!s || !s->cfg) return;
    if (s->pair_remote_idx == 0) {
        win_paste_and_pair(s);
    } else if (s->pair_remote_idx == 1) {
        win_start_remote_probe(s);
    } else {
        s->cfg->remote_enabled = false;
        if (s->config_path) rosie_config_write_key(s->config_path, "remote", "enabled", "false");
        if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        rosie_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Disconnected  \xC2\xB7  Switched back to local model");
        rosie_mutex_unlock(&s->probe_mu);
    }
}

static void settings_save_and_apply(WinSettings *s, const WinSettingOpt *opt, double raw_val) {
    if (!s->cfg) return;
    char tval[64];
    const char *p = s->config_path;

    switch (opt->id) {
        case WOID_NOISE_GATE:
            s->cfg->audio_noise_gate_db = dclamp(raw_val, -60.0, -10.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg->audio_noise_gate_db);
            if (p) rosie_config_write_key(p, "audio", "noise_gate_db", tval);
            break;
        case WOID_PAUSE_MEDIA:
            s->cfg->audio_auto_pause_media = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "audio", "auto_pause_media", s->cfg->audio_auto_pause_media ? "true" : "false");
            break;
        case WOID_MIC_GAIN:
            s->cfg->audio_gain = dclamp(raw_val, 0.5, 3.0);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->audio_gain);
            if (p) rosie_config_write_key(p, "audio", "gain", tval);
            break;
        case WOID_CEILING_DB:
            s->cfg->audio_ceiling_db = dclamp(raw_val, -18.0, -1.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg->audio_ceiling_db);
            if (p) rosie_config_write_key(p, "audio", "ceiling_db", tval);
            break;
        case WOID_PREVIEW_ENABLED:
            s->cfg->preview_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "preview", "enabled", s->cfg->preview_enabled ? "true" : "false");
            break;
        case WOID_PREVIEW_INTERVAL:
            s->cfg->preview_interval_ms = iclamp((int)lrint(raw_val), 250, 1000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->preview_interval_ms);
            if (p) rosie_config_write_key(p, "preview", "interval_ms", tval);
            break;
        case WOID_POSITION: {
            if (s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS || s->enroll_active) return;
            int idx = iclamp((int)lrint(raw_val), 0, 6);
            s->cfg->position = (RosiePosition)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kPosNames[idx]);
            if (p) rosie_config_write_key(p, "hud", "position", tval);
            settings_reposition(s);
            break;
        }
        case WOID_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 6);
            const char *tname = kThemeNames[idx];
            const char *lang  = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
            if (rosie_str_ieq(tname, "crimson")) {
                if (!rosie_map_get(&s->cfg->named_themes, "crimson")) {
                    RosieNamedTheme *nt = (RosieNamedTheme *)calloc(1, sizeof(RosieNamedTheme));
                    if (nt) {
                        nt->count = 3;
                        nt->colors[0] = rosie_strdup("#e81e34");
                        nt->colors[1] = rosie_strdup("#ff4d5a");
                        nt->colors[2] = rosie_strdup("#ff8590");
                        rosie_map_set(&s->cfg->named_themes, "crimson", nt);
                    }
                    if (p) rosie_config_write_key(p, "themes", "crimson", "[\"#e81e34\", \"#ff4d5a\", \"#ff8590\"]");
                }
                if (lang && *lang) {
                    char *lk = rosie_utf8_tolower(lang);
                    if (p) rosie_config_write_key(p, "language.themes", lk, "\"crimson\"");
                    rosie_map_set(&s->cfg->lang_themes, lk, rosie_strdup("crimson"));
                    free(lk);
                }
            } else {
                if (rosie_str_ieq(tname, "custom") && s->cfg->custom_color_count < 3) {
                    custom_theme_seed_from_active(s);
                    custom_theme_sync_cfg(s);
                    char arr[96];
                    snprintf(arr, sizeof(arr), "[\"%s\", \"%s\", \"%s\"]",
                             s->cfg->custom_colors[0], s->cfg->custom_colors[1], s->cfg->custom_colors[2]);
                    if (p) rosie_config_write_key(p, "hud", "custom_colors", arr);
                }
                rosie_palette_parse(tname, &s->cfg->palette);
                snprintf(tval, sizeof(tval), "\"%s\"", tname);
                if (p) rosie_config_write_key(p, "hud", "palette", tval);
                if (lang && *lang) {
                    char *lk = rosie_utf8_tolower(lang);
                    if (p) rosie_config_write_key(p, "language.themes", lk, tval);
                    rosie_map_set(&s->cfg->lang_themes, lk, rosie_strdup(tname));
                    free(lk);
                }
            }
            break;
        }
        case WOID_GLOW_INTENSITY:
            s->cfg->glow_intensity = dclamp(raw_val, 0.0, 1.8);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->glow_intensity);
            if (p) rosie_config_write_key(p, "hud", "glow_intensity", tval);
            break;
        case WOID_CAPTIONS: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            s->cfg->preview_expressive = (RosieExpressiveMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCapNames[idx]);
            if (p) rosie_config_write_key(p, "preview", "expressive_text", tval);
            break;
        }
        case WOID_EDGE_MARGIN:
            s->cfg->edge_margin_px = iclamp((int)lrint(raw_val), 8, 64);
            snprintf(tval, sizeof(tval), "%d", s->cfg->edge_margin_px);
            if (p) rosie_config_write_key(p, "hud", "edge_margin_px", tval);
            break;
        case WOID_SIDE_MARGIN:
            s->cfg->side_margin_px = iclamp((int)lrint(raw_val), 8, 96);
            snprintf(tval, sizeof(tval), "%d", s->cfg->side_margin_px);
            if (p) rosie_config_write_key(p, "hud", "side_margin_px", tval);
            break;
        case WOID_AUTO_HIDE:
            s->cfg->auto_hide_secs = dclamp(raw_val, 1.5, 10.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg->auto_hide_secs);
            if (p) rosie_config_write_key(p, "hud", "auto_hide_secs", tval);
            break;
        case WOID_HW_TIER: {
            int idx = iclamp((int)lrint(raw_val), 0, 3);
            if (idx == 3) {
                s->cfg->remote_enabled = true;
                if (p) rosie_config_write_key(p, "remote", "enabled", "true");
            } else {
                s->cfg->remote_enabled = false;
                if (p) rosie_config_write_key(p, "remote", "enabled", "false");
                RosieTierSpec sp = rosie_hw_tier_spec((RosieHwTier)idx);
                free(s->cfg->llm_model);
                s->cfg->llm_model      = rosie_strdup(sp.model_tag);
                s->cfg->llm_use_gpu    = sp.use_gpu;
                s->cfg->llm_gpu_layers = sp.gpu_layers;
                s->cfg->llm_n_ctx      = sp.n_ctx;
                if (p) {
                    snprintf(tval, sizeof(tval), "\"%s\"", sp.model_tag);
                    rosie_config_write_key(p, "llm", "model", tval);
                    rosie_config_write_key(p, "llm", "use_gpu", sp.use_gpu ? "true" : "false");
                    snprintf(tval, sizeof(tval), "%d", sp.gpu_layers);
                    rosie_config_write_key(p, "llm", "gpu_layers", tval);
                    snprintf(tval, sizeof(tval), "%d", sp.n_ctx);
                    rosie_config_write_key(p, "llm", "n_ctx", tval);
                }
            }
            break;
        }
        case WOID_REMOVE_MODELS: {
            int idx = iclamp((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                /* Blocking multi-GB unlink walk runs on a joined worker, never the UI thread. */
                win_start_models_job(s, true);
            }
            break;
        }
        case WOID_CLEANUP_MODE: {
            int idx = iclamp((int)lrint(raw_val), 0, 3);
            s->cfg->cleanup_mode = kCleanupModes[idx];
            snprintf(tval, sizeof(tval), "\"%s\"", kCleanupNames[idx]);
            if (p) rosie_config_write_key(p, "llm", "cleanup_mode", tval);
            break;
        }
        case WOID_SPECULATIVE:
            s->cfg->llm_speculative = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "llm", "speculative", s->cfg->llm_speculative ? "true" : "false");
            break;
        case WOID_KV_CACHE: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            free(s->cfg->llm_kv_cache);
            s->cfg->llm_kv_cache = rosie_strdup(kKvNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kKvNames[idx]);
            if (p) rosie_config_write_key(p, "llm", "kv_cache", tval);
            break;
        }
        case WOID_APP_AWARE:
            s->cfg->app_aware = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "llm", "app_aware", s->cfg->app_aware ? "true" : "false");
            break;
        case WOID_IDLE_UNLOAD: {
            int secs = kIdleVals[iclamp((int)lrint(raw_val), 0, 4)];
            s->cfg->asr_idle_unload_secs = secs;
            s->cfg->llm_idle_unload_secs = secs;
            snprintf(tval, sizeof(tval), "%d", secs);
            if (p) {
                rosie_config_write_key(p, "asr", "idle_unload_secs", tval);
                rosie_config_write_key(p, "llm", "idle_unload_secs", tval);
            }
            break;
        }
        case WOID_ON_DEMAND:
            s->cfg->asr_on_demand_loading = (raw_val > 0.5);
            s->cfg->llm_on_demand_loading = s->cfg->asr_on_demand_loading;
            if (p) {
                rosie_config_write_key(p, "asr", "on_demand_loading", s->cfg->asr_on_demand_loading ? "true" : "false");
                rosie_config_write_key(p, "llm", "on_demand_loading", s->cfg->llm_on_demand_loading ? "true" : "false");
            }
            break;
        case WOID_GAME_MODE:
            s->cfg->game_mode_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "game_mode", "enabled", s->cfg->game_mode_enabled ? "true" : "false");
            break;
        case WOID_PRIMARY_LANG: {
            int idx = iclamp((int)lrint(raw_val), 0, 9);
            free(s->cfg->primary_language);
            s->cfg->primary_language = rosie_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            if (p) rosie_config_write_key(p, "language", "primary", tval);
            break;
        }
        case WOID_SECONDARY_LANG: {
            int idx = iclamp((int)lrint(raw_val), 0, 9);
            free(s->cfg->secondary_language);
            s->cfg->secondary_language = rosie_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            if (p) rosie_config_write_key(p, "language", "secondary", tval);
            break;
        }
        case WOID_PRIMARY_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 6);
            const char *l = s->cfg->primary_language ? s->cfg->primary_language : "en";
            rosie_map_set(&s->cfg->lang_themes, l, rosie_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            if (p) rosie_config_write_key(p, "language.themes", l, tval);
            break;
        }
        case WOID_SECONDARY_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 6);
            const char *l = s->cfg->secondary_language ? s->cfg->secondary_language : "tr";
            rosie_map_set(&s->cfg->lang_themes, l, rosie_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            if (p) rosie_config_write_key(p, "language.themes", l, tval);
            break;
        }
        case WOID_WAKE_ENABLED:
            s->cfg->wake_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "wake", "enabled", s->cfg->wake_enabled ? "true" : "false");
            break;
        case WOID_WAKE_THRESHOLD:
            s->cfg->wake_threshold = dclamp(raw_val, 0.25, 0.85);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->wake_threshold);
            if (p) rosie_config_write_key(p, "wake", "threshold", tval);
            break;
        case WOID_WAKE_VERIFY:
            s->cfg->wake_verify_audio = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "wake", "verify_audio", s->cfg->wake_verify_audio ? "true" : "false");
            break;
        case WOID_WAKE_COOLDOWN:
            s->cfg->wake_cooldown_ms = iclamp((int)lrint(raw_val), 500, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->wake_cooldown_ms);
            if (p) rosie_config_write_key(p, "wake", "cooldown_ms", tval);
            break;
        case WOID_AUTO_STOP:
            s->cfg->auto_stop_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "wake", "auto_stop", s->cfg->auto_stop_enabled ? "true" : "false");
            break;
        case WOID_SILENCE_MS:
            s->cfg->auto_stop_silence_ms = iclamp((int)lrint(raw_val), 1200, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->auto_stop_silence_ms);
            if (p) rosie_config_write_key(p, "wake", "auto_stop_silence_ms", tval);
            break;
        case WOID_MAX_WAIT_MS:
            s->cfg->auto_stop_max_wait_ms = iclamp((int)lrint(raw_val), 3000, 20000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->auto_stop_max_wait_ms);
            if (p) rosie_config_write_key(p, "wake", "auto_stop_max_wait_ms", tval);
            break;
        case WOID_AUTO_STOP_TOGGLE:
            s->cfg->auto_stop_on_toggle = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "wake", "auto_stop_on_toggle", s->cfg->auto_stop_on_toggle ? "true" : "false");
            break;
        case WOID_VOICE_CMDS:
            s->cfg->commands_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "commands", "enabled", s->cfg->commands_enabled ? "true" : "false");
            break;
        case WOID_TRAILING_SEND:
            s->cfg->commands_trailing_send = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "commands", "trailing_send", s->cfg->commands_trailing_send ? "true" : "false");
            break;
        case WOID_TRAILING_SPACE:
            s->cfg->asr_trailing_space = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "asr", "trailing_space", s->cfg->asr_trailing_space ? "true" : "false");
            break;
        case WOID_RESTORE_CLIP:
            s->cfg->asr_restore_clipboard = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "asr", "restore_clipboard", s->cfg->asr_restore_clipboard ? "true" : "false");
            break;
        case WOID_MAX_RECORD: {
            int idx = iclamp((int)lrint(raw_val), 0, 4);
            s->cfg->asr_max_duration_secs = kMaxRecVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg->asr_max_duration_secs);
            if (p) rosie_config_write_key(p, "asr", "max_duration_secs", tval);
            break;
        }
        case WOID_DOUBLE_TAP:
            s->cfg->double_tap_ms = iclamp((int)lrint(raw_val), 200, 800);
            snprintf(tval, sizeof(tval), "%d", s->cfg->double_tap_ms);
            if (p) rosie_config_write_key(p, "hud", "double_tap_ms", tval);
            break;
        case WOID_HIST_RAM:
            s->cfg->history_ram_limit = kRamVals[iclamp((int)lrint(raw_val), 0, 7)];
            snprintf(tval, sizeof(tval), "%d", s->cfg->history_ram_limit);
            if (p) rosie_config_write_key(p, "history", "ram_limit", tval);
            break;
        case WOID_HIST_DISK: {
            int idx = iclamp((int)lrint(raw_val), 0, 7);
            if (idx == 0) {
                s->cfg->history_disk_enabled = false;
                if (p) rosie_config_write_key(p, "history", "disk_enabled", "false");
            } else {
                s->cfg->history_disk_enabled = true;
                s->cfg->history_disk_limit   = kDiskVals[idx];
                if (p) {
                    rosie_config_write_key(p, "history", "disk_enabled", "true");
                    snprintf(tval, sizeof(tval), "%d", s->cfg->history_disk_limit);
                    rosie_config_write_key(p, "history", "disk_limit", tval);
                }
            }
            break;
        }
        case WOID_PRIV_INCOGNITO:
            s->cfg->privacy_incognito = (raw_val > 0.5);
            if (p) rosie_config_save_privacy(p, s->cfg);
            win_io_post(s, WIO_REFRESH_STATUS);
            break;
        case WOID_PRIV_AUTO_HUSH:
            s->cfg->privacy_auto_hush = (raw_val > 0.5);
            if (p) rosie_config_save_privacy(p, s->cfg);
            win_io_post(s, WIO_REFRESH_STATUS);
            break;
        case WOID_PRIV_VAULT_ENCRYPT:
            s->cfg->vault_encrypt_default = (raw_val > 0.5);
            if (p) rosie_config_save_privacy(p, s->cfg);
            win_io_post(s, WIO_REFRESH_STATUS);
            break;
        case WOID_PRIV_IDLE_LOCK:
            s->cfg->privacy_idle_lock_min = kIdleLockVals[iclamp((int)lrint(raw_val), 0, 4)];
            if (p) rosie_config_save_privacy(p, s->cfg);
            win_io_post(s, WIO_REFRESH_STATUS);
            break;
        case WOID_PRIV_QUIET_HOURS:
            s->cfg->privacy_quiet_hours = (raw_val > 0.5);
            if (p) rosie_config_save_privacy(p, s->cfg);
            win_io_post(s, WIO_REFRESH_STATUS);
            break;
        case WOID_PRIV_VAULT_PRIV:
        case WOID_PRIV_VAULT_SHARED:
        case WOID_PRIV_VAULT_RECONCILE:
        case WOID_PRIV_AUDIT_VERIFY:
        case WOID_PROF_RENAME:
        case WOID_PROF_AGENT_PROMPT:
        case WOID_PROF_ENROLL:
        case WOID_PROF_REMOVE:
        case WOID_BRIDGE_TOKEN:
        case WOID_IOT_DISCOVER:
        case WOID_IOT_OPEN_CFG:
        case WOID_MODEL_REGISTRY:
            break;
        case WOID_PROF_SELECT:
            if (s->spk_vault.count > 0u) {
                s->prof_idx = iclamp((int)lrint(raw_val), 0, (int)s->spk_vault.count - 1);
                s->prof_rm_armed = false;
            }
            break;
        case WOID_PROF_ROLE: {
            const RosieSpeakerProfile *pr = active_profile(s);
            if (pr) {
                char pname[64];
                rosie_strlcpy(pname, pr->name, sizeof(pname));
                int ridx = iclamp((int)lrint(raw_val), 0, 3);
                if (rosie_spk_vault_set_role(&s->spk_vault, pname, kProfRoles[ridx])) {
                    win_io_queue_save_vault(s);
                }
            } else {
                win_set_toast(s, "No profiles yet — use Enroll Voice (5s Mic)");
            }
            break;
        }
        case WOID_PROF_LANG: {
            const RosieSpeakerProfile *pr = active_profile(s);
            if (pr) {
                char pname[64];
                rosie_strlcpy(pname, pr->name, sizeof(pname));
                int lidx = iclamp((int)lrint(raw_val), 0, 10);
                if (rosie_spk_vault_set_prefs(&s->spk_vault, pname, kProfLangCodes[lidx], NULL)) {
                    win_io_queue_save_vault(s);
                }
            }
            break;
        }
        case WOID_PROF_VOICE: {
            const RosieSpeakerProfile *pr = active_profile(s);
            if (pr) {
                char pname[64];
                rosie_strlcpy(pname, pr->name, sizeof(pname));
                int vidx = iclamp((int)lrint(raw_val), 0, 5);
                if (rosie_spk_vault_set_prefs(&s->spk_vault, pname, NULL, kProfVoiceCodes[vidx])) {
                    win_io_queue_save_vault(s);
                }
            }
            break;
        }
        case WOID_SRV_ENABLED:
            s->cfg->server_enabled = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "server", "enabled", s->cfg->server_enabled ? "true" : "false");
            if (s->cfg->server_enabled) win_settings_refresh_pair_qr(s);
            break;
        case WOID_PAIR_HOST:
            s->pair_host_idx = iclamp((int)lrint(raw_val), 0, 5);
            break;
        case WOID_PAIR_REMOTE:
            s->pair_remote_idx = iclamp((int)lrint(raw_val), 0, 2);
            break;
        case WOID_PQ_PIN:
            s->pq_pin_idx = iclamp((int)lrint(raw_val), 0, 2);
            break;
        case WOID_SRV_PORT:
            s->cfg->server_port = iclamp((int)lrint(raw_val), 1024, 65535);
            snprintf(tval, sizeof(tval), "%d", s->cfg->server_port);
            if (p) rosie_config_write_key(p, "server", "port", tval);
            win_settings_refresh_pair_qr(s);
            break;
        case WOID_REM_CODEC: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            s->cfg->remote_codec = (RosieNetCodec)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCodecNames[idx]);
            if (p) rosie_config_write_key(p, "remote", "codec", tval);
            break;
        }
        case WOID_SRV_WAKE:
            s->cfg->server_allow_wake_from_idle = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "server", "allow_wake_from_idle",
                                          s->cfg->server_allow_wake_from_idle ? "true" : "false");
            break;
        case WOID_SRV_GAME_PAUSE:
            s->cfg->server_pause_in_game_mode = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "server", "pause_in_game_mode",
                                          s->cfg->server_pause_in_game_mode ? "true" : "false");
            break;
        case WOID_REM_FALLBACK:
            s->cfg->remote_auto_fallback = (raw_val > 0.5);
            if (p) rosie_config_write_key(p, "remote", "auto_fallback",
                                          s->cfg->remote_auto_fallback ? "true" : "false");
            break;
        case WOID_IOT_MQTT_ON:
            s->iot_cfg.mqtt_enabled = (raw_val > 0.5);
            rosie_iot_config_sync_flags(&s->iot_cfg);
            win_io_queue_save_iot(s);
            break;
        case WOID_IOT_MQTT_HOST:
        case WOID_IOT_HA_URL:
            s->iot_host_idx = iclamp((int)lrint(raw_val), 0, 1);
            break;
        case WOID_IOT_MQTT_PORT:
            s->iot_cfg.mqtt_port = kIotPortVals[iclamp((int)lrint(raw_val), 0, 3)];
            win_io_queue_save_iot(s);
            break;
        case WOID_IOT_MQTT_PASS:
        case WOID_IOT_HA_TOKEN:
            s->iot_tok_idx = iclamp((int)lrint(raw_val), 0, 1);
            break;
        case WOID_IOT_HA_ON:
            s->iot_cfg.ha_enabled = (raw_val > 0.5);
            rosie_iot_config_sync_flags(&s->iot_cfg);
            win_io_queue_save_iot(s);
            break;
        case WOID_IOT_DEVICES:
            if (s->iot_cfg.device_count > 0u) {
                s->iot_dev_idx = iclamp((int)lrint(raw_val), 0, (int)s->iot_cfg.device_count - 1);
            }
            break;
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void settings_step_value(WinSettings *s, int dir) {
    const WinSettingOpt *opt = current_opt(s);
    double cur = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_ACTION) return;
    if (opt->kind == WOPT_BOOL) settings_save_and_apply(s, opt, cur > 0.5 ? 0.0 : 1.0);
    else if (opt->kind == WOPT_CHOICE) {
        int n = opt_choice_count(s, opt->id);
        if (n <= 1) return;
        settings_save_and_apply(s, opt, (double)(((int)lrint(cur) + dir + n) % n));
    } else {
        settings_save_and_apply(s, opt, dclamp(cur + (double)dir * opt->step_v, opt->min_v, opt->max_v));
    }
}

static void win_activate_current_opt(WinSettings *s, bool is_enter_or_click) {
    if (!s || s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS || s->enroll_active) return;
    const WinSettingOpt *opt = current_opt(s);
    if (!opt) return;
    if (opt->kind == WOPT_ACTION) {
        if (win_exec_single_action_opt(s, opt->id)) {
            s->pill_kick.velocity += 70.0;
        }
        return;
    }
    if (opt->kind == WOPT_BOOL && is_enter_or_click) {
        settings_step_value(s, +1);
        return;
    }
    s->editing = true;
    if (opt->id == WOID_CAPTIONS) s->cap_row = 0;
    if (opt->id == WOID_PAIR_HOST) { s->net_action_msg[0] = '\0'; win_settings_refresh_pair_qr(s); }
    rosie_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
    sync_mic_meter(s);
}

/* ---------- GPU Previews & Rendering ---------- */

static void draw_position_preview(WinSettings *s, float cx, float cy, RosiePosition pos, RosieGlowRgb ac, float alpha) {
    const float w = 88.0f, h = 50.0f;
    float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f;
    rosie_gpu_fill_rrect(s->gpu, x0, y0, w, h, 9.0f, 0.04f, 0.05f, 0.08f, 0.58f * alpha);
    rosie_gpu_stroke_rrect(s->gpu, x0, y0, w, h, 9.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.16f * alpha);

    static const float pts[7][2] = {
        { 0.50f, 0.80f }, { 0.18f, 0.80f }, { 0.82f, 0.80f },
        { 0.50f, 0.20f }, { 0.18f, 0.20f }, { 0.82f, 0.20f },
        { 0.50f, 0.50f },
    };
    for (int i = 0; i < 7; i++) {
        float px = x0 + pts[i][0] * w, py = y0 + pts[i][1] * h;
        if ((int)pos == i) {
            rosie_gpu_draw_aura(s->gpu, px, py, 16.0f, 11.0f, ac, alpha);
            rosie_gpu_fill_rrect(s->gpu, px - 9.0f, py - 2.6f, 18.0f, 5.2f, 2.6f,
                                 (float)(ac.r * 0.5 + 0.5), (float)(ac.g * 0.5 + 0.5), (float)(ac.b * 0.5 + 0.5), 0.98f * alpha);
        } else {
            rosie_gpu_fill_circle(s->gpu, px, py, 2.2f, 0.85f, 0.90f, 0.94f, 0.30f * alpha);
        }
    }
}

static void draw_captions_preview(WinSettings *s, float cx, float cy, RosieExpressiveMode mode, float alpha) {
    static const char *const kWords[] = { "whisper", "softly,", "speak", "normal,", "SHOUT!" };
    double                   kVol[5]  = { 0.08, 0.16, 0.46, 0.54, 1.00 };
    if (s->mic_stream && s->meter_spring.value > 0.05) {
        kVol[2] = dclamp(0.10 + 0.90 * s->meter_spring.value, 0.08, 1.0);
    }
    double min_px = s->cfg ? s->cfg->preview_expr_min_px : 16.0;
    double max_px = s->cfg ? s->cfg->preview_expr_max_px : 29.0;
    double curve  = s->cfg ? s->cfg->preview_expr_curve  : 1.0;

    float widths[5] = {0}, total_w = 0.0f, max_b = 14.0f;

    for (int i = 0; i < 5; i++) {
        float dip = 19.0f;
        int wt = 500;
        if (mode != ROSIE_EXPR_OFF) {
            double u = kVol[i];
            dip = (float)rosie_expressive_px(u, min_px, max_px, curve);
            wt  = rosie_expressive_weight(u, curve);
        }
        float b = 14.0f;
        rosie_gpu_measure_text(s->gpu, kWords[i], dip, wt, &widths[i], NULL, &b);
        if (b > max_b) max_b = b;
        total_w += widths[i] + (i > 0 ? 8.0f : 0.0f);
    }

    float cur_x  = cx - total_w * 0.5f;
    float base_y = cy + max_b * 0.42f;
    for (int i = 0; i < 5; i++) {
        float wa = (mode == ROSIE_EXPR_OFF) ? alpha : (alpha * (float)(0.76 + 0.24 * kVol[i]));
        if (mode == ROSIE_EXPR_CHAR) {
            size_t len = strlen(kWords[i]);
            float lx = cur_x;
            for (size_t c = 0; c < len; c++) {
                double t    = (len > 1) ? ((double)c / (double)(len - 1)) : 0.5;
                double u    = dclamp(kVol[i] * (0.72 + 0.36 * sin(t * M_PI)), 0.0, 1.0);
                float  dip  = (float)rosie_expressive_px(u, min_px, max_px, curve);
                int    wt   = rosie_expressive_weight(u, curve);
                char chs[2] = { kWords[i][c], '\0' };
                float cw = 0.0f;
                rosie_gpu_measure_text(s->gpu, chs, dip, wt, &cw, NULL, NULL);
                rosie_gpu_draw_text_baseline(s->gpu, chs, lx, base_y, dip, wt, 1.0f, 0.98f, 0.99f, 1.0f, wa, true);
                lx += cw;
            }
            cur_x = lx + 8.0f;
        } else {
            float dip = 19.0f;
            int wt = 500;
            if (mode == ROSIE_EXPR_WORD) {
                double u = kVol[i];
                dip = (float)rosie_expressive_px(u, min_px, max_px, curve);
                wt  = rosie_expressive_weight(u, curve);
            }
            rosie_gpu_draw_text_baseline(s->gpu, kWords[i], cur_x, base_y, dip, wt, 1.0f, 0.98f, 0.99f, 1.0f, wa, true);
            cur_x += widths[i] + 8.0f;
        }
    }
}

static void draw_mini_waveform_preview(WinSettings *s, float cx, float cy, const RosieGlowRgb cols[3], float alpha) {
    double vals[SET_VOICE_BARS];
    double vmix = dclamp(s->meter_spring.value * 2.2, 0.0, 1.0);
    for (int i = 0; i < SET_VOICE_BARS; i++) {
        double env  = sin((double)i / (double)(SET_VOICE_BARS - 1) * M_PI);
        double idle = 0.14 + 0.34 * env * (0.5 + 0.5 * sin(s->anim_time * 3.4 + (double)i * 0.42));
        double live = 0.10 + 0.90 * dclamp(s->voice_bars[i], 0.0, 1.0) * (0.45 + 0.55 * env);
        vals[i] = idle * (1.0 - vmix) + fmax(idle * 0.35, live) * vmix;
    }
    rosie_gpu_draw_waveform(s->gpu, cx, cy, 216.0f, 26.0f, vals, SET_VOICE_BARS, cols, s->anim_time, alpha);
}

static void draw_custom_color_orbs(WinSettings *s, float cx, float cy, float alpha, bool orbs_focused) {
    if (alpha <= 0.01f) return;
    double lens = s->custom_stop_lens.value;
    const float spacing = 78.0f;
    for (int i = 0; i < 3; i++) {
        double delta = (double)i - lens;
        double mag   = exp(-delta * delta * 1.4);
        float  ox    = cx + ((float)i - 1.0f) * spacing;
        RosieGlowRgb c = rosie_gpu_hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);
        float r = (float)(7.5 + (orbs_focused ? 4.8 : 3.2) * mag);
        float a = (float)(0.55 + 0.45 * mag) * alpha;

        rosie_gpu_draw_aura(s->gpu, ox, cy, (float)(24.0 + 10.0 * mag), (float)(20.0 + 8.0 * mag), c, a * (float)(0.85 + 0.35 * mag));
        rosie_gpu_fill_circle(s->gpu, ox, cy, r, (float)c.r, (float)c.g, (float)c.b, 0.96f * a);
        if (mag > 0.25) {
            rosie_gpu_stroke_circle(s->gpu, ox, cy, r + (orbs_focused ? 3.0f : 2.0f), orbs_focused ? 1.8f : 1.2f,
                                    1.0f, 1.0f, 1.0f, (float)((orbs_focused ? 0.85 : 0.42) * mag) * alpha);
        }
        rosie_gpu_draw_text(s->gpu, kStopLabels[i], ox, cy + r + 11.0f, 0, 12.0f, 600,
                            (float)(0.90 + 0.14 * mag), 0.0f,
                            (float)(0.88 + 0.12 * mag), (float)(0.91 + 0.09 * mag), (float)(0.95 + 0.05 * mag),
                            (float)(0.48 + 0.52 * mag) * alpha, true);
    }
}

static void hub_action_badge(const WinSettings *s, RosieHubActionId id, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!s) return;
    switch (id) {
        case ROSIE_HUB_ACT_MEETING_SUBTITLES:
            rosie_strlcpy(buf, s->cfg ? rosie_subtitle_mode_name(s->cfg->meeting_subtitles) : "off", cap);
            break;
        case ROSIE_HUB_ACT_VAULT_RECONCILE:
            if (s->hub_status.db_ok) {
                snprintf(buf, cap, "v%u \xC2\xB7 %u files",
                         s->hub_status.db_schema_ver, s->hub_status.db_vault_files);
            } else {
                rosie_strlcpy(buf, "Sync", cap);
            }
            break;
        case ROSIE_HUB_ACT_VAULT_VERIFY_AUDIT:
            if (!s->hub_status.audit_present) rosie_strlcpy(buf, "Clean", cap);
            else if (s->hub_status.audit_ok)  snprintf(buf, cap, "OK \xC2\xB7 %zu", s->hub_status.audit_entries);
            else                              snprintf(buf, cap, "Alert L%zu", s->hub_status.audit_bad_line);
            break;
        default:
            break;
    }
}

static void draw_hub_action_row_pass(
    WinSettings *s, RosieHubPillar pillar, double act_val, float opt_cx, float wheel_y, bool above,
    RosieGlowRgb ac, float alpha, float x_shift, float extra_blur, float row_scale, float foc_a,
    bool record_hit
) {
    if (alpha <= 0.01f) return;
    size_t cnt = rosie_hub_pillar_action_count_for(&s->hub_nav, pillar);
    if (record_hit) {
        s->hub_act_slot_cnt = (int)(cnt < 8u ? cnt : 8u);
        s->hub_act_slot_y   = (double)wheel_y;
    }
    for (size_t idx = 0u; idx < cnt; idx++) {
        const RosieHubActionMeta *am = rosie_hub_pillar_action_for(&s->hub_nav, pillar, idx);
        if (!am) continue;
        double rel = (double)idx - act_val;
        double d   = fabs(rel);
        float ox   = opt_cx + (float)(rel * SET_HUB_OPT_SPACING) + x_shift;
        if (record_hit && idx < 8u) s->hub_act_slot_cx[idx] = (double)ox;
        if (d > 2.8) continue;

        double focus = exp(-d * d * 2.0);
        float sc     = (float)(0.82 + 0.18 * focus) * row_scale;
        float d_sig  = (float)dclamp((d - 0.72) / 1.25, 0.0, 1.0) * 2.2f;
        float sigma  = fmaxf(d_sig, extra_blur);
        float fade   = (float)exp(-d * 0.36) * alpha;

        RosieGlowRgb tint = am->destructive ? (RosieGlowRgb){ 0.96, 0.34, 0.42 } : ac;
        if (focus > 0.25 && foc_a > 0.05f && extra_blur < 0.8f) {
            rosie_gpu_draw_aura(s->gpu, ox, wheel_y, 76.0f, 20.0f, tint, alpha * (float)focus * foc_a);
        }

        const char *lbl = am->label;
        if (am->id == ROSIE_HUB_ACT_CHAT_INCOGNITO && s->cfg && s->cfg->privacy_incognito) {
            lbl = "Incognito \xC2\xB7 On";
        }
        char badge[48];
        hub_action_badge(s, am->id, badge, sizeof(badge));
        float label_y = badge[0] ? (wheel_y - (above ? 7.0f : -7.0f)) : wheel_y;
        float lr = am->destructive ? (float)(0.94 + 0.06 * focus) : 0.98f;
        float lg = am->destructive ? (float)(0.74 - 0.18 * focus) : 0.99f;
        float lb = am->destructive ? (float)(0.76 - 0.18 * focus) : 1.00f;
        rosie_gpu_draw_text(s->gpu, lbl, ox, label_y,
                            0, 17.5f, 600, sc, sigma, lr, lg, lb, fade, true);

        if (badge[0]) {
            float vr = (float)(0.82 + (tint.r - 0.82) * focus);
            float vg = (float)(0.87 + (tint.g - 0.87) * focus);
            float vb = (float)(0.91 + (tint.b - 0.91) * focus);
            rosie_gpu_draw_text(s->gpu, badge, ox, wheel_y + (above ? 13.0f : -13.0f),
                                0, 13.0f, 600, (float)(0.88 + 0.12 * focus) * row_scale, sigma,
                                vr, vg, vb, fade * (float)(0.72 + 0.24 * focus), true);
        }
    }
}

static void draw_option_row_pass(
    WinSettings *s, int cat_idx, double opt_val, float opt_cx, float wheel_y, bool above,
    RosieGlowRgb ac, float alpha, float x_shift, float extra_blur, float row_scale, float foc_a,
    bool record_hit
) {
    if (alpha <= 0.01f) return;
    const WinSettingCat *cat = &kCats[cat_idx];
    if (record_hit) {
        s->opt_slot_cnt = cat->opt_count < SET_MAX_OPTS ? cat->opt_count : SET_MAX_OPTS;
        s->opt_slot_y   = (double)wheel_y;
    }
    for (int i = 0; i < cat->opt_count; i++) {
        double rel = (double)i - opt_val;
        double d   = fabs(rel);
        float ox   = opt_cx + (float)(rel * SET_OPT_SPACING) + x_shift;
        if (record_hit && i < SET_MAX_OPTS) s->opt_slot_cx[i] = (double)ox;
        if (d > 3.2) continue;
        double focus  = exp(-d * d * 2.0);
        float sc      = (float)(0.82 + 0.18 * focus) * row_scale;
        /* Continuous GPU Gaussian sigma (0.0 at center -> silky soft bokeh on flanks!) */
        float d_sig   = (float)dclamp((d - 0.72) / 1.25, 0.0, 1.0) * 2.2f;
        float sigma   = fmaxf(d_sig, extra_blur);
        float fade    = (float)exp(-d * 0.34) * alpha;

        if (focus > 0.25 && foc_a > 0.05f && extra_blur < 0.8f) {
            rosie_gpu_draw_aura(s->gpu, ox, wheel_y, 68.0f, 20.0f, ac, alpha * (float)focus * foc_a);
        }
        rosie_gpu_draw_text(s->gpu, cat->opts[i].label, ox, wheel_y - (above ? 7.0f : -7.0f),
                            0, 18.5f, 600, sc, sigma, 0.98f, 0.99f, 1.0f, fade, true);

        char vbuf[48];
        opt_format_value(s, &cat->opts[i], vbuf, sizeof(vbuf));
        float vr = (float)(0.82 + (ac.r - 0.82) * focus);
        float vg = (float)(0.87 + (ac.g - 0.87) * focus);
        float vb = (float)(0.91 + (ac.b - 0.91) * focus);
        rosie_gpu_draw_text(s->gpu, vbuf, ox, wheel_y + (above ? 13.0f : -13.0f),
                            0, 13.5f, 600, (float)(0.88 + 0.12 * focus) * row_scale, sigma,
                            vr, vg, vb, fade * (float)(0.72 + 0.24 * focus), true);
    }
}

static void settings_render_frame(WinSettings *s) {
    if (!s || !s->gpu) return;
    float ep = (float)dclamp(s->enter_spring.value, 0.0, 1.0);
    if (!rosie_gpu_begin_frame(s->gpu)) return;
    if (ep <= 0.005f) { rosie_gpu_end_frame(s->gpu, false); return; }

    if (!s->cat_w_measured) {
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            float mw = 50.0f;
            rosie_gpu_measure_text(s->gpu, kCats[i].name, 16.0f, 600, &mw, NULL, NULL);
            s->cat_base_w[i] = (double)mw;
        }
        s->cat_w_measured = true;
    }
    if (!s->hub_w_measured) {
        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            const RosieHubPillarMeta *pm = rosie_hub_pillar_meta((RosieHubPillar)i);
            float mw = 54.0f;
            rosie_gpu_measure_text(s->gpu, pm ? pm->label : "Menu", 16.0f, 600, &mw, NULL, NULL);
            s->hub_base_w[i] = (double)mw;
        }
        s->hub_w_measured = true;
    }

    RosiePosition pos = s->cfg ? s->cfg->position : ROSIE_POS_BOTTOM_CENTER;
    bool above = settings_places_above(s);
    float dir  = above ? -1.0f : 1.0f;

    float pill_w = (float)(floor((s->pill_w_spring.value + s->pill_kick.value) * 0.5 + 0.5) * 2.0);
    if (pill_w < 220.0f) pill_w = 220.0f;
    float pill_h = (float)SET_PILL_H;

    float em = fmaxf(4.0f, (float)(s->cfg ? s->cfg->edge_margin_px : 26) - 20.0f * (1.0f - ep));
    float sm = (float)(s->cfg ? s->cfg->side_margin_px : 28);
    float px0 = (pos == ROSIE_POS_BOTTOM_LEFT || pos == ROSIE_POS_TOP_LEFT) ? sm
              : ((pos == ROSIE_POS_BOTTOM_RIGHT || pos == ROSIE_POS_TOP_RIGHT) ? ((float)s->logical_w - sm - pill_w)
                                                                               : (((float)s->logical_w - pill_w) * 0.5f));
    float py0 = (pos == ROSIE_POS_TOP_CENTER || pos == ROSIE_POS_TOP_LEFT || pos == ROSIE_POS_TOP_RIGHT) ? em
              : ((pos == ROSIE_POS_CENTER) ? ((float)s->logical_h - 96.0f - pill_h) : ((float)s->logical_h - em - pill_h));
    float pill_cx = px0 + pill_w * 0.5f;
    float pill_cy = py0 + pill_h * 0.5f;
    s->last_pill_x0 = px0; s->last_pill_y0 = py0; s->last_pill_w = pill_w;

    RosieGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    RosieGlowRgb ac = {
        dclamp(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    /* 1. GPU ambient bezel glow */
    RosieGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)s->logical_w;
    gp.surf_h         = (double)s->logical_h;
    gp.pill_w         = (double)pill_w;
    gp.pill_h         = (double)pill_h;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = pos;
    gp.mode           = ROSIE_GLOW_RECORDING;
    gp.palette[0]     = cols[0]; gp.palette[1] = cols[1]; gp.palette[2] = cols[2];
    gp.glow_intensity = s->cfg ? s->cfg->glow_intensity : 1.0;
    gp.enter_progress = (double)ep;
    gp.voice_level    = s->mic_stream ? dclamp(0.22 + 0.78 * s->meter_spring.value, 0.22, 1.0) : 0.22;
    gp.anim_time      = s->anim_time;
    rosie_glow_render_bgra(s->glow_small, SET_GLOW_W, SET_GLOW_H, &gp);
    rosie_gpu_draw_glow_bgra(s->gpu, s->glow_small, SET_GLOW_W, SET_GLOW_H, (float)s->logical_w, (float)s->logical_h);

    float hm  = (float)dclamp(s->hub_spring.value, 0.0, 1.0);
    float ed  = (float)dclamp(s->edit_spring.value, 0.0, 1.0);
    float foc = (float)dclamp(s->focus_spring.value, 0.0, 1.0);
    float hfoc = (float)dclamp(s->hub_focus_spring.value, 0.0, 1.0);
    float hub_a = (1.0f - hm) * ep;
    float set_a = hm * ep;
    float br  = (1.0f - ed) * set_a;
    float ea  = ed * set_a;
    float opt_cx = (float)dclamp((double)pill_cx, 280.0, (double)s->logical_w - 280.0);
    const WinSettingOpt *opt = current_opt(s);
    bool toast_live = (s->toast_msg[0] != '\0' && s->anim_time < s->toast_until);

    /* 2. Smooth GPU readability mist */
    rosie_gpu_draw_mist(s->gpu, opt_cx, pill_cy + dir * 72.0f, 520.0f, 92.0f, 0.90f * ep);

    /* 2B. Hub Home: Subtle 1-line live status whisper + Level-2 Action Wheel + Description */
    if (hub_a > 0.01f && !s->enroll_active) {
        float hwheel_y  = pill_cy + dir * (60.0f + 8.0f * hfoc);
        float hrow_a    = (0.50f + 0.50f * hfoc) * hub_a;
        float hrow_sc   = 0.94f + 0.06f * hfoc;
        float hfoc_blur = 0.85f * (1.0f - hfoc);
        double hswap_t  = dclamp(s->hub_swap_spring.value, 0.0, 1.0);
        bool hswap_mov  = (hswap_t < 0.998);

        if (hswap_mov && s->hub_prev_pillar >= 0 && s->hub_prev_pillar != (int)s->hub_nav.selected_pillar) {
            float out_a = (float)pow(1.0 - hswap_t, 1.45) * hrow_a;
            float out_x = -(float)s->hub_swap_dir * 44.0f * (float)hswap_t;
            draw_hub_action_row_pass(s, (RosieHubPillar)s->hub_prev_pillar, s->hub_prev_act_val,
                                     opt_cx, hwheel_y, above, ac, out_a, out_x,
                                     fmaxf(hfoc_blur, (float)(hswap_t * 2.2)), hrow_sc, hfoc, false);
        }
        float in_a = (hswap_mov ? (float)pow(hswap_t, 0.85) : 1.0f) * hrow_a;
        float in_x = hswap_mov ? ((float)s->hub_swap_dir * 44.0f * (float)(1.0 - hswap_t)) : 0.0f;
        float in_b = fmaxf(hfoc_blur, hswap_mov ? (float)((1.0 - hswap_t) * 2.1) : 0.0f);
        draw_hub_action_row_pass(s, s->hub_nav.selected_pillar, s->hub_act_spring.value,
                                 opt_cx, hwheel_y, above, ac, in_a, in_x, in_b, hrow_sc, hfoc, true);

        const RosieHubActionMeta *cam = rosie_hub_pillar_action_for(
            &s->hub_nav, s->hub_nav.selected_pillar, (size_t)iclamp(s->hub_nav.selected_action, 0, 16));
        if (cam && cam->description && cam->description[0]) {
            rosie_gpu_draw_text(s->gpu, cam->description, opt_cx, hwheel_y + dir * 36.0f,
                                0, 13.5f, 500, 1.0f, 0.0f,
                                0.86f, 0.90f, 0.95f, hub_a * (0.58f + 0.26f * hfoc), true);
        }

        /* M76: Hub Home stays crisp — zero profile/role clutter; show only toasts or abnormal alerts. */
        const char *whisper = toast_live ? s->toast_msg
            : (s->hub_status.whisper[0] ? s->hub_status.whisper : NULL);
        if (whisper && whisper[0]) {
            rosie_gpu_draw_text(s->gpu, whisper, opt_cx, hwheel_y + dir * 64.0f,
                                0, 12.5f, toast_live ? 600 : 500, 1.0f, 0.0f,
                                toast_live ? (float)ac.r : 0.78f,
                                toast_live ? (float)ac.g : 0.84f,
                                toast_live ? (float)ac.b : 0.90f,
                                hub_a * (toast_live ? 0.94f : 0.64f), true);
        }
    }

    /* 2C. Live 5s Voice Enrollment floating waveform above pill */
    if (s->enroll_active) {
        rosie_mutex_lock(&s->enroll_mu);
        double rec_s = (double)s->enroll_len / (double)ROSIE_WIN_SAMPLE_RATE;
        rosie_mutex_unlock(&s->enroll_mu);
        double rem = dclamp(5.0 - rec_s, 0.0, 5.0);
        char eline[96];
        snprintf(eline, sizeof(eline), "Speak naturally to enroll your voice  \xC2\xB7  %.1fs left", rem);
        draw_mini_waveform_preview(s, opt_cx, pill_cy + dir * 64.0f, cols, ep);
        rosie_gpu_draw_text(s->gpu, eline, opt_cx, pill_cy + dir * 96.0f,
                            0, 14.0f, 600, 1.0f, 0.0f, (float)ac.r, (float)ac.g, (float)ac.b, ep * 0.95f, true);
    }

    /* 3. Browse floating option wheel (continuous GPU Gaussian blur!) */
    if (br > 0.01f && !s->enroll_active) {
        float wheel_y   = pill_cy + dir * (56.0f + 10.0f * foc + ed * 14.0f);
        float row_alpha = (0.48f + 0.52f * foc) * br;
        float row_scale = 0.93f + 0.07f * foc;
        float foc_blur  = 0.95f * (1.0f - foc);
        double swap_t   = dclamp(s->cat_swap_spring.value, 0.0, 1.0);
        bool swap_mov   = (swap_t < 0.998);

        if (swap_mov && s->prev_cat_idx >= 0 && s->prev_cat_idx != s->cat_idx) {
            float out_a = (float)pow(1.0 - swap_t, 1.45) * row_alpha;
            float out_x = -(float)s->cat_swap_dir * 42.0f * (float)swap_t;
            draw_option_row_pass(s, s->prev_cat_idx, s->prev_opt_val, opt_cx, wheel_y, above, ac,
                                 out_a, out_x, fmaxf(foc_blur, (float)(swap_t * 2.2)), row_scale, foc, false);
        }
        float in_a = (swap_mov ? (float)pow(swap_t, 0.85) : 1.0f) * row_alpha;
        float in_x = swap_mov ? ((float)s->cat_swap_dir * 42.0f * (float)(1.0 - swap_t)) : 0.0f;
        float in_b = fmaxf(foc_blur, swap_mov ? (float)((1.0 - swap_t) * 2.1) : 0.0f);
        draw_option_row_pass(s, s->cat_idx, s->opt_spring.value, opt_cx, wheel_y, above, ac,
                             in_a, in_x, in_b, row_scale, foc, true);

        const char *scope_line = toast_live ? s->toast_msg
            : (s->hub_nav.settings_system_tab
                ? "System Engine  \xC2\xB7  Esc: Hub  \xC2\xB7  Ctrl+Tab: Rosie"
                : "Rosie Settings  \xC2\xB7  Esc: Hub  \xC2\xB7  Ctrl+Tab: System");
        rosie_gpu_draw_text(s->gpu, scope_line, opt_cx, wheel_y + dir * 48.0f,
                            0, 12.0f, toast_live ? 600 : 500, 1.0f, 0.0f,
                            toast_live ? (float)ac.r : 0.78f,
                            toast_live ? (float)ac.g : 0.84f,
                            toast_live ? (float)ac.b : 0.90f,
                            br * (toast_live ? 0.94f : 0.56f), true);
    }

    /* 4. Edit Mode pure live visual previews */
    if (ea > 0.01f && !s->enroll_active) {
        float prev_y = pill_cy + dir * (66.0f - (1.0f - ed) * 14.0f);
        if (opt->id == WOID_EDGE_MARGIN) {
            float edge_y = above ? (float)s->logical_h : 0.0f;
            float p_edge = above ? (pill_cy + pill_h * 0.5f + 2.0f) : (pill_cy - pill_h * 0.5f - 2.0f);
            float ly0 = fminf(p_edge, edge_y), ly1 = fmaxf(p_edge, edge_y);
            rosie_gpu_fill_rrect(s->gpu, pill_cx - 0.9f, ly0, 1.8f, ly1 - ly0, 0.9f, (float)ac.r, (float)ac.g, (float)ac.b, 0.88f * ea);
            rosie_gpu_fill_rrect(s->gpu, pill_cx - 6.0f, p_edge - 0.9f, 12.0f, 1.8f, 0.9f, (float)ac.r, (float)ac.g, (float)ac.b, 0.88f * ea);
            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "\xE2\x86\x95  %d px", s->cfg ? s->cfg->edge_margin_px : 26);
            rosie_gpu_draw_text(s->gpu, rtxt, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        } else if (opt->id == WOID_POSITION) {
            draw_position_preview(s, opt_cx, prev_y + dir * 10.0f, pos, ac, ea);
        } else if (opt->id == WOID_CAPTIONS) {
            draw_captions_preview(s, opt_cx, prev_y, s->cfg ? s->cfg->preview_expressive : ROSIE_EXPR_CHAR, ea);
        } else if (opt->id == WOID_THEME || opt->id == WOID_GLOW_INTENSITY ||
                   opt->id == WOID_PRIMARY_THEME || opt->id == WOID_SECONDARY_THEME) {
            float st = (opt->id == WOID_THEME) ? (float)dclamp(s->custom_studio_spring.value, 0.0, 1.0) : 0.0f;
            if (st > 0.01f) {
                rosie_gpu_draw_mist(s->gpu, opt_cx, pill_cy + dir * 88.0f, 340.0f, 74.0f, 0.72f * st * ea);
                draw_custom_color_orbs(s, opt_cx, pill_cy + dir * (60.0f + 6.0f * st), ea * st, s->custom_row == 3);
                draw_mini_waveform_preview(s, opt_cx, pill_cy + dir * (114.0f + 4.0f * st), cols, ea);
            } else {
                draw_mini_waveform_preview(s, opt_cx, prev_y, cols, ea);
            }
        } else if (opt->id == WOID_CLEANUP_MODE) {
            RosieCleanupMode cm = s->cfg ? s->cfg->cleanup_mode : ROSIE_CLEANUP_FAITHFUL;
            const char *ex = (cm == ROSIE_CLEANUP_POLISHED)
                ? "\"uh the thing is fix the fix the bug, so yeah\"  \xE2\x86\x92  \"Fix the bug.\""
                : ((cm == ROSIE_CLEANUP_FAITHFUL)
                    ? "\"uh fix the bug\"  \xE2\x86\x92  \"Fix the bug.\""
                    : ((cm == ROSIE_CLEANUP_MINIMAL)
                        ? "\"uh fix the bug\"  \xE2\x86\x92  \"Uh, fix the bug.\""
                        : "\"uh fix the bug\"  \xE2\x86\x92  \"uh fix the bug\""));
            rosie_gpu_draw_text(s->gpu, ex, opt_cx, prev_y, 0, 17.0f, 600, 1.0f, 0.0f, (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_HW_TIER) {
            int ti = current_hw_tier_idx(s->cfg);
            char sp[180];
            if (ti == 3) {
                rosie_mutex_lock(&s->probe_mu);
                bool has_p = (s->probe_status[0] != '\0');
                char pbuf[160];
                rosie_strlcpy(pbuf, s->probe_status, sizeof(pbuf));
                rosie_mutex_unlock(&s->probe_mu);
                if (has_p) {
                    rosie_strlcpy(sp, pbuf, sizeof(sp));
                } else if (s->cfg && s->cfg->remote_host && *s->cfg->remote_host) {
                    snprintf(sp, sizeof(sp), "0 GB VRAM  \xC2\xB7  wss://%s:%d  \xC2\xB7  Ctrl+V to re-pair",
                             s->cfg->remote_host, s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878);
                } else {
                    snprintf(sp, sizeof(sp), "0 GB VRAM  \xC2\xB7  Press Ctrl+V with pairing link (or Network \xE2\x86\x92 Connect Remote)");
                }
            } else if (ti == 0) {
                snprintf(sp, sizeof(sp), "~5.3 GB VRAM  \xC2\xB7  5.4 GB  (Q4_K_M)");
            } else if (ti == 1) {
                snprintf(sp, sizeof(sp), "~3.3 GB VRAM  \xC2\xB7  3.4 GB  (Q4_K_M)");
            } else {
                snprintf(sp, sizeof(sp), "0 GB VRAM  \xC2\xB7  3.4 GB  (CPU)");
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_REMOVE_MODELS) {
            char sp[128];
            bool need_scan = false;
            rosie_mutex_lock(&s->probe_mu);
            if (s->models_msg[0]) {
                rosie_strlcpy(sp, s->models_msg, sizeof(sp));
            } else if (s->models_valid) {
                snprintf(sp, sizeof(sp), "%d cached GGUF(s)  \xC2\xB7  %.2f GB",
                         s->models_cnt, (double)s->models_bytes / (1024.0 * 1024.0 * 1024.0));
            } else {
                rosie_strlcpy(sp, "Scanning cached GGUFs\xE2\x80\xA6", sizeof(sp));
            }
            /* Cached result (refreshed every 5 s off-thread) instead of a 144 Hz filesystem walk. */
            need_scan = !s->models_busy &&
                        (!s->models_valid || (rosie_time_monotonic_us() - s->models_scan_us) > 5000000LL);
            rosie_mutex_unlock(&s->probe_mu);
            if (need_scan) win_start_models_job(s, false);
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_PAIR_HOST) {
            if (!s->pair_qr_valid) win_settings_refresh_pair_qr(s);
            float card_sz = 144.0f;
            float card_cy = pill_cy + dir * (110.0f - (1.0f - ed) * 16.0f);
            float card_x0 = opt_cx - card_sz * 0.5f;
            float card_y0 = card_cy - card_sz * 0.5f;

            rosie_gpu_draw_mist(s->gpu, opt_cx, card_cy, 220.0f, 184.0f, 0.78f * ea);
            if (s->pair_qr_valid && s->pair_qr.size > 0) {
                rosie_gpu_fill_rrect(s->gpu, card_x0, card_y0, card_sz, card_sz, 10.0f, 0.98f, 0.99f, 1.0f, 0.98f * ea);
                float qz   = 9.0f;
                float cell = (card_sz - qz * 2.0f) / (float)s->pair_qr.size;
                for (int qy = 0; qy < s->pair_qr.size; qy++) {
                    for (int qx = 0; qx < s->pair_qr.size; qx++) {
                        if (rosie_qr_get(&s->pair_qr, qx, qy)) {
                            rosie_gpu_fill_rrect(s->gpu, card_x0 + qz + (float)qx * cell,
                                                 card_y0 + qz + (float)qy * cell,
                                                 cell + 0.15f, cell + 0.15f, 0.0f,
                                                 0.05f, 0.06f, 0.08f, ea);
                        }
                    }
                }
            } else {
                rosie_gpu_draw_text(s->gpu, "TLS cert unavailable — rebuild with win32-release", opt_cx, card_cy,
                                    0, 14.0f, 600, 1.0f, 0.0f, 0.98f, 0.48f, 0.48f, ea, true);
            }
            {
                const char *sec = (s->cfg && s->cfg->server_token && s->cfg->server_token[0])
                                ? s->cfg->server_token : "none";
                const char *hk  = s->pair_fp[0] ? s->pair_fp : "none";
                int port = (s->cfg && s->cfg->server_port > 0) ? s->cfg->server_port : 7878;
                char info_line[220];
                snprintf(info_line, sizeof(info_line),
                         "%s:%d  \xC2\xB7  Secret: %.8s\xE2\x80\xA6  \xC2\xB7  Host Key: %.10s\xE2\x80\xA6",
                         s->pair_ip[0] ? s->pair_ip : "127.0.0.1", port, sec, hk);
                float sub_y = card_cy + dir * (card_sz * 0.5f + 16.0f);
                rosie_gpu_draw_text(s->gpu, info_line, opt_cx, sub_y, 0, 13.0f, 500, 1.0f, 0.0f,
                                    0.86f, 0.90f, 0.95f, ea, true);
                if (s->net_action_msg[0]) {
                    rosie_gpu_draw_text(s->gpu, s->net_action_msg, opt_cx, sub_y + dir * 18.0f,
                                        0, 14.0f, 600, 1.0f, 0.0f,
                                        (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
                }
            }
        } else if (opt->id == WOID_PAIR_REMOTE) {
            char line[180];
            rosie_mutex_lock(&s->probe_mu);
            bool has_p = (s->probe_status[0] != '\0');
            if (has_p) rosie_strlcpy(line, s->probe_status, sizeof(line));
            rosie_mutex_unlock(&s->probe_mu);
            if (!has_p) {
                if (s->cfg && s->cfg->remote_host && *s->cfg->remote_host) {
                    snprintf(line, sizeof(line), "Paired -> wss://%s:%d  \xC2\xB7  Enter to Paste, Test, or Disconnect",
                             s->cfg->remote_host, s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878);
                } else {
                    snprintf(line, sizeof(line), "Copy pairing link on host, then press Enter on Paste & Pair (or Ctrl+V)");
                }
            }
            rosie_gpu_draw_text(s->gpu, line, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f,
                                has_p ? (float)ac.r : 0.94f, has_p ? (float)ac.g : 0.97f, has_p ? (float)ac.b : 0.99f, ea, true);
        } else if (opt->id == WOID_SRV_ENABLED || opt->id == WOID_SRV_PORT) {
            const char *ip = s->cached_local_ip[0] ? s->cached_local_ip : "127.0.0.1";
            char sp[160];
            bool en = s->cfg && s->cfg->server_enabled;
            if (en) {
                snprintf(sp, sizeof(sp), "wss://%s:%d  \xC2\xB7  TLS 1.3  \xC2\xB7  Open Pair Device for QR & Link",
                         ip, s->cfg->server_port > 0 ? s->cfg->server_port : 7878);
            } else {
                snprintf(sp, sizeof(sp), "Server off  \xC2\xB7  Enable to stream from phone or desktop");
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f,
                                en ? (float)ac.r : 0.88f, en ? (float)ac.g : 0.92f, en ? (float)ac.b : 0.96f, ea, true);
        } else if (opt->id == WOID_REM_CODEC) {
            RosieNetCodec nc = s->cfg ? s->cfg->remote_codec : ROSIE_NET_CODEC_AUTO;
            const char *sp = (nc == ROSIE_NET_CODEC_AUTO)
                ? "Auto: LAN PCM16 (32 KB/s)  \xC2\xB7  WAN Opus (24 kbps)"
                : ((nc == ROSIE_NET_CODEC_PCM16)
                    ? "Lossless 16 kHz PCM16  \xC2\xB7  32 KB/s  (0 ms codec)"
                    : "Opus VOIP 24 kbps  \xC2\xB7  ~12\xC3\x97 smaller for 5G/WAN");
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_KV_CACHE) {
            int ki = find_str_idx(kKvNames, 3, s->cfg ? s->cfg->llm_kv_cache : "f16");
            const char *sp = (ki == 0) ? "~50 MB KV  \xC2\xB7  Full precision"
                           : ((ki == 1) ? "~28 MB KV  \xC2\xB7  8-bit quantized" : "~16 MB KV  \xC2\xB7  4-bit quantized");
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_SIDE_MARGIN) {
            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "\xE2\x86\x94  %d px", s->cfg ? s->cfg->side_margin_px : 28);
            rosie_gpu_draw_text(s->gpu, rtxt, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        } else if (opt->id == WOID_PQ_PIN) {
            char sp[256];
            if (toast_live) {
                rosie_strlcpy(sp, s->toast_msg, sizeof(sp));
            } else if (s->cfg && s->cfg->server_pq_pin && s->cfg->server_pq_pin[0]) {
                snprintf(sp, sizeof(sp), "PQ-E2EE PIN: %.48s  \xC2\xB7  Enter: Copy / Rotate / Clear",
                         s->cfg->server_pq_pin);
            } else {
                rosie_strlcpy(sp, "Auto PQ-E2EE (uses Server Token)  \xC2\xB7  Select Rotate PIN to set dedicated PIN",
                              sizeof(sp));
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_BRIDGE_TOKEN) {
            const char *sp = toast_live ? s->toast_msg
                : (s->hub_status.bridge_token_present
                    ? "Local Browser Bridge Token Ready  \xC2\xB7  Enter to copy (history excluded)"
                    : "No bridge.token found yet  \xC2\xB7  Start Agent Bridge to generate");
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_PRIV_VAULT_RECONCILE) {
            char sp[192];
            if (toast_live) {
                rosie_strlcpy(sp, s->toast_msg, sizeof(sp));
            } else if (s->hub_status.db_ok) {
                snprintf(sp, sizeof(sp),
                         "SQLite v%u  \xC2\xB7  %u files  \xC2\xB7  %u facts  \xC2\xB7  %u KG links  \xC2\xB7  Enter to sync",
                         s->hub_status.db_schema_ver, s->hub_status.db_vault_files,
                         s->hub_status.db_memory_facts, s->hub_status.db_kg_edges);
            } else {
                rosie_strlcpy(sp, "Unified SQLite Vault  \xC2\xB7  Enter to scan folders & build semantic index", sizeof(sp));
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_PRIV_AUDIT_VERIFY) {
            char sp[192];
            if (toast_live) {
                rosie_strlcpy(sp, s->toast_msg, sizeof(sp));
            } else if (!s->hub_status.audit_present) {
                rosie_strlcpy(sp, "No audit.jsonl entries yet  \xC2\xB7  Enter to verify", sizeof(sp));
            } else if (s->hub_status.audit_ok) {
                snprintf(sp, sizeof(sp), "Audit Chain OK  \xC2\xB7  %zu SHA-256 entries  \xC2\xB7  Enter to re-verify",
                         s->hub_status.audit_entries);
            } else {
                snprintf(sp, sizeof(sp), "Audit Alert  \xC2\xB7  Hash mismatch at line %zu", s->hub_status.audit_bad_line);
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                s->hub_status.audit_ok ? (float)ac.r : 0.96f,
                                s->hub_status.audit_ok ? (float)ac.g : 0.34f,
                                s->hub_status.audit_ok ? (float)ac.b : 0.42f, ea, true);
        } else if (opt->id == WOID_PROF_SELECT || opt->id == WOID_PROF_RENAME ||
                   opt->id == WOID_PROF_ROLE || opt->id == WOID_PROF_LANG ||
                   opt->id == WOID_PROF_VOICE || opt->id == WOID_PROF_REMOVE) {
            char sp[256];
            const RosieSpeakerProfile *pr = active_profile(s);
            if (toast_live) {
                rosie_strlcpy(sp, s->toast_msg, sizeof(sp));
            } else if (pr) {
                snprintf(sp, sizeof(sp), "%.48s  \xC2\xB7  %s  \xC2\xB7  Lang: %.16s  \xC2\xB7  Voice: %.32s  (%u protos)",
                         pr->name,
                         kProfRoleLabels[role_to_choice_idx(pr->role)],
                         pr->preferred_lang[0] ? pr->preferred_lang : "auto",
                         pr->tts_voice[0] ? pr->tts_voice : "default",
                         (unsigned)pr->n_protos);
            } else {
                rosie_strlcpy(sp, "No enrolled voiceprints yet  \xC2\xB7  Use Enroll Voice (5s Mic)", sizeof(sp));
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_IOT_MQTT_ON || opt->id == WOID_IOT_MQTT_HOST ||
                   opt->id == WOID_IOT_MQTT_PORT || opt->id == WOID_IOT_MQTT_PASS ||
                   opt->id == WOID_IOT_HA_ON || opt->id == WOID_IOT_HA_URL ||
                   opt->id == WOID_IOT_HA_TOKEN || opt->id == WOID_IOT_DEVICES) {
            char sp[256];
            if (toast_live) {
                rosie_strlcpy(sp, s->toast_msg, sizeof(sp));
            } else if (opt->id == WOID_IOT_MQTT_HOST) {
                snprintf(sp, sizeof(sp), "MQTT Host: %.96s  \xC2\xB7  Enter to Paste (Ctrl+V) or Clear",
                         s->iot_cfg.mqtt_host[0] ? s->iot_cfg.mqtt_host : "(not set)");
            } else if (opt->id == WOID_IOT_MQTT_PASS) {
                snprintf(sp, sizeof(sp), "MQTT Password: %s  \xC2\xB7  Enter to Paste (Ctrl+V) or Clear",
                         s->iot_cfg.mqtt_pass[0] ? "Configured (0600 masked)" : "Not set");
            } else if (opt->id == WOID_IOT_HA_URL) {
                snprintf(sp, sizeof(sp), "Home Assistant URL: %.96s  \xC2\xB7  Enter to Paste (Ctrl+V) or Clear",
                         s->iot_cfg.ha_url[0] ? s->iot_cfg.ha_url : "(not set)");
            } else if (opt->id == WOID_IOT_HA_TOKEN) {
                snprintf(sp, sizeof(sp), "Home Assistant Token: %s  \xC2\xB7  Enter to Paste (Ctrl+V) or Clear",
                         s->iot_cfg.ha_token[0] ? "Configured (0600 masked)" : "Not set");
            } else if (opt->id == WOID_IOT_DEVICES) {
                if (s->iot_cfg.device_count > 0u) {
                    int di = iclamp(s->iot_dev_idx, 0, (int)s->iot_cfg.device_count - 1);
                    const RosieIotDevice *dv = &s->iot_cfg.devices[di];
                    snprintf(sp, sizeof(sp), "%.40s  \xC2\xB7  %s  \xC2\xB7  Room: %.32s  \xC2\xB7  %.64s",
                             dv->name[0] ? dv->name : dv->id,
                             rosie_iot_dev_kind_name(dv->kind),
                             dv->room[0] ? dv->room : "default",
                             dv->ha_entity_id[0] ? dv->ha_entity_id : (dv->mqtt_cmd_topic[0] ? dv->mqtt_cmd_topic : dv->id));
                } else {
                    rosie_strlcpy(sp, "0 devices synced  \xC2\xB7  Use Discover to auto-sync HA & MQTT", sizeof(sp));
                }
            } else {
                snprintf(sp, sizeof(sp), "MQTT: %s  \xC2\xB7  Home Asst: %s  \xC2\xB7  %zu device(s)",
                         s->iot_cfg.mqtt_enabled ? "On" : "Off",
                         s->iot_cfg.ha_enabled ? "On" : "Off",
                         s->iot_cfg.device_count);
            }
            rosie_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 15.5f, 600, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->uses_mic_meter) {
            double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
            bool speech = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
            char mline[64];
            snprintf(mline, sizeof(mline), "%.0f dB  \xC2\xB7  %s", live_db, speech ? "Speech" : "Gated");
            rosie_gpu_draw_text(s->gpu, mline, opt_cx, prev_y, 0, 17.0f, 600, 1.0f, 0.0f,
                                speech ? (float)ac.r : 0.84f, speech ? (float)ac.g : 0.89f, speech ? (float)ac.b : 0.93f, ea, true);
        } else {
            rosie_gpu_draw_text(s->gpu, opt->label, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        }
    }

    /* 5. Single Frosted Smoked-Obsidian Glass Pill + GPU Gaussian Drop Shadow */
    rosie_gpu_draw_frosted_pill(s->gpu, px0, py0, pill_w, pill_h, ep);

    /* 5-ENROLL. Live 5s Voice Enrollment progress bar inside pill */
    if (s->enroll_active) {
        rosie_mutex_lock(&s->enroll_mu);
        double frac = dclamp((double)s->enroll_len / (double)SET_ENROLL_MAX_SAMPLES, 0.0, 1.0);
        rosie_mutex_unlock(&s->enroll_mu);
        rosie_gpu_draw_text(s->gpu, "Enrolling Voice", px0 + 20.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f,
                            0.96f, 0.98f, 1.0f, ep, false);
        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%d%%", iclamp((int)lrint(frac * 100.0), 0, 100));
        rosie_gpu_draw_text(s->gpu, pbuf, px0 + pill_w - 20.0f, pill_cy, +1, 14.5f, 700, 1.0f, 0.0f,
                            (float)ac.r, (float)ac.g, (float)ac.b, ep, false);
        float tx0 = px0 + 148.0f, tw = fmaxf(80.0f, pill_w - 224.0f);
        rosie_gpu_fill_rrect(s->gpu, tx0, pill_cy - 3.0f, tw, 6.0f, 3.0f, 1.0f, 1.0f, 1.0f, 0.14f * ep);
        rosie_gpu_fill_rrect_3color_grad(s->gpu, tx0, pill_cy - 3.0f, tw, fmaxf(6.0f, tw * (float)frac), 6.0f, 3.0f, cols, ep);
    }

    /* 5-HUB. Hub Home 5 Pillars inside pill: Chat · Meeting · Vault · Profiles · Settings */
    if (hub_a > 0.01f && !s->enroll_active) {
        double rail_hi = 1.0 - 0.28 * (double)hfoc;
        double lens    = s->hub_pillar_lens.value;
        double dock_k  = 1.0 - 0.35 * (double)hfoc;
        double scs[ROSIE_HUB_PILLAR_COUNT], mags[ROSIE_HUB_PILLAR_COUNT], vis_w[ROSIE_HUB_PILLAR_COUNT], sum_w = 0.0;

        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            double delta = (double)i - lens;
            mags[i]  = exp(-delta * delta * 1.15);
            scs[i]   = 0.88 + (0.16 + 0.12 * dock_k) * mags[i];
            vis_w[i] = s->hub_base_w[i] * scs[i];
            sum_w   += vis_w[i];
        }
        double pad_x = 28.0;
        double gap   = ((double)pill_w - pad_x * 2.0 - sum_w) / (double)(ROSIE_HUB_PILLAR_COUNT - 1);
        if (gap < 12.0) { gap = 12.0; pad_x = ((double)pill_w - (sum_w + gap * (double)(ROSIE_HUB_PILLAR_COUNT - 1))) * 0.5; }
        double cur_x = (double)px0 + pad_x;
        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            s->hub_slot_cx[i] = cur_x + vis_w[i] * 0.5;
            cur_x += vis_w[i] + gap;
        }

        rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            double gw = dclamp(s->hub_pillar_glow[i].value, 0.0, 1.0);
            if (gw <= 0.01) continue;
            float ga    = (float)(gw * rail_hi * (double)hub_a);
            float gw_rx = (float)fmax(38.0, vis_w[i] * 0.65 + 14.0);
            rosie_gpu_draw_aura(s->gpu, (float)s->hub_slot_cx[i], py0 + pill_h + 2.0f, gw_rx + 14.0f, 26.0f, cols[0], ga * 0.95f);
            rosie_gpu_draw_aura(s->gpu, (float)s->hub_slot_cx[i], py0 + pill_h + 2.0f, gw_rx * 0.72f, 15.0f, ac,      ga * 1.05f);
        }
        rosie_gpu_pop_pill_clip(s->gpu);

        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
            const RosieHubPillarMeta *pm = rosie_hub_pillar_meta((RosieHubPillar)i);
            double gw = dclamp(s->hub_pillar_glow[i].value, 0.0, 1.0);
            float a   = (float)((0.40 + 0.60 * gw) * rail_hi * (double)hub_a);
            rosie_gpu_draw_text(s->gpu, pm ? pm->label : "", (float)s->hub_slot_cx[i],
                                pill_cy - (float)(1.4 * mags[i] * dock_k), 0, 16.0f, 600,
                                (float)scs[i], 0.0f,
                                (float)(0.88 + 0.12 * gw), (float)(0.91 + 0.09 * gw), (float)(0.95 + 0.05 * gw), a, false);
        }
    }

    /* 5A. Browse Rail inside pill: active scope categories + silky Dock wave + clipped bottom glow! */
    if (br > 0.01f && !s->enroll_active) {
        int s0 = scope_start(s);
        int sc = scope_count(s);
        double rail_hi = 1.0 - 0.30 * (double)foc;
        double lens    = s->cat_lens.value;
        double dock_k  = 1.0 - 0.35 * (double)foc;
        double scs[SET_CAT_COUNT], mags[SET_CAT_COUNT], vis_w[SET_CAT_COUNT], sum_w = 0.0;

        for (int k = 0; k < sc; k++) {
            int i = s0 + k;
            double delta = (double)k - lens;
            mags[k]  = exp(-delta * delta * 1.15);
            scs[k]   = 0.88 + (0.16 + 0.12 * dock_k) * mags[k];
            vis_w[k] = s->cat_base_w[i] * scs[k];
            sum_w   += vis_w[k];
        }
        double pad_x = 24.0;
        double gap   = (sc > 1) ? (((double)pill_w - pad_x * 2.0 - sum_w) / (double)(sc - 1)) : 0.0;
        if (gap < 10.0) { gap = 10.0; pad_x = ((double)pill_w - (sum_w + gap * (double)(sc - 1))) * 0.5; }
        double cur_x = (double)px0 + pad_x;
        for (int k = 0; k < sc; k++) {
            int i = s0 + k;
            s->cat_slot_cx[i] = cur_x + vis_w[k] * 0.5;
            cur_x += vis_w[k] + gap;
        }

        rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
        for (int k = 0; k < sc; k++) {
            int i = s0 + k;
            double gw = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            if (gw <= 0.01) continue;
            float ga    = (float)(gw * rail_hi * (double)br);
            float gw_rx = (float)fmax(34.0, vis_w[k] * 0.62 + 12.0);
            rosie_gpu_draw_aura(s->gpu, (float)s->cat_slot_cx[i], py0 + pill_h + 2.0f, gw_rx + 14.0f, 26.0f, cols[0], ga * 0.95f);
            rosie_gpu_draw_aura(s->gpu, (float)s->cat_slot_cx[i], py0 + pill_h + 2.0f, gw_rx * 0.72f, 15.0f, ac,      ga * 1.05f);
        }
        rosie_gpu_pop_pill_clip(s->gpu);

        for (int k = 0; k < sc; k++) {
            int i = s0 + k;
            double gw = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            float a   = (float)((0.38 + 0.62 * gw) * rail_hi * (double)br);
            rosie_gpu_draw_text(s->gpu, kCats[i].name, (float)s->cat_slot_cx[i],
                                pill_cy - (float)(1.4 * mags[k] * dock_k), 0, 16.0f, 600,
                                (float)scs[k], 0.0f,
                                (float)(0.88 + 0.12 * gw), (float)(0.91 + 0.09 * gw), (float)(0.95 + 0.05 * gw), a, false);
        }
    }

    /* 5B. Edit Mode inside morphed pill */
    if (ea > 0.01f && !s->enroll_active) {
        float st = (float)dclamp(s->custom_studio_spring.value, 0.0, 1.0);
        if (st > 0.01f && opt->id == WOID_THEME) {
            float sa = ea * st;
            int si = iclamp(s->custom_stop, 0, 2);
            int ch = iclamp(s->custom_row, 0, 2);
            bool pill_active = (s->custom_row < 3);
            float dim = pill_active ? 1.0f : 0.52f;
            RosieGlowRgb cur_rgb = rosie_gpu_hsl_to_rgb(s->custom_h[si], s->custom_s[si], s->custom_l[si]);
            char hex_buf[16];
            rgb_to_hex(cur_rgb, hex_buf);
            for (int k = 1; k < 7; k++) if (hex_buf[k] >= 'a' && hex_buf[k] <= 'f') hex_buf[k] = (char)(hex_buf[k] - 'a' + 'A');

            for (int r = 0; r < 3; r++) {
                float dy = pill_cy + ((float)r - 1.0f) * 6.5f;
                bool active_r = (pill_active && s->custom_row == r);
                rosie_gpu_fill_circle(s->gpu, px0 + 18.0f, dy, active_r ? 2.4f : 1.5f,
                                      active_r ? (float)(cur_rgb.r * 0.4 + 0.6) : 0.78f,
                                      active_r ? (float)(cur_rgb.g * 0.4 + 0.6) : 0.84f,
                                      active_r ? (float)(cur_rgb.b * 0.4 + 0.6) : 0.90f,
                                      (active_r ? 0.95f : 0.30f) * sa);
            }
            rosie_gpu_draw_text(s->gpu, kChanLabels[ch], px0 + 30.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f,
                                0.96f, 0.98f, 1.0f, sa * dim, false);
            rosie_gpu_draw_text(s->gpu, hex_buf, px0 + pill_w - 18.0f, pill_cy, +1, 13.5f, 700, 1.0f, 0.0f,
                                (float)(cur_rgb.r * 0.45 + 0.55), (float)(cur_rgb.g * 0.45 + 0.55), (float)(cur_rgb.b * 0.45 + 0.55),
                                sa * (0.75f + 0.25f * dim), false);

            float tx0 = px0 + 84.0f, tw = fmaxf(100.0f, pill_w - 178.0f);
            rosie_gpu_fill_rrect_hsl_bar(s->gpu, tx0, pill_cy - 3.5f, tw, 7.0f, 3.5f,
                                         ch, s->custom_h[si], s->custom_s[si], s->custom_l[si], sa * dim);
            float frac = (ch == 0) ? (float)dclamp(s->custom_h[si] / 360.0, 0.0, 1.0)
                       : ((ch == 1) ? (float)dclamp(s->custom_s[si], 0.0, 1.0)
                                    : (float)dclamp((s->custom_l[si] - 0.20) / 0.65, 0.0, 1.0));
            float thumb_x = tx0 + tw * frac;
            rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            rosie_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 20.0f, 16.0f, cur_rgb, sa * (0.65f + 0.35f * dim));
            rosie_gpu_pop_pill_clip(s->gpu);
            rosie_gpu_fill_circle(s->gpu, thumb_x, pill_cy, pill_active ? 6.8f : 5.4f,
                                  (float)cur_rgb.r, (float)cur_rgb.g, (float)cur_rgb.b, sa);
            rosie_gpu_stroke_circle(s->gpu, thumb_x, pill_cy, pill_active ? 6.8f : 5.4f, 2.0f,
                                    1.0f, 1.0f, 1.0f, (pill_active ? 0.96f : 0.60f) * sa);
        }

        float ea_std = ea * ((opt->id == WOID_THEME) ? (1.0f - st) : 1.0f);
        if (ea_std > 0.01f && opt->kind == WOPT_SLIDER) {
            double v    = opt_get_value(s, opt->id);
            float frac  = (float)dclamp((v - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
            char vbuf[48];
            opt_format_value(s, opt, vbuf, sizeof(vbuf));

            rosie_gpu_draw_text(s->gpu, opt->label, px0 + 20.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f, 0.96f, 0.98f, 1.0f, ea_std, false);
            rosie_gpu_draw_text(s->gpu, vbuf, px0 + pill_w - 20.0f, pill_cy, +1, 14.5f, 700, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea_std, false);

            float tx0 = px0 + 128.0f, tw = fmaxf(90.0f, pill_w - 216.0f);
            rosie_gpu_fill_rrect(s->gpu, tx0, pill_cy - 2.5f, tw, 5.0f, 2.5f, 1.0f, 1.0f, 1.0f, 0.14f * ea_std);

            if (opt->uses_mic_meter) {
                double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
                float live_f = (float)dclamp((live_db - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
                bool above_g = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
                if (live_f > 0.01f) {
                    rosie_gpu_fill_rrect(s->gpu, tx0, pill_cy - 3.0f, tw * live_f, 6.0f, 3.0f,
                                         above_g ? (float)ac.r : 0.64f, above_g ? (float)ac.g : 0.72f, above_g ? (float)ac.b : 0.80f,
                                         (above_g ? 0.92f : 0.44f) * ea_std);
                }
            } else {
                rosie_gpu_fill_rrect_3color_grad(s->gpu, tx0, pill_cy - 2.5f, tw, fmaxf(5.0f, tw * frac), 5.0f, 2.5f, cols, ea_std);
            }
            float thumb_x = tx0 + tw * frac;
            rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            rosie_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 18.0f, 14.0f, ac, ea_std);
            rosie_gpu_pop_pill_clip(s->gpu);
            rosie_gpu_fill_circle(s->gpu, thumb_x, pill_cy, 5.5f, 0.99f, 0.99f, 1.0f, ea_std);

        } else if (ea_std > 0.01f && opt->id == WOID_POSITION) {
            rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            rosie_gpu_draw_aura(s->gpu, pill_cx, py0 + pill_h + 2.0f, 56.0f, 26.0f, cols[0], ea_std * 0.90f);
            rosie_gpu_draw_aura(s->gpu, pill_cx, py0 + pill_h + 2.0f, 32.0f, 15.0f, ac,      ea_std * 1.00f);
            rosie_gpu_pop_pill_clip(s->gpu);
            rosie_gpu_draw_text(s->gpu, kPosLabels[iclamp((int)pos, 0, 6)], pill_cx, pill_cy, 0, 16.0f, 700, 1.0f, 0.0f,
                                0.98f, 0.99f, 1.0f, ea_std, false);

        } else if (ea_std > 0.01f && opt->id == WOID_CAPTIONS) {
            int cr_i = iclamp(s->cap_row, 0, 3);
            for (int r = 0; r < 4; r++) {
                float dy = pill_cy + ((float)r - 1.5f) * 5.2f;
                bool active_r = (r == cr_i);
                rosie_gpu_fill_circle(s->gpu, px0 + 18.0f, dy, active_r ? 2.2f : 1.3f,
                                      active_r ? (float)(ac.r * 0.4 + 0.6) : 0.78f,
                                      active_r ? (float)(ac.g * 0.4 + 0.6) : 0.84f,
                                      active_r ? (float)(ac.b * 0.4 + 0.6) : 0.90f,
                                      (active_r ? 0.96f : 0.30f) * ea_std);
            }
            rosie_gpu_draw_text(s->gpu, kCapRowLabels[cr_i], px0 + 30.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f,
                                0.96f, 0.98f, 1.0f, ea_std, false);

            char vbuf[32];
            int expr_m = s->cfg ? iclamp((int)s->cfg->preview_expressive, 0, 2) : 0;
            double min_px = s->cfg ? s->cfg->preview_expr_min_px : 16.0;
            double max_px = s->cfg ? s->cfg->preview_expr_max_px : 29.0;
            double curve  = s->cfg ? s->cfg->preview_expr_curve  : 1.0;
            if (cr_i == 0)      snprintf(vbuf, sizeof(vbuf), "%s", kCapLabels[expr_m]);
            else if (cr_i == 1) snprintf(vbuf, sizeof(vbuf), "%.0f px", min_px);
            else if (cr_i == 2) snprintf(vbuf, sizeof(vbuf), "%.0f px", max_px);
            else                snprintf(vbuf, sizeof(vbuf), "%.1f\xC3\x97", curve);
            rosie_gpu_draw_text(s->gpu, vbuf, px0 + pill_w - 18.0f, pill_cy, +1, 14.5f, 700, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea_std, false);

            float tx0 = px0 + 92.0f, tw = fmaxf(90.0f, pill_w - 184.0f);
            if (cr_i == 0) {
                rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
                for (int i = 0; i < 3; i++) {
                    float ix = tx0 + ((float)i + 0.5f) * (tw / 3.0f);
                    if (i == expr_m) rosie_gpu_draw_aura(s->gpu, ix, pill_cy, 34.0f, 14.0f, ac, ea_std * 0.90f);
                }
                rosie_gpu_pop_pill_clip(s->gpu);
                for (int i = 0; i < 3; i++) {
                    float ix = tx0 + ((float)i + 0.5f) * (tw / 3.0f);
                    bool sel = (i == expr_m);
                    rosie_gpu_draw_text(s->gpu, kCapLabels[i], ix, pill_cy, 0, 14.5f, sel ? 700 : 500,
                                        sel ? 1.02f : 0.90f, 0.0f,
                                        sel ? (float)(0.85 + 0.15 * ac.r) : 0.78f,
                                        sel ? (float)(0.90 + 0.10 * ac.g) : 0.83f,
                                        sel ? (float)(0.95 + 0.05 * ac.b) : 0.88f,
                                        ea_std * (sel ? 1.0f : 0.52f), false);
                }
            } else {
                float frac = (cr_i == 1)
                    ? (float)dclamp((min_px - 10.0) / 14.0, 0.0, 1.0)
                    : ((cr_i == 2)
                        ? (float)dclamp((max_px - 18.0) / 28.0, 0.0, 1.0)
                        : (float)dclamp((curve  - 0.4)  / 1.6,  0.0, 1.0));
                rosie_gpu_fill_rrect(s->gpu, tx0, pill_cy - 2.5f, tw, 5.0f, 2.5f, 1.0f, 1.0f, 1.0f, 0.14f * ea_std);
                rosie_gpu_fill_rrect_3color_grad(s->gpu, tx0, pill_cy - 2.5f, tw, fmaxf(5.0f, tw * frac), 5.0f, 2.5f, cols, ea_std);
                float thumb_x = tx0 + tw * frac;
                rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
                rosie_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 18.0f, 14.0f, ac, ea_std);
                rosie_gpu_pop_pill_clip(s->gpu);
                rosie_gpu_fill_circle(s->gpu, thumb_x, pill_cy, 5.5f, 0.99f, 0.99f, 1.0f, ea_std);
            }

        } else if (ea_std > 0.01f) {
            int n = opt_choice_count(s, opt->id);
            double cur = s->choice_spring.value;
            rosie_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            rosie_gpu_draw_aura(s->gpu, pill_cx, pill_cy, 56.0f, 17.0f, ac, ea_std);
            rosie_gpu_pop_pill_clip(s->gpu);

            for (int i = 0; i < n; i++) {
                double rel = (double)i - cur;
                double d   = fabs(rel);
                if (d > 2.4) continue;
                float cx = pill_cx + (float)(rel * SET_CHOICE_SPACING);
                if (cx < px0 + 26.0f || cx > px0 + pill_w - 26.0f) continue;
                float edge_fade = (float)dclamp(fmin((double)(cx - (px0 + 18.0f)), (double)((px0 + pill_w - 18.0f) - cx)) / 40.0, 0.0, 1.0);
                double focus_w  = exp(-d * d * 2.2);
                float sc        = (float)(0.84 + 0.16 * focus_w);
                float blur_sig  = (float)dclamp((d - 0.68) / 1.15, 0.0, 1.0) * 1.9f;
                float fade      = (float)exp(-d * 0.42) * edge_fade * ea_std;
                char clbl[64];
                opt_choice_label(s, opt->id, i, clbl, sizeof(clbl));
                rosie_gpu_draw_text(s->gpu, clbl, cx, pill_cy, 0, 16.0f, 600, sc, blur_sig,
                                    (float)(0.88 + (ac.r - 0.88) * focus_w),
                                    (float)(0.92 + (ac.g - 0.92) * focus_w),
                                    (float)(0.96 + (ac.b - 0.96) * focus_w), fade, false);
            }
        }
    }

    rosie_gpu_end_frame(s->gpu, false);
}

/* ---------- Window Positioning, Tick, Input & Modeless Lifecycle ---------- */

static void settings_reposition(WinSettings *s) {
    if (!s || !s->hwnd) return;
    RECT wa;
    float dpi = 1.0f;
    rosie_win_get_monitor_work_area(s->hwnd, &wa, &dpi);
    int mw = wa.right - wa.left, mh = wa.bottom - wa.top;
    int lmw = (int)floorf((float)mw / dpi);
    s->logical_w = (lmw < SET_SURF_W && lmw >= 560) ? lmw : SET_SURF_W;
    s->logical_h = SET_SURF_H;
    int pw = (int)ceilf((float)s->logical_w * dpi);
    int ph = (int)ceilf((float)s->logical_h * dpi);

    RosiePosition pos = s->cfg ? s->cfg->position : ROSIE_POS_BOTTOM_CENTER;
    int wx = (pos == ROSIE_POS_BOTTOM_LEFT || pos == ROSIE_POS_TOP_LEFT) ? wa.left
           : ((pos == ROSIE_POS_BOTTOM_RIGHT || pos == ROSIE_POS_TOP_RIGHT) ? (wa.right - pw) : (wa.left + (mw - pw) / 2));
    int wy = (pos == ROSIE_POS_TOP_CENTER || pos == ROSIE_POS_TOP_LEFT || pos == ROSIE_POS_TOP_RIGHT) ? wa.top
           : ((pos == ROSIE_POS_CENTER) ? (wa.top + (mh - ph) / 2) : (wa.bottom - ph));

    SetWindowPos(s->hwnd, HWND_TOPMOST, wx, wy, pw, ph, SWP_NOACTIVATE);
    if (s->gpu) rosie_gpu_resize(s->gpu, s->logical_w, s->logical_h);
}

static void settings_finish_destroy(WinSettings *s) {
    if (!s) return;
    if (g_settings == s) g_settings = NULL;
    s->closing = true;
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);

    /* Stop WASAPI capture before freeing enroll buffer or joining workers. */
    rosie_mutex_lock(&s->enroll_mu);
    s->enroll_active = false;
    rosie_mutex_unlock(&s->enroll_mu);
    if (s->mic_stream) { rosie_win_audio_stop(s->mic_stream); s->mic_stream = NULL; }

    /* Stop & join single tracked background I/O worker cleanly (zero detached threads). */
    rosie_mutex_lock(&s->probe_mu);
    s->io_stop = true;
    rosie_mutex_unlock(&s->probe_mu);
    if (s->io_event) SetEvent(s->io_event);
    join_thread(&s->io_thread);
    if (s->io_event) { CloseHandle(s->io_event); s->io_event = NULL; }

    /* Join every remaining worker that holds `s`. */
    join_thread(&s->probe_thread);
    join_thread(&s->models_thread);

    /* Securely wipe all credentials & clipboard secrets before releasing memory. */
    rosie_iot_config_clear(&s->iot_cfg);
    rosie_iot_config_clear(&s->io_iot_out);
    rosie_iot_config_clear(&s->io_iot_to_save);
    rosie_secure_zero(s->pending_clip_secret, sizeof(s->pending_clip_secret));
    rosie_spk_vault_clear(&s->spk_vault);
    rosie_spk_vault_clear(&s->io_vault_out);
    rosie_spk_vault_clear(&s->io_vault_to_save);
    free(s->enroll_pcm);
    free(s->io_enroll_pcm);

    HWND prev_fg = s->prev_fg;
    RosieWinSettingsChangedFn on_changed = s->on_changed;
    void *on_changed_ud = s->on_changed_ud;
    const RosieConfig *cfg = s->cfg;

    rosie_gpu_destroy(s->gpu);
    s->gpu = NULL;
    if (s->hwnd) {
        SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(s->hwnd);
        s->hwnd = NULL;
    }
    rosie_mutex_destroy(&s->enroll_mu);
    rosie_mutex_destroy(&s->probe_mu);
    free(s);
    if (prev_fg && IsWindow(prev_fg)) SetForegroundWindow(prev_fg);
    if (on_changed) on_changed(cfg, on_changed_ud);
}

static void settings_begin_close(WinSettings *s) {
    if (!s || s->closing) return;
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    if (s->enroll_active) win_finish_enroll(s, true);
    s->closing       = true;
    s->custom_studio = false;
    s->editing       = false;
    sync_mic_meter(s);
}

static void settings_move_position_2d(WinSettings *s, int dx, int dy) {
    if (!s || !s->cfg || s->hub_nav.screen != ROSIE_HUB_SCREEN_SETTINGS ||
        !s->editing || s->enroll_active || current_opt(s)->id != WOID_POSITION) {
        return;
    }
    RosiePosition cur = s->cfg->position, nxt = cur;
    if (dx < 0) {
        if      (cur == ROSIE_POS_BOTTOM_RIGHT)  nxt = ROSIE_POS_BOTTOM_CENTER;
        else if (cur == ROSIE_POS_BOTTOM_CENTER) nxt = ROSIE_POS_BOTTOM_LEFT;
        else if (cur == ROSIE_POS_TOP_RIGHT)     nxt = ROSIE_POS_TOP_CENTER;
        else if (cur == ROSIE_POS_TOP_CENTER)    nxt = ROSIE_POS_TOP_LEFT;
    } else if (dx > 0) {
        if      (cur == ROSIE_POS_BOTTOM_LEFT)   nxt = ROSIE_POS_BOTTOM_CENTER;
        else if (cur == ROSIE_POS_BOTTOM_CENTER) nxt = ROSIE_POS_BOTTOM_RIGHT;
        else if (cur == ROSIE_POS_TOP_LEFT)      nxt = ROSIE_POS_TOP_CENTER;
        else if (cur == ROSIE_POS_TOP_CENTER)    nxt = ROSIE_POS_TOP_RIGHT;
    } else if (dy < 0) {
        if      (cur == ROSIE_POS_BOTTOM_LEFT)   nxt = ROSIE_POS_TOP_LEFT;
        else if (cur == ROSIE_POS_BOTTOM_RIGHT)  nxt = ROSIE_POS_TOP_RIGHT;
        else if (cur == ROSIE_POS_BOTTOM_CENTER) nxt = ROSIE_POS_CENTER;
        else if (cur == ROSIE_POS_CENTER)        nxt = ROSIE_POS_TOP_CENTER;
    } else if (dy > 0) {
        if      (cur == ROSIE_POS_TOP_LEFT)      nxt = ROSIE_POS_BOTTOM_LEFT;
        else if (cur == ROSIE_POS_TOP_RIGHT)     nxt = ROSIE_POS_BOTTOM_RIGHT;
        else if (cur == ROSIE_POS_TOP_CENTER)    nxt = ROSIE_POS_CENTER;
        else if (cur == ROSIE_POS_CENTER)        nxt = ROSIE_POS_BOTTOM_CENTER;
    }
    if (nxt != cur) settings_save_and_apply(s, current_opt(s), (double)nxt);
}

static void settings_switch_category(WinSettings *s, int next_idx, int dir) {
    int s0 = scope_start(s), sc = scope_count(s);
    next_idx = iclamp(next_idx, s0, s0 + sc - 1);
    if (next_idx == s->cat_idx) return;
    s->prof_rm_armed = false;
    s->prev_cat_idx = s->cat_idx;
    s->prev_opt_val = s->opt_spring.value;
    s->cat_swap_dir = (dir >= 0) ? +1 : -1;
    s->cat_idx      = next_idx;
    if (s->hub_nav.settings_system_tab) s->last_sys_cat   = next_idx;
    else                                s->last_rosie_cat = next_idx;
    s->pill_kick.velocity += 110.0;
    rosie_spring_reset(&s->opt_spring, (double)s->opt_idx[s->cat_idx]);
    rosie_spring_reset(&s->cat_swap_spring, 0.0);
}

static void settings_step_scope_category(WinSettings *s, int dir) {
    int s0 = scope_start(s), sc = scope_count(s);
    int rel = ((s->cat_idx - s0) + dir + sc) % sc;
    settings_switch_category(s, s0 + rel, dir);
}

static void custom_studio_step_channel(WinSettings *s, int dir, bool fine) {
    int si = iclamp(s->custom_stop, 0, 2);
    if (s->custom_row == 3) { s->custom_stop = (si + dir + 3) % 3; return; }
    if (s->custom_row == 0)      s->custom_h[si] = fmod(s->custom_h[si] + (double)dir * (fine ? 1.5 : 6.0) + 360.0, 360.0);
    else if (s->custom_row == 1) s->custom_s[si] = dclamp(s->custom_s[si] + (double)dir * (fine ? 0.01 : 0.04), 0.0, 1.0);
    else                         s->custom_l[si] = dclamp(s->custom_l[si] + (double)dir * (fine ? 0.01 : 0.03), 0.20, 0.85);
    custom_theme_sync_cfg(s);
    s->custom_dirty   = true;
    s->custom_save_at = s->anim_time + 0.18;
}

static void win_drain_io_results(WinSettings *s) {
    char clip_secret[128] = "";
    char clip_toast[128]  = "";
    bool do_clip          = false;
    char open_dir[512]    = "";
    char open_dir_toast[128] = "";
    bool do_open_dir      = false;
    char open_file[512]   = "";
    char open_file_toast[128] = "";
    bool do_open_file     = false;
    char toast[192]       = "";
    bool has_toast        = false;

    rosie_mutex_lock(&s->probe_mu);
    if (s->io_local_ip_dirty) {
        rosie_strlcpy(s->cached_local_ip, s->io_local_ip_out, sizeof(s->cached_local_ip));
        s->io_local_ip_dirty = false;
    }
    if (s->io_status_dirty) {
        s->hub_status = s->io_status_out;
        rosie_hub_nav_set_meeting_active(&s->hub_nav, s->hub_status.meeting_active);
        s->io_status_dirty = false;
    }
    if (s->io_vault_dirty) {
        rosie_spk_vault_copy(&s->spk_vault, &s->io_vault_out);
        s->io_vault_dirty = false;
        if (s->spk_vault.count == 0u) s->prof_idx = 0;
        else if (s->prof_idx >= (int)s->spk_vault.count) s->prof_idx = (int)s->spk_vault.count - 1;
    }
    if (s->io_iot_dirty) {
        rosie_iot_config_clear(&s->iot_cfg);
        s->iot_cfg = s->io_iot_out;
        rosie_iot_config_clear(&s->io_iot_out);
        s->io_iot_dirty = false;
        if (s->iot_cfg.device_count == 0u) s->iot_dev_idx = 0;
        else if (s->iot_dev_idx >= (int)s->iot_cfg.device_count) s->iot_dev_idx = (int)s->iot_cfg.device_count - 1;
    }
    if (s->io_toast_dirty) {
        rosie_strlcpy(toast, s->io_toast_out, sizeof(toast));
        s->io_toast_dirty = false;
        has_toast = true;
    }
    if (s->pending_clip_ready) {
        rosie_strlcpy(clip_secret, s->pending_clip_secret, sizeof(clip_secret));
        rosie_strlcpy(clip_toast, s->pending_clip_toast, sizeof(clip_toast));
        rosie_secure_zero(s->pending_clip_secret, sizeof(s->pending_clip_secret));
        s->pending_clip_ready = false;
        do_clip = true;
    }
    if (s->pending_open_dir_ready) {
        rosie_strlcpy(open_dir, s->pending_open_dir, sizeof(open_dir));
        rosie_strlcpy(open_dir_toast, s->pending_open_dir_toast, sizeof(open_dir_toast));
        s->pending_open_dir_ready = false;
        do_open_dir = true;
    }
    if (s->pending_open_file_ready) {
        rosie_strlcpy(open_file, s->pending_open_file, sizeof(open_file));
        rosie_strlcpy(open_file_toast, s->pending_open_file_toast, sizeof(open_file_toast));
        s->pending_open_file_ready = false;
        do_open_file = true;
    }
    rosie_mutex_unlock(&s->probe_mu);

    if (has_toast && toast[0]) win_set_toast(s, toast);
    if (do_clip) {
        bool ok = win_copy_secret_utf8(s->hwnd, clip_secret);
        rosie_secure_zero(clip_secret, sizeof(clip_secret));
        win_set_toast(s, ok ? clip_toast : "Could not access clipboard");
    }
    if (do_open_dir) {
        bool ok = win_path_is_safe_local(open_dir) && rosie_os_open_folder(open_dir);
        if (ok) {
            win_set_toast(s, open_dir_toast);
            settings_begin_close(s);
        } else {
            win_set_toast(s, "Could not open local vault directory");
        }
    }
    if (do_open_file) {
        bool ok = win_open_local_file(open_file);
        if (ok) {
            win_set_toast(s, open_file_toast);
            settings_begin_close(s);
        } else {
            win_set_toast(s, "Could not open local config file");
        }
    }
}

bool rosie_win_settings_tick(void) {
    WinSettings *s = g_settings;
    if (!s) return false;

    int64_t now = rosie_time_monotonic_us();
    double dt = dclamp((double)(now - s->last_tick_us) / 1000000.0, 0.001, 0.05);
    s->last_tick_us = now;
    s->anim_time   += dt;

    win_drain_io_results(s);

    if (s->enroll_active) {
        rosie_mutex_lock(&s->enroll_mu);
        size_t elen = s->enroll_len;
        rosie_mutex_unlock(&s->enroll_mu);
        if (elen >= (size_t)(ROSIE_WIN_SAMPLE_RATE * 48 / 10) || (s->anim_time - s->enroll_start_t) >= 5.2) {
            win_finish_enroll(s, false);
        }
    }

    if (s->custom_dirty && s->anim_time >= s->custom_save_at) custom_theme_flush_save(s);
    if (s->cap_dirty && s->anim_time >= s->cap_save_at) cap_tuner_flush_save(s);

    bool in_settings = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS);
    const WinSettingOpt *opt = current_opt(s);
    double target_pw = SET_PILL_HUB_W;
    if (s->enroll_active) {
        target_pw = SET_PILL_STUDIO_W;
    } else if (in_settings) {
        target_pw = s->hub_nav.settings_system_tab ? SET_PILL_SYS_BROWSE_W : SET_PILL_BROWSE_W;
        if (s->editing) {
            if (s->custom_studio)              target_pw = SET_PILL_STUDIO_W;
            else if (opt->id == WOID_CAPTIONS) target_pw = SET_PILL_STUDIO_W;
            else if (opt->id == WOID_POSITION) target_pw = SET_PILL_POS_W;
            else if (opt->kind == WOPT_SLIDER) target_pw = SET_PILL_SLIDER_W;
            else                               target_pw = SET_PILL_CHOICE_W;
        }
    }

    rosie_spring_step(&s->enter_spring, s->closing ? 0.0 : 1.0, dt);
    if (s->closing && s->enter_spring.value <= 0.008) {
        settings_finish_destroy(s);
        return false;
    }

    rosie_spring_step(&s->hub_spring, in_settings ? 1.0 : 0.0, dt);
    for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
        rosie_spring_step(&s->hub_pillar_glow[i], (i == (int)s->hub_nav.selected_pillar) ? 1.0 : 0.0, dt);
    }
    rosie_spring_step(&s->hub_pillar_lens,  (double)s->hub_nav.selected_pillar, dt);
    rosie_spring_step(&s->hub_focus_spring, s->hub_focus_rail ? 0.0 : 1.0, dt);
    rosie_spring_step(&s->hub_act_spring,   (double)s->hub_nav.selected_action, dt);
    rosie_spring_step(&s->hub_swap_spring,  1.0, dt);

    int s0 = scope_start(s);
    for (int i = 0; i < SET_CAT_COUNT; i++) rosie_spring_step(&s->cat_glow[i], (i == s->cat_idx) ? 1.0 : 0.0, dt);
    rosie_spring_step(&s->cat_lens,             (double)(s->cat_idx - s0), dt);
    rosie_spring_step(&s->pill_kick,            0.0, dt);
    rosie_spring_step(&s->cat_swap_spring,      1.0, dt);
    rosie_spring_step(&s->focus_spring,         s->focus_rail ? 0.0 : 1.0, dt);
    rosie_spring_step(&s->opt_spring,           (double)s->opt_idx[s->cat_idx], dt);
    rosie_spring_step(&s->edit_spring,          (in_settings && s->editing) ? 1.0 : 0.0, dt);
    rosie_spring_step(&s->custom_studio_spring, (in_settings && s->editing && s->custom_studio) ? 1.0 : 0.0, dt);
    rosie_spring_step(&s->custom_stop_lens,     (double)s->custom_stop, dt);
    rosie_spring_step(&s->pill_w_spring,        target_pw, dt);
    rosie_spring_step(&s->choice_spring,        opt_get_value(s, opt->id), dt);

    if (s->mic_stream) {
        double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
        double gate = s->cfg ? s->cfg->audio_noise_gate_db : -32.0;
        double ceil_db = s->cfg ? s->cfg->audio_ceiling_db : -8.0;
        double norm = dclamp((live_db - gate) / fmax(10.0, ceil_db - gate), 0.0, 1.0);
        rosie_spring_step(&s->meter_spring, norm, dt);
        s->voice_bar_accum += dt;
        if (s->voice_bar_accum >= 0.032) {
            s->voice_bar_accum = 0.0;
            memmove(&s->voice_bars[0], &s->voice_bars[1], (SET_VOICE_BARS - 1) * sizeof(double));
            s->voice_bars[SET_VOICE_BARS - 1] = dclamp(s->meter_spring.value, 0.0, 1.0);
        }
    } else {
        rosie_spring_step(&s->meter_spring, 0.0, dt);
    }

    settings_render_frame(s);
    return true;
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinSettings *s = (WinSettings *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!s) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_DPICHANGED:
            settings_reposition(s);
            return 0;

        case WM_KEYDOWN: {
            if (s->closing) return 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;

            /* Live 5s Mic Enrollment sub-mode */
            if (s->enroll_active) {
                if (wp == VK_ESCAPE || wp == 'Q') {
                    win_finish_enroll(s, true);
                } else if (wp == VK_RETURN) {
                    win_finish_enroll(s, false);
                }
                return 0;
            }

            /* ---- Screen 0: Game-Style Hub Home ---- */
            if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
                if (wp == VK_ESCAPE || wp == 'Q') {
                    RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, false);
                    if (ba == ROSIE_HUB_BACK_CLOSE) settings_begin_close(s);
                } else if (wp == VK_TAB) {
                    int dir = shift ? -1 : +1;
                    int next = ((int)s->hub_nav.selected_pillar + dir + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
                    s->hub_focus_rail = false;
                    win_switch_hub_pillar(s, (RosieHubPillar)next, dir);
                } else if (wp >= '1' && wp <= '5') {
                    int next = (int)(wp - '1');
                    s->hub_focus_rail = false;
                    win_switch_hub_pillar(s, (RosieHubPillar)next, (next >= (int)s->hub_nav.selected_pillar) ? +1 : -1);
                } else if (wp == VK_LEFT || wp == 'H') {
                    if (s->hub_focus_rail) {
                        int next = ((int)s->hub_nav.selected_pillar - 1 + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
                        win_switch_hub_pillar(s, (RosieHubPillar)next, -1);
                    } else {
                        rosie_hub_nav_step_action(&s->hub_nav, -1);
                    }
                } else if (wp == VK_RIGHT || wp == 'L') {
                    if (s->hub_focus_rail) {
                        int next = ((int)s->hub_nav.selected_pillar + 1) % (int)ROSIE_HUB_PILLAR_COUNT;
                        win_switch_hub_pillar(s, (RosieHubPillar)next, +1);
                    } else {
                        rosie_hub_nav_step_action(&s->hub_nav, +1);
                    }
                } else if (wp == VK_UP || wp == 'K') {
                    if (s->hub_nav.selected_pillar == ROSIE_HUB_PILLAR_SETTINGS) {
                        win_enter_settings_scope(s, false, -1, false);
                    } else if (s->hub_focus_rail) {
                        s->hub_focus_rail = false;
                    } else {
                        RosieHubActionId act = rosie_hub_nav_current_action(&s->hub_nav);
                        if (act != ROSIE_HUB_ACT_NONE) win_exec_hub_action(s, act);
                    }
                } else if (wp == VK_DOWN || wp == 'J') {
                    if (!s->hub_focus_rail) s->hub_focus_rail = true;
                    else settings_begin_close(s);
                } else if (wp == VK_RETURN || wp == VK_SPACE) {
                    if (s->hub_nav.selected_pillar == ROSIE_HUB_PILLAR_SETTINGS) {
                        win_enter_settings_scope(s, false, -1, false);
                    } else if (s->hub_focus_rail) {
                        s->hub_focus_rail = false;
                    } else {
                        RosieHubActionId act = rosie_hub_nav_current_action(&s->hub_nav);
                        if (act != ROSIE_HUB_ACT_NONE) win_exec_hub_action(s, act);
                    }
                }
                return 0;
            }

            /* ---- Screen 1: Settings Browse & Edit ---- */
            bool editing_pos = (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS &&
                                s->editing && !s->enroll_active &&
                                current_opt(s)->id == WOID_POSITION);

            if (ctrl) {
                WinOptId cid = current_opt(s)->id;
                if (wp == VK_TAB) {
                    custom_theme_flush_save(s);
                    cap_tuner_flush_save(s);
                    win_enter_settings_scope(s, !s->hub_nav.settings_system_tab, -1, false);
                    return 0;
                }
                if (wp == 'C' && (cid == WOID_PAIR_HOST || cid == WOID_SRV_ENABLED)) {
                    s->pair_host_idx = 0;
                    win_exec_pair_host(s);
                    return 0;
                }
                if (wp == 'C' && cid == WOID_PQ_PIN) {
                    s->pq_pin_idx = 0;
                    win_exec_pq_pin(s);
                    return 0;
                }
                if (wp == 'C' && cid == WOID_BRIDGE_TOKEN) {
                    win_io_post(s, WIO_COPY_BRIDGE_TOK);
                    return 0;
                }
                if (wp == 'V' && (cid == WOID_PAIR_REMOTE || cid == WOID_HW_TIER)) {
                    win_paste_and_pair(s);
                    return 0;
                }
                if (wp == 'V' && cid == WOID_IOT_MQTT_HOST) {
                    s->iot_host_idx = 0;
                    win_exec_iot_mqtt_host(s);
                    return 0;
                }
                if (wp == 'V' && cid == WOID_IOT_MQTT_PASS) {
                    s->iot_tok_idx = 0;
                    win_exec_iot_mqtt_pass(s);
                    return 0;
                }
                if (wp == 'V' && cid == WOID_IOT_HA_URL) {
                    s->iot_host_idx = 0;
                    win_exec_iot_ha_url(s);
                    return 0;
                }
                if (wp == 'V' && cid == WOID_IOT_HA_TOKEN) {
                    s->iot_tok_idx = 0;
                    win_exec_iot_ha_token(s);
                    return 0;
                }
            }

            if (s->editing && s->custom_studio) {
                if (wp == VK_ESCAPE || wp == 'Q') { custom_theme_flush_save(s); s->custom_studio = false; }
                else if (wp == '1' || wp == VK_NUMPAD1) s->custom_stop = 0;
                else if (wp == '2' || wp == VK_NUMPAD2) s->custom_stop = 1;
                else if (wp == '3' || wp == VK_NUMPAD3) s->custom_stop = 2;
                else if (wp == VK_TAB || wp == VK_RETURN || wp == VK_SPACE) {
                    s->custom_stop = (s->custom_stop + (shift ? -1 : +1) + 3) % 3;
                    custom_theme_flush_save(s);
                }
                else if (wp == VK_LEFT  || wp == 'H') custom_studio_step_channel(s, -1, shift);
                else if (wp == VK_RIGHT || wp == 'L') custom_studio_step_channel(s, +1, shift);
                else if (wp == VK_UP    || wp == 'K') { if (s->custom_row < 3) s->custom_row++; }
                else if (wp == VK_DOWN  || wp == 'J') {
                    if (s->custom_row > 0) s->custom_row--;
                    else { custom_theme_flush_save(s); s->custom_studio = false; }
                }
                return 0;
            }

            if (s->editing && current_opt(s)->id == WOID_CAPTIONS) {
                if (wp == VK_ESCAPE || wp == 'Q' || wp == VK_RETURN) {
                    cap_tuner_flush_save(s);
                    s->editing = false;
                    sync_mic_meter(s);
                } else if (wp == VK_LEFT || wp == 'H') {
                    cap_tuner_step(s, -1);
                } else if (wp == VK_RIGHT || wp == 'L') {
                    cap_tuner_step(s, +1);
                } else if (wp == VK_UP || wp == 'K') {
                    if (s->cap_row < 3) s->cap_row++;
                } else if (wp == VK_DOWN || wp == 'J') {
                    if (s->cap_row > 0) s->cap_row--;
                    else { cap_tuner_flush_save(s); s->editing = false; sync_mic_meter(s); }
                }
                return 0;
            }

            if (wp == VK_TAB) {
                int dir = shift ? -1 : +1;
                custom_theme_flush_save(s);
                cap_tuner_flush_save(s);
                s->custom_studio = false; s->editing = false; s->focus_rail = false;
                settings_step_scope_category(s, dir);
                sync_mic_meter(s);
            } else if (wp == VK_ESCAPE || wp == 'Q') {
                RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, s->editing);
                if (ba == ROSIE_HUB_BACK_EXIT_EDIT) {
                    s->editing = false;
                    s->prof_rm_armed = false;
                    sync_mic_meter(s);
                } else if (ba == ROSIE_HUB_BACK_TO_HOME) {
                    custom_theme_flush_save(s);
                    cap_tuner_flush_save(s);
                    s->editing       = false;
                    s->custom_studio = false;
                    s->hub_focus_rail = false;
                    s->prof_rm_armed = false;
                    s->pill_kick.velocity += 95.0;
                    rosie_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
                    sync_mic_meter(s);
                    win_io_post(s, WIO_REFRESH_STATUS);
                } else {
                    settings_begin_close(s);
                }
            } else if (wp == VK_LEFT || wp == 'H') {
                if (editing_pos) settings_move_position_2d(s, -1, 0);
                else if (s->editing) settings_step_value(s, -1);
                else if (s->focus_rail) settings_step_scope_category(s, -1);
                else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] - 1 + n) % n; s->prof_rm_armed = false; }
            } else if (wp == VK_RIGHT || wp == 'L') {
                if (editing_pos) settings_move_position_2d(s, +1, 0);
                else if (s->editing) settings_step_value(s, +1);
                else if (s->focus_rail) settings_step_scope_category(s, +1);
                else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + 1) % n; s->prof_rm_armed = false; }
            } else if (wp == VK_UP || wp == 'K') {
                if (editing_pos) settings_move_position_2d(s, 0, -1);
                else if (s->editing) { if (current_opt(s)->id == WOID_THEME) { custom_theme_enter(s); sync_mic_meter(s); } }
                else if (s->focus_rail) s->focus_rail = false;
                else win_activate_current_opt(s, false);
            } else if (wp == VK_RETURN || wp == VK_SPACE) {
                if (s->editing) {
                    WinOptId cid = current_opt(s)->id;
                    if (cid == WOID_PAIR_HOST) {
                        win_exec_pair_host(s);
                    } else if (cid == WOID_PAIR_REMOTE) {
                        win_exec_pair_remote(s);
                    } else if (cid == WOID_PQ_PIN) {
                        win_exec_pq_pin(s);
                    } else if (cid == WOID_IOT_MQTT_HOST) {
                        win_exec_iot_mqtt_host(s);
                    } else if (cid == WOID_IOT_MQTT_PASS) {
                        win_exec_iot_mqtt_pass(s);
                    } else if (cid == WOID_IOT_HA_URL) {
                        win_exec_iot_ha_url(s);
                    } else if (cid == WOID_IOT_HA_TOKEN) {
                        win_exec_iot_ha_token(s);
                    } else if (win_exec_single_action_opt(s, cid)) {
                        /* Executed single-action option directly. */
                    } else if (wp == VK_RETURN && cid == WOID_THEME && (int)lrint(opt_get_value(s, WOID_THEME)) == 6) {
                        custom_theme_enter(s); sync_mic_meter(s);
                    } else if (wp == VK_RETURN) { s->editing = false; sync_mic_meter(s); }
                } else if (s->focus_rail) {
                    s->focus_rail = false;
                } else {
                    win_activate_current_opt(s, true);
                }
            } else if (wp == VK_DOWN || wp == 'J') {
                if (editing_pos) settings_move_position_2d(s, 0, +1);
                else if (s->editing) { s->editing = false; sync_mic_meter(s); }
                else if (!s->focus_rail) s->focus_rail = true;
                else {
                    RosieHubBackAction ba = rosie_hub_nav_back(&s->hub_nav, false);
                    if (ba == ROSIE_HUB_BACK_TO_HOME) {
                        s->hub_focus_rail = false;
                        s->pill_kick.velocity += 85.0;
                        rosie_spring_reset(&s->hub_act_spring, (double)s->hub_nav.selected_action);
                        sync_mic_meter(s);
                    } else {
                        settings_begin_close(s);
                    }
                }
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            if (!s->closing && !s->enroll_active) {
                short dz = GET_WHEEL_DELTA_WPARAM(wp);
                int dir = (dz < 0) ? +1 : -1;
                if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
                    if (s->hub_focus_rail) {
                        int next = ((int)s->hub_nav.selected_pillar + dir + (int)ROSIE_HUB_PILLAR_COUNT) % (int)ROSIE_HUB_PILLAR_COUNT;
                        win_switch_hub_pillar(s, (RosieHubPillar)next, dir);
                    } else {
                        rosie_hub_nav_step_action(&s->hub_nav, dir);
                    }
                } else {
                    if (s->editing && s->custom_studio) custom_studio_step_channel(s, dir, false);
                    else if (s->editing && current_opt(s)->id == WOID_CAPTIONS) cap_tuner_step(s, dir);
                    else if (s->editing) settings_step_value(s, dir);
                    else if (s->focus_rail) settings_step_scope_category(s, dir);
                    else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + dir + n) % n; s->prof_rm_armed = false; }
                }
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (!s->closing && !s->enroll_active) {
                float dpi = rosie_gpu_dpi_scale(s->gpu);
                double mx = (double)(short)LOWORD(lp) / (double)dpi;
                double my = (double)(short)HIWORD(lp) / (double)dpi;
                double opt_cx = dclamp(s->last_pill_x0 + s->last_pill_w * 0.5, 280.0, (double)s->logical_w - 280.0);
                bool above = settings_places_above(s);
                double wheel_y = (s->last_pill_y0 + SET_PILL_H * 0.5) + (above ? -64.0 : +64.0);

                if (my >= s->last_pill_y0 - 6.0 && my <= s->last_pill_y0 + SET_PILL_H + 6.0 &&
                    mx >= s->last_pill_x0 - 6.0 && mx <= s->last_pill_x0 + s->last_pill_w + 6.0) {
                    double lx = mx - s->last_pill_x0, w = s->last_pill_w;
                    if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME) {
                        int best = 0; double best_d = 1e9;
                        for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
                            double d = fabs(mx - s->hub_slot_cx[i]);
                            if (d < best_d) { best_d = d; best = i; }
                        }
                        if (best == (int)ROSIE_HUB_PILLAR_SETTINGS) {
                            win_enter_settings_scope(s, false, -1, false);
                        } else {
                            s->hub_focus_rail = false;
                            win_switch_hub_pillar(s, (RosieHubPillar)best, (best >= (int)s->hub_nav.selected_pillar) ? +1 : -1);
                        }
                    } else if (!s->editing) {
                        int s0 = scope_start(s), sc = scope_count(s);
                        int best = s0; double best_d = 1e9;
                        for (int k = 0; k < sc; k++) {
                            int i = s0 + k;
                            double d = fabs(mx - s->cat_slot_cx[i]);
                            if (d < best_d) { best_d = d; best = i; }
                        }
                        s->focus_rail = false;
                        settings_switch_category(s, best, (best >= s->cat_idx) ? +1 : -1);
                    } else if (s->custom_studio) {
                        double tx0 = 84.0, tw = w - 178.0;
                        if (lx < tx0) s->custom_row = (s->custom_row + 1) % 3;
                        else if (tw > 40.0 && lx <= tx0 + tw + 10.0) {
                            double frac = dclamp((lx - tx0) / tw, 0.0, 1.0);
                            int si = iclamp(s->custom_stop, 0, 2), ch = iclamp(s->custom_row, 0, 2);
                            if      (ch == 0) s->custom_h[si] = frac * 360.0;
                            else if (ch == 1) s->custom_s[si] = frac;
                            else              s->custom_l[si] = 0.20 + frac * 0.65;
                            if (s->custom_row == 3) s->custom_row = 0;
                            custom_theme_sync_cfg(s);
                            s->custom_dirty = true; s->custom_save_at = s->anim_time + 0.12;
                        } else {
                            s->custom_stop = (s->custom_stop + 1) % 3;
                            custom_theme_flush_save(s);
                        }
                    } else if (current_opt(s)->id == WOID_CAPTIONS && s->cfg) {
                        double tx0 = 92.0, tw = w - 184.0;
                        if (lx < tx0 || lx > tx0 + tw + 10.0) {
                            s->cap_row = (s->cap_row + 1) % 4;
                        } else if (s->cap_row == 0 && tw > 40.0) {
                            s->cfg->preview_expressive = (RosieExpressiveMode)iclamp((int)((lx - tx0) / (tw / 3.0)), 0, 2);
                            s->cap_dirty = true; s->cap_save_at = s->anim_time + 0.12;
                        } else if (tw > 40.0) {
                            double frac = dclamp((lx - tx0) / tw, 0.0, 1.0);
                            if (s->cap_row == 1) {
                                double v = round(10.0 + frac * 14.0);
                                if (v > s->cfg->preview_expr_max_px - 3.0) v = s->cfg->preview_expr_max_px - 3.0;
                                s->cfg->preview_expr_min_px = dclamp(v, 10.0, 24.0);
                            } else if (s->cap_row == 2) {
                                double v = round(18.0 + frac * 28.0);
                                if (v < s->cfg->preview_expr_min_px + 3.0) v = s->cfg->preview_expr_min_px + 3.0;
                                s->cfg->preview_expr_max_px = dclamp(v, 18.0, 46.0);
                            } else {
                                s->cfg->preview_expr_curve = dclamp(round((0.4 + frac * 1.6) * 10.0) / 10.0, 0.4, 2.0);
                            }
                            s->cap_dirty = true; s->cap_save_at = s->anim_time + 0.12;
                        }
                    } else {
                        const WinSettingOpt *opt = current_opt(s);
                        if (opt->kind == WOPT_SLIDER) {
                            double tx0 = 128.0, tw = w - 216.0;
                            if (tw > 40.0) {
                                double frac = dclamp((lx - tx0) / tw, 0.0, 1.0);
                                double raw  = opt->min_v + frac * (opt->max_v - opt->min_v);
                                settings_save_and_apply(s, opt, opt->min_v + round((raw - opt->min_v) / opt->step_v) * opt->step_v);
                            }
                        } else settings_step_value(s, (lx >= w * 0.5) ? +1 : -1);
                    }
                } else if (s->hub_nav.screen == ROSIE_HUB_SCREEN_HOME && s->hub_act_slot_cnt > 0 &&
                           fabs(my - s->hub_act_slot_y) <= 30.0) {
                    int best = -1;
                    double best_d = 98.0;
                    for (int i = 0; i < s->hub_act_slot_cnt; i++) {
                        double d = fabs(mx - s->hub_act_slot_cx[i]);
                        if (d < best_d) { best_d = d; best = i; }
                    }
                    if (best >= 0) {
                        s->hub_nav.selected_action = best;
                        s->hub_focus_rail = false;
                        RosieHubActionId act = rosie_hub_nav_current_action(&s->hub_nav);
                        if (act != ROSIE_HUB_ACT_NONE) win_exec_hub_action(s, act);
                    }
                } else if (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && !s->editing &&
                           s->opt_slot_cnt > 0 && fabs(my - s->opt_slot_y) <= 32.0) {
                    int best = -1;
                    double best_d = 82.0;
                    for (int i = 0; i < s->opt_slot_cnt; i++) {
                        double d = fabs(mx - s->opt_slot_cx[i]);
                        if (d < best_d) { best_d = d; best = i; }
                    }
                    if (best >= 0) {
                        s->focus_rail = false;
                        if (best == s->opt_idx[s->cat_idx]) {
                            win_activate_current_opt(s, true);
                        } else {
                            s->opt_idx[s->cat_idx] = best;
                            s->prof_rm_armed = false;
                        }
                    }
                } else if (s->hub_nav.screen == ROSIE_HUB_SCREEN_SETTINGS && !s->editing &&
                           fabs(my - (wheel_y + (above ? -48.0 : +48.0))) <= 18.0 &&
                           fabs(mx - opt_cx) <= 180.0) {
                    /* Clicking the subtle scope line toggles Rosie UX <-> System Engine. */
                    win_enter_settings_scope(s, !s->hub_nav.settings_system_tab, -1, false);
                }
            }
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !s->closing) settings_begin_close(s);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool rosie_win_settings_is_open(void) { return g_settings != NULL; }
void rosie_win_settings_request_close(void) { if (g_settings) settings_begin_close(g_settings); }
void rosie_win_settings_close_sync(void) { if (g_settings) settings_finish_destroy(g_settings); }

bool rosie_win_settings_open_ex(
    HINSTANCE hinst, RosieConfig *cfg, const char *config_path,
    const char *active_lang, const char *active_mic,
    bool start_in_settings,
    RosieWinSettingsChangedFn on_changed,
    RosieWinHubActionFn on_hub_action,
    void *userdata
) {
    if (g_settings) {
        settings_begin_close(g_settings);
        return false;
    }

    WinSettings *s = (WinSettings *)calloc(1, sizeof(WinSettings));
    if (!s) return false;
    rosie_mutex_init(&s->probe_mu);
    rosie_mutex_init(&s->enroll_mu);
    rosie_hub_nav_init(&s->hub_nav, start_in_settings);
    rosie_hub_status_init(&s->hub_status);
    rosie_spk_vault_init(&s->spk_vault);
    rosie_spk_vault_init(&s->io_vault_out);
    rosie_spk_vault_init(&s->io_vault_to_save);
    rosie_iot_config_init(&s->iot_cfg);
    rosie_iot_config_init(&s->io_iot_out);
    rosie_iot_config_init(&s->io_iot_to_save);

    s->prev_fg       = GetForegroundWindow();
    s->cfg           = cfg;
    s->config_path   = config_path;
    s->on_changed    = on_changed;
    s->on_hub_action = on_hub_action;
    s->on_changed_ud = userdata;
    rosie_strlcpy(s->active_lang, (active_lang && *active_lang) ? active_lang : "en", sizeof(s->active_lang));
    rosie_strlcpy(s->active_mic,  (active_mic  && *active_mic)  ? active_mic  : "",   sizeof(s->active_mic));
    rosie_strlcpy(s->cached_local_ip, "127.0.0.1", sizeof(s->cached_local_ip));

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = settings_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"RosieWinGpuSettingsClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    s->hwnd = CreateWindowExW(ex, L"RosieWinGpuSettingsClass", L"Rosie Menu",
                              WS_POPUP, 0, 0, SET_SURF_W, SET_SURF_H,
                              NULL, NULL, hinst, NULL);
    if (!s->hwnd) {
        rosie_mutex_destroy(&s->enroll_mu);
        rosie_mutex_destroy(&s->probe_mu);
        free(s);
        return false;
    }
    SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, (LONG_PTR)s);

    s->logical_w = SET_SURF_W;
    s->logical_h = SET_SURF_H;
    settings_reposition(s);
    s->gpu = rosie_gpu_create(s->hwnd, s->logical_w, s->logical_h);

    s->last_rosie_cat  = 1; /* HUD */
    s->last_sys_cat    = SET_CAT_MODEL;
    s->cat_idx         = 1;
    s->prev_cat_idx    = 1;
    s->cat_swap_dir    = +1;
    s->hub_prev_pillar = (int)s->hub_nav.selected_pillar;
    s->hub_swap_dir    = +1;

    rosie_spring_init(&s->enter_spring,         0.0, 240.0, 32.0);
    rosie_spring_init(&s->hub_spring,           start_in_settings ? 1.0 : 0.0, 240.0, 31.0);
    for (int i = 0; i < (int)ROSIE_HUB_PILLAR_COUNT; i++) {
        rosie_spring_init(&s->hub_pillar_glow[i], (i == (int)s->hub_nav.selected_pillar) ? 1.0 : 0.0, 125.0, 22.5);
    }
    rosie_spring_init(&s->hub_pillar_lens,      (double)s->hub_nav.selected_pillar, 115.0, 21.5);
    rosie_spring_init(&s->hub_focus_spring,     1.0, 260.0, 33.0);
    rosie_spring_init(&s->hub_act_spring,       (double)s->hub_nav.selected_action, 260.0, 33.0);
    rosie_spring_init(&s->hub_swap_spring,      1.0, 290.0, 35.0);

    for (int i = 0; i < SET_CAT_COUNT; i++) rosie_spring_init(&s->cat_glow[i], (i == s->cat_idx) ? 1.0 : 0.0, 125.0, 22.5);
    rosie_spring_init(&s->cat_lens,             (double)(s->cat_idx - scope_start(s)), 115.0, 21.5);
    rosie_spring_init(&s->cat_swap_spring,      1.0, 290.0, 35.0);
    rosie_spring_init(&s->focus_spring,         1.0, 260.0, 33.0);
    rosie_spring_init(&s->opt_spring,           0.0, 260.0, 33.0);
    rosie_spring_init(&s->edit_spring,          0.0, 250.0, 32.0);
    rosie_spring_init(&s->custom_studio_spring, 0.0, 210.0, 29.0);
    rosie_spring_init(&s->custom_stop_lens,     0.0, 130.0, 22.5);
    rosie_spring_init(&s->pill_w_spring,        start_in_settings ? SET_PILL_BROWSE_W : SET_PILL_HUB_W, 220.0, 30.0);
    rosie_spring_init(&s->pill_kick,            0.0, 120.0, 18.5);
    rosie_spring_init(&s->choice_spring,        0.0, 260.0, 33.0);
    rosie_spring_init(&s->meter_spring,         0.0, 320.0, 28.0);
    atomic_store(&s->mic_db_milli, -7000);
    custom_theme_seed_from_active(s);

    /* Start single tracked background I/O worker and kick off async Hub status + Vault + IoT load. */
    s->io_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (s->io_event) {
        s->io_thread = CreateThread(NULL, 0, win_io_worker, s, 0, NULL);
        if (!s->io_thread) {
            CloseHandle(s->io_event);
            s->io_event = NULL;
        }
    }
    win_io_post(s, WIO_REFRESH_ALL);

    g_settings      = s;
    s->last_tick_us = rosie_time_monotonic_us();
    ShowWindow(s->hwnd, SW_SHOW);
    SetForegroundWindow(s->hwnd);
    SetFocus(s->hwnd);
    settings_render_frame(s);
    return true;
}

bool rosie_win_settings_open(
    HINSTANCE hinst, RosieConfig *cfg, const char *config_path,
    const char *active_lang, const char *active_mic,
    RosieWinSettingsChangedFn on_changed, void *userdata
) {
    return rosie_win_settings_open_ex(
        hinst, cfg, config_path, active_lang, active_mic,
        false, on_changed, NULL, userdata
    );
}
