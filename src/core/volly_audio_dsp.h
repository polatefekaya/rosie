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

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_AUDIO_DSP_H */
