/* Pure C17 Portable macOS-Dock Pill Physics & Proportional Layout Core. */
#include "rosie_dock.h"

#include <math.h>
#include <string.h>

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void rosie_dock_init(RosieDockState *d, double initial_w, int item_count, int selected_idx) {
    if (!d) return;
    memset(d, 0, sizeof(*d));
    d->item_count   = clamp_int(item_count, 0, ROSIE_DOCK_MAX_ITEMS);
    d->selected_idx = (d->item_count > 0) ? clamp_int(selected_idx, 0, d->item_count - 1) : 0;
    d->closing      = false;

    /* Exact Quick-Settings spring tuning (smooth, damped, zero overshoot jitter). */
    rosie_spring_init(&d->enter_spring,  0.0,       210.0, 26.0);
    rosie_spring_init(&d->pill_w_spring, initial_w, 220.0, 30.0);
    rosie_spring_init(&d->pill_kick,     0.0,       190.0, 22.0);
    rosie_spring_init(&d->lens_spring,   (double)d->selected_idx, 115.0, 24.0);
    for (int i = 0; i < ROSIE_DOCK_MAX_ITEMS; i++) {
        rosie_spring_init(&d->glow_springs[i], (i == d->selected_idx) ? 1.0 : 0.0, 145.0, 24.0);
    }
}

void rosie_dock_set_items(RosieDockState *d, int item_count, int selected_idx) {
    if (!d) return;
    int old_n   = d->item_count;
    int old_sel = d->selected_idx;
    d->item_count   = clamp_int(item_count, 0, ROSIE_DOCK_MAX_ITEMS);
    d->selected_idx = (d->item_count > 0) ? clamp_int(selected_idx, 0, d->item_count - 1) : 0;
    if (old_n != d->item_count) {
        /* Snap lens & glows cleanly when switching between distinct dock modes (e.g. Launcher <-> Actions). */
        d->lens_spring.value    = (double)d->selected_idx;
        d->lens_spring.velocity = 0.0;
        for (int i = 0; i < ROSIE_DOCK_MAX_ITEMS; i++) {
            d->glow_springs[i].value    = (i == d->selected_idx) ? 1.0 : 0.0;
            d->glow_springs[i].velocity = 0.0;
        }
    } else if (old_sel != d->selected_idx && d->item_count > 1) {
        /* Exact Quick-Settings tactile width micro-kick when stepping across Dock items! */
        d->pill_kick.velocity += 75.0;
    }
}

void rosie_dock_open(RosieDockState *d) {
    if (!d) return;
    d->closing = false;
}

void rosie_dock_close(RosieDockState *d) {
    if (!d) return;
    d->closing = true;
}

bool rosie_dock_step(RosieDockState *d, double dt, double target_pill_w) {
    if (!d) return true;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05)  dt = 0.05;
    d->anim_time += dt;

    double target_enter = d->closing ? 0.0 : 1.0;
    rosie_spring_step(&d->enter_spring,  target_enter,            dt);
    rosie_spring_step(&d->pill_w_spring, target_pill_w,           dt);
    rosie_spring_step(&d->pill_kick,     0.0,                     dt);
    if (fabs(d->pill_kick.value) < 0.12 && fabs(d->pill_kick.velocity) < 1.0) {
        rosie_spring_reset(&d->pill_kick, 0.0);
    }
    rosie_spring_step(&d->lens_spring,   (double)d->selected_idx, dt);
    for (int i = 0; i < d->item_count; i++) {
        rosie_spring_step(&d->glow_springs[i], (i == d->selected_idx) ? 1.0 : 0.0, dt);
    }

    return d->closing && d->enter_spring.value <= 0.008;
}

bool rosie_dock_is_settled(const RosieDockState *d, double target_pill_w) {
    if (!d) return true;
    double te = d->closing ? 0.0 : 1.0;
    if (fabs(d->enter_spring.value - te) > 0.002 || fabs(d->enter_spring.velocity) > 0.005) return false;
    if (fabs(d->pill_w_spring.value - target_pill_w) > 0.5 || fabs(d->pill_w_spring.velocity) > 0.5) return false;
    if (fabs(d->lens_spring.value - (double)d->selected_idx) > 0.002 || fabs(d->lens_spring.velocity) > 0.005) return false;
    for (int i = 0; i < d->item_count; i++) {
        double tg = (i == d->selected_idx) ? 1.0 : 0.0;
        if (fabs(d->glow_springs[i].value - tg) > 0.005 || fabs(d->glow_springs[i].velocity) > 0.01) return false;
    }
    return true;
}

void rosie_dock_compute_layout(
    const RosieDockState *d,
    const double         *base_widths,
    int                   count,
    double                pill_w,
    double                focus_k,
    RosieDockLayout      *out
) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!d || !base_widths || count <= 0) return;
    if (count > ROSIE_DOCK_MAX_ITEMS) count = ROSIE_DOCK_MAX_ITEMS;

    double lens   = d->lens_spring.value;
    double dock_k = focus_k;
    if (dock_k < 0.0) dock_k = 0.0;
    if (dock_k > 1.0) dock_k = 1.0;

    out->moving = fabs(d->lens_spring.velocity) > 0.008 ||
                  fabs((double)d->selected_idx - lens) > 0.001;

    double sum_w = 0.0;
    for (int i = 0; i < count; i++) {
        double bw    = base_widths[i] > 1.0 ? base_widths[i] : 48.0;
        double delta = (double)i - lens;
        out->mags[i]   = exp(-delta * delta * 1.15);
        out->scales[i] = 0.88 + (0.16 + 0.12 * dock_k) * out->mags[i];
        out->vis_w[i]  = bw * out->scales[i];
        sum_w         += out->vis_w[i];
        if (fabs(d->glow_springs[i].velocity) > 0.01) out->moving = true;
    }

    /* Uniform edge-to-edge gap between EVERY pair of adjacent labels (identical to settings.c!). */
    double pad_x = 24.0;
    double gap   = 0.0;
    if (count > 1) {
        gap = (pill_w - pad_x * 2.0 - sum_w) / (double)(count - 1);
        if (gap < 10.0) {
            gap   = 10.0;
            pad_x = (pill_w - (sum_w + gap * (double)(count - 1))) * 0.5;
        }
    } else {
        pad_x = (pill_w - sum_w) * 0.5;
    }

    out->gap   = gap;
    out->pad_x = pad_x;
    double cur_x = pad_x;
    for (int i = 0; i < count; i++) {
        out->slot_cx[i] = cur_x + out->vis_w[i] * 0.5;
        cur_x += out->vis_w[i] + gap;
    }
}

int rosie_dock_hit_test(const RosieDockLayout *layout, int count, double x) {
    if (!layout || count <= 0) return -1;
    if (count > ROSIE_DOCK_MAX_ITEMS) count = ROSIE_DOCK_MAX_ITEMS;
    int best = 0;
    double best_d = fabs(x - layout->slot_cx[0]);
    for (int i = 1; i < count; i++) {
        double dd = fabs(x - layout->slot_cx[i]);
        if (dd < best_d) {
            best_d = dd;
            best = i;
        }
    }
    return best;
}
