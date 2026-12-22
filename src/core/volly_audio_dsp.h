/* Pure C17 Audio Front-End DSP for Speech Recognition (16 kHz mono F32 PCM).
 *
 * Applies lightweight (<1 ms) studio conditioning before Gemma 4 Audio encoding:
 *  1. 2nd-order Butterworth 80 Hz high-pass filter (removes AC hum, fan rumble, desk thumps)
 *  2. Energy-based VAD leading/trailing silence trim (140 ms lead / 160 ms trail padding)
 *  3. Long internal pause compression (>850 ms dead air -> 350 ms with 15 ms cosine crossfade)
 *  4. Speech-only RMS loudness normalization (-18 dBFS target, max +18 dB) + soft-knee limiter
 */
#ifndef VOLLY_AUDIO_DSP_H
#define VOLLY_AUDIO_DSP_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    double noise_gate_db;         /* speech detection floor (default -36.0 dBFS) */
    double target_rms_db;         /* target speech RMS loudness (default -18.0 dBFS) */
    double max_gain_db;           /* cap gain boost so silence isn't amplified (default +18.0 dB) */
    bool   enable_hpf;            /* 80 Hz 2nd-order Butterworth HPF */
    bool   enable_denoise;        /* lightweight 256-pt STFT Wiener stationary noise suppressor */
    bool   enable_norm;           /* speech-only RMS normalization + soft limiter */
    bool   enable_vad_trim;       /* trim leading/trailing dead air */
    bool   enable_pause_compress; /* compress internal silence > 850 ms -> 350 ms */
} VollyAudioDspOpts;

typedef struct {
    double in_secs;
    double out_secs;
    double speech_rms_db;
    double applied_gain_db;
    bool   has_speech;
} VollyAudioDspStats;

VollyAudioDspOpts volly_audio_dsp_default_opts(double config_noise_gate_db);

/* Process 16 kHz mono F32 PCM. Returns newly allocated float buffer (caller must free()),
 * or NULL if `in_len == 0` or allocation fails. Sets `*out_len` and optional `*stats_out`.
 */
float *volly_audio_dsp_process(
    const float             *in_pcm,
    size_t                   in_len,
    int                      sample_rate,
    const VollyAudioDspOpts *opts,
    size_t                  *out_len,
    VollyAudioDspStats      *stats_out
);

/* 3-Zone Adaptive Pause-Based Background Chunker (shared by Linux & Windows ASR):
 *  - Zone 1 (0..9 s)  : never splits (short dictations stay 100% atomic)
 *  - Zone 2 (9..24 s) : splits cleanly on natural sentence pause (>= 700 ms quiet)
 *  - Zone 3 (24..32 s): aggressively hunts for any clause micro-breath (240 ms -> 120 ms)
 *  - Hard cap (>=32 s): splits at the quietest 100 ms valley in the last 6 s
 */
typedef struct {
    bool        should_split;
    size_t      split_sample; /* absolute index into pcm[] where the chunk should end */
    const char *reason;       /* "sentence-pause" | "aggressive-breath" | "hard-cap" | NULL */
} VollyChunkDecision;

VollyChunkDecision volly_audio_chunker_check(
    const float *pcm,
    size_t       pcm_len,
    size_t       committed_samples,
    int          sample_rate,
    double       noise_gate_db
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_AUDIO_DSP_H */
