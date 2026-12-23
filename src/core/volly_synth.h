/* Pure C17 Organic Tactile Micro-Sound Synthesizer (ZERO WAV files, ZERO OS deps, ZERO heap).
 *
 * Synthesizes ultra-crisp, subtle (< 70 ms) Teenage-Engineering / Playdate-inspired modal
 * wood/glass foley cues directly into a caller-provided float32 buffer.
 */
#ifndef VOLLY_CORE_SYNTH_H
#define VOLLY_CORE_SYNTH_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_SFX_SAMPLE_RATE 48000
#define VOLLY_SFX_MAX_SAMPLES 4800 /* 100 ms @ 48 kHz — fits comfortably on the stack! */

typedef enum {
    VOLLY_SFX_WAKE = 0,  /* Warm ascending two-droplet marimba ("Hey Volly!") */
    VOLLY_SFX_START,     /* Soft tactile woody tap + subtle upward pop (Start recording) */
    VOLLY_SFX_PAUSE,     /* Calm descending double-tap (Pause) */
    VOLLY_SFX_SENT,      /* Crisp joyful harmonic glass chime (Delivered ✓) */
    VOLLY_SFX_CANCEL,    /* Muted low wooden thud (Cancelled ×) */
    VOLLY_SFX_TRANSLATE, /* Airy two-tone crystalline shimmer (Translate mode start) */
} VollySfxKind;

/* Render `kind` into `out_pcm[0..cap)` at `sample_rate` Hz scaled by `volume` in [0..1].
 * Returns the exact number of samples written (0 if volume <= 0 or invalid args).
 */
size_t volly_synth_render(
    VollySfxKind kind,
    float       *out_pcm,
    size_t       cap,
    int          sample_rate,
    double       volume
);

/* Convenience helper: synthesize `kind` onto the stack and play via volly_sound_backend(). */
void volly_synth_play(VollySfxKind kind, double volume);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_SYNTH_H */
