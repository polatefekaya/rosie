/* Reusable Floating Depth-of-Field Blur List Component for Rosie (`src/ui_list.{h,c}`).
 *
 * Pure borderless Rosie aesthetic — ZERO rectangular card box:
 *   - Soft feathered dark readability mist (`<= 0.66` alpha so compositor blurs only the pill)
 *   - 144 Hz overdamped spring vertical scroll with macOS-Dock focus magnification
 *   - Real pre-baked optical Depth-of-Field blur on outer rows + smooth open/close de-blur
 *   - Feathered luminous accent aura behind the focused item
 *   - Status dots (Active / Ready / Muted), compact right-aligned hardware badges,
 *     contextual 1-line action hint for the focused item, and an ALWAYS-VISIBLE pinned footer
 *     separated by a feathered hairline gradient (e.g. "+ Open Models Folder").
 *
 * Reused across Quick Settings (Main Model, Visual Model, TTS Model, Speaker, Skills)
 * and ready for any future Rosie overlay.
 */
#ifndef ROSIE_UI_LIST_H
#define ROSIE_UI_LIST_H

#include "physics.h"
#include "render.h"
#include "ui_pill.h"

#include <cairo.h>
#include <stdbool.h>

#define ROSIE_BL_MAX_ITEMS 64

typedef enum {
    ROSIE_BL_NONE = 0,
    ROSIE_BL_READY,   /* crisp emerald luminous dot: installed & verified */
    ROSIE_BL_ACTIVE,  /* bright theme-accent ringed dot: currently active */
    ROSIE_BL_MUTED,   /* soft translucent dot: disabled / off / unavailable */
} RosieBlurListStatus;

typedef struct {
    char                id[128];
    char                title[64];
    char                badge[40];        /* concise right-side tag: "GPU · ROCm", "Vision", "On" */
    char                sub[120];         /* 1-line detail shown cleanly when focused */
    char                actions_hint[72]; /* e.g. "Enter Select · Space Test" */
    RosieBlurListStatus status;
    bool                is_active;
} RosieBlurListItem;

typedef struct {
    RosieBlurListItem items[ROSIE_BL_MAX_ITEMS];
    int               count;
    int               sel_idx; /* 0..count-1 = item, count = pinned footer (when footer_label[0]) */
    char              title[64];
    char              footer_label[64];
    char              footer_hint[96];

    VoxSpring         scroll_spring;
    VoxSpring         open_spring;
    VoxSpring         footer_spring;

    /* Last rendered geometry for accurate pointer click hit-testing */
    double            last_cx;
    double            last_ribbon_cy;
    double            last_row_step;
    double            last_footer_y;
    double            last_half_w;
    bool              last_above;
    bool              active;
} RosieBlurList;

/* Initialize springs and clear items. */
void rosie_blur_list_init(RosieBlurList *l);

/* Reset contents while preserving smooth animation springs. */
void rosie_blur_list_clear(RosieBlurList *l);

/* Append one item to the list. Returns pointer to the added item or NULL if full. */
RosieBlurListItem *rosie_blur_list_add(RosieBlurList *l,
                                       const char *id,
                                       const char *title,
                                       const char *badge,
                                       const char *sub,
                                       const char *actions_hint,
                                       RosieBlurListStatus status,
                                       bool is_active);

/* Configure subtle header and always-visible pinned footer row. */
void rosie_blur_list_set_chrome(RosieBlurList *l,
                                const char *title,
                                const char *footer_label,
                                const char *footer_hint);

/* Open/close list with smooth bloom & optical de-blur transition. */
void rosie_blur_list_open(RosieBlurList *l, int initial_sel);
void rosie_blur_list_close(RosieBlurList *l);

/* Move selection by `delta` (-1 / +1), wrapping cleanly across items + pinned footer. */
void rosie_blur_list_step(RosieBlurList *l, int delta);

/* Advance 144 Hz springs. Returns true while still animating. */
bool rosie_blur_list_tick(RosieBlurList *l, double dt);

/* True when the pinned footer row is currently focused. */
bool rosie_blur_list_on_footer(const RosieBlurList *l);

/* Render the floating Depth-of-Field blur ribbon cleanly above/below the pill. */
void rosie_blur_list_draw(RosieBlurList   *l,
                          VoxDockRenderer *dock,
                          cairo_t         *cr,
                          double           opt_cx,
                          double           pill_cy,
                          bool             above,
                          const VoxRgb     cols[3],
                          double           parent_alpha);

/* Pointer hit-test in overlay coordinates.
 * Returns >= 0 for item index, `l->count` for pinned footer, or -1 if outside the list.
 */
int rosie_blur_list_hit_test(const RosieBlurList *l, double x, double y);

#endif /* ROSIE_UI_LIST_H */
