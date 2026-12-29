/* Pure C17 Autonomous Meeting Intelligence Core (`src/core/rosie_meeting_auto.{h,c}`). */
#include "rosie_meeting_auto.h"

#include "rosie_base.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int popcount64(uint64_t x) {
    int c = 0;
    while (x) { x &= (x - 1u); c++; }
    return c;
}

static float grid_change_fraction(const uint8_t a[ROSIE_SLIDE_GRID_N],
                                  const uint8_t b[ROSIE_SLIDE_GRID_N],
                                  int luma_delta_thresh) {
    int changed = 0;
    for (int i = 0; i < ROSIE_SLIDE_GRID_N; i++) {
        int d = (int)a[i] - (int)b[i];
        if (d < 0) d = -d;
        if (d >= luma_delta_thresh) changed++;
    }
    return (float)changed / (float)ROSIE_SLIDE_GRID_N;
}

void rosie_slide_watcher_init(RosieSlideWatcher *w) {
    if (!w) return;
    memset(w, 0, sizeof(*w));
    w->last_fire_ms    = -1000000;
    w->max_auto_slides = 48;
    w->cooldown_ms     = 25000;
}

void rosie_slide_watcher_reset(RosieSlideWatcher *w) {
    rosie_slide_watcher_init(w);
}

void rosie_slide_watcher_note_manual(RosieSlideWatcher *w, int64_t now_ms) {
    if (!w) return;
    w->last_fire_ms = now_ms;
    w->has_pending  = false;
    w->settle_hits  = 0;
}

bool rosie_slide_fingerprint_pixels(const uint8_t *pixels,
                                    int            width,
                                    int            height,
                                    int            channels,
                                    uint64_t      *dhash_out,
                                    uint8_t        grid_out[ROSIE_SLIDE_GRID_N]) {
    if (!pixels || width < 16 || height < 16 || (channels != 3 && channels != 4)) return false;

    /* 1. Compute 16x16 mean luma grid via fast box subsampling (4 samples per cell -> <0.1 ms!) */
    uint8_t local_grid[ROSIE_SLIDE_GRID_N];
    uint8_t *g = grid_out ? grid_out : local_grid;

    for (int gy = 0; gy < ROSIE_SLIDE_GRID_H; gy++) {
        int y0 = (gy * height) / ROSIE_SLIDE_GRID_H;
        int y1 = ((gy + 1) * height) / ROSIE_SLIDE_GRID_H;
        int ym0 = y0 + (y1 - y0) / 3;
        int ym1 = y0 + ((y1 - y0) * 2) / 3;
        if (ym0 >= height) ym0 = height - 1;
        if (ym1 >= height) ym1 = height - 1;

        for (int gx = 0; gx < ROSIE_SLIDE_GRID_W; gx++) {
            int x0 = (gx * width) / ROSIE_SLIDE_GRID_W;
            int x1 = ((gx + 1) * width) / ROSIE_SLIDE_GRID_W;
            int xm0 = x0 + (x1 - x0) / 3;
            int xm1 = x0 + ((x1 - x0) * 2) / 3;
            if (xm0 >= width) xm0 = width - 1;
            if (xm1 >= width) xm1 = width - 1;

            int ys[2] = { ym0, ym1 };
            int xs[2] = { xm0, xm1 };
            int acc = 0;
            for (int sy = 0; sy < 2; sy++) {
                const uint8_t *row = pixels + (size_t)ys[sy] * (size_t)width * (size_t)channels;
                for (int sx = 0; sx < 2; sx++) {
                    const uint8_t *px = row + (size_t)xs[sx] * (size_t)channels;
                    /* BT.601 integer luma */
                    acc += (77 * (int)px[0] + 150 * (int)px[1] + 29 * (int)px[2]) >> 8;
                }
            }
            g[gy * ROSIE_SLIDE_GRID_W + gx] = (uint8_t)(acc >> 2);
        }
    }

    /* 2. Compute 8x8 horizontal perceptual dHash (9x8 downsampled from the 16x16 grid!) */
    if (dhash_out) {
        uint8_t small[8][9];
        for (int r = 0; r < 8; r++) {
            int gy0 = r * 2;
            int gy1 = gy0 + 1;
            for (int c = 0; c < 9; c++) {
                int gx = (c * (ROSIE_SLIDE_GRID_W - 1)) / 8;
                small[r][c] = (uint8_t)(((int)g[gy0 * ROSIE_SLIDE_GRID_W + gx] +
                                         (int)g[gy1 * ROSIE_SLIDE_GRID_W + gx]) >> 1);
            }
        }
        uint64_t h = 0u;
        int bit = 0;
        for (int r = 0; r < 8; r++) {
            for (int c = 0; c < 8; c++, bit++) {
                if (small[r][c] > small[r][c + 1]) h |= (1ULL << bit);
            }
        }
        *dhash_out = h;
    }
    return true;
}

bool rosie_slide_watcher_feed(RosieSlideWatcher *w,
                              const uint8_t     *pixels,
                              int                width,
                              int                height,
                              int                channels,
                              int64_t            now_ms) {
    if (!w || !pixels) return false;
    uint64_t dh = 0u;
    uint8_t grid[ROSIE_SLIDE_GRID_N];
    if (!rosie_slide_fingerprint_pixels(pixels, width, height, channels, &dh, grid)) return false;

    /* First frame establishes initial screen baseline without firing a spurious bookmark at t=0 */
    if (!w->has_baseline) {
        w->has_baseline = true;
        w->base_dhash   = dh;
        memcpy(w->base_grid, grid, sizeof(grid));
        return false;
    }

    if (w->auto_count >= w->max_auto_slides) return false;

    /* Check if this frame is genuinely different from the last baseline slide */
    int   base_hd   = popcount64(dh ^ w->base_dhash);
    float base_frac = grid_change_fraction(grid, w->base_grid, 18);
    bool  changed   = (base_hd >= 12 && base_frac >= 0.22f) || (base_frac >= 0.36f);

    if (!changed) {
        w->has_pending = false;
        w->settle_hits = 0;
        return false;
    }

    /* Motion / video / scroll rejection: require frame to settle across 2 consecutive probes! */
    if (!w->has_pending) {
        w->has_pending = true;
        w->pend_dhash  = dh;
        memcpy(w->pend_grid, grid, sizeof(grid));
        w->settle_hits = 1;
        return false;
    }

    int   pend_hd   = popcount64(dh ^ w->pend_dhash);
    float pend_frac = grid_change_fraction(grid, w->pend_grid, 14);
    bool  settled   = (pend_hd <= 5 && pend_frac <= 0.08f);

    if (!settled) {
        /* Still scrolling or playing video — update candidate and wait for stillness */
        w->pend_dhash  = dh;
        memcpy(w->pend_grid, grid, sizeof(grid));
        w->settle_hits = 1;
        return false;
    }

    w->settle_hits++;
    if (w->settle_hits < 2) return false;

    /* Respect cooldown between auto-captures */
    if (now_ms - w->last_fire_ms < w->cooldown_ms) {
        /* Still update baseline once settled so we don't fire stale diffs later */
        return false;
    }

    /* Promote settled new slide to baseline and fire autonomous capture! */
    w->base_dhash   = dh;
    memcpy(w->base_grid, grid, sizeof(grid));
    w->has_pending  = false;
    w->settle_hits  = 0;
    w->last_fire_ms = now_ms;
    w->auto_count++;
    return true;
}

/* =========================================================================
 * Autonomous Key-Moment Highlighter (EN + TR, zero-LLM deterministic speed)
 * ========================================================================= */

void rosie_moment_watcher_init(RosieMomentWatcher *mw) {
    if (!mw) return;
    memset(mw, 0, sizeof(*mw));
    mw->last_moment_ms = -1000000;
    mw->cooldown_ms    = 12000;
    mw->max_moments    = 30;
}

const char *rosie_moment_kind_name(RosieMomentKind kind) {
    switch (kind) {
        case ROSIE_MOMENT_DECISION: return "Decision";
        case ROSIE_MOMENT_DEADLINE: return "Deadline";
        case ROSIE_MOMENT_ACTION:   return "Action";
        case ROSIE_MOMENT_BLOCKER:  return "Blocker";
        case ROSIE_MOMENT_NONE:
        default:                    return "None";
    }
}

static bool contains_any(const char *hay, const char *const *needles, size_t n) {
    for (size_t i = 0u; i < n; i++) {
        if (strstr(hay, needles[i]) != NULL) return true;
    }
    return false;
}

RosieMomentKind rosie_moment_watcher_eval(RosieMomentWatcher *mw,
                                          int64_t             offset_ms,
                                          const char         *speaker,
                                          const char         *text,
                                          char               *label_out,
                                          size_t              label_cap) {
    if (label_out && label_cap > 0u) label_out[0] = '\0';
    if (!mw || !text || strlen(text) < 18u) return ROSIE_MOMENT_NONE;
    if (mw->total_moments >= mw->max_moments) return ROSIE_MOMENT_NONE;
    if (offset_ms - mw->last_moment_ms < mw->cooldown_ms) return ROSIE_MOMENT_NONE;

    char *low = rosie_utf8_tolower(text);
    if (!low) return ROSIE_MOMENT_NONE;

    static const char *const k_blocker[] = {
        "blocker", "blocked by", "critical bug", "cannot ship", "can't ship",
        "broken in prod", "outage", "regression", "engel", "kritik hata", "çöküyor"
    };
    static const char *const k_deadline[] = {
        "deadline", "by friday", "by monday", "by tuesday", "by wednesday", "by thursday",
        "by tomorrow", "by noon", "by end of day", "eod", "due on", "target friday",
        "thursday midnight", "teslim", "cuma gününe", "yarına kadar", "son tarih"
    };
    static const char *const k_decision[] = {
        "we decided", "agreed to", "let us lock", "let's lock", "let's ship", "let us ship",
        "approved the", "confirmed the", "finalized the", "we will go with", "we'll go with",
        "karar verdik", "onayladık", "kesinleştirdik"
    };
    static const char *const k_action[] = {
        "i will ", "i'll ", "action item", "follow up", "i can handle", "i'll handle",
        "i will prepare", "i will finish", "i will verify", "i will send",
        "yapacağım", "hallederim", "hazırlayacağım", "göndereceğim"
    };

    RosieMomentKind kind = ROSIE_MOMENT_NONE;
    if (contains_any(low, k_blocker, ROSIE_ARRAY_LEN(k_blocker)))       kind = ROSIE_MOMENT_BLOCKER;
    else if (contains_any(low, k_deadline, ROSIE_ARRAY_LEN(k_deadline))) kind = ROSIE_MOMENT_DEADLINE;
    else if (contains_any(low, k_decision, ROSIE_ARRAY_LEN(k_decision))) kind = ROSIE_MOMENT_DECISION;
    else if (contains_any(low, k_action, ROSIE_ARRAY_LEN(k_action)))     kind = ROSIE_MOMENT_ACTION;

    free(low);
    if (kind == ROSIE_MOMENT_NONE) return ROSIE_MOMENT_NONE;

    /* Prefix dedupe guard so repeated re-transcriptions never fire twice */
    char sig[64];
    rosie_strlcpy(sig, text, sizeof(sig));
    rosie_utf8_truncate_inplace(sig, sizeof(sig) - 1u);
    if (mw->last_sig[0] && strcmp(mw->last_sig, sig) == 0) return ROSIE_MOMENT_NONE;

    mw->last_moment_ms = offset_ms;
    mw->total_moments++;
    rosie_strlcpy(mw->last_sig, sig, sizeof(mw->last_sig));

    if (label_out && label_cap > 0u) {
        char snippet[192];
        size_t tlen = strlen(text);
        rosie_strlcpy(snippet, text, sizeof(snippet));
        size_t kept = rosie_utf8_truncate_inplace(snippet, 180u);
        bool trimmed = (kept < tlen);
        snprintf(label_out, label_cap, "★ %s (%s): %s%s",
                 rosie_moment_kind_name(kind),
                 (speaker && *speaker) ? speaker : "Speaker",
                 snippet,
                 trimmed ? "…" : "");
        rosie_utf8_truncate_inplace(label_out, label_cap - 1u);
    }
    return kind;
}
