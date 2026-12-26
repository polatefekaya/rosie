/* 60 FPS PangoCairo Spring-Animated Kinetic Caption Engine for rosie.
 *
 * Pure rendering + animation module (zero GTK widget dependencies):
 *  - Animates each incoming word with damped springs (fade-in, upward rise, scale pop,
 *    and smooth horizontal/vertical glide when wrapping or centering).
 *  - Renders dramatic volume-expressive typography (12px whisper -> 19px normal -> 38px YELL)
 *    aligned cleanly on a shared typographic baseline with an ultra-soft readability shadow.
 *  - Smoothly transitions between live kinetic captions, settling, and token-by-token LLM stream.
 */
#ifndef ROSIE_CAPTION_H
#define ROSIE_CAPTION_H

#include "config.h"

#include <cairo.h>
#include <stdbool.h>
#include <stddef.h>

typedef enum {
    VOX_CAP_HIDDEN = 0,
    VOX_CAP_KINETIC,   /* Live preview while speaking: dramatic volume-expressive scale */
    VOX_CAP_SETTLING,  /* Holding preview smoothly while final ASR finishes */
    VOX_CAP_STREAMING, /* Token-by-token polished LLM output: crisp uniform typography */
} VoxCaptionMode;

typedef struct {
    const char *text;
    float       u_start; /* vocal intensity entering word [0.0..1.0] */
    float       u_peak;  /* peak vocal intensity [0.0..1.0] */
    float       u_end;   /* vocal intensity leaving word [0.0..1.0] */
} VoxCaptionWordInput;

typedef struct VoxCaption VoxCaption;

VoxCaption *vox_caption_new(void);
void        vox_caption_free(VoxCaption *cap);

/* Clear all words immediately (called when a new recording starts or HUD hides). */
void vox_caption_clear(VoxCaption *cap);

/* Update kinetic live-preview words (preserves springs of unchanged prefix words!). */
void vox_caption_set_kinetic(
    VoxCaption                *cap,
    const VoxCaptionWordInput *words,
    size_t                     count,
    VoxExpressiveMode          expr_mode
);

/* Update expressive voice-to-typography mapping bounds & response curve live. */
void vox_caption_set_mapping(VoxCaption *cap, double min_px, double max_px, double curve);

/* Configure maximum retained words and visible wrapped lines (defaults: 28 words, 3 lines).
 * Chat HUD raises these (e.g. 180 words, 12 lines) while dictation preview keeps its compact 3 lines. */
void vox_caption_set_limits(VoxCaption *cap, int max_words, int max_lines);

/* Set foreground glyph tint RGB [0..1] (defaults to luminous white 0.96, 0.97, 0.97). */
void vox_caption_set_tint(VoxCaption *cap, double r, double g, double b);

/* Read the vertical bounding box painted on the most recent draw pass (for positioning echoes). */
bool vox_caption_get_bounds(const VoxCaption *cap, double *top_y_out, double *height_out);

/* Update from plain UTF-8 text (e.g. token-by-token LLM stream or paused buffer). */
void vox_caption_set_plain(VoxCaption *cap, const char *utf8_text, VoxCaptionMode mode);

/* Feed streamed/final target text into the portable zero-alloc paced word-waterfall. */
void vox_caption_waterfall_set(VoxCaption *cap, const char *utf8_text, bool streaming);

/* Advance the paced word-waterfall by `dt` seconds (releases <=2 words/frame, zero malloc!). */
bool vox_caption_waterfall_step(VoxCaption *cap, double dt);

/* Return the current waterfall target string (empty string if none). */
const char *vox_caption_waterfall_target(const VoxCaption *cap);

/* Change visual mode without clearing existing words (e.g. KINETIC -> SETTLING). */
void vox_caption_set_mode(VoxCaption *cap, VoxCaptionMode mode);

/* Returns true if any caption words are currently visible. */
bool vox_caption_has_text(const VoxCaption *cap);

/* Advance all word springs and layout glide by dt seconds (called at 60 FPS). */
void vox_caption_step(VoxCaption *cap, double dt);

typedef enum {
    VOX_CAP_ALIGN_CENTER = 0,
    VOX_CAP_ALIGN_LEFT,
    VOX_CAP_ALIGN_RIGHT,
} VoxCaptionAlign;

/* Paint blurry readability mist + spring-animated kinetic words directly onto Cairo canvas.
 *  - anchor_x: pill center (ALIGN_CENTER), pill left edge (ALIGN_LEFT), or pill right edge (ALIGN_RIGHT)
 *  - anchor_y: top edge of pill (when place_above=true) or bottom edge (when place_above=false)
 *  - max_width: maximum wrapping width (~1.5x voice pill width)
 */
void vox_caption_draw(
    VoxCaption     *cap,
    cairo_t        *cr,
    double          anchor_x,
    double          anchor_y,
    double          max_width,
    bool            place_above,
    VoxCaptionAlign align
);

#endif /* ROSIE_CAPTION_H */
