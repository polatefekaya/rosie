/* Pure C17 Audio Front-End DSP for Speech Recognition (zero external deps). */
#include "volly_audio_dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

VollyAudioDspOpts volly_audio_dsp_default_opts(double config_noise_gate_db) {
    /* Use a conservative VAD floor 4 dB below HUD gate so soft word onsets/plosives are never clipped. */
    double gate = (config_noise_gate_db >= -70.0 && config_noise_gate_db <= -10.0)
        ? (config_noise_gate_db - 4.0)
        : -38.0;
    if (gate < -58.0) gate = -58.0;
    VollyAudioDspOpts o = {
        .noise_gate_db         = gate,
        .target_rms_db         = -18.0,
        .max_gain_db           = 18.0,
        .enable_hpf            = true,
        .enable_norm           = true,
        .enable_vad_trim       = true,
        .enable_pause_compress = true,
    };
    return o;
}

/* 2nd-order Butterworth high-pass filter (Direct Form II transposed). */
static void apply_butterworth_hpf(float *buf, size_t n, int sr, double cutoff_hz) {
    if (!buf || n < 4 || sr < 4000) return;
    double w0 = 2.0 * M_PI * cutoff_hz / (double)sr;
    double cw = cos(w0);
    double sw = sin(w0);
    double q  = 0.7071067811865475; /* 1/sqrt(2) maximally flat Butterworth */
    double alpha = sw / (2.0 * q);

    double b0 =  (1.0 + cw) * 0.5;
    double b1 = -(1.0 + cw);
    double b2 =  (1.0 + cw) * 0.5;
    double a0 =   1.0 + alpha;
    double a1 =  -2.0 * cw;
    double a2 =   1.0 - alpha;

    b0 /= a0; b1 /= a0; b2 /= a0;
    a1 /= a0; a2 /= a0;

    double z1 = 0.0, z2 = 0.0;
    for (size_t i = 0; i < n; i++) {
        double x = (double)buf[i];
        double y = b0 * x + z1;
        z1 = b1 * x - a1 * y + z2;
        z2 = b2 * x - a2 * y;
        buf[i] = (float)y;
    }
}

static double frame_rms(const float *p, size_t len) {
    if (!p || len == 0) return 0.0;
    double s = 0.0;
    for (size_t i = 0; i < len; i++) s += (double)p[i] * (double)p[i];
    return sqrt(s / (double)len);
}

static int cmp_double(const void *a, const void *b) {
    double da = *(const double *)a;
    double db = *(const double *)b;
    return (da < db) ? -1 : ((da > db) ? 1 : 0);
}

/* Soft-knee limiter above knee=0.82 approaching ceiling=0.95 (zero hard clipping distortion). */
static inline float soft_limit(float x) {
    float a = fabsf(x);
    const float knee = 0.82f;
    if (a <= knee) return x;
    const float headroom = 0.13f; /* 0.95 - 0.82 */
    float excess = (a - knee) / headroom;
    float shaped = knee + headroom * tanhf(excess);
    return (x >= 0.0f) ? shaped : -shaped;
}

float *volly_audio_dsp_process(
    const float             *in_pcm,
    size_t                   in_len,
    int                      sample_rate,
    const VollyAudioDspOpts *opts_in,
    size_t                  *out_len,
    VollyAudioDspStats      *stats_out
) {
    if (out_len) *out_len = 0;
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!in_pcm || in_len == 0 || sample_rate <= 0) return NULL;

    VollyAudioDspOpts o = opts_in ? *opts_in : volly_audio_dsp_default_opts(-32.0);
    if (stats_out) stats_out->in_secs = (double)in_len / (double)sample_rate;

    float *work = (float *)malloc(in_len * sizeof(float));
    if (!work) return NULL;
    memcpy(work, in_pcm, in_len * sizeof(float));

    /* 1. 80 Hz Butterworth High-Pass Filter */
    if (o.enable_hpf) {
        apply_butterworth_hpf(work, in_len, sample_rate, 80.0);
    }

    /* 2. Frame-wise Energy VAD (20 ms frames) using percentile noise-floor + speech-reference estimation
     * so quiet/whispered mics (-40 dBFS) and room hum never clip soft syllables!
     */
    const size_t hop = (size_t)(sample_rate / 50); /* 20 ms = 320 samples @ 16 kHz */
    size_t n_frames = (hop > 0) ? (in_len / hop) : 0;

    if (n_frames < 5) {
        if (out_len) *out_len = in_len;
        if (stats_out) {
            stats_out->out_secs   = (double)in_len / (double)sample_rate;
            stats_out->has_speech = true;
        }
        return work;
    }

    double *f_rms  = (double *)malloc(n_frames * sizeof(double));
    double *sorted = (double *)malloc(n_frames * sizeof(double));
    unsigned char *speech = (unsigned char *)calloc(n_frames, 1);
    if (!f_rms || !sorted || !speech) {
        free(f_rms);
        free(sorted);
        free(speech);
        if (out_len) *out_len = in_len;
        if (stats_out) {
            stats_out->out_secs   = (double)in_len / (double)sample_rate;
            stats_out->has_speech = true;
        }
        return work;
    }

    for (size_t f = 0; f < n_frames; f++) {
        double r = frame_rms(work + f * hop, hop);
        f_rms[f]  = r;
        sorted[f] = r;
    }
    qsort(sorted, n_frames, sizeof(double), cmp_double);

    double p10 = sorted[(n_frames * 10) / 100]; /* ambient noise floor */
    double p95 = sorted[(n_frames * 95) / 100]; /* active speech reference */
    free(sorted);

    /* Adaptive speech threshold: safely above ambient noise floor, low enough to keep soft consonants. */
    double thr_noise = p10 * 1.45;
    double thr_ref   = p95 * 0.065; /* ~ -23.7 dB below active speech */
    double thr = (thr_noise > thr_ref) ? thr_noise : thr_ref;
    if (thr < 0.0012) thr = 0.0012; /* -58 dBFS absolute floor */
    /* Require genuine SNR above ambient floor (or above configured gate) */
    double cfg_thr = pow(10.0, o.noise_gate_db / 20.0);
    if (p95 < thr * 1.5 && p95 < cfg_thr) {
        thr = cfg_thr;
    }

    size_t speech_frames = 0;
    double speech_sq_sum = 0.0;
    for (size_t f = 0; f < n_frames; f++) {
        if (f_rms[f] >= thr) {
            speech[f] = 1;
            speech_frames++;
            speech_sq_sum += f_rms[f] * f_rms[f];
        }
    }

    bool has_speech = (speech_frames >= 3); /* >= 60 ms of vocal energy */
    double speech_rms = (speech_frames > 0) ? sqrt(speech_sq_sum / (double)speech_frames) : 0.0;
    double speech_db  = (speech_rms > 1e-6) ? (20.0 * log10(speech_rms)) : -90.0;

    if (stats_out) {
        stats_out->has_speech    = has_speech;
        stats_out->speech_rms_db = speech_db;
    }

    /* 3. Speech-only RMS Loudness Normalization + Soft Limiter */
    double gain_lin = 1.0;
    if (o.enable_norm && has_speech && speech_rms > 1e-5) {
        double target_rms = pow(10.0, o.target_rms_db / 20.0);
        double max_gain   = pow(10.0, o.max_gain_db / 20.0);
        double min_gain   = pow(10.0, -12.0 / 20.0);
        gain_lin = target_rms / speech_rms;
        if (gain_lin > max_gain) gain_lin = max_gain;
        if (gain_lin < min_gain) gain_lin = min_gain;

        if (fabs(gain_lin - 1.0) > 0.04) {
            float g = (float)gain_lin;
            for (size_t i = 0; i < in_len; i++) {
                work[i] = soft_limit(work[i] * g);
            }
        }
        if (stats_out) stats_out->applied_gain_db = 20.0 * log10(gain_lin);
    }

    /* 4. Conservative VAD Trim (leading/trailing) + Long Pause Compression (>1.6 s -> 0.6 s) */
    if (!has_speech || (!o.enable_vad_trim && !o.enable_pause_compress)) {
        free(f_rms);
        free(speech);
        if (out_len) *out_len = in_len;
        if (stats_out) stats_out->out_secs = (double)in_len / (double)sample_rate;
        return work;
    }

    /* Generous hangover dilation: 220 ms (11 frames) lead + 320 ms (16 frames) trail so soft word
     * onsets/consonant releases are NEVER clipped!
     */
    unsigned char *keep = (unsigned char *)calloc(n_frames, 1);
    if (!keep) {
        free(f_rms);
        free(speech);
        if (out_len) *out_len = in_len;
        if (stats_out) stats_out->out_secs = (double)in_len / (double)sample_rate;
        return work;
    }

    const size_t lead_f  = 11; /* 220 ms */
    const size_t trail_f = 16; /* 320 ms */
    size_t first_keep = n_frames;
    size_t last_keep  = 0;

    for (size_t f = 0; f < n_frames; f++) {
        if (!speech[f]) continue;
        size_t a = (f > lead_f) ? (f - lead_f) : 0;
        size_t b = (f + trail_f + 1 < n_frames) ? (f + trail_f + 1) : n_frames;
        for (size_t k = a; k < b; k++) keep[k] = 1;
        if (a < first_keep) first_keep = a;
        if (b > last_keep)  last_keep  = b;
    }

    if (!o.enable_vad_trim) {
        first_keep = 0;
        last_keep  = n_frames;
    }

    /* Only compress genuinely long thinking pauses (>1.6 s total silence) down to ~0.6 s. */
    const size_t max_silent_gap_f  = 53; /* 1060 ms between hangover zones (~1.6 s total pause) */
    const size_t keep_silent_gap_f = 4;  /* 80 ms extra between hangovers (~0.62 s compressed pause) */

    float *out = (float *)malloc(in_len * sizeof(float));
    if (!out) {
        free(keep);
        free(f_rms);
        free(speech);
        if (out_len) *out_len = in_len;
        if (stats_out) stats_out->out_secs = (double)in_len / (double)sample_rate;
        return work;
    }

    size_t dst = 0;
    const size_t xfade = (size_t)(sample_rate * 15 / 1000); /* 15 ms smooth cosine crossfade */
    size_t f = first_keep;
    while (f < last_keep) {
        if (keep[f] || !o.enable_pause_compress) {
            size_t run_end = f + 1;
            while (run_end < last_keep && (keep[run_end] || !o.enable_pause_compress)) run_end++;
            size_t s0  = f * hop;
            size_t s1  = (run_end == n_frames) ? in_len : (run_end * hop);
            size_t len = s1 - s0;
            memcpy(out + dst, work + s0, len * sizeof(float));
            dst += len;
            f = run_end;
        } else {
            size_t gap_end = f + 1;
            while (gap_end < last_keep && !keep[gap_end]) gap_end++;
            size_t gap_f = gap_end - f;
            if (gap_f <= max_silent_gap_f) {
                size_t s0 = f * hop;
                size_t s1 = gap_end * hop;
                memcpy(out + dst, work + s0, (s1 - s0) * sizeof(float));
                dst += (s1 - s0);
            } else {
                /* Keep half of compressed pause from start of gap + half from end, crossfaded smoothly. */
                size_t half_s = (keep_silent_gap_f * hop) / 2;
                size_t head_s = (half_s + xfade);
                size_t tail_s = (half_s + xfade);
                size_t g0 = f * hop;
                size_t g1 = gap_end * hop;
                if (head_s + tail_s >= (g1 - g0)) {
                    memcpy(out + dst, work + g0, (g1 - g0) * sizeof(float));
                    dst += (g1 - g0);
                } else {
                    memcpy(out + dst, work + g0, head_s * sizeof(float));
                    /* Crossfade last `xfade` samples of head with first `xfade` samples of tail. */
                    size_t cf_start = dst + half_s;
                    const float *tail_ptr = work + (g1 - tail_s);
                    for (size_t i = 0; i < xfade; i++) {
                        double t = 0.5 * (1.0 - cos(M_PI * (double)i / (double)xfade));
                        out[cf_start + i] = (float)((1.0 - t) * (double)out[cf_start + i] + t * (double)tail_ptr[i]);
                    }
                    dst += half_s + xfade;
                    memcpy(out + dst, tail_ptr + xfade, half_s * sizeof(float));
                    dst += half_s;
                }
            }
            f = gap_end;
        }
    }

    free(keep);
    free(f_rms);
    free(speech);
    free(work);

    if (out_len) *out_len = dst;
    if (stats_out) stats_out->out_secs = (double)dst / (double)sample_rate;
    return out;
}
