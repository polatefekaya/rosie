/* Native Windows Borderless Per-Pixel-Alpha Ambient-Glow HUD in strict C17.
 *
 * Uses WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE
 * + UpdateLayeredWindow() over a 32-bit premultiplied BGRA DIBSection:
 *  - Reuses Volly's portable pure-C17 `volly_glow_render_bgra()` (320x80 -> bilinear upscale).
 *  - Reuses Volly's `volly_physics.c` overdamped spring motion (60 FPS smooth entrance/exit).
 *  - Renders dark borderless pill, recording timer, live waveform bars, feathered processing
 *    ribbon, floating live preview text with shadow, and language-switch badge.
 *  - Zero GTK, zero Electron, zero external DLLs!
 */
#define WIN32_LEAN_AND_MEAN

#include "win_hud.h"

#include "core/volly_base.h"
#include "core/volly_physics.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define HUD_TIMER_ID     1
#define HUD_FRAME_MS     16
#define HUD_GLOW_W       320
#define HUD_GLOW_H       80
#define HUD_WAVE_BARS    28

struct VollyWinHud {
    HWND            hwnd;
    HDC             mem_dc;
    HBITMAP         dib;
    HBITMAP         old_bmp;
    uint8_t        *pixels; /* W * H * 4 premultiplied BGRA */
    int             surf_w;
    int             surf_h;
    int             win_x;
    int             win_y;

    VollyPosition   position;
    double          glow_intensity;
    int             edge_margin_px;
    VollyGlowRgb    palette[3];

    VollyGlowMode   mode;
    bool            edit_mode;
    bool            visible;
    bool            timer_running;

    VollySpring     enter_spring;
    VollySpring     level_spring;
    double          level_target;
    double          anim_time;
    int64_t         last_tick_us;
    int64_t         rec_start_us;
    double          badge_until_s;

    float           bars[HUD_WAVE_BARS];
    int             bar_head;

    char            caption[512];
    char            stage[64];
    char            lang_badge[32];

    uint8_t         glow_small[HUD_GLOW_W * HUD_GLOW_H * 4];
};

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

static void resolve_palette(const VollyConfig *cfg, const char *lang_code, VollyGlowRgb out[3]) {
    /* Default: Gemini electric blue -> luminous violet -> vivid cyan-teal */
    out[0] = (VollyGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (VollyGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (VollyGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;

    const char *theme_name = NULL;
    if (lang_code && *lang_code) {
        char *low = volly_utf8_tolower(lang_code);
        theme_name = (const char *)volly_map_get(&cfg->lang_themes, low);
        free(low);
    }

    if (theme_name && *theme_name) {
        char *low = volly_utf8_tolower(theme_name);
        const VollyNamedTheme *nt = (const VollyNamedTheme *)volly_map_get(&cfg->named_themes, low);
        free(low);
        if (nt && nt->count >= 3) {
            parse_hex_rgb(nt->colors[0], &out[0]);
            parse_hex_rgb(nt->colors[1], &out[1]);
            parse_hex_rgb(nt->colors[2], &out[2]);
            return;
        }
        if (volly_str_ieq(theme_name, "aurora")) {
            out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
            out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
            out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
            return;
        }
        if (volly_str_ieq(theme_name, "sunset")) {
            out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
            out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
            out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
            return;
        }
    }

    if (cfg->palette == VOLLY_PAL_AURORA) {
        out[0] = (VollyGlowRgb){ 0.08, 0.90, 0.66 };
        out[1] = (VollyGlowRgb){ 0.14, 0.72, 1.00 };
        out[2] = (VollyGlowRgb){ 0.54, 0.34, 1.00 };
    } else if (cfg->palette == VOLLY_PAL_SUNSET) {
        out[0] = (VollyGlowRgb){ 1.00, 0.32, 0.42 };
        out[1] = (VollyGlowRgb){ 0.96, 0.28, 0.68 };
        out[2] = (VollyGlowRgb){ 0.56, 0.32, 0.98 };
    } else if (cfg->palette == VOLLY_PAL_CUSTOM && cfg->custom_color_count >= 3) {
        parse_hex_rgb(cfg->custom_colors[0], &out[0]);
        parse_hex_rgb(cfg->custom_colors[1], &out[1]);
        parse_hex_rgb(cfg->custom_colors[2], &out[2]);
    }
}

/* Blend a premultiplied BGRA pixel over dst using Porter-Duff SRC_OVER. */
static inline void blend_premul(uint8_t *dst, uint8_t sb, uint8_t sg, uint8_t sr, uint8_t sa) {
    uint32_t inv = 255U - (uint32_t)sa;
    dst[0] = (uint8_t)(sb + ((uint32_t)dst[0] * inv + 127U) / 255U);
    dst[1] = (uint8_t)(sg + ((uint32_t)dst[1] * inv + 127U) / 255U);
    dst[2] = (uint8_t)(sr + ((uint32_t)dst[2] * inv + 127U) / 255U);
    dst[3] = (uint8_t)(sa + ((uint32_t)dst[3] * inv + 127U) / 255U);
}

/* Fill a smooth anti-aliased rounded rectangle into premultiplied BGRA buffer. */
static void draw_rounded_rect(
    uint8_t *buf, int w, int h,
    float x0, float y0, float rw, float rh, float radius,
    uint8_t r, uint8_t g, uint8_t b, float alpha
) {
    if (alpha <= 0.002f || rw <= 0.0f || rh <= 0.0f) return;
    float cx = x0 + rw * 0.5f;
    float cy = y0 + rh * 0.5f;
    float hx = rw * 0.5f - radius;
    float hy = rh * 0.5f - radius;
    if (hx < 0.0f) hx = 0.0f;
    if (hy < 0.0f) hy = 0.0f;

    int ix0 = (int)floorf(x0 - 1.5f); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(y0 - 1.5f); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(x0 + rw + 1.5f); if (ix1 > w) ix1 = w;
    int iy1 = (int)ceilf(y0 + rh + 1.5f); if (iy1 > h) iy1 = h;

    for (int y = iy0; y < iy1; y++) {
        float py = fabsf((float)y + 0.5f - cy) - hy;
        float qy = (py > 0.0f) ? py : 0.0f;
        uint8_t *row = buf + (size_t)y * (size_t)w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float px = fabsf((float)x + 0.5f - cx) - hx;
            float qx = (px > 0.0f) ? px : 0.0f;
            float dist = sqrtf(qx * qx + qy * qy) - radius;
            float cov = 0.5f - dist;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float a = cov * alpha;
            uint8_t sa = (uint8_t)(a * 255.0f + 0.5f);
            uint8_t sr = (uint8_t)((float)r * a + 0.5f);
            uint8_t sg = (uint8_t)((float)g * a + 0.5f);
            uint8_t sb = (uint8_t)((float)b * a + 0.5f);
            blend_premul(row + (size_t)x * 4U, sb, sg, sr, sa);
        }
    }
}

/* Bilinear upscale our 320x80 portable `volly_glow_render_bgra` buffer onto the layered DIB. */
static void blit_glow_bilinear(VollyWinHud *h) {
    const int sw = HUD_GLOW_W, sh = HUD_GLOW_H;
    const int dw = h->surf_w,  dh = h->surf_h;
    const uint8_t *src = h->glow_small;
    uint8_t       *dst = h->pixels;

    for (int y = 0; y < dh; y++) {
        float sy = ((float)y + 0.5f) * (float)sh / (float)dh - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        if (sy > (float)(sh - 1)) sy = (float)(sh - 1);
        int y0 = (int)sy;
        int y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
        float fy = sy - (float)y0;

        const uint8_t *r0 = src + (size_t)y0 * (size_t)sw * 4U;
        const uint8_t *r1 = src + (size_t)y1 * (size_t)sw * 4U;
        uint8_t *drow     = dst + (size_t)y  * (size_t)dw * 4U;

        for (int x = 0; x < dw; x++) {
            float sx = ((float)x + 0.5f) * (float)sw / (float)dw - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            if (sx > (float)(sw - 1)) sx = (float)(sw - 1);
            int x0 = (int)sx;
            int x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
            float fx = sx - (float)x0;

            const uint8_t *p00 = r0 + (size_t)x0 * 4U;
            const uint8_t *p10 = r0 + (size_t)x1 * 4U;
            const uint8_t *p01 = r1 + (size_t)x0 * 4U;
            const uint8_t *p11 = r1 + (size_t)x1 * 4U;

            float w00 = (1.0f - fx) * (1.0f - fy);
            float w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy;
            float w11 = fx * fy;

            uint8_t *dp = drow + (size_t)x * 4U;
            for (int c = 0; c < 4; c++) {
                float v = p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11;
                dp[c] = (uint8_t)(v + 0.5f);
            }
        }
    }
}

/* Draw crisp UTF-8 text into our premultiplied BGRA DIB using GDI ClearType-free antialiased font. */
static void draw_text_utf8(
    VollyWinHud *h, const char *utf8,
    int x, int y, int w, int ht,
    int pt_size, int weight, COLORREF rgb, UINT align_flags
) {
    if (!utf8 || !*utf8) return;
    int wn = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (wn <= 1) return;
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wbuf) return;
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, wn);

    HFONT font = CreateFontW(
        -pt_size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
    );
    HFONT old_font = (HFONT)SelectObject(h->mem_dc, font);
    SetBkMode(h->mem_dc, TRANSPARENT);
    SetTextColor(h->mem_dc, rgb);

    /* GDI zeroes alpha bytes on drawn text pixels — stamp alpha from luminance cleanly inside rect. */
    RECT rc = { x, y, x + w, y + ht };
    int x0 = (x < 0) ? 0 : x;
    int y0 = (y < 0) ? 0 : y;
    int x1 = (x + w > h->surf_w) ? h->surf_w : (x + w);
    int y1 = (y + ht > h->surf_h) ? h->surf_h : (y + ht);

    /* Mark existing alpha with LSB=0, let GDI overwrite touched pixels (alpha->0), then restore full alpha! */
    for (int py = y0; py < y1; py++) {
        uint8_t *row = h->pixels + (size_t)py * (size_t)h->surf_w * 4U;
        for (int px = x0; px < x1; px++) {
            if (row[px * 4 + 3] == 0) row[px * 4 + 3] = 1;
        }
    }

    DrawTextW(h->mem_dc, wbuf, -1, &rc, align_flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    for (int py = y0; py < y1; py++) {
        uint8_t *row = h->pixels + (size_t)py * (size_t)h->surf_w * 4U;
        for (int px = x0; px < x1; px++) {
            uint8_t *p = row + (size_t)px * 4U;
            if (p[3] == 0) {
                p[3] = 245; /* GDI-drawn glyph pixel */
            } else if (p[3] == 1) {
                p[3] = 0;   /* untouched transparent pixel */
            }
        }
    }

    SelectObject(h->mem_dc, old_font);
    DeleteObject(font);
    free(wbuf);
}

static void render_and_present(VollyWinHud *h) {
    if (!h || !h->pixels) return;

    double ep = h->enter_spring.value;
    if (ep <= 0.004 && h->mode == VOLLY_GLOW_HIDDEN && h->anim_time > h->badge_until_s) {
        if (h->visible) {
            ShowWindow(h->hwnd, SW_HIDE);
            h->visible = false;
        }
        if (h->timer_running) {
            KillTimer(h->hwnd, HUD_TIMER_ID);
            h->timer_running = false;
        }
        return;
    }

    const float pill_w = 290.0f;
    const float pill_h = 48.0f;
    bool is_top = (h->position == VOLLY_POS_TOP_CENTER ||
                   h->position == VOLLY_POS_TOP_LEFT ||
                   h->position == VOLLY_POS_TOP_RIGHT);

    float pill_cx = (float)h->surf_w * 0.5f;
    if (h->position == VOLLY_POS_BOTTOM_LEFT || h->position == VOLLY_POS_TOP_LEFT) {
        pill_cx = pill_w * 0.5f + 42.0f;
    } else if (h->position == VOLLY_POS_BOTTOM_RIGHT || h->position == VOLLY_POS_TOP_RIGHT) {
        pill_cx = (float)h->surf_w - pill_w * 0.5f - 42.0f;
    }

    float base_cy = is_top
        ? ((float)h->edge_margin_px + pill_h * 0.5f)
        : ((float)h->surf_h - (float)h->edge_margin_px - pill_h * 0.5f);
    float slide = (float)((1.0 - ep) * 26.0) * (is_top ? -1.0f : 1.0f);
    float pill_cy = base_cy + slide;

    /* 1. Render portable pure-C17 ambient glow & upscale onto DIB. */
    VollyGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)h->surf_w;
    gp.surf_h         = (double)h->surf_h;
    gp.pill_w         = (double)pill_w;
    gp.pill_h         = (double)pill_h;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = h->position;
    gp.mode           = (h->mode == VOLLY_GLOW_HIDDEN && h->anim_time <= h->badge_until_s)
                        ? VOLLY_GLOW_LANG_SWITCH : h->mode;
    gp.palette[0]     = h->palette[0];
    gp.palette[1]     = h->palette[1];
    gp.palette[2]     = h->palette[2];
    gp.glow_intensity = h->glow_intensity;
    gp.enter_progress = ep;
    gp.voice_level    = h->level_spring.value;
    gp.anim_time      = h->anim_time;
    gp.edit_mode      = h->edit_mode;

    volly_glow_render_bgra(h->glow_small, HUD_GLOW_W, HUD_GLOW_H, &gp);
    blit_glow_bilinear(h);

    /* 2. Dark borderless pill body (#0d1016 @ 90% opacity). */
    float px0 = pill_cx - pill_w * 0.5f;
    float py0 = pill_cy - pill_h * 0.5f;
    draw_rounded_rect(h->pixels, h->surf_w, h->surf_h, px0, py0, pill_w, pill_h, pill_h * 0.5f,
                      13, 16, 22, (float)(0.90 * ep));

    /* 3. Pill content: recording timer + waveform OR processing ribbon OR language badge. */
    if (h->mode == VOLLY_GLOW_RECORDING) {
        /* Red pulse dot + MM:SS timer on left */
        double pulse = 0.65 + 0.35 * sin(h->anim_time * 5.0);
        draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                          px0 + 18.0f, pill_cy - 4.5f, 9.0f, 9.0f, 4.5f,
                          244, 67, 84, (float)(pulse * ep));

        int secs = (int)((volly_time_monotonic_us() - h->rec_start_us) / 1000000LL);
        if (secs < 0) secs = 0;
        char tbuf[16];
        snprintf(tbuf, sizeof(tbuf), "%02d:%02d", secs / 60, secs % 60);
        draw_text_utf8(h, tbuf, (int)(px0 + 34.0f), (int)py0, 56, (int)pill_h,
                       16, FW_SEMIBOLD, RGB(235, 240, 248), DT_LEFT);

        /* Smooth vertical waveform bars colored along active palette gradient */
        float wx0 = px0 + 96.0f;
        float ww  = pill_w - 114.0f;
        float step = ww / (float)HUD_WAVE_BARS;
        for (int i = 0; i < HUD_WAVE_BARS; i++) {
            int idx = (h->bar_head + i) % HUD_WAVE_BARS;
            float lv = h->bars[idx];
            float bh = 5.0f + lv * 24.0f;
            float t  = (float)i / (float)(HUD_WAVE_BARS - 1);
            VollyGlowRgb c0 = (t < 0.5f) ? h->palette[0] : h->palette[1];
            VollyGlowRgb c1 = (t < 0.5f) ? h->palette[1] : h->palette[2];
            float lt = (t < 0.5f) ? (t * 2.0f) : ((t - 0.5f) * 2.0f);
            uint8_t cr = (uint8_t)((c0.r + (c1.r - c0.r) * lt) * 255.0);
            uint8_t cg = (uint8_t)((c0.g + (c1.g - c0.g) * lt) * 255.0);
            uint8_t cb = (uint8_t)((c0.b + (c1.b - c0.b) * lt) * 255.0);
            draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                              wx0 + (float)i * step, pill_cy - bh * 0.5f,
                              step * 0.58f, bh, step * 0.29f,
                              cr, cg, cb, (float)((0.55 + 0.45 * lv) * ep));
        }
    } else if (h->mode == VOLLY_GLOW_TRANSCRIBING) {
        /* Single feathered luminous ribbon + centered stage label */
        float rib_w = pill_w - 44.0f;
        float rib_x = px0 + 22.0f;
        float phase = (float)(0.5 + 0.5 * sin(h->anim_time * 3.8));
        draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                          rib_x + phase * (rib_w * 0.35f), pill_cy - 3.0f,
                          rib_w * 0.65f, 6.0f, 3.0f,
                          (uint8_t)(h->palette[1].r * 255.0),
                          (uint8_t)(h->palette[1].g * 255.0),
                          (uint8_t)(h->palette[1].b * 255.0),
                          (float)(0.55 * ep));
        const char *st = h->stage[0] ? h->stage : "Polishing...";
        draw_text_utf8(h, st, (int)px0, (int)py0, (int)pill_w, (int)pill_h,
                       16, FW_SEMIBOLD, RGB(242, 246, 255), DT_CENTER);
    } else if (h->lang_badge[0] && h->anim_time <= h->badge_until_s) {
        draw_text_utf8(h, h->lang_badge, (int)px0, (int)py0, (int)pill_w, (int)pill_h,
                       17, FW_BOLD, RGB(242, 246, 255), DT_CENTER);
    }

    /* 4. Floating live preview caption outside the pill (centered, 1.8x wider than pill). */
    if (h->caption[0] && (h->mode == VOLLY_GLOW_RECORDING || h->mode == VOLLY_GLOW_TRANSCRIBING)) {
        int cap_w = (int)(pill_w * 1.9f);
        int cap_x = (int)pill_cx - cap_w / 2;
        if (cap_x < 12) cap_x = 12;
        if (cap_x + cap_w > h->surf_w - 12) cap_x = h->surf_w - 12 - cap_w;
        int cap_y = is_top ? (int)(py0 + pill_h + 14.0f) : (int)(py0 - 44.0f);

        /* Soft dark readability scrim behind caption */
        draw_rounded_rect(h->pixels, h->surf_w, h->surf_h,
                          (float)(cap_x + 20), (float)cap_y,
                          (float)(cap_w - 40), 34.0f, 17.0f,
                          8, 10, 15, (float)(0.58 * ep));
        draw_text_utf8(h, h->caption, cap_x + 28, cap_y, cap_w - 56, 34,
                       20, FW_SEMIBOLD, RGB(248, 250, 255), DT_CENTER);
    }

    if (!h->visible) {
        ShowWindow(h->hwnd, SW_SHOWNOACTIVATE);
        h->visible = true;
    }

    HDC scr = GetDC(NULL);
    POINT pt_dst = { h->win_x, h->win_y };
    POINT pt_src = { 0, 0 };
    SIZE  sz     = { h->surf_w, h->surf_h };
    BLENDFUNCTION bf;
    bf.BlendOp             = AC_SRC_OVER;
    bf.BlendFlags          = 0;
    bf.SourceConstantAlpha = 255;
    bf.AlphaFormat         = AC_SRC_ALPHA;
    UpdateLayeredWindow(h->hwnd, scr, &pt_dst, &sz, h->mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, scr);
}

static void start_anim_timer(VollyWinHud *h) {
    if (!h || h->timer_running) return;
    h->last_tick_us = volly_time_monotonic_us();
    SetTimer(h->hwnd, HUD_TIMER_ID, HUD_FRAME_MS, NULL);
    h->timer_running = true;
}

static LRESULT CALLBACK hud_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    VollyWinHud *h = (VollyWinHud *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_TIMER && wp == HUD_TIMER_ID && h) {
        int64_t now = volly_time_monotonic_us();
        double dt = (double)(now - h->last_tick_us) / 1000000.0;
        if (dt < 0.001) dt = 0.001;
        if (dt > 0.05)  dt = 0.05;
        h->last_tick_us = now;
        h->anim_time += dt;

        bool want_visible = (h->mode != VOLLY_GLOW_HIDDEN) || (h->anim_time <= h->badge_until_s);
        volly_spring_step(&h->enter_spring, want_visible ? 1.0 : 0.0, dt);
        volly_spring_step(&h->level_spring, h->level_target, dt);

        render_and_present(h);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void compute_window_geometry(VollyWinHud *h) {
    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int mon_w = wa.right - wa.left;
    int mon_h = wa.bottom - wa.top;

    h->surf_w = (mon_w < 960) ? mon_w : 960;
    h->surf_h = 240;

    if (h->position == VOLLY_POS_BOTTOM_LEFT || h->position == VOLLY_POS_TOP_LEFT) {
        h->win_x = wa.left;
    } else if (h->position == VOLLY_POS_BOTTOM_RIGHT || h->position == VOLLY_POS_TOP_RIGHT) {
        h->win_x = wa.right - h->surf_w;
    } else {
        h->win_x = wa.left + (mon_w - h->surf_w) / 2;
    }

    if (h->position == VOLLY_POS_TOP_CENTER ||
        h->position == VOLLY_POS_TOP_LEFT ||
        h->position == VOLLY_POS_TOP_RIGHT) {
        h->win_y = wa.top;
    } else if (h->position == VOLLY_POS_CENTER) {
        h->win_y = wa.top + (mon_h - h->surf_h) / 2;
    } else {
        h->win_y = wa.bottom - h->surf_h;
    }
}

VollyWinHud *volly_win_hud_create(HINSTANCE hinst, const VollyConfig *cfg) {
    VollyWinHud *h = (VollyWinHud *)calloc(1, sizeof(VollyWinHud));
    if (!h) return NULL;

    h->position       = cfg ? cfg->position : VOLLY_POS_BOTTOM_CENTER;
    h->glow_intensity = cfg ? cfg->glow_intensity : 1.0;
    h->edge_margin_px = cfg ? cfg->edge_margin_px : 26;
    resolve_palette(cfg, cfg ? cfg->primary_language : "en", h->palette);

    volly_spring_init(&h->enter_spring, 0.0, 260.0, 28.0);
    volly_spring_init(&h->level_spring, 0.0, 320.0, 26.0);
    compute_window_geometry(h);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = hud_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyLayeredHudClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    h->hwnd = CreateWindowExW(
        ex, L"VollyLayeredHudClass", L"Volly HUD",
        WS_POPUP, h->win_x, h->win_y, h->surf_w, h->surf_h,
        NULL, NULL, hinst, NULL
    );
    if (!h->hwnd) {
        free(h);
        return NULL;
    }
    SetWindowLongPtrW(h->hwnd, GWLP_USERDATA, (LONG_PTR)h);

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = h->surf_w;
    bmi.bmiHeader.biHeight      = -h->surf_h; /* top-down DIB */
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    HDC scr = GetDC(NULL);
    h->mem_dc = CreateCompatibleDC(scr);
    void *bits = NULL;
    h->dib = CreateDIBSection(scr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, scr);
    if (!h->dib || !bits) {
        volly_win_hud_destroy(h);
        return NULL;
    }
    h->old_bmp = (HBITMAP)SelectObject(h->mem_dc, h->dib);
    h->pixels  = (uint8_t *)bits;
    return h;
}

void volly_win_hud_destroy(VollyWinHud *h) {
    if (!h) return;
    if (h->hwnd) {
        if (h->timer_running) KillTimer(h->hwnd, HUD_TIMER_ID);
        DestroyWindow(h->hwnd);
    }
    if (h->mem_dc) {
        if (h->old_bmp) SelectObject(h->mem_dc, h->old_bmp);
        DeleteDC(h->mem_dc);
    }
    if (h->dib) DeleteObject(h->dib);
    free(h);
}

void volly_win_hud_set_mode(VollyWinHud *h, VollyGlowMode mode, bool edit_mode) {
    if (!h) return;
    h->mode      = mode;
    h->edit_mode = edit_mode;
    if (mode == VOLLY_GLOW_RECORDING) {
        h->rec_start_us = volly_time_monotonic_us();
        h->caption[0]   = '\0';
        memset(h->bars, 0, sizeof(h->bars));
    } else if (mode == VOLLY_GLOW_HIDDEN) {
        h->level_target = 0.0;
    }
    start_anim_timer(h);
}

void volly_win_hud_set_level(VollyWinHud *h, float voice_level) {
    if (!h) return;
    if (voice_level < 0.0f) voice_level = 0.0f;
    if (voice_level > 1.0f) voice_level = 1.0f;
    h->level_target = (double)voice_level;
    h->bars[h->bar_head] = voice_level;
    h->bar_head = (h->bar_head + 1) % HUD_WAVE_BARS;
}

void volly_win_hud_set_caption(VollyWinHud *h, const char *utf8_text) {
    if (!h) return;
    volly_strlcpy(h->caption, utf8_text ? utf8_text : "", sizeof(h->caption));
}

void volly_win_hud_set_stage(VollyWinHud *h, const char *utf8_stage) {
    if (!h) return;
    volly_strlcpy(h->stage, utf8_stage ? utf8_stage : "", sizeof(h->stage));
}

void volly_win_hud_show_lang_badge(VollyWinHud *h, const char *lang_code, const VollyConfig *cfg) {
    if (!h) return;
    resolve_palette(cfg, lang_code, h->palette);
    snprintf(h->lang_badge, sizeof(h->lang_badge), "Language: %s",
             (lang_code && *lang_code) ? lang_code : "en");
    h->badge_until_s = h->anim_time + 1.4;
    start_anim_timer(h);
}

void volly_win_hud_reload_config(VollyWinHud *h, const VollyConfig *cfg) {
    if (!h || !cfg) return;
    h->position       = cfg->position;
    h->glow_intensity = cfg->glow_intensity;
    h->edge_margin_px = cfg->edge_margin_px;
    resolve_palette(cfg, cfg->primary_language, h->palette);
    compute_window_geometry(h);
}
