/* Pure C17 Platform-Agnostic Architectural Wild-Rose Aperture with Autonomous Soul (ZERO GLib/GTK/Cairo/Win32).
 *
 * 100% solid monolithic 5-blade vector geometry (passes 1-color ink test down to 16x16) with
 * Apple-calibrated per-vertex springs (zeta ~ 0.58..0.78) and rich living micro-behaviors:
 *
 *  States (9 complete Volly states from ONE unified 5-blade mark):
 *   - IDLE      : autonomous living behaviors (Calm Breath, Curious Glance, Blossom Stretch, Breeze Ripple)
 *   - LISTENING : adaptive acoustic choreography (Whisper Focus, Conversational Flow, Emphatic Surge, Pause-Wait)
 *   - POLISHING : rhythmic breathing Swiss chronograph orbit + sequential luminance wave
 *   - EDITING   : sleek angled editorial stylus nib + dot (warm gold accent)
 *   - PAUSED    : rounded || bars with subtle held-breath poise
 *   - SENT      : sequential pen-stroke ✓ (left arm lands first, right arm sweeps up 45 ms later!)
 *   - CANCELLED : crisp × with subtle damped head-shake recoil
 *   - ALERT     : crisp rounded ! (bar + dot) with tactile alert tap
 *   + WAKE      : 65 ms anticipation inhale -> crisp alert bloom unfurl ("Hey Volly!")
 */
#ifndef VOLLY_CORE_MASCOT_H
#define VOLLY_CORE_MASCOT_H

#include "volly_physics.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_ROSE_PETALS 5
#define VOLLY_PETAL_PTS   6 /* 0:inner_tail, 1:inner_arch, 2:outer_lead, 3:crown_tip, 4:outer_trail, 5:base_tuck */

typedef enum {
    VOLLY_MASCOT_IDLE = 0,
    VOLLY_MASCOT_LISTENING,
    VOLLY_MASCOT_POLISHING,
    VOLLY_MASCOT_EDITING,
    VOLLY_MASCOT_PAUSED,
    VOLLY_MASCOT_SENT,
    VOLLY_MASCOT_CANCELLED,
    VOLLY_MASCOT_ALERT,
} VollyMascotState;

/* Sub-behavior mood reported cleanly for UI inspection / telemetry. */
typedef enum {
    VOLLY_MOOD_REST = 0,
    VOLLY_MOOD_GLANCE,
    VOLLY_MOOD_STRETCH,
    VOLLY_MOOD_BREEZE,
    VOLLY_MOOD_WAKE_PERK,
    VOLLY_MOOD_WHISPER,
    VOLLY_MOOD_SPEAKING,
    VOLLY_MOOD_SURGE,
    VOLLY_MOOD_WAITING,
    VOLLY_MOOD_ORBIT,
    VOLLY_MOOD_EDIT,
    VOLLY_MOOD_PAUSED,
    VOLLY_MOOD_SENT,
    VOLLY_MOOD_CANCELLED,
    VOLLY_MOOD_ALERT,
} VollyMascotMood;

typedef struct {
    VollyMascotState state;
    double           voice_level;                    /* [0..1] live mic loudness */
    double           voice_peak;                     /* [0..1] fast syllable transient */
    double           band_energy[VOLLY_ROSE_PETALS]; /* [0..1] 5-band mic ripple */
    bool             wake_pulse;                     /* one-shot "Hey Volly!" anticipation + bloom */
} VollyMascotInput;

typedef struct {
    double x;
    double y;
} VollyPt2;

typedef struct {
    VollySpring x;
    VollySpring y;
} VollySpring2D;

typedef struct {
    VollyPt2 pts[VOLLY_PETAL_PTS];
    VollyPt2 bar_p0;
    VollyPt2 bar_p1;
    double   bar_radius;
    double   alpha;
    double   glyph_mode; /* [0..1] 0 = rose aperture blade, 1 = crisp circular-cap glyph primitive */
    double   emphasis;   /* [0..1] restrained tonal highlight */
} VollyRosePetal;

typedef struct {
    VollyMascotState state;
    VollyMascotMood  mood;
    double           anim_time;
    VollyRosePetal   petals[VOLLY_ROSE_PETALS];

    /* State blend weights for restrained editorial tinting */
    double           bloom_open;
    double           polish_morph;
    double           edit_morph;
    double           pause_morph;
    double           sent_morph;
    double           cancel_morph;
    double           alert_morph;
} VollyMascotPose;

typedef struct {
    VollySpring2D pts[VOLLY_PETAL_PTS];
    VollySpring2D bar_p0;
    VollySpring2D bar_p1;
    VollySpring   bar_radius;
    VollySpring   alpha;
    VollySpring   glyph_mode;
    VollySpring   emphasis;
} VollyPetalSoftBody;

typedef struct {
    VollyMascotState   last_state;
    double             state_age;    /* seconds spent in current state (drives sequential pen-stroke ✓ & anticipation!) */
    double             anim_time;
    double             rot_angle;
    double             pulse_phase;
    double             prev_peak;
    bool               initialized;

    /* Autonomous Idle mood scheduler (deterministic xorshift32, zero stdlib globals) */
    uint32_t           rng;
    int                idle_act;       /* 0:rest, 1:glance, 2:stretch, 3:breeze */
    double             idle_timer;     /* seconds until next autonomous idle behavior */
    double             idle_act_age;   /* elapsed time in current idle behavior */
    double             idle_act_dur;   /* duration of current idle behavior */
    double             glance_dx;
    double             glance_dy;

    /* Adaptive Listening cadence tracker */
    double             silence_age;    /* continuous quiet seconds while listening -> smooth Pause-Wait */
    double             speech_heat;    /* smoothed speaking momentum [0..1] */

    /* One-shot Wake ("Hey Volly!") anticipation-then-bloom envelope */
    double             wake_age;
    bool               wake_active;

    /* Expressive micro-motion springs (glance lean, cancel head-shake, alert hop) */
    VollySpring2D      lean_s;
    VollySpring        shake_x_s;
    VollySpring        hop_y_s;

    VollySpring        bloom_s;
    VollySpring        polish_s;
    VollySpring        edit_s;
    VollySpring        pause_s;
    VollySpring        sent_s;
    VollySpring        cancel_s;
    VollySpring        alert_s;

    VollyPetalSoftBody petals[VOLLY_ROSE_PETALS];
} VollyMascotEngine;

/* Initialize the precision per-vertex spring rig. */
void volly_mascot_init(VollyMascotEngine *eng, uint32_t seed);

/* Trigger a "Hey Volly!" wake anticipation-and-bloom pop (or cycle next idle micro-behavior). */
void volly_mascot_trigger_wake(VollyMascotEngine *eng);

/* Inject a subtle controlled tactile impulse into the 5 blades. */
void volly_mascot_jiggle_kick(VollyMascotEngine *eng, double strength);

/* Human-readable short name for the current mood (e.g. "Glance", "Breeze", "Whisper", "Speaking"). */
const char *volly_mascot_mood_name(VollyMascotMood mood);

/* Advance all springs and autonomous choreography by dt seconds. */
void volly_mascot_step(
    VollyMascotEngine      *eng,
    const VollyMascotInput *in,
    double                  dt,
    VollyMascotPose        *out
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_MASCOT_H */
