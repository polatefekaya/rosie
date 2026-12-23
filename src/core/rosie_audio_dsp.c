/* Pure C17 Audio Front-End DSP for Speech Recognition (zero external deps). */
#include "rosie_audio_dsp.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

RosieAudioDspOpts rosie_audio_dsp_default_opts(double config_noise_gate_db) {
    /* Use a conservative VAD floor 4 dB below HUD gate so soft word onsets/plosives are never clipped. */
    double gate = (config_noise_gate_db >= -70.0 && config_noise_gate_db <= -10.0)
        ? (config_noise_gate_db - 4.0)
        : -38.0;
    if (gate < -58.0) gate = -58.0;
    RosieAudioDspOpts o = {
        .noise_gate_db         = gate,
        .target_rms_db         = -18.0,
        .max_gain_db           = 18.0,
        .enable_hpf            = true,
        .enable_denoise        = true,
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

/* Tiny zero-dep 256-point Radix-2 Cooley-Tukey FFT (stack-only, ~4 KB) */
#define DSP_FFT_N 256u
#define DSP_FFT_HOP 128u
#define DSP_FFT_BINS (DSP_FFT_N / 2u + 1u)

static void fft256(float *re, float *im, bool inverse) {
    /* Bit-reversal permutation */
    for (size_t i = 1, j = 0; i < DSP_FFT_N; i++) {
        size_t bit = DSP_FFT_N >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float tr = re[i]; re[i] = re[j]; re[j] = tr;
            float ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    const float sign = inverse ? 1.0f : -1.0f;
    for (size_t len = 2; len <= DSP_FFT_N; len <<= 1) {
        double ang = (double)sign * 2.0 * M_PI / (double)len;
        float wlen_r = (float)cos(ang);
        float wlen_i = (float)sin(ang);
        size_t half = len >> 1;
        for (size_t i = 0; i < DSP_FFT_N; i += len) {
            float wr = 1.0f, wi = 0.0f;
            for (size_t j = 0; j < half; j++) {
                float ur = re[i + j];
                float ui = im[i + j];
                float vr = re[i + j + half] * wr - im[i + j + half] * wi;
                float vi = re[i + j + half] * wi + im[i + j + half] * wr;
                re[i + j]        = ur + vr;
                im[i + j]        = ui + vi;
                re[i + j + half] = ur - vr;
                im[i + j + half] = ui - vi;
                float nwr = wr * wlen_r - wi * wlen_i;
                wi = wr * wlen_i + wi * wlen_r;
                wr = nwr;
            }
        }
    }
    if (inverse) {
        const float inv = 1.0f / (float)DSP_FFT_N;
        for (size_t i = 0; i < DSP_FFT_N; i++) {
            re[i] *= inv;
            im[i] *= inv;
        }
    }
}

/* Gentle STFT Wiener stationary noise suppressor (removes fan hum, AC hiss, room rumble
 * without introducing metallic/underwater artifacts; floor = -13 dB).
 */
static void apply_spectral_denoise(
    float               *buf,
    size_t               n,
    const unsigned char *speech_20ms,
    size_t               n_20ms_frames,
    size_t               hop_20ms
) {
    if (!buf || n < DSP_FFT_N * 2u || !speech_20ms || n_20ms_frames < 4u || hop_20ms == 0) return;

    /* Precompute periodic Hann window (50% overlap sums cleanly to 1.0!) */
    float win[DSP_FFT_N];
    for (size_t i = 0; i < DSP_FFT_N; i++) {
        win[i] = 0.5f * (1.0f - cosf((float)(2.0 * M_PI * (double)i / (double)DSP_FFT_N)));
    }

    /* Pass 1: Estimate stationary noise PSD from non-speech frames */
    float noise_psd[DSP_FFT_BINS];
    memset(noise_psd, 0, sizeof(noise_psd));
    size_t noise_frames = 0;

    float re[DSP_FFT_N], im[DSP_FFT_N];
    for (size_t pos = 0; pos + DSP_FFT_N <= n; pos += DSP_FFT_HOP) {
        size_t f20 = (pos + DSP_FFT_HOP) / hop_20ms;
        if (f20 < n_20ms_frames && speech_20ms[f20]) continue;
        for (size_t i = 0; i < DSP_FFT_N; i++) {
            re[i] = buf[pos + i] * win[i];
            im[i] = 0.0f;
        }
        fft256(re, im, false);
        for (size_t k = 0; k < DSP_FFT_BINS; k++) {
            noise_psd[k] += re[k] * re[k] + im[k] * im[k];
        }
        noise_frames++;
    }
    /* Skip denoising if clip has no quiet frames (pure continuous speech) */
    if (noise_frames < 3u) return;
    float inv_nf = 1.0f / (float)noise_frames;
    float total_noise = 0.0f;
    for (size_t k = 0; k < DSP_FFT_BINS; k++) {
        noise_psd[k] *= inv_nf;
        total_noise += noise_psd[k];
    }
    /* Skip if recording is already studio-clean silence floor */
    if (total_noise < 1e-7f) return;

    float *ola = (float *)calloc(n, sizeof(float));
    if (!ola) return;

    /* Pass 2: Overlap-add soft Wiener attenuation with temporal gain smoothing */
    float prev_gain[DSP_FFT_BINS];
    for (size_t k = 0; k < DSP_FFT_BINS; k++) prev_gain[k] = 1.0f;

    const float alpha = 1.35f;  /* mild over-subtraction */
    const float floor_g = 0.22f; /* -13 dB max attenuation -> preserves natural voice warmth */

    for (size_t pos = 0; pos + DSP_FFT_N <= n; pos += DSP_FFT_HOP) {
        for (size_t i = 0; i < DSP_FFT_N; i++) {
            re[i] = buf[pos + i] * win[i];
            im[i] = 0.0f;
        }
        fft256(re, im, false);

        for (size_t k = 0; k < DSP_FFT_BINS; k++) {
            float p = re[k] * re[k] + im[k] * im[k];
            float g = 1.0f;
            if (p > 1e-12f) {
                float clean_p = p - alpha * noise_psd[k];
                g = (clean_p > 0.0f) ? sqrtf(clean_p / p) : floor_g;
                if (g < floor_g) g = floor_g;
                if (g > 1.0f) g = 1.0f;
            } else {
                g = floor_g;
            }
            /* Smooth gain across frames to eliminate musical noise chirps */
            float sm_g = 0.35f * prev_gain[k] + 0.65f * g;
            prev_gain[k] = sm_g;

            re[k] *= sm_g;
            im[k] *= sm_g;
            if (k > 0 && k < DSP_FFT_N / 2u) {
                size_t mk = DSP_FFT_N - k;
                re[mk] *= sm_g;
                im[mk] *= sm_g;
            }
        }

        fft256(re, im, true);
        for (size_t i = 0; i < DSP_FFT_N; i++) {
            ola[pos + i] += re[i];
        }
    }

    /* Copy interior denoised region cleanly (keep tiny edges intact to avoid boundary fade) */
    if (n > DSP_FFT_N) {
        memcpy(buf + DSP_FFT_HOP, ola + DSP_FFT_HOP, (n - DSP_FFT_N) * sizeof(float));
    }
    free(ola);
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

float *rosie_audio_dsp_process(
    const float             *in_pcm,
    size_t                   in_len,
    int                      sample_rate,
    const RosieAudioDspOpts *opts_in,
    size_t                  *out_len,
    RosieAudioDspStats      *stats_out
) {
    if (out_len) *out_len = 0;
    if (stats_out) memset(stats_out, 0, sizeof(*stats_out));
    if (!in_pcm || in_len == 0 || sample_rate <= 0) return NULL;

    RosieAudioDspOpts o = opts_in ? *opts_in : rosie_audio_dsp_default_opts(-32.0);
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

    /* 2b. Gentle STFT Wiener stationary noise suppression (strips fans, AC hum, café hiss) */
    if (o.enable_denoise && has_speech) {
        apply_spectral_denoise(work, in_len, speech, n_frames, hop);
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

/* Locate the quietest 100 ms valley inside pcm[lo..hi] (used for click-free word-boundary cuts). */
static size_t find_quietest_valley(const float *pcm, size_t lo, size_t hi, int sample_rate) {
    const size_t win = (size_t)(sample_rate / 10); /* 100 ms */
    if (hi <= lo + win) return hi;
    const size_t step = (win / 4 > 0) ? (win / 4) : 1; /* 25 ms stride */
    double best_e   = 1e30;
    size_t best_pos = hi;
    for (size_t pos = lo; pos + win <= hi; pos += step) {
        double sum_sq = 0.0;
        for (size_t i = 0; i < win; i++) {
            double s = (double)pcm[pos + i];
            sum_sq += s * s;
        }
        if (sum_sq < best_e) {
            best_e   = sum_sq;
            best_pos = pos + win / 2;
        }
    }
    return best_pos;
}

RosieChunkDecision rosie_audio_chunker_check(
    const float *pcm,
    size_t       pcm_len,
    size_t       committed_samples,
    int          sample_rate,
    double       noise_gate_db
) {
    RosieChunkDecision dec = { .should_split = false, .split_sample = committed_samples, .reason = NULL };
    if (!pcm || sample_rate <= 0 || pcm_len <= committed_samples) return dec;

    const size_t span = pcm_len - committed_samples;
    const double span_s = (double)span / (double)sample_rate;

    /* Zone 0: < 3.5 s -> never interrupt brief single-shot commands or short phrases. */
    if (span_s < 3.5) return dec;

    const float *seg = pcm + committed_samples;
    const size_t hop = (size_t)(sample_rate / 50); /* 20 ms frames */
    const size_t nf  = span / hop;
    if (nf < 25) return dec;

    /* Measure active speech reference & noise floor in the uncommitted span using 20 ms frames.
     * Sample up to 640 evenly spaced frames (zero heap allocation!).
     */
    double peak_rms = 0.0;
    double quiet_sum = 0.0;
    size_t quiet_cnt = 0;
    double cfg_thr = pow(10.0, ((noise_gate_db >= -70.0 && noise_gate_db <= -10.0) ? (noise_gate_db - 4.0) : -38.0) / 20.0);

    size_t stride = (nf > 400) ? (nf / 400) : 1;
    for (size_t f = 0; f < nf; f += stride) {
        double r = frame_rms(seg + f * hop, hop);
        if (r > peak_rms) peak_rms = r;
    }

    /* Adaptive silence threshold: safe against quiet mics while ignoring room hum. */
    double thr = peak_rms * 0.085;
    if (thr < cfg_thr * 0.55) thr = cfg_thr * 0.55;
    if (thr > cfg_thr * 1.4)  thr = cfg_thr * 1.4;
    if (thr < 0.0020)         thr = 0.0020;

    /* Require at least 1.5 s of actual speech in this span before committing a background chunk. */
    size_t active_f = 0;
    for (size_t f = 0; f < nf; f += stride) {
        double r = frame_rms(seg + f * hop, hop);
        if (r >= thr) {
            active_f += stride;
        } else {
            quiet_sum += r;
            quiet_cnt++;
        }
    }
    (void)quiet_sum; (void)quiet_cnt;
    if (active_f < 75) return dec; /* < 1.5 s of speech -> probably silence, don't chunk */

    /* Measure continuous trailing silence at the live edge (scan back up to 2.0 s). */
    size_t max_scan_f = (nf < 100) ? nf : 100;
    size_t trail_quiet_f = 0;
    for (size_t k = 0; k < max_scan_f; k++) {
        size_t f = nf - 1 - k;
        double r = frame_rms(seg + f * hop, hop);
        if (r < thr) trail_quiet_f++;
        else break;
    }
    double trail_ms = (double)trail_quiet_f * 20.0;

    /* Zone 1 (3.5 s .. 6.0 s): Thinking wait/stop (>= 950 ms silence) -> process immediately while user thinks! */
    if (span_s < 6.0) {
        if (trail_ms >= 950.0) {
            size_t quiet_start = (trail_quiet_f < nf) ? (committed_samples + (nf - trail_quiet_f) * hop) : committed_samples;
            size_t cut = quiet_start + (size_t)(sample_rate * 22 / 100);
            if (cut > pcm_len) cut = pcm_len;
            dec.should_split = true;
            dec.split_sample = cut;
            dec.reason       = "thinking-pause";
        }
        return dec;
    }

    /* Zone 2 (6.0 s .. 20.0 s): Natural end-of-sentence pause (>= 580 ms). */
    if (span_s < 20.0) {
        if (trail_ms >= 580.0) {
            size_t quiet_start = (trail_quiet_f < nf) ? (committed_samples + (nf - trail_quiet_f) * hop) : committed_samples;
            /* Cut safely inside the pause (leaving ~220 ms hangover on the committed chunk). */
            size_t cut = quiet_start + (size_t)(sample_rate * 22 / 100);
            if (cut > pcm_len) cut = pcm_len;
            dec.should_split = true;
            dec.split_sample = cut;
            dec.reason       = "sentence-pause";
        }
        return dec;
    }

    /* Zone 3 (20.0 s .. 28.0 s): Aggressive micro-breath hunt!
     * Required pause relaxes smoothly from 260 ms at 20 s down to 120 ms at 28 s,
     * AND also scans the most recent 2.5 s window for any dip meeting that threshold
     * so we catch a breath even if the next word already began!
     */
    if (span_s < 28.0) {
        double t = (span_s - 20.0) / 8.0; /* 0.0 -> 1.0 */
        double need_ms = 260.0 - 140.0 * t; /* 260 ms -> 120 ms */
        size_t need_f  = (size_t)ceil(need_ms / 20.0);

        /* First check live trailing pause */
        if (trail_quiet_f >= need_f) {
            size_t quiet_start = committed_samples + (nf - trail_quiet_f) * hop;
            size_t cut = quiet_start + (trail_quiet_f * hop) / 2;
            if (cut > pcm_len) cut = pcm_len;
            dec.should_split = true;
            dec.split_sample = cut;
            dec.reason       = "aggressive-breath";
            return dec;
        }

        /* Also scan back up to 2.5 s (125 frames) for the latest micro-breath valley >= need_f */
        size_t look_f = (nf > 125) ? 125 : nf;
        size_t run = 0;
        for (size_t k = 0; k < look_f; k++) {
            size_t f = nf - 1 - k;
            double r = frame_rms(seg + f * hop, hop);
            if (r < thr * 1.25) {
                run++;
                if (run >= need_f) {
                    /* Found a clean micro-breath ending at frame (f + run - 1), centered at (f + run/2). */
                    size_t mid_f = f + run / 2;
                    dec.should_split = true;
                    dec.split_sample = committed_samples + mid_f * hop;
                    dec.reason       = "aggressive-breath";
                    return dec;
                }
            } else {
                run = 0;
            }
        }
        return dec;
    }

    /* Zone 4 (>= 28.0 s): Hard upper-bound safety cap — cut at the quietest 100 ms valley in the last 6 s! */
    size_t look_back = (size_t)sample_rate * 6;
    size_t lo = (span > look_back) ? (pcm_len - look_back) : (committed_samples + span / 2);
    dec.should_split = true;
    dec.split_sample = find_quietest_valley(pcm, lo, pcm_len, sample_rate);
    dec.reason       = "hard-cap";
    return dec;
}
