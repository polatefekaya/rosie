/* Pure C17 Native Real-Time Desktop Presence Core (`RosiePresence`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies.
 * Powers Rosie's always-native, zero-mode real-time desktop awareness & collaboration:
 *   1. Visual Guide Overlay (`RosieGuideState`): smooth spring-eased target highlight ring +
 *      callout label positioned over any UI element (`GUIDE` action, zero cursor hijack)
 *   2. Instant Human-Priority Yield (`RosieYieldGuard`): suppresses synthetic-click echoes &
 *      micro-jitter while yielding immediately (<20 ms) whenever the user physically moves
 *      their mouse or takes over input
 *   3. Zero-Contention 5 FPS Live Stream Gate (`RosieLiveStreamGate`): schedules active-session
 *      zero-copy GPU tile hashing at <= 5 FPS, automatically pausing during LLM decode, idle,
 *      or active fullscreen games (`0.00%` idle CPU/GPU, zero Vulkan queue jitter)
 */
#ifndef ROSIE_CORE_CU_PRESENCE_H
#define ROSIE_CORE_CU_PRESENCE_H

#include "core/rosie_cu_retina.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_GUIDE_DEFAULT_MS       4500u
#define ROSIE_YIELD_SYNTH_ECHO_US    240000LL /* ignore pointer motion for 240 ms after Rosie's own click */
#define ROSIE_YIELD_MIN_MOVE_PX      28       /* ignore tiny desk/sensor jitter < 28 px */
#define ROSIE_STREAM_DEFAULT_FPS     5u

/* ---------- 1. Native Visual Guide / Callout Highlight State ---------- */

typedef struct {
    bool        active;
    uint32_t    seq;
    RosieCuRect target;
    char        label[96];
    int64_t     shown_us;
    uint32_t    duration_ms;
} RosieGuideState;

typedef struct {
    bool  visible;
    float alpha;      /* 0..1 smooth ease-in + gentle fade-out */
    float scale;      /* 1.0 + soft spring pop on entrance */
    float pulse;      /* 0..1 calm breathing halo phase */
} RosieGuideFrame;

void            rosie_guide_init(RosieGuideState *g);
void            rosie_guide_show(RosieGuideState *g, RosieCuRect target, const char *label,
                                 uint32_t duration_ms, int64_t now_us);
void            rosie_guide_clear(RosieGuideState *g);
RosieGuideFrame rosie_guide_eval(const RosieGuideState *g, int64_t now_us);

/* ---------- 2. Instant Human-Priority Yield Guard ---------- */

typedef struct {
    bool    armed;
    bool    has_baseline;
    bool    yielded;
    int32_t base_x;
    int32_t base_y;
    int64_t last_synth_us;
    int64_t suppress_until_us;
    int32_t synth_x;
    int32_t synth_y;
    int32_t threshold_px;
} RosieYieldGuard;

void rosie_yield_init(RosieYieldGuard *y, int32_t threshold_px);
void rosie_yield_arm(RosieYieldGuard *y, int32_t cur_x, int32_t cur_y, int64_t now_us);
void rosie_yield_disarm(RosieYieldGuard *y);

/* Record a synthetic pointer move/click performed by Rosie so she never yields to herself! */
void rosie_yield_note_synthetic(RosieYieldGuard *y, int32_t x_pos, int32_t y_pos, int64_t now_us);

/* Suppress compositor cursor-warp echoes after window/workspace/tab focus jumps for `suppress_ms`
 * milliseconds; the next sampled cursor position cleanly re-establishes the baseline. */
void rosie_yield_note_focus_jump(RosieYieldGuard *y, int64_t now_us, uint32_t suppress_ms);

/* Sample real OS cursor position; returns true the instant user physically takes over the mouse. */
bool rosie_yield_check_pointer(RosieYieldGuard *y, int32_t px, int32_t py, int64_t now_us);
bool rosie_yield_is_triggered(const RosieYieldGuard *y);

/* ---------- 3. Zero-Contention 5 FPS Live Screen-Delta Stream Gate ---------- */

typedef struct {
    bool     session_active;
    bool     llm_busy;
    bool     game_active;
    bool     zero_copy_supported;
    uint32_t target_fps;
    int64_t  last_tick_us;
    int64_t  last_fresh_frame_us;
    uint32_t frames_captured;
    uint32_t meaningful_events;
    uint32_t skipped_llm_busy;
    RosieCuRect last_event_bbox;
} RosieLiveStreamGate;

void rosie_stream_gate_init(RosieLiveStreamGate *s, uint32_t target_fps, bool zero_copy_supported);
void rosie_stream_gate_set_session(RosieLiveStreamGate *s, bool active);
void rosie_stream_gate_set_llm_busy(RosieLiveStreamGate *s, bool busy);
void rosie_stream_gate_set_game_active(RosieLiveStreamGate *s, bool game_active);

/* Returns true ONLY when safe & due for a 5 FPS zero-copy GPU tile capture (never during idle,
 * never during active games, never while llama.cpp is decoding, never on grim subprocess fallback). */
bool rosie_stream_gate_should_capture(RosieLiveStreamGate *s, int64_t now_us);

/* Record a completed zero-copy tile capture (tracks non-cyclic meaningful screen changes). */
void rosie_stream_gate_note_frame(RosieLiveStreamGate *s, int64_t now_us,
                                  uint32_t meaningful_dirty_tiles, RosieCuRect dirty_bbox);

/* Returns true if the cached RGB/tile frame is fresher than `max_age_ms` (0 ms observe reuse!). */
bool rosie_stream_gate_is_frame_fresh(const RosieLiveStreamGate *s, int64_t now_us, uint32_t max_age_ms);

/* True when a user goal naturally asks Rosie to show/point/guide instead of clicking for them. */
bool rosie_goal_requests_guide(const char *goal);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_PRESENCE_H */
