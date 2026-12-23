/* Pure C17 Platform-Agnostic Architectural Wild-Rose Aperture — Playful Soul v2 (ZERO GLib/GTK/Cairo/Win32).
 *
 * 100% solid monolithic 5-blade vector geometry (passes 1-color ink test down to 16x16) with
 * Apple-calibrated per-vertex springs (zeta ~ 0.56..0.78), zero-flash continuous color-spring
 * interpolation, real 5-band Goertzel vocal spectral analysis, and Pixar "Luxo Jr." character
 * acting (squash-and-stretch, aperture blinks, ear-perk tilts, eager hand-raise petals, joyful
 * 72-degree surge twirls, peek-left/right waiting, proud Sent bounce, and voice-reactive Edit scribble).
 */
#ifndef ROSIE_CORE_MASCOT_H
#define ROSIE_CORE_MASCOT_H

#include "rosie_physics.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_ROSE_PETALS 5
#define ROSIE_PETAL_PTS   6 /* 0:inner_tail, 1:inner_arch, 2:outer_lead, 3:crown_tip, 4:outer_trail, 5:base_tuck */

/* 5 semantic palette slots whose springs always sum to 1.0 (zero white flash on ANY transition!). */
enum {
    ROSIE_MPAL_ROSE  = 0, /* Wild Rose Crimson (or custom theme primary) */
    ROSIE_MPAL_GOLD  = 1, /* Voice Edit warm editorial gold */
    ROSIE_MPAL_CHALK = 2, /* Paused crisp chalk white */
    ROSIE_MPAL_SAGE  = 3, /* Sent fresh botanical sage */
    ROSIE_MPAL_AMBER = 4, /* Alert crisp amber */
    ROSIE_MPAL_COUNT = 5,
};

typedef enum {
    ROSIE_MASCOT_IDLE = 0,
    ROSIE_MASCOT_LISTENING,
    ROSIE_MASCOT_POLISHING,
    ROSIE_MASCOT_EDITING,
    ROSIE_MASCOT_PAUSED,
    ROSIE_MASCOT_SENT,
    ROSIE_MASCOT_CANCELLED,
    ROSIE_MASCOT_ALERT,
} RosieMascotState;

/* Expressive energy preset (both keep identical clean monolithic silhouette). */
typedef enum {
    ROSIE_PERSONALITY_PLAYFUL = 0, /* Bouncier hops, aperture blinks, ear-perk tilts, 72-deg twirls, scribbling nib */
    ROSIE_PERSONALITY_CALM,        /* Restrained Swiss precision with gentle breathing & acoustic bloom */
} RosieMascotPersonality;

/* Sub-behavior mood reported cleanly for UI inspection / telemetry. */
typedef enum {
    ROSIE_MOOD_REST = 0,
    ROSIE_MOOD_BLINK,
    ROSIE_MOOD_GLANCE,
    ROSIE_MOOD_STRETCH,
    ROSIE_MOOD_BREEZE,
    ROSIE_MOOD_WAKE_PERK,
    ROSIE_MOOD_WHISPER,
    ROSIE_MOOD_SPEAKING,
    ROSIE_MOOD_RAPID,
    ROSIE_MOOD_SURGE,
    ROSIE_MOOD_WAITING,
    ROSIE_MOOD_PEEKING,
    ROSIE_MOOD_ORBIT,
    ROSIE_MOOD_EDIT,
    ROSIE_MOOD_SCRIBBLE,
    ROSIE_MOOD_PAUSED,
    ROSIE_MOOD_SENT,
    ROSIE_MOOD_CANCELLED,
    ROSIE_MOOD_ALERT,
} RosieMascotMood;

/* Output of pure-C17 real-time 5-band vocal spectral analyzer (Goertzel filterbank + ZCR brightness). */
typedef struct {
    double voice_level;                    /* [0..1] calibrated RMS loudness */
    double voice_peak;                     /* [0..1] fast syllable transient */
    double voice_brightness;               /* [0..1] spectral brightness (0=warm hum/vowel, 1=crisp consonant) */
    double band_energy[ROSIE_ROSE_PETALS]; /* [0..1] 5 vocal harmonic bands: 190, 460, 960, 1950, 3700 Hz */
} RosieMascotAudioFrame;

typedef struct {
    RosieMascotState       state;
    RosieMascotPersonality personality;
    double                 voice_level;                    /* [0..1] live mic loudness */
    double                 voice_peak;                     /* [0..1] fast syllable transient */
    double                 voice_brightness;               /* [0..1] spectral brightness / ZCR */
    double                 band_energy[ROSIE_ROSE_PETALS]; /* [0..1] 5 vocal harmonic bands */
    bool                   wake_pulse;                     /* one-shot "Hey Rosie!" anticipation + bloom */
    bool                   blink_pulse;                    /* one-shot cute aperture blink */
} RosieMascotInput;

typedef struct {
    double x;
    double y;
} RosiePt2;

typedef struct {
    RosieSpring x;
    RosieSpring y;
} RosieSpring2D;

typedef struct {
    RosiePt2 pts[ROSIE_PETAL_PTS];
    RosiePt2 bar_p0;
    RosiePt2 bar_p1;
    double   bar_radius;
    double   alpha;
    double   glyph_mode; /* [0..1] 0 = rose aperture blade, 1 = crisp circular-cap glyph primitive */
    double   emphasis;   /* [0..1] restrained tonal highlight */
} RosieRosePetal;

typedef struct {
    RosieMascotState state;
    RosieMascotMood  mood;
    double           anim_time;
    RosieRosePetal   petals[ROSIE_ROSE_PETALS];

    /* Continuous direct color interpolation (zero white flash across ANY state transition!) */
    double           color_w[ROSIE_MPAL_COUNT]; /* normalized palette weights summing to 1.0 */
    double           accent_rgb[3];             /* ready-to-use default editorial RGB [0..1] */

    /* State blend weights */
    double           bloom_open;
    double           polish_morph;
    double           edit_morph;
    double           pause_morph;
    double           sent_morph;
    double           cancel_morph;
    double           alert_morph;
} RosieMascotPose;

typedef struct {
    RosieSpring2D pts[ROSIE_PETAL_PTS];
    RosieSpring2D bar_p0;
    RosieSpring2D bar_p1;
    RosieSpring   bar_radius;
    RosieSpring   alpha;
    RosieSpring   glyph_mode;
    RosieSpring   emphasis;
} RosiePetalSoftBody;

typedef struct {
    RosieMascotState   last_state;
    double             state_age;    /* seconds spent in current state (drives sequential ✓ & Sent celebration!) */
    double             anim_time;
    double             rot_angle;
    double             pulse_phase;
    double             prev_peak;
    bool               initialized;

    /* Autonomous Idle mood scheduler (deterministic xorshift32, zero stdlib globals) */
    uint32_t           rng;
    int                idle_act;       /* 0:rest, 1:glance, 2:stretch, 3:breeze */
    double             idle_timer;
    double             idle_act_age;
    double             idle_act_dur;
    double             glance_dx;
    double             glance_dy;

    /* Cute Aperture Blink state (single or double blink in Idle / Waiting) */
    bool               blink_active;
    bool               blink_double;
    double             blink_age;
    double             blink_timer;

    /* Over-engineered Listening & Edit acoustic choreography */
    double             silence_age;      /* continuous quiet seconds while listening */
    double             speech_heat;      /* smoothed speaking momentum [0..1] */
    double             smooth_level;     /* fast-attack, smooth-release voice level */
    double             smooth_bright;    /* smoothed vocal brightness [0..1] */
    double             syllable_rate;    /* EMA syllable cadence in Hz (~0..7 Hz) */
    double             last_onset_age;   /* seconds since last syllable onset (debounce) */
    double             cadence_phase;    /* phase accumulator driven by speech rhythm */
    int                wave_origin;      /* dominant blade [0..4] that spawned the active syllable ripple */
    double             wave_age;         /* elapsed time of active travelling ripple wave */
    double             wave_strength;    /* amplitude [0..1] of active travelling ripple wave */
    int                eager_blade;      /* active "hand-raise" petal popping out eagerly on a syllable */
    double             eager_age;        /* elapsed seconds since eager blade popped */
    double             eager_amp;        /* strength [0..1] of eager blade pop */
    double             surge_cooldown;   /* debounce between celebratory 72-degree surge twirls */
    double             twirl_target;     /* cumulative 72-degree (2*PI/5) celebratory twirl angle */
    double             wait_ripple_age;  /* periodic attentive ripple during long listening pauses */
    double             scribble_phase;   /* Voice Edit live scribbling phase */
    bool               was_waiting;      /* tracks pause->speech transition for delighted Resume Perk! */
    bool               sent_celebrated;  /* one-shot proud Sent bounce after pen stroke completes */

    /* One-shot Wake ("Hey Rosie!") anticipation-then-bloom envelope */
    double             wake_age;
    bool               wake_active;

    /* Expressive character-acting springs (lean, head-shake, hop, squash-stretch, head-tilt, 72-deg twirl) */
    RosieSpring2D      lean_s;
    RosieSpring        shake_x_s;
    RosieSpring        hop_y_s;
    RosieSpring        squash_s;         /* area-preserving squash (<0) / stretch (>0) */
    RosieSpring        tilt_s;           /* playful curious head-tilt angle (radians) */
    RosieSpring        twirl_s;          /* exact 72-degree celebratory spin accumulator */
    RosieSpring        rot_boost_s;      /* smooth gliding rotational flourish */

    /* 5 identical-dynamics palette weight springs (sum == 1.0 identically at every instant -> ZERO white flash!) */
    RosieSpring        color_w_s[ROSIE_MPAL_COUNT];

    RosieSpring        bloom_s;
    RosieSpring        polish_s;
    RosieSpring        edit_s;
    RosieSpring        pause_s;
    RosieSpring        sent_s;
    RosieSpring        cancel_s;
    RosieSpring        alert_s;

    RosiePetalSoftBody petals[ROSIE_ROSE_PETALS];
} RosieMascotEngine;

/* Pure-C17 real-time 5-band vocal Goertzel filterbank + ZCR brightness analyzer (zero heap, ~0.02 ms).
 * Shared across Linux PipeWire, Windows WASAPI, and Android AudioRecord so all platforms react identically. */
void rosie_mascot_analyze_pcm(
    const float           *samples,
    size_t                 count,
    int                    sample_rate,
    double                 sensitivity,
    RosieMascotAudioFrame *out
);

/* Initialize the precision per-vertex spring rig. */
void rosie_mascot_init(RosieMascotEngine *eng, uint32_t seed);

/* Trigger a "Hey Rosie!" wake anticipation-and-bloom pop. */
void rosie_mascot_trigger_wake(RosieMascotEngine *eng);

/* Trigger a cute aperture blink (single or double blink). */
void rosie_mascot_trigger_blink(RosieMascotEngine *eng, bool double_blink);

/* Inject a subtle controlled tactile impulse into the 5 blades. */
void rosie_mascot_jiggle_kick(RosieMascotEngine *eng, double strength);

/* Human-readable short name for the current mood (e.g. "Aperture Blink", "Whisper Focus", "Scribbling"). */
const char *rosie_mascot_mood_name(RosieMascotMood mood);

/* Advance all springs, direct color interpolation, and character choreography by dt seconds. */
void rosie_mascot_step(
    RosieMascotEngine      *eng,
    const RosieMascotInput *in,
    double                  dt,
    RosieMascotPose        *out
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MASCOT_H */
