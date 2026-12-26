/* Native Windows 144 Hz GPU Modeless Interactive History Picker (strict C17).
 *
 * Powered by `win_gpu.h` (DirectComposition + Direct2D + DirectWrite + Per-Monitor DPI v2):
 *  - Continuous floating-point GPU `CLSID_D2D1GaussianBlur` depth-of-field wheel
 *    (0.0 px razor-sharp selected -> smoothly increasing optical bokeh blur, ZERO stepping!)
 *  - Live word-prefix search with soft GPU radial luminous glow under matched words!
 *  - Modeless non-blocking window (no nested modal loop, clean toggle on Ctrl+Alt+H, smooth close!).
 */
#define WIN32_LEAN_AND_MEAN

#include "win_picker.h"
#include "win_gpu.h"

#include "core/rosie_base.h"
#include "core/rosie_glow.h"
#include "core/rosie_physics.h"

#include <ctype.h>
#include <math.h>
#include <mmsystem.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

#define PICK_TIMER_ID   3
#define PICK_FRAME_MS   8
#define PICK_SURF_W     1440
#define PICK_SURF_H     460
#define PICK_GLOW_W     240
#define PICK_GLOW_H     60
#define PICK_PILL_W     344.0f
#define PICK_PILL_H     46.0f
#define PICK_ROW_STEP   36.0f
#define PICK_MAX_VIS    5
#define PICK_MAX_ITEMS  128

typedef struct {
    char  *full_text;
    char   preview[128];
    char   time_str[16];
    float  hit_x, hit_y, hit_w, hit_h;
    bool   hit_valid;
} WinPickItem;

typedef struct {
    HWND                 hwnd;
    HWND                 prev_fg;
    RosieWinGpu         *gpu;
    int                  logical_w;
    int                  logical_h;

    RosiePosition        position;
    double               glow_intensity;
    int                  edge_margin_px;
    int                  side_margin_px;
    RosieGlowRgb         palette[3];
    RosieGlowRgb         accent;

    WinPickItem          all_items[PICK_MAX_ITEMS];
    size_t               all_count;
    int                  vis_indices[PICK_MAX_ITEMS];
    size_t               vis_count;
    int                  selected_idx;

    char                 query[128];
    RosieSpring          enter_spring;
    RosieSpring          scroll_spring;
    double               anim_time;
    int64_t              last_tick_us;

    bool                 closing;
    bool                 confirmed;
    bool                 copy_only;
    char                *result_text;
    RosieWinPickerDoneFn on_done;
    void                *on_done_ud;

    uint8_t              glow_small[PICK_GLOW_W * PICK_GLOW_H * 4];
} WinPicker;

static WinPicker *g_picker = NULL;

static double dclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static bool pick_places_above(const WinPicker *p) {
    return !(p->position == ROSIE_POS_TOP_CENTER || p->position == ROSIE_POS_TOP_LEFT || p->position == ROSIE_POS_TOP_RIGHT);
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

static void resolve_picker_palette(const RosieConfig *cfg, const char *lang, RosieGlowRgb out[3]) {
    out[0] = (RosieGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (RosieGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (RosieGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;
    if (lang && *lang) {
        char *low = rosie_utf8_tolower(lang);
        const char *tn = (const char *)rosie_map_get(&cfg->lang_themes, low);
        free(low);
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
        }
    }
    if (cfg->palette == ROSIE_PAL_CUSTOM && cfg->custom_color_count > 0) {
        for (size_t i = 0; i < 3; i++) parse_hex_rgb(cfg->custom_colors[i < cfg->custom_color_count ? i : cfg->custom_color_count - 1], &out[i]);
    } else if (cfg->palette == ROSIE_PAL_ROSE) {
        out[0]=(RosieGlowRgb){0.89,0.34,0.43}; out[1]=(RosieGlowRgb){0.76,0.22,0.44}; out[2]=(RosieGlowRgb){0.96,0.50,0.58};
    }
}

static bool word_matches_query(const char *text, const char *query) {
    if (!query || !*query) return true;
    if (!text || !*text) return false;
    char *tlow = rosie_utf8_tolower(text);
    char *qlow = rosie_utf8_tolower(query);
    bool all_ok = true;
    const char *qp = qlow;
    while (*qp && all_ok) {
        while (*qp == ' ' || *qp == '\t') qp++;
        if (!*qp) break;
        const char *qs = qp;
        while (*qp && *qp != ' ' && *qp != '\t') qp++;
        size_t qlen = (size_t)(qp - qs);
        bool tok_found = false;
        const char *tp = tlow;
        while (*tp) {
            while (*tp && !isalnum((unsigned char)*tp) && (unsigned char)*tp < 128) tp++;
            if (!*tp) break;
            const char *ws = tp;
            while (*tp && (isalnum((unsigned char)*tp) || (unsigned char)*tp >= 128)) tp++;
            size_t wlen = (size_t)(tp - ws);
            if (wlen >= qlen && memcmp(ws, qs, qlen) == 0) { tok_found = true; break; }
        }
        if (!tok_found) all_ok = false;
    }
    free(tlow);
    free(qlow);
    return all_ok;
}

static void make_preview_line(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    bool prev_sp = true;
    for (const char *p = src ? src : ""; *p && j + 4 < cap; p++) {
        char ch = (*p == '\n' || *p == '\r' || *p == '\t') ? ' ' : *p;
        if (ch == ' ') { if (prev_sp) continue; prev_sp = true; }
        else prev_sp = false;
        dst[j++] = ch;
        if (j >= 74 && p[1]) { dst[j++] = '.'; dst[j++] = '.'; dst[j++] = '.'; break; }
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

static void picker_rebuild_filtered(WinPicker *p) {
    p->vis_count = 0;
    for (size_t i = 0; i < p->all_count; i++) {
        if (word_matches_query(p->all_items[i].full_text, p->query)) {
            p->vis_indices[p->vis_count++] = (int)i;
        }
    }
    p->selected_idx = 0;
    rosie_spring_reset(&p->scroll_spring, 0.0);
}

static void picker_reposition(WinPicker *p) {
    if (!p || !p->hwnd) return;
    RECT wa;
    float dpi = 1.0f;
    rosie_win_get_monitor_work_area(p->hwnd, &wa, &dpi);
    int mw = wa.right - wa.left, mh = wa.bottom - wa.top;
    int lmw = (int)floorf((float)mw / dpi);
    p->logical_w = (lmw < PICK_SURF_W && lmw >= 480) ? lmw : PICK_SURF_W;
    p->logical_h = PICK_SURF_H;
    int pw = (int)ceilf((float)p->logical_w * dpi);
    int ph = (int)ceilf((float)p->logical_h * dpi);

    int wx, wy;
    if (p->position == ROSIE_POS_BOTTOM_LEFT || p->position == ROSIE_POS_TOP_LEFT)       wx = wa.left;
    else if (p->position == ROSIE_POS_BOTTOM_RIGHT || p->position == ROSIE_POS_TOP_RIGHT) wx = wa.right - pw;
    else                                                                                  wx = wa.left + (mw - pw) / 2;

    if (p->position == ROSIE_POS_TOP_CENTER || p->position == ROSIE_POS_TOP_LEFT || p->position == ROSIE_POS_TOP_RIGHT) wy = wa.top;
    else if (p->position == ROSIE_POS_CENTER)                                                                           wy = wa.top + (mh - ph) / 2;
    else                                                                                                                wy = wa.bottom - ph;

    SetWindowPos(p->hwnd, HWND_TOPMOST, wx, wy, pw, ph, SWP_NOACTIVATE);
    if (p->gpu) rosie_gpu_resize(p->gpu, p->logical_w, p->logical_h);
}

static void picker_render_frame(WinPicker *p) {
    if (!p || !p->gpu) return;
    float ep = (float)dclamp(p->enter_spring.value, 0.0, 1.0);
    if (!rosie_gpu_begin_frame(p->gpu)) return;
    if (ep <= 0.005f) { rosie_gpu_end_frame(p->gpu, false); return; }

    bool above       = pick_places_above(p);
    bool align_left  = (p->position == ROSIE_POS_BOTTOM_LEFT || p->position == ROSIE_POS_TOP_LEFT);
    bool align_right = (p->position == ROSIE_POS_BOTTOM_RIGHT || p->position == ROSIE_POS_TOP_RIGHT);
    float dir = above ? -1.0f : 1.0f;

    float em = fmaxf(4.0f, (float)p->edge_margin_px - 20.0f * (1.0f - ep));
    float sm = (float)p->side_margin_px;
    float px0 = align_left ? sm : (align_right ? ((float)p->logical_w - sm - PICK_PILL_W) : (((float)p->logical_w - PICK_PILL_W) * 0.5f));
    float py0 = (p->position == ROSIE_POS_TOP_CENTER || p->position == ROSIE_POS_TOP_LEFT || p->position == ROSIE_POS_TOP_RIGHT)
        ? em
        : ((p->position == ROSIE_POS_CENTER) ? ((float)p->logical_h - 96.0f - PICK_PILL_H) : ((float)p->logical_h - em - PICK_PILL_H));
    float pill_cx = px0 + PICK_PILL_W * 0.5f;
    float pill_cy = py0 + PICK_PILL_H * 0.5f;

    /* 1. GPU ambient glow */
    RosieGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)p->logical_w;
    gp.surf_h         = (double)p->logical_h;
    gp.pill_w         = (double)PICK_PILL_W;
    gp.pill_h         = (double)PICK_PILL_H;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = p->position;
    gp.mode           = ROSIE_GLOW_RECORDING;
    gp.palette[0]     = p->palette[0];
    gp.palette[1]     = p->palette[1];
    gp.palette[2]     = p->palette[2];
    gp.glow_intensity = p->glow_intensity;
    gp.enter_progress = (double)ep;
    gp.voice_level    = 0.18;
    gp.anim_time      = p->anim_time;
    rosie_glow_render_bgra(p->glow_small, PICK_GLOW_W, PICK_GLOW_H, &gp);
    rosie_gpu_draw_glow_bgra(p->gpu, p->glow_small, PICK_GLOW_W, PICK_GLOW_H, (float)p->logical_w, (float)p->logical_h);

    /* 2. Continuous smooth GPU readability mist */
    float anchor_y = above ? (py0 - 38.0f) : (py0 + PICK_PILL_H + 38.0f);
    if (p->vis_count > 0) {
        float mist_cx = align_left ? (px0 + 280.0f) : (align_right ? (px0 + PICK_PILL_W - 280.0f) : pill_cx);
        rosie_gpu_draw_mist(p->gpu, mist_cx, anchor_y + dir * 56.0f, 420.0f, 128.0f, 0.90f * ep);
    }

    /* 3. Continuous GPU Gaussian DoF History Wheel (ZERO stepped/binary blur!) */
    int align = align_left ? -1 : (align_right ? +1 : 0);
    float text_x = align_left ? (px0 + 4.0f) : (align_right ? (px0 + PICK_PILL_W - 4.0f) : pill_cx);

    for (size_t i = 0; i < p->all_count; i++) p->all_items[i].hit_valid = false;

    for (size_t i = 0; i < p->vis_count; i++) {
        double rel = (double)i - p->scroll_spring.value;
        double d   = fabs(rel);
        if (d > (double)PICK_MAX_VIS) continue;

        WinPickItem *it = &p->all_items[p->vis_indices[i]];
        float ry        = anchor_y + dir * (float)(rel * (double)PICK_ROW_STEP);
        float size_dip  = (float)fmax(13.0, 19.5 - 2.2 * d);
        int   wt        = (d < 0.45) ? 600 : ((d < 1.35) ? 500 : 400);
        float row_a     = (float)(exp(-d * 0.56) * (double)ep);
        /* Continuous smooth floating-point GPU Gaussian sigma (0.0 at center -> 2.8 at edges!) */
        float blur_sig  = (d <= 0.35) ? 0.0f : (float)dclamp((d - 0.35) * 0.85, 0.0, 2.8);

        if (d < 0.55) {
            float glow_a = (float)((1.0 - d / 0.55) * 0.85 * ep);
            rosie_gpu_draw_aura(p->gpu, text_x, ry, 110.0f, 20.0f, p->accent, glow_a);
        }

        char line[160];
        if (it->time_str[0]) snprintf(line, sizeof(line), "%s   %s", it->preview, it->time_str);
        else                 rosie_strlcpy(line, it->preview, sizeof(line));

        rosie_gpu_draw_text(p->gpu, line, text_x, ry, align, size_dip, wt, 1.0f, blur_sig,
                            0.97f, 0.98f, 1.0f, row_a, true);

        it->hit_x     = text_x - (align == 0 ? 360.0f : (align > 0 ? 720.0f : 0.0f));
        it->hit_y     = ry - 17.0f;
        it->hit_w     = 720.0f;
        it->hit_h     = 34.0f;
        it->hit_valid = true;
    }

    /* 4. Frosted smoked-obsidian search pill */
    rosie_gpu_draw_frosted_pill(p->gpu, px0, py0, PICK_PILL_W, PICK_PILL_H, ep);

    if (p->query[0]) {
        char qdisp[136];
        snprintf(qdisp, sizeof(qdisp), "%s|", p->query);
        rosie_gpu_draw_text(p->gpu, qdisp, px0 + 18.0f, pill_cy, -1, 14.5f, 500, 1.0f, 0.0f,
                            0.96f, 0.98f, 1.0f, ep, false);
    } else {
        rosie_gpu_draw_text(p->gpu, "Search history...", px0 + 18.0f, pill_cy, -1, 14.5f, 400, 1.0f, 0.0f,
                            0.88f, 0.91f, 0.90f, 0.44f * ep, false);
    }

    char cnt[16];
    snprintf(cnt, sizeof(cnt), "%zu", p->vis_count);
    rosie_gpu_draw_text(p->gpu, cnt, px0 + PICK_PILL_W - 18.0f, pill_cy, +1, 12.5f, 500, 1.0f, 0.0f,
                        0.88f, 0.91f, 0.90f, 0.48f * ep, false);

    rosie_gpu_end_frame(p->gpu, false);
}

static void picker_finish_destroy(WinPicker *p) {
    if (!p) return;
    if (g_picker == p) g_picker = NULL;

    char *out_txt = p->result_text;
    bool copy_only = p->copy_only;
    RosieWinPickerDoneFn cb = p->on_done;
    void *ud = p->on_done_ud;
    HWND prev_fg = p->prev_fg;

    rosie_gpu_destroy(p->gpu);
    p->gpu = NULL;
    if (p->hwnd) {
        SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, 0);
        DestroyWindow(p->hwnd);
        p->hwnd = NULL;
    }
    for (size_t i = 0; i < p->all_count; i++) free(p->all_items[i].full_text);
    free(p);

    if (out_txt && *out_txt && prev_fg && IsWindow(prev_fg)) {
        SetForegroundWindow(prev_fg);
        Sleep(55);
    }
    if (cb) cb(out_txt, copy_only, ud);
    free(out_txt);
}

static void picker_begin_close(WinPicker *p) {
    if (!p || p->closing) return;
    p->closing = true;
}

static void picker_confirm(WinPicker *p, int vis_idx, bool copy_only) {
    if (vis_idx < 0 || (size_t)vis_idx >= p->vis_count) return;
    free(p->result_text);
    p->result_text = rosie_strdup(p->all_items[p->vis_indices[vis_idx]].full_text);
    p->copy_only   = copy_only;
    p->confirmed   = true;
    picker_begin_close(p);
}

static void picker_step(WinPicker *p, int vis_delta) {
    if (p->vis_count == 0) return;
    int delta = pick_places_above(p) ? -vis_delta : vis_delta;
    int nx = p->selected_idx + delta;
    if (nx < 0) nx = 0;
    if (nx >= (int)p->vis_count) nx = (int)p->vis_count - 1;
    p->selected_idx = nx;
}

bool rosie_win_picker_tick(void) {
    WinPicker *p = g_picker;
    if (!p) return false;

    int64_t now = rosie_time_monotonic_us();
    double dt = dclamp((double)(now - p->last_tick_us) / 1000000.0, 0.001, 0.05);
    p->last_tick_us = now;
    p->anim_time   += dt;

    double target_ep = p->closing ? 0.0 : 1.0;
    rosie_spring_step(&p->enter_spring,  target_ep, dt);
    rosie_spring_step(&p->scroll_spring, (double)p->selected_idx, dt);

    if (p->closing && p->enter_spring.value <= 0.01) {
        picker_finish_destroy(p);
        return false;
    }
    picker_render_frame(p);
    return true;
}

static LRESULT CALLBACK picker_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinPicker *p = (WinPicker *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!p) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_DPICHANGED:
            picker_reposition(p);
            return 0;

        case WM_KEYDOWN: {
            if (p->closing) return 0;
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            if (wp == VK_ESCAPE) picker_begin_close(p);
            else if (wp == VK_UP   || (ctrl && (wp == 'P' || wp == 'K'))) picker_step(p, -1);
            else if (wp == VK_DOWN || (ctrl && (wp == 'N' || wp == 'J'))) picker_step(p, +1);
            else if (wp == VK_RETURN) picker_confirm(p, p->selected_idx, shift);
            else if (ctrl && wp == 'C') picker_confirm(p, p->selected_idx, true);
            else if (wp == VK_BACK) {
                size_t l = strlen(p->query);
                if (l > 0) { p->query[l - 1] = '\0'; picker_rebuild_filtered(p); }
            }
            return 0;
        }

        case WM_CHAR:
            if (!p->closing && wp >= 32 && wp < 127) {
                size_t l = strlen(p->query);
                if (l + 1 < sizeof(p->query)) {
                    p->query[l] = (char)wp;
                    p->query[l + 1] = '\0';
                    picker_rebuild_filtered(p);
                }
            }
            return 0;

        case WM_MOUSEWHEEL:
            if (!p->closing) {
                short dz = GET_WHEEL_DELTA_WPARAM(wp);
                if (dz > 0)      picker_step(p, -1);
                else if (dz < 0) picker_step(p, +1);
            }
            return 0;

        case WM_LBUTTONDOWN:
            if (!p->closing) {
                float dpi = rosie_gpu_dpi_scale(p->gpu);
                float mx  = (float)(short)LOWORD(lp) / dpi;
                float my  = (float)(short)HIWORD(lp) / dpi;
                for (size_t i = 0; i < p->vis_count; i++) {
                    WinPickItem *it = &p->all_items[p->vis_indices[i]];
                    if (it->hit_valid && mx >= it->hit_x && mx <= it->hit_x + it->hit_w &&
                        my >= it->hit_y && my <= it->hit_y + it->hit_h) {
                        picker_confirm(p, (int)i, false);
                        return 0;
                    }
                }
            }
            return 0;

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !p->closing) picker_begin_close(p);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool rosie_win_picker_is_open(void) {
    return g_picker != NULL;
}

void rosie_win_picker_close(void) {
    if (g_picker) picker_begin_close(g_picker);
}

bool rosie_win_picker_open(
    HINSTANCE hinst, const RosieConfig *cfg, const char *active_lang,
    const RosieVec *entries, RosieWinPickerDoneFn on_done, void *userdata
) {
    if (g_picker) {
        picker_begin_close(g_picker);
        return false;
    }
    if (!entries || entries->len == 0) return false;

    WinPicker *p = (WinPicker *)calloc(1, sizeof(WinPicker));
    if (!p) return false;
    p->prev_fg        = GetForegroundWindow();
    p->position       = cfg ? cfg->position : ROSIE_POS_BOTTOM_CENTER;
    p->glow_intensity = cfg ? cfg->glow_intensity : 1.0;
    p->edge_margin_px = cfg ? cfg->edge_margin_px : 26;
    p->side_margin_px = cfg ? cfg->side_margin_px : 28;
    p->on_done        = on_done;
    p->on_done_ud     = userdata;
    resolve_picker_palette(cfg, active_lang, p->palette);
    p->accent = (RosieGlowRgb){
        p->palette[2].r * 0.72 + 0.28,
        p->palette[2].g * 0.72 + 0.28,
        p->palette[2].b * 0.72 + 0.28,
    };

    for (size_t i = 0; i < entries->len && p->all_count < PICK_MAX_ITEMS; i++) {
        const RosieHistoryEntry *e = (const RosieHistoryEntry *)entries->items[i];
        if (!e || !e->text || !*e->text) continue;
        WinPickItem *it = &p->all_items[p->all_count++];
        it->full_text = rosie_strdup(e->text);
        make_preview_line(e->text, it->preview, sizeof(it->preview));
        if (e->ts > 0) {
            time_t tt = (time_t)e->ts;
            struct tm *lt = localtime(&tt);
            if (lt) snprintf(it->time_str, sizeof(it->time_str), "%02d:%02d", lt->tm_hour, lt->tm_min);
        }
    }
    if (p->all_count == 0) { free(p); return false; }

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = picker_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"RosieWinGpuPickerClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_NOREDIRECTIONBITMAP | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    p->hwnd = CreateWindowExW(ex, L"RosieWinGpuPickerClass", L"Rosie History",
                              WS_POPUP, 0, 0, PICK_SURF_W, PICK_SURF_H,
                              NULL, NULL, hinst, NULL);
    if (!p->hwnd) {
        for (size_t i = 0; i < p->all_count; i++) free(p->all_items[i].full_text);
        free(p);
        return false;
    }
    SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, (LONG_PTR)p);
#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
    (void)SetWindowDisplayAffinity(p->hwnd, WDA_EXCLUDEFROMCAPTURE);

    p->logical_w = PICK_SURF_W;
    p->logical_h = PICK_SURF_H;
    picker_reposition(p);
    p->gpu = rosie_gpu_create(p->hwnd, p->logical_w, p->logical_h);

    rosie_spring_init(&p->enter_spring,  0.0, 240.0, 32.0);
    rosie_spring_init(&p->scroll_spring, 0.0, 250.0, 33.0);
    picker_rebuild_filtered(p);

    g_picker        = p;
    p->last_tick_us = rosie_time_monotonic_us();
    ShowWindow(p->hwnd, SW_SHOW);
    SetForegroundWindow(p->hwnd);
    SetFocus(p->hwnd);
    picker_render_frame(p);
    return true;
}
