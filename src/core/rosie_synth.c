/* Pure C17 Modal-Resonator Tactile Foley Synthesizer implementation (zero heap, zero WAV bloat).
 *
 * Uses short damped harmonic partials with smooth 1.5 ms raised-cosine attack envelopes so
 * every cue sounds warm, wooden/glassy, click-free, and refined — never harsh beeps!
 */
#include "rosie_synth.h"

#include "rosie_sound.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static double sclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

/* Add one warm modal tone with optional subtle pitch glide and 2nd/3rd glassy overtones. */
static void add_modal_note(
    float  *buf,
    size_t  n,
    int     sr,
    double  t_start,
    double  f0,
    double  f1,
    double  decay_s,
    double  amp,
    double  overtone_mix
) {
    double phase = 0.0;
    double phase2 = 0.0;
    const double attack_s = 0.0018; /* 1.8 ms raised-cosine onset prevents speaker click */
    double dt = 1.0 / (double)sr;

    size_t i0 = (size_t)(t_start * (double)sr);
    if (i0 >= n) return;

    for (size_t i = i0; i < n; i++) {
        double t = (double)(i - i0) * dt;
        double env = exp(-t / decay_s);
        if (env < 1e-4) break;
        if (t < attack_s) {
            env *= 0.5 * (1.0 - cos((t / attack_s) * M_PI));
        }

        /* Smooth exponential pitch glide for tactile organic bounce */
        double glide = 1.0 - exp(-t / (decay_s * 0.45));
        double freq  = f0 + (f1 - f0) * glide;
        phase  += 2.0 * M_PI * freq * dt;
        phase2 += 2.0 * M_PI * (freq * 2.756) * dt; /* marimba/glass non-integer bar mode! */

        double s = sin(phase) + overtone_mix * exp(-t / (decay_s * 0.35)) * sin(phase2);
        buf[i] += (float)(s * env * amp);
    }
}

size_t rosie_synth_render(
    RosieSfxKind kind,
    float       *out_pcm,
    size_t       cap,
    int          sample_rate,
    double       volume
) {
    if (!out_pcm || cap == 0 || sample_rate < 8000) return 0;
    double vol = sclamp(volume, 0.0, 1.0);
    if (vol <= 0.005) return 0;

    double dur_s = 0.045;
    switch (kind) {
        case ROSIE_SFX_WAKE:      dur_s = 0.072; break;
        case ROSIE_SFX_START:     dur_s = 0.032; break;
        case ROSIE_SFX_PAUSE:     dur_s = 0.056; break;
        case ROSIE_SFX_SENT:      dur_s = 0.082; break;
        case ROSIE_SFX_CANCEL:    dur_s = 0.042; break;
        case ROSIE_SFX_TRANSLATE: dur_s = 0.068; break;
        case ROSIE_SFX_HIDE:      dur_s = 0.030; break;
        case ROSIE_SFX_UNLOCK:    dur_s = 0.064; break;
        case ROSIE_SFX_LOCK:      dur_s = 0.028; break;
        case ROSIE_SFX_COSPEAKER: dur_s = 0.034; break;
        case ROSIE_SFX_APPROVAL:  dur_s = 0.070; break;
    }

    size_t n = (size_t)(dur_s * (double)sample_rate);
    if (n > cap) n = cap;
    memset(out_pcm, 0, n * sizeof(float));

    /* Restrained master gain (~0.32 peak at vol=1.0) so tactile foley never startles! */
    double g = 0.32 * vol;

    switch (kind) {
        case ROSIE_SFX_WAKE:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 620.0,  660.0, 0.018, g * 0.72, 0.24);
            add_modal_note(out_pcm, n, sample_rate, 0.022, 920.0,  990.0, 0.024, g * 0.88, 0.28);
            break;
        case ROSIE_SFX_START:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 410.0,  560.0, 0.011, g * 0.82, 0.22);
            break;
        case ROSIE_SFX_PAUSE:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 520.0,  480.0, 0.013, g * 0.68, 0.16);
            add_modal_note(out_pcm, n, sample_rate, 0.018, 390.0,  360.0, 0.016, g * 0.62, 0.12);
            break;
        case ROSIE_SFX_SENT:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 740.0,  784.0, 0.019, g * 0.72, 0.26);
            add_modal_note(out_pcm, n, sample_rate, 0.024, 1108.0, 1175.0, 0.028, g * 0.90, 0.32);
            break;
        case ROSIE_SFX_CANCEL:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 270.0,  185.0, 0.014, g * 0.78, 0.10);
            break;
        case ROSIE_SFX_TRANSLATE:
            add_modal_note(out_pcm, n, sample_rate, 0.000, 540.0,  587.0, 0.016, g * 0.68, 0.30);
            add_modal_note(out_pcm, n, sample_rate, 0.019, 810.0,  880.0, 0.024, g * 0.80, 0.34);
            break;
        case ROSIE_SFX_HIDE:
            /* Feather-light descending wooden tuck — calm & unobtrusive on Esc dismiss */
            add_modal_note(out_pcm, n, sample_rate, 0.000, 350.0,  235.0, 0.009, g * 0.56, 0.08);
            break;
        case ROSIE_SFX_UNLOCK:
            /* Warm rising wild-rose triad — subtle personal recognition cue */
            add_modal_note(out_pcm, n, sample_rate, 0.000, 523.25, 540.0, 0.015, g * 0.58, 0.22);
            add_modal_note(out_pcm, n, sample_rate, 0.014, 659.25, 675.0, 0.018, g * 0.66, 0.25);
            add_modal_note(out_pcm, n, sample_rate, 0.028, 783.99, 800.0, 0.022, g * 0.72, 0.28);
            break;
        case ROSIE_SFX_LOCK:
            /* Crisp tactile double-latch click — Incognito / Panic Lock seal */
            add_modal_note(out_pcm, n, sample_rate, 0.000, 620.0,  310.0, 0.006, g * 0.64, 0.14);
            add_modal_note(out_pcm, n, sample_rate, 0.011, 380.0,  210.0, 0.008, g * 0.72, 0.10);
            break;
        case ROSIE_SFX_COSPEAKER:
            /* Neutral soft wooden tap — polite cue when a co-speaker chimes in */
            add_modal_note(out_pcm, n, sample_rate, 0.000, 480.0,  510.0, 0.011, g * 0.50, 0.16);
            break;
        case ROSIE_SFX_APPROVAL:
            /* Expectant rising glass fifth — Tier-2 confirmation needed */
            add_modal_note(out_pcm, n, sample_rate, 0.000, 587.33, 587.33, 0.016, g * 0.64, 0.28);
            add_modal_note(out_pcm, n, sample_rate, 0.024, 880.00, 910.00, 0.026, g * 0.78, 0.34);
            break;
    }

    /* Gentle 2 ms fade-out tail + soft saturation clamp */
    size_t tail = (size_t)(0.002 * (double)sample_rate);
    if (tail > n) tail = n;
    for (size_t i = 0; i < tail; i++) {
        double w = (double)(tail - 1 - i) / (double)(tail > 1 ? tail - 1 : 1);
        out_pcm[n - tail + i] *= (float)w;
    }
    for (size_t i = 0; i < n; i++) {
        out_pcm[i] = (float)sclamp((double)out_pcm[i], -0.95, 0.95);
    }
    return n;
}

void rosie_synth_play(RosieSfxKind kind, double volume) {
    const RosieSoundBackend *sb = rosie_sound_backend();
    if (!sb || !sb->play_pcm) return;
    float pcm[ROSIE_SFX_MAX_SAMPLES];
    size_t n = rosie_synth_render(kind, pcm, ROSIE_SFX_MAX_SAMPLES, ROSIE_SFX_SAMPLE_RATE, volume);
    if (n > 0) {
        sb->play_pcm(pcm, n, ROSIE_SFX_SAMPLE_RATE);
    }
}
