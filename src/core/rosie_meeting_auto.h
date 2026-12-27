/* Pure C17 Autonomous Meeting Intelligence Core (`src/core/rosie_meeting_auto.{h,c}`).
 *
 * ZERO GLib, ZERO GTK, ZERO Wayland, ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Provides zero-button, background autonomous meeting intelligence:
 *   1. RosieSlideWatcher  : Perceptual 8x8 dHash + 16x16 luma-grid slide-change detector with
 *                           settle-frame motion rejection (never fires on scrolling or video playback!)
 *                           and cooldown/cap gating so static slides/code/diagrams auto-bookmark.
 *   2. RosieMomentWatcher : Multilingual (EN/TR) high-signal key-moment detector (decisions,
 *                           deadlines, blockers, concrete metrics) with dedupe cooldown.
 */
#ifndef ROSIE_CORE_MEETING_AUTO_H
#define ROSIE_CORE_MEETING_AUTO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SLIDE_GRID_W 16
#define ROSIE_SLIDE_GRID_H 16
#define ROSIE_SLIDE_GRID_N (ROSIE_SLIDE_GRID_W * ROSIE_SLIDE_GRID_H)

typedef struct {
    bool     has_baseline;
    uint64_t base_dhash;
    uint8_t  base_grid[ROSIE_SLIDE_GRID_N];

    bool     has_pending;
    uint64_t pend_dhash;
    uint8_t  pend_grid[ROSIE_SLIDE_GRID_N];
    int      settle_hits;

    int64_t  last_fire_ms;
    int      auto_count;
    int      max_auto_slides;   /* Hard cap per meeting (default 12) */
    int64_t  cooldown_ms;       /* Min gap between auto-slides (default 25000 ms) */
} RosieSlideWatcher;

void rosie_slide_watcher_init(RosieSlideWatcher *w);
void rosie_slide_watcher_reset(RosieSlideWatcher *w);

/* Notify watcher that the user manually triggered a bookmark (resets cooldown + baseline cleanly). */
void rosie_slide_watcher_note_manual(RosieSlideWatcher *w, int64_t now_ms);

/* Compute a fast, 100% portable 64-bit dHash + 16x16 luma grid from RGB (stride=3) or RGBA (stride=4) pixels. */
bool rosie_slide_fingerprint_pixels(const uint8_t *pixels,
                                    int            width,
                                    int            height,
                                    int            channels,
                                    uint64_t      *dhash_out,
                                    uint8_t        grid_out[ROSIE_SLIDE_GRID_N]);

/* Feed a new screen frame (RGB or RGBA) at `now_ms`.
 * Returns true ONLY when:
 *   1. Visual content changed significantly from the last captured slide (dHash >= 14/64 & block_diff >= 22%)
 *   2. The new frame stayed settled across 2 consecutive probes (rejects videos/scrolling/animations!)
 *   3. Cooldown (`>= 25s`) and per-meeting cap (`<= 12`) are respected. */
bool rosie_slide_watcher_feed(RosieSlideWatcher *w,
                              const uint8_t     *pixels,
                              int                width,
                              int                height,
                              int                channels,
                              int64_t            now_ms);

/* ---------- Autonomous Key-Moment Highlighter ---------- */
typedef enum {
    ROSIE_MOMENT_NONE = 0,
    ROSIE_MOMENT_DECISION,
    ROSIE_MOMENT_DEADLINE,
    ROSIE_MOMENT_ACTION,
    ROSIE_MOMENT_BLOCKER
} RosieMomentKind;

typedef struct {
    int64_t last_moment_ms;
    int64_t cooldown_ms;      /* Default 12000 ms */
    int     total_moments;
    int     max_moments;      /* Default 30 per meeting */
    char    last_sig[64];     /* Prefix dedupe guard */
} RosieMomentWatcher;

void rosie_moment_watcher_init(RosieMomentWatcher *mw);

/* Inspect a newly transcribed segment; returns ROSIE_MOMENT_* (>0) and formats a crisp
 * timestamp-free badge/summary into `label_out` if it is a genuine high-signal moment. */
RosieMomentKind rosie_moment_watcher_eval(RosieMomentWatcher *mw,
                                          int64_t             offset_ms,
                                          const char         *speaker,
                                          const char         *text,
                                          char               *label_out,
                                          size_t              label_cap);

const char *rosie_moment_kind_name(RosieMomentKind kind);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEETING_AUTO_H */
