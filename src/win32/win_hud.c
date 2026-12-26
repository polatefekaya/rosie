/* Native Windows 144 Hz GPU Ambient-Glow Dictation HUD (strict C17).
 *
 * Powered by `win_gpu.h` (DirectComposition + Direct2D + DirectWrite + Per-Monitor DPI v2):
 *  - Zero CPU pixel rasterization, zero UpdateLayeredWindow, zero jagged CreateRoundRectRgn!
 *  - Razor-sharp native HiDPI rendering on 100%/125%/150%/200% displays.
 *  - Exact Linux visual parity: bezel-welded ambient glow + contrast scrim, smoked-obsidian
 *    glass pill with true GPU Gaussian shadow, 0:02 single-digit timer, 26-bar cyclic
 *    waveform, single feathered sine ribbon (Polishing / gold Editing), baseline-aligned
 *    expressive kinetic captions (16..29 DIP, weights 400..800), and [ TR ] · Türkçe flip.
 */
#define WIN32_LEAN_AND_MEAN

#include "win_hud.h"
#include "win_gpu.h"

#include "core/rosie_base.h"
#include "core/rosie_physics.h"
#include "core/rosie_voice_cmd.h"

#include <math.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define HUD_TIMER_ID    1
#define HUD_FRAME_MS    8    /* ~125-144 Hz silky frame pacing with timeBeginPeriod(1) when visible */
#define HUD_GLOW_W      240
#define HUD_GLOW_H      60
#define HUD_WAVE_BARS   26
#define HUD_SURF_W      1440
#define HUD_SURF_H      320
#define MAX_CAP_WORDS   28

typedef struct {
    char        text[64];
    float       u_start;
    float       u_peak;
    float       u_end;
    RosieSpring alpha;
    RosieSpring y_off;
    RosieSpring pop;
} WinCapWord;

struct RosieWinHud {
    HWND                hwnd;
    RosieWinGpu        *gpu;
    int                 logical_w;
    int                 logical_h;

    RosiePosition       position;
    double              glow_intensity;
    int                 edge_margin_px;
    int                 side_margin_px;
    RosieExpressiveMode expr_mode;
    double              expr_min_px;
    double              expr_max_px;
    double              expr_curve;
    RosieGlowRgb        palette[3];

    RosieGlowMode       mode;
    bool                edit_mode;
    bool                visible;
    bool                timer_running;

    RosieSpring         enter_spring;
    RosieSpring         level_spring;
    RosieSpring         pill_w_spring;
    RosieSpring         lang_spring;
    double              level_target;
    double              anim_time;
    int64_t             last_tick_us;
    int64_t             rec_start_us;
    double              badge_until_s;

    double              bars[HUD_WAVE_BARS];
    RosieSpring         bar_springs[HUD_WAVE_BARS];
    double              bar_accum;
    double              peak_hold;
    int                 bar_head;

    WinCapWord          cap_words[MAX_CAP_WORDS];
    size_t              cap_count;
    bool                cap_streaming;

    char                stage[64];
    char                from_lang[16];
    char                lang_code[16];
    char                lang_name[48];

    uint8_t             glow_small[HUD_GLOW_W * HUD_GLOW_H * 4];
};

static double dclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static float intensity_to_dip(const RosieWinHud *h, double u) {
    return (float)rosie_expressive_px(u, h->expr_min_px, h->expr_max_px, h->expr_curve);
}

static int intensity_to_weight(const RosieWinHud *h, double u) {
    return rosie_expressive_weight(u, h->expr_curve);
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

static void resolve_palette(const RosieConfig *cfg, const char *lang_code, RosieGlowRgb out[3]) {
    out[0] = (RosieGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (RosieGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (RosieGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;

    const char *tn = NULL;
    if (lang_code && *lang_code) {
        char *low = rosie_utf8_tolower(lang_code);
        tn = (const char *)rosie_map_get(&cfg->lang_themes, low);
        free(low);
    }
    if (tn && *tn) {
        char *low = rosie_utf8_tolower(tn);
        const RosieNamedTheme *nt = (const RosieNamedTheme *)rosie_map_get(&cfg->named_themes, low);
        free(low);
        if (nt && nt->count > 0) {
            for (size_t i = 0; i < 3; i++) {
                const char *hx = nt->colors[i < nt->count ? i : nt->count - 1];
                parse_hex_rgb(hx, &out[i]);
            }
            return;
        }
        if (rosie_str_ieq(tn, "custom") && cfg->custom_color_count > 0) {
            for (size_t i = 0; i < 3; i++) {
                const char *hx = cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1];
                parse_hex_rgb(hx, &out[i]);
            }
            return;
        }
        if (rosie_str_ieq(tn, "aurora"))  { out[0]=(RosieGlowRgb){0.08,0.90,0.66}; out[1]=(RosieGlowRgb){0.14,0.72,1.00}; out[2]=(RosieGlowRgb){0.54,0.34,1.00}; return; }
        if (rosie_str_ieq(tn, "sunset"))  { out[0]=(RosieGlowRgb){1.00,0.32,0.42}; out[1]=(RosieGlowRgb){0.96,0.28,0.68}; out[2]=(RosieGlowRgb){0.56,0.32,0.98}; return; }
        if (rosie_str_ieq(tn, "rose"))    { out[0]=(RosieGlowRgb){0.89,0.34,0.43}; out[1]=(RosieGlowRgb){0.76,0.22,0.44}; out[2]=(RosieGlowRgb){0.96,0.50,0.58}; return; }
        if (rosie_str_ieq(tn, "crimson")) { out[0]=(RosieGlowRgb){0.91,0.12,0.20}; out[1]=(RosieGlowRgb){1.00,0.30,0.35}; out[2]=(RosieGlowRgb){1.00,0.52,0.56}; return; }
        if (rosie_str_ieq(tn, "matugen")) { out[0]=(RosieGlowRgb){0.35,0.85,0.78}; out[1]=(RosieGlowRgb){0.56,0.75,0.95}; out[2]=(RosieGlowRgb){0.62,0.88,0.84}; return; }
        if (rosie_str_ieq(tn, "gemini"))  return;
    }

    if (cfg->palette == ROSIE_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) {
            const char *hx = cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1];
            parse_hex_rgb(hx, &out[i]);
        }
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

static void hud_reposition(RosieWinHud *h) {
    if (!h || !h->hwnd) return;
    RECT wa;
    float dpi = 1.0f;
    rosie_win_get_monitor_work_area(h->hwnd, &wa, &dpi);
    int mw = wa.right - wa.left;
    int mh = wa.bottom - wa.top;
    int logical_mw = (int)floorf((float)mw / dpi);
    h->logical_w = (logical_mw < HUD_SURF_W && logical_mw >= 480) ? logical_mw : HUD_SURF_W;
    h->logical_h = HUD_SURF_H;

    int pw = (int)ceilf((float)h->logical_w * dpi);
    int ph = (int)ceilf((float)h->logical_h * dpi);

    int wx, wy;
    if (h->position == ROSIE_POS_BOTTOM_LEFT || h->position == ROSIE_POS_TOP_LEFT)       wx = wa.left;
    else if (h->position == ROSIE_POS_BOTTOM_RIGHT || h->position == ROSIE_POS_TOP_RIGHT) wx = wa.right - pw;
    else                                                                                  wx = wa.left + (mw - pw) / 2;

    if (h->position == ROSIE_POS_TOP_CENTER || h->position == ROSIE_POS_TOP_LEFT || h->position == ROSIE_POS_TOP_RIGHT) wy = wa.top;
    else if (h->position == ROSIE_POS_CENTER)                                                                           wy = wa.top + (mh - ph) / 2;
    else                                                                                                                wy = wa.bottom - ph;

    SetWindowPos(h->hwnd, HWND_TOPMOST, wx, wy, pw, ph, SWP_NOACTIVATE);
    if (h->gpu) rosie_gpu_resize(h->gpu, h->logical_w, h->logical_h);
}

static bool hud_places_above(const RosieWinHud *h) {
    return !(h->position == ROSIE_POS_TOP_CENTER || h->position == ROSIE_POS_TOP_LEFT || h->position == ROSIE_POS_TOP_RIGHT);
}

static void hud_draw_kinetic_captions(RosieWinHud *h, float pill_cx, float pill_x0, float pill_w, float pill_y0, float pill_h, float ep) {
    if (h->cap_count == 0) return;

    bool above       = hud_places_above(h);
    bool align_left  = (h->position == ROSIE_POS_BOTTOM_LEFT || h->position == ROSIE_POS_TOP_LEFT);
    bool align_right = (h->position == ROSIE_POS_BOTTOM_RIGHT || h->position == ROSIE_POS_TOP_RIGHT);
    float max_line_w = fmaxf(440.0f, pill_w * 1.95f);
    if (max_line_w > (float)h->logical_w - 80.0f) max_line_w = (float)h->logical_w - 80.0f;

    /* Measure words and pack into up to 3 balanced lines */
    float ww[MAX_CAP_WORDS];
    float wh[MAX_CAP_WORDS];
    float wdip[MAX_CAP_WORDS];
    int   wwt[MAX_CAP_WORDS];
    int   line_start[4] = {0}, line_end[4] = {0};
    float line_w[4] = {0}, line_h[4] = {0};
    int   n_lines = 0;

    for (size_t i = 0; i < h->cap_count; i++) {
        const WinCapWord *w = &h->cap_words[i];
        double u = (h->expr_mode == ROSIE_EXPR_OFF) ? 0.35 : (double)w->u_peak;
        wdip[i] = (h->expr_mode == ROSIE_EXPR_OFF) ? 19.0f : intensity_to_dip(h, u);
        wwt[i]  = (h->expr_mode == ROSIE_EXPR_OFF) ? 500   : intensity_to_weight(h, u);
        rosie_gpu_measure_text(h->gpu, w->text, wdip[i], wwt[i], &ww[i], &wh[i], NULL);
    }

    size_t idx = 0;
    while (idx < h->cap_count && n_lines < 3) {
        line_start[n_lines] = (int)idx;
        float cur_w = 0.0f, max_h = 22.0f;
        while (idx < h->cap_count) {
            float add = (cur_w > 0.0f ? 7.0f : 0.0f) + ww[idx];
            if (cur_w > 0.0f && cur_w + add > max_line_w) break;
            cur_w += add;
            if (wh[idx] > max_h) max_h = wh[idx];
            idx++;
        }
        line_end[n_lines] = (int)idx;
        line_w[n_lines]   = cur_w;
        line_h[n_lines]   = max_h;
        n_lines++;
    }
    if (n_lines == 0) return;

    float total_h = 0.0f;
    float max_lw  = 0.0f;
    for (int l = 0; l < n_lines; l++) {
        total_h += line_h[l] + (l > 0 ? 4.0f : 0.0f);
        if (line_w[l] > max_lw) max_lw = line_w[l];
    }

    float block_cy = above ? (pill_y0 - 20.0f - total_h * 0.5f) : (pill_y0 + pill_h + 20.0f + total_h * 0.5f);
    float mist_cx  = align_left ? (pill_x0 + max_lw * 0.5f) : (align_right ? (pill_x0 + pill_w - max_lw * 0.5f) : pill_cx);
    rosie_gpu_draw_mist(h->gpu, mist_cx, block_cy, fmaxf(140.0f, max_lw * 0.62f + 42.0f), total_h * 0.68f + 24.0f, 0.88f * ep);

    float cur_y = block_cy - total_h * 0.5f;
    for (int l = 0; l < n_lines; l++) {
        float base_y = cur_y + line_h[l] * 0.78f;
        float cur_x  = align_left ? pill_x0 : (align_right ? (pill_x0 + pill_w - line_w[l]) : (pill_cx - line_w[l] * 0.5f));
        for (int i = line_start[l]; i < line_end[l]; i++) {
            const WinCapWord *w = &h->cap_words[i];
            float wa = (float)dclamp(w->alpha.value, 0.0, 1.0) * ep;
            float dy = (float)w->y_off.value;
            float sc = (float)dclamp(w->pop.value, 0.75, 1.15);
            if (wa > 0.02f) {
                float bright = (h->expr_mode == ROSIE_EXPR_OFF) ? 0.96f : (0.78f + 0.22f * w->u_peak);
                rosie_gpu_draw_text_baseline(
                    h->gpu, w->text, cur_x, base_y + dy, wdip[i], wwt[i], sc,
                    0.97f, 0.98f, 1.0f, wa * bright, true
                );
            }
            cur_x += ww[i] + 7.0f;
        }
        cur_y += line_h[l] + 4.0f;
    }
}

static void hud_render_frame(RosieWinHud *h) {
    if (!h || !h->gpu) return;
    float ep = (float)dclamp(h->enter_spring.value, 0.0, 1.0);
    if (!rosie_gpu_begin_frame(h->gpu)) return;
    if (ep <= 0.005f) {
        rosie_gpu_end_frame(h->gpu, false);
        return;
    }

    bool badge_active = (h->anim_time < h->badge_until_s && h->lang_code[0] != '\0');
    bool above        = hud_places_above(h);
    float pill_w      = (float)h->pill_w_spring.value;
    float pill_h      = 46.0f;

    float em = fmaxf(4.0f, (float)h->edge_margin_px - 20.0f * (1.0f - ep));
    float sm = (float)h->side_margin_px;

    float px0;
    if (h->position == ROSIE_POS_BOTTOM_LEFT || h->position == ROSIE_POS_TOP_LEFT)       px0 = sm;
    else if (h->position == ROSIE_POS_BOTTOM_RIGHT || h->position == ROSIE_POS_TOP_RIGHT) px0 = (float)h->logical_w - sm - pill_w;
    else                                                                                  px0 = ((float)h->logical_w - pill_w) * 0.5f;

    float py0;
    if (h->position == ROSIE_POS_TOP_CENTER || h->position == ROSIE_POS_TOP_LEFT || h->position == ROSIE_POS_TOP_RIGHT) py0 = em;
    else if (h->position == ROSIE_POS_CENTER)                                                                           py0 = ((float)h->logical_h - pill_h) * 0.5f;
    else                                                                                                                py0 = (float)h->logical_h - em - pill_h;

    float pill_cx = px0 + pill_w * 0.5f;
    float pill_cy = py0 + pill_h * 0.5f;

    RosieGlowRgb cols[3];
    if (h->edit_mode && !badge_active) {
        cols[0] = (RosieGlowRgb){ 1.00, 0.68, 0.22 };
        cols[1] = (RosieGlowRgb){ 1.00, 0.42, 0.46 };
        cols[2] = (RosieGlowRgb){ 1.00, 0.84, 0.48 };
    } else {
        cols[0] = h->palette[0];
        cols[1] = h->palette[1];
        cols[2] = h->palette[2];
    }

    /* 1. GPU bilinear-upscaled bezel ambient glow + contrast scrim */
    RosieGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)h->logical_w;
    gp.surf_h         = (double)h->logical_h;
    gp.pill_w         = (double)pill_w;
    gp.pill_h         = (double)pill_h;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = h->position;
    gp.mode           = badge_active ? ROSIE_GLOW_RECORDING : h->mode;
    gp.palette[0]     = cols[0];
    gp.palette[1]     = cols[1];
    gp.palette[2]     = cols[2];
    gp.glow_intensity = h->glow_intensity;
    gp.enter_progress = (double)ep;
    gp.voice_level    = (h->mode == ROSIE_GLOW_RECORDING) ? dclamp(0.18 + 0.82 * h->level_spring.value, 0.18, 1.0) : 0.28;
    gp.anim_time      = h->anim_time;
    gp.edit_mode      = h->edit_mode && !badge_active;
    rosie_glow_render_bgra(h->glow_small, HUD_GLOW_W, HUD_GLOW_H, &gp);
    rosie_gpu_draw_glow_bgra(h->gpu, h->glow_small, HUD_GLOW_W, HUD_GLOW_H, (float)h->logical_w, (float)h->logical_h);

    /* 2. Floating kinetic captions above/below pill */
    if (!badge_active && h->cap_count > 0) {
        hud_draw_kinetic_captions(h, pill_cx, px0, pill_w, py0, pill_h, ep);
    }

    /* 3. Frosted smoked-obsidian pill + true GPU Gaussian drop shadow */
    rosie_gpu_draw_frosted_pill(h->gpu, px0, py0, pill_w, pill_h, ep);

    /* 4. Pill contents */
    if (badge_active) {
        /* [ TR ] · Türkçe vertical slot-roller language flip */
        float lt = (float)dclamp(h->lang_spring.value, 0.0, 1.0);
        char up[16];
        snprintf(up, sizeof(up), "%s", h->lang_code);
        for (char *p = up; *p; p++) if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');

        rosie_gpu_push_pill_clip(h->gpu, px0, py0, pill_w, pill_h);
        rosie_gpu_draw_aura(h->gpu, px0 + 34.0f, pill_cy, 38.0f, 22.0f, cols[0], 0.95f * ep);
        rosie_gpu_fill_rrect(h->gpu, px0 + 14.0f, pill_cy - 11.0f, 38.0f, 22.0f, 11.0f,
                             (float)cols[0].r, (float)cols[0].g, (float)cols[0].b, 0.24f * ep);
        rosie_gpu_stroke_rrect(h->gpu, px0 + 14.0f, pill_cy - 11.0f, 38.0f, 22.0f, 11.0f, 1.1f,
                               (float)cols[0].r, (float)cols[0].g, (float)cols[0].b, 0.65f * ep);
        rosie_gpu_draw_text(h->gpu, up, px0 + 33.0f, pill_cy + (1.0f - lt) * 14.0f, 0,
                            11.5f, 700, 1.0f, 0.0f, 0.98f, 0.99f, 1.0f, ep * lt, false);
        rosie_gpu_draw_text(h->gpu, h->lang_name, px0 + 64.0f, pill_cy + (1.0f - lt) * 14.0f, -1,
                            14.5f, 600, 1.0f, 0.0f, 0.96f, 0.98f, 1.0f, ep * lt, false);
        rosie_gpu_pop_pill_clip(h->gpu);
    } else if (h->mode == ROSIE_GLOW_RECORDING) {
        /* Exact 0:02 single-digit timer (NO red dot!) + 26-bar cyclic GPU waveform */
        int secs = (int)((rosie_time_monotonic_us() - h->rec_start_us) / 1000000LL);
        if (secs < 0) secs = 0;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%d:%02d", secs / 60, secs % 60);
        rosie_gpu_draw_text(h->gpu, tbuf, px0 + 18.0f, pill_cy, -1,
                            14.0f, 500, 1.0f, 0.0f, 0.92f, 0.95f, 0.97f, 0.94f * ep, false);

        double ordered[HUD_WAVE_BARS];
        for (int i = 0; i < HUD_WAVE_BARS; i++) {
            ordered[i] = dclamp(h->bar_springs[i].value, 0.0, 1.0);
        }
        rosie_gpu_draw_waveform(h->gpu, px0 + 58.0f + (pill_w - 76.0f) * 0.5f, pill_cy,
                                pill_w - 76.0f, 26.0f, ordered, HUD_WAVE_BARS, cols, h->anim_time, ep);
    } else if (h->mode == ROSIE_GLOW_TRANSCRIBING) {
        /* Centered stage label over single feathered luminous sine ribbon */
        rosie_gpu_push_pill_clip(h->gpu, px0, py0, pill_w, pill_h);
        rosie_gpu_draw_sine_ribbon(h->gpu, px0 + 10.0f, py0 + 6.0f, pill_w - 20.0f, pill_h - 12.0f, cols, h->anim_time, ep);
        rosie_gpu_draw_mist(h->gpu, pill_cx, pill_cy, 62.0f, 18.0f, 0.62f * ep);
        rosie_gpu_pop_pill_clip(h->gpu);

        const char *st = h->stage[0] ? h->stage : (h->edit_mode ? "Editing" : "Polishing");
        float sr = h->edit_mode ? 1.00f : 0.97f;
        float sg = h->edit_mode ? 0.84f : 0.98f;
        float sb = h->edit_mode ? 0.52f : 1.00f;
        rosie_gpu_draw_text(h->gpu, st, pill_cx, pill_cy, 0,
                            13.5f, 600, 1.0f, 0.0f, sr, sg, sb, 0.98f * ep, true);
    }

    (void)above;
    rosie_gpu_end_frame(h->gpu, false);
}

static void hud_start_timer(RosieWinHud *h) {
    if (!h->timer_running && h->hwnd) {
        h->last_tick_us  = rosie_time_monotonic_us();
        h->timer_running = true;
    }
}

static void hud_stop_timer(RosieWinHud *h) {
    if (h->timer_running) {
        h->timer_running = false;
    }
}

bool rosie_win_hud_is_animating(const RosieWinHud *h) {
    return h && h->timer_running;
}

bool rosie_win_hud_tick(RosieWinHud *h) {
    if (!h || !h->timer_running) return false;

    int64_t now = rosie_time_monotonic_us();
    double dt = (double)(now - h->last_tick_us) / 1000000.0;
    dt = dclamp(dt, 0.001, 0.05);
    h->last_tick_us = now;
    h->anim_time   += dt;

    bool badge_active = (h->anim_time < h->badge_until_s && h->lang_code[0] != '\0');
    bool want_vis     = (h->mode != ROSIE_GLOW_HIDDEN) || badge_active;

    double target_w = 248.0;
    if (badge_active)                            target_w = 178.0;
    else if (h->mode == ROSIE_GLOW_TRANSCRIBING) target_w = 224.0;
    else                                         target_w = 246.0 + 18.0 * h->level_spring.value;

    rosie_spring_step(&h->enter_spring,  want_vis ? 1.0 : 0.0, dt);
    rosie_spring_step(&h->level_spring,  (h->mode == ROSIE_GLOW_RECORDING) ? h->level_target : 0.0, dt);
    rosie_spring_step(&h->pill_w_spring, target_w, dt);
    rosie_spring_step(&h->lang_spring,   1.0, dt);

    /* Smooth 26 Hz tape shift + per-bar spring damping (identical fluid feel to Linux hud.c!) */
    if (h->mode == ROSIE_GLOW_RECORDING) {
        if (h->level_target > h->peak_hold) h->peak_hold = h->level_target;
        h->bar_accum += dt;
        if (h->bar_accum >= 0.038) {
            h->bar_accum = 0.0;
            h->bars[h->bar_head] = dclamp(h->peak_hold, 0.0, 1.0);
            h->bar_head = (h->bar_head + 1) % HUD_WAVE_BARS;
            h->peak_hold = h->level_target * 0.45;
        }
        for (int i = 0; i < HUD_WAVE_BARS; i++) {
            double tgt = h->bars[(h->bar_head + i) % HUD_WAVE_BARS];
            rosie_spring_step(&h->bar_springs[i], tgt, dt);
        }
    }

    for (size_t i = 0; i < h->cap_count; i++) {
        rosie_spring_step(&h->cap_words[i].alpha, 1.0, dt);
        rosie_spring_step(&h->cap_words[i].y_off, 0.0, dt);
        rosie_spring_step(&h->cap_words[i].pop,   1.0, dt);
    }

    if (!want_vis && h->enter_spring.value <= 0.006) {
        rosie_spring_reset(&h->enter_spring, 0.0);
        hud_render_frame(h);
        ShowWindow(h->hwnd, SW_HIDE);
        h->visible = false;
        hud_stop_timer(h);
        return false;
    }

    hud_render_frame(h);
    return true;
}

static LRESULT CALLBACK hud_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    RosieWinHud *h = (RosieWinHud *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!h) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_DPICHANGED:
            hud_reposition(h);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

RosieWinHud *rosie_win_hud_create(HINSTANCE hinst, const RosieConfig *cfg) {
    RosieWinHud *h = (RosieWinHud *)calloc(1, sizeof(RosieWinHud));
    if (!h) return NULL;

    h->position       = cfg ? cfg->position : ROSIE_POS_BOTTOM_CENTER;
    h->glow_intensity = cfg ? cfg->glow_intensity : 1.0;
    h->edge_margin_px = cfg ? cfg->edge_margin_px : 26;
    h->side_margin_px = cfg ? cfg->side_margin_px : 28;
    h->expr_mode      = cfg ? cfg->preview_expressive : ROSIE_EXPR_CHAR;
    h->expr_min_px    = cfg ? cfg->preview_expr_min_px : 16.0;
    h->expr_max_px    = cfg ? cfg->preview_expr_max_px : 29.0;
    h->expr_curve     = cfg ? cfg->preview_expr_curve  : 1.0;
    resolve_palette(cfg, cfg ? cfg->primary_language : "en", h->palette);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = hud_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"RosieWinGpuHudClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    h->hwnd = CreateWindowExW(ex, L"RosieWinGpuHudClass", L"Rosie HUD",
                              WS_POPUP, 0, 0, HUD_SURF_W, HUD_SURF_H,
                              NULL, NULL, hinst, NULL);
    if (!h->hwnd) { free(h); return NULL; }
    SetWindowLongPtrW(h->hwnd, GWLP_USERDATA, (LONG_PTR)h);
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
    /* Exclude Rosie's HUD from all Windows capture APIs (DXGI/BitBlt/WGC/screenshots) so
     * Rosie's vision sees 100% unobstructed pixels behind her HUD with zero flicker! */
    (void)SetWindowDisplayAffinity(h->hwnd, WDA_EXCLUDEFROMCAPTURE);

    h->logical_w = HUD_SURF_W;
    h->logical_h = HUD_SURF_H;
    hud_reposition(h);
    h->gpu = rosie_gpu_create(h->hwnd, h->logical_w, h->logical_h);

    rosie_spring_init(&h->enter_spring,  0.0, 240.0, 32.0);
    rosie_spring_init(&h->level_spring,  0.0, 220.0, 24.0);
    rosie_spring_init(&h->pill_w_spring, 246.0, 210.0, 28.0);
    rosie_spring_init(&h->lang_spring,   1.0, 230.0, 30.0);
    for (int i = 0; i < HUD_WAVE_BARS; i++) {
        rosie_spring_init(&h->bar_springs[i], 0.0, 260.0, 24.0);
    }
    return h;
}

void rosie_win_hud_destroy(RosieWinHud *h) {
    if (!h) return;
    hud_stop_timer(h);
    rosie_gpu_destroy(h->gpu);
    if (h->hwnd) DestroyWindow(h->hwnd);
    free(h);
}

void rosie_win_hud_set_mode(RosieWinHud *h, RosieGlowMode mode, bool edit_mode) {
    if (!h) return;
    if (mode == ROSIE_GLOW_RECORDING && h->mode != ROSIE_GLOW_RECORDING) {
        h->rec_start_us = rosie_time_monotonic_us();
        h->cap_count    = 0;
        memset(h->bars, 0, sizeof(h->bars));
        for (int i = 0; i < HUD_WAVE_BARS; i++) rosie_spring_reset(&h->bar_springs[i], 0.0);
        h->bar_accum = 0.0;
        h->peak_hold = 0.0;
        h->bar_head  = 0;
    }
    h->mode      = mode;
    h->edit_mode = edit_mode;
    if (mode != ROSIE_GLOW_HIDDEN) {
        h->badge_until_s = 0.0;
        hud_reposition(h);
        if (!h->visible) {
            ShowWindow(h->hwnd, SW_SHOWNOACTIVATE);
            h->visible = true;
        }
        hud_start_timer(h);
    } else if (h->visible) {
        hud_start_timer(h); /* ease out smoothly to 0 */
    }
}

void rosie_win_hud_set_level(RosieWinHud *h, float voice_level) {
    if (!h) return;
    double v = dclamp((double)voice_level, 0.0, 1.0);
    h->level_target = v;
    if (v > h->peak_hold) h->peak_hold = v;
}

void rosie_win_hud_set_caption(RosieWinHud *h, const char *utf8_text) {
    if (!h) return;
    if (!utf8_text || !*utf8_text) { h->cap_count = 0; return; }
    RosieWinCaptionWord tmp[MAX_CAP_WORDS];
    char words_buf[MAX_CAP_WORDS][64];
    size_t n = 0;
    const char *p = utf8_text;
    while (*p && n < MAX_CAP_WORDS) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - st);
        if (len >= 63) len = 63;
        memcpy(words_buf[n], st, len);
        words_buf[n][len] = '\0';
        tmp[n] = (RosieWinCaptionWord){ words_buf[n], 0.42f, 0.48f, 0.42f };
        n++;
    }
    rosie_win_hud_set_kinetic_caption(h, tmp, n, h->expr_mode);
}

static void hud_norm_word(const char *s, char *out, size_t cap) {
    size_t j = 0;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p && j + 1 < cap; p++) {
            if (*p >= 'A' && *p <= 'Z') out[j++] = (char)(*p + ('a' - 'A'));
            else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p >= 0x80u) out[j++] = (char)*p;
        }
    }
    out[j] = '\0';
}

void rosie_win_hud_set_kinetic_caption(
    RosieWinHud *h, const RosieWinCaptionWord *words, size_t count, RosieExpressiveMode expr_mode
) {
    if (!h) return;
    h->expr_mode = expr_mode;
    if (!words || count == 0) { h->cap_count = 0; return; }
    if (count > MAX_CAP_WORDS) count = MAX_CAP_WORDS;

    /* Preserve surviving words via normalized-key LCP even when leading words scroll off! */
    if (h->cap_count > 0) {
        char first_nk[64], cur_nk[64];
        hud_norm_word(words[0].text, first_nk, sizeof(first_nk));
        size_t shift = 0;
        for (size_t s = 0; s < h->cap_count; s++) {
            hud_norm_word(h->cap_words[s].text, cur_nk, sizeof(cur_nk));
            if (strcmp(cur_nk, first_nk) == 0) { shift = s; break; }
        }
        if (shift > 0 && shift < h->cap_count) {
            memmove(&h->cap_words[0], &h->cap_words[shift], (h->cap_count - shift) * sizeof(WinCapWord));
            h->cap_count -= shift;
        }
    }

    size_t keep = 0;
    while (keep < count && keep < h->cap_count) {
        char k1[64], k2[64];
        hud_norm_word(h->cap_words[keep].text, k1, sizeof(k1));
        hud_norm_word(words[keep].text, k2, sizeof(k2));
        if (strcmp(k1, k2) != 0) break;
        rosie_strlcpy(h->cap_words[keep].text, words[keep].text ? words[keep].text : "", sizeof(h->cap_words[keep].text));
        keep++;
    }
    for (size_t i = keep; i < count; i++) {
        rosie_strlcpy(h->cap_words[i].text, words[i].text ? words[i].text : "", sizeof(h->cap_words[i].text));
        h->cap_words[i].u_start = words[i].u_start;
        h->cap_words[i].u_peak  = words[i].u_peak;
        h->cap_words[i].u_end   = words[i].u_end;
        rosie_spring_init(&h->cap_words[i].alpha, 0.0, 260.0, 32.0);
        rosie_spring_init(&h->cap_words[i].y_off, 10.0, 260.0, 32.0);
        rosie_spring_init(&h->cap_words[i].pop,   0.92, 280.0, 26.0);
    }
    h->cap_count = count;
}

void rosie_win_hud_set_stage(RosieWinHud *h, const char *utf8_stage) {
    if (!h) return;
    rosie_strlcpy(h->stage, utf8_stage ? utf8_stage : "", sizeof(h->stage));
}

void rosie_win_hud_show_lang_badge(RosieWinHud *h, const char *from_code, const char *to_code, const RosieConfig *cfg) {
    if (!h) return;
    rosie_strlcpy(h->from_lang, from_code ? from_code : "", sizeof(h->from_lang));
    rosie_strlcpy(h->lang_code, to_code ? to_code : "en", sizeof(h->lang_code));
    rosie_strlcpy(h->lang_name, rosie_language_display_name(h->lang_code), sizeof(h->lang_name));
    resolve_palette(cfg, h->lang_code, h->palette);

    rosie_spring_reset(&h->lang_spring, 0.0);
    h->badge_until_s = h->anim_time + 1.65;
    hud_reposition(h);
    if (!h->visible) {
        ShowWindow(h->hwnd, SW_SHOWNOACTIVATE);
        h->visible = true;
    }
    hud_start_timer(h);
}

void rosie_win_hud_reload_config(RosieWinHud *h, const RosieConfig *cfg) {
    if (!h || !cfg) return;
    h->position       = cfg->position;
    h->glow_intensity = cfg->glow_intensity;
    h->edge_margin_px = cfg->edge_margin_px;
    h->side_margin_px = cfg->side_margin_px;
    h->expr_mode      = cfg->preview_expressive;
    h->expr_min_px    = cfg->preview_expr_min_px;
    h->expr_max_px    = cfg->preview_expr_max_px;
    h->expr_curve     = cfg->preview_expr_curve;
    resolve_palette(cfg, h->lang_code[0] ? h->lang_code : cfg->primary_language, h->palette);
    hud_reposition(h);
}
