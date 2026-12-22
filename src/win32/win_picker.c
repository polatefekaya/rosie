/* Native Windows 1:1 Twin of Volly's Linux Interactive History Picker (strict C17).
 *
 * Exact visual & interaction parity with `src/picker.c`:
 *  - Uses `volly_glow_render_bgra()` + DWM Acrylic frosted search pill (`340x46`)
 *  - Depth-of-field blurred history wheel: real 2-pass separable box blur on premultiplied BGRA
 *    row surfaces so selected row is crisp/boldest and farther rows smoothly shrink & blur out!
 *  - Live word-prefix search with soft luminous glow aura under matched words!
 *  - Supports bottom/top/left/right/center orientations, keyboard + scroll wheel + mouse click!
 */
#define WIN32_LEAN_AND_MEAN

#include "win_picker.h"
#include "win_hud.h"

#include "core/volly_base.h"
#include "core/volly_glow.h"
#include "core/volly_physics.h"

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <windows.h>

#define PICK_TIMER_ID     3
#define PICK_FRAME_MS     16
#define PICK_SURF_W       1440
#define PICK_SURF_H       460
#define PICK_GLOW_W       360
#define PICK_GLOW_H       115
#define PICK_PILL_W       344.0f
#define PICK_PILL_H       46.0f
#define PICK_ROW_STEP     35.0f
#define PICK_MAX_VIS      5
#define PICK_MAX_ITEMS    128

typedef struct {
    const VollyHistoryEntry *entry;
    char                     preview[128];
    char                     time_str[16];
    float                    hit_x, hit_y, hit_w, hit_h;
    bool                     hit_valid;
} WinPickItem;

typedef struct {
    HWND               hwnd;
    HWND               blur_hwnd;
    HDC                mem_dc;
    HBITMAP            dib;
    HBITMAP            old_bmp;
    uint8_t           *pixels;

    /* Scratch row buffer for real 2-pass separable box blur! */
    HDC                row_dc;
    HBITMAP            row_dib;
    HBITMAP            row_old;
    uint8_t           *row_px;
    uint8_t           *row_tmp;
    int                row_w;
    int                row_h;

    int                surf_w;
    int                surf_h;
    int                win_x;
    int                win_y;

    const VollyConfig *cfg;
    const VollyVec    *entries;
    VollyGlowRgb       palette[3];
    VollyGlowRgb       accent;

    WinPickItem        items[PICK_MAX_ITEMS];
    size_t             item_count;
    int                selected_idx;

    char               query[128];
    VollySpring        enter_spring;
    VollySpring        scroll_spring;
    double             anim_time;
    int64_t            last_tick_us;

    bool               done;
    bool               copy_only;
    bool               snapshot_mode;
    char              *selected_text;

    uint8_t            glow_small[PICK_GLOW_W * PICK_GLOW_H * 4];
} WinPicker;

static bool pick_places_above(const WinPicker *p) {
    VollyPosition pos = p->cfg ? p->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    return !(pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT);
}

static inline void blend_premul(uint8_t *dst, uint8_t sb, uint8_t sg, uint8_t sr, uint8_t sa) {
    uint32_t inv = 255U - (uint32_t)sa;
    dst[0] = (uint8_t)(sb + ((uint32_t)dst[0] * inv + 127U) / 255U);
    dst[1] = (uint8_t)(sg + ((uint32_t)dst[1] * inv + 127U) / 255U);
    dst[2] = (uint8_t)(sr + ((uint32_t)dst[2] * inv + 127U) / 255U);
    dst[3] = (uint8_t)(sa + ((uint32_t)dst[3] * inv + 127U) / 255U);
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

static void resolve_picker_palette(const VollyConfig *cfg, const char *lang, VollyGlowRgb out[3]) {
    out[0] = (VollyGlowRgb){ 0.24, 0.52, 1.00 };
    out[1] = (VollyGlowRgb){ 0.60, 0.36, 1.00 };
    out[2] = (VollyGlowRgb){ 0.08, 0.88, 0.84 };
    if (!cfg) return;
    if (lang && *lang) {
        char *low = volly_utf8_tolower(lang);
        const char *tn = (const char *)volly_map_get(&cfg->lang_themes, low);
        free(low);
        if (tn && *tn) {
            char *tlow = volly_utf8_tolower(tn);
            const VollyNamedTheme *nt = (const VollyNamedTheme *)volly_map_get(&cfg->named_themes, tlow);
            free(tlow);
            if (nt && nt->count >= 3) {
                parse_hex_rgb(nt->colors[0], &out[0]);
                parse_hex_rgb(nt->colors[1], &out[1]);
                parse_hex_rgb(nt->colors[2], &out[2]);
                return;
            }
            if (volly_str_ieq(tn, "crimson")) {
                out[0] = (VollyGlowRgb){ 0.91, 0.12, 0.20 };
                out[1] = (VollyGlowRgb){ 1.00, 0.30, 0.35 };
                out[2] = (VollyGlowRgb){ 1.00, 0.52, 0.56 };
                return;
            }
        }
    }
}

/* Word-prefix matcher matching Linux src/picker.c (`why` matches words starting with `why`). */
static bool word_matches_query(const char *text, const char *query) {
    if (!query || !*query) return true;
    if (!text || !*text) return false;
    char *tlow = volly_utf8_tolower(text);
    char *qlow = volly_utf8_tolower(query);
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
            if (wlen >= qlen && memcmp(ws, qs, qlen) == 0) {
                tok_found = true;
                break;
            }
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
        if (ch == ' ') {
            if (prev_sp) continue;
            prev_sp = true;
        } else {
            prev_sp = false;
        }
        dst[j++] = ch;
        if (j >= 74 && p[1]) {
            dst[j++] = '.';
            dst[j++] = '.';
            dst[j++] = '.';
            break;
        }
    }
    while (j > 0 && dst[j - 1] == ' ') j--;
    dst[j] = '\0';
}

static void format_hhmm(int64_t ts, char out[16]) {
    out[0] = '\0';
    if (ts <= 0) return;
    time_t tt = (time_t)ts;
    struct tm *lt = localtime(&tt);
    if (lt) snprintf(out, 16, "%02d:%02d", lt->tm_hour, lt->tm_min);
}

static void picker_rebuild_filtered(WinPicker *p) {
    p->item_count = 0;
    if (p->entries) {
        for (size_t i = 0; i < p->entries->len && p->item_count < PICK_MAX_ITEMS; i++) {
            const VollyHistoryEntry *e = (const VollyHistoryEntry *)p->entries->items[i];
            if (!e || !e->text || !*e->text) continue;
            if (!word_matches_query(e->text, p->query)) continue;
            WinPickItem *it = &p->items[p->item_count++];
            memset(it, 0, sizeof(*it));
            it->entry = e;
            make_preview_line(e->text, it->preview, sizeof(it->preview));
            format_hhmm(e->ts, it->time_str);
        }
    }
    p->selected_idx = 0;
    volly_spring_reset(&p->scroll_spring, 0.0);
}

/* True O(w*h) separable box blur on premultiplied BGRA row surfaces (exact Linux picker.c!). */
static void blur_bgra_inplace(uint8_t *data, uint8_t *tmp, int w, int h, int radius, int passes) {
    if (!data || !tmp || radius <= 0 || passes <= 0 || w <= 2 || h <= 2) return;
    int diam = radius * 2 + 1;
    for (int pass = 0; pass < passes; pass++) {
        /* Horizontal pass: data -> tmp */
        for (int y = 0; y < h; y++) {
            const uint8_t *sr = data + (size_t)y * (size_t)w * 4U;
            uint8_t       *dr = tmp  + (size_t)y * (size_t)w * 4U;
            int sb = 0, sg = 0, srr = 0, sa = 0;
            for (int k = -radius; k <= radius; k++) {
                int x = (k < 0) ? 0 : (k >= w ? w - 1 : k);
                sb += sr[x * 4 + 0]; sg += sr[x * 4 + 1]; srr += sr[x * 4 + 2]; sa += sr[x * 4 + 3];
            }
            for (int x = 0; x < w; x++) {
                dr[x * 4 + 0] = (uint8_t)(sb  / diam);
                dr[x * 4 + 1] = (uint8_t)(sg  / diam);
                dr[x * 4 + 2] = (uint8_t)(srr / diam);
                dr[x * 4 + 3] = (uint8_t)(sa  / diam);
                int x_out = x - radius;     if (x_out < 0) x_out = 0;
                int x_in  = x + radius + 1; if (x_in >= w) x_in = w - 1;
                sb  += sr[x_in * 4 + 0] - sr[x_out * 4 + 0];
                sg  += sr[x_in * 4 + 1] - sr[x_out * 4 + 1];
                srr += sr[x_in * 4 + 2] - sr[x_out * 4 + 2];
                sa  += sr[x_in * 4 + 3] - sr[x_out * 4 + 3];
            }
        }
        /* Vertical pass: tmp -> data */
        for (int x = 0; x < w; x++) {
            int sb = 0, sg = 0, srr = 0, sa = 0;
            for (int k = -radius; k <= radius; k++) {
                int y = (k < 0) ? 0 : (k >= h ? h - 1 : k);
                const uint8_t *sp = tmp + ((size_t)y * (size_t)w + (size_t)x) * 4U;
                sb += sp[0]; sg += sp[1]; srr += sp[2]; sa += sp[3];
            }
            for (int y = 0; y < h; y++) {
                uint8_t *dp = data + ((size_t)y * (size_t)w + (size_t)x) * 4U;
                dp[0] = (uint8_t)(sb  / diam);
                dp[1] = (uint8_t)(sg  / diam);
                dp[2] = (uint8_t)(srr / diam);
                dp[3] = (uint8_t)(sa  / diam);
                int y_out = y - radius;     if (y_out < 0) y_out = 0;
                int y_in  = y + radius + 1; if (y_in >= h) y_in = h - 1;
                const uint8_t *p_in  = tmp + ((size_t)y_in  * (size_t)w + (size_t)x) * 4U;
                const uint8_t *p_out = tmp + ((size_t)y_out * (size_t)w + (size_t)x) * 4U;
                sb  += p_in[0] - p_out[0];
                sg  += p_in[1] - p_out[1];
                srr += p_in[2] - p_out[2];
                sa  += p_in[3] - p_out[3];
            }
        }
    }
}

static void blit_glow_bilinear(WinPicker *p) {
    const int sw = PICK_GLOW_W, sh = PICK_GLOW_H;
    const int dw = p->surf_w,   dh = p->surf_h;
    const uint8_t *src = p->glow_small;
    uint8_t       *dst = p->pixels;

    for (int y = 0; y < dh; y++) {
        float sy = ((float)y + 0.5f) * (float)sh / (float)dh - 0.5f;
        if (sy < 0.0f) sy = 0.0f;
        if (sy > (float)(sh - 1)) sy = (float)(sh - 1);
        int y0 = (int)sy, y1 = (y0 + 1 < sh) ? (y0 + 1) : y0;
        float fy = sy - (float)y0;
        const uint8_t *r0 = src + (size_t)y0 * (size_t)sw * 4U;
        const uint8_t *r1 = src + (size_t)y1 * (size_t)sw * 4U;
        uint8_t *drow     = dst + (size_t)y  * (size_t)dw * 4U;
        for (int x = 0; x < dw; x++) {
            float sx = ((float)x + 0.5f) * (float)sw / (float)dw - 0.5f;
            if (sx < 0.0f) sx = 0.0f;
            if (sx > (float)(sw - 1)) sx = (float)(sw - 1);
            int x0 = (int)sx, x1 = (x0 + 1 < sw) ? (x0 + 1) : x0;
            float fx = sx - (float)x0;
            const uint8_t *p00 = r0 + (size_t)x0 * 4U, *p10 = r0 + (size_t)x1 * 4U;
            const uint8_t *p01 = r1 + (size_t)x0 * 4U, *p11 = r1 + (size_t)x1 * 4U;
            float w00 = (1.0f - fx) * (1.0f - fy), w10 = fx * (1.0f - fy);
            float w01 = (1.0f - fx) * fy,          w11 = fx * fy;
            uint8_t *dp = drow + (size_t)x * 4U;
            for (int c = 0; c < 4; c++) {
                dp[c] = (uint8_t)(p00[c] * w00 + p10[c] * w10 + p01[c] * w01 + p11[c] * w11 + 0.5f);
            }
        }
    }
}

static void draw_frosted_search_pill(WinPicker *p, float x0, float y0, float rw, float rh, float alpha) {
    float radius = rh * 0.5f;
    float cx = x0 + rw * 0.5f, cy = y0 + rh * 0.5f;
    float hx = rw * 0.5f - radius, hy = 0.0f;

    /* True Gaussian-convolved elevation shadow via erfc(d / (sigma*sqrt(2))) (zero hard silhouette!). */
    const float sh_oy = 8.0f, sh_max = 52.0f;
    const double inv_s2 = 1.0 / (16.5 * 1.41421356237);
    int sx0 = (int)floorf(x0 - sh_max); if (sx0 < 0) sx0 = 0;
    int sy0 = (int)floorf(y0 + sh_oy - sh_max); if (sy0 < 0) sy0 = 0;
    int sx1 = (int)ceilf(x0 + rw + sh_max); if (sx1 > p->surf_w) sx1 = p->surf_w;
    int sy1 = (int)ceilf(y0 + rh + sh_oy + sh_max); if (sy1 > p->surf_h) sy1 = p->surf_h;
    for (int y = sy0; y < sy1; y++) {
        uint8_t *row = p->pixels + (size_t)y * (size_t)p->surf_w * 4U;
        for (int x = sx0; x < sx1; x++) {
            float dp = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, radius);
            if (dp <= -0.5f) continue;
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy + sh_oy, hx, hy, radius);
            if (d > sh_max) continue;
            float out_fade = (dp < 0.5f) ? (dp + 0.5f) : 1.0f;
            double a = 0.42 * 0.5 * erfc((double)d * inv_s2) * (double)out_fade * (double)alpha;
            if (a > 0.002) blend_premul(row + (size_t)x * 4U, 0, 0, 0, (uint8_t)(a * 255.0 + 0.5));
        }
    }

    int ix0 = (int)floorf(x0 - 1.5f); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(y0 - 1.5f); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(x0 + rw + 1.5f); if (ix1 > p->surf_w) ix1 = p->surf_w;
    int iy1 = (int)ceilf(y0 + rh + 1.5f); if (iy1 > p->surf_h) iy1 = p->surf_h;
    for (int y = iy0; y < iy1; y++) {
        float vy = ((float)y + 0.5f - y0) / rh;
        if (vy < 0.0f) vy = 0.0f;
        if (vy > 1.0f) vy = 1.0f;
        float sheen = (vy < 0.42f) ? (0.065f * (1.0f - vy / 0.42f) + 0.012f * (vy / 0.42f)) : 0.0f;
        float shade = (vy >= 0.42f) ? (0.18f * ((vy - 0.42f) / 0.58f)) : 0.0f;
        float br = (11.0f + sheen * 255.0f) * (1.0f - shade);
        float bg = (13.0f + sheen * 255.0f) * (1.0f - shade);
        float bb = (17.0f + sheen * 255.0f) * (1.0f - shade);
        uint8_t *row = p->pixels + (size_t)y * (size_t)p->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float d = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, cx, cy, hx, hy, radius);
            float cov = 0.5f - d;
            if (cov <= 0.0f) continue;
            if (cov > 1.0f) cov = 1.0f;
            float a = cov * 0.78f * alpha;
            blend_premul(row + (size_t)x * 4U,
                         (uint8_t)(bb * a + 0.5f), (uint8_t)(bg * a + 0.5f),
                         (uint8_t)(br * a + 0.5f), (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

/* Continuous smooth readability mist behind the picker list (matches Linux src/picker.c!). */
static void paint_picker_list_mist(WinPicker *p, float cx, float cy, float rx, float ry, float alpha) {
    if (alpha <= 0.002f || rx <= 2.0f || ry <= 2.0f) return;
    int ix0 = (int)floorf(cx - rx); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(cy - ry); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(cx + rx); if (ix1 > p->surf_w) ix1 = p->surf_w;
    int iy1 = (int)ceilf(cy + ry); if (iy1 > p->surf_h) iy1 = p->surf_h;

    for (int y = iy0; y < iy1; y++) {
        float ny = ((float)y + 0.5f - cy) / ry;
        float ny2 = ny * ny;
        uint8_t *row = p->pixels + (size_t)y * (size_t)p->surf_w * 4U;
        for (int x = ix0; x < ix1; x++) {
            float nx = ((float)x + 0.5f - cx) / rx;
            float d2 = nx * nx + ny2;
            if (d2 >= 1.0f) continue;
            float d = sqrtf(d2);
            float f;
            if (d < 0.42f)      f = 0.64f - (d / 0.42f) * 0.16f;
            else if (d < 0.74f) f = 0.48f - ((d - 0.42f) / 0.32f) * 0.30f;
            else                f = 0.18f * (1.0f - (d - 0.74f) / 0.26f);
            if (f < 0.0f) f = 0.0f;
            float a = f * alpha;
            blend_premul(row + (size_t)x * 4U,
                         (uint8_t)(8.0f * a + 0.5f),
                         (uint8_t)(5.0f * a + 0.5f),
                         (uint8_t)(4.0f * a + 0.5f),
                         (uint8_t)(a * 255.0f + 0.5f));
        }
    }
}

static bool single_word_matches_query(const char *ws, size_t wlen, const char *query) {
    if (!query || !*query || wlen == 0) return false;
    char wbuf[128];
    if (wlen >= sizeof(wbuf)) wlen = sizeof(wbuf) - 1;
    memcpy(wbuf, ws, wlen);
    wbuf[wlen] = '\0';
    char *wlow = volly_utf8_tolower(wbuf);
    char *qlow = volly_utf8_tolower(query);
    bool matched = false;
    const char *qp = qlow;
    while (*qp) {
        while (*qp == ' ' || *qp == '\t') qp++;
        if (!*qp) break;
        const char *qs = qp;
        while (*qp && *qp != ' ' && *qp != '\t') qp++;
        size_t qlen = (size_t)(qp - qs);
        if (qlen > 0 && strlen(wlow) >= qlen && memcmp(wlow, qs, qlen) == 0) {
            matched = true;
            break;
        }
    }
    free(wlow);
    free(qlow);
    return matched;
}

/* Paint a soft radial luminous glow aura directly behind a matched word (exact Linux paint_match_glows!). */
static void paint_match_glow_on_row(
    uint8_t *buf, int bw, int bh,
    float x0, float x1, float cy, float h_px, VollyGlowRgb accent, float alpha
) {
    if (x1 <= x0 + 2.0f || alpha <= 0.01f) return;
    float cx = (x0 + x1) * 0.5f;
    float rx = (x1 - x0) * 0.62f + 12.0f;
    float ry = h_px * 0.56f + 4.0f;
    int ix0 = (int)floorf(cx - rx); if (ix0 < 0) ix0 = 0;
    int iy0 = (int)floorf(cy - ry); if (iy0 < 0) iy0 = 0;
    int ix1 = (int)ceilf(cx + rx); if (ix1 > bw) ix1 = bw;
    int iy1 = (int)ceilf(cy + ry); if (iy1 > bh) iy1 = bh;

    uint8_t ar = (uint8_t)(accent.r * 255.0 + 0.5);
    uint8_t ag = (uint8_t)(accent.g * 255.0 + 0.5);
    uint8_t ab = (uint8_t)(accent.b * 255.0 + 0.5);

    for (int y = iy0; y < iy1; y++) {
        float ny = ((float)y + 0.5f - cy) / ry;
        float ny2 = ny * ny;
        uint8_t *row = buf + (size_t)y * (size_t)bw * 4U;
        for (int x = ix0; x < ix1; x++) {
            float nx = ((float)x + 0.5f - cx) / rx;
            float d2 = nx * nx + ny2;
            if (d2 >= 1.0f) continue;
            float d = sqrtf(d2);
            float f;
            if (d < 0.45f)      f = 0.38f - (d / 0.45f) * 0.19f;
            else if (d < 0.80f) f = 0.19f - ((d - 0.45f) / 0.35f) * 0.15f;
            else                f = 0.04f * (1.0f - (d - 0.80f) / 0.20f);
            float a = f * alpha;
            if (a > 0.002f) {
                blend_premul(row + (size_t)x * 4U,
                             (uint8_t)((float)ab * a + 0.5f),
                             (uint8_t)((float)ag * a + 0.5f),
                             (uint8_t)((float)ar * a + 0.5f),
                             (uint8_t)(a * 255.0f + 0.5f));
            }
        }
    }
}

/* Render one text line into p->row_px (premultiplied BGRA), with optional word-prefix match glow & blur! */
static void draw_picker_text_row(
    WinPicker *p, const char *utf8, const char *time_str,
    int dst_x, int dst_y, int w, int ht,
    int px_size, int weight, uint8_t tr, uint8_t tg, uint8_t tb,
    float alpha, UINT align_flags, int blur_radius, int blur_passes,
    bool drop_shadow, bool highlight_matches
) {
    if (!utf8 || !*utf8 || alpha <= 0.01f || !p->row_px) return;
    if (w > p->row_w)  w  = p->row_w;
    if (ht > p->row_h) ht = p->row_h;

    memset(p->row_px, 0, (size_t)p->row_w * (size_t)ht * 4U);

    HFONT font = CreateFontW(
        -px_size, 0, 0, 0, weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_TT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI"
    );
    HFONT old = (HFONT)SelectObject(p->row_dc, font);

    char full_line[160];
    if (time_str && *time_str) {
        snprintf(full_line, sizeof(full_line), "%s   %s", utf8, time_str);
    } else {
        volly_strlcpy(full_line, utf8, sizeof(full_line));
    }

    int wn = MultiByteToWideChar(CP_UTF8, 0, full_line, -1, NULL, 0);
    if (wn <= 1) {
        SelectObject(p->row_dc, old);
        DeleteObject(font);
        return;
    }
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wn * sizeof(wchar_t));
    if (!wbuf) {
        SelectObject(p->row_dc, old);
        DeleteObject(font);
        return;
    }
    MultiByteToWideChar(CP_UTF8, 0, full_line, -1, wbuf, wn);

    SIZE full_sz = {0, 0};
    GetTextExtentPoint32W(p->row_dc, wbuf, wn - 1, &full_sz);
    int content_w = (int)full_sz.cx;
    int max_w = w - 24;
    if (content_w > max_w) content_w = max_w;
    int base_x = 12;
    if (align_flags & DT_CENTER)      base_x = (w - content_w) / 2;
    else if (align_flags & DT_RIGHT)  base_x = w - 12 - content_w;

    SetBkMode(p->row_dc, TRANSPARENT);
    SetTextColor(p->row_dc, RGB(255, 255, 255));
    RECT rc = { 12, 0, w - 12, ht };
    DrawTextW(p->row_dc, wbuf, -1, &rc, align_flags | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);

    /* Locate matched word pixel spans & timestamp span for exact Linux glow + tinting! */
    typedef struct { int x0, x1; } Span;
    Span mspans[16];
    int  mcount = 0;
    int  time_x0 = w;

    if (time_str && *time_str) {
        int u_wn = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
        if (u_wn > 1) {
            wchar_t *uw = (wchar_t *)malloc((size_t)u_wn * sizeof(wchar_t));
            if (uw) {
                MultiByteToWideChar(CP_UTF8, 0, utf8, -1, uw, u_wn);
                SIZE usz = {0, 0};
                GetTextExtentPoint32W(p->row_dc, uw, u_wn - 1, &usz);
                time_x0 = base_x + (int)usz.cx + 4;
                free(uw);
            }
        }
    }

    bool active_q = highlight_matches && p->query[0] != '\0';
    if (active_q) {
        const char *cp = utf8;
        while (*cp && mcount < 16) {
            while (*cp && !isalnum((unsigned char)*cp) && (unsigned char)*cp < 128) cp++;
            if (!*cp) break;
            const char *ws = cp;
            while (*cp && (isalnum((unsigned char)*cp) || (unsigned char)*cp >= 128)) cp++;
            size_t wlen = (size_t)(cp - ws);
            if (single_word_matches_query(ws, wlen, p->query)) {
                int pre_bytes = (int)(ws - utf8);
                int end_bytes = (int)(cp - utf8);
                SIZE s0 = {0, 0}, s1 = {0, 0};
                if (pre_bytes > 0) {
                    int n0 = MultiByteToWideChar(CP_UTF8, 0, utf8, pre_bytes, NULL, 0);
                    wchar_t *b0 = (wchar_t *)malloc((size_t)n0 * sizeof(wchar_t));
                    if (b0) {
                        MultiByteToWideChar(CP_UTF8, 0, utf8, pre_bytes, b0, n0);
                        GetTextExtentPoint32W(p->row_dc, b0, n0, &s0);
                        free(b0);
                    }
                }
                int n1 = MultiByteToWideChar(CP_UTF8, 0, utf8, end_bytes, NULL, 0);
                wchar_t *b1 = (wchar_t *)malloc((size_t)n1 * sizeof(wchar_t));
                if (b1) {
                    MultiByteToWideChar(CP_UTF8, 0, utf8, end_bytes, b1, n1);
                    GetTextExtentPoint32W(p->row_dc, b1, n1, &s1);
                    free(b1);
                }
                mspans[mcount].x0 = base_x + (int)s0.cx;
                mspans[mcount].x1 = base_x + (int)s1.cx;
                mcount++;
            }
        }
    }

    SelectObject(p->row_dc, old);
    DeleteObject(font);
    free(wbuf);

    uint8_t ar = (uint8_t)(p->accent.r * 255.0 + 0.5);
    uint8_t ag = (uint8_t)(p->accent.g * 255.0 + 0.5);
    uint8_t ab = (uint8_t)(p->accent.b * 255.0 + 0.5);

    /* Convert GDI glyph mask into premultiplied BGRA (tinting matched words + dimming timestamp!). */
    for (int y = 0; y < ht; y++) {
        uint8_t *r = p->row_px + (size_t)y * (size_t)p->row_w * 4U;
        for (int x = 0; x < w; x++) {
            uint8_t cov = r[x * 4 + 1];
            if (cov == 0) {
                r[x * 4 + 0] = r[x * 4 + 1] = r[x * 4 + 2] = r[x * 4 + 3] = 0;
            } else {
                bool is_match = false;
                for (int m = 0; m < mcount; m++) {
                    if (x >= mspans[m].x0 && x <= mspans[m].x1) { is_match = true; break; }
                }
                float a_mult = (x >= time_x0) ? 0.50f : (active_q ? (is_match ? 1.00f : 0.74f) : 1.00f);
                uint8_t gr = is_match ? ar : tr;
                uint8_t gg = is_match ? ag : tg;
                uint8_t gb = is_match ? ab : tb;
                float a = ((float)cov / 255.0f) * alpha * a_mult;
                r[x * 4 + 0] = (uint8_t)((float)gb * a + 0.5f);
                r[x * 4 + 1] = (uint8_t)((float)gg * a + 0.5f);
                r[x * 4 + 2] = (uint8_t)((float)gr * a + 0.5f);
                r[x * 4 + 3] = (uint8_t)(a * 255.0f + 0.5f);
            }
        }
    }

    /* Paint luminous glow UNDER matched words by putting glow in row_tmp and compositing text on top! */
    if (mcount > 0) {
        memset(p->row_tmp, 0, (size_t)p->row_w * (size_t)ht * 4U);
        for (int m = 0; m < mcount; m++) {
            paint_match_glow_on_row(p->row_tmp, p->row_w, ht,
                                    (float)mspans[m].x0, (float)mspans[m].x1,
                                    (float)ht * 0.54f, (float)px_size, p->accent, alpha);
        }
        for (int y = 0; y < ht; y++) {
            uint8_t *fg = p->row_px  + (size_t)y * (size_t)p->row_w * 4U;
            uint8_t *bg = p->row_tmp + (size_t)y * (size_t)p->row_w * 4U;
            for (int x = 0; x < w; x++) {
                uint8_t *fp = fg + (size_t)x * 4U;
                uint8_t *bp = bg + (size_t)x * 4U;
                if (fp[3] > 0) blend_premul(bp, fp[0], fp[1], fp[2], fp[3]);
                fp[0] = bp[0]; fp[1] = bp[1]; fp[2] = bp[2]; fp[3] = bp[3];
            }
        }
    }

    /* Apply real separable box blur for depth-of-field farther history items! */
    if (blur_radius > 0 && blur_passes > 0) {
        blur_bgra_inplace(p->row_px, p->row_tmp, p->row_w, ht, blur_radius, blur_passes);
    }

    for (int y = 0; y < ht; y++) {
        int ty = dst_y + y;
        if (ty < 0 || ty >= p->surf_h) continue;
        const uint8_t *sr = p->row_px + (size_t)y * (size_t)p->row_w * 4U;
        uint8_t       *dr = p->pixels + (size_t)ty * (size_t)p->surf_w * 4U;
        for (int x = 0; x < w; x++) {
            int tx = dst_x + x;
            if (tx < 0 || tx >= p->surf_w) continue;
            uint8_t sa = sr[x * 4 + 3];
            if (sa == 0) continue;
            if (drop_shadow && ty + 2 < p->surf_h) {
                uint8_t sh = (uint8_t)((uint32_t)sa * 140U / 255U);
                blend_premul(p->pixels + ((size_t)(ty + 2) * (size_t)p->surf_w + (size_t)tx) * 4U, 0, 0, 0, sh);
            }
            blend_premul(dr + (size_t)tx * 4U, sr[x * 4 + 0], sr[x * 4 + 1], sr[x * 4 + 2], sa);
        }
    }
}

static void render_picker_frame(WinPicker *p, float *pill_out) {
    double ep = p->enter_spring.value;
    if (ep < 0.0) ep = 0.0;
    if (ep > 1.0) ep = 1.0;

    VollyPosition pos = p->cfg ? p->cfg->position : VOLLY_POS_BOTTOM_CENTER;
    bool above = pick_places_above(p);
    bool align_left  = (pos == VOLLY_POS_BOTTOM_LEFT  || pos == VOLLY_POS_TOP_LEFT);
    bool align_right = (pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT);

    float pill_cx = (float)p->surf_w * 0.5f;
    if (align_left)       pill_cx = PICK_PILL_W * 0.5f + 52.0f;
    else if (align_right) pill_cx = (float)p->surf_w - PICK_PILL_W * 0.5f - 52.0f;

    float edge_m  = p->cfg ? (float)p->cfg->edge_margin_px : 26.0f;
    float base_cy = above ? ((float)p->surf_h - edge_m - PICK_PILL_H * 0.5f)
                          : (edge_m + PICK_PILL_H * 0.5f);
    if (pos == VOLLY_POS_CENTER) base_cy = (float)p->surf_h - 86.0f;
    float pill_cy = base_cy + (float)((1.0 - ep) * 20.0) * (above ? 1.0f : -1.0f);

    float px0 = pill_cx - PICK_PILL_W * 0.5f;
    float py0 = pill_cy - PICK_PILL_H * 0.5f;
    if (pill_out) {
        pill_out[0] = px0; pill_out[1] = py0; pill_out[2] = PICK_PILL_W; pill_out[3] = PICK_PILL_H;
    }

    /* 1. Ambient glow + dark contrast veil (same volly_glow_render_bgra!). */
    VollyGlowParams gp;
    memset(&gp, 0, sizeof(gp));
    gp.surf_w         = (double)p->surf_w;
    gp.surf_h         = (double)p->surf_h;
    gp.pill_w         = (double)PICK_PILL_W;
    gp.pill_h         = (double)PICK_PILL_H;
    gp.pill_cx        = (double)pill_cx;
    gp.pill_cy        = (double)pill_cy;
    gp.position       = pos;
    gp.mode           = VOLLY_GLOW_RECORDING;
    gp.palette[0]     = p->palette[0];
    gp.palette[1]     = p->palette[1];
    gp.palette[2]     = p->palette[2];
    gp.glow_intensity = p->cfg ? p->cfg->glow_intensity : 1.0;
    gp.enter_progress = ep;
    gp.voice_level    = 0.18;
    gp.anim_time      = p->anim_time;
    volly_glow_render_bgra(p->glow_small, PICK_GLOW_W, PICK_GLOW_H, &gp);
    blit_glow_bilinear(p);

    /* 2. Continuous smooth readability mist behind the history list (matches Linux picker.c!). */
    float anchor_y = above ? (py0 - 24.0f - 34.0f) : (py0 + PICK_PILL_H + 24.0f);
    float dir      = above ? -1.0f : 1.0f;
    if (p->item_count > 0) {
        float mist_cy = anchor_y + dir * 48.0f + 16.0f;
        float mist_cx = pill_cx;
        if (align_left)       mist_cx = px0 + 280.0f;
        else if (align_right) mist_cx = (px0 + PICK_PILL_W) - 280.0f;
        paint_picker_list_mist(p, mist_cx, mist_cy, 410.0f, 118.0f, (float)ep);
    }

    /* 3. Depth-of-field blurred history wheel (above pill on bottom, below pill on top!). */
    UINT row_align = align_left ? DT_LEFT : (align_right ? DT_RIGHT : DT_CENTER);
    int  row_w     = 840;
    int  row_x     = (int)(pill_cx - (float)row_w * 0.5f);
    if (align_left)       row_x = (int)px0 - 12;
    else if (align_right) row_x = (int)(px0 + PICK_PILL_W) - row_w + 12;

    for (size_t i = 0; i < p->item_count; i++) p->items[i].hit_valid = false;

    for (size_t i = 0; i < p->item_count; i++) {
        double rel = (double)i - p->scroll_spring.value;
        double d   = fabs(rel);
        if (d > (double)PICK_MAX_VIS) continue;

        /* Exact Linux picker.c depth-of-field progression:
         *  d = 0 (selected): 20px semibold, 100% alpha, blur = 0 (razor sharp!)
         *  d = 1           : 17px medium,    60% alpha, 1-pass r=1 subtle soft focus
         *  d = 2           : 15px regular,   28% alpha, 2-pass r=2 depth-of-field blur
         *  d = 3+          : 14px regular,   12% alpha, 2-pass r=3 melts into background
         */
        int   px_sz   = (int)(20.0 - 2.4 * d + 0.5);
        if (px_sz < 13) px_sz = 13;
        int   wt      = (d < 0.45) ? FW_SEMIBOLD : ((d < 1.35) ? FW_MEDIUM : FW_NORMAL);
        float row_a   = (float)(exp(-d * 0.56) * ep);
        int   blur_r  = (d < 0.45) ? 0 : ((d < 1.35) ? 1 : ((d < 2.35) ? 2 : 3));
        int   blur_p  = (d < 0.45) ? 0 : ((d < 1.35) ? 1 : 2);

        float ry = anchor_y + dir * (float)(rel * (double)PICK_ROW_STEP);
        p->items[i].hit_x     = (float)row_x;
        p->items[i].hit_y     = ry;
        p->items[i].hit_w     = (float)row_w;
        p->items[i].hit_h     = 34.0f;
        p->items[i].hit_valid = true;

        draw_picker_text_row(
            p, p->items[i].preview, p->items[i].time_str,
            row_x, (int)(ry + 0.5f), row_w, 40,
            px_sz, wt, 248, 250, 253, row_a, row_align, blur_r, blur_p, (d < 0.6), true
        );
    }

    /* 4. Single sleek frosted smoked-obsidian search pill (NO nested cards!). */
    draw_frosted_search_pill(p, px0, py0, PICK_PILL_W, PICK_PILL_H, (float)ep);

    if (p->query[0]) {
        char qdisp[136];
        snprintf(qdisp, sizeof(qdisp), "%s|", p->query);
        draw_picker_text_row(p, qdisp, NULL, (int)(px0 + 8.0f), (int)py0, 268, (int)PICK_PILL_H,
                             15, FW_MEDIUM, 240, 244, 248, (float)ep, DT_LEFT, 0, 0, false, false);
    } else {
        draw_picker_text_row(p, "Search history...", NULL, (int)(px0 + 8.0f), (int)py0, 268, (int)PICK_PILL_H,
                             15, FW_NORMAL, 225, 232, 229, (float)(0.42 * ep), DT_LEFT, 0, 0, false, false);
    }

    char cnt[16];
    snprintf(cnt, sizeof(cnt), "%zu", p->item_count);
    draw_picker_text_row(p, cnt, NULL, (int)(px0 + PICK_PILL_W - 64.0f), (int)py0, 56, (int)PICK_PILL_H,
                         13, FW_MEDIUM, 225, 232, 229, (float)(0.44 * ep), DT_RIGHT, 0, 0, false, false);
}

static void present_picker(WinPicker *p) {
    float pr[4] = {0};
    render_picker_frame(p, pr);
    if (p->blur_hwnd && !p->snapshot_mode) {
        int wx = p->win_x + (int)(pr[0] + 0.5f);
        int wy = p->win_y + (int)(pr[1] + 0.5f);
        int iw = (int)(pr[2] + 0.5f), ih = (int)(pr[3] + 0.5f);
        SetWindowPos(p->blur_hwnd, p->hwnd, wx, wy, iw, ih, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        HRGN rgn = CreateRoundRectRgn(0, 0, iw + 1, ih + 1, ih, ih);
        if (rgn) SetWindowRgn(p->blur_hwnd, rgn, TRUE);
        SetWindowPos(p->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }

    HDC scr = GetDC(NULL);
    POINT pt_dst = { p->win_x, p->win_y };
    POINT pt_src = { 0, 0 };
    SIZE  sz     = { p->surf_w, p->surf_h };
    BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
    UpdateLayeredWindow(p->hwnd, scr, &pt_dst, &sz, p->mem_dc, &pt_src, 0, &bf, ULW_ALPHA);
    ReleaseDC(NULL, scr);
}

static void picker_step(WinPicker *p, int vis_delta) {
    if (p->item_count == 0) return;
    int delta = pick_places_above(p) ? -vis_delta : vis_delta;
    int nx = p->selected_idx + delta;
    if (nx < 0) nx = 0;
    if (nx >= (int)p->item_count) nx = (int)p->item_count - 1;
    p->selected_idx = nx;
}

static void picker_confirm(WinPicker *p, int idx, bool copy_only) {
    if (idx < 0 || (size_t)idx >= p->item_count) return;
    free(p->selected_text);
    p->selected_text = volly_strdup(p->items[idx].entry->text);
    p->copy_only     = copy_only;
    p->done          = true;
}

static LRESULT CALLBACK picker_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinPicker *p = (WinPicker *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (!p) return DefWindowProcW(hwnd, msg, wp, lp);

    switch (msg) {
        case WM_TIMER:
            if (wp == PICK_TIMER_ID) {
                int64_t now = volly_time_monotonic_us();
                double dt = (double)(now - p->last_tick_us) / 1000000.0;
                if (dt < 0.001) dt = 0.001;
                if (dt > 0.05)  dt = 0.05;
                p->last_tick_us = now;
                p->anim_time += dt;
                volly_spring_step(&p->enter_spring,  1.0, dt);
                volly_spring_step(&p->scroll_spring, (double)p->selected_idx, dt);
                present_picker(p);
            }
            return 0;

        case WM_KEYDOWN: {
            bool ctrl  = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            bool shift = (GetKeyState(VK_SHIFT)   & 0x8000) != 0;
            if (wp == VK_ESCAPE) {
                p->done = true;
            } else if (wp == VK_UP || (ctrl && (wp == 'P' || wp == 'K'))) {
                picker_step(p, -1);
            } else if (wp == VK_DOWN || (ctrl && (wp == 'N' || wp == 'J'))) {
                picker_step(p, +1);
            } else if (wp == VK_RETURN) {
                picker_confirm(p, p->selected_idx, shift);
            } else if (ctrl && wp == 'C') {
                picker_confirm(p, p->selected_idx, true);
            } else if (wp == VK_BACK) {
                size_t l = strlen(p->query);
                if (l > 0) {
                    p->query[l - 1] = '\0';
                    picker_rebuild_filtered(p);
                }
            }
            return 0;
        }

        case WM_CHAR:
            if (wp >= 32 && wp < 127) {
                size_t l = strlen(p->query);
                if (l + 1 < sizeof(p->query)) {
                    p->query[l]     = (char)wp;
                    p->query[l + 1] = '\0';
                    picker_rebuild_filtered(p);
                }
            }
            return 0;

        case WM_MOUSEWHEEL: {
            short dz = GET_WHEEL_DELTA_WPARAM(wp);
            if (dz > 0)      picker_step(p, -1);
            else if (dz < 0) picker_step(p, +1);
            return 0;
        }

        case WM_LBUTTONDOWN: {
            int mx = (int)(short)LOWORD(lp);
            int my = (int)(short)HIWORD(lp);
            for (size_t i = 0; i < p->item_count; i++) {
                WinPickItem *it = &p->items[i];
                if (!it->hit_valid) continue;
                if ((float)mx >= it->hit_x && (float)mx <= it->hit_x + it->hit_w &&
                    (float)my >= it->hit_y && (float)my <= it->hit_y + it->hit_h) {
                    picker_confirm(p, (int)i, false);
                    return 0;
                }
            }
            return 0;
        }

        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE && !p->snapshot_mode) {
                p->done = true;
            }
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static bool picker_init_resources(
    WinPicker *p, HINSTANCE hinst, const VollyConfig *cfg,
    const char *active_lang, const VollyVec *entries, bool snapshot_mode
) {
    memset(p, 0, sizeof(*p));
    p->cfg           = cfg;
    p->entries       = entries;
    p->snapshot_mode = snapshot_mode;
    resolve_picker_palette(cfg, active_lang, p->palette);
    p->accent = (VollyGlowRgb){
        p->palette[2].r * 0.72 + 0.28,
        p->palette[2].g * 0.72 + 0.28,
        p->palette[2].b * 0.72 + 0.28,
    };

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int mw = wa.right - wa.left, mh = wa.bottom - wa.top;
    if (mw < 640) mw = PICK_SURF_W;
    if (mh < 400) mh = 900;
    p->surf_w = (mw < PICK_SURF_W) ? mw : PICK_SURF_W;
    p->surf_h = PICK_SURF_H;

    VollyPosition pos = cfg ? cfg->position : VOLLY_POS_BOTTOM_CENTER;
    if (pos == VOLLY_POS_BOTTOM_LEFT || pos == VOLLY_POS_TOP_LEFT) p->win_x = wa.left;
    else if (pos == VOLLY_POS_BOTTOM_RIGHT || pos == VOLLY_POS_TOP_RIGHT) p->win_x = wa.right - p->surf_w;
    else p->win_x = wa.left + (mw - p->surf_w) / 2;

    if (pos == VOLLY_POS_TOP_CENTER || pos == VOLLY_POS_TOP_LEFT || pos == VOLLY_POS_TOP_RIGHT) p->win_y = wa.top;
    else if (pos == VOLLY_POS_CENTER) p->win_y = wa.top + (mh - p->surf_h) / 2;
    else p->win_y = wa.bottom - p->surf_h;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = picker_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyWinPickerClass";
    RegisterClassExW(&wc);

    DWORD ex = WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW;
    p->hwnd = CreateWindowExW(ex, L"VollyWinPickerClass", L"Volly History",
                              WS_POPUP, p->win_x, p->win_y, p->surf_w, p->surf_h,
                              NULL, NULL, hinst, NULL);
    if (!p->hwnd) return false;
    SetWindowLongPtrW(p->hwnd, GWLP_USERDATA, (LONG_PTR)p);

    if (!snapshot_mode) {
        WNDCLASSEXW bwc;
        memset(&bwc, 0, sizeof(bwc));
        bwc.cbSize        = sizeof(bwc);
        bwc.lpfnWndProc   = DefWindowProcW;
        bwc.hInstance     = hinst;
        bwc.lpszClassName = L"VollyPickerAcrylicClass";
        RegisterClassExW(&bwc);
        p->blur_hwnd = CreateWindowExW(WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                       L"VollyPickerAcrylicClass", L"", WS_POPUP,
                                       p->win_x, p->win_y, (int)PICK_PILL_W, (int)PICK_PILL_H,
                                       NULL, NULL, hinst, NULL);
        if (p->blur_hwnd) volly_win_enable_acrylic_blur(p->blur_hwnd, 0x7014100CU);
    }

    HDC scr = GetDC(NULL);
    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth       = p->surf_w;
    bmi.bmiHeader.biHeight      = -p->surf_h;
    bmi.bmiHeader.biPlanes      = 1;
    bmi.bmiHeader.biBitCount    = 32;
    bmi.bmiHeader.biCompression = BI_RGB;
    p->mem_dc = CreateCompatibleDC(scr);
    void *bits = NULL;
    p->dib = CreateDIBSection(scr, &bmi, DIB_RGB_COLORS, &bits, NULL, 0);

    p->row_w = 860;
    p->row_h = 56;
    BITMAPINFO rbmi;
    memset(&rbmi, 0, sizeof(rbmi));
    rbmi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    rbmi.bmiHeader.biWidth       = p->row_w;
    rbmi.bmiHeader.biHeight      = -p->row_h;
    rbmi.bmiHeader.biPlanes      = 1;
    rbmi.bmiHeader.biBitCount    = 32;
    rbmi.bmiHeader.biCompression = BI_RGB;
    p->row_dc = CreateCompatibleDC(scr);
    void *rbits = NULL;
    p->row_dib = CreateDIBSection(scr, &rbmi, DIB_RGB_COLORS, &rbits, NULL, 0);
    ReleaseDC(NULL, scr);

    p->row_tmp = (uint8_t *)calloc((size_t)p->row_w * (size_t)p->row_h * 4U, 1);
    if (!p->dib || !bits || !p->row_dib || !rbits || !p->row_tmp) return false;
    p->old_bmp = (HBITMAP)SelectObject(p->mem_dc, p->dib);
    p->pixels  = (uint8_t *)bits;
    p->row_old = (HBITMAP)SelectObject(p->row_dc, p->row_dib);
    p->row_px  = (uint8_t *)rbits;

    volly_spring_init(&p->enter_spring,  0.0, 220.0, 31.0);
    volly_spring_init(&p->scroll_spring, 0.0, 250.0, 33.0);
    picker_rebuild_filtered(p);
    return true;
}

static void picker_free_resources(WinPicker *p) {
    if (p->blur_hwnd) DestroyWindow(p->blur_hwnd);
    if (p->hwnd) {
        KillTimer(p->hwnd, PICK_TIMER_ID);
        DestroyWindow(p->hwnd);
    }
    if (p->mem_dc) {
        if (p->old_bmp) SelectObject(p->mem_dc, p->old_bmp);
        DeleteDC(p->mem_dc);
    }
    if (p->dib) DeleteObject(p->dib);
    if (p->row_dc) {
        if (p->row_old) SelectObject(p->row_dc, p->row_old);
        DeleteDC(p->row_dc);
    }
    if (p->row_dib) DeleteObject(p->row_dib);
    free(p->row_tmp);
}

char *volly_win_picker_select(
    HINSTANCE          hinst,
    const VollyConfig *cfg,
    const char        *active_lang,
    const VollyVec    *entries,
    bool              *copy_only_out
) {
    if (copy_only_out) *copy_only_out = false;
    if (!entries || entries->len == 0) return NULL;

    HWND prev_fg = GetForegroundWindow();
    WinPicker *p = (WinPicker *)calloc(1, sizeof(WinPicker));
    if (!p) return NULL;
    if (!picker_init_resources(p, hinst, cfg, active_lang, entries, false)) {
        picker_free_resources(p);
        free(p);
        return NULL;
    }

    p->last_tick_us = volly_time_monotonic_us();
    ShowWindow(p->hwnd, SW_SHOW);
    SetForegroundWindow(p->hwnd);
    SetFocus(p->hwnd);
    SetTimer(p->hwnd, PICK_TIMER_ID, PICK_FRAME_MS, NULL);
    present_picker(p);

    MSG msg;
    while (!p->done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    char *out = p->selected_text;
    if (copy_only_out) *copy_only_out = p->copy_only;
    picker_free_resources(p);
    free(p);

    /* Restore focus cleanly to the user's previous app before SendInput pastes! */
    if (prev_fg && IsWindow(prev_fg)) {
        SetForegroundWindow(prev_fg);
        Sleep(70);
    }
    return out;
}

bool volly_win_picker_render_snapshot_bmp(
    HINSTANCE          hinst,
    const VollyConfig *cfg,
    const char        *active_lang,
    const VollyVec    *entries,
    const char        *query,
    const char        *bmp_path
) {
    if (!bmp_path) return false;
    WinPicker *p = (WinPicker *)calloc(1, sizeof(WinPicker));
    if (!p) return false;
    if (!picker_init_resources(p, hinst, cfg, active_lang, entries, true)) {
        picker_free_resources(p);
        free(p);
        return false;
    }
    if (query && *query) {
        volly_strlcpy(p->query, query, sizeof(p->query));
        picker_rebuild_filtered(p);
    }
    p->enter_spring.value  = 1.0;
    p->scroll_spring.value = 0.0;
    p->anim_time           = 1.2;

    float pr[4] = {0};
    render_picker_frame(p, pr);

    FILE *fp = fopen(bmp_path, "wb");
    if (!fp) {
        picker_free_resources(p);
        free(p);
        return false;
    }

    uint32_t row_bytes = (uint32_t)p->surf_w * 3U;
    uint32_t pad       = (4U - (row_bytes % 4U)) % 4U;
    uint32_t img_size  = (row_bytes + pad) * (uint32_t)p->surf_h;

    BITMAPFILEHEADER fh;
    memset(&fh, 0, sizeof(fh));
    fh.bfType    = 0x4D42;
    fh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    fh.bfSize    = fh.bfOffBits + img_size;

    BITMAPINFOHEADER ih;
    memset(&ih, 0, sizeof(ih));
    ih.biSize        = sizeof(ih);
    ih.biWidth       = p->surf_w;
    ih.biHeight      = p->surf_h;
    ih.biPlanes      = 1;
    ih.biBitCount    = 24;
    ih.biCompression = BI_RGB;
    ih.biSizeImage   = img_size;

    fwrite(&fh, sizeof(fh), 1, fp);
    fwrite(&ih, sizeof(ih), 1, fp);

    float pcx = pr[0] + pr[2] * 0.5f, pcy = pr[1] + pr[3] * 0.5f;
    float phr = pr[3] * 0.5f, phx = pr[2] * 0.5f - phr, phy = 0.0f;

    uint8_t *row_out = (uint8_t *)calloc(1, row_bytes + pad);
    if (row_out) {
        for (int y = p->surf_h - 1; y >= 0; y--) {
            const uint8_t *src = p->pixels + (size_t)y * (size_t)p->surf_w * 4U;
            for (int x = 0; x < p->surf_w; x++) {
                float bg_r = (x < p->surf_w / 2) ? 14.0f : 17.0f;
                float bg_g = (x < p->surf_w / 2) ? 26.0f : 22.0f;
                float bg_b = (x < p->surf_w / 2) ? 25.0f : 28.0f;
                if (abs(x - p->surf_w / 2) < 2) { bg_r += 14.0f; bg_g += 24.0f; bg_b += 24.0f; }
                if (x < p->surf_w / 2 && (abs(y - (p->surf_h - 76)) <= 1 || abs(y - (p->surf_h - 116)) <= 1)) {
                    bg_r = 165.0f; bg_g = 175.0f; bg_b = 178.0f;
                }
                float dp = sdf_rrect((float)x + 0.5f, (float)y + 0.5f, pcx, pcy, phx, phy, phr);
                if (dp < 0.0f) {
                    bg_r = 22.0f + (float)(p->palette[0].r * 14.0);
                    bg_g = 28.0f + (float)(p->palette[1].g * 14.0);
                    bg_b = 32.0f + (float)(p->palette[2].b * 18.0);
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
    picker_free_resources(p);
    free(p);
    return true;
}
