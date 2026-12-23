/* Pure C17 Platform-Agnostic Architectural Wild-Rose Aperture — Playful Soul v2 (ZERO GLib/GTK/Cairo/Win32).
 *
 * 100% solid monolithic 5-blade vector geometry (passes 1-color ink test down to 16x16) with
 * Apple-calibrated per-vertex springs (zeta ~ 0.56..0.78), zero-flash continuous color-spring
 * interpolation, real 5-band Goertzel vocal spectral analysis, and Pixar "Luxo Jr." character
 * acting (squash-and-stretch, aperture blinks, ear-perk tilts, eager hand-raise petals, joyful
 * 72-degree surge twirls, peek-left/right waiting, proud Sent bounce, and voice-reactive Edit scribble).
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

/* 5 semantic palette slots whose springs always sum to 1.0 (zero white flash on ANY transition!). */
enum {
    VOLLY_MPAL_ROSE  = 0, /* Wild Rose Crimson (or custom theme primary) */
    VOLLY_MPAL_GOLD  = 1, /* Voice Edit warm editorial gold */
    VOLLY_MPAL_CHALK = 2, /* Paused crisp chalk white */
    VOLLY_MPAL_SAGE  = 3, /* Sent fresh botanical sage */
    VOLLY_MPAL_AMBER = 4, /* Alert crisp amber */
    VOLLY_MPAL_COUNT = 5,
};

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

/* Expressive energy preset (both keep identical clean monolithic silhouette). */
typedef enum {
    VOLLY_PERSONALITY_PLAYFUL = 0, /* Bouncier hops, aperture blinks, ear-perk tilts, 72-deg twirls, scribbling nib */
    VOLLY_PERSONALITY_CALM,        /* Restrained Swiss precision with gentle breathing & acoustic bloom */
} VollyMascotPersonality;

/* Sub-behavior mood reported cleanly for UI inspection / telemetry. */
typedef enum {
    VOLLY_MOOD_REST = 0,
    VOLLY_MOOD_BLINK,
    VOLLY_MOOD_GLANCE,
    VOLLY_MOOD_STRETCH,
    VOLLY_MOOD_BREEZE,
    VOLLY_MOOD_WAKE_PERK,
    VOLLY_MOOD_WHISPER,
    VOLLY_MOOD_SPEAKING,
    VOLLY_MOOD_RAPID,
    VOLLY_MOOD_SURGE,
    VOLLY_MOOD_WAITING,
    VOLLY_MOOD_PEEKING,
    VOLLY_MOOD_ORBIT,
    VOLLY_MOOD_EDIT,
    VOLLY_MOOD_SCRIBBLE,
    VOLLY_MOOD_PAUSED,
    VOLLY_MOOD_SENT,
    VOLLY_MOOD_CANCELLED,
    VOLLY_MOOD_ALERT,
} VollyMascotMood;

/* Output of pure-C17 real-time 5-band vocal spectral analyzer (Goertzel filterbank + ZCR brightness). */
typedef struct {
    double voice_level;                    /* [0..1] calibrated RMS loudness */
    double voice_peak;                     /* [0..1] fast syllable transient */
    double voice_brightness;               /* [0..1] spectral brightness (0=warm hum/vowel, 1=crisp consonant) */
    double band_energy[VOLLY_ROSE_PETALS]; /* [0..1] 5 vocal harmonic bands: 190, 460, 960, 1950, 3700 Hz */
} VollyMascotAudioFrame;

typedef struct {
    VollyMascotState       state;
    VollyMascotPersonality personality;
    double                 voice_level;                    /* [0..1] live mic loudness */
    double                 voice_peak;                     /* [0..1] fast syllable transient */
    double                 voice_brightness;               /* [0..1] spectral brightness / ZCR */
    double                 band_energy[VOLLY_ROSE_PETALS]; /* [0..1] 5 vocal harmonic bands */
    bool                   wake_pulse;                     /* one-shot "Hey Volly!" anticipation + bloom */
    bool                   blink_pulse;                    /* one-shot cute aperture blink */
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

    /* Continuous direct color interpolation (zero white flash across ANY state transition!) */
    double           color_w[VOLLY_MPAL_COUNT]; /* normalized palette weights summing to 1.0 */
    double           accent_rgb[3];             /* ready-to-use default editorial RGB [0..1] */

    /* State blend weights */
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

    /* One-shot Wake ("Hey Volly!") anticipation-then-bloom envelope */
    double             wake_age;
    bool               wake_active;

    /* Expressive character-acting springs (lean, head-shake, hop, squash-stretch, head-tilt, 72-deg twirl) */
    VollySpring2D      lean_s;
    VollySpring        shake_x_s;
    VollySpring        hop_y_s;
    VollySpring        squash_s;         /* area-preserving squash (<0) / stretch (>0) */
    VollySpring        tilt_s;           /* playful curious head-tilt angle (radians) */
    VollySpring        twirl_s;          /* exact 72-degree celebratory spin accumulator */
    VollySpring        rot_boost_s;      /* smooth gliding rotational flourish */

    /* 5 identical-dynamics palette weight springs (sum == 1.0 identically at every instant -> ZERO white flash!) */
    VollySpring        color_w_s[VOLLY_MPAL_COUNT];

    VollySpring        bloom_s;
    VollySpring        polish_s;
    VollySpring        edit_s;
    VollySpring        pause_s;
    VollySpring        sent_s;
    VollySpring        cancel_s;
    VollySpring        alert_s;

    VollyPetalSoftBody petals[VOLLY_ROSE_PETALS];
} VollyMascotEngine;

/* Pure-C17 real-time 5-band vocal Goertzel filterbank + ZCR brightness analyzer (zero heap, ~0.02 ms).
 * Shared across Linux PipeWire, Windows WASAPI, and Android AudioRecord so all platforms react identically. */
void volly_mascot_analyze_pcm(
    const float           *samples,
    size_t                 count,
    int                    sample_rate,
    double                 sensitivity,
    VollyMascotAudioFrame *out
);

/* Initialize the precision per-vertex spring rig. */
void volly_mascot_init(VollyMascotEngine *eng, uint32_t seed);

/* Trigger a "Hey Volly!" wake anticipation-and-bloom pop. */
void volly_mascot_trigger_wake(VollyMascotEngine *eng);

/* Trigger a cute aperture blink (single or double blink). */
void volly_mascot_trigger_blink(VollyMascotEngine *eng, bool double_blink);

/* Inject a subtle controlled tactile impulse into the 5 blades. */
void volly_mascot_jiggle_kick(VollyMascotEngine *eng, double strength);

/* Human-readable short name for the current mood (e.g. "Aperture Blink", "Whisper Focus", "Scribbling"). */
const char *volly_mascot_mood_name(VollyMascotMood mood);

/* Advance all springs, direct color interpolation, and character choreography by dt seconds. */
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
