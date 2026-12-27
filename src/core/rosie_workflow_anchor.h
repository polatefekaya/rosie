/* Pure C17 Portable Workflow Anchors (Semantic Web Anchors + Native Visual Crop Anchors).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Solves BOTH UI worlds cleanly without brittle pixel macros or obfuscated CSS selectors:
 *   1. `RosieSemanticAnchor` (Browser / DOM / Shadow DOM):
 *      Matches W3C semantic attributes (`role`, `aria_label`, `test_id`, `landmark`, `near_text`,
 *      `contenteditable`, `nth`) — completely immune to rotating React/Meta CSS class names!
 *   2. `RosieVisualAnchor` (Native OS Apps — Blender, Photoshop, Games, Terminals, Qt/Electron):
 *      Stores a resolution-independent normalized crop rectangle `(norm_x, norm_y, norm_w, norm_h)`
 *      plus a 64-bit perceptual difference hash (`dhash64`) & luminance stats computed directly
 *      from the cropped UI patch, plus optional OCR text & natural-language fallback intent.
 *      Relocates shifted targets locally in <2 ms (0 VRAM, 0 LLM calls) via coarse-to-fine
 *      dHash template search, and self-heals via Tier-3 Vision when an app UI redesigns!
 */
#ifndef ROSIE_CORE_WORKFLOW_ANCHOR_H
#define ROSIE_CORE_WORKFLOW_ANCHOR_H

#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* W3C semantic browser element fingerprint (NEVER stores obfuscated CSS class chains). */
typedef struct {
    char    role[32];            /* e.g. "textbox", "button", "link", "article", "listitem" */
    char    aria_label[128];     /* aria-label / placeholder / title / <label for=...> */
    char    test_id[96];         /* stable data-testid / data-qa / name attribute (if any) */
    char    text_hint[128];      /* visible innerText substring */
    char    landmark[32];        /* enclosing W3C landmark: "main"|"dialog"|"nav"|"form"|"article" */
    char    near_text[96];       /* stable neighbor label (e.g. "Send" near DM textbox) */
    char    fallback_intent[160];/* human intent for Tier-3 self-healing if DOM redesigns */
    bool    contenteditable;     /* true for rich-text inputs (Instagram DM, Claude, Slack, etc.) */
    int32_t nth;                 /* 0 = best/first match, >0 = 1-based match, -1 = last match */
} RosieSemanticAnchor;

/* Resolution-independent native app screenshot crop anchor. */
typedef struct {
    char     app_id[64];         /* focused window class / executable (e.g. "blender", "kitty") */
    char     title_hint[96];     /* optional window title substring */
    bool     window_relative;    /* true -> norm_* are relative to focused window bbox (survives tiling/moves!) */
    float    norm_x;             /* crop left edge normalized to [0.0 .. 1.0] of frame width */
    float    norm_y;             /* crop top edge normalized to [0.0 .. 1.0] of frame height */
    float    norm_w;             /* crop width normalized to [0.0 .. 1.0] */
    float    norm_h;             /* crop height normalized to [0.0 .. 1.0] */
    uint64_t dhash64;            /* 9x8 perceptual difference hash of the cropped target */
    uint8_t  luma_mean;          /* mean patch luminance [0..255] (fast false-positive reject) */
    uint8_t  luma_contrast;      /* patch luminance stddev/range [0..255] */
    char     ocr_label[96];      /* auto-extracted OCR / A11y text inside crop (Tier-2 fallback) */
    char     intent[160];        /* human description/prompt detail for Tier-3 Vision self-heal */
} RosieVisualAnchor;

/* True if the semantic anchor carries at least one usable locator attribute or intent. */
bool rosie_wf_semantic_anchor_valid(const RosieSemanticAnchor *a);

/* True if the visual crop anchor has a valid normalized box or fallback intent/label. */
bool rosie_wf_visual_anchor_valid(const RosieVisualAnchor *a);

/* Portable 64-bit Hamming distance between two perceptual difference hashes. */
uint32_t rosie_wf_visual_hamming64(uint64_t a, uint64_t b);

/* Compute a 64-bit 9x8 grayscale difference hash + mean luminance + contrast directly from an
 * RGB888 screen buffer inside `rect` (clamped safely to `[0..W) x [0..H)`).
 * Bilinearly resamples arbitrary crop dimensions so it works identically on 1080p, 1440p, and 4K.
 */
bool rosie_wf_visual_compute_patch(const uint8_t *rgb,
                                   int32_t        width,
                                   int32_t        height,
                                   RosieCuRect    rect,
                                   uint64_t      *dhash_out,
                                   uint8_t       *luma_mean_out,
                                   uint8_t       *luma_contrast_out);

/* Populate a `RosieVisualAnchor` relative to `frame_rect` (either window bbox when
 * `window_relative == true` or full screen `{0,0,W,H}`). */
bool rosie_wf_visual_build_anchor_in_frame(const uint8_t     *rgb,
                                           int32_t            width,
                                           int32_t            height,
                                           RosieCuRect        frame_rect,
                                           RosieCuRect        crop_rect,
                                           bool               window_relative,
                                           const char        *app_id,
                                           const char        *title_hint,
                                           const char        *ocr_label,
                                           const char        *intent,
                                           RosieVisualAnchor *out);

/* Convenience full-screen wrapper (delegates cleanly to `rosie_wf_visual_build_anchor_in_frame`). */
bool rosie_wf_visual_build_anchor(const uint8_t     *rgb,
                                  int32_t            width,
                                  int32_t            height,
                                  RosieCuRect        crop_rect,
                                  const char        *app_id,
                                  const char        *title_hint,
                                  const char        *ocr_label,
                                  const char        *intent,
                                  RosieVisualAnchor *out);

/* Tier-1 Native Locator (<2 ms, 0 VRAM, 0 LLM calls) with Window-Frame Projection & Dark<->Light
 * Polarity-Invariant dHash matching!
 * If `anchor->window_relative` and `frame_rect_opt` is valid, projects normalized coords inside
 * the live window bbox so tiled/moved/multi-monitor windows resolve instantaneously. */
bool rosie_wf_visual_locate_in_frame(const RosieVisualAnchor *anchor,
                                     const uint8_t           *rgb,
                                     int32_t                  width,
                                     int32_t                  height,
                                     const RosieCuRect       *frame_rect_opt,
                                     int32_t                  search_radius_px,
                                     uint32_t                 max_hamming,
                                     int32_t                 *cx_out,
                                     int32_t                 *cy_out,
                                     uint32_t                *hamming_out);

/* Convenience full-screen wrapper (delegates cleanly to `rosie_wf_visual_locate_in_frame`). */
bool rosie_wf_visual_locate(const RosieVisualAnchor *anchor,
                            const uint8_t           *rgb,
                            int32_t                  width,
                            int32_t                  height,
                            int32_t                  search_radius_px,
                            uint32_t                 max_hamming,
                            int32_t                 *cx_out,
                            int32_t                 *cy_out,
                            uint32_t                *hamming_out);

/* Format a 64-bit hash as lowercase 16-char hex string ("0123456789abcdef") and parse back. */
void rosie_wf_hex64_format(uint64_t val, char out[17]);
bool rosie_wf_hex64_parse(const char *hex, uint64_t *val_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_ANCHOR_H */
