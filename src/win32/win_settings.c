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
#define WIN32_LEAN_AND_MEAN

#include "win_settings.h"
#include "win_audio.h"
#include "win_deliver.h"
#include "win_gpu.h"

#include "core/volly_base.h"
#include "core/volly_codec.h"
#include "core/volly_glow.h"
#include "core/volly_hw.h"
#include "core/volly_physics.h"
#include "core/volly_qr.h"
#include "core/volly_remote.h"
#include "core/volly_tls.h"

#include <math.h>
#include <mmsystem.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SET_TIMER_ID       4
#define SET_FRAME_MS       8
#define SET_SURF_W         1440
#define SET_SURF_H         440
#define SET_GLOW_W         320
#define SET_GLOW_H         80
#define SET_PILL_BROWSE_W  620.0
#define SET_PILL_SLIDER_W  448.0
#define SET_PILL_CHOICE_W  486.0
#define SET_PILL_STUDIO_W  496.0
#define SET_PILL_POS_W     248.0
#define SET_PILL_H         46.0
#define SET_CAT_COUNT      7
#define SET_MAX_OPTS       9
#define SET_OPT_SPACING    152.0
#define SET_CHOICE_SPACING 108.0
#define SET_VOICE_BARS     22

typedef enum { WOPT_BOOL = 0, WOPT_SLIDER, WOPT_CHOICE } WinOptKind;

typedef enum {
    WOID_NOISE_GATE = 0, WOID_PAUSE_MEDIA, WOID_MIC_GAIN, WOID_CEILING_DB, WOID_PREVIEW_ENABLED, WOID_PREVIEW_INTERVAL,
    WOID_POSITION, WOID_THEME, WOID_GLOW_INTENSITY, WOID_CAPTIONS, WOID_EDGE_MARGIN, WOID_SIDE_MARGIN, WOID_AUTO_HIDE,
    WOID_HW_TIER, WOID_REMOVE_MODELS, WOID_CLEANUP_MODE, WOID_SPECULATIVE, WOID_KV_CACHE, WOID_APP_AWARE, WOID_IDLE_UNLOAD, WOID_ON_DEMAND, WOID_GAME_MODE,
    WOID_PRIMARY_LANG, WOID_SECONDARY_LANG, WOID_PRIMARY_THEME, WOID_SECONDARY_THEME,
    WOID_WAKE_ENABLED, WOID_WAKE_THRESHOLD, WOID_WAKE_VERIFY, WOID_WAKE_COOLDOWN, WOID_AUTO_STOP, WOID_SILENCE_MS, WOID_MAX_WAIT_MS, WOID_AUTO_STOP_TOGGLE,
    WOID_VOICE_CMDS, WOID_TRAILING_SEND, WOID_TRAILING_SPACE, WOID_RESTORE_CLIP, WOID_MAX_RECORD, WOID_DOUBLE_TAP, WOID_HIST_RAM, WOID_HIST_DISK,
    WOID_SRV_ENABLED, WOID_PAIR_HOST, WOID_PAIR_REMOTE, WOID_SRV_PORT, WOID_REM_CODEC, WOID_SRV_WAKE, WOID_SRV_GAME_PAUSE, WOID_REM_FALLBACK,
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
    { "Audio", {
        { WOID_NOISE_GATE,       "Noise Gate",   WOPT_SLIDER, -60.0,  -10.0,   2.0, true  },
        { WOID_PAUSE_MEDIA,      "Pause Media",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_MIC_GAIN,         "Mic Gain",     WOPT_SLIDER,   0.5,    3.0,   0.1, true  },
        { WOID_CEILING_DB,       "Ceiling",      WOPT_SLIDER, -18.0,   -1.0,   1.0, true  },
        { WOID_PREVIEW_ENABLED,  "Live Preview", WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PREVIEW_INTERVAL, "Preview Rate", WOPT_SLIDER, 250.0, 1000.0,  50.0, false },
    }, 6 },
    { "HUD", {
        { WOID_POSITION,         "Position",     WOPT_CHOICE,   0.0,    6.0,   1.0, false },
        { WOID_THEME,            "Theme",        WOPT_CHOICE,   0.0,    5.0,   1.0, false },
        { WOID_GLOW_INTENSITY,   "Glow",         WOPT_SLIDER,   0.0,    1.8,   0.1, false },
        { WOID_CAPTIONS,         "Captions",     WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_EDGE_MARGIN,      "Edge Margin",  WOPT_SLIDER,   8.0,   64.0,   4.0, false },
        { WOID_SIDE_MARGIN,      "Side Margin",  WOPT_SLIDER,   8.0,   96.0,   4.0, false },
        { WOID_AUTO_HIDE,        "Auto-Hide",    WOPT_SLIDER,   1.5,   10.0,   0.5, false },
    }, 7 },
    { "Model", {
        { WOID_HW_TIER,          "Model",        WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_REMOVE_MODELS,    "Remove Models",WOPT_CHOICE,   0.0,    1.0,   1.0, false },
        { WOID_CLEANUP_MODE,     "Cleanup",      WOPT_CHOICE,   0.0,    3.0,   1.0, false },
        { WOID_SPECULATIVE,      "Fast Draft",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_KV_CACHE,         "KV Cache",     WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_APP_AWARE,        "App-Aware",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_IDLE_UNLOAD,      "Idle Unload",  WOPT_CHOICE,   0.0,    4.0,   1.0, false },
        { WOID_ON_DEMAND,        "On-Demand",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_GAME_MODE,        "Game Mode",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 9 },
    { "Language", {
        { WOID_PRIMARY_LANG,     "Primary",      WOPT_CHOICE,   0.0,    9.0,   1.0, false },
        { WOID_SECONDARY_LANG,   "Secondary",    WOPT_CHOICE,   0.0,    9.0,   1.0, false },
        { WOID_PRIMARY_THEME,    "Primary Glow", WOPT_CHOICE,   0.0,    5.0,   1.0, false },
        { WOID_SECONDARY_THEME,  "Second Glow",  WOPT_CHOICE,   0.0,    5.0,   1.0, false },
    }, 4 },
    { "Wake", {
        { WOID_WAKE_ENABLED,     "Hey Volly",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_WAKE_THRESHOLD,   "Sensitivity",  WOPT_SLIDER,  0.25,   0.85,  0.05, false },
        { WOID_WAKE_VERIFY,      "Wake Verify",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_WAKE_COOLDOWN,    "Cooldown",     WOPT_SLIDER,  500.,  6000., 250.0, false },
        { WOID_AUTO_STOP,        "Auto-Stop",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_SILENCE_MS,       "Silence Wait", WOPT_SLIDER, 1200.,  6000., 200.0, false },
        { WOID_MAX_WAIT_MS,      "No-Speech Wait",WOPT_SLIDER,3000., 20000., 500.0, false },
        { WOID_AUTO_STOP_TOGGLE, "Toggle Stop",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 8 },
    { "Controls", {
        { WOID_VOICE_CMDS,       "Voice Cmds",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_TRAILING_SEND,    "Trailing Send",WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_TRAILING_SPACE,   "Trailing Space",WOPT_BOOL,    0.0,    1.0,   1.0, false },
        { WOID_RESTORE_CLIP,     "Restore Clip", WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_MAX_RECORD,       "Max Record",   WOPT_CHOICE,   0.0,    4.0,   1.0, false },
        { WOID_DOUBLE_TAP,       "Double-Tap",   WOPT_SLIDER, 200.0,  800.0,  20.0, false },
        { WOID_HIST_RAM,         "RAM History",  WOPT_CHOICE,   0.0,    7.0,   1.0, false },
        { WOID_HIST_DISK,        "Disk History", WOPT_CHOICE,   0.0,    7.0,   1.0, false },
    }, 8 },
    { "Network", {
        { WOID_SRV_ENABLED,      "Host Server",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_PAIR_HOST,        "Pair Device",    WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_PAIR_REMOTE,      "Connect Remote", WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_SRV_PORT,         "Server Port",    WOPT_SLIDER, 7000.0, 9000.0,  10.0, false },
        { WOID_REM_CODEC,        "Remote Codec",   WOPT_CHOICE,   0.0,    2.0,   1.0, false },
        { WOID_SRV_WAKE,         "Remote Wake",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_SRV_GAME_PAUSE,   "Game Pause",     WOPT_BOOL,     0.0,    1.0,   1.0, false },
        { WOID_REM_FALLBACK,     "Auto Fallback",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
    }, 8 },
};

static const char *const kPosNames[]      = { "bottom-center", "bottom-left", "bottom-right", "top-center", "top-left", "top-right", "center" };
static const char *const kPosLabels[]     = { "Bottom", "Bot-Left", "Bot-Right", "Top", "Top-Left", "Top-Right", "Center" };
static const char *const kThemeNames[]    = { "gemini", "aurora", "sunset", "crimson", "matugen", "custom" };
static const char *const kThemeLabels[]   = { "Gemini", "Aurora", "Sunset", "Crimson", "Matugen", "Custom" };
static const char *const kStopLabels[]    = { "Start", "Mid", "Glow" };
static const char *const kChanLabels[]    = { "Hue", "Sat", "Light" };
static const char *const kCapNames[]      = { "char", "word", "off" };
static const char *const kCapLabels[]     = { "Per-Char", "Per-Word", "Static" };
static const char *const kCapRowLabels[]  = { "Style", "Min", "Max", "Curve" };
static const VollyCleanupMode kCleanupModes[] = {
    VOLLY_CLEANUP_POLISHED, VOLLY_CLEANUP_FAITHFUL, VOLLY_CLEANUP_MINIMAL, VOLLY_CLEANUP_OFF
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
static const char *const kPairHostLabels[]   = { "Copy Link", "Rotate Token", "Toggle Host" };
static const char *const kPairRemoteLabels[] = { "Paste & Pair", "Test Link", "Disconnect" };
static const int         kRamVals[]       = { 0, 10, 20, 50, 100, 250, 500, 1000 };
static const char *const kRamLabels[]     = { "Off", "10", "20", "50", "100", "250", "500", "1000" };
static const int         kDiskVals[]      = { 0, 50, 100, 250, 500, 1000, 5000, 50000 };
static const char *const kDiskLabels[]    = { "Off", "50", "100", "250", "500", "1000", "5000", "50k" };

typedef struct {
    HWND                      hwnd;
    HWND                      prev_fg;
    VollyWinGpu              *gpu;
    int                       logical_w;
    int                       logical_h;

    VollyConfig              *cfg;
    const char               *config_path;
    char                      active_lang[16];
    char                      active_mic[128];
    char                      net_action_msg[128];
    VollyQr                   pair_qr;
    bool                      pair_qr_valid;
    char                      pair_uri[512];
    char                      pair_ip[64];
    char                      pair_fp[65];
    int                       pair_host_idx;
    int                       pair_remote_idx;
    VollyMutex                probe_mu;
    bool                      probe_inflight;
    char                      probe_status[160];
    VollyWinSettingsChangedFn on_changed;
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

    double                    anim_time;
    int64_t                   last_tick_us;
    VollySpring               enter_spring;
    VollySpring               cat_glow[SET_CAT_COUNT];
    VollySpring               cat_lens;
    VollySpring               cat_swap_spring;
    VollySpring               focus_spring;
    VollySpring               opt_spring;
    VollySpring               edit_spring;
    VollySpring               custom_studio_spring;
    VollySpring               custom_stop_lens;
    VollySpring               pill_w_spring;
    VollySpring               pill_kick;
    VollySpring               choice_spring;
    VollySpring               meter_spring;

    VollyWinAudio            *mic_stream;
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

static bool parse_hex_rgb(const char *hex, VollyGlowRgb *out) {
    if (!hex || !out) return false;
    if (*hex == '#') hex++;
    if (strlen(hex) < 6) return false;
    unsigned int v = (unsigned int)strtoul(hex, NULL, 16);
    out->r = (double)((v >> 16) & 0xFF) / 255.0;
    out->g = (double)((v >> 8)  & 0xFF) / 255.0;
    out->b = (double)(v         & 0xFF) / 255.0;
    return true;
}

static void rgb_to_hex(VollyGlowRgb c, char out[8]) {
    snprintf(out, 8, "#%02x%02x%02x",
             iclamp((int)lrint(c.r * 255.0), 0, 255),
             iclamp((int)lrint(c.g * 255.0), 0, 255),
             iclamp((int)lrint(c.b * 255.0), 0, 255));
}

static void resolve_palette(const VollyConfig *cfg, const char *lang, VollyGlowRgb out[3]) {
    out[0] = (VollyGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (VollyGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (VollyGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;
    const char *tn = NULL;
    if (lang && *lang) {
        char *low = volly_utf8_tolower(lang);
        tn = (const char *)volly_map_get(&cfg->lang_themes, low);
        free(low);
    }
    if (tn && *tn) {
        char *tlow = volly_utf8_tolower(tn);
        const VollyNamedTheme *nt = (const VollyNamedTheme *)volly_map_get(&cfg->named_themes, tlow);
        free(tlow);
        if (nt && nt->count > 0) {
            for (size_t i = 0; i < 3; i++) parse_hex_rgb(nt->colors[i < nt->count ? i : nt->count - 1], &out[i]);
            return;
        }
        if (volly_str_ieq(tn, "custom") && cfg->custom_color_count > 0) {
            for (size_t i = 0; i < 3; i++) parse_hex_rgb(cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1], &out[i]);
            return;
        }
        if (volly_str_ieq(tn, "aurora"))  { out[0]=(VollyGlowRgb){0.08,0.90,0.66}; out[1]=(VollyGlowRgb){0.14,0.72,1.00}; out[2]=(VollyGlowRgb){0.54,0.34,1.00}; return; }
        if (volly_str_ieq(tn, "sunset"))  { out[0]=(VollyGlowRgb){1.00,0.32,0.42}; out[1]=(VollyGlowRgb){0.96,0.28,0.68}; out[2]=(VollyGlowRgb){0.56,0.32,0.98}; return; }
        if (volly_str_ieq(tn, "crimson")) { out[0]=(VollyGlowRgb){0.91,0.12,0.20}; out[1]=(VollyGlowRgb){1.00,0.30,0.35}; out[2]=(VollyGlowRgb){1.00,0.52,0.56}; return; }
        if (volly_str_ieq(tn, "matugen")) { out[0]=(VollyGlowRgb){0.35,0.85,0.78}; out[1]=(VollyGlowRgb){0.56,0.75,0.95}; out[2]=(VollyGlowRgb){0.62,0.88,0.84}; return; }
        if (volly_str_ieq(tn, "gemini"))  return;
    }
    if (cfg->palette == VOLLY_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) parse_hex_rgb(cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1], &out[i]);
    } else if (cfg->palette == VOLLY_PAL_AURORA) {
        out[0]=(VollyGlowRgb){0.08,0.90,0.66}; out[1]=(VollyGlowRgb){0.14,0.72,1.00}; out[2]=(VollyGlowRgb){0.54,0.34,1.00};
    } else if (cfg->palette == VOLLY_PAL_SUNSET) {
        out[0]=(VollyGlowRgb){1.00,0.32,0.42}; out[1]=(VollyGlowRgb){0.96,0.28,0.68}; out[2]=(VollyGlowRgb){0.56,0.32,0.98};
    } else if (cfg->palette == VOLLY_PAL_MATUGEN) {
        out[0]=(VollyGlowRgb){0.35,0.85,0.78}; out[1]=(VollyGlowRgb){0.56,0.75,0.95}; out[2]=(VollyGlowRgb){0.62,0.88,0.84};
    }
}

static bool settings_places_above(const WinSettings *s) {
    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    return !(pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT);
}

static const WinSettingOpt *current_opt(const WinSettings *s) {
    const WinSettingCat *c = &kCats[s->cat_idx];
    return &c->opts[iclamp(s->opt_idx[s->cat_idx], 0, c->opt_count - 1)];
}

static int find_str_idx(const char *const *arr, int count, const char *val) {
    if (!val) return 0;
    for (int i = 0; i < count; i++) if (volly_str_ieq(arr[i], val)) return i;
    return 0;
}

static int current_hw_tier_idx(const VollyConfig *cfg) {
    if (!cfg) return 0;
    if (cfg->remote_enabled) return 3;
    if (!cfg->llm_use_gpu || cfg->llm_gpu_layers == 0) return 2;
    if (cfg->llm_model && strstr(cfg->llm_model, "e2b")) return 1;
    return 0;
}

static const char *lang_theme_for(const VollyConfig *cfg, const char *lang) {
    if (!cfg || !lang || !*lang) return "gemini";
    char *low = volly_utf8_tolower(lang);
    const char *tn = (const char *)volly_map_get(&cfg->lang_themes, low);
    free(low);
    return (tn && *tn) ? tn : volly_palette_name(cfg->palette);
}

static void custom_theme_sync_cfg(WinSettings *s) {
    if (!s->cfg) return;
    s->cfg->palette = VOLLY_PAL_CUSTOM;
    s->cfg->custom_color_count = 3;
    for (int i = 0; i < 3; i++) {
        char hex[8];
        rgb_to_hex(volly_gpu_hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]), hex);
        free(s->cfg->custom_colors[i]);
        s->cfg->custom_colors[i] = volly_strdup(hex);
    }
    const char *lang = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
    if (lang && *lang) {
        char *lk = volly_utf8_tolower(lang);
        volly_map_set(&s->cfg->lang_themes, lk, volly_strdup("custom"));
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
        volly_config_write_key(s->config_path, "hud", "palette", "\"custom\"");
        volly_config_write_key(s->config_path, "hud", "custom_colors", arr);
        const char *lang = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
        if (lang && *lang) {
            char *lk = volly_utf8_tolower(lang);
            volly_config_write_key(s->config_path, "language.themes", lk, "\"custom\"");
            free(lk);
        }
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void custom_theme_seed_from_active(WinSettings *s) {
    VollyGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    for (int i = 0; i < 3; i++) volly_gpu_rgb_to_hsl(cols[i], &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
}

static void custom_theme_enter(WinSettings *s) {
    if (s->cfg && s->cfg->palette == VOLLY_PAL_CUSTOM && s->cfg->custom_color_count >= 3) {
        for (int i = 0; i < 3; i++) {
            VollyGlowRgb rgb = { 0.24, 0.52, 1.0 };
            parse_hex_rgb(s->cfg->custom_colors[i], &rgb);
            volly_gpu_rgb_to_hsl(rgb, &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
        }
    } else {
        custom_theme_seed_from_active(s);
    }
    s->custom_studio = true;
    s->custom_stop   = 0;
    s->custom_row    = 0;
    volly_spring_reset(&s->custom_stop_lens, 0.0);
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
        volly_config_write_key(s->config_path, "preview", "expressive_text", buf);
        fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg->preview_expr_min_px);
        volly_config_write_key(s->config_path, "preview", "expressive_min_px", buf);
        fmt_toml_double(buf, sizeof(buf), "%.1f", s->cfg->preview_expr_max_px);
        volly_config_write_key(s->config_path, "preview", "expressive_max_px", buf);
        fmt_toml_double(buf, sizeof(buf), "%.2f", s->cfg->preview_expr_curve);
        volly_config_write_key(s->config_path, "preview", "expressive_curve", buf);
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void cap_tuner_step(WinSettings *s, int dir) {
    if (!s || !s->cfg) return;
    if (s->cap_row == 0) {
        int next = ((int)s->cfg->preview_expressive + dir + 3) % 3;
        s->cfg->preview_expressive = (VollyExpressiveMode)next;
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
}

static void sync_mic_meter(WinSettings *s) {
    const WinSettingOpt *opt = current_opt(s);
    bool want = s->editing && !s->closing && (
        s->custom_studio || opt->uses_mic_meter ||
        opt->id == WOID_THEME || opt->id == WOID_GLOW_INTENSITY ||
        opt->id == WOID_CAPTIONS ||
        opt->id == WOID_PRIMARY_THEME || opt->id == WOID_SECONDARY_THEME
    );
    if (want && !s->mic_stream) {
        atomic_store(&s->mic_db_milli, -7000);
        memset(s->voice_bars, 0, sizeof(s->voice_bars));
        s->voice_bar_accum = 0.0;
        s->mic_stream = volly_win_audio_start(s->active_mic[0] ? s->active_mic : NULL, on_win_mic_pcm, s);
    } else if (!want && s->mic_stream) {
        volly_win_audio_stop(s->mic_stream);
        s->mic_stream = NULL;
    }
}

static int opt_choice_count(WinOptId id) {
    switch (id) {
        case WOID_POSITION: return 7;
        case WOID_THEME: case WOID_PRIMARY_THEME: case WOID_SECONDARY_THEME: return 6;
        case WOID_CAPTIONS: case WOID_KV_CACHE: case WOID_REM_CODEC: case WOID_PAIR_HOST: case WOID_PAIR_REMOTE: return 3;
        case WOID_HW_TIER: case WOID_CLEANUP_MODE: return 4;
        case WOID_IDLE_UNLOAD: case WOID_MAX_RECORD: return 5;
        case WOID_PRIMARY_LANG: case WOID_SECONDARY_LANG: return 10;
        case WOID_HIST_RAM: case WOID_HIST_DISK: return 8;
        case WOID_REMOVE_MODELS: return 2;
        default: return 2;
    }
}

static const char *opt_choice_label(WinOptId id, int idx) {
    switch (id) {
        case WOID_POSITION: return kPosLabels[iclamp(idx, 0, 6)];
        case WOID_THEME: case WOID_PRIMARY_THEME: case WOID_SECONDARY_THEME: return kThemeLabels[iclamp(idx, 0, 5)];
        case WOID_CAPTIONS: return kCapLabels[iclamp(idx, 0, 2)];
        case WOID_HW_TIER: return kTierLabels[iclamp(idx, 0, 3)];
        case WOID_REMOVE_MODELS: return kRmModLabels[iclamp(idx, 0, 1)];
        case WOID_CLEANUP_MODE: return kCleanupLabels[iclamp(idx, 0, 3)];
        case WOID_KV_CACHE: return kKvLabels[iclamp(idx, 0, 2)];
        case WOID_IDLE_UNLOAD: return kIdleLabels[iclamp(idx, 0, 4)];
        case WOID_MAX_RECORD: return kMaxRecLabels[iclamp(idx, 0, 4)];
        case WOID_PRIMARY_LANG: case WOID_SECONDARY_LANG: return kLangLabels[iclamp(idx, 0, 9)];
        case WOID_HIST_RAM: return kRamLabels[iclamp(idx, 0, 7)];
        case WOID_HIST_DISK: return kDiskLabels[iclamp(idx, 0, 7)];
        case WOID_PAIR_HOST: return kPairHostLabels[iclamp(idx, 0, 2)];
        case WOID_PAIR_REMOTE: return kPairRemoteLabels[iclamp(idx, 0, 2)];
        case WOID_REM_CODEC: return kCodecLabels[iclamp(idx, 0, 2)];
        default: return idx ? "On" : "Off";
    }
}

static double opt_get_value(const WinSettings *s, WinOptId id) {
    const VollyConfig *c = s->cfg;
    if (!c) return 0.0;
    switch (id) {
        case WOID_NOISE_GATE:       return c->audio_noise_gate_db;
        case WOID_PAUSE_MEDIA:      return c->audio_auto_pause_media ? 1.0 : 0.0;
        case WOID_MIC_GAIN:         return c->audio_gain;
        case WOID_CEILING_DB:       return c->audio_ceiling_db;
        case WOID_PREVIEW_ENABLED:  return c->preview_enabled ? 1.0 : 0.0;
        case WOID_PREVIEW_INTERVAL: return (double)c->preview_interval_ms;
        case WOID_POSITION:         return (double)c->position;
        case WOID_THEME:            return (double)find_str_idx(kThemeNames, 6, lang_theme_for(c, s->active_lang));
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
        case WOID_PRIMARY_THEME:    return (double)find_str_idx(kThemeNames, 6, lang_theme_for(c, c->primary_language));
        case WOID_SECONDARY_THEME:  return (double)find_str_idx(kThemeNames, 6, lang_theme_for(c, c->secondary_language));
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
        case WOID_SRV_ENABLED:      return c->server_enabled ? 1.0 : 0.0;
        case WOID_PAIR_HOST:        return (double)iclamp(s->pair_host_idx, 0, 2);
        case WOID_PAIR_REMOTE:      return (double)iclamp(s->pair_remote_idx, 0, 2);
        case WOID_SRV_PORT:         return (double)(c->server_port > 0 ? c->server_port : 7878);
        case WOID_REM_CODEC:        return (double)c->remote_codec;
        case WOID_SRV_WAKE:         return c->server_allow_wake_from_idle ? 1.0 : 0.0;
        case WOID_SRV_GAME_PAUSE:   return c->server_pause_in_game_mode ? 1.0 : 0.0;
        case WOID_REM_FALLBACK:     return c->remote_auto_fallback ? 1.0 : 0.0;
    }
    return 0.0;
}

static void opt_format_value(const WinSettings *s, const WinSettingOpt *opt, char *buf, size_t cap) {
    double v = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_BOOL)   { snprintf(buf, cap, "%s", v > 0.5 ? "On" : "Off"); return; }
    if (opt->kind == WOPT_CHOICE) { snprintf(buf, cap, "%s", opt_choice_label(opt->id, (int)lrint(v))); return; }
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

static void settings_reposition(WinSettings *s);

/* ---------- Windows Interactive QR & Paste-to-Pair Studio Helpers ---------- */

static void win_settings_refresh_pair_qr(WinSettings *s) {
    if (!s || !s->cfg) return;
    char *cert_dir = volly_tls_default_cert_dir();
    char cp[512] = "", kp[512] = "";
    bool cert_ok = cert_dir && volly_tls_ensure_server_cert(cert_dir, cp, sizeof(cp), kp, sizeof(kp), s->pair_fp);
    free(cert_dir);
    if (!cert_ok) { s->pair_qr_valid = false; return; }

    if (!s->cfg->server_token || !*s->cfg->server_token) {
        char gen[65] = "";
        if (volly_tls_generate_token(gen)) {
            char qbuf[80];
            snprintf(qbuf, sizeof(qbuf), "\"%s\"", gen);
            if (s->config_path) volly_config_write_key(s->config_path, "server", "token", qbuf);
            free(s->cfg->server_token);
            s->cfg->server_token = volly_strdup(gen);
        }
    }

    volly_net_local_ipv4(s->pair_ip, sizeof(s->pair_ip));
    int port = s->cfg->server_port > 0 ? s->cfg->server_port : 7878;
    if (volly_remote_build_pair_uri(s->pair_ip, port,
                                    s->cfg->server_token ? s->cfg->server_token : "",
                                    s->pair_fp, s->pair_uri, sizeof(s->pair_uri))) {
        s->pair_qr_valid = volly_qr_encode_str(s->pair_uri, &s->pair_qr);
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
    VollyRemoteParams params;
} WinProbeJob;

static DWORD WINAPI win_probe_thread(LPVOID arg) {
    WinProbeJob *pj = (WinProbeJob *)arg;
    VollyRemoteProbeResult res;
    volly_remote_probe(&pj->params, 2500, &res);

    if (g_settings == pj->s) {
        volly_mutex_lock(&pj->s->probe_mu);
        if (res.ok) {
            snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                     "Connected  \xC2\xB7  %s  \xC2\xB7  %.1f ms  \xC2\xB7  %s",
                     res.tls_version[0] ? res.tls_version : "TLSv1.3",
                     res.rtt_ms,
                     res.server_model[0] ? res.server_model : "Volly");
        } else {
            snprintf(pj->s->probe_status, sizeof(pj->s->probe_status),
                     "Offline  \xC2\xB7  %s", res.error[0] ? res.error : "Cannot reach server");
        }
        pj->s->probe_inflight = false;
        volly_mutex_unlock(&pj->s->probe_mu);
    }
    free(pj);
    return 0;
}

static void win_start_remote_probe(WinSettings *s) {
    if (!s || !s->cfg || !s->cfg->remote_host || !*s->cfg->remote_host) {
        if (s) {
            volly_mutex_lock(&s->probe_mu);
            snprintf(s->probe_status, sizeof(s->probe_status), "Not paired yet  \xC2\xB7  Select Paste & Pair (or Ctrl+V)");
            volly_mutex_unlock(&s->probe_mu);
        }
        return;
    }
    volly_mutex_lock(&s->probe_mu);
    if (s->probe_inflight) { volly_mutex_unlock(&s->probe_mu); return; }
    s->probe_inflight = true;
    snprintf(s->probe_status, sizeof(s->probe_status), "Testing TLS 1.3 -> %s:%d ...",
             s->cfg->remote_host, s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878);
    volly_mutex_unlock(&s->probe_mu);

    WinProbeJob *pj = (WinProbeJob *)calloc(1, sizeof(*pj));
    if (!pj) return;
    pj->s = s;
    volly_strlcpy(pj->params.host, s->cfg->remote_host, sizeof(pj->params.host));
    pj->params.port = s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878;
    volly_strlcpy(pj->params.token, s->cfg->remote_token ? s->cfg->remote_token : "", sizeof(pj->params.token));
    volly_strlcpy(pj->params.cert_pin, s->cfg->remote_cert_pin ? s->cfg->remote_cert_pin : "", sizeof(pj->params.cert_pin));
    volly_strlcpy(pj->params.device_name, "volly-win-settings", sizeof(pj->params.device_name));
    pj->params.codec_pref = s->cfg->remote_codec;

    HANDLE th = CreateThread(NULL, 0, win_probe_thread, pj, 0, NULL);
    if (th) CloseHandle(th);
    else free(pj);
}

static void win_paste_and_pair(WinSettings *s) {
    if (!s || !s->cfg) return;
    char *clip = win_read_clipboard_utf8();
    if (!clip || !*clip) {
        free(clip);
        volly_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard is empty — copy pairing link on host first");
        volly_mutex_unlock(&s->probe_mu);
        return;
    }
    char host[128] = "", tok[128] = "", pin[65] = "";
    int port = 7878;
    bool ok = volly_remote_parse_pair_uri(clip, host, sizeof(host), &port, tok, sizeof(tok), pin, sizeof(pin));
    free(clip);
    if (!ok) {
        volly_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Clipboard has no valid volly:// pairing link");
        volly_mutex_unlock(&s->probe_mu);
        return;
    }

    char qbuf[256];
    s->cfg->remote_enabled = true;
    free(s->cfg->remote_host);     s->cfg->remote_host     = volly_strdup(host);
    s->cfg->remote_port = port;
    free(s->cfg->remote_token);    s->cfg->remote_token    = volly_strdup(tok);
    free(s->cfg->remote_cert_pin); s->cfg->remote_cert_pin = volly_strdup(pin);

    if (s->config_path) {
        volly_config_write_key(s->config_path, "remote", "enabled", "true");
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", host);
        volly_config_write_key(s->config_path, "remote", "host", qbuf);
        snprintf(qbuf, sizeof(qbuf), "%d", port);
        volly_config_write_key(s->config_path, "remote", "port", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", tok);
        volly_config_write_key(s->config_path, "remote", "token", qbuf);
        snprintf(qbuf, sizeof(qbuf), "\"%s\"", pin);
        volly_config_write_key(s->config_path, "remote", "cert_pin", qbuf);
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
    win_start_remote_probe(s);
}

static void win_exec_pair_host(WinSettings *s) {
    if (!s || !s->cfg) return;
    if (!s->pair_qr_valid) win_settings_refresh_pair_qr(s);
    if (s->pair_host_idx == 0) {
        if (!s->cfg->server_enabled) {
            s->cfg->server_enabled = true;
            if (s->config_path) volly_config_write_key(s->config_path, "server", "enabled", "true");
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        }
        if (s->pair_uri[0] && volly_win_copy_text(s->pair_uri)) {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Copied pairing link to clipboard!");
        } else {
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Could not access clipboard");
        }
    } else if (s->pair_host_idx == 1) {
        char new_tok[65] = "";
        if (volly_tls_generate_token(new_tok)) {
            char qtok[80];
            snprintf(qtok, sizeof(qtok), "\"%s\"", new_tok);
            if (s->config_path) volly_config_write_key(s->config_path, "server", "token", qtok);
            free(s->cfg->server_token);
            s->cfg->server_token = volly_strdup(new_tok);
            win_settings_refresh_pair_qr(s);
            if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
            snprintf(s->net_action_msg, sizeof(s->net_action_msg), "Token rotated & QR updated!");
        }
    } else {
        s->cfg->server_enabled = !s->cfg->server_enabled;
        if (s->config_path) volly_config_write_key(s->config_path, "server", "enabled",
                                                   s->cfg->server_enabled ? "true" : "false");
        if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        snprintf(s->net_action_msg, sizeof(s->net_action_msg),
                 s->cfg->server_enabled ? "Host server enabled!" : "Host server paused");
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
        if (s->config_path) volly_config_write_key(s->config_path, "remote", "enabled", "false");
        if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
        volly_mutex_lock(&s->probe_mu);
        snprintf(s->probe_status, sizeof(s->probe_status), "Disconnected  \xC2\xB7  Switched back to local model");
        volly_mutex_unlock(&s->probe_mu);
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
            if (p) volly_config_write_key(p, "audio", "noise_gate_db", tval);
            break;
        case WOID_PAUSE_MEDIA:
            s->cfg->audio_auto_pause_media = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "audio", "auto_pause_media", s->cfg->audio_auto_pause_media ? "true" : "false");
            break;
        case WOID_MIC_GAIN:
            s->cfg->audio_gain = dclamp(raw_val, 0.5, 3.0);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->audio_gain);
            if (p) volly_config_write_key(p, "audio", "gain", tval);
            break;
        case WOID_CEILING_DB:
            s->cfg->audio_ceiling_db = dclamp(raw_val, -18.0, -1.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg->audio_ceiling_db);
            if (p) volly_config_write_key(p, "audio", "ceiling_db", tval);
            break;
        case WOID_PREVIEW_ENABLED:
            s->cfg->preview_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "preview", "enabled", s->cfg->preview_enabled ? "true" : "false");
            break;
        case WOID_PREVIEW_INTERVAL:
            s->cfg->preview_interval_ms = iclamp((int)lrint(raw_val), 250, 1000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->preview_interval_ms);
            if (p) volly_config_write_key(p, "preview", "interval_ms", tval);
            break;
        case WOID_POSITION: {
            int idx = iclamp((int)lrint(raw_val), 0, 6);
            s->cfg->position = (VollyPosition)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kPosNames[idx]);
            if (p) volly_config_write_key(p, "hud", "position", tval);
            settings_reposition(s);
            break;
        }
        case WOID_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 5);
            const char *tname = kThemeNames[idx];
            const char *lang  = s->active_lang[0] ? s->active_lang : s->cfg->primary_language;
            if (volly_str_ieq(tname, "crimson")) {
                if (!volly_map_get(&s->cfg->named_themes, "crimson")) {
                    VollyNamedTheme *nt = (VollyNamedTheme *)calloc(1, sizeof(VollyNamedTheme));
                    if (nt) {
                        nt->count = 3;
                        nt->colors[0] = volly_strdup("#e81e34");
                        nt->colors[1] = volly_strdup("#ff4d5a");
                        nt->colors[2] = volly_strdup("#ff8590");
                        volly_map_set(&s->cfg->named_themes, "crimson", nt);
                    }
                    if (p) volly_config_write_key(p, "themes", "crimson", "[\"#e81e34\", \"#ff4d5a\", \"#ff8590\"]");
                }
                if (lang && *lang) {
                    char *lk = volly_utf8_tolower(lang);
                    if (p) volly_config_write_key(p, "language.themes", lk, "\"crimson\"");
                    volly_map_set(&s->cfg->lang_themes, lk, volly_strdup("crimson"));
                    free(lk);
                }
            } else {
                if (volly_str_ieq(tname, "custom") && s->cfg->custom_color_count < 3) {
                    custom_theme_seed_from_active(s);
                    custom_theme_sync_cfg(s);
                    char arr[96];
                    snprintf(arr, sizeof(arr), "[\"%s\", \"%s\", \"%s\"]",
                             s->cfg->custom_colors[0], s->cfg->custom_colors[1], s->cfg->custom_colors[2]);
                    if (p) volly_config_write_key(p, "hud", "custom_colors", arr);
                }
                volly_palette_parse(tname, &s->cfg->palette);
                snprintf(tval, sizeof(tval), "\"%s\"", tname);
                if (p) volly_config_write_key(p, "hud", "palette", tval);
                if (lang && *lang) {
                    char *lk = volly_utf8_tolower(lang);
                    if (p) volly_config_write_key(p, "language.themes", lk, tval);
                    volly_map_set(&s->cfg->lang_themes, lk, volly_strdup(tname));
                    free(lk);
                }
            }
            break;
        }
        case WOID_GLOW_INTENSITY:
            s->cfg->glow_intensity = dclamp(raw_val, 0.0, 1.8);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->glow_intensity);
            if (p) volly_config_write_key(p, "hud", "glow_intensity", tval);
            break;
        case WOID_CAPTIONS: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            s->cfg->preview_expressive = (VollyExpressiveMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCapNames[idx]);
            if (p) volly_config_write_key(p, "preview", "expressive_text", tval);
            break;
        }
        case WOID_EDGE_MARGIN:
            s->cfg->edge_margin_px = iclamp((int)lrint(raw_val), 8, 64);
            snprintf(tval, sizeof(tval), "%d", s->cfg->edge_margin_px);
            if (p) volly_config_write_key(p, "hud", "edge_margin_px", tval);
            break;
        case WOID_SIDE_MARGIN:
            s->cfg->side_margin_px = iclamp((int)lrint(raw_val), 8, 96);
            snprintf(tval, sizeof(tval), "%d", s->cfg->side_margin_px);
            if (p) volly_config_write_key(p, "hud", "side_margin_px", tval);
            break;
        case WOID_AUTO_HIDE:
            s->cfg->auto_hide_secs = dclamp(raw_val, 1.5, 10.0);
            fmt_toml_double(tval, sizeof(tval), "%.1f", s->cfg->auto_hide_secs);
            if (p) volly_config_write_key(p, "hud", "auto_hide_secs", tval);
            break;
        case WOID_HW_TIER: {
            int idx = iclamp((int)lrint(raw_val), 0, 3);
            if (idx == 3) {
                s->cfg->remote_enabled = true;
                if (p) volly_config_write_key(p, "remote", "enabled", "true");
            } else {
                s->cfg->remote_enabled = false;
                if (p) volly_config_write_key(p, "remote", "enabled", "false");
                VollyTierSpec sp = volly_hw_tier_spec((VollyHwTier)idx);
                free(s->cfg->llm_model);
                s->cfg->llm_model      = volly_strdup(sp.model_tag);
                s->cfg->llm_use_gpu    = sp.use_gpu;
                s->cfg->llm_gpu_layers = sp.gpu_layers;
                s->cfg->llm_n_ctx      = sp.n_ctx;
                if (p) {
                    snprintf(tval, sizeof(tval), "\"%s\"", sp.model_tag);
                    volly_config_write_key(p, "llm", "model", tval);
                    volly_config_write_key(p, "llm", "use_gpu", sp.use_gpu ? "true" : "false");
                    snprintf(tval, sizeof(tval), "%d", sp.gpu_layers);
                    volly_config_write_key(p, "llm", "gpu_layers", tval);
                    snprintf(tval, sizeof(tval), "%d", sp.n_ctx);
                    volly_config_write_key(p, "llm", "n_ctx", tval);
                }
            }
            break;
        }
        case WOID_REMOVE_MODELS: {
            int idx = iclamp((int)lrint(raw_val), 0, 1);
            if (idx == 1) {
                uint64_t freed = 0;
                int n = volly_hw_models_remove_local(&freed);
                snprintf(s->net_action_msg, sizeof(s->net_action_msg),
                         n > 0 ? "Removed %d file(s)  \xC2\xB7  Freed %.2f GB" : "No local cached GGUFs found",
                         n, (double)freed / (1024.0 * 1024.0 * 1024.0));
            }
            break;
        }
        case WOID_CLEANUP_MODE: {
            int idx = iclamp((int)lrint(raw_val), 0, 3);
            s->cfg->cleanup_mode = kCleanupModes[idx];
            snprintf(tval, sizeof(tval), "\"%s\"", kCleanupNames[idx]);
            if (p) volly_config_write_key(p, "llm", "cleanup_mode", tval);
            break;
        }
        case WOID_SPECULATIVE:
            s->cfg->llm_speculative = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "llm", "speculative", s->cfg->llm_speculative ? "true" : "false");
            break;
        case WOID_KV_CACHE: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            free(s->cfg->llm_kv_cache);
            s->cfg->llm_kv_cache = volly_strdup(kKvNames[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kKvNames[idx]);
            if (p) volly_config_write_key(p, "llm", "kv_cache", tval);
            break;
        }
        case WOID_APP_AWARE:
            s->cfg->app_aware = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "llm", "app_aware", s->cfg->app_aware ? "true" : "false");
            break;
        case WOID_IDLE_UNLOAD: {
            int secs = kIdleVals[iclamp((int)lrint(raw_val), 0, 4)];
            s->cfg->asr_idle_unload_secs = secs;
            s->cfg->llm_idle_unload_secs = secs;
            snprintf(tval, sizeof(tval), "%d", secs);
            if (p) {
                volly_config_write_key(p, "asr", "idle_unload_secs", tval);
                volly_config_write_key(p, "llm", "idle_unload_secs", tval);
            }
            break;
        }
        case WOID_ON_DEMAND:
            s->cfg->asr_on_demand_loading = (raw_val > 0.5);
            s->cfg->llm_on_demand_loading = s->cfg->asr_on_demand_loading;
            if (p) {
                volly_config_write_key(p, "asr", "on_demand_loading", s->cfg->asr_on_demand_loading ? "true" : "false");
                volly_config_write_key(p, "llm", "on_demand_loading", s->cfg->llm_on_demand_loading ? "true" : "false");
            }
            break;
        case WOID_GAME_MODE:
            s->cfg->game_mode_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "game_mode", "enabled", s->cfg->game_mode_enabled ? "true" : "false");
            break;
        case WOID_PRIMARY_LANG: {
            int idx = iclamp((int)lrint(raw_val), 0, 9);
            free(s->cfg->primary_language);
            s->cfg->primary_language = volly_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            if (p) volly_config_write_key(p, "language", "primary", tval);
            break;
        }
        case WOID_SECONDARY_LANG: {
            int idx = iclamp((int)lrint(raw_val), 0, 9);
            free(s->cfg->secondary_language);
            s->cfg->secondary_language = volly_strdup(kLangCodes[idx]);
            snprintf(tval, sizeof(tval), "\"%s\"", kLangCodes[idx]);
            if (p) volly_config_write_key(p, "language", "secondary", tval);
            break;
        }
        case WOID_PRIMARY_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 5);
            const char *l = s->cfg->primary_language ? s->cfg->primary_language : "en";
            volly_map_set(&s->cfg->lang_themes, l, volly_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            if (p) volly_config_write_key(p, "language.themes", l, tval);
            break;
        }
        case WOID_SECONDARY_THEME: {
            int idx = iclamp((int)lrint(raw_val), 0, 5);
            const char *l = s->cfg->secondary_language ? s->cfg->secondary_language : "tr";
            volly_map_set(&s->cfg->lang_themes, l, volly_strdup(kThemeNames[idx]));
            snprintf(tval, sizeof(tval), "\"%s\"", kThemeNames[idx]);
            if (p) volly_config_write_key(p, "language.themes", l, tval);
            break;
        }
        case WOID_WAKE_ENABLED:
            s->cfg->wake_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "wake", "enabled", s->cfg->wake_enabled ? "true" : "false");
            break;
        case WOID_WAKE_THRESHOLD:
            s->cfg->wake_threshold = dclamp(raw_val, 0.25, 0.85);
            fmt_toml_double(tval, sizeof(tval), "%.2f", s->cfg->wake_threshold);
            if (p) volly_config_write_key(p, "wake", "threshold", tval);
            break;
        case WOID_WAKE_VERIFY:
            s->cfg->wake_verify_audio = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "wake", "verify_audio", s->cfg->wake_verify_audio ? "true" : "false");
            break;
        case WOID_WAKE_COOLDOWN:
            s->cfg->wake_cooldown_ms = iclamp((int)lrint(raw_val), 500, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->wake_cooldown_ms);
            if (p) volly_config_write_key(p, "wake", "cooldown_ms", tval);
            break;
        case WOID_AUTO_STOP:
            s->cfg->auto_stop_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "wake", "auto_stop", s->cfg->auto_stop_enabled ? "true" : "false");
            break;
        case WOID_SILENCE_MS:
            s->cfg->auto_stop_silence_ms = iclamp((int)lrint(raw_val), 1200, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->auto_stop_silence_ms);
            if (p) volly_config_write_key(p, "wake", "auto_stop_silence_ms", tval);
            break;
        case WOID_MAX_WAIT_MS:
            s->cfg->auto_stop_max_wait_ms = iclamp((int)lrint(raw_val), 3000, 20000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->auto_stop_max_wait_ms);
            if (p) volly_config_write_key(p, "wake", "auto_stop_max_wait_ms", tval);
            break;
        case WOID_AUTO_STOP_TOGGLE:
            s->cfg->auto_stop_on_toggle = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "wake", "auto_stop_on_toggle", s->cfg->auto_stop_on_toggle ? "true" : "false");
            break;
        case WOID_VOICE_CMDS:
            s->cfg->commands_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "commands", "enabled", s->cfg->commands_enabled ? "true" : "false");
            break;
        case WOID_TRAILING_SEND:
            s->cfg->commands_trailing_send = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "commands", "trailing_send", s->cfg->commands_trailing_send ? "true" : "false");
            break;
        case WOID_TRAILING_SPACE:
            s->cfg->asr_trailing_space = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "asr", "trailing_space", s->cfg->asr_trailing_space ? "true" : "false");
            break;
        case WOID_RESTORE_CLIP:
            s->cfg->asr_restore_clipboard = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "asr", "restore_clipboard", s->cfg->asr_restore_clipboard ? "true" : "false");
            break;
        case WOID_MAX_RECORD: {
            int idx = iclamp((int)lrint(raw_val), 0, 4);
            s->cfg->asr_max_duration_secs = kMaxRecVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg->asr_max_duration_secs);
            if (p) volly_config_write_key(p, "asr", "max_duration_secs", tval);
            break;
        }
        case WOID_DOUBLE_TAP:
            s->cfg->double_tap_ms = iclamp((int)lrint(raw_val), 200, 800);
            snprintf(tval, sizeof(tval), "%d", s->cfg->double_tap_ms);
            if (p) volly_config_write_key(p, "hud", "double_tap_ms", tval);
            break;
        case WOID_HIST_RAM:
            s->cfg->history_ram_limit = kRamVals[iclamp((int)lrint(raw_val), 0, 7)];
            snprintf(tval, sizeof(tval), "%d", s->cfg->history_ram_limit);
            if (p) volly_config_write_key(p, "history", "ram_limit", tval);
            break;
        case WOID_HIST_DISK: {
            int idx = iclamp((int)lrint(raw_val), 0, 7);
            if (idx == 0) {
                s->cfg->history_disk_enabled = false;
                if (p) volly_config_write_key(p, "history", "disk_enabled", "false");
            } else {
                s->cfg->history_disk_enabled = true;
                s->cfg->history_disk_limit   = kDiskVals[idx];
                if (p) {
                    volly_config_write_key(p, "history", "disk_enabled", "true");
                    snprintf(tval, sizeof(tval), "%d", s->cfg->history_disk_limit);
                    volly_config_write_key(p, "history", "disk_limit", tval);
                }
            }
            break;
        }
        case WOID_SRV_ENABLED:
            s->cfg->server_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "server", "enabled", s->cfg->server_enabled ? "true" : "false");
            if (s->cfg->server_enabled) win_settings_refresh_pair_qr(s);
            break;
        case WOID_PAIR_HOST:
            s->pair_host_idx = iclamp((int)lrint(raw_val), 0, 2);
            break;
        case WOID_PAIR_REMOTE:
            s->pair_remote_idx = iclamp((int)lrint(raw_val), 0, 2);
            break;
        case WOID_SRV_PORT:
            s->cfg->server_port = iclamp((int)lrint(raw_val), 1024, 65535);
            snprintf(tval, sizeof(tval), "%d", s->cfg->server_port);
            if (p) volly_config_write_key(p, "server", "port", tval);
            win_settings_refresh_pair_qr(s);
            break;
        case WOID_REM_CODEC: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            s->cfg->remote_codec = (VollyNetCodec)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCodecNames[idx]);
            if (p) volly_config_write_key(p, "remote", "codec", tval);
            break;
        }
        case WOID_SRV_WAKE:
            s->cfg->server_allow_wake_from_idle = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "server", "allow_wake_from_idle",
                                          s->cfg->server_allow_wake_from_idle ? "true" : "false");
            break;
        case WOID_SRV_GAME_PAUSE:
            s->cfg->server_pause_in_game_mode = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "server", "pause_in_game_mode",
                                          s->cfg->server_pause_in_game_mode ? "true" : "false");
            break;
        case WOID_REM_FALLBACK:
            s->cfg->remote_auto_fallback = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "remote", "auto_fallback",
                                          s->cfg->remote_auto_fallback ? "true" : "false");
            break;
    }
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void settings_step_value(WinSettings *s, int dir) {
    const WinSettingOpt *opt = current_opt(s);
    double cur = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_BOOL) settings_save_and_apply(s, opt, cur > 0.5 ? 0.0 : 1.0);
    else if (opt->kind == WOPT_CHOICE) {
        int n = opt_choice_count(opt->id);
        settings_save_and_apply(s, opt, (double)(((int)lrint(cur) + dir + n) % n));
    } else {
        settings_save_and_apply(s, opt, dclamp(cur + (double)dir * opt->step_v, opt->min_v, opt->max_v));
    }
}

/* ---------- GPU Previews & Rendering ---------- */

static void draw_position_preview(WinSettings *s, float cx, float cy, VollyPosition pos, VollyGlowRgb ac, float alpha) {
    const float w = 88.0f, h = 50.0f;
    float x0 = cx - w * 0.5f, y0 = cy - h * 0.5f;
    volly_gpu_fill_rrect(s->gpu, x0, y0, w, h, 9.0f, 0.04f, 0.05f, 0.08f, 0.58f * alpha);
    volly_gpu_stroke_rrect(s->gpu, x0, y0, w, h, 9.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.16f * alpha);

    static const float pts[7][2] = {
        { 0.50f, 0.80f }, { 0.18f, 0.80f }, { 0.82f, 0.80f },
        { 0.50f, 0.20f }, { 0.18f, 0.20f }, { 0.82f, 0.20f },
        { 0.50f, 0.50f },
    };
    for (int i = 0; i < 7; i++) {
        float px = x0 + pts[i][0] * w, py = y0 + pts[i][1] * h;
        if ((int)pos == i) {
            volly_gpu_draw_aura(s->gpu, px, py, 16.0f, 11.0f, ac, alpha);
            volly_gpu_fill_rrect(s->gpu, px - 9.0f, py - 2.6f, 18.0f, 5.2f, 2.6f,
                                 (float)(ac.r * 0.5 + 0.5), (float)(ac.g * 0.5 + 0.5), (float)(ac.b * 0.5 + 0.5), 0.98f * alpha);
        } else {
            volly_gpu_fill_circle(s->gpu, px, py, 2.2f, 0.85f, 0.90f, 0.94f, 0.30f * alpha);
        }
    }
}

static void draw_captions_preview(WinSettings *s, float cx, float cy, VollyExpressiveMode mode, float alpha) {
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
        if (mode != VOLLY_EXPR_OFF) {
            double u = kVol[i];
            dip = (float)volly_expressive_px(u, min_px, max_px, curve);
            wt  = volly_expressive_weight(u, curve);
        }
        float b = 14.0f;
        volly_gpu_measure_text(s->gpu, kWords[i], dip, wt, &widths[i], NULL, &b);
        if (b > max_b) max_b = b;
        total_w += widths[i] + (i > 0 ? 8.0f : 0.0f);
    }

    float cur_x  = cx - total_w * 0.5f;
    float base_y = cy + max_b * 0.42f;
    for (int i = 0; i < 5; i++) {
        float wa = (mode == VOLLY_EXPR_OFF) ? alpha : (alpha * (float)(0.76 + 0.24 * kVol[i]));
        if (mode == VOLLY_EXPR_CHAR) {
            size_t len = strlen(kWords[i]);
            float lx = cur_x;
            for (size_t c = 0; c < len; c++) {
                double t    = (len > 1) ? ((double)c / (double)(len - 1)) : 0.5;
                double u    = dclamp(kVol[i] * (0.72 + 0.36 * sin(t * M_PI)), 0.0, 1.0);
                float  dip  = (float)volly_expressive_px(u, min_px, max_px, curve);
                int    wt   = volly_expressive_weight(u, curve);
                char chs[2] = { kWords[i][c], '\0' };
                float cw = 0.0f;
                volly_gpu_measure_text(s->gpu, chs, dip, wt, &cw, NULL, NULL);
                volly_gpu_draw_text_baseline(s->gpu, chs, lx, base_y, dip, wt, 1.0f, 0.98f, 0.99f, 1.0f, wa, true);
                lx += cw;
            }
            cur_x = lx + 8.0f;
        } else {
            float dip = 19.0f;
            int wt = 500;
            if (mode == VOLLY_EXPR_WORD) {
                double u = kVol[i];
                dip = (float)volly_expressive_px(u, min_px, max_px, curve);
                wt  = volly_expressive_weight(u, curve);
            }
            volly_gpu_draw_text_baseline(s->gpu, kWords[i], cur_x, base_y, dip, wt, 1.0f, 0.98f, 0.99f, 1.0f, wa, true);
            cur_x += widths[i] + 8.0f;
        }
    }
}

static void draw_mini_waveform_preview(WinSettings *s, float cx, float cy, const VollyGlowRgb cols[3], float alpha) {
    double vals[SET_VOICE_BARS];
    double vmix = dclamp(s->meter_spring.value * 2.2, 0.0, 1.0);
    for (int i = 0; i < SET_VOICE_BARS; i++) {
        double env  = sin((double)i / (double)(SET_VOICE_BARS - 1) * M_PI);
        double idle = 0.14 + 0.34 * env * (0.5 + 0.5 * sin(s->anim_time * 3.4 + (double)i * 0.42));
        double live = 0.10 + 0.90 * dclamp(s->voice_bars[i], 0.0, 1.0) * (0.45 + 0.55 * env);
        vals[i] = idle * (1.0 - vmix) + fmax(idle * 0.35, live) * vmix;
    }
    volly_gpu_draw_waveform(s->gpu, cx, cy, 216.0f, 26.0f, vals, SET_VOICE_BARS, cols, s->anim_time, alpha);
}

static void draw_custom_color_orbs(WinSettings *s, float cx, float cy, float alpha, bool orbs_focused) {
    if (alpha <= 0.01f) return;
    double lens = s->custom_stop_lens.value;
    const float spacing = 78.0f;
    for (int i = 0; i < 3; i++) {
        double delta = (double)i - lens;
        double mag   = exp(-delta * delta * 1.4);
        float  ox    = cx + ((float)i - 1.0f) * spacing;
        VollyGlowRgb c = volly_gpu_hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);
        float r = (float)(7.5 + (orbs_focused ? 4.8 : 3.2) * mag);
        float a = (float)(0.55 + 0.45 * mag) * alpha;

        volly_gpu_draw_aura(s->gpu, ox, cy, (float)(24.0 + 10.0 * mag), (float)(20.0 + 8.0 * mag), c, a * (float)(0.85 + 0.35 * mag));
        volly_gpu_fill_circle(s->gpu, ox, cy, r, (float)c.r, (float)c.g, (float)c.b, 0.96f * a);
        if (mag > 0.25) {
            volly_gpu_stroke_circle(s->gpu, ox, cy, r + (orbs_focused ? 3.0f : 2.0f), orbs_focused ? 1.8f : 1.2f,
                                    1.0f, 1.0f, 1.0f, (float)((orbs_focused ? 0.85 : 0.42) * mag) * alpha);
        }
        volly_gpu_draw_text(s->gpu, kStopLabels[i], ox, cy + r + 11.0f, 0, 12.0f, 600,
                            (float)(0.90 + 0.14 * mag), 0.0f,
                            (float)(0.88 + 0.12 * mag), (float)(0.91 + 0.09 * mag), (float)(0.95 + 0.05 * mag),
                            (float)(0.48 + 0.52 * mag) * alpha, true);
    }
}

static void draw_option_row_pass(
    WinSettings *s, int cat_idx, double opt_val, float opt_cx, float wheel_y, bool above,
    VollyGlowRgb ac, float alpha, float x_shift, float extra_blur, float row_scale, float foc_a
) {
    if (alpha <= 0.01f) return;
    const WinSettingCat *cat = &kCats[cat_idx];
    for (int i = 0; i < cat->opt_count; i++) {
        double rel = (double)i - opt_val;
        double d   = fabs(rel);
        if (d > 3.2) continue;

        float ox      = opt_cx + (float)(rel * SET_OPT_SPACING) + x_shift;
        double focus  = exp(-d * d * 2.0);
        float sc      = (float)(0.82 + 0.18 * focus) * row_scale;
        /* Continuous GPU Gaussian sigma (0.0 at center -> silky soft bokeh on flanks!) */
        float d_sig   = (float)dclamp((d - 0.72) / 1.25, 0.0, 1.0) * 2.2f;
        float sigma   = fmaxf(d_sig, extra_blur);
        float fade    = (float)exp(-d * 0.34) * alpha;

        if (focus > 0.25 && foc_a > 0.05f && extra_blur < 0.8f) {
            volly_gpu_draw_aura(s->gpu, ox, wheel_y, 68.0f, 20.0f, ac, alpha * (float)focus * foc_a);
        }
        volly_gpu_draw_text(s->gpu, cat->opts[i].label, ox, wheel_y - (above ? 7.0f : -7.0f),
                            0, 18.5f, 600, sc, sigma, 0.98f, 0.99f, 1.0f, fade, true);

        char vbuf[48];
        opt_format_value(s, &cat->opts[i], vbuf, sizeof(vbuf));
        float vr = (float)(0.82 + (ac.r - 0.82) * focus);
        float vg = (float)(0.87 + (ac.g - 0.87) * focus);
        float vb = (float)(0.91 + (ac.b - 0.91) * focus);
        volly_gpu_draw_text(s->gpu, vbuf, ox, wheel_y + (above ? 13.0f : -13.0f),
                            0, 13.5f, 600, (float)(0.88 + 0.12 * focus) * row_scale, sigma,
                            vr, vg, vb, fade * (float)(0.72 + 0.24 * focus), true);
    }
}

static void settings_render_frame(WinSettings *s) {
    if (!s || !s->gpu) return;
    float ep = (float)dclamp(s->enter_spring.value, 0.0, 1.0);
    if (!volly_gpu_begin_frame(s->gpu)) return;
    if (ep <= 0.005f) { volly_gpu_end_frame(s->gpu, false); return; }

    if (!s->cat_w_measured) {
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            float mw = 50.0f;
            volly_gpu_measure_text(s->gpu, kCats[i].name, 16.0f, 600, &mw, NULL, NULL);
            s->cat_base_w[i] = (double)mw;
        }
        s->cat_w_measured = true;
    }

    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    bool above = settings_places_above(s);
    float dir  = above ? -1.0f : 1.0f;

    float pill_w = (float)(floor((s->pill_w_spring.value + s->pill_kick.value) * 0.5 + 0.5) * 2.0);
    if (pill_w < 220.0f) pill_w = 220.0f;
    float pill_h = (float)SET_PILL_H;

    float em = fmaxf(4.0f, (float)(s->cfg ? s->cfg->edge_margin_px : 26) - 20.0f * (1.0f - ep));
    float sm = (float)(s->cfg ? s->cfg->side_margin_px : 28);
    float px0 = (pos == VOLLY_POS_BOTTOM_LEFT || pos == VOLLY_POS_TOP_LEFT) ? sm
              : ((pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT) ? ((float)s->logical_w - sm - pill_w)
                                                                               : (((float)s->logical_w - pill_w) * 0.5f));
    float py0 = (pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT) ? em
              : ((pos == VOLLY_POS_CENTER) ? ((float)s->logical_h - 96.0f - pill_h) : ((float)s->logical_h - em - pill_h));
    float pill_cx = px0 + pill_w * 0.5f;
    float pill_cy = py0 + pill_h * 0.5f;
    s->last_pill_x0 = px0; s->last_pill_y0 = py0; s->last_pill_w = pill_w;

    VollyGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    VollyGlowRgb ac = {
        dclamp(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    /* 1. GPU ambient bezel glow */
    VollyGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)s->logical_w;
    gp.surf_h         = (double)s->logical_h;
    gp.pill_w         = (double)pill_w;
    gp.pill_h         = (double)pill_h;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = pos;
    gp.mode           = VOLLY_GLOW_RECORDING;
    gp.palette[0]     = cols[0]; gp.palette[1] = cols[1]; gp.palette[2] = cols[2];
    gp.glow_intensity = s->cfg ? s->cfg->glow_intensity : 1.0;
    gp.enter_progress = (double)ep;
    gp.voice_level    = s->mic_stream ? dclamp(0.22 + 0.78 * s->meter_spring.value, 0.22, 1.0) : 0.22;
    gp.anim_time      = s->anim_time;
    volly_glow_render_bgra(s->glow_small, SET_GLOW_W, SET_GLOW_H, &gp);
    volly_gpu_draw_glow_bgra(s->gpu, s->glow_small, SET_GLOW_W, SET_GLOW_H, (float)s->logical_w, (float)s->logical_h);

    float ed  = (float)dclamp(s->edit_spring.value, 0.0, 1.0);
    float foc = (float)dclamp(s->focus_spring.value, 0.0, 1.0);
    float br  = (1.0f - ed) * ep;
    float ea  = ed * ep;
    float opt_cx = (float)dclamp((double)pill_cx, 280.0, (double)s->logical_w - 280.0);
    const WinSettingOpt *opt = current_opt(s);

    /* 2. Smooth GPU readability mist */
    volly_gpu_draw_mist(s->gpu, opt_cx, pill_cy + dir * 64.0f, 500.0f, 82.0f, 0.90f * ep);

    /* 3. Browse floating option wheel (continuous GPU Gaussian blur!) */
    if (br > 0.01f) {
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
                                 out_a, out_x, fmaxf(foc_blur, (float)(swap_t * 2.2)), row_scale, foc);
        }
        float in_a = (swap_mov ? (float)pow(swap_t, 0.85) : 1.0f) * row_alpha;
        float in_x = swap_mov ? ((float)s->cat_swap_dir * 42.0f * (float)(1.0 - swap_t)) : 0.0f;
        float in_b = fmaxf(foc_blur, swap_mov ? (float)((1.0 - swap_t) * 2.1) : 0.0f);
        draw_option_row_pass(s, s->cat_idx, s->opt_spring.value, opt_cx, wheel_y, above, ac,
                             in_a, in_x, in_b, row_scale, foc);
    }

    /* 4. Edit Mode pure live visual previews */
    if (ea > 0.01f) {
        float prev_y = pill_cy + dir * (66.0f - (1.0f - ed) * 14.0f);
        if (opt->id == WOID_EDGE_MARGIN) {
            float edge_y = above ? (float)s->logical_h : 0.0f;
            float p_edge = above ? (pill_cy + pill_h * 0.5f + 2.0f) : (pill_cy - pill_h * 0.5f - 2.0f);
            float ly0 = fminf(p_edge, edge_y), ly1 = fmaxf(p_edge, edge_y);
            volly_gpu_fill_rrect(s->gpu, pill_cx - 0.9f, ly0, 1.8f, ly1 - ly0, 0.9f, (float)ac.r, (float)ac.g, (float)ac.b, 0.88f * ea);
            volly_gpu_fill_rrect(s->gpu, pill_cx - 6.0f, p_edge - 0.9f, 12.0f, 1.8f, 0.9f, (float)ac.r, (float)ac.g, (float)ac.b, 0.88f * ea);
            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "\xE2\x86\x95  %d px", s->cfg ? s->cfg->edge_margin_px : 26);
            volly_gpu_draw_text(s->gpu, rtxt, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        } else if (opt->id == WOID_POSITION) {
            draw_position_preview(s, opt_cx, prev_y + dir * 10.0f, pos, ac, ea);
        } else if (opt->id == WOID_CAPTIONS) {
            draw_captions_preview(s, opt_cx, prev_y, s->cfg ? s->cfg->preview_expressive : VOLLY_EXPR_CHAR, ea);
        } else if (opt->id == WOID_THEME || opt->id == WOID_GLOW_INTENSITY ||
                   opt->id == WOID_PRIMARY_THEME || opt->id == WOID_SECONDARY_THEME) {
            float st = (opt->id == WOID_THEME) ? (float)dclamp(s->custom_studio_spring.value, 0.0, 1.0) : 0.0f;
            if (st > 0.01f) {
                volly_gpu_draw_mist(s->gpu, opt_cx, pill_cy + dir * 88.0f, 340.0f, 74.0f, 0.72f * st * ea);
                draw_custom_color_orbs(s, opt_cx, pill_cy + dir * (60.0f + 6.0f * st), ea * st, s->custom_row == 3);
                draw_mini_waveform_preview(s, opt_cx, pill_cy + dir * (114.0f + 4.0f * st), cols, ea);
            } else {
                draw_mini_waveform_preview(s, opt_cx, prev_y, cols, ea);
            }
        } else if (opt->id == WOID_CLEANUP_MODE) {
            VollyCleanupMode cm = s->cfg ? s->cfg->cleanup_mode : VOLLY_CLEANUP_FAITHFUL;
            const char *ex = (cm == VOLLY_CLEANUP_POLISHED)
                ? "\"uh the thing is fix the fix the bug, so yeah\"  \xE2\x86\x92  \"Fix the bug.\""
                : ((cm == VOLLY_CLEANUP_FAITHFUL)
                    ? "\"uh fix the bug\"  \xE2\x86\x92  \"Fix the bug.\""
                    : ((cm == VOLLY_CLEANUP_MINIMAL)
                        ? "\"uh fix the bug\"  \xE2\x86\x92  \"Uh, fix the bug.\""
                        : "\"uh fix the bug\"  \xE2\x86\x92  \"uh fix the bug\""));
            volly_gpu_draw_text(s->gpu, ex, opt_cx, prev_y, 0, 17.0f, 600, 1.0f, 0.0f, (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_HW_TIER) {
            int ti = current_hw_tier_idx(s->cfg);
            char sp[180];
            if (ti == 3) {
                volly_mutex_lock(&s->probe_mu);
                bool has_p = (s->probe_status[0] != '\0');
                char pbuf[160];
                volly_strlcpy(pbuf, s->probe_status, sizeof(pbuf));
                volly_mutex_unlock(&s->probe_mu);
                if (has_p) {
                    volly_strlcpy(sp, pbuf, sizeof(sp));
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
            volly_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_REMOVE_MODELS) {
            char sp[128];
            if (s->net_action_msg[0]) {
                volly_strlcpy(sp, s->net_action_msg, sizeof(sp));
            } else {
                int cnt = 0;
                uint64_t bytes = volly_hw_models_disk_bytes(&cnt);
                snprintf(sp, sizeof(sp), "%d cached GGUF(s)  \xC2\xB7  %.2f GB",
                         cnt, (double)bytes / (1024.0 * 1024.0 * 1024.0));
            }
            volly_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_PAIR_HOST) {
            if (!s->pair_qr_valid) win_settings_refresh_pair_qr(s);
            float card_sz = 132.0f;
            float card_cy = pill_cy + dir * (104.0f - (1.0f - ed) * 16.0f);
            float card_x0 = opt_cx - 172.0f;
            float card_y0 = card_cy - card_sz * 0.5f;

            volly_gpu_draw_mist(s->gpu, opt_cx, card_cy, 440.0f, 168.0f, 0.84f * ea);
            if (s->pair_qr_valid && s->pair_qr.size > 0) {
                volly_gpu_fill_rrect(s->gpu, card_x0, card_y0, card_sz, card_sz, 10.0f, 0.98f, 0.99f, 1.0f, 0.97f * ea);
                float qz   = 8.0f;
                float cell = (card_sz - qz * 2.0f) / (float)s->pair_qr.size;
                for (int qy = 0; qy < s->pair_qr.size; qy++) {
                    for (int qx = 0; qx < s->pair_qr.size; qx++) {
                        if (volly_qr_get(&s->pair_qr, qx, qy)) {
                            volly_gpu_fill_rrect(s->gpu, card_x0 + qz + (float)qx * cell,
                                                 card_y0 + qz + (float)qy * cell,
                                                 cell + 0.15f, cell + 0.15f, 0.0f,
                                                 0.05f, 0.06f, 0.08f, ea);
                        }
                    }
                }
            }
            float tx = card_x0 + card_sz + 20.0f;
            char ep_line[96], fp_line[64];
            snprintf(ep_line, sizeof(ep_line), "wss://%s:%d  \xC2\xB7  %s",
                     s->pair_ip[0] ? s->pair_ip : "127.0.0.1",
                     (s->cfg && s->cfg->server_port > 0) ? s->cfg->server_port : 7878,
                     (s->cfg && s->cfg->server_enabled) ? "Live" : "Paused");
            snprintf(fp_line, sizeof(fp_line), "Pin  %.8s : %.8s", s->pair_fp, s->pair_fp + 8);
            const char *hint = s->net_action_msg[0] ? s->net_action_msg : "Scan QR on phone  \xC2\xB7  Enter to Copy Link";
            volly_gpu_draw_text(s->gpu, ep_line, tx, card_cy - 24.0f, -1, 16.0f, 700, 1.0f, 0.0f, 0.96f, 0.98f, 1.0f, ea, true);
            volly_gpu_draw_text(s->gpu, fp_line, tx, card_cy, -1, 14.5f, 500, 1.0f, 0.0f, 0.76f, 0.82f, 0.89f, ea * 0.90f, true);
            volly_gpu_draw_text(s->gpu, hint, tx, card_cy + 24.0f, -1, 14.5f, 600, 1.0f, 0.0f, (float)ac.r, (float)ac.g, (float)ac.b, ea, true);
        } else if (opt->id == WOID_PAIR_REMOTE) {
            char line[180];
            volly_mutex_lock(&s->probe_mu);
            bool has_p = (s->probe_status[0] != '\0');
            if (has_p) volly_strlcpy(line, s->probe_status, sizeof(line));
            volly_mutex_unlock(&s->probe_mu);
            if (!has_p) {
                if (s->cfg && s->cfg->remote_host && *s->cfg->remote_host) {
                    snprintf(line, sizeof(line), "Paired -> wss://%s:%d  \xC2\xB7  Enter to Paste, Test, or Disconnect",
                             s->cfg->remote_host, s->cfg->remote_port > 0 ? s->cfg->remote_port : 7878);
                } else {
                    snprintf(line, sizeof(line), "Copy pairing link on host, then press Enter on Paste & Pair (or Ctrl+V)");
                }
            }
            volly_gpu_draw_text(s->gpu, line, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f,
                                has_p ? (float)ac.r : 0.94f, has_p ? (float)ac.g : 0.97f, has_p ? (float)ac.b : 0.99f, ea, true);
        } else if (opt->id == WOID_SRV_ENABLED || opt->id == WOID_SRV_PORT) {
            char ip[64] = "127.0.0.1";
            volly_net_local_ipv4(ip, sizeof(ip));
            char sp[160];
            bool en = s->cfg && s->cfg->server_enabled;
            if (en) {
                snprintf(sp, sizeof(sp), "wss://%s:%d  \xC2\xB7  TLS 1.3  \xC2\xB7  Open Pair Device for QR & Link",
                         ip, s->cfg->server_port > 0 ? s->cfg->server_port : 7878);
            } else {
                snprintf(sp, sizeof(sp), "Server off  \xC2\xB7  Enable to stream from phone or desktop");
            }
            volly_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f,
                                en ? (float)ac.r : 0.88f, en ? (float)ac.g : 0.92f, en ? (float)ac.b : 0.96f, ea, true);
        } else if (opt->id == WOID_REM_CODEC) {
            VollyNetCodec nc = s->cfg ? s->cfg->remote_codec : VOLLY_NET_CODEC_AUTO;
            const char *sp = (nc == VOLLY_NET_CODEC_AUTO)
                ? "Auto: LAN PCM16 (32 KB/s)  \xC2\xB7  WAN Opus (24 kbps)"
                : ((nc == VOLLY_NET_CODEC_PCM16)
                    ? "Lossless 16 kHz PCM16  \xC2\xB7  32 KB/s  (0 ms codec)"
                    : "Opus VOIP 24 kbps  \xC2\xB7  ~12\xC3\x97 smaller for 5G/WAN");
            volly_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_KV_CACHE) {
            int ki = find_str_idx(kKvNames, 3, s->cfg ? s->cfg->llm_kv_cache : "f16");
            const char *sp = (ki == 0) ? "~50 MB KV  \xC2\xB7  Full precision"
                           : ((ki == 1) ? "~28 MB KV  \xC2\xB7  8-bit quantized" : "~16 MB KV  \xC2\xB7  4-bit quantized");
            volly_gpu_draw_text(s->gpu, sp, opt_cx, prev_y, 0, 16.0f, 600, 1.0f, 0.0f, 0.94f, 0.97f, 0.99f, ea, true);
        } else if (opt->id == WOID_SIDE_MARGIN) {
            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "\xE2\x86\x94  %d px", s->cfg ? s->cfg->side_margin_px : 28);
            volly_gpu_draw_text(s->gpu, rtxt, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        } else if (opt->uses_mic_meter) {
            double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
            bool speech = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
            char mline[64];
            snprintf(mline, sizeof(mline), "%.0f dB  \xC2\xB7  %s", live_db, speech ? "Speech" : "Gated");
            volly_gpu_draw_text(s->gpu, mline, opt_cx, prev_y, 0, 17.0f, 600, 1.0f, 0.0f,
                                speech ? (float)ac.r : 0.84f, speech ? (float)ac.g : 0.89f, speech ? (float)ac.b : 0.93f, ea, true);
        } else {
            volly_gpu_draw_text(s->gpu, opt->label, opt_cx, prev_y, 0, 18.5f, 600, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ea, true);
        }
    }

    /* 5. Single Frosted Smoked-Obsidian Glass Pill + GPU Gaussian Drop Shadow */
    volly_gpu_draw_frosted_pill(s->gpu, px0, py0, pill_w, pill_h, ep);

    /* 5A. Browse Rail inside pill: proportional edge-to-edge spacing + silky Dock wave + clipped bottom glow! */
    if (br > 0.01f) {
        double rail_hi = 1.0 - 0.30 * (double)foc;
        double lens    = s->cat_lens.value;
        double dock_k  = 1.0 - 0.35 * (double)foc;
        double scs[SET_CAT_COUNT], mags[SET_CAT_COUNT], vis_w[SET_CAT_COUNT], sum_w = 0.0;

        for (int i = 0; i < SET_CAT_COUNT; i++) {
            double delta = (double)i - lens;
            mags[i]  = exp(-delta * delta * 1.15);
            scs[i]   = 0.88 + (0.16 + 0.12 * dock_k) * mags[i];
            vis_w[i] = s->cat_base_w[i] * scs[i];
            sum_w   += vis_w[i];
        }
        double pad_x = 24.0;
        double gap   = ((double)pill_w - pad_x * 2.0 - sum_w) / (double)(SET_CAT_COUNT - 1);
        if (gap < 10.0) { gap = 10.0; pad_x = ((double)pill_w - (sum_w + gap * (double)(SET_CAT_COUNT - 1))) * 0.5; }
        double cur_x = (double)px0 + pad_x;
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            s->cat_slot_cx[i] = cur_x + vis_w[i] * 0.5;
            cur_x += vis_w[i] + gap;
        }

        volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            double gw = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            if (gw <= 0.01) continue;
            float ga    = (float)(gw * rail_hi * (double)br);
            float gw_rx = (float)fmax(34.0, vis_w[i] * 0.62 + 12.0);
            volly_gpu_draw_aura(s->gpu, (float)s->cat_slot_cx[i], py0 + pill_h + 2.0f, gw_rx + 14.0f, 26.0f, cols[0], ga * 0.95f);
            volly_gpu_draw_aura(s->gpu, (float)s->cat_slot_cx[i], py0 + pill_h + 2.0f, gw_rx * 0.72f, 15.0f, ac,      ga * 1.05f);
        }
        volly_gpu_pop_pill_clip(s->gpu);

        for (int i = 0; i < SET_CAT_COUNT; i++) {
            double gw = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            float a   = (float)((0.38 + 0.62 * gw) * rail_hi * (double)br);
            volly_gpu_draw_text(s->gpu, kCats[i].name, (float)s->cat_slot_cx[i],
                                pill_cy - (float)(1.4 * mags[i] * dock_k), 0, 16.0f, 600,
                                (float)scs[i], 0.0f,
                                (float)(0.88 + 0.12 * gw), (float)(0.91 + 0.09 * gw), (float)(0.95 + 0.05 * gw), a, false);
        }
    }

    /* 5B. Edit Mode inside morphed pill */
    if (ea > 0.01f) {
        float st = (float)dclamp(s->custom_studio_spring.value, 0.0, 1.0);
        if (st > 0.01f && opt->id == WOID_THEME) {
            float sa = ea * st;
            int si = iclamp(s->custom_stop, 0, 2);
            int ch = iclamp(s->custom_row, 0, 2);
            bool pill_active = (s->custom_row < 3);
            float dim = pill_active ? 1.0f : 0.52f;
            VollyGlowRgb cur_rgb = volly_gpu_hsl_to_rgb(s->custom_h[si], s->custom_s[si], s->custom_l[si]);
            char hex_buf[16];
            rgb_to_hex(cur_rgb, hex_buf);
            for (int k = 1; k < 7; k++) if (hex_buf[k] >= 'a' && hex_buf[k] <= 'f') hex_buf[k] = (char)(hex_buf[k] - 'a' + 'A');

            for (int r = 0; r < 3; r++) {
                float dy = pill_cy + ((float)r - 1.0f) * 6.5f;
                bool active_r = (pill_active && s->custom_row == r);
                volly_gpu_fill_circle(s->gpu, px0 + 18.0f, dy, active_r ? 2.4f : 1.5f,
                                      active_r ? (float)(cur_rgb.r * 0.4 + 0.6) : 0.78f,
                                      active_r ? (float)(cur_rgb.g * 0.4 + 0.6) : 0.84f,
                                      active_r ? (float)(cur_rgb.b * 0.4 + 0.6) : 0.90f,
                                      (active_r ? 0.95f : 0.30f) * sa);
            }
            volly_gpu_draw_text(s->gpu, kChanLabels[ch], px0 + 30.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f,
                                0.96f, 0.98f, 1.0f, sa * dim, false);
            volly_gpu_draw_text(s->gpu, hex_buf, px0 + pill_w - 18.0f, pill_cy, +1, 13.5f, 700, 1.0f, 0.0f,
                                (float)(cur_rgb.r * 0.45 + 0.55), (float)(cur_rgb.g * 0.45 + 0.55), (float)(cur_rgb.b * 0.45 + 0.55),
                                sa * (0.75f + 0.25f * dim), false);

            float tx0 = px0 + 84.0f, tw = fmaxf(100.0f, pill_w - 178.0f);
            volly_gpu_fill_rrect_hsl_bar(s->gpu, tx0, pill_cy - 3.5f, tw, 7.0f, 3.5f,
                                         ch, s->custom_h[si], s->custom_s[si], s->custom_l[si], sa * dim);
            float frac = (ch == 0) ? (float)dclamp(s->custom_h[si] / 360.0, 0.0, 1.0)
                       : ((ch == 1) ? (float)dclamp(s->custom_s[si], 0.0, 1.0)
                                    : (float)dclamp((s->custom_l[si] - 0.20) / 0.65, 0.0, 1.0));
            float thumb_x = tx0 + tw * frac;
            volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            volly_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 20.0f, 16.0f, cur_rgb, sa * (0.65f + 0.35f * dim));
            volly_gpu_pop_pill_clip(s->gpu);
            volly_gpu_fill_circle(s->gpu, thumb_x, pill_cy, pill_active ? 6.8f : 5.4f,
                                  (float)cur_rgb.r, (float)cur_rgb.g, (float)cur_rgb.b, sa);
            volly_gpu_stroke_circle(s->gpu, thumb_x, pill_cy, pill_active ? 6.8f : 5.4f, 2.0f,
                                    1.0f, 1.0f, 1.0f, (pill_active ? 0.96f : 0.60f) * sa);
        }

        float ea_std = ea * ((opt->id == WOID_THEME) ? (1.0f - st) : 1.0f);
        if (ea_std > 0.01f && opt->kind == WOPT_SLIDER) {
            double v    = opt_get_value(s, opt->id);
            float frac  = (float)dclamp((v - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
            char vbuf[48];
            opt_format_value(s, opt, vbuf, sizeof(vbuf));

            volly_gpu_draw_text(s->gpu, opt->label, px0 + 20.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f, 0.96f, 0.98f, 1.0f, ea_std, false);
            volly_gpu_draw_text(s->gpu, vbuf, px0 + pill_w - 20.0f, pill_cy, +1, 14.5f, 700, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea_std, false);

            float tx0 = px0 + 128.0f, tw = fmaxf(90.0f, pill_w - 216.0f);
            volly_gpu_fill_rrect(s->gpu, tx0, pill_cy - 2.5f, tw, 5.0f, 2.5f, 1.0f, 1.0f, 1.0f, 0.14f * ea_std);

            if (opt->uses_mic_meter) {
                double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
                float live_f = (float)dclamp((live_db - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
                bool above_g = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
                if (live_f > 0.01f) {
                    volly_gpu_fill_rrect(s->gpu, tx0, pill_cy - 3.0f, tw * live_f, 6.0f, 3.0f,
                                         above_g ? (float)ac.r : 0.64f, above_g ? (float)ac.g : 0.72f, above_g ? (float)ac.b : 0.80f,
                                         (above_g ? 0.92f : 0.44f) * ea_std);
                }
            } else {
                volly_gpu_fill_rrect_3color_grad(s->gpu, tx0, pill_cy - 2.5f, tw, fmaxf(5.0f, tw * frac), 5.0f, 2.5f, cols, ea_std);
            }
            float thumb_x = tx0 + tw * frac;
            volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            volly_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 18.0f, 14.0f, ac, ea_std);
            volly_gpu_pop_pill_clip(s->gpu);
            volly_gpu_fill_circle(s->gpu, thumb_x, pill_cy, 5.5f, 0.99f, 0.99f, 1.0f, ea_std);

        } else if (ea_std > 0.01f && opt->id == WOID_POSITION) {
            volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            volly_gpu_draw_aura(s->gpu, pill_cx, py0 + pill_h + 2.0f, 56.0f, 26.0f, cols[0], ea_std * 0.90f);
            volly_gpu_draw_aura(s->gpu, pill_cx, py0 + pill_h + 2.0f, 32.0f, 15.0f, ac,      ea_std * 1.00f);
            volly_gpu_pop_pill_clip(s->gpu);
            volly_gpu_draw_text(s->gpu, kPosLabels[iclamp((int)pos, 0, 6)], pill_cx, pill_cy, 0, 16.0f, 700, 1.0f, 0.0f,
                                0.98f, 0.99f, 1.0f, ea_std, false);

        } else if (ea_std > 0.01f && opt->id == WOID_CAPTIONS) {
            int cr_i = iclamp(s->cap_row, 0, 3);
            for (int r = 0; r < 4; r++) {
                float dy = pill_cy + ((float)r - 1.5f) * 5.2f;
                bool active_r = (r == cr_i);
                volly_gpu_fill_circle(s->gpu, px0 + 18.0f, dy, active_r ? 2.2f : 1.3f,
                                      active_r ? (float)(ac.r * 0.4 + 0.6) : 0.78f,
                                      active_r ? (float)(ac.g * 0.4 + 0.6) : 0.84f,
                                      active_r ? (float)(ac.b * 0.4 + 0.6) : 0.90f,
                                      (active_r ? 0.96f : 0.30f) * ea_std);
            }
            volly_gpu_draw_text(s->gpu, kCapRowLabels[cr_i], px0 + 30.0f, pill_cy, -1, 14.5f, 600, 1.0f, 0.0f,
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
            volly_gpu_draw_text(s->gpu, vbuf, px0 + pill_w - 18.0f, pill_cy, +1, 14.5f, 700, 1.0f, 0.0f,
                                (float)ac.r, (float)ac.g, (float)ac.b, ea_std, false);

            float tx0 = px0 + 92.0f, tw = fmaxf(90.0f, pill_w - 184.0f);
            if (cr_i == 0) {
                volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
                for (int i = 0; i < 3; i++) {
                    float ix = tx0 + ((float)i + 0.5f) * (tw / 3.0f);
                    if (i == expr_m) volly_gpu_draw_aura(s->gpu, ix, pill_cy, 34.0f, 14.0f, ac, ea_std * 0.90f);
                }
                volly_gpu_pop_pill_clip(s->gpu);
                for (int i = 0; i < 3; i++) {
                    float ix = tx0 + ((float)i + 0.5f) * (tw / 3.0f);
                    bool sel = (i == expr_m);
                    volly_gpu_draw_text(s->gpu, kCapLabels[i], ix, pill_cy, 0, 14.5f, sel ? 700 : 500,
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
                volly_gpu_fill_rrect(s->gpu, tx0, pill_cy - 2.5f, tw, 5.0f, 2.5f, 1.0f, 1.0f, 1.0f, 0.14f * ea_std);
                volly_gpu_fill_rrect_3color_grad(s->gpu, tx0, pill_cy - 2.5f, tw, fmaxf(5.0f, tw * frac), 5.0f, 2.5f, cols, ea_std);
                float thumb_x = tx0 + tw * frac;
                volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
                volly_gpu_draw_aura(s->gpu, thumb_x, pill_cy, 18.0f, 14.0f, ac, ea_std);
                volly_gpu_pop_pill_clip(s->gpu);
                volly_gpu_fill_circle(s->gpu, thumb_x, pill_cy, 5.5f, 0.99f, 0.99f, 1.0f, ea_std);
            }

        } else if (ea_std > 0.01f) {
            int n = opt_choice_count(opt->id);
            double cur = s->choice_spring.value;
            volly_gpu_push_pill_clip(s->gpu, px0, py0, pill_w, pill_h);
            volly_gpu_draw_aura(s->gpu, pill_cx, pill_cy, 56.0f, 17.0f, ac, ea_std);
            volly_gpu_pop_pill_clip(s->gpu);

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
                volly_gpu_draw_text(s->gpu, opt_choice_label(opt->id, i), cx, pill_cy, 0, 16.0f, 600, sc, blur_sig,
                                    (float)(0.88 + (ac.r - 0.88) * focus_w),
                                    (float)(0.92 + (ac.g - 0.92) * focus_w),
                                    (float)(0.96 + (ac.b - 0.96) * focus_w), fade, false);
            }
        }
    }

    volly_gpu_end_frame(s->gpu, false);
}

/* ---------- Window Positioning, Tick, Input & Modeless Lifecycle ---------- */

static void settings_reposition(WinSettings *s) {
    if (!s || !s->hwnd) return;
    RECT wa;
    float dpi = 1.0f;
    volly_win_get_monitor_work_area(s->hwnd, &wa, &dpi);
    int mw = wa.right - wa.left, mh = wa.bottom - wa.top;
    int lmw = (int)floorf((float)mw / dpi);
    s->logical_w = (lmw < SET_SURF_W && lmw >= 560) ? lmw : SET_SURF_W;
    s->logical_h = SET_SURF_H;
    int pw = (int)ceilf((float)s->logical_w * dpi);
    int ph = (int)ceilf((float)s->logical_h * dpi);

    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    int wx = (pos == VOLLY_POS_BOTTOM_LEFT || pos == VOLLY_POS_TOP_LEFT) ? wa.left
           : ((pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT) ? (wa.right - pw) : (wa.left + (mw - pw) / 2));
    int wy = (pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT) ? wa.top
           : ((pos == VOLLY_POS_CENTER) ? (wa.top + (mh - ph) / 2) : (wa.bottom - ph));

    SetWindowPos(s->hwnd, HWND_TOPMOST, wx, wy, pw, ph, SWP_NOACTIVATE);
    if (s->gpu) volly_gpu_resize(s->gpu, s->logical_w, s->logical_h);
}

static void settings_finish_destroy(WinSettings *s) {
    if (!s) return;
    if (g_settings == s) g_settings = NULL;
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    if (s->mic_stream) { volly_win_audio_stop(s->mic_stream); s->mic_stream = NULL; }
    HWND prev_fg = s->prev_fg;
    VollyWinSettingsChangedFn on_changed = s->on_changed;
    void *on_changed_ud = s->on_changed_ud;
    const VollyConfig *cfg = s->cfg;

    volly_gpu_destroy(s->gpu);
    s->gpu = NULL;
    if (s->hwnd) {
        SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(s->hwnd);
        s->hwnd = NULL;
    }
    volly_mutex_destroy(&s->probe_mu);
    free(s);
    if (prev_fg && IsWindow(prev_fg)) SetForegroundWindow(prev_fg);
    if (on_changed) on_changed(cfg, on_changed_ud);
}

static void settings_begin_close(WinSettings *s) {
    if (!s || s->closing) return;
    custom_theme_flush_save(s);
    cap_tuner_flush_save(s);
    s->closing       = true;
    s->custom_studio = false;
    s->editing       = false;
    sync_mic_meter(s);
}

static void settings_move_position_2d(WinSettings *s, int dx, int dy) {
    if (!s->cfg) return;
    VollyPosition cur = s->cfg->position, nxt = cur;
    if (dx < 0) {
        if      (cur == VOLLY_POS_BOTTOM_RIGHT)  nxt = VOLLY_POS_BOTTOM_CENTER;
        else if (cur == VOLLY_POS_BOTTOM_CENTER) nxt = VOLLY_POS_BOTTOM_LEFT;
        else if (cur == VOLLY_POS_TOP_RIGHT)     nxt = VOLLY_POS_TOP_CENTER;
        else if (cur == VOLLY_POS_TOP_CENTER)    nxt = VOLLY_POS_TOP_LEFT;
    } else if (dx > 0) {
        if      (cur == VOLLY_POS_BOTTOM_LEFT)   nxt = VOLLY_POS_BOTTOM_CENTER;
        else if (cur == VOLLY_POS_BOTTOM_CENTER) nxt = VOLLY_POS_BOTTOM_RIGHT;
        else if (cur == VOLLY_POS_TOP_LEFT)      nxt = VOLLY_POS_TOP_CENTER;
        else if (cur == VOLLY_POS_TOP_CENTER)    nxt = VOLLY_POS_TOP_RIGHT;
    } else if (dy < 0) {
        if      (cur == VOLLY_POS_BOTTOM_LEFT)   nxt = VOLLY_POS_TOP_LEFT;
        else if (cur == VOLLY_POS_BOTTOM_RIGHT)  nxt = VOLLY_POS_TOP_RIGHT;
        else if (cur == VOLLY_POS_BOTTOM_CENTER) nxt = VOLLY_POS_CENTER;
        else if (cur == VOLLY_POS_CENTER)        nxt = VOLLY_POS_TOP_CENTER;
    } else if (dy > 0) {
        if      (cur == VOLLY_POS_TOP_LEFT)      nxt = VOLLY_POS_BOTTOM_LEFT;
        else if (cur == VOLLY_POS_TOP_RIGHT)     nxt = VOLLY_POS_BOTTOM_RIGHT;
        else if (cur == VOLLY_POS_TOP_CENTER)    nxt = VOLLY_POS_CENTER;
        else if (cur == VOLLY_POS_CENTER)        nxt = VOLLY_POS_BOTTOM_CENTER;
    }
    if (nxt != cur) settings_save_and_apply(s, current_opt(s), (double)nxt);
}

static void settings_switch_category(WinSettings *s, int next_idx, int dir) {
    if (next_idx == s->cat_idx) return;
    s->prev_cat_idx = s->cat_idx;
    s->prev_opt_val = s->opt_spring.value;
    s->cat_swap_dir = (dir >= 0) ? +1 : -1;
    s->cat_idx      = next_idx;
    s->pill_kick.velocity += 110.0;
    volly_spring_reset(&s->opt_spring, (double)s->opt_idx[s->cat_idx]);
    volly_spring_reset(&s->cat_swap_spring, 0.0);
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

bool volly_win_settings_tick(void) {
    WinSettings *s = g_settings;
    if (!s) return false;

    int64_t now = volly_time_monotonic_us();
    double dt = dclamp((double)(now - s->last_tick_us) / 1000000.0, 0.001, 0.05);
    s->last_tick_us = now;
    s->anim_time   += dt;

    if (s->custom_dirty && s->anim_time >= s->custom_save_at) custom_theme_flush_save(s);
    if (s->cap_dirty && s->anim_time >= s->cap_save_at) cap_tuner_flush_save(s);

    const WinSettingOpt *opt = current_opt(s);
    double target_pw = SET_PILL_BROWSE_W;
    if (s->editing) {
        if (s->custom_studio)              target_pw = SET_PILL_STUDIO_W;
        else if (opt->id == WOID_CAPTIONS) target_pw = SET_PILL_STUDIO_W;
        else if (opt->id == WOID_POSITION) target_pw = SET_PILL_POS_W;
        else if (opt->kind == WOPT_SLIDER) target_pw = SET_PILL_SLIDER_W;
        else                               target_pw = SET_PILL_CHOICE_W;
    }

    volly_spring_step(&s->enter_spring, s->closing ? 0.0 : 1.0, dt);
    if (s->closing && s->enter_spring.value <= 0.008) {
        settings_finish_destroy(s);
        return false;
    }

    for (int i = 0; i < SET_CAT_COUNT; i++) volly_spring_step(&s->cat_glow[i], (i == s->cat_idx) ? 1.0 : 0.0, dt);
    volly_spring_step(&s->cat_lens,             (double)s->cat_idx, dt);
    volly_spring_step(&s->pill_kick,            0.0, dt);
    volly_spring_step(&s->cat_swap_spring,      1.0, dt);
    volly_spring_step(&s->focus_spring,         s->focus_rail ? 0.0 : 1.0, dt);
    volly_spring_step(&s->opt_spring,           (double)s->opt_idx[s->cat_idx], dt);
    volly_spring_step(&s->edit_spring,          s->editing ? 1.0 : 0.0, dt);
    volly_spring_step(&s->custom_studio_spring, (s->editing && s->custom_studio) ? 1.0 : 0.0, dt);
    volly_spring_step(&s->custom_stop_lens,     (double)s->custom_stop, dt);
    volly_spring_step(&s->pill_w_spring,        target_pw, dt);
    volly_spring_step(&s->choice_spring,        opt_get_value(s, opt->id), dt);

    if (s->mic_stream) {
        double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
        double gate = s->cfg ? s->cfg->audio_noise_gate_db : -32.0;
        double ceil_db = s->cfg ? s->cfg->audio_ceiling_db : -8.0;
        double norm = dclamp((live_db - gate) / fmax(10.0, ceil_db - gate), 0.0, 1.0);
        volly_spring_step(&s->meter_spring, norm, dt);
        s->voice_bar_accum += dt;
        if (s->voice_bar_accum >= 0.032) {
            s->voice_bar_accum = 0.0;
            memmove(&s->voice_bars[0], &s->voice_bars[1], (SET_VOICE_BARS - 1) * sizeof(double));
            s->voice_bars[SET_VOICE_BARS - 1] = dclamp(s->meter_spring.value, 0.0, 1.0);
        }
    } else {
        volly_spring_step(&s->meter_spring, 0.0, dt);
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
            bool editing_pos = (s->editing && current_opt(s)->id == WOID_POSITION);

            if (ctrl) {
                WinOptId cid = current_opt(s)->id;
                if (wp == 'C' && (cid == WOID_PAIR_HOST || cid == WOID_SRV_ENABLED)) {
                    s->pair_host_idx = 0;
                    win_exec_pair_host(s);
                    return 0;
                }
                if (wp == 'V' && (cid == WOID_PAIR_REMOTE || cid == WOID_HW_TIER)) {
                    win_paste_and_pair(s);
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
                settings_switch_category(s, (s->cat_idx + dir + SET_CAT_COUNT) % SET_CAT_COUNT, dir);
                sync_mic_meter(s);
            } else if (wp == VK_ESCAPE || wp == 'Q') {
                if (s->editing) { s->editing = false; sync_mic_meter(s); }
                else settings_begin_close(s);
            } else if (wp == VK_LEFT || wp == 'H') {
                if (editing_pos) settings_move_position_2d(s, -1, 0);
                else if (s->editing) settings_step_value(s, -1);
                else if (s->focus_rail) settings_switch_category(s, (s->cat_idx - 1 + SET_CAT_COUNT) % SET_CAT_COUNT, -1);
                else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] - 1 + n) % n; }
            } else if (wp == VK_RIGHT || wp == 'L') {
                if (editing_pos) settings_move_position_2d(s, +1, 0);
                else if (s->editing) settings_step_value(s, +1);
                else if (s->focus_rail) settings_switch_category(s, (s->cat_idx + 1) % SET_CAT_COUNT, +1);
                else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + 1) % n; }
            } else if (wp == VK_UP || wp == 'K') {
                if (editing_pos) settings_move_position_2d(s, 0, -1);
                else if (s->editing) { if (current_opt(s)->id == WOID_THEME) { custom_theme_enter(s); sync_mic_meter(s); } }
                else if (s->focus_rail) s->focus_rail = false;
                else {
                    const WinSettingOpt *opt = current_opt(s);
                    s->editing = true;
                    if (opt->id == WOID_CAPTIONS) s->cap_row = 0;
                    if (opt->id == WOID_PAIR_HOST) { s->net_action_msg[0] = '\0'; win_settings_refresh_pair_qr(s); }
                    volly_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
                    sync_mic_meter(s);
                }
            } else if (wp == VK_RETURN || wp == VK_SPACE) {
                if (s->editing) {
                    WinOptId cid = current_opt(s)->id;
                    if (cid == WOID_PAIR_HOST) {
                        win_exec_pair_host(s);
                    } else if (cid == WOID_PAIR_REMOTE) {
                        win_exec_pair_remote(s);
                    } else if (wp == VK_RETURN && cid == WOID_THEME && (int)lrint(opt_get_value(s, WOID_THEME)) == 5) {
                        custom_theme_enter(s); sync_mic_meter(s);
                    } else if (wp == VK_RETURN) { s->editing = false; sync_mic_meter(s); }
                } else if (s->focus_rail) {
                    s->focus_rail = false;
                } else {
                    const WinSettingOpt *opt = current_opt(s);
                    if (opt->kind == WOPT_BOOL) settings_step_value(s, +1);
                    else {
                        s->editing = true;
                        if (opt->id == WOID_CAPTIONS) s->cap_row = 0;
                        volly_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
                        sync_mic_meter(s);
                    }
                }
            } else if (wp == VK_DOWN || wp == 'J') {
                if (editing_pos) settings_move_position_2d(s, 0, +1);
                else if (s->editing) { s->editing = false; sync_mic_meter(s); }
                else if (!s->focus_rail) s->focus_rail = true;
                else settings_begin_close(s);
            }
            return 0;
        }

        case WM_MOUSEWHEEL:
            if (!s->closing) {
                short dz = GET_WHEEL_DELTA_WPARAM(wp);
                int dir = (dz < 0) ? +1 : -1;
                if (s->editing && s->custom_studio) custom_studio_step_channel(s, dir, false);
                else if (s->editing && current_opt(s)->id == WOID_CAPTIONS) cap_tuner_step(s, dir);
                else if (s->editing) settings_step_value(s, dir);
                else if (s->focus_rail) settings_switch_category(s, (s->cat_idx + dir + SET_CAT_COUNT) % SET_CAT_COUNT, dir);
                else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + dir + n) % n; }
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (!s->closing) {
                float dpi = volly_gpu_dpi_scale(s->gpu);
                double mx = (double)(short)LOWORD(lp) / (double)dpi;
                double my = (double)(short)HIWORD(lp) / (double)dpi;
                if (my >= s->last_pill_y0 - 6.0 && my <= s->last_pill_y0 + SET_PILL_H + 6.0 &&
                    mx >= s->last_pill_x0 - 6.0 && mx <= s->last_pill_x0 + s->last_pill_w + 6.0) {
                    double lx = mx - s->last_pill_x0, w = s->last_pill_w;
                    if (!s->editing) {
                        int best = 0; double best_d = 1e9;
                        for (int i = 0; i < SET_CAT_COUNT; i++) {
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
                            s->cfg->preview_expressive = (VollyExpressiveMode)iclamp((int)((lx - tx0) / (tw / 3.0)), 0, 2);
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
                }
            }
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !s->closing) settings_begin_close(s);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool volly_win_settings_is_open(void) { return g_settings != NULL; }
void volly_win_settings_request_close(void) { if (g_settings) settings_begin_close(g_settings); }

bool volly_win_settings_open(
    HINSTANCE hinst, VollyConfig *cfg, const char *config_path,
    const char *active_lang, const char *active_mic,
    VollyWinSettingsChangedFn on_changed, void *userdata
) {
    if (g_settings) {
        settings_begin_close(g_settings);
        return false;
    }

    WinSettings *s = (WinSettings *)calloc(1, sizeof(WinSettings));
    if (!s) return false;
    volly_mutex_init(&s->probe_mu);
    s->prev_fg       = GetForegroundWindow();
    s->cfg           = cfg;
    s->config_path   = config_path;
    s->on_changed    = on_changed;
    s->on_changed_ud = userdata;
    volly_strlcpy(s->active_lang, (active_lang && *active_lang) ? active_lang : "en", sizeof(s->active_lang));
    volly_strlcpy(s->active_mic,  (active_mic  && *active_mic)  ? active_mic  : "",   sizeof(s->active_mic));

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = settings_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyWinGpuSettingsClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    s->hwnd = CreateWindowExW(ex, L"VollyWinGpuSettingsClass", L"Volly Settings",
                              WS_POPUP, 0, 0, SET_SURF_W, SET_SURF_H,
                              NULL, NULL, hinst, NULL);
    if (!s->hwnd) { free(s); return false; }
    SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, (LONG_PTR)s);

    s->logical_w = SET_SURF_W;
    s->logical_h = SET_SURF_H;
    settings_reposition(s);
    s->gpu = volly_gpu_create(s->hwnd, s->logical_w, s->logical_h);

    s->cat_idx = 1; s->prev_cat_idx = 1; s->cat_swap_dir = +1;
    volly_spring_init(&s->enter_spring,         0.0, 240.0, 32.0);
    for (int i = 0; i < SET_CAT_COUNT; i++) volly_spring_init(&s->cat_glow[i], (i == s->cat_idx) ? 1.0 : 0.0, 125.0, 22.5);
    volly_spring_init(&s->cat_lens,             (double)s->cat_idx, 115.0, 21.5);
    volly_spring_init(&s->cat_swap_spring,      1.0, 290.0, 35.0);
    volly_spring_init(&s->focus_spring,         1.0, 260.0, 33.0);
    volly_spring_init(&s->opt_spring,           0.0, 260.0, 33.0);
    volly_spring_init(&s->edit_spring,          0.0, 250.0, 32.0);
    volly_spring_init(&s->custom_studio_spring, 0.0, 210.0, 29.0);
    volly_spring_init(&s->custom_stop_lens,     0.0, 130.0, 22.5);
    volly_spring_init(&s->pill_w_spring,        SET_PILL_BROWSE_W, 220.0, 30.0);
    volly_spring_init(&s->pill_kick,            0.0, 120.0, 18.5);
    volly_spring_init(&s->choice_spring,        0.0, 260.0, 33.0);
    volly_spring_init(&s->meter_spring,         0.0, 320.0, 28.0);
    atomic_store(&s->mic_db_milli, -7000);
    custom_theme_seed_from_active(s);

    g_settings      = s;
    s->last_tick_us = volly_time_monotonic_us();
    ShowWindow(s->hwnd, SW_SHOW);
    SetForegroundWindow(s->hwnd);
    SetFocus(s->hwnd);
    settings_render_frame(s);
    return true;
}
