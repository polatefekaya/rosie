/* Pure C17 Portable macOS-Dock Pill Physics & Proportional Layout Core.
 *
 * ZERO GLib, ZERO GTK, ZERO OS headers — shared across Linux (Settings, Meeting Hub,
 * Meeting Vault), Windows (Direct2D), Android, and iOS so every Rosie pill has
 * bit-for-bit identical spring feel, Gaussian Dock magnification, even edge-to-edge
 * spacing, and in-place clipped bottom-glow bloom.
 */
#ifndef ROSIE_CORE_DOCK_H
#define ROSIE_CORE_DOCK_H

#include "rosie_physics.h"

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_DOCK_MAX_ITEMS 12

typedef struct {
    RosieSpring enter_spring;                   /* 0 -> 1 open/close visibility & 20px slide */
    RosieSpring pill_w_spring;                  /* smooth horizontal pill width morph */
    RosieSpring pill_kick;                      /* subtle organic width kick on left/right step */
    RosieSpring lens_spring;                    /* continuous Gaussian magnification focus */
    RosieSpring glow_springs[ROSIE_DOCK_MAX_ITEMS]; /* per-item in-place bottom-glow bloom */
    double      anim_time;
    int         item_count;
    int         selected_idx;
    bool        closing;
} RosieDockState;

typedef struct {
    double mags[ROSIE_DOCK_MAX_ITEMS];     /* [0..1] Gaussian magnification per item */
    double scales[ROSIE_DOCK_MAX_ITEMS];   /* font scale multiplier (0.88 .. 1.16) */
    double vis_w[ROSIE_DOCK_MAX_ITEMS];    /* scaled visual width in px */
    double slot_cx[ROSIE_DOCK_MAX_ITEMS];  /* exact horizontal center X inside pill */
    double gap;                            /* uniform edge-to-edge gap between labels */
    double pad_x;                          /* outer horizontal padding */
    bool   moving;                         /* true while lens/glow springs are in flight */
} RosieDockLayout;

/* Initialize dock physics with exact Quick-Settings tuning. */
void rosie_dock_init(RosieDockState *d, double initial_w, int item_count, int selected_idx);

/* Update active item count & selection (clamped safely). */
void rosie_dock_set_items(RosieDockState *d, int item_count, int selected_idx);

/* Trigger smooth open or close animation. */
void rosie_dock_open(RosieDockState *d);
void rosie_dock_close(RosieDockState *d);

/* Advance all springs by `dt` seconds. Returns true if closed & settled (ready to hide/quit). */
bool rosie_dock_step(RosieDockState *d, double dt, double target_pill_w);

/* True when all springs have settled and no ambient animation is needed. */
bool rosie_dock_is_settled(const RosieDockState *d, double target_pill_w);

/* Compute exact Quick-Settings proportional spacing & Gaussian Dock magnification wave.
 * `focus_k`: 1.0 when the dock rail has primary keyboard focus, 0.65 when dimmed.
 */
void rosie_dock_compute_layout(
    const RosieDockState *d,
    const double         *base_widths,
    int                   count,
    double                pill_w,
    double                focus_k,
    RosieDockLayout      *out
);

/* Hit-test pointer X inside the pill; returns nearest item index or -1 if empty. */
int rosie_dock_hit_test(const RosieDockLayout *layout, int count, double x);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_DOCK_H */
