/* Pure C17 Organic Tactile Micro-Sound Synthesizer (ZERO WAV files, ZERO OS deps, ZERO heap).
 *
 * Synthesizes ultra-crisp, subtle (< 70 ms) Teenage-Engineering / Playdate-inspired modal
 * wood/glass foley cues directly into a caller-provided float32 buffer.
 */
#ifndef ROSIE_CORE_SYNTH_H
#define ROSIE_CORE_SYNTH_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SFX_SAMPLE_RATE 48000
#define ROSIE_SFX_MAX_SAMPLES 4800 /* 100 ms @ 48 kHz — fits comfortably on the stack! */

typedef enum {
    ROSIE_SFX_WAKE = 0,  /* Warm ascending two-droplet marimba ("Hey Rosie!") */
    ROSIE_SFX_START,     /* Soft tactile woody tap + subtle upward pop (Start recording) */
    ROSIE_SFX_PAUSE,     /* Calm descending double-tap (Pause) */
    ROSIE_SFX_SENT,      /* Crisp joyful harmonic glass chime (Delivered ✓) */
    ROSIE_SFX_CANCEL,    /* Muted low wooden thud (Cancelled ×) */
    ROSIE_SFX_TRANSLATE, /* Airy two-tone crystalline shimmer (Translate mode start) */
    ROSIE_SFX_HIDE,      /* Ultra-subtle soft descending wooden breath (Overlay dismiss / Esc) */
    ROSIE_SFX_UNLOCK,    /* Warm rising wild-rose triad (Owner recognized / unlocked) */
    ROSIE_SFX_LOCK,      /* Crisp tactile mechanical latch click (Incognito / Panic Lock) */
    ROSIE_SFX_COSPEAKER, /* Soft neutral wooden blip (Co-speaker chime-in detected) */
    ROSIE_SFX_APPROVAL,  /* Gentle expectant two-note glass chime (Tier-2 confirmation needed) */
} RosieSfxKind;

/* Render `kind` into `out_pcm[0..cap)` at `sample_rate` Hz scaled by `volume` in [0..1].
 * Returns the exact number of samples written (0 if volume <= 0 or invalid args).
 */
size_t rosie_synth_render(
    RosieSfxKind kind,
    float       *out_pcm,
    size_t       cap,
    int          sample_rate,
    double       volume
);

/* Convenience helper: synthesize `kind` onto the stack and play via rosie_sound_backend(). */
void rosie_synth_play(RosieSfxKind kind, double volume);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SYNTH_H */
