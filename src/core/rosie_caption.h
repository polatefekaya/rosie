/* Pure C17 Zero-Allocation Kinetic Word-Spring & Waterfall Caption Engine (`RosieCaptionEngine`).
 *
 * ZERO GLib / ZERO GTK / ZERO Cairo / ZERO heap allocations (`malloc`/`free`) on the hot 144 Hz path!
 * Designed with real-time DSP ring/pool discipline so every platform renderer (Linux GTK4/Cairo,
 * Windows Direct2D/DWrite, macOS CoreGraphics, headless tests) shares the exact same:
 *   - Fixed inline word pool (192 words) & fixed inline line-wrap table (24 lines)
 *   - Overdamped spring physics (`alpha`, `y_off`, `pop`, `x_pos`, `y_pos`, billowing mist)
 *   - Zero-alloc in-place UTF-8 word tokenizer with LCP preservation & in-place trailing extension
 *   - Built-in paced word-waterfall (decouples 100 tok/s GPU bursts into silky 1-2 word/frame pops)
 */
#ifndef ROSIE_CORE_CAPTION_H
#define ROSIE_CORE_CAPTION_H

#include "core/rosie_physics.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CAP_POOL_WORDS 192u
#define ROSIE_CAP_MAX_LINES  24u
#define ROSIE_CAP_WORD_BYTES 64u
#define ROSIE_CAP_TEXT_CAP   1024u

typedef enum {
    ROSIE_CAP_HIDDEN = 0,
    ROSIE_CAP_KINETIC,
    ROSIE_CAP_SETTLING,
    ROSIE_CAP_STREAMING,
} RosieCaptionMode;

typedef enum {
    ROSIE_CAP_ALIGN_CENTER = 0,
    ROSIE_CAP_ALIGN_LEFT,
    ROSIE_CAP_ALIGN_RIGHT,
} RosieCaptionAlign;

typedef struct {
    const char *text;
    float       u_start;
    float       u_peak;
    float       u_end;
} RosieCaptionWordIn;

typedef struct {
    char        text[ROSIE_CAP_WORD_BYTES];
    char        norm[ROSIE_CAP_WORD_BYTES];
    float       u_start;
    float       u_peak;
    float       u_end;

    /* Per-word overdamped springs (zero overshoot, zero bounce) */
    RosieSpring alpha;
    RosieSpring y_off;
    RosieSpring pop;
    RosieSpring x_pos;
    RosieSpring y_pos;
    bool        pos_init;

    /* Renderer-supplied glyph metrics + generation tag for O(1) zero-alloc cache validation */
    double      width;
    double      height;
    double      baseline;
    uint32_t    content_gen;
    bool        dirty;
} RosieCapWord;

typedef struct {
    size_t start;
    size_t end;
    double width;
    double ascent;
    double descent;
} RosieCapLine;

typedef struct {
    RosieCapWord     words[ROSIE_CAP_POOL_WORDS];
    size_t           word_count;

    RosieCapLine     lines[ROSIE_CAP_MAX_LINES];
    size_t           line_count;
    size_t           first_line;

    size_t           max_words;
    size_t           max_lines;
    RosieCaptionMode mode;

    RosieSpring      mode_alpha;
    RosieSpring      mist_cx;
    RosieSpring      mist_cy;
    RosieSpring      mist_w;
    RosieSpring      mist_h;
    bool             mist_init;

    double           last_dt;
    double           last_top_y;
    double           last_total_h;
    bool             has_bounds;
    uint32_t         next_gen;

    /* Zero-alloc paced word-waterfall state (Chat & long LLM streams) */
    char             wf_target[ROSIE_CAP_TEXT_CAP];
    size_t           wf_shown_len;
    double           wf_word_budget;
    bool             wf_streaming;
} RosieCaptionEngine;

/* Initialize engine with compact dictation defaults (28 words, 3 lines). Zero allocations. */
void rosie_caption_init(RosieCaptionEngine *eng);

/* Clear active words, waterfall target, and bounds immediately. Zero allocations. */
void rosie_caption_clear(RosieCaptionEngine *eng);

/* Configure maximum retained words (<= ROSIE_CAP_POOL_WORDS) and visible lines (<= ROSIE_CAP_MAX_LINES). */
void rosie_caption_set_limits(RosieCaptionEngine *eng, size_t max_words, size_t max_lines);

/* Change visual mode without clearing existing words (e.g. KINETIC -> SETTLING). */
void rosie_caption_set_mode(RosieCaptionEngine *eng, RosieCaptionMode mode);

/* Mark all retained word slots dirty so the platform renderer re-measures/re-rasterizes them. */
void rosie_caption_mark_all_dirty(RosieCaptionEngine *eng);

/* True when at least one word is active and mode is not HIDDEN. */
bool rosie_caption_has_text(const RosieCaptionEngine *eng);

/* Update kinetic live-preview words (preserves surviving prefix & scrolled word springs!). */
void rosie_caption_set_kinetic(RosieCaptionEngine       *eng,
                               const RosieCaptionWordIn *words,
                               size_t                    count,
                               bool                      style_changed);

/* Zero-alloc in-place plain UTF-8 update (preserves LCP & updates trailing word in-place!). */
void rosie_caption_set_plain(RosieCaptionEngine *eng,
                             const char         *utf8_text,
                             RosieCaptionMode    mode);

/* Feed streamed or final target text into the built-in paced word-waterfall (zero allocations).
 * While `streaming` is true, holds back any incomplete trailing subword until whitespace arrives. */
void rosie_caption_waterfall_set(RosieCaptionEngine *eng,
                                 const char         *utf8_text,
                                 bool                streaming);

/* Release 1-2 complete words per VSync tick from `wf_target` into the word pool (zero allocations).
 * Returns true if new words were revealed on this tick. */
bool rosie_caption_waterfall_step(RosieCaptionEngine *eng, double dt);

/* Advance mode_alpha and all per-word alpha/y_off/pop springs by `dt` seconds. */
void rosie_caption_step(RosieCaptionEngine *eng, double dt);

/* Pure-C17 greedy line wrap + mist & x/y word-glide spring solver (zero allocations).
 * Caller must populate `w->width`, `w->height`, `w->baseline` for every dirty word first. */
void rosie_caption_layout(RosieCaptionEngine *eng,
                          double              anchor_x,
                          double              anchor_y,
                          double              max_width,
                          double              word_space,
                          double              line_gap,
                          double              anchor_gap,
                          bool                place_above,
                          RosieCaptionAlign   align);

/* Read the vertical bounding box computed by the most recent `rosie_caption_layout()` pass. */
bool rosie_caption_get_bounds(const RosieCaptionEngine *eng,
                              double                   *top_y_out,
                              double                   *height_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CAPTION_H */
