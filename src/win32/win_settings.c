/* Native Windows 1:1 Pixel-Identical Twin of Volly's Linux Quick-Settings HUD
 * & Real-Time Custom Theme Studio (strict C17).
 *
 * Exact visual, layout, physics, and interaction parity with `src/settings.c`:
 *  - Single frosted smoked-obsidian DWM Acrylic pill (`voxtype-hud` visual match)
 *    with proportional edge-to-edge category spacing, silky macOS Dock magnification
 *    wave (`cat_lens` 115/21.5), organic elastic width breath (`pill_kick` 120/18.5),
 *    and miniature clipped bottom-edge half-ellipse glow blooming in place!
 *  - Cached A8 crisp + 2-pass separable box-blurred glyph masks for zero subpixel
 *    jitter and exact horizontal Depth-of-Field blur on the floating option wheel.
 *  - Morphing pill Edit Mode: luminous 3-color sliders, live WASAPI mic dB bar,
 *    non-wrapping 2D spatial Position arrows + 7-dot mini-monitor, bezel margin ruler,
 *    baseline-aligned kinetic Captions demo, and full-spectrum Real-Time HSL Custom
 *    Theme Studio with 3 glowing color orbs + live WASAPI voice-reactive waveform!
 */
#define WIN32_LEAN_AND_MEAN

#include "win_settings.h"
#include "win_audio.h"
#include "win_hud.h"

#include "core/volly_base.h"
#include "core/volly_glow.h"
#include "core/volly_hw.h"
#include "core/volly_physics.h"

#include <math.h>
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
#define SET_FRAME_MS       16
#define SET_SURF_W         1440
#define SET_SURF_H         440
#define SET_CENTER_W       1160
#define SET_CENTER_H       460
#define SET_GLOW_W         320
#define SET_GLOW_H         80
#define SET_PILL_BROWSE_W  544.0
#define SET_PILL_SLIDER_W  448.0
#define SET_PILL_CHOICE_W  486.0
#define SET_PILL_STUDIO_W  496.0
#define SET_PILL_POS_W     248.0
#define SET_PILL_H         46.0
#define SET_CAT_COUNT      6
#define SET_MAX_OPTS       6
#define SET_OPT_SPACING    152.0
#define SET_CHOICE_SPACING 108.0
#define SET_VOICE_BARS     22
#define SET_CACHE_CAP      128
#define SET_CACHE_PAD      8

typedef struct {
    char     key[96];
    uint8_t *mask;      /* crisp A8 glyph alpha mask */
    uint8_t *blur_mask; /* pre-baked 2-pass separable box-blurred A8 mask (0 ms/frame!) */
    int      sw;
    int      sh;
    double   w;         /* tight logical text width */
    double   h;         /* tight logical text height */
    double   ascent;    /* true typographic baseline ascent (matches Pango baseline!) */
} WinCachedMask;

typedef enum {
    WOPT_BOOL = 0,
    WOPT_SLIDER,
    WOPT_CHOICE,
} WinOptKind;

typedef enum {
    /* Audio */
    WOID_NOISE_GATE = 0,
    WOID_PAUSE_MEDIA,
    WOID_MIC_GAIN,
    WOID_CEILING_DB,
    WOID_PREVIEW_ENABLED,
    WOID_PREVIEW_INTERVAL,
    /* HUD */
    WOID_POSITION,
    WOID_THEME,
    WOID_GLOW_INTENSITY,
    WOID_CAPTIONS,
    WOID_EDGE_MARGIN,
    /* Model */
    WOID_HW_TIER,
    WOID_CLEANUP_MODE,
    WOID_APP_AWARE,
    WOID_IDLE_UNLOAD,
    WOID_ON_DEMAND,
    /* Language */
    WOID_PRIMARY_LANG,
    WOID_SECONDARY_LANG,
    WOID_PRIMARY_THEME,
    WOID_SECONDARY_THEME,
    /* Wake */
    WOID_WAKE_ENABLED,
    WOID_WAKE_THRESHOLD,
    WOID_AUTO_STOP,
    WOID_SILENCE_MS,
    WOID_AUTO_STOP_TOGGLE,
    /* Controls */
    WOID_VOICE_CMDS,
    WOID_TRAILING_SEND,
    WOID_RESTORE_CLIP,
    WOID_HIST_RAM,
    WOID_HIST_DISK,
} WinOptId;

typedef struct {
    WinOptId    id;
    const char *label;
    WinOptKind  kind;
    double      min_v;
    double      max_v;
    double      step_v;
    bool        uses_mic_meter;
} WinSettingOpt;

typedef struct {
    const char    *name;
    WinSettingOpt  opts[SET_MAX_OPTS];
    int            opt_count;
} WinSettingCat;

static const WinSettingCat kCats[SET_CAT_COUNT] = {
    {
        .name = "Audio",
        .opt_count = 6,
        .opts = {
            { WOID_NOISE_GATE,       "Noise Gate",   WOPT_SLIDER, -60.0,  -10.0,   2.0, true  },
            { WOID_PAUSE_MEDIA,      "Pause Media",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_MIC_GAIN,         "Mic Gain",     WOPT_SLIDER,   0.5,    3.0,   0.1, true  },
            { WOID_CEILING_DB,       "Ceiling",      WOPT_SLIDER, -18.0,   -1.0,   1.0, true  },
            { WOID_PREVIEW_ENABLED,  "Live Preview", WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_PREVIEW_INTERVAL, "Preview Rate", WOPT_SLIDER, 250.0, 1000.0,  50.0, false },
        },
    },
    {
        .name = "HUD",
        .opt_count = 5,
        .opts = {
            { WOID_POSITION,         "Position",     WOPT_CHOICE,   0.0,    6.0,   1.0, false },
            { WOID_THEME,            "Theme",        WOPT_CHOICE,   0.0,    5.0,   1.0, false },
            { WOID_GLOW_INTENSITY,   "Glow",         WOPT_SLIDER,   0.0,    1.5,   0.1, false },
            { WOID_CAPTIONS,         "Captions",     WOPT_CHOICE,   0.0,    2.0,   1.0, false },
            { WOID_EDGE_MARGIN,      "Edge Margin",  WOPT_SLIDER,   8.0,   64.0,   4.0, false },
        },
    },
    {
        .name = "Model",
        .opt_count = 5,
        .opts = {
            { WOID_HW_TIER,          "Model",        WOPT_CHOICE,   0.0,    2.0,   1.0, false },
            { WOID_CLEANUP_MODE,     "Cleanup",      WOPT_CHOICE,   0.0,    2.0,   1.0, false },
            { WOID_APP_AWARE,        "App-Aware",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_IDLE_UNLOAD,      "Idle Unload",  WOPT_CHOICE,   0.0,    4.0,   1.0, false },
            { WOID_ON_DEMAND,        "On-Demand",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Language",
        .opt_count = 4,
        .opts = {
            { WOID_PRIMARY_LANG,     "Primary",      WOPT_CHOICE,   0.0,    9.0,   1.0, false },
            { WOID_SECONDARY_LANG,   "Secondary",    WOPT_CHOICE,   0.0,    9.0,   1.0, false },
            { WOID_PRIMARY_THEME,    "Primary Glow", WOPT_CHOICE,   0.0,    5.0,   1.0, false },
            { WOID_SECONDARY_THEME,  "Second Glow",  WOPT_CHOICE,   0.0,    5.0,   1.0, false },
        },
    },
    {
        .name = "Wake",
        .opt_count = 5,
        .opts = {
            { WOID_WAKE_ENABLED,     "Hey Volly",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_WAKE_THRESHOLD,   "Sensitivity",  WOPT_SLIDER,  0.25,   0.85,  0.05, false },
            { WOID_AUTO_STOP,        "Auto-Stop",    WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_SILENCE_MS,       "Silence Wait", WOPT_SLIDER, 1200.,  6000., 200.0, false },
            { WOID_AUTO_STOP_TOGGLE, "Toggle Stop",  WOPT_BOOL,     0.0,    1.0,   1.0, false },
        },
    },
    {
        .name = "Controls",
        .opt_count = 5,
        .opts = {
            { WOID_VOICE_CMDS,       "Voice Cmds",   WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_TRAILING_SEND,    "Trailing Send",WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_RESTORE_CLIP,     "Restore Clip", WOPT_BOOL,     0.0,    1.0,   1.0, false },
            { WOID_HIST_RAM,         "RAM History",  WOPT_CHOICE,   0.0,    7.0,   1.0, false },
            { WOID_HIST_DISK,        "Disk History", WOPT_CHOICE,   0.0,    7.0,   1.0, false },
        },
    },
};

static const char *const kPosNames[]      = { "bottom-center", "bottom-left", "bottom-right", "top-center", "top-left", "top-right", "center" };
static const char *const kPosLabels[]     = { "Bottom", "Bot-Left", "Bot-Right", "Top", "Top-Left", "Top-Right", "Center" };
static const char *const kThemeNames[]    = { "gemini", "aurora", "sunset", "crimson", "matugen", "custom" };
static const char *const kThemeLabels[]   = { "Gemini", "Aurora", "Sunset", "Crimson", "Matugen", "Custom" };
static const char *const kStopLabels[]    = { "Start", "Mid", "Glow" };
static const char *const kChanLabels[]    = { "Hue", "Sat", "Light" };
static const char *const kCapNames[]      = { "char", "word", "off" };
static const char *const kCapLabels[]     = { "Per-Char", "Per-Word", "Static" };
static const char *const kCleanupNames[]  = { "faithful", "minimal", "off" };
static const char *const kCleanupLabels[] = { "Faithful", "Minimal", "Off" };
static const int         kIdleVals[]      = { 0, 60, 180, 300, 600 };
static const char *const kIdleLabels[]    = { "Never", "1 min", "3 min", "5 min", "10 min" };
static const char *const kLangCodes[]     = { "en", "tr", "de", "fr", "es", "it", "pt", "ja", "ko", "zh" };
static const char *const kLangLabels[]    = { "EN", "TR", "DE", "FR", "ES", "IT", "PT", "JA", "KO", "ZH" };
static const char *const kTierLabels[]    = { "Gemma 4 E4B", "Gemma 4 E2B", "E2B · CPU" };
static const int         kRamVals[]       = { 0, 10, 20, 50, 100, 250, 500, 1000 };
static const char *const kRamLabels[]     = { "Off", "10", "20", "50", "100", "250", "500", "1000" };
static const int         kDiskVals[]      = { 0, 50, 100, 250, 500, 1000, 5000, 50000 };
static const char *const kDiskLabels[]    = { "Off", "50", "100", "250", "500", "1000", "5000", "50k" };

typedef struct {
    HWND                      hwnd;
    HWND                      blur_hwnd;
    HDC                       mem_dc;
    HBITMAP                   dib;
    HBITMAP                   old_bmp;
    uint8_t                  *pixels;

    /* Scratch DIB for fast cached A8 glyph rasterization */
    HDC                       glyph_dc;
    HBITMAP                   glyph_dib;
    HBITMAP                   glyph_old;
    uint8_t                  *glyph_px;
    int                       glyph_w;
    int                       glyph_h;

    WinCachedMask             cache[SET_CACHE_CAP];
    int                       cache_count;

    int                       surf_w;
    int                       surf_h;
    int                       win_x;
    int                       win_y;

    VollyConfig              *cfg;
    const char               *config_path;
    char                      active_lang[16];
    char                      active_mic[128];
    VollyWinSettingsChangedFn on_changed;
    void                     *on_changed_ud;
    bool                      modified;
    bool                      snapshot_mode;

    /* Exact Linux 2-mode + Custom Theme Studio state */
    bool                      focus_rail;
    bool                      editing;
    bool                      closing;
    bool                      done;
    int                       cat_idx;
    int                       prev_cat_idx;
    double                    prev_opt_val;
    int                       cat_swap_dir;
    int                       opt_idx[SET_CAT_COUNT];
    double                    cat_slot_cx[SET_CAT_COUNT]; /* surface-relative proportional centers */
    double                    last_pill_x0;
    double                    last_pill_y0;
    double                    last_pill_w;

    /* Real-Time Custom Theme Studio */
    bool                      custom_studio;
    int                       custom_stop;
    int                       custom_row; /* 0=Hue, 1=Sat, 2=Light, 3=Color Orbs */
    double                    custom_h[3];
    double                    custom_s[3];
    double                    custom_l[3];
    bool                      custom_dirty;
    double                    custom_save_at;

    /* Identical 144 Hz spring tuning as Linux src/settings.c */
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

    /* Live WASAPI microphone stream for Audio dB meter + Theme/Studio voice preview! */
    VollyWinAudio            *mic_stream;
    atomic_int                mic_db_milli;
    double                    voice_bars[SET_VOICE_BARS];
    double                    voice_bar_accum;

    uint8_t                   glow_small[SET_GLOW_W * SET_GLOW_H * 4];
} WinSettings;

static WinSettings *g_active_settings = NULL;

/* ---------- Pure Math & Pixel Helpers ---------- */

static double dclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int iclamp(int v, int lo, int hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static void fmt_toml_double(char *buf, size_t cap, const char *fmt, double v) {
    snprintf(buf, cap, fmt, v);
    for (char *p = buf; *p; p++) {
        if (*p == ',') *p = '.';
    }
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

static VollyGlowRgb hsl_to_rgb(double h_deg, double s, double l) {
    double h = fmod(h_deg, 360.0);
    if (h < 0.0) h += 360.0;
    s = dclamp(s, 0.0, 1.0);
    l = dclamp(l, 0.0, 1.0);

    double c = (1.0 - fabs(2.0 * l - 1.0)) * s;
    double x = c * (1.0 - fabs(fmod(h / 60.0, 2.0) - 1.0));
    double m = l - c * 0.5;
    double r = 0.0, g = 0.0, b = 0.0;
    if      (h <  60.0) { r = c; g = x; b = 0.0; }
    else if (h < 120.0) { r = x; g = c; b = 0.0; }
    else if (h < 180.0) { r = 0.0; g = c; b = x; }
    else if (h < 240.0) { r = 0.0; g = x; b = c; }
    else if (h < 300.0) { r = x; g = 0.0; b = c; }
    else                { r = c; g = 0.0; b = x; }
    return (VollyGlowRgb){ dclamp(r + m, 0.0, 1.0), dclamp(g + m, 0.0, 1.0), dclamp(b + m, 0.0, 1.0) };
}

static void rgb_to_hsl(VollyGlowRgb c, double *out_h, double *out_s, double *out_l) {
    double mx = fmax(c.r, fmax(c.g, c.b));
    double mn = fmin(c.r, fmin(c.g, c.b));
    double d  = mx - mn;
    double l  = (mx + mn) * 0.5;
    double h  = 0.0, s = 0.0;
    if (d > 1e-5) {
        s = d / (1.0 - fabs(2.0 * l - 1.0));
        if      (mx == c.r) h = 60.0 * fmod((c.g - c.b) / d + 6.0, 6.0);
        else if (mx == c.g) h = 60.0 * ((c.b - c.r) / d + 2.0);
        else                h = 60.0 * ((c.r - c.g) / d + 4.0);
    }
    *out_h = h;
    *out_s = dclamp(s, 0.0, 1.0);
    *out_l = dclamp(l, 0.20, 0.85);
}

static void rgb_to_hex(VollyGlowRgb c, char out[8]) {
    int r = iclamp((int)lrint(c.r * 255.0), 0, 255);
    int g = iclamp((int)lrint(c.g * 255.0), 0, 255);
    int b = iclamp((int)lrint(c.b * 255.0), 0, 255);
    snprintf(out, 8, "#%02x%02x%02x", r, g, b);
}

static VollyGlowRgb sample_cycle(const VollyGlowRgb c[3], double u) {
    double wrapped = u - floor(u);
    double pos     = wrapped * 3.0;
    int    idx     = ((int)pos) % 3;
    int    nxt     = (idx + 1) % 3;
    double frac    = pos - floor(pos);
    double t       = 0.5 - 0.5 * cos(frac * M_PI);
    return (VollyGlowRgb){
        c[idx].r + (c[nxt].r - c[idx].r) * t,
        c[idx].g + (c[nxt].g - c[idx].g) * t,
        c[idx].b + (c[nxt].b - c[idx].b) * t,
    };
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
            for (size_t i = 0; i < 3; i++) {
                const char *hx = nt->colors[i < nt->count ? i : nt->count - 1];
                parse_hex_rgb(hx, &out[i]);
            }
            return;
        }
        if (volly_str_ieq(tn, "custom") && cfg->custom_color_count > 0) {
            for (size_t i = 0; i < 3; i++) {
                const char *hx = cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1];
                parse_hex_rgb(hx, &out[i]);
            }
            return;
        }
        if (volly_str_ieq(tn, "aurora")) {
            out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
            out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
            out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
            return;
        }
        if (volly_str_ieq(tn, "sunset")) {
            out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
            out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
            out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
            return;
        }
        if (volly_str_ieq(tn, "crimson")) {
            out[0] = (VollyGlowRgb){ 0.91, 0.12, 0.20 };
            out[1] = (VollyGlowRgb){ 1.00, 0.30, 0.35 };
            out[2] = (VollyGlowRgb){ 1.00, 0.52, 0.56 };
            return;
        }
        if (volly_str_ieq(tn, "matugen")) {
            out[0] = (VollyGlowRgb){ 0.35, 0.85, 0.78 };
            out[1] = (VollyGlowRgb){ 0.56, 0.75, 0.95 };
            out[2] = (VollyGlowRgb){ 0.62, 0.88, 0.84 };
            return;
        }
        if (volly_str_ieq(tn, "gemini")) return;
    }

    if (cfg->palette == VOLLY_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) {
            const char *hx = cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1];
            parse_hex_rgb(hx, &out[i]);
        }
    } else if (cfg->palette == VOLLY_PAL_AURORA) {
        out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
        out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
        out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
    } else if (cfg->palette == VOLLY_PAL_SUNSET) {
        out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
        out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
        out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
    } else if (cfg->palette == VOLLY_PAL_MATUGEN) {
        out[0] = (VollyGlowRgb){ 0.35, 0.85, 0.78 };
        out[1] = (VollyGlowRgb){ 0.56, 0.75, 0.95 };
        out[2] = (VollyGlowRgb){ 0.62, 0.88, 0.84 };
    }
}

static inline void blend_premul(uint8_t *dst, uint8_t sb, uint8_t sg, uint8_t sr, uint8_t sa) {
    uint32_t inv = 255U - (uint32_t)sa;
    dst[0] = (uint8_t)(sb + ((uint32_t)dst[0] * inv + 127U) / 255U);
    dst[1] = (uint8_t)(sg + ((uint32_t)dst[1] * inv + 127U) / 255U);
    dst[2] = (uint8_t)(sr + ((uint32_t)dst[2] * inv + 127U) / 255U);
    dst[3] = (uint8_t)(sa + ((uint32_t)dst[3] * inv + 127U) / 255U);
}

static inline void blend_rgba_f(uint8_t *dst, double r, double g, double b, double a) {
    if (a <= 0.002) return;
    if (a > 1.0) a = 1.0;
    uint8_t sa = (uint8_t)(a * 255.0 + 0.5);
    uint8_t sr = (uint8_t)(r * a * 255.0 + 0.5);
    uint8_t sg = (uint8_t)(g * a * 255.0 + 0.5);
    uint8_t sb = (uint8_t)(b * a * 255.0 + 0.5);
    blend_premul(dst, sb, sg, sr, sa);
}

static inline float sdf_rrect(float px, float py, float cx, float cy, float hx, float hy, float r) {
    float dx = fabsf(px - cx) - hx;
    float dy = fabsf(py - cy) - hy;
    float qx = (dx > 0.0f) ? dx : 0.0f;
    float qy = (dy > 0.0f) ? dy : 0.0f;
    float inside = (dx > dy) ? dx : dy;
    if (inside > 0.0f) inside = 0.0f;
    return sqrtf(qx * qx + qy * qy) + inside - r;
}

static bool settings_places_above(const WinSettings *s) {
    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    return !(pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT);
}

static const WinSettingOpt *current_opt(const WinSettings *s) {
    const WinSettingCat *c = &kCats[s->cat_idx];
    int oi = iclamp(s->opt_idx[s->cat_idx], 0, c->opt_count - 1);
    return &c->opts[oi];
}

/* ---------- Config State & Custom Theme Helpers ---------- */

static int find_str_idx(const char *const *arr, int count, const char *val) {
    if (!val) return 0;
    for (int i = 0; i < count; i++) {
        if (volly_str_ieq(arr[i], val)) return i;
    }
    return 0;
}

static int current_hw_tier_idx(const VollyConfig *cfg) {
    if (!cfg) return 0;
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
        VollyGlowRgb rgb = hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);
        char hex[8];
        rgb_to_hex(rgb, hex);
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
    s->modified = true;
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void custom_theme_seed_from_active(WinSettings *s) {
    VollyGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    for (int i = 0; i < 3; i++) {
        rgb_to_hsl(cols[i], &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
    }
}

static void custom_theme_enter(WinSettings *s) {
    if (s->cfg && s->cfg->palette == VOLLY_PAL_CUSTOM && s->cfg->custom_color_count >= 3) {
        for (int i = 0; i < 3; i++) {
            VollyGlowRgb rgb = { 0.24, 0.52, 1.0 };
            parse_hex_rgb(s->cfg->custom_colors[i], &rgb);
            rgb_to_hsl(rgb, &s->custom_h[i], &s->custom_s[i], &s->custom_l[i]);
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

static void on_win_mic_pcm(const float *samples, size_t count, void *userdata) {
    WinSettings *s = (WinSettings *)userdata;
    if (!s || !samples || count == 0) return;
    double sum = 0.0;
    for (size_t i = 0; i < count; i++) sum += (double)samples[i] * (double)samples[i];
    double rms  = sqrt(sum / (double)count);
    double gain = s->cfg ? s->cfg->audio_gain : 1.0;
    double db   = (rms > 1e-6) ? (20.0 * log10(rms * gain)) : -72.0;
    db = dclamp(db, -72.0, 0.0);
    atomic_store(&s->mic_db_milli, (int)lrint(db * 100.0));
}

static bool opt_uses_live_mic(const WinSettings *s) {
    if (s->snapshot_mode || !s->editing) return false;
    if (s->custom_studio) return true;
    const WinSettingOpt *opt = current_opt(s);
    return opt->uses_mic_meter ||
           opt->id == WOID_THEME ||
           opt->id == WOID_GLOW_INTENSITY ||
           opt->id == WOID_PRIMARY_THEME ||
           opt->id == WOID_SECONDARY_THEME;
}

static void sync_mic_meter(WinSettings *s) {
    bool want = opt_uses_live_mic(s);
    if (want && !s->mic_stream) {
        atomic_store(&s->mic_db_milli, -7000);
        memset(s->voice_bars, 0, sizeof(s->voice_bars));
        s->voice_bar_accum = 0.0;
        s->mic_stream = volly_win_audio_start(
            s->active_mic[0] ? s->active_mic : NULL, on_win_mic_pcm, s
        );
    } else if (!want && s->mic_stream) {
        volly_win_audio_stop(s->mic_stream);
        s->mic_stream = NULL;
    }
}

static int opt_choice_count(WinOptId id) {
    switch (id) {
        case WOID_POSITION:        return 7;
        case WOID_THEME:           return 6;
        case WOID_CAPTIONS:        return 3;
        case WOID_HW_TIER:         return 3;
        case WOID_CLEANUP_MODE:    return 3;
        case WOID_IDLE_UNLOAD:     return 5;
        case WOID_PRIMARY_LANG:    return 10;
        case WOID_SECONDARY_LANG:  return 10;
        case WOID_PRIMARY_THEME:   return 6;
        case WOID_SECONDARY_THEME: return 6;
        case WOID_HIST_RAM:        return 8;
        case WOID_HIST_DISK:       return 8;
        default:                   return 2;
    }
}

static const char *opt_choice_label(WinOptId id, int idx) {
    switch (id) {
        case WOID_POSITION:        return kPosLabels[iclamp(idx, 0, 6)];
        case WOID_THEME:           return kThemeLabels[iclamp(idx, 0, 5)];
        case WOID_CAPTIONS:        return kCapLabels[iclamp(idx, 0, 2)];
        case WOID_HW_TIER:         return kTierLabels[iclamp(idx, 0, 2)];
        case WOID_CLEANUP_MODE:    return kCleanupLabels[iclamp(idx, 0, 2)];
        case WOID_IDLE_UNLOAD:     return kIdleLabels[iclamp(idx, 0, 4)];
        case WOID_PRIMARY_LANG:    return kLangLabels[iclamp(idx, 0, 9)];
        case WOID_SECONDARY_LANG:  return kLangLabels[iclamp(idx, 0, 9)];
        case WOID_PRIMARY_THEME:   return kThemeLabels[iclamp(idx, 0, 5)];
        case WOID_SECONDARY_THEME: return kThemeLabels[iclamp(idx, 0, 5)];
        case WOID_HIST_RAM:        return kRamLabels[iclamp(idx, 0, 7)];
        case WOID_HIST_DISK:       return kDiskLabels[iclamp(idx, 0, 7)];
        default:                   return idx ? "On" : "Off";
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

        case WOID_HW_TIER:          return (double)current_hw_tier_idx(c);
        case WOID_CLEANUP_MODE:     return (double)c->cleanup_mode;
        case WOID_APP_AWARE:        return c->app_aware ? 1.0 : 0.0;
        case WOID_IDLE_UNLOAD: {
            int v = c->asr_idle_unload_secs > 0 ? c->asr_idle_unload_secs : c->llm_idle_unload_secs;
            int best = 0;
            for (int i = 0; i < 5; i++) {
                if (abs(kIdleVals[i] - v) < abs(kIdleVals[best] - v)) best = i;
            }
            return (double)best;
        }
        case WOID_ON_DEMAND:        return c->asr_on_demand_loading ? 1.0 : 0.0;

        case WOID_PRIMARY_LANG:     return (double)find_str_idx(kLangCodes, 10, c->primary_language);
        case WOID_SECONDARY_LANG:   return (double)find_str_idx(kLangCodes, 10, c->secondary_language);
        case WOID_PRIMARY_THEME:    return (double)find_str_idx(kThemeNames, 6, lang_theme_for(c, c->primary_language));
        case WOID_SECONDARY_THEME:  return (double)find_str_idx(kThemeNames, 6, lang_theme_for(c, c->secondary_language));

        case WOID_WAKE_ENABLED:     return c->wake_enabled ? 1.0 : 0.0;
        case WOID_WAKE_THRESHOLD:   return c->wake_threshold;
        case WOID_AUTO_STOP:        return c->auto_stop_enabled ? 1.0 : 0.0;
        case WOID_SILENCE_MS:       return (double)c->auto_stop_silence_ms;
        case WOID_AUTO_STOP_TOGGLE: return c->auto_stop_on_toggle ? 1.0 : 0.0;

        case WOID_VOICE_CMDS:       return c->commands_enabled ? 1.0 : 0.0;
        case WOID_TRAILING_SEND:    return c->commands_trailing_send ? 1.0 : 0.0;
        case WOID_RESTORE_CLIP:     return c->asr_restore_clipboard ? 1.0 : 0.0;
        case WOID_HIST_RAM: {
            int best = 0;
            for (int i = 0; i < 8; i++) {
                if (abs(kRamVals[i] - c->history_ram_limit) < abs(kRamVals[best] - c->history_ram_limit)) best = i;
            }
            return (double)best;
        }
        case WOID_HIST_DISK: {
            if (!c->history_disk_enabled || c->history_disk_limit <= 0) return 0.0;
            int best = 1;
            for (int i = 1; i < 8; i++) {
                if (abs(kDiskVals[i] - c->history_disk_limit) < abs(kDiskVals[best] - c->history_disk_limit)) best = i;
            }
            return (double)best;
        }
    }
    return 0.0;
}

static void opt_format_value(const WinSettings *s, const WinSettingOpt *opt, char *buf, size_t cap) {
    double v = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_BOOL) {
        snprintf(buf, cap, "%s", v > 0.5 ? "On" : "Off");
        return;
    }
    if (opt->kind == WOPT_CHOICE) {
        snprintf(buf, cap, "%s", opt_choice_label(opt->id, (int)lrint(v)));
        return;
    }
    switch (opt->id) {
        case WOID_NOISE_GATE:
        case WOID_CEILING_DB:       snprintf(buf, cap, "%.0f dB", v); break;
        case WOID_MIC_GAIN:         snprintf(buf, cap, "%.1f\xC3\x97", v); break;
        case WOID_PREVIEW_INTERVAL: snprintf(buf, cap, "%.0f ms", v); break;
        case WOID_GLOW_INTENSITY:   snprintf(buf, cap, "%.0f%%", v * 100.0); break;
        case WOID_EDGE_MARGIN:      snprintf(buf, cap, "%.0f px", v); break;
        case WOID_WAKE_THRESHOLD:   snprintf(buf, cap, "%.2f", v); break;
        case WOID_SILENCE_MS:       snprintf(buf, cap, "%.1f s", v / 1000.0); break;
        default:                    snprintf(buf, cap, "%.1f", v); break;
    }
}

static void settings_reposition_window(WinSettings *s);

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
            settings_reposition_window(s);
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
            s->cfg->glow_intensity = dclamp(raw_val, 0.0, 1.5);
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

        case WOID_HW_TIER: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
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
            break;
        }
        case WOID_CLEANUP_MODE: {
            int idx = iclamp((int)lrint(raw_val), 0, 2);
            s->cfg->cleanup_mode = (VollyCleanupMode)idx;
            snprintf(tval, sizeof(tval), "\"%s\"", kCleanupNames[idx]);
            if (p) volly_config_write_key(p, "llm", "cleanup_mode", tval);
            break;
        }
        case WOID_APP_AWARE:
            s->cfg->app_aware = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "llm", "app_aware", s->cfg->app_aware ? "true" : "false");
            break;
        case WOID_IDLE_UNLOAD: {
            int idx  = iclamp((int)lrint(raw_val), 0, 4);
            int secs = kIdleVals[idx];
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
        case WOID_AUTO_STOP:
            s->cfg->auto_stop_enabled = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "wake", "auto_stop", s->cfg->auto_stop_enabled ? "true" : "false");
            break;
        case WOID_SILENCE_MS:
            s->cfg->auto_stop_silence_ms = iclamp((int)lrint(raw_val), 1200, 6000);
            snprintf(tval, sizeof(tval), "%d", s->cfg->auto_stop_silence_ms);
            if (p) volly_config_write_key(p, "wake", "auto_stop_silence_ms", tval);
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
        case WOID_RESTORE_CLIP:
            s->cfg->asr_restore_clipboard = (raw_val > 0.5);
            if (p) volly_config_write_key(p, "asr", "restore_clipboard", s->cfg->asr_restore_clipboard ? "true" : "false");
            break;
        case WOID_HIST_RAM: {
            int idx = iclamp((int)lrint(raw_val), 0, 7);
            s->cfg->history_ram_limit = kRamVals[idx];
            snprintf(tval, sizeof(tval), "%d", s->cfg->history_ram_limit);
            if (p) volly_config_write_key(p, "history", "ram_limit", tval);
            break;
        }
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
    }

    s->modified = true;
    if (s->on_changed) s->on_changed(s->cfg, s->on_changed_ud);
}

static void settings_step_value(WinSettings *s, int dir) {
    const WinSettingOpt *opt = current_opt(s);
    double cur = opt_get_value(s, opt->id);
    if (opt->kind == WOPT_BOOL) {
        settings_save_and_apply(s, opt, cur > 0.5 ? 0.0 : 1.0);
    } else if (opt->kind == WOPT_CHOICE) {
        int n  = opt_choice_count(opt->id);
        int nx = ((int)lrint(cur) + dir + n) % n;
        settings_save_and_apply(s, opt, (double)nx);
    } else {
        double nx = dclamp(cur + (double)dir * opt->step_v, opt->min_v, opt->max_v);
        settings_save_and_apply(s, opt, nx);
    }
}

/* ---------- Cached A8 Crisp + 2-Pass Separable Box-Blurred Glyph Engine ---------- */

static void clear_text_cache(WinSettings *s) {
    for (int i = 0; i < s->cache_count; i++) {
        free(s->cache[i].mask);
        free(s->cache[i].blur_mask);
        s->cache[i].mask      = NULL;
        s->cache[i].blur_mask = NULL;
    }
    s->cache_count = 0;
}

static void blur_a8_inplace(uint8_t *data, int w, int h, int radius) {
    if (!data || radius <= 0 || w <= 2 || h <= 2) return;
    uint8_t *tmp = (uint8_t *)calloc((size_t)w * (size_t)h, 1);
    if (!tmp) return;
    int diam = radius * 2 + 1;

    for (int pass = 0; pass < 2; pass++) {
        for (int y = 0; y < h; y++) {
            const uint8_t *src = data + (size_t)y * (size_t)w;
            uint8_t       *dst = tmp  + (size_t)y * (size_t)w;
            int sum = 0;
            for (int k = -radius; k <= radius; k++) sum += src[iclamp(k, 0, w - 1)];
            for (int x = 0; x < w; x++) {
                dst[x] = (uint8_t)(sum / diam);
                sum += (int)src[iclamp(x + radius + 1, 0, w - 1)] - (int)src[iclamp(x - radius, 0, w - 1)];
            }
        }
        for (int x = 0; x < w; x++) {
            int sum = 0;
            for (int k = -radius; k <= radius; k++) sum += tmp[(size_t)iclamp(k, 0, h - 1) * (size_t)w + (size_t)x];
            for (int y = 0; y < h; y++) {
                data[(size_t)y * (size_t)w + (size_t)x] = (uint8_t)(sum / diam);
                sum += (int)tmp[(size_t)iclamp(y + radius + 1, 0, h - 1) * (size_t)w + (size_t)x]
                     - (int)tmp[(size_t)iclamp(y - radius,     0, h - 1) * (size_t)w + (size_t)x];
            }
        }
    }
    free(tmp);
}

static const WinCachedMask *get_cached_mask(WinSettings *s, const char *text, int size_pt, int weight) {
    if (!text || !*text) return NULL;
    char key[96];
    snprintf(key, sizeof(key), "%d:%d:%s", size_pt, weight, text);

    for (int i = 0; i < s->cache_count; i++) {
        if (strcmp(s->cache[i].key, key) == 0) return &s->cache[i];
    }
    if (s->cache_count >= SET_CACHE_CAP) clear_text_cache(s);

    WinCachedMask *cm = &s->cache[s->cache_count++];
    memset(cm, 0, sizeof(*cm));
    volly_strlcpy(cm->key, key, sizeof(cm->key));

    wchar_t wtext[160] = {0};
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, wtext, 160);
    if (wlen > 0) wlen--;

    /* Exact Linux 96-DPI Pango point -> pixel conversion: 1 pt = 4/3 px */
    int px_h = (int)lrint((double)size_pt * (4.0 / 3.0));
    if (px_h < 10) px_h = 10;

    HFONT hf = CreateFontW(
        -px_h, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
    );
    HFONT old_f = (HFONT)SelectObject(s->glyph_dc, hf);

    SIZE sz = { 16, px_h };
    if (wlen > 0) GetTextExtentPoint32W(s->glyph_dc, wtext, wlen, &sz);
    TEXTMETRICW tm;
    memset(&tm, 0, sizeof(tm));
    GetTextMetricsW(s->glyph_dc, &tm);

    int tw = iclamp((int)sz.cx + 2, 1, s->glyph_w - SET_CACHE_PAD * 2);
    int th = iclamp((int)sz.cy + 2, 1, s->glyph_h - SET_CACHE_PAD * 2);
    int sw = tw + SET_CACHE_PAD * 2;
    int sh = th + SET_CACHE_PAD * 2;

    for (int y = 0; y < sh; y++) {
        memset(s->glyph_px + (size_t)y * (size_t)s->glyph_w * 4U, 0, (size_t)sw * 4U);
    }
    SetBkMode(s->glyph_dc, TRANSPARENT);
    SetTextColor(s->glyph_dc, RGB(255, 255, 255));
    if (wlen > 0) {
        TextOutW(s->glyph_dc, SET_CACHE_PAD, SET_CACHE_PAD, wtext, wlen);
    }
    GdiFlush();

    SelectObject(s->glyph_dc, old_f);
    DeleteObject(hf);

    cm->sw        = sw;
    cm->sh        = sh;
    cm->w         = (double)sz.cx;
    cm->h         = (double)sz.cy;
    cm->ascent    = (tm.tmAscent > 0) ? (double)tm.tmAscent : (cm->h * 0.78);
    cm->mask      = (uint8_t *)calloc((size_t)sw * (size_t)sh, 1);
    cm->blur_mask = (uint8_t *)calloc((size_t)sw * (size_t)sh, 1);
    if (cm->mask && cm->blur_mask) {
        for (int y = 0; y < sh; y++) {
            const uint8_t *sr = s->glyph_px + (size_t)y * (size_t)s->glyph_w * 4U;
            uint8_t       *dr = cm->mask + (size_t)y * (size_t)sw;
            for (int x = 0; x < sw; x++) {
                uint8_t b = sr[x * 4 + 0], g = sr[x * 4 + 1], r = sr[x * 4 + 2];
                uint8_t m = (r > g) ? r : g;
                if (b > m) m = b;
                dr[x] = m;
            }
        }
        memcpy(cm->blur_mask, cm->mask, (size_t)sw * (size_t)sh);
        /* Exact Linux radius ~1.6-2px delicate optical depth-of-field twin */
        blur_a8_inplace(cm->blur_mask, sw, sh, 2);
    }
    return cm;
}

static void blit_a8_mask(
    WinSettings *s, const uint8_t *mask, int mw, int mh,
    double x, double cy, double ox, double oy, double scale,
    double r, double g, double b, double a, bool shadow, bool use_bilinear
) {
    if (!mask || a <= 0.006 || scale <= 0.05) return;
    const double pad = (double)SET_CACHE_PAD;
    double inv_sc    = 1.0 / scale;

    for (int pass = shadow ? 0 : 1; pass < 2; pass++) {
        bool is_sh = (pass == 0);
        double pr  = is_sh ? 0.0 : r;
        double pg  = is_sh ? 0.0 : g;
        double pb  = is_sh ? 0.0 : b;
        double pa  = is_sh ? (0.72 * a) : a;
        double dy_off = is_sh ? 1.8 : 0.0;

        double dst_x0 = use_bilinear ? (x + (ox - pad) * scale) : (floor(x + ox + 0.5) - pad);
        double dst_y0 = use_bilinear ? (cy + dy_off + (oy - pad) * scale) : (floor(cy + oy + dy_off + 0.5) - pad);
        double dst_w  = (double)mw * (use_bilinear ? scale : 1.0);
        double dst_h  = (double)mh * (use_bilinear ? scale : 1.0);

        int ix0 = iclamp((int)floor(dst_x0), 0, s->surf_w);
        int iy0 = iclamp((int)floor(dst_y0), 0, s->surf_h);
        int ix1 = iclamp((int)ceil(dst_x0 + dst_w), 0, s->surf_w);
        int iy1 = iclamp((int)ceil(dst_y0 + dst_h), 0, s->surf_h);

        for (int py = iy0; py < iy1; py++) {
            uint8_t *row = s->pixels + (size_t)py * (size_t)s->surf_w * 4U;
            if (!use_bilinear) {
                int sy = py - (int)floor(dst_y0 + 0.5);
                if (sy < 0 || sy >= mh) continue;
                const uint8_t *mr = mask + (size_t)sy * (size_t)mw;
                int base_x = (int)floor(dst_x0 + 0.5);
                for (int px = ix0; px < ix1; px++) {
                    int sx = px - base_x;
                    if (sx < 0 || sx >= mw) continue;
                    uint8_t m = mr[sx];
                    if (m == 0) continue;
                    blend_rgba_f(row + px * 4, pr, pg, pb, pa * ((double)m / 255.0));
                }
            } else {
                double sy = ((double)py + 0.5 - dst_y0) * inv_sc - 0.5;
                int sy0 = (int)floor(sy);
                int sy1 = sy0 + 1;
                double fy = sy - (double)sy0;
                if (sy1 < 0 || sy0 >= mh) continue;
                int csy0 = iclamp(sy0, 0, mh - 1);
                int csy1 = iclamp(sy1, 0, mh - 1);
                const uint8_t *r0 = mask + (size_t)csy0 * (size_t)mw;
                const uint8_t *r1 = mask + (size_t)csy1 * (size_t)mw;

                for (int px = ix0; px < ix1; px++) {
                    double sx = ((double)px + 0.5 - dst_x0) * inv_sc - 0.5;
                    int sx0 = (int)floor(sx);
                    int sx1 = sx0 + 1;
                    if (sx1 < 0 || sx0 >= mw) continue;
                    double fx = sx - (double)sx0;
                    int csx0 = iclamp(sx0, 0, mw - 1);
                    int csx1 = iclamp(sx1, 0, mw - 1);
                    double m0 = (double)r0[csx0] * (1.0 - fx) + (double)r0[csx1] * fx;
                    double m1 = (double)r1[csx0] * (1.0 - fx) + (double)r1[csx1] * fx;
                    double mv = (m0 * (1.0 - fy) + m1 * fy) / 255.0;
                    if (mv <= 0.004) continue;
                    blend_rgba_f(row + px * 4, pr, pg, pb, pa * mv);
                }
            }
        }
    }
}

static void draw_text_dof(
    WinSettings *s, const char *text,
    double x, double cy, int align, /* -1 left, 0 center, +1 right */
    int size_pt, int weight, double scale, double blur_mix,
    double r, double g, double b, double a,
    bool shadow, bool is_moving
) {
    if (!text || !*text || a <= 0.01 || scale <= 0.05) return;
    const WinCachedMask *cm = get_cached_mask(s, text, size_pt, weight);
    if (!cm || !cm->mask) return;

    double bm = dclamp(blur_mix, 0.0, 1.0);
    bool use_bil = is_moving || (fabs(scale - 1.0) > 0.004) || (bm > 0.01);
    double ox = (align == 0) ? (-cm->w * 0.5) : ((align > 0) ? (-cm->w) : 0.0);
    double oy = -cm->h * 0.5;

    if (bm < 0.99) {
        blit_a8_mask(s, cm->mask, cm->sw, cm->sh, x, cy, ox, oy, scale, r, g, b, a * (1.0 - bm), shadow, use_bil);
    }
    if (bm > 0.01 && cm->blur_mask) {
        blit_a8_mask(s, cm->blur_mask, cm->sw, cm->sh, x, cy, ox, oy, scale, r, g, b, a * bm, shadow && bm < 0.7, true);
    }
}

static void draw_text_smooth(
    WinSettings *s, const char *text,
    double x, double cy, int align,
    int size_pt, int weight, double scale,
    double r, double g, double b, double a,
    bool shadow, bool is_moving
) {
    draw_text_dof(s, text, x, cy, align, size_pt, weight, scale, 0.0, r, g, b, a, shadow, is_moving);
}

/* ---------- Exact Linux Visual Primitives ---------- */

static void blit_glow_bilinear(WinSettings *s) {
    const int sw = SET_GLOW_W, sh = SET_GLOW_H;
    const int dw = s->surf_w,  dh = s->surf_h;
    const uint8_t *src = s->glow_small;
    uint8_t       *dst = s->pixels;

    for (int y = 0; y < dh; y++) {
        float gy = ((float)y + 0.5f) * (float)sh / (float)dh - 0.5f;
        if (gy < 0.0f) gy = 0.0f;
        int y0 = (int)gy, y1 = y0 + 1;
        if (y1 >= sh) y1 = sh - 1;
        float fy = gy - (float)y0;
        const uint8_t *r0 = src + (size_t)y0 * (size_t)sw * 4U;
        const uint8_t *r1 = src + (size_t)y1 * (size_t)sw * 4U;
        uint8_t *dr       = dst + (size_t)y  * (size_t)dw * 4U;

        for (int x = 0; x < dw; x++) {
            float gx = ((float)x + 0.5f) * (float)sw / (float)dw - 0.5f;
            if (gx < 0.0f) gx = 0.0f;
            int x0 = (int)gx, x1 = x0 + 1;
            if (x1 >= sw) x1 = sw - 1;
            float fx = gx - (float)x0;
            const uint8_t *p00 = r0 + x0 * 4, *p10 = r0 + x1 * 4;
            const uint8_t *p01 = r1 + x0 * 4, *p11 = r1 + x1 * 4;
            for (int c = 0; c < 4; c++) {
                float top = (float)p00[c] + ((float)p10[c] - (float)p00[c]) * fx;
                float bot = (float)p01[c] + ((float)p11[c] - (float)p01[c]) * fx;
                dr[x * 4 + c] = (uint8_t)(top + (bot - top) * fy + 0.5f);
            }
        }
    }
}

/* Exact Linux paint_soft_mist: continuous smooth dark contrast veil (alpha stops 0.66->0.50->0.18->0) */
static void paint_soft_mist(WinSettings *s, double cx, double cy, double rx, double ry, double alpha) {
    if (alpha <= 0.01) return;
    int x0 = iclamp((int)floor(cx - rx), 0, s->surf_w);
    int y0 = iclamp((int)floor(cy - ry), 0, s->surf_h);
    int x1 = iclamp((int)ceil(cx + rx),  0, s->surf_w);
    int y1 = iclamp((int)ceil(cy + ry),  0, s->surf_h);
    double inv_rx = 1.0 / fmax(1.0, rx);
    double inv_ry = 1.0 / fmax(1.0, ry);

    for (int y = y0; y < y1; y++) {
        double dy = ((double)y + 0.5 - cy) * inv_ry;
        double dy2 = dy * dy;
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = x0; x < x1; x++) {
            double dx = ((double)x + 0.5 - cx) * inv_rx;
            double d2 = dx * dx + dy2;
            if (d2 >= 1.0) continue;
            double d = sqrt(d2);
            double a;
            if      (d < 0.44) a = 0.66 - (0.16 * (d / 0.44));
            else if (d < 0.76) a = 0.50 - (0.32 * ((d - 0.44) / 0.32));
            else               a = 0.18 * (1.0 - (d - 0.76) / 0.24);
            blend_rgba_f(row + x * 4, 0.014, 0.018, 0.030, a * alpha);
        }
    }
}

/* Exact Linux paint_soft_aura: radial colored light bloom, optionally clipped inside pill SDF! */
static void paint_soft_aura(
    WinSettings *s, double cx, double cy, double rx, double ry, VollyGlowRgb ac, double alpha,
    bool clip_pill, float pcx, float pcy, float phx, float phy, float pr
) {
    if (alpha <= 0.01) return;
    int x0 = iclamp((int)floor(cx - rx), 0, s->surf_w);
    int y0 = iclamp((int)floor(cy - ry), 0, s->surf_h);
    int x1 = iclamp((int)ceil(cx + rx),  0, s->surf_w);
    int y1 = iclamp((int)ceil(cy + ry),  0, s->surf_h);
    double inv_rx = 1.0 / fmax(1.0, rx);
    double inv_ry = 1.0 / fmax(1.0, ry);

    for (int y = y0; y < y1; y++) {
        double dy = ((double)y + 0.5 - cy) * inv_ry;
        double dy2 = dy * dy;
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = x0; x < x1; x++) {
            double dx = ((double)x + 0.5 - cx) * inv_rx;
            double d2 = dx * dx + dy2;
            if (d2 >= 1.0) continue;
            double cov = 1.0;
            if (clip_pill) {
                float dp = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, pcx, pcy, phx, phy, pr);
                if (dp >= 0.5f) continue;
                if (dp > -0.5f) cov = (double)(0.5f - dp);
            }
            double d = sqrt(d2);
            double g;
            if      (d < 0.45) g = 0.36 - (0.20 * (d / 0.45));
            else if (d < 0.80) g = 0.16 - (0.13 * ((d - 0.45) / 0.35));
            else               g = 0.03 * (1.0 - (d - 0.80) / 0.20);
            blend_rgba_f(row + x * 4, ac.r, ac.g, ac.b, g * alpha * cov);
        }
    }
}

/* Exact Linux smoked-obsidian frosted glass pill + true erfc Gaussian drop shadow (matches CSS blur)! */
static void draw_frosted_pill(WinSettings *s, double x0, double y0, double w, double h, double alpha) {
    if (alpha <= 0.01) return;
    float cx = (float)(x0 + w * 0.5);
    float cy = (float)(y0 + h * 0.5);
    float r  = (float)(h * 0.5);
    float hx = (float)(w * 0.5) - r;
    float hy = 0.0f;

    /* Generous bounding box so the wide feathered Gaussian tail never clips */
    int ix0 = iclamp((int)floor(x0 - 54.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(y0 - 44.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(x0 + w + 54.0), 0, s->surf_w);
    int iy1 = iclamp((int)ceil(y0 + h + 62.0), 0, s->surf_h);

    const double inv_s2 = 1.0 / (16.5 * 1.41421356237); /* sigma=16.5px -> smooth CSS 28-32px blur feather! */

    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        double t_v = dclamp(((double)y + 0.5 - y0) / fmax(1.0, h), 0.0, 1.0);
        for (int x = ix0; x < ix1; x++) {
            float fx = (float)x + 0.5f, fy = (float)y + 0.5f;

            /* 1. True Gaussian-convolved pill shadow via erfc(ds / (sigma*sqrt(2))):
             *    fades smoothly across ds=0 with ZERO hard inner silhouette or "bigger pill" edge!
             */
            float dp = sdf_rrect(fx, fy, cx, cy, hx, hy, r);
            float ds = sdf_rrect(fx, fy - 8.0f, cx, cy, hx, hy, r);
            if (dp > -0.5f && ds < 48.0f) {
                double sa = 0.42 * 0.5 * erfc((double)ds * inv_s2) * alpha;
                if (sa > 0.002) blend_rgba_f(row + x * 4, 0.0, 0.0, 0.0, sa);
            }

            /* 2. Frosted smoked-obsidian glass body (deep smoked obsidian + subtle glass sheen) */
            if (dp < 0.5f) {
                double cov = (dp <= -0.5f) ? 1.0 : (double)(0.5f - dp);
                double br = 10.0 / 255.0, bg = 12.0 / 255.0, bb = 15.0 / 255.0;
                double sheen = (t_v < 0.42)
                    ? (0.055 - 0.045 * (t_v / 0.42))
                    : (0.010 * (1.0 - (t_v - 0.42) / 0.58));
                double shade = (t_v > 0.42) ? (0.16 * ((t_v - 0.42) / 0.58)) : 0.0;
                double rr  = dclamp(br * (1.0 - shade) + sheen, 0.0, 1.0);
                double gg  = dclamp(bg * (1.0 - shade) + sheen, 0.0, 1.0);
                double bb2 = dclamp(bb * (1.0 - shade) + sheen, 0.0, 1.0);
                blend_rgba_f(row + x * 4, rr, gg, bb2, 0.88 * alpha * cov);
            }
        }
    }
}

static void fill_rrect(
    WinSettings *s, double x0, double y0, double w, double h, double r,
    double cr, double cg, double cb, double ca
) {
    if (w <= 0.1 || h <= 0.1 || ca <= 0.005) return;
    double mr = fmin(r, fmin(w, h) * 0.5);
    float cx = (float)(x0 + w * 0.5), cy = (float)(y0 + h * 0.5);
    float hx = (float)(w * 0.5 - mr), hy = (float)(h * 0.5 - mr), fr = (float)mr;
    int ix0 = iclamp((int)floor(x0 - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(y0 - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(x0 + w + 1.0), 0, s->surf_w);
    int iy1 = iclamp((int)ceil(y0 + h + 1.0), 0, s->surf_h);
    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, fr);
            if (d < 0.5f) {
                double cov = (d <= -0.5f) ? 1.0 : (double)(0.5f - d);
                blend_rgba_f(row + x * 4, cr, cg, cb, ca * cov);
            }
        }
    }
}

static void stroke_rrect(
    WinSettings *s, double x0, double y0, double w, double h, double r, double lw,
    double cr, double cg, double cb, double ca
) {
    if (w <= 0.1 || h <= 0.1 || ca <= 0.005) return;
    double mr = fmin(r, fmin(w, h) * 0.5);
    float cx = (float)(x0 + w * 0.5), cy = (float)(y0 + h * 0.5);
    float hx = (float)(w * 0.5 - mr), hy = (float)(h * 0.5 - mr), fr = (float)mr;
    float hl = (float)(lw * 0.5);
    int ix0 = iclamp((int)floor(x0 - lw - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(y0 - lw - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(x0 + w + lw + 1.0), 0, s->surf_w);
    int iy1 = iclamp((int)ceil(y0 + h + lw + 1.0), 0, s->surf_h);
    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = fabsf(sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, fr)) - hl;
            if (d < 0.5f) {
                double cov = (d <= -0.5f) ? 1.0 : (double)(0.5f - d);
                blend_rgba_f(row + x * 4, cr, cg, cb, ca * cov);
            }
        }
    }
}

static void fill_circle(WinSettings *s, double cx, double cy, double r, double cr, double cg, double cb, double ca) {
    if (r <= 0.1 || ca <= 0.005) return;
    int ix0 = iclamp((int)floor(cx - r - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(cy - r - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(cx + r + 1.0),  0, s->surf_w);
    int iy1 = iclamp((int)ceil(cy + r + 1.0),  0, s->surf_h);
    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        double dy = (double)y + 0.5 - cy;
        for (int x = ix0; x < ix1; x++) {
            double dx = (double)x + 0.5 - cx;
            double d  = sqrt(dx * dx + dy * dy) - r;
            if (d < 0.5) {
                double cov = (d <= -0.5) ? 1.0 : (0.5 - d);
                blend_rgba_f(row + x * 4, cr, cg, cb, ca * cov);
            }
        }
    }
}

static void stroke_circle(
    WinSettings *s, double cx, double cy, double r, double lw,
    double cr, double cg, double cb, double ca
) {
    if (r <= 0.1 || ca <= 0.005) return;
    double hl = lw * 0.5;
    int ix0 = iclamp((int)floor(cx - r - lw - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(cy - r - lw - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(cx + r + lw + 1.0),  0, s->surf_w);
    int iy1 = iclamp((int)ceil(cy + r + lw + 1.0),  0, s->surf_h);
    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        double dy = (double)y + 0.5 - cy;
        for (int x = ix0; x < ix1; x++) {
            double dx = (double)x + 0.5 - cx;
            double d  = fabs(sqrt(dx * dx + dy * dy) - r) - hl;
            if (d < 0.5) {
                double cov = (d <= -0.5) ? 1.0 : (0.5 - d);
                blend_rgba_f(row + x * 4, cr, cg, cb, ca * cov);
            }
        }
    }
}

static void fill_rrect_3color_grad(
    WinSettings *s, double x0, double y0, double full_w, double clip_w, double h, double r,
    const VollyGlowRgb cols[3], double alpha
) {
    if (clip_w <= 0.1 || h <= 0.1 || alpha <= 0.005) return;
    double mr = fmin(r, fmin(clip_w, h) * 0.5);
    float cx = (float)(x0 + clip_w * 0.5), cy = (float)(y0 + h * 0.5);
    float hx = (float)(clip_w * 0.5 - mr), hy = (float)(h * 0.5 - mr), fr = (float)mr;
    int ix0 = iclamp((int)floor(x0 - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(y0 - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(x0 + clip_w + 1.0), 0, s->surf_w);
    int iy1 = iclamp((int)ceil(y0 + h + 1.0), 0, s->surf_h);

    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, fr);
            if (d >= 0.5f) continue;
            double cov = (d <= -0.5f) ? 1.0 : (double)(0.5f - d);
            double t = dclamp(((double)x + 0.5 - x0) / fmax(1.0, full_w), 0.0, 1.0);
            VollyGlowRgb c;
            if (t < 0.5) {
                double u = t * 2.0;
                c.r = cols[0].r + (cols[1].r - cols[0].r) * u;
                c.g = cols[0].g + (cols[1].g - cols[0].g) * u;
                c.b = cols[0].b + (cols[1].b - cols[0].b) * u;
            } else {
                double u = (t - 0.5) * 2.0;
                c.r = cols[1].r + (cols[2].r - cols[1].r) * u;
                c.g = cols[1].g + (cols[2].g - cols[1].g) * u;
                c.b = cols[1].b + (cols[2].b - cols[1].b) * u;
            }
            blend_rgba_f(row + x * 4, c.r, c.g, c.b, (0.92 + 0.08 * t) * alpha * cov);
        }
    }
}

static void fill_rrect_hsl_bar(
    WinSettings *s, double x0, double y0, double w, double h, double r,
    int ch, double cur_h, double cur_s, double cur_l, double alpha
) {
    if (w <= 0.1 || h <= 0.1 || alpha <= 0.005) return;
    double mr = fmin(r, fmin(w, h) * 0.5);
    float cx = (float)(x0 + w * 0.5), cy = (float)(y0 + h * 0.5);
    float hx = (float)(w * 0.5 - mr), hy = (float)(h * 0.5 - mr), fr = (float)mr;
    int ix0 = iclamp((int)floor(x0 - 1.0), 0, s->surf_w);
    int iy0 = iclamp((int)floor(y0 - 1.0), 0, s->surf_h);
    int ix1 = iclamp((int)ceil(x0 + w + 1.0), 0, s->surf_w);
    int iy1 = iclamp((int)ceil(y0 + h + 1.0), 0, s->surf_h);

    for (int y = iy0; y < iy1; y++) {
        uint8_t *row = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, fr);
            if (d >= 0.5f) continue;
            double cov = (d <= -0.5f) ? 1.0 : (double)(0.5f - d);
            double t = dclamp(((double)x + 0.5 - x0) / fmax(1.0, w), 0.0, 1.0);
            VollyGlowRgb c;
            if (ch == 0) {
                c = hsl_to_rgb(t * 360.0, fmax(0.55, cur_s), dclamp(cur_l, 0.38, 0.65));
            } else if (ch == 1) {
                c = hsl_to_rgb(cur_h, t, cur_l);
            } else {
                c = hsl_to_rgb(cur_h, cur_s, 0.20 + t * 0.65);
            }
            blend_rgba_f(row + x * 4, c.r, c.g, c.b, 0.96 * alpha * cov);
        }
    }
}

/* ---------- Exact Linux Live Contextual Previews ---------- */

/* Preview 1: 7-dot mini-monitor for HUD -> Position */
static void draw_position_preview(WinSettings *s, double cx, double cy, VollyPosition pos, VollyGlowRgb ac, double alpha) {
    const double w = 88.0, h = 50.0;
    double x0 = cx - w * 0.5, y0 = cy - h * 0.5;
    fill_rrect(s, x0, y0, w, h, 9.0, 0.04, 0.05, 0.08, 0.58 * alpha);
    stroke_rrect(s, x0, y0, w, h, 9.0, 1.0, 1.0, 1.0, 1.0, 0.16 * alpha);

    const double pts[7][2] = {
        { 0.50, 0.80 }, { 0.18, 0.80 }, { 0.82, 0.80 },
        { 0.50, 0.20 }, { 0.18, 0.20 }, { 0.82, 0.20 },
        { 0.50, 0.50 },
    };
    for (int i = 0; i < 7; i++) {
        double px = x0 + pts[i][0] * w;
        double py = y0 + pts[i][1] * h;
        if ((int)pos == i) {
            paint_soft_aura(s, px, py, 16.0, 11.0, ac, alpha, false, 0, 0, 0, 0, 0);
            fill_rrect(s, px - 9.0, py - 2.6, 18.0, 5.2, 2.6,
                       ac.r * 0.5 + 0.5, ac.g * 0.5 + 0.5, ac.b * 0.5 + 0.5, 0.98 * alpha);
        } else {
            fill_circle(s, px, py, 2.2, 0.85, 0.90, 0.94, 0.30 * alpha);
        }
    }
}

/* Preview 2: Exact baseline-aligned expressive captions demo for HUD -> Captions! */
static void draw_captions_preview(WinSettings *s, double cx, double cy, VollyExpressiveMode mode, double alpha) {
    static const char *const kWords[] = { "whisper", "softly,", "speak", "normal,", "SHOUT!" };
    static const double      kVol[]   = { 0.08, 0.14, 0.46, 0.50, 1.00 };
    static const int         kCount   = 5;

    double widths[5] = {0}, heights[5] = {0}, ascents[5] = {0};
    double total_w = 0.0, max_asc = 0.0;

    for (int i = 0; i < kCount; i++) {
        if (mode == VOLLY_EXPR_CHAR) {
            size_t len = strlen(kWords[i]);
            double ww = 0.0;
            for (size_t c = 0; c < len; c++) {
                double t    = (len > 1) ? ((double)c / (double)(len - 1)) : 0.5;
                double arch = sin(t * M_PI);
                double u    = dclamp(kVol[i] * (0.72 + 0.36 * arch), 0.0, 1.0);
                double sc   = 0.55 * (log1p(2.5 * u) / log1p(2.5)) + 0.45 * pow(u, 1.35);
                int pt      = (int)lrint((14.0 + 13.0 * sc) * 0.75);
                int wt      = (u >= 0.82) ? FW_EXTRABOLD : ((u >= 0.42) ? FW_MEDIUM : FW_NORMAL);
                char chs[2] = { kWords[i][c], '\0' };
                const WinCachedMask *cm = get_cached_mask(s, chs, pt, wt);
                if (cm) {
                    ww += cm->w;
                    if (cm->ascent > max_asc) max_asc = cm->ascent;
                }
            }
            widths[i] = ww;
        } else {
            int pt = 14, wt = FW_MEDIUM;
            if (mode == VOLLY_EXPR_WORD) {
                double u  = kVol[i];
                double sc = 0.55 * (log1p(2.5 * u) / log1p(2.5)) + 0.45 * pow(u, 1.35);
                pt = (int)lrint((14.0 + 12.0 * sc) * 0.75);
                wt = (u >= 0.85) ? FW_EXTRABOLD : ((u >= 0.45) ? FW_MEDIUM : FW_NORMAL);
            }
            const WinCachedMask *cm = get_cached_mask(s, kWords[i], pt, wt);
            widths[i]  = cm ? cm->w : 40.0;
            heights[i] = cm ? cm->h : 18.0;
            ascents[i] = cm ? cm->ascent : 14.0;
            if (ascents[i] > max_asc) max_asc = ascents[i];
        }
        total_w += widths[i] + (i > 0 ? 8.0 : 0.0);
    }

    double cur_x  = cx - total_w * 0.5;
    double base_y = cy + max_asc * 0.45;

    for (int i = 0; i < kCount; i++) {
        double wa = (mode == VOLLY_EXPR_OFF) ? alpha : (alpha * (0.76 + 0.24 * kVol[i]));
        if (mode == VOLLY_EXPR_CHAR) {
            size_t len = strlen(kWords[i]);
            double lx = cur_x;
            for (size_t c = 0; c < len; c++) {
                double t    = (len > 1) ? ((double)c / (double)(len - 1)) : 0.5;
                double arch = sin(t * M_PI);
                double u    = dclamp(kVol[i] * (0.72 + 0.36 * arch), 0.0, 1.0);
                double sc   = 0.55 * (log1p(2.5 * u) / log1p(2.5)) + 0.45 * pow(u, 1.35);
                int pt      = (int)lrint((14.0 + 13.0 * sc) * 0.75);
                int wt      = (u >= 0.82) ? FW_EXTRABOLD : ((u >= 0.42) ? FW_MEDIUM : FW_NORMAL);
                char chs[2] = { kWords[i][c], '\0' };
                const WinCachedMask *cm = get_cached_mask(s, chs, pt, wt);
                if (cm) {
                    /* Exact typographic baseline alignment (matches Pango baseline pixel-for-pixel!) */
                    double ly = base_y - cm->ascent + cm->h * 0.5;
                    draw_text_smooth(s, chs, lx, ly, -1, pt, wt, 1.0, 0.98, 0.99, 1.0, wa, true, false);
                    lx += cm->w;
                }
            }
            cur_x = lx + 8.0;
        } else {
            int pt = 14, wt = FW_MEDIUM;
            if (mode == VOLLY_EXPR_WORD) {
                double u  = kVol[i];
                double sc = 0.55 * (log1p(2.5 * u) / log1p(2.5)) + 0.45 * pow(u, 1.35);
                pt = (int)lrint((14.0 + 12.0 * sc) * 0.75);
                wt = (u >= 0.85) ? FW_EXTRABOLD : ((u >= 0.45) ? FW_MEDIUM : FW_NORMAL);
            }
            double ly = base_y - ascents[i] + heights[i] * 0.5;
            draw_text_smooth(s, kWords[i], cur_x, ly, -1, pt, wt, 1.0, 0.98, 0.99, 1.0, wa, true, false);
            cur_x += widths[i] + 8.0;
        }
    }
}

/* Preview 3: Voice-reactive 22-bar luminous waveform (exact match to Linux vox_render_waveform!) */
static void draw_mini_waveform_preview(
    WinSettings *s, double cx, double cy, const VollyGlowRgb cols[3], double alpha
) {
    if (alpha <= 0.01) return;
    const double w = 216.0, h = 26.0;
    double x0 = cx - w * 0.5;
    double vmix = dclamp(s->meter_spring.value * 2.2, 0.0, 1.0);
    double step = w / (double)SET_VOICE_BARS;
    double bar_w = fmax(3.6, step * 0.50);

    for (int i = 0; i < SET_VOICE_BARS; i++) {
        double env  = sin((double)i / (double)(SET_VOICE_BARS - 1) * M_PI);
        double idle = 0.14 + 0.34 * env * (0.5 + 0.5 * sin(s->anim_time * 3.4 + (double)i * 0.42));
        double live = 0.10 + 0.90 * dclamp(s->voice_bars[i], 0.0, 1.0) * (0.45 + 0.55 * env);
        double val  = idle * (1.0 - vmix) + fmax(idle * 0.35, live) * vmix;

        double bh = fmax(bar_w, val * (h - 2.0));
        double bx = x0 + ((double)i + 0.5) * step - bar_w * 0.5;
        double by = cy - bh * 0.5;

        double u = ((double)i / (double)SET_VOICE_BARS) - s->anim_time * 0.22;
        VollyGlowRgb c = sample_cycle(cols, u);
        double ba = (0.72 + 0.28 * val) * alpha;
        fill_rrect(s, bx, by, bar_w, bh, bar_w * 0.5, c.r, c.g, c.b, ba);
    }
}

/* Preview 4: 3 glowing Color Orbs (`Start · Mid · Glow`) for Custom Theme Studio! */
static void draw_custom_color_orbs(WinSettings *s, double cx, double cy, double alpha, bool orbs_focused) {
    if (alpha <= 0.01) return;
    double lens = s->custom_stop_lens.value;
    bool lens_mov = fabs(s->custom_stop_lens.velocity) > 0.02 || fabs((double)s->custom_stop - lens) > 0.002;
    const double spacing = 78.0;

    for (int i = 0; i < 3; i++) {
        double delta = (double)i - lens;
        double mag   = exp(-delta * delta * 1.4);
        double ox    = cx + ((double)i - 1.0) * spacing;
        VollyGlowRgb c = hsl_to_rgb(s->custom_h[i], s->custom_s[i], s->custom_l[i]);

        double r = 7.5 + (orbs_focused ? 4.8 : 3.2) * mag;
        double a = (0.55 + 0.45 * mag) * alpha;

        paint_soft_aura(s, ox, cy, 24.0 + 10.0 * mag, 20.0 + 8.0 * mag, c, a * (0.85 + 0.35 * mag),
                        false, 0, 0, 0, 0, 0);
        fill_circle(s, ox, cy, r, c.r, c.g, c.b, 0.96 * a);

        if (mag > 0.25) {
            stroke_circle(s, ox, cy, r + (orbs_focused ? 3.0 : 2.0), orbs_focused ? 1.8 : 1.2,
                          1.0, 1.0, 1.0, (orbs_focused ? 0.85 : 0.42) * mag * alpha);
        }

        draw_text_smooth(s, kStopLabels[i], ox, cy + r + 11.0, 0, 9, FW_SEMIBOLD,
                         0.90 + 0.14 * mag,
                         0.88 + 0.12 * mag, 0.91 + 0.09 * mag, 0.95 + 0.05 * mag,
                         (0.48 + 0.52 * mag) * alpha, true, lens_mov);
    }
}

/* ---------- Floating Browse Wheel & Edit Preview Renderer ---------- */

static void draw_option_row_pass(
    WinSettings *s, int cat_idx, double opt_val,
    double opt_cx, double wheel_y, bool above, VollyGlowRgb ac,
    double alpha, double x_shift, double extra_blur, double row_scale, double foc_a, bool is_moving
) {
    if (alpha <= 0.01) return;
    const WinSettingCat *cat = &kCats[cat_idx];
    for (int i = 0; i < cat->opt_count; i++) {
        double rel = (double)i - opt_val;
        double d   = fabs(rel);
        if (d > 3.2) continue;

        double ox        = opt_cx + rel * SET_OPT_SPACING + x_shift;
        double focus_w   = exp(-d * d * 2.0);
        double sc        = (0.82 + 0.18 * focus_w) * row_scale;
        double dist_blur = dclamp((d - 0.72) / 1.25, 0.0, 1.0);
        double blur_mix  = dclamp(fmax(dist_blur, extra_blur), 0.0, 1.0);
        double fade      = exp(-d * 0.34) * alpha;

        if (focus_w > 0.25 && foc_a > 0.05 && extra_blur < 0.35) {
            paint_soft_aura(s, ox, wheel_y, 68.0, 20.0, ac, alpha * focus_w * foc_a * (1.0 - extra_blur),
                            false, 0, 0, 0, 0, 0);
        }

        draw_text_dof(s, cat->opts[i].label, ox, wheel_y - (above ? 6.0 : -6.0),
                      0, 14, FW_SEMIBOLD, sc, blur_mix, 0.98, 0.99, 1.0, fade, true, is_moving);

        char vbuf[48];
        opt_format_value(s, &cat->opts[i], vbuf, sizeof(vbuf));
        double vr = 0.82 + (ac.r - 0.82) * focus_w;
        double vg = 0.87 + (ac.g - 0.87) * focus_w;
        double vb = 0.91 + (ac.b - 0.91) * focus_w;
        draw_text_dof(s, vbuf, ox, wheel_y + (above ? 13.0 : -13.0),
                      0, 10, FW_SEMIBOLD, (0.88 + 0.12 * focus_w) * row_scale, blur_mix, vr, vg, vb,
                      fade * (0.72 + 0.24 * focus_w), true, is_moving);
    }
}

/* ---------- Full Frame Composite (1:1 Linux src/settings.c!) ---------- */

static void render_settings_frame(WinSettings *s, float pill_rect_out[4]) {
    double ep = dclamp(s->enter_spring.value, 0.0, 1.0);
    if (ep <= 0.005) {
        memset(s->pixels, 0, (size_t)s->surf_w * (size_t)s->surf_h * 4U);
        return;
    }

    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    bool above = settings_places_above(s);
    double dir = above ? -1.0 : 1.0;

    double pill_w = floor((s->pill_w_spring.value + s->pill_kick.value) * 0.5 + 0.5) * 2.0;
    if (pill_w < 220.0) pill_w = 220.0;
    double pill_h = SET_PILL_H;

    double em = fmax(4.0, (double)(s->cfg ? s->cfg->edge_margin_px : 26) - 20.0 * (1.0 - ep));
    double sm = (double)(s->cfg ? s->cfg->side_margin_px : 28);

    double px0;
    if (pos == VOLLY_POS_BOTTOM_LEFT || pos == VOLLY_POS_TOP_LEFT)       px0 = sm;
    else if (pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT) px0 = (double)s->surf_w - sm - pill_w;
    else                                                                  px0 = ((double)s->surf_w - pill_w) * 0.5;

    double py0;
    if (pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT) py0 = em;
    else if (pos == VOLLY_POS_CENTER)                                                           py0 = (double)s->surf_h - 96.0 - pill_h;
    else                                                                                        py0 = (double)s->surf_h - em - pill_h;

    double pill_cx = px0 + pill_w * 0.5;
    double pill_cy = py0 + pill_h * 0.5;
    s->last_pill_x0 = px0;
    s->last_pill_y0 = py0;
    s->last_pill_w  = pill_w;

    if (pill_rect_out) {
        pill_rect_out[0] = (float)px0;
        pill_rect_out[1] = (float)py0;
        pill_rect_out[2] = (float)pill_w;
        pill_rect_out[3] = (float)pill_h;
    }

    VollyGlowRgb cols[3];
    resolve_palette(s->cfg, s->active_lang, cols);
    VollyGlowRgb ac = {
        dclamp(cols[2].r * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].g * 0.72 + 0.28, 0.0, 1.0),
        dclamp(cols[2].b * 0.72 + 0.28, 0.0, 1.0),
    };

    /* 1. Ambient bezel glow + dark contrast scrim via pure-C17 volly_glow_render_bgra (identical to Linux!) */
    VollyGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)s->surf_w;
    gp.surf_h         = (double)s->surf_h;
    gp.pill_w         = pill_w;
    gp.pill_h         = pill_h;
    gp.pill_cx        = pill_cx;
    gp.pill_cy        = pill_cy;
    gp.position       = pos;
    gp.mode           = VOLLY_GLOW_RECORDING;
    gp.palette[0]     = cols[0];
    gp.palette[1]     = cols[1];
    gp.palette[2]     = cols[2];
    gp.glow_intensity = s->cfg ? s->cfg->glow_intensity : 1.0;
    gp.enter_progress = ep;
    gp.voice_level    = s->mic_stream ? dclamp(0.22 + 0.78 * s->meter_spring.value, 0.22, 1.0) : 0.22;
    gp.anim_time      = s->anim_time;
    gp.edit_mode      = false;
    volly_glow_render_bgra(s->glow_small, SET_GLOW_W, SET_GLOW_H, &gp);
    blit_glow_bilinear(s);

    double ed  = dclamp(s->edit_spring.value, 0.0, 1.0);
    double foc = dclamp(s->focus_spring.value, 0.0, 1.0);
    double br  = (1.0 - ed) * ep;
    double ea  = ed * ep;
    double opt_cx = dclamp(pill_cx, 280.0, (double)s->surf_w - 280.0);
    const WinSettingOpt *opt = current_opt(s);

    bool opt_moving  = fabs(s->opt_spring.velocity) > 0.02 || fabs((double)s->opt_idx[s->cat_idx] - s->opt_spring.value) > 0.002;
    bool ed_moving   = fabs(s->edit_spring.velocity) > 0.02 || fabs((s->editing ? 1.0 : 0.0) - ed) > 0.002;
    bool foc_moving  = fabs(s->focus_spring.velocity) > 0.02 || fabs((s->focus_rail ? 0.0 : 1.0) - foc) > 0.002;
    bool ch_moving   = fabs(s->choice_spring.velocity) > 0.02;
    double swap_t    = dclamp(s->cat_swap_spring.value, 0.0, 1.0);
    bool swap_moving = (swap_t < 0.998);

    /* 2. Smooth readability mist behind floating options / previews */
    paint_soft_mist(s, opt_cx, pill_cy + dir * 64.0, 500.0, 82.0, 0.90 * ep);

    /* 3. BROWSE MODE FLOATING OPTION WHEEL (horizontal DoF blur + vertical focus spring + category glide!) */
    if (br > 0.01) {
        double wheel_y   = pill_cy + dir * (56.0 + 10.0 * foc + ed * 14.0);
        double row_alpha = (0.48 + 0.52 * foc) * br;
        double row_scale = 0.93 + 0.07 * foc;
        double foc_blur  = 0.42 * (1.0 - foc);

        if (swap_moving && s->prev_cat_idx >= 0 && s->prev_cat_idx != s->cat_idx) {
            double out_a = pow(1.0 - swap_t, 1.45) * row_alpha;
            double out_x = -(double)s->cat_swap_dir * 42.0 * swap_t;
            draw_option_row_pass(s, s->prev_cat_idx, s->prev_opt_val,
                                 opt_cx, wheel_y, above, ac, out_a, out_x,
                                 fmax(foc_blur, dclamp(swap_t * 1.15, 0.0, 1.0)),
                                 row_scale, foc, true);
        }

        double in_a    = (swap_moving ? pow(swap_t, 0.85) : 1.0) * row_alpha;
        double in_x    = swap_moving ? ((double)s->cat_swap_dir * 42.0 * (1.0 - swap_t)) : 0.0;
        double in_blur = fmax(foc_blur, swap_moving ? dclamp((1.0 - swap_t) * 1.10, 0.0, 1.0) : 0.0);
        draw_option_row_pass(s, s->cat_idx, s->opt_spring.value,
                             opt_cx, wheel_y, above, ac, in_a, in_x, in_blur,
                             row_scale, foc, opt_moving || ed_moving || swap_moving || foc_moving);
    }

    /* 4. EDIT MODE LIVE VISUAL PREVIEWS (zero slop descriptions!) */
    if (ea > 0.01) {
        double prev_y = pill_cy + dir * (66.0 - (1.0 - ed) * 14.0);

        if (opt->id == WOID_EDGE_MARGIN) {
            double edge_y = above ? (double)s->surf_h : 0.0;
            double p_edge = above ? (pill_cy + pill_h * 0.5 + 2.0) : (pill_cy - pill_h * 0.5 - 2.0);
            double ly0 = fmin(p_edge, edge_y), ly1 = fmax(p_edge, edge_y);
            fill_rrect(s, pill_cx - 0.9, ly0, 1.8, ly1 - ly0, 0.9, ac.r, ac.g, ac.b, 0.88 * ea);
            fill_rrect(s, pill_cx - 6.0, p_edge - 0.9, 12.0, 1.8, 0.9, ac.r, ac.g, ac.b, 0.88 * ea);

            char rtxt[48];
            snprintf(rtxt, sizeof(rtxt), "\xE2\x86\x95  %d px", s->cfg ? s->cfg->edge_margin_px : 26);
            draw_text_smooth(s, rtxt, opt_cx, prev_y, 0, 14, FW_SEMIBOLD, 1.0, 0.98, 0.99, 1.0, ea, true, ed_moving);

        } else if (opt->id == WOID_POSITION) {
            draw_position_preview(s, opt_cx, prev_y + dir * 10.0, pos, ac, ea);

        } else if (opt->id == WOID_CAPTIONS) {
            draw_captions_preview(s, opt_cx, prev_y, s->cfg ? s->cfg->preview_expressive : VOLLY_EXPR_CHAR, ea);

        } else if (opt->id == WOID_THEME || opt->id == WOID_GLOW_INTENSITY ||
                   opt->id == WOID_PRIMARY_THEME || opt->id == WOID_SECONDARY_THEME) {
            double st = (opt->id == WOID_THEME) ? dclamp(s->custom_studio_spring.value, 0.0, 1.0) : 0.0;
            if (st > 0.01) {
                double orb_y  = pill_cy + dir * (60.0 + 6.0 * st);
                double wave_y = pill_cy + dir * (114.0 + 4.0 * st);
                paint_soft_mist(s, opt_cx, pill_cy + dir * 88.0, 340.0, 74.0, 0.72 * st * ea);
                draw_custom_color_orbs(s, opt_cx, orb_y, ea * st, s->custom_row == 3);
                draw_mini_waveform_preview(s, opt_cx, wave_y, cols, ea);
            } else {
                draw_mini_waveform_preview(s, opt_cx, prev_y, cols, ea);
            }

        } else if (opt->id == WOID_CLEANUP_MODE) {
            VollyCleanupMode cm = s->cfg ? s->cfg->cleanup_mode : VOLLY_CLEANUP_FAITHFUL;
            const char *out_ex = (cm == VOLLY_CLEANUP_FAITHFUL)
                ? "\"uh fix the bug\"  \xE2\x86\x92  \"Fix the bug.\""
                : ((cm == VOLLY_CLEANUP_MINIMAL)
                    ? "\"uh fix the bug\"  \xE2\x86\x92  \"Uh, fix the bug.\""
                    : "\"uh fix the bug\"  \xE2\x86\x92  \"uh fix the bug\"");
            draw_text_smooth(s, out_ex, opt_cx, prev_y, 0, 13, FW_SEMIBOLD, 1.0, ac.r, ac.g, ac.b, ea, true, ed_moving);

        } else if (opt->id == WOID_HW_TIER) {
            int ti = current_hw_tier_idx(s->cfg);
            const char *spec = (ti == 0) ? "~5.7 GB VRAM  \xC2\xB7  6.5 GB"
                             : ((ti == 1) ? "~3.4 GB VRAM  \xC2\xB7  4.2 GB"
                                          : "0 GB VRAM  \xC2\xB7  4.2 GB");
            draw_text_smooth(s, spec, opt_cx, prev_y, 0, 12, FW_SEMIBOLD, 1.0, 0.94, 0.97, 0.99, ea, true, ed_moving);

        } else if (opt->uses_mic_meter) {
            double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
            bool speech = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
            char mline[64];
            snprintf(mline, sizeof(mline), "%.0f dB  \xC2\xB7  %s", live_db, speech ? "Speech" : "Gated");
            draw_text_smooth(s, mline, opt_cx, prev_y, 0, 13, FW_SEMIBOLD, 1.0,
                             speech ? ac.r : 0.84, speech ? ac.g : 0.89, speech ? ac.b : 0.93,
                             ea, true, ed_moving);

        } else {
            draw_text_smooth(s, opt->label, opt_cx, prev_y, 0, 14, FW_SEMIBOLD, 1.0, 0.98, 0.99, 1.0, ea, true, ed_moving);
        }
    }

    /* 5. SINGLE FROSTED SMOKED-OBSIDIAN GLASS PILL + INTERIOR CONTENT */
    draw_frosted_pill(s, px0, py0, pill_w, pill_h, ep);

    float pcx = (float)pill_cx, pcy = (float)pill_cy;
    float pr  = (float)(pill_h * 0.5);
    float phx = (float)(pill_w * 0.5) - pr, phy = 0.0f;

    /* 5A. BROWSE RAIL: Proportional edge-to-edge layout + silky macOS Dock wave + clipped bottom glow! */
    if (br > 0.01) {
        double rail_hi  = 1.0 - 0.30 * foc;
        double lens     = s->cat_lens.value;
        bool lens_mov   = fabs(s->cat_lens.velocity) > 0.008 || fabs((double)s->cat_idx - lens) > 0.001;
        double dock_k   = 1.0 - 0.35 * foc;

        double scs[SET_CAT_COUNT], mags[SET_CAT_COUNT], vis_w[SET_CAT_COUNT];
        double sum_w = 0.0;
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            const WinCachedMask *cm = get_cached_mask(s, kCats[i].name, 12, FW_SEMIBOLD);
            double bw    = cm ? cm->w : 50.0;
            double delta = (double)i - lens;
            mags[i]  = exp(-delta * delta * 1.15);
            scs[i]   = 0.88 + (0.16 + 0.12 * dock_k) * mags[i];
            vis_w[i] = bw * scs[i];
            sum_w   += vis_w[i];
        }

        double pad_x = 24.0;
        double gap   = (pill_w - pad_x * 2.0 - sum_w) / (double)(SET_CAT_COUNT - 1);
        if (gap < 10.0) {
            gap   = 10.0;
            pad_x = (pill_w - (sum_w + gap * (double)(SET_CAT_COUNT - 1))) * 0.5;
        }
        double cur_x = px0 + pad_x;
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            s->cat_slot_cx[i] = cur_x + vis_w[i] * 0.5;
            cur_x += vis_w[i] + gap;
        }

        /* Clipped miniature bottom-edge glow blooming softly upward inside the pill capsule! */
        for (int i = 0; i < SET_CAT_COUNT; i++) {
            double gw = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            if (gw <= 0.01) continue;
            double ga = gw * rail_hi * br;
            double gw_rx = fmax(34.0, vis_w[i] * 0.62 + 12.0);
            paint_soft_aura(s, s->cat_slot_cx[i], py0 + pill_h + 2.0, gw_rx + 14.0, 26.0, cols[0], ga * 0.95,
                            true, pcx, pcy, phx, phy, pr);
            paint_soft_aura(s, s->cat_slot_cx[i], py0 + pill_h + 2.0, gw_rx * 0.72, 15.0, ac,      ga * 1.05,
                            true, pcx, pcy, phx, phy, pr);
        }

        for (int i = 0; i < SET_CAT_COUNT; i++) {
            double gw     = dclamp(s->cat_glow[i].value, 0.0, 1.0);
            bool g_moving = fabs(s->cat_glow[i].velocity) > 0.01;
            double a  = (0.38 + 0.62 * gw) * rail_hi * br;
            double tr = 0.88 + 0.12 * gw;
            double tg = 0.91 + 0.09 * gw;
            double tb = 0.95 + 0.05 * gw;
            draw_text_smooth(s, kCats[i].name, s->cat_slot_cx[i], pill_cy - 1.4 * mags[i] * dock_k,
                             0, 12, FW_SEMIBOLD, scs[i], tr, tg, tb, a, false,
                             g_moving || lens_mov || ed_moving || foc_moving);
        }
    }

    /* 5B. EDIT MODE INSIDE THE MORPHED PILL */
    if (ea > 0.01) {
        double st = dclamp(s->custom_studio_spring.value, 0.0, 1.0);
        bool st_moving = fabs(s->custom_studio_spring.velocity) > 0.02 ||
                         fabs((s->custom_studio ? 1.0 : 0.0) - st) > 0.002;

        /* Real-Time Custom Theme HSL Studio inside the pill! */
        if (st > 0.01 && opt->id == WOID_THEME) {
            double sa = ea * st;
            int si = iclamp(s->custom_stop, 0, 2);
            int ch = iclamp(s->custom_row, 0, 2);
            bool pill_active = (s->custom_row < 3);
            double dim = pill_active ? 1.0 : 0.52;

            VollyGlowRgb cur_rgb = hsl_to_rgb(s->custom_h[si], s->custom_s[si], s->custom_l[si]);
            char hex_buf[16];
            rgb_to_hex(cur_rgb, hex_buf);
            for (int k = 1; k < 7; k++) {
                if (hex_buf[k] >= 'a' && hex_buf[k] <= 'f') hex_buf[k] = (char)(hex_buf[k] - 'a' + 'A');
            }

            /* Left: 3 tiny vertical channel dots + active channel name */
            for (int r = 0; r < 3; r++) {
                double dy = pill_cy + ((double)r - 1.0) * 6.5;
                bool active_r = (pill_active && s->custom_row == r);
                fill_circle(s, px0 + 18.0, dy, active_r ? 2.4 : 1.5,
                            active_r ? cur_rgb.r * 0.4 + 0.6 : 0.78,
                            active_r ? cur_rgb.g * 0.4 + 0.6 : 0.84,
                            active_r ? cur_rgb.b * 0.4 + 0.6 : 0.90,
                            (active_r ? 0.95 : 0.30) * sa);
            }
            draw_text_smooth(s, kChanLabels[ch], px0 + 30.0, pill_cy, -1, 11, FW_SEMIBOLD, 1.0,
                             0.96, 0.98, 1.0, sa * dim, false, st_moving || ed_moving);

            /* Right: live uppercase #RRGGBB hex code */
            draw_text_smooth(s, hex_buf, px0 + pill_w - 18.0, pill_cy, +1, 10, FW_BOLD, 1.0,
                             cur_rgb.r * 0.45 + 0.55, cur_rgb.g * 0.45 + 0.55, cur_rgb.b * 0.45 + 0.55,
                             sa * (0.75 + 0.25 * dim), false, st_moving || ed_moving);

            /* Center: Full-spectrum HSL gradient bar */
            double tx0 = px0 + 84.0;
            double tw  = pill_w - 178.0;
            if (tw < 100.0) tw = 100.0;

            fill_rrect_hsl_bar(s, tx0, pill_cy - 3.5, tw, 7.0, 3.5, ch,
                               s->custom_h[si], s->custom_s[si], s->custom_l[si], sa * dim);

            double frac = (ch == 0) ? dclamp(s->custom_h[si] / 360.0, 0.0, 1.0)
                        : ((ch == 1) ? dclamp(s->custom_s[si], 0.0, 1.0)
                                     : dclamp((s->custom_l[si] - 0.20) / 0.65, 0.0, 1.0));
            double thumb_x = tx0 + tw * frac;
            paint_soft_aura(s, thumb_x, pill_cy, 20.0, 16.0, cur_rgb, sa * (0.65 + 0.35 * dim),
                            true, pcx, pcy, phx, phy, pr);
            fill_circle(s, thumb_x, pill_cy, pill_active ? 6.8 : 5.4, cur_rgb.r, cur_rgb.g, cur_rgb.b, sa);
            stroke_circle(s, thumb_x, pill_cy, pill_active ? 6.8 : 5.4, 2.0,
                          1.0, 1.0, 1.0, (pill_active ? 0.96 : 0.60) * sa);
        }

        double non_st = (opt->id == WOID_THEME) ? (1.0 - st) : 1.0;
        double ea_std = ea * non_st;

        if (ea_std > 0.01 && opt->kind == WOPT_SLIDER) {
            double v    = opt_get_value(s, opt->id);
            double frac = dclamp((v - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);

            draw_text_smooth(s, opt->label, px0 + 20.0, pill_cy, -1, 11, FW_SEMIBOLD, 1.0,
                             0.96, 0.98, 1.0, ea_std, false, ed_moving);

            char vbuf[48];
            opt_format_value(s, opt, vbuf, sizeof(vbuf));
            draw_text_smooth(s, vbuf, px0 + pill_w - 20.0, pill_cy, +1, 11, FW_BOLD, 1.0,
                             ac.r, ac.g, ac.b, ea_std, false, ed_moving);

            double tx0 = px0 + 128.0;
            double tw  = pill_w - 216.0;
            if (tw < 90.0) tw = 90.0;

            fill_rrect(s, tx0, pill_cy - 2.5, tw, 5.0, 2.5, 1.0, 1.0, 1.0, 0.14 * ea_std);

            if (opt->uses_mic_meter) {
                double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
                double live_f  = dclamp((live_db - opt->min_v) / (opt->max_v - opt->min_v), 0.0, 1.0);
                bool above_gate = (live_db >= (s->cfg ? s->cfg->audio_noise_gate_db : -32.0));
                if (live_f > 0.01) {
                    if (above_gate) fill_rrect(s, tx0, pill_cy - 3.0, tw * live_f, 6.0, 3.0, ac.r, ac.g, ac.b, 0.92 * ea_std);
                    else            fill_rrect(s, tx0, pill_cy - 3.0, tw * live_f, 6.0, 3.0, 0.64, 0.72, 0.80, 0.44 * ea_std);
                }
            } else {
                fill_rrect_3color_grad(s, tx0, pill_cy - 2.5, tw, fmax(5.0, tw * frac), 5.0, 2.5, cols, ea_std);
            }

            double thumb_x = tx0 + tw * frac;
            paint_soft_aura(s, thumb_x, pill_cy, 18.0, 14.0, ac, ea_std, true, pcx, pcy, phx, phy, pr);
            fill_circle(s, thumb_x, pill_cy, 5.5, 0.99, 0.99, 1.0, ea_std);

        } else if (ea_std > 0.01 && opt->id == WOID_POSITION) {
            const char *pname = kPosLabels[iclamp((int)pos, 0, 6)];
            paint_soft_aura(s, pill_cx, py0 + pill_h + 2.0, 56.0, 26.0, cols[0], ea_std * 0.90, true, pcx, pcy, phx, phy, pr);
            paint_soft_aura(s, pill_cx, py0 + pill_h + 2.0, 32.0, 15.0, ac,      ea_std * 1.00, true, pcx, pcy, phx, phy, pr);
            draw_text_smooth(s, pname, pill_cx, pill_cy, 0, 12, FW_BOLD, 1.0,
                             0.98, 0.99, 1.0, ea_std, false, ed_moving);

        } else if (ea_std > 0.01) {
            int n = opt_choice_count(opt->id);
            double cur = s->choice_spring.value;
            paint_soft_aura(s, pill_cx, pill_cy, 56.0, 17.0, ac, ea_std, true, pcx, pcy, phx, phy, pr);

            for (int i = 0; i < n; i++) {
                double rel = (double)i - cur;
                double d   = fabs(rel);
                if (d > 2.4) continue;
                double cx = pill_cx + rel * SET_CHOICE_SPACING;
                if (cx < px0 + 26.0 || cx > px0 + pill_w - 26.0) continue;
                double edge_fade = dclamp(fmin(cx - (px0 + 18.0), (px0 + pill_w - 18.0) - cx) / 40.0, 0.0, 1.0);
                double focus_w   = exp(-d * d * 2.2);
                double sc        = 0.84 + 0.16 * focus_w;
                double blur_mix  = dclamp((d - 0.68) / 1.15, 0.0, 1.0);
                double fade      = exp(-d * 0.42) * edge_fade * ea_std;
                double tr = 0.88 + (ac.r - 0.88) * focus_w;
                double tg = 0.92 + (ac.g - 0.92) * focus_w;
                double tb = 0.96 + (ac.b - 0.96) * focus_w;
                draw_text_dof(s, opt_choice_label(opt->id, i), cx, pill_cy, 0, 12, FW_SEMIBOLD, sc, blur_mix,
                              tr, tg, tb, fade, false, ch_moving || ed_moving || st_moving);
            }
        }
    }
}

/* ---------- Window Presentation, Physics Tick & Input ---------- */

static void settings_reposition_window(WinSettings *s) {
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int mw = wa.right - wa.left, mh = wa.bottom - wa.top;
    if (mw < 640) mw = SET_SURF_W;
    if (mh < 400) mh = 900;

    VollyPosition pos = s->cfg ? s->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    if (pos == VOLLY_POS_BOTTOM_LEFT || pos == VOLLY_POS_TOP_LEFT)       s->win_x = wa.left;
    else if (pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT) s->win_x = wa.right - s->surf_w;
    else                                                                  s->win_x = wa.left + (mw - s->surf_w) / 2;

    if (pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT) s->win_y = wa.top;
    else if (pos == VOLLY_POS_CENTER)                                                           s->win_y = wa.top + (mh - s->surf_h) / 2;
    else                                                                                        s->win_y = wa.bottom - s->surf_h;

    if (s->hwnd && !s->snapshot_mode) {
        SetWindowPos(s->hwnd, HWND_TOPMOST, s->win_x, s->win_y, s->surf_w, s->surf_h, SWP_NOACTIVATE);
    }
}

static void present_settings(WinSettings *s) {
    float pr[4] = {0};
    render_settings_frame(s, pr);
    if (s->blur_hwnd && !s->snapshot_mode) {
        double ep = dclamp(s->enter_spring.value, 0.0, 1.0);
        if (ep > 0.05 && pr[2] > 20.0f) {
            int wx = s->win_x + (int)(pr[0] + 0.5f);
            int wy = s->win_y + (int)(pr[1] + 0.5f);
            int iw = (int)(pr[2] + 0.5f), ih = (int)(pr[3] + 0.5f);
            SetWindowPos(s->blur_hwnd, s->hwnd, wx, wy, iw, ih, SWP_NOACTIVATE | SWP_SHOWWINDOW);
            HRGN rgn = CreateRoundRectRgn(0, 0, iw + 1, ih + 1, ih, ih);
            if (rgn) SetWindowRgn(s->blur_hwnd, rgn, TRUE);
            SetWindowPos(s->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        } else {
            ShowWindow(s->blur_hwnd, SW_HIDE);
        }
    }

    HDC scr = GetDC(NULL);
    POINT pt_dst = { s->win_x, s->win_y };
    POINT pt_src = { 0, 0 };
    SIZE  sz     = { s->surf_w, s->surf_h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(s->hwnd, scr, &pt_dst, &sz, s->mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, scr);
}

static void settings_request_close_internal(WinSettings *s) {
    if (!s || s->closing) return;
    custom_theme_flush_save(s);
    s->closing       = true;
    s->custom_studio = false;
    s->editing       = false;
    sync_mic_meter(s);
}

static void settings_move_position_2d(WinSettings *s, int dx, int dy) {
    if (!s->cfg) return;
    VollyPosition cur = s->cfg->position;
    VollyPosition nxt = cur;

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
    if (s->custom_row == 3) {
        s->custom_stop = (si + dir + 3) % 3;
        return;
    }
    if (s->custom_row == 0) {
        double step = fine ? 1.5 : 6.0;
        s->custom_h[si] = fmod(s->custom_h[si] + (double)dir * step + 360.0, 360.0);
    } else if (s->custom_row == 1) {
        double step = fine ? 0.01 : 0.04;
        s->custom_s[si] = dclamp(s->custom_s[si] + (double)dir * step, 0.0, 1.0);
    } else {
        double step = fine ? 0.01 : 0.03;
        s->custom_l[si] = dclamp(s->custom_l[si] + (double)dir * step, 0.20, 0.85);
    }
    custom_theme_sync_cfg(s);
    s->custom_dirty   = true;
    s->custom_save_at = s->anim_time + 0.18;
}

static void settings_tick(WinSettings *s, double dt) {
    s->anim_time += dt;

    const WinSettingOpt *opt = current_opt(s);
    double target_pw = SET_PILL_BROWSE_W;
    if (s->editing) {
        if (s->custom_studio)              target_pw = SET_PILL_STUDIO_W;
        else if (opt->id == WOID_POSITION) target_pw = SET_PILL_POS_W;
        else if (opt->kind == WOPT_SLIDER) target_pw = SET_PILL_SLIDER_W;
        else                               target_pw = SET_PILL_CHOICE_W;
    }

    if (s->custom_dirty && s->anim_time >= s->custom_save_at) {
        custom_theme_flush_save(s);
    }

    double target_ep = s->closing ? 0.0 : 1.0;
    volly_spring_step(&s->enter_spring, target_ep, dt);
    if (fabs(target_ep - s->enter_spring.value) < 0.002 && fabs(s->enter_spring.velocity) < 0.02) {
        volly_spring_reset(&s->enter_spring, target_ep);
    }
    if (s->closing && s->enter_spring.value <= 0.008) {
        s->done = true;
        return;
    }

    for (int i = 0; i < SET_CAT_COUNT; i++) {
        double tg = (i == s->cat_idx) ? 1.0 : 0.0;
        volly_spring_step(&s->cat_glow[i], tg, dt);
        if (fabs(tg - s->cat_glow[i].value) < 0.001 && fabs(s->cat_glow[i].velocity) < 0.01) {
            volly_spring_reset(&s->cat_glow[i], tg);
        }
    }
    volly_spring_step(&s->cat_lens, (double)s->cat_idx, dt);
    if (fabs((double)s->cat_idx - s->cat_lens.value) < 0.001 && fabs(s->cat_lens.velocity) < 0.008) {
        volly_spring_reset(&s->cat_lens, (double)s->cat_idx);
    }
    volly_spring_step(&s->pill_kick, 0.0, dt);
    if (fabs(s->pill_kick.value) < 0.12 && fabs(s->pill_kick.velocity) < 1.0) {
        volly_spring_reset(&s->pill_kick, 0.0);
    }
    volly_spring_step(&s->cat_swap_spring, 1.0, dt);
    if (fabs(1.0 - s->cat_swap_spring.value) < 0.003 && fabs(s->cat_swap_spring.velocity) < 0.02) {
        volly_spring_reset(&s->cat_swap_spring, 1.0);
        s->prev_cat_idx = s->cat_idx;
    }
    double target_foc = s->focus_rail ? 0.0 : 1.0;
    volly_spring_step(&s->focus_spring, target_foc, dt);
    if (fabs(target_foc - s->focus_spring.value) < 0.002 && fabs(s->focus_spring.velocity) < 0.02) {
        volly_spring_reset(&s->focus_spring, target_foc);
    }
    volly_spring_step(&s->opt_spring, (double)s->opt_idx[s->cat_idx], dt);
    if (fabs((double)s->opt_idx[s->cat_idx] - s->opt_spring.value) < 0.002 && fabs(s->opt_spring.velocity) < 0.02) {
        volly_spring_reset(&s->opt_spring, (double)s->opt_idx[s->cat_idx]);
    }
    double target_ed = s->editing ? 1.0 : 0.0;
    volly_spring_step(&s->edit_spring, target_ed, dt);
    if (fabs(target_ed - s->edit_spring.value) < 0.002 && fabs(s->edit_spring.velocity) < 0.02) {
        volly_spring_reset(&s->edit_spring, target_ed);
    }
    double target_st = (s->editing && s->custom_studio) ? 1.0 : 0.0;
    volly_spring_step(&s->custom_studio_spring, target_st, dt);
    if (fabs(target_st - s->custom_studio_spring.value) < 0.002 && fabs(s->custom_studio_spring.velocity) < 0.02) {
        volly_spring_reset(&s->custom_studio_spring, target_st);
    }
    volly_spring_step(&s->custom_stop_lens, (double)s->custom_stop, dt);
    if (fabs((double)s->custom_stop - s->custom_stop_lens.value) < 0.001 && fabs(s->custom_stop_lens.velocity) < 0.008) {
        volly_spring_reset(&s->custom_stop_lens, (double)s->custom_stop);
    }
    volly_spring_step(&s->pill_w_spring, target_pw, dt);
    if (fabs(target_pw - s->pill_w_spring.value) < 0.6 && fabs(s->pill_w_spring.velocity) < 4.0) {
        volly_spring_reset(&s->pill_w_spring, target_pw);
    }
    double target_ch = opt_get_value(s, opt->id);
    volly_spring_step(&s->choice_spring, target_ch, dt);
    if (fabs(target_ch - s->choice_spring.value) < 0.002 && fabs(s->choice_spring.velocity) < 0.02) {
        volly_spring_reset(&s->choice_spring, target_ch);
    }

    if (s->mic_stream) {
        double live_db = (double)atomic_load(&s->mic_db_milli) / 100.0;
        double gate    = s->cfg ? s->cfg->audio_noise_gate_db : -32.0;
        double ceil_db = s->cfg ? s->cfg->audio_ceiling_db : -8.0;
        double norm    = dclamp((live_db - gate) / fmax(10.0, ceil_db - gate), 0.0, 1.0);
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
}

static LRESULT CALLBACK settings_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinSettings *s = (WinSettings *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!s) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_TIMER:
            if (wp == SET_TIMER_ID) {
                int64_t now = volly_time_monotonic_us();
                double dt = (double)(now - s->last_tick_us) / 1000000.0;
                dt = dclamp(dt, 0.001, 0.05);
                s->last_tick_us = now;
                settings_tick(s, dt);
                if (!s->done) present_settings(s);
            }
            return 0;

        case WM_KEYDOWN: {
            if (s->closing) return 0;
            bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            bool editing_pos = (s->editing && current_opt(s)->id == WOID_POSITION);

            if (s->editing && s->custom_studio) {
                if (wp == VK_ESCAPE || wp == 'Q') {
                    custom_theme_flush_save(s);
                    s->custom_studio = false;
                } else if (wp == '1' || wp == VK_NUMPAD1) {
                    s->custom_stop = 0;
                } else if (wp == '2' || wp == VK_NUMPAD2) {
                    s->custom_stop = 1;
                } else if (wp == '3' || wp == VK_NUMPAD3) {
                    s->custom_stop = 2;
                } else if (wp == VK_TAB || wp == VK_RETURN || wp == VK_SPACE) {
                    int dir = shift ? -1 : +1;
                    s->custom_stop = (s->custom_stop + dir + 3) % 3;
                    custom_theme_flush_save(s);
                } else if (wp == VK_LEFT || wp == 'H') {
                    custom_studio_step_channel(s, -1, shift);
                } else if (wp == VK_RIGHT || wp == 'L') {
                    custom_studio_step_channel(s, +1, shift);
                } else if (wp == VK_UP || wp == 'K') {
                    if (s->custom_row < 3) s->custom_row++;
                } else if (wp == VK_DOWN || wp == 'J') {
                    if (s->custom_row > 0) s->custom_row--;
                    else { custom_theme_flush_save(s); s->custom_studio = false; }
                }
                return 0;
            }

            if (wp == VK_TAB) {
                int dir = shift ? -1 : +1;
                custom_theme_flush_save(s);
                s->custom_studio = false;
                s->editing       = false;
                s->focus_rail    = false;
                settings_switch_category(s, (s->cat_idx + dir + SET_CAT_COUNT) % SET_CAT_COUNT, dir);
                sync_mic_meter(s);
            } else if (wp == VK_ESCAPE || wp == 'Q') {
                if (s->editing) { s->editing = false; sync_mic_meter(s); }
                else settings_request_close_internal(s);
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
                if (editing_pos) {
                    settings_move_position_2d(s, 0, -1);
                } else if (s->editing) {
                    if (current_opt(s)->id == WOID_THEME) {
                        custom_theme_enter(s);
                        sync_mic_meter(s);
                    }
                } else if (s->focus_rail) {
                    s->focus_rail = false;
                } else {
                    const WinSettingOpt *opt = current_opt(s);
                    s->editing = true;
                    volly_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
                    sync_mic_meter(s);
                }
            } else if (wp == VK_RETURN || wp == VK_SPACE) {
                if (s->editing) {
                    if (wp == VK_RETURN && current_opt(s)->id == WOID_THEME &&
                        (int)lrint(opt_get_value(s, WOID_THEME)) == 5) {
                        custom_theme_enter(s);
                        sync_mic_meter(s);
                    } else if (wp == VK_RETURN) {
                        s->editing = false;
                        sync_mic_meter(s);
                    }
                } else if (s->focus_rail) {
                    s->focus_rail = false;
                } else {
                    const WinSettingOpt *opt = current_opt(s);
                    if (opt->kind == WOPT_BOOL) settings_step_value(s, +1);
                    else {
                        s->editing = true;
                        volly_spring_reset(&s->choice_spring, opt_get_value(s, opt->id));
                        sync_mic_meter(s);
                    }
                }
            } else if (wp == VK_DOWN || wp == 'J') {
                if (editing_pos) settings_move_position_2d(s, 0, +1);
                else if (s->editing) { s->editing = false; sync_mic_meter(s); }
                else if (!s->focus_rail) s->focus_rail = true;
                else settings_request_close_internal(s);
            }
            return 0;
        }

        case WM_MOUSEWHEEL: {
            if (s->closing) return 0;
            short dz = GET_WHEEL_DELTA_WPARAM(wp);
            int dir = (dz < 0) ? +1 : -1;
            if (s->editing && s->custom_studio) custom_studio_step_channel(s, dir, false);
            else if (s->editing) settings_step_value(s, dir);
            else if (s->focus_rail) settings_switch_category(s, (s->cat_idx + dir + SET_CAT_COUNT) % SET_CAT_COUNT, dir);
            else { int n = kCats[s->cat_idx].opt_count; s->opt_idx[s->cat_idx] = (s->opt_idx[s->cat_idx] + dir + n) % n; }
            return 0;
        }

        case WM_LBUTTONDOWN: {
            if (s->closing) return 0;
            double mx = (double)(short)LOWORD(lp);
            double my = (double)(short)HIWORD(lp);
            if (my >= s->last_pill_y0 - 6.0 && my <= s->last_pill_y0 + SET_PILL_H + 6.0 &&
                mx >= s->last_pill_x0 - 6.0 && mx <= s->last_pill_x0 + s->last_pill_w + 6.0) {
                double lx = mx - s->last_pill_x0;
                double w  = s->last_pill_w;
                if (!s->editing) {
                    int best = 0;
                    double best_d = 1e9;
                    for (int i = 0; i < SET_CAT_COUNT; i++) {
                        double d = fabs(mx - s->cat_slot_cx[i]);
                        if (d < best_d) { best_d = d; best = i; }
                    }
                    int dir = (best >= s->cat_idx) ? +1 : -1;
                    s->focus_rail = false;
                    settings_switch_category(s, best, dir);
                } else if (s->custom_studio) {
                    double tx0 = 84.0, tw = w - 178.0;
                    if (lx < tx0) {
                        s->custom_row = (s->custom_row + 1) % 3;
                    } else if (tw > 40.0 && lx <= tx0 + tw + 10.0) {
                        double frac = dclamp((lx - tx0) / tw, 0.0, 1.0);
                        int si = iclamp(s->custom_stop, 0, 2);
                        int ch = iclamp(s->custom_row, 0, 2);
                        if      (ch == 0) s->custom_h[si] = frac * 360.0;
                        else if (ch == 1) s->custom_s[si] = frac;
                        else              s->custom_l[si] = 0.20 + frac * 0.65;
                        if (s->custom_row == 3) s->custom_row = 0;
                        custom_theme_sync_cfg(s);
                        s->custom_dirty   = true;
                        s->custom_save_at = s->anim_time + 0.12;
                    } else {
                        s->custom_stop = (s->custom_stop + 1) % 3;
                        custom_theme_flush_save(s);
                    }
                } else {
                    const WinSettingOpt *opt = current_opt(s);
                    if (opt->kind == WOPT_SLIDER) {
                        double tx0 = 128.0, tw = w - 216.0;
                        if (tw > 40.0) {
                            double frac    = dclamp((lx - tx0) / tw, 0.0, 1.0);
                            double raw     = opt->min_v + frac * (opt->max_v - opt->min_v);
                            double snapped = opt->min_v + round((raw - opt->min_v) / opt->step_v) * opt->step_v;
                            settings_save_and_apply(s, opt, snapped);
                        }
                    } else {
                        settings_step_value(s, (lx >= w * 0.5) ? +1 : -1);
                    }
                }
            }
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !s->snapshot_mode) {
                settings_request_close_internal(s);
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/* ---------- Init & Teardown ---------- */

static bool settings_init_resources(
    WinSettings *s, HINSTANCE hinst, VollyConfig *cfg,
    const char *config_path, const char *active_lang, const char *active_mic,
    VollyWinSettingsChangedFn on_changed, void *userdata, bool snapshot_mode
) {
    memset(s, 0, sizeof(*s));
    s->cfg           = cfg;
    s->config_path   = config_path;
    s->on_changed    = on_changed;
    s->on_changed_ud = userdata;
    s->snapshot_mode = snapshot_mode;
    volly_strlcpy(s->active_lang, (active_lang && *active_lang) ? active_lang : "en", sizeof(s->active_lang));
    volly_strlcpy(s->active_mic,  (active_mic  && *active_mic)  ? active_mic  : "",   sizeof(s->active_mic));

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int mw = wa.right - wa.left;
    if (mw < 640) mw = SET_SURF_W;
    s->surf_w = (mw < SET_SURF_W && !snapshot_mode) ? mw : SET_SURF_W;
    s->surf_h = SET_SURF_H;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = settings_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyWinSettingsClass";
    RegisterClassExW(&wc);

    settings_reposition_window(s);
    DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    s->hwnd = CreateWindowExW(ex, L"VollyWinSettingsClass", L"Volly Settings",
                              WS_POPUP, s->win_x, s->win_y, s->surf_w, s->surf_h,
                              NULL, NULL, hinst, NULL);
    if (!s->hwnd) return false;
    SetWindowLongPtrW(s->hwnd, GWLP_USERDATA, (LONG_PTR)s);

    if (!snapshot_mode) {
        WNDCLASSEXW bwc;
        memset(&bwc, 0, sizeof(bwc));
        bwc.cbSize        = sizeof(bwc);
        bwc.lpfnWndProc   = DefWindowProcW;
        bwc.hInstance     = hinst;
        bwc.lpszClassName = L"VollySettingsAcrylicClass";
        RegisterClassExW(&bwc);
        s->blur_hwnd = CreateWindowExW(WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                       L"VollySettingsAcrylicClass", L"", WS_POPUP,
                                       s->win_x, s->win_y, (int)SET_PILL_BROWSE_W, (int)SET_PILL_H,
                                       NULL, NULL, hinst, NULL);
        if (s->blur_hwnd) volly_win_enable_acrylic_blur(s->blur_hwnd, 0x7014100CU);
    }

    HDC scr = GetDC(NULL);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = s->surf_w;
    bmi.bmiHeader.biHeight      = -s->surf_h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    s->mem_dc = CreateCompatibleDC(scr);
    void *bits = NULL;
    s->dib = CreateDIBSection(scr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);

    s->glyph_w = 512;
    s->glyph_h = 80;
    BITMAPINFO gbmi;
    memset(&gbmi, 0, sizeof(gbmi));
    gbmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    gbmi.bmiHeader.biWidth       = s->glyph_w;
    gbmi.bmiHeader.biHeight      = -s->glyph_h;
    gbmi.bmiHeader.biPlanes      = 1;
    gbmi.bmiHeader.biBitCount    = 32;
    gbmi.bmiHeader.biCompression = BI_RGB;
    s->glyph_dc = CreateCompatibleDC(scr);
    void *gbits = NULL;
    s->glyph_dib = CreateDIBSection(scr, &gbmi, DIB_RGB_COLORS, &gbits, NULL, 0);
    ReleaseDC(NULL, scr);

    if (!s->dib || !bits || !s->glyph_dib || !gbits) return false;
    s->old_bmp   = (HBITMAP)SelectObject(s->mem_dc, s->dib);
    s->pixels    = (uint8_t *)bits;
    s->glyph_old = (HBITMAP)SelectObject(s->glyph_dc, s->glyph_dib);
    s->glyph_px  = (uint8_t *)gbits;

    s->focus_rail   = false;
    s->editing      = false;
    s->cat_idx      = 1; /* HUD */
    s->prev_cat_idx = 1;
    s->cat_swap_dir = +1;

    /* Exact Linux spring parameters! */
    volly_spring_init(&s->enter_spring,         0.0, 240.0, 32.0);
    for (int i = 0; i < SET_CAT_COUNT; i++) {
        volly_spring_init(&s->cat_glow[i], (i == s->cat_idx) ? 1.0 : 0.0, 125.0, 22.5);
    }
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
    return true;
}

static void settings_free_resources(WinSettings *s) {
    custom_theme_flush_save(s);
    if (s->mic_stream) {
        volly_win_audio_stop(s->mic_stream);
        s->mic_stream = NULL;
    }
    clear_text_cache(s);
    if (s->blur_hwnd) DestroyWindow(s->blur_hwnd);
    if (s->hwnd) {
        KillTimer(s->hwnd, SET_TIMER_ID);
        DestroyWindow(s->hwnd);
    }
    if (s->mem_dc) {
        if (s->old_bmp) SelectObject(s->mem_dc, s->old_bmp);
        DeleteDC(s->mem_dc);
    }
    if (s->dib) DeleteObject(s->dib);
    if (s->glyph_dc) {
        if (s->glyph_old) SelectObject(s->glyph_dc, s->glyph_old);
        DeleteDC(s->glyph_dc);
    }
    if (s->glyph_dib) DeleteObject(s->glyph_dib);
}

bool volly_win_settings_is_open(void) {
    return g_active_settings != NULL;
}

void volly_win_settings_request_close(void) {
    if (g_active_settings) settings_request_close_internal(g_active_settings);
}

bool volly_win_settings_run(
    HINSTANCE                  hinst,
    VollyConfig               *cfg,
    const char                *config_path,
    const char                *active_lang,
    const char                *active_mic,
    VollyWinSettingsChangedFn  on_changed,
    void                      *userdata
) {
    if (g_active_settings) {
        settings_request_close_internal(g_active_settings);
        return false;
    }

    HWND prev_fg = GetForegroundWindow();
    WinSettings *s = (WinSettings *)calloc(1, sizeof(WinSettings));
    if (!s) return false;
    if (!settings_init_resources(s, hinst, cfg, config_path, active_lang, active_mic, on_changed, userdata, false)) {
        settings_free_resources(s);
        free(s);
        return false;
    }

    g_active_settings = s;
    s->last_tick_us   = volly_time_monotonic_us();
    ShowWindow(s->hwnd, SW_SHOW);
    SetForegroundWindow(s->hwnd);
    SetFocus(s->hwnd);
    SetTimer(s->hwnd, SET_TIMER_ID, SET_FRAME_MS, NULL);
    present_settings(s);

    MSG msg;
    while (!s->done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    bool modified = s->modified;
    g_active_settings = NULL;
    settings_free_resources(s);
    free(s);

    if (prev_fg && IsWindow(prev_fg)) SetForegroundWindow(prev_fg);
    return modified;
}

/* ---------- Deterministic Offscreen Snapshot BMP Exporter (for 1:1 Linux parity checks!) ---------- */

bool volly_win_settings_render_snapshot_bmp(
    HINSTANCE                 hinst,
    const VollyConfig        *cfg_in,
    const char               *active_lang,
    VollyWinSettingsSnapMode  snap_mode,
    const char               *bmp_path
) {
    if (!bmp_path) return false;

    VollyConfig cfg;
    memset(&cfg, 0, sizeof(cfg));
    volly_config_load(&cfg, NULL, NULL, NULL);
    if (cfg_in) {
        cfg.position           = cfg_in->position;
        cfg.palette            = cfg_in->palette;
        cfg.glow_intensity     = cfg_in->glow_intensity;
        cfg.edge_margin_px     = cfg_in->edge_margin_px;
        cfg.side_margin_px     = cfg_in->side_margin_px;
        cfg.preview_expressive = cfg_in->preview_expressive;
    }
    if (snap_mode == VOLLY_WIN_SET_SNAP_TOP_RIGHT) {
        cfg.position = VOLLY_POS_TOP_RIGHT;
    }

    WinSettings *s = (WinSettings *)calloc(1, sizeof(WinSettings));
    if (!s) { volly_config_clear(&cfg); return false; }
    if (!settings_init_resources(s, hinst, &cfg, NULL, active_lang, NULL, NULL, NULL, true)) {
        settings_free_resources(s);
        free(s);
        volly_config_clear(&cfg);
        return false;
    }

    s->enter_spring.value = 1.0;
    s->anim_time          = 1.4;
    s->cat_idx            = 1; /* HUD */
    s->cat_lens.value     = 1.0;
    for (int i = 0; i < SET_CAT_COUNT; i++) s->cat_glow[i].value = (i == 1) ? 1.0 : 0.0;

    switch (snap_mode) {
        case VOLLY_WIN_SET_SNAP_BROWSE:
        case VOLLY_WIN_SET_SNAP_TOP_RIGHT:
            s->editing = false;
            s->focus_rail = false;
            s->focus_spring.value = 1.0;
            s->opt_idx[1] = 0;
            s->opt_spring.value = 0.0;
            s->pill_w_spring.value = SET_PILL_BROWSE_W;
            break;

        case VOLLY_WIN_SET_SNAP_POSITION:
            s->editing = true;
            s->edit_spring.value = 1.0;
            s->opt_idx[1] = 0;
            s->opt_spring.value = 0.0;
            s->pill_w_spring.value = SET_PILL_POS_W;
            break;

        case VOLLY_WIN_SET_SNAP_THEME:
            s->editing = true;
            s->edit_spring.value = 1.0;
            s->opt_idx[1] = 1;
            s->opt_spring.value = 1.0;
            s->choice_spring.value = 0.0;
            s->pill_w_spring.value = SET_PILL_CHOICE_W;
            break;

        case VOLLY_WIN_SET_SNAP_CUSTOM_STUDIO:
            s->editing = true;
            s->edit_spring.value = 1.0;
            s->opt_idx[1] = 1;
            s->opt_spring.value = 1.0;
            custom_theme_enter(s);
            s->custom_studio_spring.value = 1.0;
            s->custom_stop_lens.value = 0.0;
            s->pill_w_spring.value = SET_PILL_STUDIO_W;
            s->meter_spring.value = 0.42;
            for (int i = 0; i < SET_VOICE_BARS; i++) {
                double env = sin((double)i / (double)(SET_VOICE_BARS - 1) * M_PI);
                s->voice_bars[i] = 0.16 + 0.68 * env * (0.45 + 0.55 * fabs(sin((double)i * 0.60)));
            }
            break;

        case VOLLY_WIN_SET_SNAP_CAPTIONS:
            s->editing = true;
            s->edit_spring.value = 1.0;
            s->opt_idx[1] = 3;
            s->opt_spring.value = 3.0;
            s->choice_spring.value = 0.0;
            s->pill_w_spring.value = SET_PILL_CHOICE_W;
            break;

        case VOLLY_WIN_SET_SNAP_SLIDER_MARGIN:
            s->editing = true;
            s->edit_spring.value = 1.0;
            s->opt_idx[1] = 4;
            s->opt_spring.value = 4.0;
            s->pill_w_spring.value = SET_PILL_SLIDER_W;
            break;
    }

    float pr[4] = {0};
    render_settings_frame(s, pr);

    FILE *fp = fopen(bmp_path, "wb");
    if (!fp) {
        settings_free_resources(s);
        free(s);
        volly_config_clear(&cfg);
        return false;
    }

    uint32_t row_bytes = (uint32_t)s->surf_w * 3U;
    uint32_t pad       = (4U - (row_bytes % 4U)) % 4U;
    uint32_t img_size  = (row_bytes + pad) * (uint32_t)s->surf_h;

    BITMAPFILEHEADER fh;
    memset(&fh, 0, sizeof(fh));
    fh.bfType    = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize    = fh.bfOffBits + img_size;

    BITMAPINFOHEADER ih;
    memset(&ih, 0, sizeof(ih));
    ih.biSize        = sizeof(ih);
    ih.biWidth       = s->surf_w;
    ih.biHeight      = s->surf_h;
    ih.biPlanes      = 1;
    ih.biBitCount    = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage   = img_size;

    fwrite(&fh, sizeof(fh), 1, fp);
    fwrite(&ih, sizeof(ih), 1, fp);

    VollyGlowRgb pal[3];
    resolve_palette(&cfg, s->active_lang, pal);
    float pcx = pr[0] + pr[2] * 0.5f, pcy = pr[1] + pr[3] * 0.5f;
    float phr = pr[3] * 0.5f, phx = pr[2] * 0.5f - phr, phy = 0.0f;

    uint8_t *row_out = (uint8_t *)calloc(1, row_bytes + pad);
    if (row_out) {
        for (int y = s->surf_h - 1; y >= 0; y--) {
            const uint8_t *src = s->pixels + (size_t)y * (size_t)s->surf_w * 4U;
            for (int x = 0; x < s->surf_w; x++) {
                /* Simulated dark desktop wallpaper matching Linux CachyOS dark teal/obsidian backdrop! */
                float bg_r = 11.0f + 6.0f * (float)x / (float)s->surf_w;
                float bg_g = 24.0f - 4.0f * (float)y / (float)s->surf_h;
                float bg_b = 26.0f + 5.0f * (float)x / (float)s->surf_w;
                float dp = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, pcx, pcy, phx, phy, phr);
                if (dp < 0.0f) {
                    /* Subtle Acrylic frosted glass background tint under the pill */
                    bg_r = 18.0f + (float)(pal[0].r * 10.0);
                    bg_g = 23.0f + (float)(pal[1].g * 10.0);
                    bg_b = 28.0f + (float)(pal[2].b * 12.0);
                }
                uint8_t sb = src[x * 4 + 0], sg = src[x * 4 + 1], sr = src[x * 4 + 2], sa = src[x * 4 + 3];
                uint32_t inv = 255U - (uint32_t)sa;
                row_out[x * 3 + 0] = (uint8_t)(sb + ((uint32_t)(uint8_t)bg_b * inv + 127U) / 255U);
                row_out[x * 3 + 1] = (uint8_t)(sg + ((uint32_t)(uint8_t)bg_g * inv + 127U) / 255U);
                row_out[x * 3 + 2] = (uint8_t)(sr + ((uint32_t)(uint8_t)bg_r * inv + 127U) / 255U);
            }
            fwrite(row_out, 1, row_bytes + pad, fp);
        }
        free(row_out);
    }

    fclose(fp);
    s->custom_dirty = false;
    settings_free_resources(s);
    free(s);
    volly_config_clear(&cfg);
    return true;
}
