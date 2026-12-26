/* Pure C17 Native Real-Time Desktop Presence Core Implementation. */
#include "core/rosie_cu_presence.h"
#include "core/rosie_base.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 1. Native Visual Guide / Callout Highlight State ---------- */

void rosie_guide_init(RosieGuideState *g) {
    if (!g) return;
    memset(g, 0, sizeof(*g));
}

void rosie_guide_show(RosieGuideState *g, RosieCuRect target, const char *label,
                      uint32_t duration_ms, int64_t now_us) {
    if (!g || target.w <= 0 || target.h <= 0) return;
    g->active      = true;
    g->seq++;
    g->target      = target;
    g->shown_us    = now_us;
    g->duration_ms = (duration_ms >= 500u && duration_ms <= 20000u) ? duration_ms : ROSIE_GUIDE_DEFAULT_MS;
    rosie_strlcpy(g->label, (label && *label) ? label : "Here", sizeof(g->label));
    rosie_str_trim_inplace(g->label);
}

void rosie_guide_clear(RosieGuideState *g) {
    if (!g) return;
    g->active = false;
}

RosieGuideFrame rosie_guide_eval(const RosieGuideState *g, int64_t now_us) {
    RosieGuideFrame f = { .visible = false, .alpha = 0.0f, .scale = 1.0f, .pulse = 0.0f };
    if (!g || !g->active || g->duration_ms == 0u) return f;

    int64_t elapsed_us = now_us - g->shown_us;
    if (elapsed_us < 0) elapsed_us = 0;
    double elapsed_ms = (double)elapsed_us / 1000.0;
    double dur_ms     = (double)g->duration_ms;
    if (elapsed_ms >= dur_ms) return f;

    f.visible = true;
    /* Crisp 220 ms ease-out entrance, calm steady hold, gentle 480 ms ease-out fade */
    double a = 1.0;
    if (elapsed_ms < 220.0) {
        double u = elapsed_ms / 220.0;
        a = 1.0 - (1.0 - u) * (1.0 - u) * (1.0 - u);
        f.scale = (float)(1.18 - 0.18 * a);
    } else if (elapsed_ms > dur_ms - 480.0) {
        double u = (dur_ms - elapsed_ms) / 480.0;
        if (u < 0.0) u = 0.0;
        a = u * u * (3.0 - 2.0 * u);
        f.scale = 1.0f;
    } else {
        f.scale = 1.0f;
    }
    f.alpha = (float)a;
    f.pulse = (float)(0.5 + 0.5 * sin(elapsed_ms * 0.0052));
    return f;
}

/* ---------- 2. Instant Human-Priority Yield Guard ---------- */

void rosie_yield_init(RosieYieldGuard *y, int32_t threshold_px) {
    if (!y) return;
    memset(y, 0, sizeof(*y));
    y->threshold_px = (threshold_px >= 8 && threshold_px <= 200) ? threshold_px : ROSIE_YIELD_MIN_MOVE_PX;
}

void rosie_yield_arm(RosieYieldGuard *y, int32_t cur_x, int32_t cur_y, int64_t now_us) {
    if (!y) return;
    y->armed             = true;
    y->yielded           = false;
    y->has_baseline      = (cur_x >= 0 && cur_y >= 0);
    y->base_x            = cur_x;
    y->base_y            = cur_y;
    y->last_synth_us     = now_us;
    y->suppress_until_us = now_us + ROSIE_YIELD_SYNTH_ECHO_US;
}

void rosie_yield_disarm(RosieYieldGuard *y) {
    if (!y) return;
    y->armed             = false;
    y->yielded           = false;
    y->suppress_until_us = 0;
}

void rosie_yield_note_synthetic(RosieYieldGuard *y, int32_t x, int32_t y_pos, int64_t now_us) {
    if (!y) return;
    y->last_synth_us = now_us;
    int64_t until    = now_us + ROSIE_YIELD_SYNTH_ECHO_US;
    if (until > y->suppress_until_us) y->suppress_until_us = until;
    y->synth_x = x;
    y->synth_y = y_pos;
    if (x >= 0 && y_pos >= 0) {
        y->base_x       = x;
        y->base_y       = y_pos;
        y->has_baseline = true;
    }
}

void rosie_yield_note_focus_jump(RosieYieldGuard *y, int64_t now_us, uint32_t suppress_ms) {
    if (!y || !y->armed) return;
    if (suppress_ms < 100u) suppress_ms = 100u;
    if (suppress_ms > 5000u) suppress_ms = 5000u;
    int64_t until = now_us + (int64_t)suppress_ms * 1000LL;
    if (until > y->suppress_until_us) y->suppress_until_us = until;
    y->last_synth_us = now_us;
    y->has_baseline  = false;
    y->yielded       = false;
}

bool rosie_yield_check_pointer(RosieYieldGuard *y, int32_t px, int32_t py, int64_t now_us) {
    if (!y || !y->armed || px < 0 || py < 0) return false;
    if (y->yielded) return true;

    /* Suppress synthetic-echo & compositor focus-warp motion right after Rosie's own actions */
    if (now_us < y->suppress_until_us ||
        (now_us >= y->last_synth_us && (now_us - y->last_synth_us) < ROSIE_YIELD_SYNTH_ECHO_US)) {
        y->base_x       = px;
        y->base_y       = py;
        y->has_baseline = true;
        return false;
    }

    if (!y->has_baseline) {
        y->base_x       = px;
        y->base_y       = py;
        y->has_baseline = true;
        return false;
    }

    int32_t dx = px - y->base_x;
    int32_t dy = py - y->base_y;
    int64_t d2 = (int64_t)dx * (int64_t)dx + (int64_t)dy * (int64_t)dy;
    int64_t th = (int64_t)y->threshold_px * (int64_t)y->threshold_px;
    if (d2 >= th) {
        y->yielded = true;
        y->base_x  = px;
        y->base_y  = py;
        return true;
    }
    return false;
}

bool rosie_yield_is_triggered(const RosieYieldGuard *y) {
    return y && y->armed && y->yielded;
}

/* ---------- 3. Zero-Contention 5 FPS Live Screen-Delta Stream Gate ---------- */

void rosie_stream_gate_init(RosieLiveStreamGate *s, uint32_t target_fps, bool zero_copy_supported) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    s->target_fps          = (target_fps >= 1u && target_fps <= 15u) ? target_fps : ROSIE_STREAM_DEFAULT_FPS;
    s->zero_copy_supported = zero_copy_supported;
}

void rosie_stream_gate_set_session(RosieLiveStreamGate *s, bool active) {
    if (!s) return;
    s->session_active = active;
    if (!active) s->last_tick_us = 0;
}

void rosie_stream_gate_set_llm_busy(RosieLiveStreamGate *s, bool busy) {
    if (!s) return;
    s->llm_busy = busy;
}

void rosie_stream_gate_set_game_active(RosieLiveStreamGate *s, bool game_active) {
    if (!s) return;
    s->game_active = game_active;
}

bool rosie_stream_gate_should_capture(RosieLiveStreamGate *s, int64_t now_us) {
    if (!s || !s->session_active || !s->zero_copy_supported || s->game_active) return false;
    if (s->llm_busy) {
        s->skipped_llm_busy++;
        return false;
    }
    int64_t min_interval_us = 1000000LL / (int64_t)(s->target_fps ? s->target_fps : 5u);
    if (s->last_tick_us > 0 && (now_us - s->last_tick_us) < min_interval_us) {
        return false;
    }
    s->last_tick_us = now_us;
    return true;
}

void rosie_stream_gate_note_frame(RosieLiveStreamGate *s, int64_t now_us,
                                  uint32_t meaningful_dirty_tiles, RosieCuRect dirty_bbox) {
    if (!s) return;
    s->frames_captured++;
    s->last_fresh_frame_us = now_us;
    if (meaningful_dirty_tiles > 0u) {
        s->meaningful_events++;
        s->last_event_bbox = dirty_bbox;
    }
}

bool rosie_stream_gate_is_frame_fresh(const RosieLiveStreamGate *s, int64_t now_us, uint32_t max_age_ms) {
    if (!s || s->last_fresh_frame_us <= 0 || now_us < s->last_fresh_frame_us) return false;
    return (now_us - s->last_fresh_frame_us) <= (int64_t)max_age_ms * 1000LL;
}

/* ---------- 4. Natural Guide-Intent Detector (Bilingual EN + TR) ---------- */

bool rosie_goal_requests_guide(const char *goal) {
    if (!goal || !*goal) return false;
    char low[320];
    size_t n = strlen(goal);
    if (n >= sizeof(low)) n = sizeof(low) - 1u;
    for (size_t i = 0u; i < n; i++) low[i] = (char)tolower((unsigned char)goal[i]);
    low[n] = '\0';

    static const char *const k_cues[] = {
        "show me ", "point me to ", "point to ", "where is ", "highlight ",
        "guide me ", "don't click", "do not click", "without clicking",
        "bana göster", "nerede", "işaretle", "tıklamadan göster"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_cues); i++) {
        if (strstr(low, k_cues[i]) != NULL) return true;
    }
    return false;
}
