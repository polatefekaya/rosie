/* Pure C17 Portable Speaker Identity, Retroactive AHC Diarization & Multi-Prototype Voiceprint Vault. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_speaker.h"
#include "core/rosie_db.h"
#include "core/rosie_sqlite_stores.h"

#include "core/rosie_base.h"

#ifdef ROSIE_HAS_ONNX
#include <onnxruntime_c_api.h>
#include "core/rosie_onnx.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SPK_SR        16000
#define SPK_FFT_N     512
#define SPK_WIN_N     400  /* 25 ms @ 16 kHz */
#define SPK_HOP_N     160  /* 10 ms @ 16 kHz */
#define SPK_NUM_MELS  80

/* =========================================================================
 * Vector Helpers & Radix-2 FFT + 80-Bin Kaldi Log-Mel Filterbank
 * ========================================================================= */

float rosie_spk_cosine(const float *a, const float *b, uint32_t dim) {
    if (!a || !b || dim == 0u) return 0.0f;
    double dot = 0.0, na = 0.0, nb = 0.0;
    for (uint32_t i = 0u; i < dim; i++) {
        dot += (double)a[i] * (double)b[i];
        na  += (double)a[i] * (double)a[i];
        nb  += (double)b[i] * (double)b[i];
    }
    double denom = sqrt(na * nb);
    return (denom > 1e-9) ? (float)(dot / denom) : 0.0f;
}

static bool l2_normalize(float *v, uint32_t dim) {
    double n2 = 0.0;
    for (uint32_t i = 0u; i < dim; i++) n2 += (double)v[i] * (double)v[i];
    double n = sqrt(n2);
    if (n < 1e-8) return false;
    float inv = (float)(1.0 / n);
    for (uint32_t i = 0u; i < dim; i++) v[i] *= inv;
    return true;
}

/* In-place iterative Cooley-Tukey radix-2 FFT (`n` must be power of 2, here 512). */
static void fft_radix2(float *re, float *im, size_t n) {
    for (size_t i = 1u, j = 0u; i < n; i++) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) {
            float tr = re[i]; re[i] = re[j]; re[j] = tr;
            float ti = im[i]; im[i] = im[j]; im[j] = ti;
        }
    }
    for (size_t len = 2u; len <= n; len <<= 1) {
        double ang = -2.0 * M_PI / (double)len;
        float wlen_r = (float)cos(ang);
        float wlen_i = (float)sin(ang);
        for (size_t i = 0u; i < n; i += len) {
            float wr = 1.0f, wi = 0.0f;
            size_t half = len >> 1;
            for (size_t j = 0u; j < half; j++) {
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
}

static inline double hz_to_mel(double hz) {
    return 1127.0 * log(1.0 + hz / 700.0);
}
static inline double mel_to_hz(double mel) {
    return 700.0 * (exp(mel / 1127.0) - 1.0);
}

static bool compute_fbank80_impl(const float *pcm, size_t n, bool apply_cmvn,
                                 float **out_fbank, size_t *out_frames) {
    if (!pcm || !out_fbank || !out_frames || n < SPK_WIN_N) return false;
    *out_fbank = NULL;
    *out_frames = 0u;

    size_t n_frames = (n - SPK_WIN_N) / SPK_HOP_N + 1u;
    if (n_frames < 8u) return false;
    /* Cap at 20 seconds (2000 frames) so ONNX latency stays <25 ms even on very long segments */
    if (n_frames > 2000u) n_frames = 2000u;

    float *fb = (float *)calloc(n_frames * SPK_NUM_MELS, sizeof(float));
    if (!fb) return false;

    /* Exact Kaldi/WeSpeaker Povey window: (0.5 - 0.5*cos(2*pi*i/(N-1)))^0.85 */
    float win[SPK_WIN_N];
    for (size_t i = 0u; i < SPK_WIN_N; i++) {
        double h = 0.5 - 0.5 * cos(2.0 * M_PI * (double)i / (double)(SPK_WIN_N - 1u));
        win[i] = (h > 0.0) ? (float)pow(h, 0.85) : 0.0f;
    }

    /* Exact Kaldi continuous Mel-domain triangular filterbank (20 Hz .. 8000 Hz, 80 bins).
     * Eliminates integer FFT-bin rounding collapse in 20..600 Hz (F0 pitch + 1st formant!). */
    const size_t n_bins = SPK_FFT_N / 2u + 1u;
    double mel_pts[SPK_NUM_MELS + 2];
    const double mel_lo = hz_to_mel(20.0);
    const double mel_hi = hz_to_mel((double)SPK_SR * 0.5); /* Kaldi high_freq=0 -> Nyquist 8000 Hz */
    for (int m = 0; m < SPK_NUM_MELS + 2; m++) {
        mel_pts[m] = mel_lo + (mel_hi - mel_lo) * (double)m / (double)(SPK_NUM_MELS + 1);
    }
    double bin_mel[SPK_FFT_N / 2u + 1u];
    for (size_t k = 0u; k < n_bins; k++) {
        bin_mel[k] = hz_to_mel((double)k * (double)SPK_SR / (double)SPK_FFT_N);
    }
    int   f_lo[SPK_NUM_MELS], f_hi[SPK_NUM_MELS];
    float f_w[SPK_NUM_MELS][32];
    for (int m = 0; m < SPK_NUM_MELS; m++) {
        double l_m = mel_pts[m];
        double c_m = mel_pts[m + 1];
        double r_m = mel_pts[m + 2];
        int first = -1, last = -1;
        for (size_t k = 0u; k < n_bins; k++) {
            double up = (bin_mel[k] - l_m) / (c_m - l_m);
            double dn = (r_m - bin_mel[k]) / (r_m - c_m);
            double w  = (up < dn) ? up : dn;
            if (w > 0.0) {
                if (first < 0) first = (int)k;
                if ((int)k - first < 32) {
                    f_w[m][(int)k - first] = (float)w;
                    last = (int)k;
                }
            }
        }
        if (first < 0) {
            /* Safety fallback: snap to nearest FFT bin if filter falls narrowly between bins */
            int nb = (int)llround(mel_to_hz(c_m) * (double)SPK_FFT_N / (double)SPK_SR);
            if (nb < 0) nb = 0;
            if (nb >= (int)n_bins) nb = (int)n_bins - 1;
            first = last = nb;
            f_w[m][0] = 1.0f;
        }
        f_lo[m] = first;
        f_hi[m] = last;
    }

    double col_mean[SPK_NUM_MELS] = {0};
    float raw_s[SPK_WIN_N];
    float re[SPK_FFT_N], im[SPK_FFT_N], pwr[SPK_FFT_N / 2u + 1u];

    for (size_t f = 0u; f < n_frames; f++) {
        const float *src = pcm + f * SPK_HOP_N;
        /* Kaldi int16-scale PCM (x32768) + per-frame DC offset removal (prevents quiet-mic floor clip) */
        double dc = 0.0;
        for (size_t i = 0u; i < SPK_WIN_N; i++) {
            float v = isfinite(src[i]) ? (src[i] * 32768.0f) : 0.0f;
            raw_s[i] = v;
            dc += (double)v;
        }
        float dc_f = (float)(dc / (double)SPK_WIN_N);
        for (size_t i = 0u; i < SPK_WIN_N; i++) raw_s[i] -= dc_f;

        /* Exact Kaldi pre-emphasis 0.97 (including sample 0: s0 - 0.97*s0) + Povey window */
        re[0] = (raw_s[0] - 0.97f * raw_s[0]) * win[0];
        im[0] = 0.0f;
        for (size_t i = 1u; i < SPK_WIN_N; i++) {
            re[i] = (raw_s[i] - 0.97f * raw_s[i - 1u]) * win[i];
            im[i] = 0.0f;
        }
        for (size_t i = SPK_WIN_N; i < SPK_FFT_N; i++) {
            re[i] = 0.0f;
            im[i] = 0.0f;
        }

        fft_radix2(re, im, SPK_FFT_N);
        for (size_t k = 0u; k < n_bins; k++) {
            pwr[k] = re[k] * re[k] + im[k] * im[k];
        }

        float *row = fb + f * SPK_NUM_MELS;
        for (int m = 0; m < SPK_NUM_MELS; m++) {
            double acc = 0.0;
            int lo = f_lo[m], hi = f_hi[m];
            for (int k = lo; k <= hi; k++) {
                acc += (double)pwr[k] * (double)f_w[m][k - lo];
            }
            /* Kaldi FLT_EPSILON floor on int16-scaled power spectrum */
            float lv = (float)log(acc > 1.1920929e-7 ? acc : 1.1920929e-7);
            row[m] = lv;
            col_mean[m] += (double)lv;
        }
    }

    /* Per-utterance CMVN (for neural ONNX models; disabled for dsp32 so vocal-tract formants survive!) */
    if (apply_cmvn) {
        for (int m = 0; m < SPK_NUM_MELS; m++) col_mean[m] /= (double)n_frames;
        for (size_t f = 0u; f < n_frames; f++) {
            float *row = fb + f * SPK_NUM_MELS;
            for (int m = 0; m < SPK_NUM_MELS; m++) {
                row[m] -= (float)col_mean[m];
            }
        }
    }

    *out_fbank = fb;
    *out_frames = n_frames;
    return true;
}

bool rosie_spk_compute_fbank80(const float *pcm, size_t n, float **out_fbank, size_t *out_frames) {
    return compute_fbank80_impl(pcm, n, true, out_fbank, out_frames);
}

/* =========================================================================
 * Enhanced Pure-C17 32-Dim Acoustic Fallback Voiceprint + Quality & Overlap
 * ========================================================================= */

static float estimate_frame_pitch_hz(const float *fr, size_t n, float *harm_out) {
    if (n < 320u) { if (harm_out) *harm_out = 0.0f; return 0.0f; }
    double e0 = 1e-9;
    for (size_t i = 0u; i < n; i++) e0 += (double)fr[i] * (double)fr[i];
    int best_lag = 0;
    double best_r = 0.0;
    for (int lag = 45; lag <= 220; lag += 2) {
        double acc = 0.0;
        size_t lim = n - (size_t)lag;
        for (size_t i = 0u; i < lim; i++) acc += (double)fr[i] * (double)fr[i + (size_t)lag];
        double r = acc / e0;
        if (r > best_r) { best_r = r; best_lag = lag; }
    }
    if (harm_out) *harm_out = (float)best_r;
    if (best_r < 0.28 || best_lag <= 0) return 0.0f;
    return (float)SPK_SR / (float)best_lag;
}

static bool extract_dsp32_and_quality(const float *pcm, size_t n,
                                      float *emb_out, float *quality_out, bool *overlap_out) {
    if (!pcm || n < 4800u) return false;
    float *fb80 = NULL;
    size_t n_frames = 0u;
    /* Use RAW (pre-CMVN) log-mel spectrum so vocal-tract formant envelope is preserved! */
    if (!compute_fbank80_impl(pcm, n, false, &fb80, &n_frames)) return false;

    double band16[16] = {0};
    double band16_sq[16] = {0};
    double f0_sum = 0.0, f0_sq = 0.0, harm_sum = 0.0, zcr_sum = 0.0;
    double active_rms_sum = 0.0;
    int voiced = 0, f0_cnt = 0, low_harm_voiced = 0;

    for (size_t f = 0u; f < n_frames; f++) {
        const float *fr = pcm + f * SPK_HOP_N;
        double e = 0.0;
        int zc = 0;
        for (size_t i = 0u; i < SPK_WIN_N; i++) {
            e += (double)fr[i] * (double)fr[i];
            if (i > 0u && ((fr[i] >= 0.0f) != (fr[i - 1u] >= 0.0f))) zc++;
        }
        float rms = (float)sqrt(e / (double)SPK_WIN_N);
        if (rms < 0.011f) continue;

        voiced++;
        active_rms_sum += (double)rms;
        zcr_sum += (double)zc / (double)SPK_WIN_N;

        const float *row = fb80 + f * SPK_NUM_MELS;
        for (int b = 0; b < 16; b++) {
            double v = 0.0;
            for (int k = 0; k < 5; k++) v += (double)row[b * 5 + k];
            v *= 0.2;
            band16[b] += v;
            band16_sq[b] += v * v;
        }

        if ((f & 1u) == 0u) {
            float h = 0.0f;
            float f0 = estimate_frame_pitch_hz(fr, SPK_WIN_N, &h);
            harm_sum += (double)h;
            if (f0 > 68.0f && f0 < 360.0f) {
                double lf = log((double)f0 / 150.0);
                f0_sum += lf;
                f0_sq  += lf * lf;
                f0_cnt++;
            } else if (rms > 0.03f && h < 0.22f) {
                low_harm_voiced++;
            }
        }
    }
    free(fb80);

    if (voiced < 10) return false;

    /* Acoustic quality [0.15..1.0]: rewards voiced ratio + clear SNR + harmonicity */
    float voiced_ratio = (float)voiced / (float)n_frames;
    float mean_rms = (float)(active_rms_sum / (double)voiced);
    float mean_harm = (voiced > 1) ? (float)(harm_sum / (double)((voiced + 1) / 2)) : 0.3f;
    float q = ROSIE_CLAMP(0.25f + 0.35f * voiced_ratio + 0.40f * ROSIE_CLAMP(mean_harm * 1.4f, 0.0f, 1.0f), 0.15f, 1.0f);
    if (mean_rms < 0.02f) q *= 0.7f;
    if (quality_out) *quality_out = q;

    /* Heuristic multi-voice overlap indicator: high pitch spread + high energy low harmonicity */
    double f0_mean = (f0_cnt > 0) ? (f0_sum / (double)f0_cnt) : 0.0;
    double f0_var  = (f0_cnt > 4) ? (f0_sq / (double)f0_cnt - f0_mean * f0_mean) : 0.0;
    if (f0_var < 0.0) f0_var = 0.0;
    double f0_std = sqrt(f0_var);
    bool overlap = (f0_cnt >= 16 && f0_std > 0.34 &&
                    ((float)low_harm_voiced / (float)((voiced + 1) / 2)) > 0.35f);
    if (overlap_out) *overlap_out = overlap;

    if (!emb_out) return true;

    /* Build 32-dim orthogonalized acoustic voiceprint (DCT-II MFCCs + Pitch + Formant Dynamics):
     *   [0..15] : DCT-II cepstral coefficients c1..c16 of the 16-band log-mel envelope
     *             (orthogonalizes vocal-tract resonances and eliminates shared 1/f speech slope!)
     *   [16..23]: 8-band spectral std-dev (formant dynamics, centered around mean std)
     *   [24..27]: pitch mean (strong speaker cue), pitch std, harmonicity, ZCR
     *   [28..31]: vocal-tract mid-band formant contrasts */
    for (int b = 0; b < 16; b++) band16[b] /= (double)voiced;
    for (int c = 1; c <= 16; c++) {
        double acc = 0.0;
        for (int b = 0; b < 16; b++) {
            acc += band16[b] * cos(M_PI * (double)c * ((double)b + 0.5) / 16.0);
        }
        /* Down-weight c1 (global 1/f slope shared by all speakers), emphasize c2..c12 (formants) */
        double scale = (c == 1) ? 0.14 : ((c <= 12) ? 0.45 : 0.30);
        emb_out[c - 1] = (float)(acc * scale);
    }

    double sd_arr[8], sd_mean = 0.0;
    for (int b = 0; b < 8; b++) {
        double v0 = band16_sq[b * 2] / (double)voiced - band16[b * 2] * band16[b * 2];
        double v1 = band16_sq[b * 2 + 1] / (double)voiced - band16[b * 2 + 1] * band16[b * 2 + 1];
        sd_arr[b] = sqrt((v0 > 0.0 ? v0 : 0.0) + (v1 > 0.0 ? v1 : 0.0));
        sd_mean += sd_arr[b];
    }
    sd_mean /= 8.0;
    for (int b = 0; b < 8; b++) emb_out[16 + b] = (float)((sd_arr[b] - sd_mean) * 0.45);

    emb_out[24] = (float)(f0_mean * 6.5);
    emb_out[25] = (float)(f0_std * 1.4);
    emb_out[26] = (float)((mean_harm - 0.35f) * 1.6f);
    emb_out[27] = (float)((zcr_sum / (double)voiced - 0.11) * 3.2);

    double lo = (band16[0] + band16[1] + band16[2] + band16[3]) * 0.25;
    double m1 = (band16[4] + band16[5] + band16[6] + band16[7]) * 0.25;
    double m2 = (band16[8] + band16[9] + band16[10] + band16[11]) * 0.25;
    double hi = (band16[12] + band16[13] + band16[14] + band16[15]) * 0.25;
    emb_out[28] = (float)((m1 - m2) * 0.40);
    emb_out[29] = (float)((lo - m1) * 0.30);
    emb_out[30] = (float)((m2 - hi) * 0.40);
    emb_out[31] = (float)((m1 - hi) * 0.25);
    return l2_normalize(emb_out, ROSIE_SPK_DSP_DIM);
}

/* =========================================================================
 * Neural ONNX Speaker Encoder Wrapper (`ROSIE_HAS_ONNX` optional)
 * ========================================================================= */

struct RosieSpeakerEncoder {
    bool     neural;
    uint32_t dim;
    char     backend[16];
#ifdef ROSIE_HAS_ONNX
    const OrtApi  *api;
    OrtEnv        *env;
    OrtSession    *sess;
    OrtMemoryInfo *mem;
    char           in_name[64];
    char           out_name[64];
#endif
};

#ifdef ROSIE_HAS_ONNX
static char *find_speaker_onnx_file(const char *dir_opt) {
    char *owned_dir = NULL;
    const char *dir = dir_opt;
    if (!dir || !*dir) {
        char *data = rosie_user_data_dir();
        if (data) {
            owned_dir = rosie_fs_join3(data, "rosie", "models/speaker");
            free(data);
        }
        dir = owned_dir;
    }
    if (!dir || !*dir) { free(owned_dir); return NULL; }

    static const char *const k_names[] = {
        "speaker.onnx", "campplus.onnx", "wespeaker.onnx", "ecapa_tdnn.onnx", "eres2net.onnx"
    };
    char *found = NULL;
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_names); i++) {
        char *p = rosie_fs_join(dir, k_names[i]);
        if (p && rosie_fs_exists(p)) {
            found = p;
            break;
        }
        free(p);
    }
    free(owned_dir);
    return found;
}
#endif

RosieSpeakerEncoder *rosie_spk_encoder_new(const char *model_dir_opt) {
    RosieSpeakerEncoder *enc = (RosieSpeakerEncoder *)calloc(1u, sizeof(RosieSpeakerEncoder));
    if (!enc) return NULL;
    enc->neural = false;
    enc->dim = ROSIE_SPK_DSP_DIM;
    rosie_strlcpy(enc->backend, "dsp32", sizeof(enc->backend));

#ifdef ROSIE_HAS_ONNX
    char *mpath = find_speaker_onnx_file(model_dir_opt);
    if (mpath) {
        const OrtApiBase *base = OrtGetApiBase();
        const OrtApi *api = base ? base->GetApi(ORT_API_VERSION) : NULL;
        if (api) {
            OrtEnv *env = NULL;
            OrtSessionOptions *opts = NULL;
            OrtSession *sess = NULL;
            OrtMemoryInfo *mem = NULL;
            OrtStatus *st = api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "rosie-speaker", &env);
            if (!st) st = api->CreateSessionOptions(&opts);
            int n_thr = 1;
            if (!st && opts) n_thr = rosie_onnx_configure_session(api, opts, ROSIE_ONNX_PROFILE_EMBEDDING);
            if (!st) st = api->CreateSession(env, mpath, opts, &sess);
            if (!st) st = api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &mem);
            if (opts) api->ReleaseSessionOptions(opts);

            if (!st && sess && mem) {
                OrtAllocator *alloc = NULL;
                char *in_n = NULL, *out_n = NULL;
                if (!api->GetAllocatorWithDefaultOptions(&alloc) && alloc) {
                    OrtStatus *s1 = api->SessionGetInputName(sess, 0, alloc, &in_n);
                    OrtStatus *s2 = api->SessionGetOutputName(sess, 0, alloc, &out_n);
                    rosie_onnx_release_status(api, s1);
                    rosie_onnx_release_status(api, s2);
                }
                rosie_strlcpy(enc->in_name, (in_n && *in_n) ? in_n : "feats", sizeof(enc->in_name));
                rosie_strlcpy(enc->out_name, (out_n && *out_n) ? out_n : "embs", sizeof(enc->out_name));
                if (alloc && in_n)  rosie_onnx_release_status(api, api->AllocatorFree(alloc, in_n));
                if (alloc && out_n) rosie_onnx_release_status(api, api->AllocatorFree(alloc, out_n));

                /* Query output embedding dimension dynamically (192 for 3D-Speaker, 256 for ResNet, 512 for WeSpeaker CAM++) */
                uint32_t odim = 192u;
                OrtTypeInfo *ti = NULL;
                OrtStatus *ts = api->SessionGetOutputTypeInfo(sess, 0, &ti);
                if (!ts && ti) {
                    const OrtTensorTypeAndShapeInfo *tsi = NULL;
                    if (!api->CastTypeInfoToTensorInfo(ti, &tsi) && tsi) {
                        size_t nd = 0u;
                        if (!api->GetDimensionsCount(tsi, &nd) && nd >= 1u && nd <= 4u) {
                            int64_t dims[4] = {0};
                            if (!api->GetDimensions(tsi, dims, nd) && dims[nd - 1u] > 16 &&
                                dims[nd - 1u] <= ROSIE_SPK_MAX_DIM) {
                                odim = (uint32_t)dims[nd - 1u];
                            }
                        }
                    }
                    api->ReleaseTypeInfo(ti);
                }
                rosie_onnx_release_status(api, ts);

                enc->api = api;
                enc->env = env;
                enc->sess = sess;
                enc->mem = mem;
                enc->neural = true;
                enc->dim = odim;
                rosie_strlcpy(enc->backend, "onnx_k80", sizeof(enc->backend));
                fprintf(stderr, "rosie-speaker: neural ONNX encoder ready (%s, backend=onnx_k80, dim=%u, threads=%d, 0 MB VRAM)\n",
                        mpath, odim, n_thr);
            } else {
                rosie_onnx_release_status(api, st);
                if (mem)  api->ReleaseMemoryInfo(mem);
                if (sess) api->ReleaseSession(sess);
                if (env)  api->ReleaseEnv(env);
            }
        }
        free(mpath);
    }
#else
    (void)model_dir_opt;
#endif
    return enc;
}

void rosie_spk_encoder_free(RosieSpeakerEncoder *enc) {
    if (!enc) return;
#ifdef ROSIE_HAS_ONNX
    if (enc->api) {
        if (enc->mem)  enc->api->ReleaseMemoryInfo(enc->mem);
        if (enc->sess) enc->api->ReleaseSession(enc->sess);
        if (enc->env)  enc->api->ReleaseEnv(enc->env);
    }
#endif
    free(enc);
}

bool rosie_spk_encoder_is_neural(const RosieSpeakerEncoder *enc) {
    return enc && enc->neural;
}
const char *rosie_spk_encoder_backend_name(const RosieSpeakerEncoder *enc) {
    return (enc && enc->backend[0]) ? enc->backend : "dsp32";
}
uint32_t rosie_spk_encoder_dim(const RosieSpeakerEncoder *enc) {
    return (enc && enc->dim > 0u) ? enc->dim : ROSIE_SPK_DSP_DIM;
}

bool rosie_spk_encoder_extract(RosieSpeakerEncoder *enc,
                               const float         *pcm,
                               size_t               n,
                               float               *emb_out,
                               uint32_t            *dim_out,
                               float               *quality_out,
                               bool                *overlap_out) {
    if (!pcm || !emb_out || !dim_out || n < 4800u) return false;
    float q = 0.5f;
    bool ov = false;

#ifdef ROSIE_HAS_ONNX
    if (enc && enc->neural && enc->sess && enc->api) {
        /* Compute acoustic quality & overlap indicator cheaply alongside neural embedding */
        (void)extract_dsp32_and_quality(pcm, n, NULL, &q, &ov);
        if (quality_out) *quality_out = q;
        if (overlap_out) *overlap_out = ov;

        float *fb = NULL;
        size_t n_frames = 0u;
        if (!rosie_spk_compute_fbank80(pcm, n, &fb, &n_frames)) return false;

        int64_t shape[3] = { 1, (int64_t)n_frames, SPK_NUM_MELS };
        OrtValue *in_val = NULL;
        OrtValue *out_val = NULL;
        OrtStatus *st = enc->api->CreateTensorWithDataAsOrtValue(
            enc->mem, fb, n_frames * SPK_NUM_MELS * sizeof(float),
            shape, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val);
        if (!st && in_val) {
            const char *in_names[1]  = { enc->in_name };
            const char *out_names[1] = { enc->out_name };
            st = enc->api->Run(enc->sess, NULL, in_names, (const OrtValue *const *)&in_val, 1,
                               out_names, 1, &out_val);
        }
        bool ok = false;
        if (!st && out_val) {
            float *odata = NULL;
            OrtTensorTypeAndShapeInfo *ti = NULL;
            size_t total = 0u;
            if (!enc->api->GetTensorTypeAndShape(out_val, &ti) && ti) {
                rosie_onnx_release_status(enc->api, enc->api->GetTensorShapeElementCount(ti, &total));
                enc->api->ReleaseTensorTypeAndShapeInfo(ti);
            }
            if (total >= 16u && total <= ROSIE_SPK_MAX_DIM &&
                !enc->api->GetTensorMutableData(out_val, (void **)&odata) && odata) {
                memcpy(emb_out, odata, total * sizeof(float));
                if (l2_normalize(emb_out, (uint32_t)total)) {
                    *dim_out = (uint32_t)total;
                    ok = true;
                }
            }
        }
        rosie_onnx_release_status(enc->api, st);
        if (in_val)  enc->api->ReleaseValue(in_val);
        if (out_val) enc->api->ReleaseValue(out_val);
        free(fb);
        if (ok) return true;
    }
#endif

    (void)enc;
    if (!extract_dsp32_and_quality(pcm, n, emb_out, &q, &ov)) return false;
    *dim_out = ROSIE_SPK_DSP_DIM;
    if (quality_out) *quality_out = q;
    if (overlap_out) *overlap_out = ov;
    return true;
}

/* =========================================================================
 * Persistent Multi-Prototype Voiceprint Vault (`speakers.json`)
 * ========================================================================= */

char *rosie_spk_vault_default_path(void) {
    char *data = rosie_user_data_dir();
    if (!data) return NULL;
    char *p = rosie_fs_join3(data, "rosie", "speakers.json");
    free(data);
    return p;
}

void rosie_spk_vault_init(RosieSpeakerVault *v) {
    if (v) memset(v, 0, sizeof(*v));
}

void rosie_spk_vault_clear(RosieSpeakerVault *v) {
    if (!v) return;
    free(v->items);
    free(v->cohort);
    memset(v, 0, sizeof(*v));
}

static bool vault_reserve(RosieSpeakerVault *v, size_t need) {
    if (!v) return false;
    if (need <= v->cap) return true;
    size_t ncap = v->cap ? (v->cap * 2u) : 8u;
    while (ncap < need) ncap *= 2u;
    if (ncap > ROSIE_SPK_MAX_PROFILES) ncap = ROSIE_SPK_MAX_PROFILES;
    if (need > ncap) return false;
    RosieSpeakerProfile *grown = (RosieSpeakerProfile *)realloc(v->items, ncap * sizeof(RosieSpeakerProfile));
    if (!grown) return false;
    v->items = grown;
    v->cap   = ncap;
    return true;
}

bool rosie_spk_vault_copy(RosieSpeakerVault *dst, const RosieSpeakerVault *src) {
    if (!dst || !src) return false;
    rosie_spk_vault_clear(dst);
    if (src->count > 0u) {
        if (!vault_reserve(dst, src->count)) return false;
        memcpy(dst->items, src->items, src->count * sizeof(RosieSpeakerProfile));
        dst->count = src->count;
    }
    if (src->cohort_count > 0u && src->cohort) {
        dst->cohort = (RosieSpkCohortEntry *)malloc(src->cohort_count * sizeof(RosieSpkCohortEntry));
        if (!dst->cohort) {
            rosie_spk_vault_clear(dst);
            return false;
        }
        memcpy(dst->cohort, src->cohort, src->cohort_count * sizeof(RosieSpkCohortEntry));
        dst->cohort_count = src->cohort_count;
        dst->cohort_cap   = src->cohort_count;
        dst->cohort_next  = src->cohort_next;
    }
    return true;
}

/* Locale-independent ASCII JSON float parser (immune to LC_NUMERIC=tr_TR/de_DE/fr_FR commas!). */
static bool parse_json_float_c(const char *s, float *out_val, const char **end_out) {
    if (!s || !out_val) return false;
    const char *p = s;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    else if (*p == '+') { p++; }

    bool has_digit = false;
    double val = 0.0;
    while (*p >= '0' && *p <= '9') {
        val = val * 10.0 + (double)(*p - '0');
        has_digit = true;
        p++;
    }
    if (*p == '.') {
        p++;
        double frac = 0.1;
        while (*p >= '0' && *p <= '9') {
            val += (double)(*p - '0') * frac;
            frac *= 0.1;
            has_digit = true;
            p++;
        }
    }
    if (!has_digit) return false;

    if (*p == 'e' || *p == 'E') {
        const char *ep = p + 1;
        bool eneg = false;
        if (*ep == '-') { eneg = true; ep++; }
        else if (*ep == '+') { ep++; }
        int exp_v = 0;
        bool has_e = false;
        while (*ep >= '0' && *ep <= '9') {
            if (exp_v < 300) exp_v = exp_v * 10 + (*ep - '0');
            has_e = true;
            ep++;
        }
        if (has_e) {
            val *= pow(10.0, eneg ? -(double)exp_v : (double)exp_v);
            p = ep;
        }
    }
    *out_val = (float)(neg ? -val : val);
    if (end_out) *end_out = p;
    return true;
}

/* Locale-independent 5-decimal ASCII JSON float formatter (always emits '.', never ','). */
static void append_json_float5_c(RosieStr *sb, float v) {
    if (!isfinite(v)) v = 0.0f;
    long long scaled = (long long)llround((double)v * 100000.0);
    if (scaled < 0) {
        rosie_str_append_char(sb, '-');
        scaled = -scaled;
    }
    long long ip = scaled / 100000LL;
    long long fp = scaled % 100000LL;
    rosie_str_append_fmt(sb, "%lld.%05lld", ip, fp);
}

static bool parse_float_array(const char *p, float *out, uint32_t max_n, uint32_t *got_out) {
    if (!p || !out || !got_out) return false;
    *got_out = 0u;
    while (*p && *p != '[') p++;
    if (*p != '[') return false;
    p++;
    uint32_t n = 0u;
    while (*p && *p != ']') {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) p++;
        if (*p == ']' || !*p) break;
        const char *end = NULL;
        float val = 0.0f;
        if (!parse_json_float_c(p, &val, &end) || !end || end == p) break;
        if (n < max_n) out[n++] = val;
        p = end;
    }
    *got_out = n;
    return n > 0u;
}

static bool is_reserved_owner_name(const char *name) {
    return name && (rosie_str_ieq(name, "You") || rosie_str_ieq(name, "owner"));
}

static RosieRole default_role_for_name(const char *name) {
    if (is_reserved_owner_name(name)) {
        return ROSIE_ROLE_OWNER;
    }
    /* Non-owner profiles default strictly to transcript-only CONTACT (never auto-trusted!). */
    return ROSIE_ROLE_CONTACT;
}

static bool role_is_valid(RosieRole role) {
    return role == ROSIE_ROLE_SANDBOX ||
           role == ROSIE_ROLE_CONTACT ||
           role == ROSIE_ROLE_TRUSTED ||
           role == ROSIE_ROLE_OWNER;
}

bool rosie_spk_vault_load(RosieSpeakerVault *v, const char *path) {
    if (!v || !path || !*path) return false;
    rosie_spk_vault_clear(v);
    char *raw = rosie_fs_read_file(path, NULL);
    if (!raw) return false;

    /* Parse newline-delimited profile objects inside `"profiles":[ ... ]` */
    const char *p = strstr(raw, "\"profiles\"");
    if (!p) p = raw;
    while ((p = strchr(p, '{')) != NULL && v->count < ROSIE_SPK_MAX_PROFILES) {
        /* Find matching closing brace for this profile object */
        int depth = 0;
        bool in_str = false;
        const char *end = p;
        while (*end) {
            if (*end == '"') {
                size_t bs = 0u;
                const char *bk = end;
                while (bk > p && bk[-1] == '\\') {
                    bs++;
                    bk--;
                }
                if ((bs & 1u) == 0u) in_str = !in_str;
            } else if (!in_str) {
                if (*end == '{') depth++;
                else if (*end == '}') {
                    depth--;
                    if (depth == 0) break;
                }
            }
            end++;
        }
        if (*end != '}') break;

        size_t olen = (size_t)(end - p + 1);
        char *slice = rosie_strndup(p, olen);
        if (slice) {
            RosieSpeakerProfile prof;
            memset(&prof, 0, sizeof(prof));
            int64_t dim64 = 0, ts64 = 0, created64 = 0, samples64 = 0;
            bool anchored = true;
            if (rosie_json_get_str(slice, "name", prof.name, sizeof(prof.name)) && prof.name[0] &&
                rosie_json_get_str(slice, "backend", prof.backend, sizeof(prof.backend)) &&
                rosie_json_get_int(slice, "dim", &dim64) && dim64 >= 8 && dim64 <= ROSIE_SPK_MAX_DIM) {
                prof.dim = (uint32_t)dim64;
                if (rosie_json_get_int(slice, "updated_ts", &ts64)) prof.updated_ts = ts64;
                if (rosie_json_get_int(slice, "created_ts", &created64)) prof.created_ts = created64;
                else prof.created_ts = prof.updated_ts;
                if (rosie_json_get_bool(slice, "anchor_locked", &anchored)) prof.anchor_locked = anchored;
                else prof.anchor_locked = true; /* v1 backwards-compat: slot 0 is anchor */
                int64_t amask64 = 0;
                if (rosie_json_get_int(slice, "anchor_mask", &amask64) && amask64 > 0) {
                    prof.anchor_mask = (uint32_t)amask64 & ((1u << ROSIE_SPK_MAX_PROTOS) - 1u);
                    prof.anchor_locked = (prof.anchor_mask != 0u);
                } else {
                    prof.anchor_mask = prof.anchor_locked ? 1u : 0u;
                }

                /* v3 role & voice/language preferences (v1/v2 default: "You"/"owner" -> OWNER, else CONTACT) */
                char role_str[32] = "";
                if (rosie_json_get_str(slice, "role", role_str, sizeof(role_str)) && role_str[0]) {
                    prof.role = rosie_role_parse(role_str);
                } else {
                    prof.role = default_role_for_name(prof.name);
                }
                (void)rosie_json_get_str(slice, "preferred_lang", prof.preferred_lang, sizeof(prof.preferred_lang));
                (void)rosie_json_get_str(slice, "tts_voice", prof.tts_voice, sizeof(prof.tts_voice));
                (void)rosie_json_get_str(slice, "agent_prompt", prof.agent_prompt, sizeof(prof.agent_prompt));

                /* Parse `"protos": [[...], [...]]` */
                const char *pr = rosie_json_find_key_shallow(slice, "protos");
                if (pr && *pr == '[') {
                    pr++;
                    while (*pr && *pr != ']' && prof.n_protos < ROSIE_SPK_MAX_PROTOS) {
                        while (*pr && *pr != '[' && *pr != ']') pr++;
                        if (*pr != '[') break;
                        uint32_t got = 0u;
                        if (parse_float_array(pr, prof.protos[prof.n_protos], prof.dim, &got) &&
                            got == prof.dim && l2_normalize(prof.protos[prof.n_protos], prof.dim)) {
                            prof.counts[prof.n_protos] = 1u;
                            prof.n_protos++;
                        }
                        const char *cl = strchr(pr, ']');
                        if (!cl) break;
                        pr = cl + 1;
                    }
                }
                /* Optional `"counts":[...]` */
                const char *ct = rosie_json_find_key_shallow(slice, "counts");
                if (ct && *ct == '[') {
                    float tmpc[ROSIE_SPK_MAX_PROTOS] = {0};
                    uint32_t gc = 0u;
                    if (parse_float_array(ct, tmpc, prof.n_protos, &gc)) {
                        for (uint32_t i = 0u; i < gc; i++) {
                            prof.counts[i] = (tmpc[i] >= 1.0f) ? (uint32_t)tmpc[i] : 1u;
                        }
                    }
                }
                if (rosie_json_get_int(slice, "total_samples", &samples64) && samples64 > 0) {
                    prof.total_samples = (uint32_t)samples64;
                } else {
                    uint32_t sum_c = 0u;
                    for (uint32_t i = 0u; i < prof.n_protos; i++) sum_c += prof.counts[i];
                    prof.total_samples = sum_c;
                }
                if (prof.n_protos > 0u && vault_reserve(v, v->count + 1u)) {
                    v->items[v->count++] = prof;
                }
            }
            free(slice);
        }
        p = end + 1;
    }

    /* Optional v4 `"cohort":[{"backend":..,"dim":..,"emb":[..]}]` real background/imposter set */
    const char *ch = strstr(raw, "\"cohort\"");
    if (ch) ch = strchr(ch, '[');
    if (ch) {
        ch++;
        while (*ch) {
            while (*ch && (*ch == ' ' || *ch == '\t' || *ch == '\n' || *ch == '\r' || *ch == ',')) ch++;
            if (*ch != '{') break;
            const char *ce = strchr(ch, '}');
            if (!ce) break;
            char *slice = rosie_strndup(ch, (size_t)(ce - ch + 1));
            if (slice) {
                char be[16] = "";
                int64_t d64 = 0;
                if (rosie_json_get_str(slice, "backend", be, sizeof(be)) && be[0] &&
                    rosie_json_get_int(slice, "dim", &d64) && d64 >= 8 && d64 <= ROSIE_SPK_MAX_DIM) {
                    const char *ea = rosie_json_find_key_shallow(slice, "emb");
                    float tmp[ROSIE_SPK_MAX_DIM];
                    uint32_t got = 0u;
                    if (ea && parse_float_array(ea, tmp, (uint32_t)d64, &got) && got == (uint32_t)d64 &&
                        l2_normalize(tmp, (uint32_t)d64) && v->cohort_count < ROSIE_SPK_MAX_COHORT) {
                        if (v->cohort_count >= v->cohort_cap) {
                            size_t ncap = v->cohort_cap ? v->cohort_cap * 2u : 16u;
                            if (ncap > ROSIE_SPK_MAX_COHORT) ncap = ROSIE_SPK_MAX_COHORT;
                            RosieSpkCohortEntry *g = (RosieSpkCohortEntry *)realloc(
                                v->cohort, ncap * sizeof(RosieSpkCohortEntry));
                            if (g) { v->cohort = g; v->cohort_cap = ncap; }
                        }
                        if (v->cohort_count < v->cohort_cap) {
                            RosieSpkCohortEntry *e = &v->cohort[v->cohort_count++];
                            memset(e, 0, sizeof(*e));
                            rosie_strlcpy(e->backend, be, sizeof(e->backend));
                            e->dim = (uint32_t)d64;
                            memcpy(e->emb, tmp, (size_t)d64 * sizeof(float));
                        }
                    }
                }
                free(slice);
            }
            ch = ce + 1;
        }
        v->cohort_next = v->cohort_count % ROSIE_SPK_MAX_COHORT;
    }

    free(raw);
    return true;
}

bool rosie_spk_vault_save(const RosieSpeakerVault *v, const char *path) {
    if (!v || !path || !*path) return false;
    char *dir = rosie_fs_dirname(path);
    if (dir) { (void)rosie_fs_mkdir_p(dir); free(dir); }

    RosieStr sb;
    rosie_str_init(&sb, 4096u);
    rosie_str_append(&sb, "{\n  \"version\": 3,\n  \"profiles\": [\n");
    for (size_t i = 0u; i < v->count; i++) {
        const RosieSpeakerProfile *pr = &v->items[i];
        uint32_t tot_s = pr->total_samples;
        if (tot_s == 0u) {
            for (uint32_t k = 0u; k < pr->n_protos; k++) tot_s += pr->counts[k] ? pr->counts[k] : 1u;
        }
        int64_t created = pr->created_ts ? pr->created_ts : pr->updated_ts;
        rosie_str_append(&sb, "    {\"name\":\"");
        rosie_json_append_escaped(&sb, pr->name);
        rosie_str_append(&sb, "\",\"backend\":\"");
        rosie_json_append_escaped(&sb, pr->backend);
        rosie_str_append(&sb, "\",\"role\":\"");
        rosie_json_append_escaped(&sb, rosie_role_name(pr->role));
        rosie_str_append(&sb, "\",\"preferred_lang\":\"");
        rosie_json_append_escaped(&sb, pr->preferred_lang);
        rosie_str_append(&sb, "\",\"tts_voice\":\"");
        rosie_json_append_escaped(&sb, pr->tts_voice);
        rosie_str_append(&sb, "\",\"agent_prompt\":\"");
        rosie_json_append_escaped(&sb, pr->agent_prompt);
        uint32_t amask = pr->anchor_mask ? pr->anchor_mask : (pr->anchor_locked ? 1u : 0u);
        rosie_str_append_fmt(&sb,
                             "\",\"dim\":%u,\"anchor_locked\":%s,\"anchor_mask\":%u,\"total_samples\":%u,"
                             "\"created_ts\":%lld,\"updated_ts\":%lld,\"counts\":[",
                             pr->dim,
                             pr->anchor_locked ? "true" : "false",
                             amask,
                             tot_s,
                             (long long)created,
                             (long long)pr->updated_ts);
        for (uint32_t k = 0u; k < pr->n_protos; k++) {
            if (k > 0u) rosie_str_append_char(&sb, ',');
            rosie_str_append_fmt(&sb, "%u", pr->counts[k] ? pr->counts[k] : 1u);
        }
        rosie_str_append(&sb, "],\"protos\":[");
        for (uint32_t k = 0u; k < pr->n_protos; k++) {
            if (k > 0u) rosie_str_append_char(&sb, ',');
            rosie_str_append_char(&sb, '[');
            for (uint32_t d = 0u; d < pr->dim; d++) {
                if (d > 0u) rosie_str_append_char(&sb, ',');
                append_json_float5_c(&sb, pr->protos[k][d]);
            }
            rosie_str_append_char(&sb, ']');
        }
        rosie_str_append(&sb, "]}");
        if (i + 1u < v->count) rosie_str_append_char(&sb, ',');
        rosie_str_append_char(&sb, '\n');
    }
    rosie_str_append(&sb, "  ]");
    if (v->cohort_count > 0u && v->cohort) {
        rosie_str_append(&sb, ",\n  \"cohort\": [\n");
        for (size_t i = 0u; i < v->cohort_count; i++) {
            const RosieSpkCohortEntry *e = &v->cohort[i];
            rosie_str_append(&sb, "    {\"backend\":\"");
            rosie_json_append_escaped(&sb, e->backend);
            rosie_str_append_fmt(&sb, "\",\"dim\":%u,\"emb\":[", e->dim);
            for (uint32_t d = 0u; d < e->dim; d++) {
                if (d > 0u) rosie_str_append_char(&sb, ',');
                append_json_float5_c(&sb, e->emb[d]);
            }
            rosie_str_append(&sb, "]}");
            if (i + 1u < v->cohort_count) rosie_str_append_char(&sb, ',');
            rosie_str_append_char(&sb, '\n');
        }
        rosie_str_append(&sb, "  ]");
    }
    rosie_str_append(&sb, "\n}\n");

    bool ok = rosie_fs_write_atomic(path, sb.data ? sb.data : "", sb.len);
    rosie_str_clear(&sb);
    RosieDb *sdb = rosie_db_shared();
    if (sdb) (void)rosie_spkdb_save(sdb, v);
    return ok;
}

static bool is_neural_backend(const char *backend) {
    if (!backend || !*backend) return false;
    return (tolower((unsigned char)backend[0]) == 'o' &&
            tolower((unsigned char)backend[1]) == 'n' &&
            tolower((unsigned char)backend[2]) == 'n' &&
            tolower((unsigned char)backend[3]) == 'x');
}

static void backend_thresholds(const char *backend, float *merge_t, float *high_t, float *med_t, float *margin_t) {
    bool is_neural = is_neural_backend(backend);
    if (merge_t)  *merge_t  = is_neural ? 0.60f : 0.78f;
    if (high_t)   *high_t   = is_neural ? 0.58f : 0.85f;
    if (med_t)    *med_t    = is_neural ? 0.48f : 0.76f;
    if (margin_t) *margin_t = is_neural ? 0.05f : 0.05f;
}

static float backend_anchor_floor(const char *backend) {
    bool is_neural = is_neural_backend(backend);
    return is_neural ? 0.48f : 0.74f;
}

const RosieSpeakerProfile *rosie_spk_vault_find(const RosieSpeakerVault *v,
                                                const char              *name,
                                                const char              *backend_opt) {
    if (!v || !name || !*name) return NULL;
    for (size_t i = 0u; i < v->count; i++) {
        if (!rosie_str_ieq(v->items[i].name, name)) continue;
        if (backend_opt && *backend_opt && !rosie_str_ieq(v->items[i].backend, backend_opt)) continue;
        return &v->items[i];
    }
    return NULL;
}

const RosieSpeakerProfile *rosie_spk_vault_find_owner(const RosieSpeakerVault *v,
                                                      const char              *backend_opt) {
    if (!v || v->count == 0u) return NULL;
    for (size_t i = 0u; i < v->count; i++) {
        if (v->items[i].role != ROSIE_ROLE_OWNER) continue;
        if (backend_opt && *backend_opt && !rosie_str_ieq(v->items[i].backend, backend_opt)) continue;
        return &v->items[i];
    }
    const RosieSpeakerProfile *legacy = rosie_spk_vault_find(v, "You", backend_opt);
    if (legacy) return legacy;
    return rosie_spk_vault_find(v, "owner", backend_opt);
}

static inline uint32_t effective_anchor_mask(const RosieSpeakerProfile *pr) {
    if (!pr || pr->n_protos == 0u) return 0u;
    uint32_t valid = (pr->n_protos >= 32u) ? 0xFFFFFFFFu : ((1u << pr->n_protos) - 1u);
    uint32_t m = pr->anchor_mask & valid;
    if (m == 0u && pr->anchor_locked) m = 1u;
    return m;
}

static float best_anchor_slot_sim(const RosieSpeakerProfile *pr, const float *emb, uint32_t dim) {
    if (!pr || pr->n_protos == 0u || !emb || dim == 0u) return -2.0f;
    uint32_t amask = effective_anchor_mask(pr);
    if (amask == 0u) amask = 1u;
    float best = -2.0f;
    for (uint32_t k = 0u; k < pr->n_protos; k++) {
        if ((amask & (1u << k)) == 0u) continue;
        float s = rosie_spk_cosine(pr->protos[k], emb, dim);
        if (s > best) best = s;
    }
    return best;
}

static bool vault_adapt_impl(RosieSpeakerVault *v,
                             const char        *name,
                             const char        *backend,
                             const float       *emb,
                             uint32_t           dim,
                             bool               user_confirmed,
                             bool               explicit_enroll) {
    if (!v || !name || !*name || !backend || !*backend || !emb || dim < 8u || dim > ROSIE_SPK_MAX_DIM) {
        return false;
    }
    float unit[ROSIE_SPK_MAX_DIM];
    memcpy(unit, emb, dim * sizeof(float));
    if (!l2_normalize(unit, dim)) return false;

    RosieSpeakerProfile *target = NULL;
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, name) &&
            rosie_str_ieq(v->items[i].backend, backend) &&
            v->items[i].dim == dim) {
            target = &v->items[i];
            break;
        }
    }

    int64_t now_ts = rosie_time_wall_secs();
    /* Seamless in-place migration: when explicitly enrolling a profile onto the upgraded
     * Kaldi-exact `onnx_k80` backend, upgrade any legacy `onnx` entry for the same person
     * while preserving their role (OWNER/TRUSTED/CONTACT), language, voice, and agent prompt! */
    if (!target && explicit_enroll && rosie_str_ieq(backend, "onnx_k80")) {
        for (size_t i = 0u; i < v->count; i++) {
            if (rosie_str_ieq(v->items[i].name, name) &&
                rosie_str_ieq(v->items[i].backend, "onnx")) {
                target = &v->items[i];
                rosie_strlcpy(target->backend, backend, sizeof(target->backend));
                target->dim           = dim;
                target->n_protos      = 0u;
                target->anchor_locked = false;
                target->anchor_mask   = 0u;
                target->total_samples = 0u;
                memset(target->protos, 0, sizeof(target->protos));
                memset(target->counts, 0, sizeof(target->counts));
                break;
            }
        }
    }
    if (!target) {
        /* Unsupervised adaptation NEVER invents a new speaker profile! */
        if (!user_confirmed) return false;
        /* C-07: passive/unverified audio can NEVER create & lock a reserved OWNER slot-0 anchor. */
        if (is_reserved_owner_name(name) && !explicit_enroll) return false;
        if (v->count >= ROSIE_SPK_MAX_PROFILES || !vault_reserve(v, v->count + 1u)) return false;
        target = &v->items[v->count++];
        memset(target, 0, sizeof(*target));
        rosie_strlcpy(target->name, name, sizeof(target->name));
        rosie_strlcpy(target->backend, backend, sizeof(target->backend));
        target->dim = dim;
        memcpy(target->protos[0], unit, dim * sizeof(float));
        target->counts[0]     = 1u;
        target->n_protos      = 1u;
        target->anchor_locked = true;
        target->anchor_mask   = 1u;
        target->total_samples = 1u;
        target->created_ts    = now_ts;
        target->updated_ts    = now_ts;
        target->role          = default_role_for_name(name);
        return true;
    }

    if (target->n_protos == 0u) {
        if (!user_confirmed) return false;
        if (is_reserved_owner_name(name) && !explicit_enroll) return false;
        memcpy(target->protos[0], unit, dim * sizeof(float));
        target->counts[0]     = 1u;
        target->n_protos      = 1u;
        target->anchor_locked = true;
        target->anchor_mask   = 1u;
        target->total_samples++;
        if (target->created_ts == 0) target->created_ts = now_ts;
        target->updated_ts    = now_ts;
        return true;
    }

    /* Multi-Anchor Drift Guard: unsupervised updates MUST corroborate at least one confirmed
     * device anchor slot AND achieve strong similarity against the existing prototype bank! */
    uint32_t amask = effective_anchor_mask(target);
    float anchor_s = best_anchor_slot_sim(target, unit, dim);
    int best_p = 0;
    float best_s = rosie_spk_cosine(target->protos[0], unit, dim);
    for (uint32_t k = 1u; k < target->n_protos; k++) {
        float s = rosie_spk_cosine(target->protos[k], unit, dim);
        if (s > best_s) { best_s = s; best_p = (int)k; }
    }

    if (!user_confirmed) {
        float a_floor = backend_anchor_floor(backend);
        float high_t = 0.66f;
        backend_thresholds(backend, NULL, &high_t, NULL, NULL);
        float adapt_floor = high_t - 0.04f; /* e.g. 0.62 for ONNX, 0.81 for dsp32 */
        if (target->anchor_locked && anchor_s < a_floor) {
            return false; /* Mathematically rejects drift away from confirmed anchors */
        }
        if (best_s < adapt_floor) {
            return false;
        }
    }

    target->updated_ts = now_ts;
    target->total_samples++;

    /* Near-duplicate hit: protect anchor slots from drift; promote slot to anchor on explicit_enroll! */
    bool best_is_anchor = ((amask & (1u << (uint32_t)best_p)) != 0u);
    if (best_s >= 0.90f) {
        if (best_is_anchor) {
            target->counts[best_p]++;
            return true;
        }
        uint32_t cnt = target->counts[best_p];
        float w = (cnt < 10u) ? (1.0f / (float)(cnt + 1u)) : 0.08f;
        for (uint32_t d = 0u; d < dim; d++) {
            target->protos[best_p][d] = target->protos[best_p][d] * (1.0f - w) + unit[d] * w;
        }
        (void)l2_normalize(target->protos[best_p], dim);
        target->counts[best_p]++;
        if (explicit_enroll) {
            target->anchor_mask = amask | (1u << (uint32_t)best_p);
            target->anchor_locked = true;
        }
        return true;
    }

    /* Genuinely diverse acoustic condition (e.g. tablet MEMS mic vs desktop mic): populate next free slot! */
    if (target->n_protos < ROSIE_SPK_MAX_PROTOS) {
        uint32_t slot = target->n_protos++;
        memcpy(target->protos[slot], unit, dim * sizeof(float));
        target->counts[slot] = 1u;
        if (explicit_enroll) {
            target->anchor_mask = amask | (1u << slot);
            target->anchor_locked = true;
        } else {
            target->anchor_mask = amask;
        }
        return true;
    }

    /* Diversity-Preserving Redundancy Merge when all 8 slots are full:
     * NEVER evict confirmed device anchor slots unless every slot is already an anchor and
     * the user is explicitly enrolling a new device! */
    uint32_t mp = 1u, mq = 2u;
    float max_pair = -2.0f;
    bool found_pair = false;
    for (uint32_t p = 1u; p < target->n_protos; p++) {
        if ((amask & (1u << p)) != 0u) continue;
        for (uint32_t q = p + 1u; q < target->n_protos; q++) {
            if ((amask & (1u << q)) != 0u) continue;
            float ps = rosie_spk_cosine(target->protos[p], target->protos[q], dim);
            if (ps > max_pair) { max_pair = ps; mp = p; mq = q; found_pair = true; }
        }
    }
    if (!found_pair && explicit_enroll) {
        /* Fallback when >=7 slots are anchors: merge the two most similar non-slot-0 slots. */
        for (uint32_t p = 1u; p < target->n_protos; p++) {
            for (uint32_t q = p + 1u; q < target->n_protos; q++) {
                float ps = rosie_spk_cosine(target->protos[p], target->protos[q], dim);
                if (ps > max_pair) { max_pair = ps; mp = p; mq = q; found_pair = true; }
            }
        }
    }
    if (!found_pair) {
        /* All slots are locked anchors and this is passive adaptation: do not evict any anchor! */
        return false;
    }
    uint32_t keep = (target->counts[mp] >= target->counts[mq]) ? mp : mq;
    uint32_t drop = (keep == mp) ? mq : mp;
    double wk = (double)(target->counts[keep] ? target->counts[keep] : 1u);
    double wd = (double)(target->counts[drop] ? target->counts[drop] : 1u);
    double wsum = wk + wd;
    for (uint32_t d = 0u; d < dim; d++) {
        target->protos[keep][d] = (float)(((double)target->protos[keep][d] * wk +
                                           (double)target->protos[drop][d] * wd) / wsum);
    }
    (void)l2_normalize(target->protos[keep], dim);
    target->counts[keep] = (target->counts[keep] ? target->counts[keep] : 1u) +
                           (target->counts[drop] ? target->counts[drop] : 1u);

    memcpy(target->protos[drop], unit, dim * sizeof(float));
    target->counts[drop] = 1u;
    if (explicit_enroll) {
        target->anchor_mask = amask | (1u << drop);
        target->anchor_locked = true;
    } else {
        target->anchor_mask = amask & ~(1u << drop);
    }
    return true;
}

bool rosie_spk_vault_adapt(RosieSpeakerVault *v,
                           const char        *name,
                           const char        *backend,
                           const float       *emb,
                           uint32_t           dim,
                           bool               user_confirmed) {
    return vault_adapt_impl(v, name, backend, emb, dim, user_confirmed, false);
}

bool rosie_spk_vault_enroll(RosieSpeakerVault *v,
                            const char        *name,
                            const char        *backend,
                            const float       *emb,
                            uint32_t           dim) {
    return vault_adapt_impl(v, name, backend, emb, dim, true, true);
}

size_t rosie_spk_vault_backend_count(const RosieSpeakerVault *v, const char *backend_opt) {
    if (!v) return 0u;
    size_t n = 0u;
    for (size_t i = 0u; i < v->count; i++) {
        if (v->items[i].n_protos == 0u) continue;
        if (backend_opt && *backend_opt && !rosie_str_ieq(v->items[i].backend, backend_opt)) continue;
        n++;
    }
    return n;
}

bool rosie_spk_vault_add_cohort(RosieSpeakerVault *v,
                                const char        *backend,
                                const float       *emb,
                                uint32_t           dim) {
    if (!v || !backend || !*backend || !emb || dim < 8u || dim > ROSIE_SPK_MAX_DIM) return false;
    float unit[ROSIE_SPK_MAX_DIM];
    memcpy(unit, emb, dim * sizeof(float));
    if (!l2_normalize(unit, dim)) return false;

    float med_t = 0.52f;
    backend_thresholds(backend, NULL, NULL, &med_t, NULL);
    /* Never treat an enrolled speaker (incl. the owner) as an imposter/background voice. */
    for (size_t i = 0u; i < v->count; i++) {
        const RosieSpeakerProfile *pr = &v->items[i];
        if (pr->dim != dim || !rosie_str_ieq(pr->backend, backend)) continue;
        for (uint32_t k = 0u; k < pr->n_protos; k++) {
            if (rosie_spk_cosine(pr->protos[k], unit, dim) >= med_t) return false;
        }
    }
    /* Skip near-duplicates of existing cohort members (keeps the background set diverse). */
    for (size_t i = 0u; i < v->cohort_count; i++) {
        const RosieSpkCohortEntry *e = &v->cohort[i];
        if (e->dim == dim && rosie_str_ieq(e->backend, backend) &&
            rosie_spk_cosine(e->emb, unit, dim) >= 0.97f) {
            return false;
        }
    }

    RosieSpkCohortEntry *slot = NULL;
    if (v->cohort_count < ROSIE_SPK_MAX_COHORT) {
        if (v->cohort_count >= v->cohort_cap) {
            size_t ncap = v->cohort_cap ? v->cohort_cap * 2u : 16u;
            if (ncap > ROSIE_SPK_MAX_COHORT) ncap = ROSIE_SPK_MAX_COHORT;
            RosieSpkCohortEntry *g = (RosieSpkCohortEntry *)realloc(v->cohort, ncap * sizeof(RosieSpkCohortEntry));
            if (!g) return false;
            v->cohort = g;
            v->cohort_cap = ncap;
        }
        slot = &v->cohort[v->cohort_count++];
    } else {
        slot = &v->cohort[v->cohort_next % ROSIE_SPK_MAX_COHORT];
        v->cohort_next = (v->cohort_next + 1u) % ROSIE_SPK_MAX_COHORT;
    }
    memset(slot, 0, sizeof(*slot));
    rosie_strlcpy(slot->backend, backend, sizeof(slot->backend));
    slot->dim = dim;
    memcpy(slot->emb, unit, dim * sizeof(float));
    return true;
}

bool rosie_spk_vault_delete(RosieSpeakerVault *v, const char *name) {
    if (!v || !name || !*name) return false;
    bool removed = false;
    size_t out = 0u;
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, name)) {
            removed = true;
            continue;
        }
        if (out != i) v->items[out] = v->items[i];
        out++;
    }
    v->count = out;
    return removed;
}

bool rosie_spk_vault_rename(RosieSpeakerVault *v, const char *old_name, const char *new_name) {
    if (!v || !old_name || !*old_name || !new_name || !*new_name) return false;
    if (rosie_str_ieq(old_name, new_name)) return false;

    bool to_reserved = is_reserved_owner_name(new_name);
    bool found_any = false;
    /* Pre-validate ALL matching profiles before mutating:
     *  - Block renaming any non-owner profile to reserved owner names ("You", "owner").
     *  - Block renaming onto an already-existing profile name of the same backend. */
    for (size_t i = 0u; i < v->count; i++) {
        if (!rosie_str_ieq(v->items[i].name, old_name)) continue;
        found_any = true;
        if (to_reserved && v->items[i].role != ROSIE_ROLE_OWNER) return false;
        for (size_t j = 0u; j < v->count; j++) {
            if (j == i) continue;
            if (rosie_str_ieq(v->items[j].name, new_name) &&
                rosie_str_ieq(v->items[j].backend, v->items[i].backend)) {
                return false;
            }
        }
    }
    if (!found_any) return false;

    int64_t now_ts = rosie_time_wall_secs();
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, old_name)) {
            rosie_strlcpy(v->items[i].name, new_name, sizeof(v->items[i].name));
            v->items[i].updated_ts = now_ts;
        }
    }
    return true;
}

bool rosie_spk_vault_set_role(RosieSpeakerVault *v, const char *name, RosieRole role) {
    if (!v || !name || !*name || !role_is_valid(role)) return false;
    bool changed = false;
    int64_t now_ts = rosie_time_wall_secs();
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, name)) {
            v->items[i].role = role;
            v->items[i].updated_ts = now_ts;
            changed = true;
        }
    }
    return changed;
}

bool rosie_spk_vault_set_prefs(RosieSpeakerVault *v,
                               const char        *name,
                               const char        *lang_opt,
                               const char        *voice_opt) {
    if (!v || !name || !*name) return false;
    bool changed = false;
    int64_t now_ts = rosie_time_wall_secs();
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, name)) {
            if (lang_opt) {
                rosie_strlcpy(v->items[i].preferred_lang, lang_opt, sizeof(v->items[i].preferred_lang));
            }
            if (voice_opt) {
                rosie_strlcpy(v->items[i].tts_voice, voice_opt, sizeof(v->items[i].tts_voice));
            }
            v->items[i].updated_ts = now_ts;
            changed = true;
        }
    }
    return changed;
}

bool rosie_spk_vault_set_agent_prompt(RosieSpeakerVault *v,
                                      const char        *name,
                                      const char        *agent_prompt) {
    if (!v || !name || !*name) return false;
    bool changed = false;
    int64_t now_ts = rosie_time_wall_secs();
    for (size_t i = 0u; i < v->count; i++) {
        if (rosie_str_ieq(v->items[i].name, name)) {
            rosie_strlcpy(v->items[i].agent_prompt,
                          agent_prompt ? agent_prompt : "",
                          sizeof(v->items[i].agent_prompt));
            v->items[i].updated_ts = now_ts;
            changed = true;
        }
    }
    return changed;
}

static float profile_anchor_sim(const RosieSpeakerProfile *pr, const float *emb, uint32_t dim) {
    if (!pr || pr->n_protos == 0u || !emb || dim == 0u || dim > ROSIE_SPK_MAX_DIM) return -2.0f;
    /* Best similarity across ALL user-enrolled device anchor slots (e.g. PC studio mic, tablet MEMS mic,
     * Bluetooth headset) — never lets a PC mic anchor veto a confirmed tablet mic anchor! */
    float best_a = best_anchor_slot_sim(pr, emb, dim);
    if (pr->n_protos <= 1u) return best_a;
    float cent[ROSIE_SPK_MAX_DIM];
    memset(cent, 0, dim * sizeof(float));
    for (uint32_t k = 0u; k < pr->n_protos; k++) {
        float w = (float)(pr->counts[k] ? pr->counts[k] : 1u);
        for (uint32_t d = 0u; d < dim; d++) cent[d] += pr->protos[k][d] * w;
    }
    if (!l2_normalize(cent, dim)) return best_a;
    float sc = rosie_spk_cosine(cent, emb, dim);
    return (sc > best_a) ? sc : best_a;
}

static float profile_best_sim_slot(const RosieSpeakerProfile *pr,
                                   const float               *emb,
                                   uint32_t                   dim,
                                   uint32_t                  *best_slot_out) {
    if (best_slot_out) *best_slot_out = 0u;
    if (!pr || pr->n_protos == 0u) return -2.0f;
    float anchor_s = best_anchor_slot_sim(pr, emb, dim);
    float best1 = -2.0f, best2 = -2.0f;
    uint32_t best_k = 0u;
    for (uint32_t k = 0u; k < pr->n_protos; k++) {
        float s = rosie_spk_cosine(pr->protos[k], emb, dim);
        if (s > best1) { best2 = best1; best1 = s; best_k = k; }
        else if (s > best2) { best2 = s; }
    }
    if (best_slot_out) *best_slot_out = best_k;
    /* When a confirmed multi-mic anchor matches directly, reward it cleanly without diluting
     * across acoustically unrelated device slots! */
    if (anchor_s >= best1 - 0.015f) return best1;
    if (best2 > -1.0f) return best1 * 0.80f + best2 * 0.12f + anchor_s * 0.08f;
    return best1;
}

static float profile_best_sim(const RosieSpeakerProfile *pr, const float *emb, uint32_t dim) {
    return profile_best_sim_slot(pr, emb, dim, NULL);
}

/* Single-speaker hardening: stricter HIGH + anchor bars when no runner-up profile exists. */
#define SPK_SINGLE_HIGH_BUMP   0.02f
#define SPK_SINGLE_ANCHOR_BUMP 0.02f

/* Highest similarity of `emb` against real background/imposter cohort entries (-2 when none). */
static float cohort_best_sim(const RosieSpeakerVault *v, const char *backend,
                             const float *emb, uint32_t dim) {
    float best = -2.0f;
    if (!v || !v->cohort) return best;
    for (size_t i = 0u; i < v->cohort_count; i++) {
        const RosieSpkCohortEntry *e = &v->cohort[i];
        if (e->dim != dim || !rosie_str_ieq(e->backend, backend)) continue;
        float s = rosie_spk_cosine(e->emb, emb, dim);
        if (s > best) best = s;
    }
    return best;
}

/* Real runner-up margin: best enrolled runner-up OR best background-cohort imposter, falling back
 * to the calibrated medium/unknown floor when neither exists (never a fabricated 1.0f!). */
static float compute_real_margin(const RosieSpeakerVault *v, const char *backend,
                                 const float *emb, uint32_t dim,
                                 float best1, float best2, float floor_t) {
    float runner = best2;
    float coh = cohort_best_sim(v, backend, emb, dim);
    if (coh > runner) runner = coh;
    if (runner <= -1.0f) runner = floor_t;
    return best1 - runner;
}

RosieSpkMatchTier rosie_spk_vault_match_ex(const RosieSpeakerVault *v,
                                           const char              *backend,
                                           const float             *emb,
                                           uint32_t                 dim,
                                           char                    *name_out,
                                           size_t                   name_cap,
                                           float                   *sim_out,
                                           float                   *margin_out) {
    if (name_out && name_cap > 0u) name_out[0] = '\0';
    if (sim_out) *sim_out = 0.0f;
    if (margin_out) *margin_out = 0.0f;
    if (!v || v->count == 0u || !backend || !emb || dim == 0u) return ROSIE_SPK_MATCH_NONE;

    float high_t = 0.66f, med_t = 0.52f, margin_t = 0.06f;
    backend_thresholds(backend, NULL, &high_t, &med_t, &margin_t);

    float best1 = -2.0f, best2 = -2.0f;
    size_t n_same = 0u;
    const RosieSpeakerProfile *win = NULL;
    for (size_t i = 0u; i < v->count; i++) {
        const RosieSpeakerProfile *pr = &v->items[i];
        if (pr->dim != dim || !rosie_str_ieq(pr->backend, backend) || pr->n_protos == 0u) continue;
        n_same++;
        float s = profile_best_sim(pr, emb, dim);
        if (s > best1) {
            best2 = best1;
            best1 = s;
            win = pr;
        } else if (s > best2) {
            best2 = s;
        }
    }
    if (!win) return ROSIE_SPK_MATCH_NONE;
    if (sim_out) *sim_out = best1;

    float anchor_s = profile_anchor_sim(win, emb, dim);
    float a_floor  = backend_anchor_floor(backend);
    float eff_high_t = high_t;
    /* H-11: never fabricate `margin = 1.0f` for single-speaker vaults — measure against the real
     * background cohort (or the calibrated medium/imposter floor) and tighten the HIGH bar. */
    float margin = compute_real_margin(v, backend, emb, dim, best1, best2, med_t);
    if (n_same < 2u) {
        eff_high_t += SPK_SINGLE_HIGH_BUMP;
        a_floor    += SPK_SINGLE_ANCHOR_BUMP;
    }
    if (margin_out) *margin_out = margin;
    if (best1 >= eff_high_t && margin >= margin_t &&
        (!win->anchor_locked || anchor_s >= a_floor)) {
        if (name_out && name_cap > 0u) rosie_strlcpy(name_out, win->name, name_cap);
        return ROSIE_SPK_MATCH_HIGH;
    }
    if (best1 >= med_t) {
        if (name_out && name_cap > 0u) rosie_strlcpy(name_out, win->name, name_cap);
        return ROSIE_SPK_MATCH_MEDIUM;
    }
    return ROSIE_SPK_MATCH_NONE;
}

RosieSpkMatchTier rosie_spk_vault_match(const RosieSpeakerVault *v,
                                        const char              *backend,
                                        const float             *emb,
                                        uint32_t                 dim,
                                        char                    *name_out,
                                        size_t                   name_cap,
                                        float                   *sim_out) {
    return rosie_spk_vault_match_ex(v, backend, emb, dim, name_out, name_cap, sim_out, NULL);
}

/* =========================================================================
 * Two-Phase Diarization Session (Online + Retroactive Average-Linkage AHC)
 * ========================================================================= */

void rosie_spk_session_init(RosieSpkSession *s, const char *backend, uint32_t dim, const char *self_name_opt) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    rosie_strlcpy(s->backend, (backend && *backend) ? backend : "dsp32", sizeof(s->backend));
    s->dim = (dim >= 8u && dim <= ROSIE_SPK_MAX_DIM) ? dim : ROSIE_SPK_DSP_DIM;
    rosie_strlcpy(s->self_name, (self_name_opt && *self_name_opt) ? self_name_opt : "You", sizeof(s->self_name));
    s->next_locked_group = 1;
}

void rosie_spk_session_clear(RosieSpkSession *s) {
    if (!s) return;
    free(s->obs);
    memset(s, 0, sizeof(*s));
}

static bool compute_cluster_centroid(const RosieSpkSession *s, int cid, float *cent_out) {
    double acc[ROSIE_SPK_MAX_DIM] = {0};
    double wsum = 0.0;
    for (size_t i = 0u; i < s->count; i++) {
        const RosieSpkObs *o = &s->obs[i];
        if (o->is_you || o->is_overlap || o->cluster_id != cid || o->dim != s->dim) continue;
        double w = (double)(o->weight > 0.05f ? o->weight : 0.05f);
        for (uint32_t d = 0u; d < s->dim; d++) acc[d] += (double)o->emb[d] * w;
        wsum += w;
    }
    if (wsum <= 0.0) return false;
    for (uint32_t d = 0u; d < s->dim; d++) cent_out[d] = (float)(acc[d] / wsum);
    return l2_normalize(cent_out, s->dim);
}

bool rosie_spk_session_add_obs(RosieSpkSession         *s,
                               size_t                   seg_idx,
                               const float             *emb,
                               uint32_t                 dim,
                               float                    duration_s,
                               float                    quality,
                               bool                     is_you,
                               bool                     is_overlap,
                               const RosieSpeakerVault *vault_opt,
                               char                    *label_out,
                               size_t                   label_cap,
                               RosieSpkMatchTier       *tier_out) {
    if (!s) return false;
    if (tier_out) *tier_out = ROSIE_SPK_MATCH_NONE;
    if (label_out && label_cap > 0u) label_out[0] = '\0';

    if (s->count >= s->cap) {
        size_t ncap = s->cap ? (s->cap * 2u) : 64u;
        RosieSpkObs *grown = (RosieSpkObs *)realloc(s->obs, ncap * sizeof(RosieSpkObs));
        if (!grown) return false;
        s->obs = grown;
        s->cap = ncap;
    }

    RosieSpkObs *o = &s->obs[s->count++];
    memset(o, 0, sizeof(*o));
    o->seg_idx    = seg_idx;
    o->is_you     = is_you;
    o->is_overlap = is_overlap;
    float dur_w = ROSIE_CLAMP(duration_s, 0.3f, 12.0f);
    float q_w   = ROSIE_CLAMP(quality, 0.1f, 1.0f);
    o->weight   = dur_w * q_w;

    if (emb && dim == s->dim) {
        o->dim = dim;
        memcpy(o->emb, emb, dim * sizeof(float));
        (void)l2_normalize(o->emb, dim);
    }

    if (is_you) {
        o->cluster_id = 0;
        rosie_strlcpy(o->label, s->self_name, sizeof(o->label));
        if (label_out && label_cap > 0u) rosie_strlcpy(label_out, o->label, label_cap);
        if (tier_out) *tier_out = ROSIE_SPK_MATCH_HIGH;
        return true;
    }

    float merge_t = 0.58f;
    backend_thresholds(s->backend, &merge_t, NULL, NULL, NULL);

    /* Find best existing remote cluster by weighted centroid cosine similarity */
    int max_cid = 0;
    int best_cid = -1;
    float best_sim = -2.0f;
    for (size_t i = 0u; i + 1u < s->count; i++) {
        if (!s->obs[i].is_you && s->obs[i].cluster_id > max_cid) max_cid = s->obs[i].cluster_id;
    }
    if (o->dim == s->dim) {
        float cent[ROSIE_SPK_MAX_DIM];
        for (int cid = 1; cid <= max_cid; cid++) {
            if (!compute_cluster_centroid(s, cid, cent)) continue;
            float sim = rosie_spk_cosine(cent, o->emb, s->dim);
            if (sim > best_sim) { best_sim = sim; best_cid = cid; }
        }
    }

    if (best_cid > 0 && (best_sim >= merge_t || is_overlap || max_cid >= ROSIE_SPK_MAX_CLUSTERS)) {
        o->cluster_id = best_cid;
    } else if (o->dim == s->dim) {
        o->cluster_id = max_cid + 1;
    } else {
        o->cluster_id = (max_cid > 0) ? max_cid : 1;
    }

    /* Check if this cluster already has a locked user name or matches persistent voiceprint vault */
    char matched_name[64] = "";
    RosieSpkMatchTier tier = ROSIE_SPK_MATCH_NONE;
    for (size_t i = 0u; i + 1u < s->count; i++) {
        if (s->obs[i].cluster_id == o->cluster_id && s->obs[i].locked_group > 0) {
            o->locked_group = s->obs[i].locked_group;
            rosie_strlcpy(o->label, s->obs[i].label, sizeof(o->label));
            tier = ROSIE_SPK_MATCH_HIGH;
            break;
        }
    }
    if (!o->label[0] && vault_opt && o->dim == s->dim) {
        float cent[ROSIE_SPK_MAX_DIM];
        const float *qvec = compute_cluster_centroid(s, o->cluster_id, cent) ? cent : o->emb;
        tier = rosie_spk_vault_match(vault_opt, s->backend, qvec, s->dim,
                                     matched_name, sizeof(matched_name), NULL);
        if (tier == ROSIE_SPK_MATCH_HIGH) {
            rosie_strlcpy(o->label, matched_name, sizeof(o->label));
        } else if (tier == ROSIE_SPK_MATCH_MEDIUM) {
            snprintf(o->label, sizeof(o->label), "%.60s?", matched_name);
        }
    }
    if (!o->label[0]) {
        snprintf(o->label, sizeof(o->label), "Speaker %d", o->cluster_id);
    }

    if (label_out && label_cap > 0u) rosie_strlcpy(label_out, o->label, label_cap);
    if (tier_out) *tier_out = tier;
    return true;
}

/* Average-Linkage Agglomerative Hierarchical Clustering over all clean remote observations */
size_t rosie_spk_session_recluster(RosieSpkSession *s, const RosieSpeakerVault *vault_opt) {
    if (!s || s->count == 0u) return 0u;

    /* Collect indices of clean remote observations with valid embeddings */
    size_t *idx = (size_t *)malloc(s->count * sizeof(size_t));
    int    *cid = (int *)malloc(s->count * sizeof(int));
    if (!idx || !cid) { free(idx); free(cid); return 0u; }

    size_t n = 0u;
    for (size_t i = 0u; i < s->count; i++) {
        if (!s->obs[i].is_you && !s->obs[i].is_overlap && s->obs[i].dim == s->dim) {
            idx[n] = i;
            /* Start each observation as its own singleton, except Must-Link locked groups */
            cid[n] = (s->obs[i].locked_group > 0) ? (-s->obs[i].locked_group) : (int)(n + 1u);
            n++;
        }
    }

    if (n == 0u) { free(idx); free(cid); return 0u; }

    /* Precompute pairwise cosine similarity matrix (n <= ~500 -> <1 MB, <1 ms!) */
    float *sim_mat = (float *)malloc(n * n * sizeof(float));
    if (!sim_mat) { free(idx); free(cid); return 0u; }
    for (size_t i = 0u; i < n; i++) {
        sim_mat[i * n + i] = 1.0f;
        for (size_t j = i + 1u; j < n; j++) {
            float v = rosie_spk_cosine(s->obs[idx[i]].emb, s->obs[idx[j]].emb, s->dim);
            sim_mat[i * n + j] = v;
            sim_mat[j * n + i] = v;
        }
    }

    float merge_t = 0.58f;
    backend_thresholds(s->backend, &merge_t, NULL, NULL, NULL);

    /* H-20: O(n^3) Lance-Williams cached cluster-pair AHC (replaces O(nu^3 * n^2) inner scan).
     * Maintains exact weighted average-linkage sums AND min-pair bridge guard in O(k) per merge! */
    int    *c_id    = (int *)malloc(n * sizeof(int));
    bool   *c_alive = (bool *)calloc(n, sizeof(bool));
    double *c_wsum  = (double *)calloc(n, sizeof(double));
    size_t *obs_c   = (size_t *)malloc(n * sizeof(size_t));
    if (!c_id || !c_alive || !c_wsum || !obs_c) {
        free(c_id); free(c_alive); free(c_wsum); free(obs_c);
        free(sim_mat); free(idx); free(cid);
        return 0u;
    }

    size_t nc = 0u;
    for (size_t i = 0u; i < n; i++) {
        size_t found_c = nc;
        if (cid[i] < 0) {
            for (size_t u = 0u; u < nc; u++) {
                if (c_id[u] == cid[i]) { found_c = u; break; }
            }
        }
        if (found_c == nc) {
            c_id[nc]    = cid[i];
            c_alive[nc] = true;
            c_wsum[nc]  = 0.0;
            nc++;
        }
        obs_c[i] = found_c;
        c_wsum[found_c] += (double)s->obs[idx[i]].weight;
    }

    double *pair_wsim = (double *)calloc(nc * nc, sizeof(double));
    float  *pair_min  = (float *)malloc(nc * nc * sizeof(float));
    if (!pair_wsim || !pair_min) {
        free(pair_wsim); free(pair_min);
        free(c_id); free(c_alive); free(c_wsum); free(obs_c);
        free(sim_mat); free(idx); free(cid);
        return 0u;
    }
    for (size_t k = 0u; k < nc * nc; k++) pair_min[k] = 2.0f;

    /* Populate initial cluster-pair matrices in a single O(n^2) pass */
    for (size_t i = 0u; i < n; i++) {
        size_t ci = obs_c[i];
        double wi = (double)s->obs[idx[i]].weight;
        for (size_t j = i + 1u; j < n; j++) {
            size_t cj = obs_c[j];
            if (ci == cj) continue;
            float pij = sim_mat[i * n + j];
            double ws = (double)pij * wi * (double)s->obs[idx[j]].weight;
            pair_wsim[ci * nc + cj] += ws;
            pair_wsim[cj * nc + ci] += ws;
            if (pij < pair_min[ci * nc + cj]) {
                pair_min[ci * nc + cj] = pij;
                pair_min[cj * nc + ci] = pij;
            }
        }
    }

    size_t nu_alive = nc;
    float min_guard = merge_t - 0.10f;
    while (nu_alive > 1u) {
        size_t best_a = nc, best_b = nc;
        float best_avg = -2.0f;
        for (size_t a = 0u; a < nc; a++) {
            if (!c_alive[a]) continue;
            double wa = c_wsum[a];
            if (wa <= 0.0) continue;
            for (size_t b = a + 1u; b < nc; b++) {
                if (!c_alive[b]) continue;
                /* Cannot-Link: two DIFFERENT user-locked groups NEVER merge! */
                if (c_id[a] < 0 && c_id[b] < 0) continue;
                double w_tot = wa * c_wsum[b];
                if (w_tot <= 0.0) continue;
                float min_pair = pair_min[a * nc + b];
                /* Reject bridge merges unless forced over hard cluster cap */
                if (nu_alive <= ROSIE_SPK_MAX_CLUSTERS && min_pair < min_guard) continue;
                float avg = (float)(pair_wsim[a * nc + b] / w_tot);
                if (avg > best_avg) {
                    best_avg = avg;
                    best_a = a;
                    best_b = b;
                }
            }
        }

        if (best_a >= nc || best_b >= nc) break;
        if (best_avg < merge_t && nu_alive <= ROSIE_SPK_MAX_CLUSTERS) break;

        /* Preserve locked group ID (negative) if either cluster was user-locked */
        size_t keep = (c_id[best_a] < 0) ? best_a : ((c_id[best_b] < 0) ? best_b : best_a);
        size_t drop = (keep == best_a) ? best_b : best_a;

        for (size_t x = 0u; x < nc; x++) {
            if (!c_alive[x] || x == keep || x == drop) continue;
            double nw = pair_wsim[keep * nc + x] + pair_wsim[drop * nc + x];
            float  nm = (pair_min[drop * nc + x] < pair_min[keep * nc + x])
                      ? pair_min[drop * nc + x] : pair_min[keep * nc + x];
            pair_wsim[keep * nc + x] = nw;
            pair_wsim[x * nc + keep] = nw;
            pair_min[keep * nc + x]  = nm;
            pair_min[x * nc + keep]  = nm;
        }
        c_wsum[keep] += c_wsum[drop];
        c_alive[drop] = false;
        nu_alive--;

        int keep_id = c_id[keep];
        int drop_id = c_id[drop];
        for (size_t i = 0u; i < n; i++) {
            if (cid[i] == drop_id) cid[i] = keep_id;
        }
    }

    free(pair_wsim);
    free(pair_min);
    free(c_id);
    free(c_alive);
    free(c_wsum);
    free(obs_c);

    /* Canonicalize cluster IDs in chronological order of first appearance (1..K) */
    int raw_map[ROSIE_SPK_MAX_CLUSTERS * 4];
    int locked_for_cid[ROSIE_SPK_MAX_CLUSTERS * 4];
    memset(locked_for_cid, 0, sizeof(locked_for_cid));
    int k_clusters = 0;
    for (size_t i = 0u; i < n; i++) {
        int found = 0;
        for (int k = 0; k < k_clusters; k++) {
            if (raw_map[k] == cid[i]) { found = k + 1; break; }
        }
        if (found == 0 && k_clusters < (int)ROSIE_ARRAY_LEN(raw_map)) {
            raw_map[k_clusters] = cid[i];
            locked_for_cid[k_clusters] = (cid[i] < 0) ? (-cid[i]) : 0;
            k_clusters++;
            found = k_clusters;
        }
        /* H-20 bounds guard: never index locked_for_cid[-1] if > 48 clusters remain unmerged. */
        if (found <= 0) {
            found = (k_clusters > 0) ? k_clusters : 1;
        }
        s->obs[idx[i]].cluster_id = found;
        if (found > 0 && found <= (int)ROSIE_ARRAY_LEN(locked_for_cid) && locked_for_cid[found - 1] > 0) {
            s->obs[idx[i]].locked_group = locked_for_cid[found - 1];
        }
    }

    /* Compute clean quality-weighted centroid for each canonical cluster 1..k_clusters */
    float cents[ROSIE_SPK_MAX_CLUSTERS * 4][ROSIE_SPK_MAX_DIM];
    bool  has_cent[ROSIE_SPK_MAX_CLUSTERS * 4] = {0};
    size_t c_counts[ROSIE_SPK_MAX_CLUSTERS * 4] = {0};
    for (int k = 0; k < k_clusters; k++) {
        has_cent[k] = compute_cluster_centroid(s, k + 1, cents[k]);
    }
    for (size_t i = 0u; i < n; i++) {
        int c = s->obs[idx[i]].cluster_id;
        if (c >= 1 && c <= k_clusters) c_counts[c - 1]++;
    }

    /* Post-AHC micro-cluster consolidation: absorb tiny unlocked noisy remote fragments
     * (<= 3 turns AND < 3% of clean remote turns) into their closest major cluster (>= 8 turns)
     * so 1.5h calls don't leave stray 1-word "Speaker 2..12" shards while preserving real speakers! */
    if (n >= 16u && k_clusters > 1) {
        size_t major_count = 0u;
        size_t major_obs = 0u;
        for (int k = 0; k < k_clusters; k++) {
            if (has_cent[k] && c_counts[k] >= 8u) {
                major_count++;
                major_obs += c_counts[k];
            }
        }
        if (major_count > 0u) {
            bool single_dom = (major_count == 1u && (double)major_obs >= 0.85 * (double)n);
            float orphan_min_sim = single_dom ? 0.24f : 0.34f;
            int remap[ROSIE_SPK_MAX_CLUSTERS * 4];
            bool any_absorbed = false;
            for (int k = 0; k < k_clusters; k++) remap[k] = k + 1;

            for (int k = 0; k < k_clusters; k++) {
                if (!has_cent[k] || locked_for_cid[k] > 0) continue;
                bool is_orphan = (c_counts[k] == 1u) ||
                                 (c_counts[k] >= 2u && c_counts[k] <= 3u && (double)c_counts[k] < 0.05 * (double)n);
                if (!is_orphan) continue;

                int best_maj = -1;
                float best_sim = -2.0f;
                for (int m = 0; m < k_clusters; m++) {
                    if (m == k || !has_cent[m] || c_counts[m] < 8u) continue;
                    float sv = rosie_spk_cosine(cents[k], cents[m], s->dim);
                    if (sv > best_sim) { best_sim = sv; best_maj = m; }
                }
                if (best_maj >= 0 && best_sim >= orphan_min_sim) {
                    remap[k] = best_maj + 1;
                    any_absorbed = true;
                }
            }
            if (any_absorbed) {
                /* Re-compact surviving cluster IDs in chronological order of first appearance (1..K') */
                int compact[ROSIE_SPK_MAX_CLUSTERS * 4];
                int new_locked[ROSIE_SPK_MAX_CLUSTERS * 4];
                memset(compact, 0, sizeof(compact));
                memset(new_locked, 0, sizeof(new_locked));
                int new_k = 0;
                for (size_t i = 0u; i < n; i++) {
                    int old_c = s->obs[idx[i]].cluster_id;
                    int dst_c = (old_c >= 1 && old_c <= k_clusters) ? remap[old_c - 1] : old_c;
                    if (dst_c < 1 || dst_c > k_clusters) dst_c = 1;
                    if (compact[dst_c - 1] == 0) {
                        new_k++;
                        compact[dst_c - 1] = new_k;
                        new_locked[new_k - 1] = locked_for_cid[dst_c - 1];
                    }
                    s->obs[idx[i]].cluster_id = compact[dst_c - 1];
                    if (new_locked[compact[dst_c - 1] - 1] > 0) {
                        s->obs[idx[i]].locked_group = new_locked[compact[dst_c - 1] - 1];
                    }
                }
                k_clusters = new_k;
                memcpy(locked_for_cid, new_locked, sizeof(locked_for_cid));
                for (int k = 0; k < k_clusters; k++) {
                    has_cent[k] = compute_cluster_centroid(s, k + 1, cents[k]);
                }
            }
        }
    }

    /* Assign overlap/short observations to their nearest canonical cluster */
    for (size_t i = 0u; i < s->count; i++) {
        RosieSpkObs *o = &s->obs[i];
        if (o->is_you || (!o->is_overlap && o->dim == s->dim)) continue;
        int best_k = 1;
        float best_s = -2.0f;
        if (o->dim == s->dim) {
            for (int k = 0; k < k_clusters; k++) {
                if (!has_cent[k]) continue;
                float sv = rosie_spk_cosine(cents[k], o->emb, s->dim);
                if (sv > best_s) { best_s = sv; best_k = k + 1; }
            }
        }
        o->cluster_id = best_k;
    }

    /* Resolve final labels per cluster: locked user name > 1-to-1 margin-gated vault match > "Speaker N" */
    char final_lbl[ROSIE_SPK_MAX_CLUSTERS * 4][64];
    char claimed_profiles[ROSIE_SPK_MAX_CLUSTERS * 4][64];
    int  n_claimed = 0;
    for (int k = 0; k < k_clusters; k++) {
        final_lbl[k][0] = '\0';
        int lg = locked_for_cid[k];
        if (lg > 0 && lg <= ROSIE_SPK_MAX_CLUSTERS && s->locked_names[lg - 1][0]) {
            rosie_strlcpy(final_lbl[k], s->locked_names[lg - 1], sizeof(final_lbl[k]));
            if (n_claimed < (int)ROSIE_ARRAY_LEN(claimed_profiles)) {
                rosie_strlcpy(claimed_profiles[n_claimed++], final_lbl[k], sizeof(claimed_profiles[0]));
            }
        }
    }
    if (vault_opt) {
        /* Greedy 1-to-1 matching ordered by highest similarity so two clusters never claim the same person */
        for (int pass = 0; pass < k_clusters; pass++) {
            int best_k = -1;
            float best_s = -2.0f;
            char best_name[64] = "";
            RosieSpkMatchTier best_tier = ROSIE_SPK_MATCH_NONE;
            for (int k = 0; k < k_clusters; k++) {
                if (final_lbl[k][0] || !has_cent[k]) continue;
                char nm[64] = "";
                float sv = 0.0f;
                RosieSpkMatchTier tr = rosie_spk_vault_match(vault_opt, s->backend, cents[k], s->dim,
                                                             nm, sizeof(nm), &sv);
                if (tr == ROSIE_SPK_MATCH_NONE || !nm[0]) continue;
                bool taken = false;
                for (int c = 0; c < n_claimed; c++) {
                    if (rosie_str_ieq(claimed_profiles[c], nm)) { taken = true; break; }
                }
                if (taken) continue;
                if (sv > best_s) {
                    best_s = sv; best_k = k; best_tier = tr;
                    rosie_strlcpy(best_name, nm, sizeof(best_name));
                }
            }
            if (best_k < 0) break;
            if (best_tier == ROSIE_SPK_MATCH_HIGH) {
                rosie_strlcpy(final_lbl[best_k], best_name, sizeof(final_lbl[best_k]));
            } else {
                snprintf(final_lbl[best_k], sizeof(final_lbl[best_k]), "%.60s?", best_name);
            }
            if (n_claimed < (int)ROSIE_ARRAY_LEN(claimed_profiles)) {
                rosie_strlcpy(claimed_profiles[n_claimed++], best_name, sizeof(claimed_profiles[0]));
            }
        }
    }
    for (int k = 0; k < k_clusters; k++) {
        if (!final_lbl[k][0]) snprintf(final_lbl[k], sizeof(final_lbl[k]), "Speaker %d", k + 1);
    }

    size_t changed = 0u;
    for (size_t i = 0u; i < s->count; i++) {
        RosieSpkObs *o = &s->obs[i];
        if (o->is_you) continue;
        int k = o->cluster_id - 1;
        if (k >= 0 && k < k_clusters && strcmp(o->label, final_lbl[k]) != 0) {
            rosie_strlcpy(o->label, final_lbl[k], sizeof(o->label));
            changed++;
        }
    }

    free(sim_mat);
    free(idx);
    free(cid);
    return changed;
}

size_t rosie_spk_session_rename_and_enroll(RosieSpkSession   *s,
                                           const char        *old_label,
                                           const char        *new_name,
                                           RosieSpeakerVault *vault_opt,
                                           const char        *vault_path_opt) {
    if (!s || !old_label || !*old_label || !new_name || !*new_name) return 0u;

    /* Block renaming any remote/non-owner speaker to reserved owner names ("You", "owner"). */
    if (is_reserved_owner_name(new_name)) return 0u;

    /* Strip optional trailing '?' from `old_label` to distinguish confirming a suggestion
     * ("Alex?" -> "Alex") from renaming a different speaker onto an existing vault profile. */
    char old_base[68];
    rosie_strlcpy(old_base, old_label, sizeof(old_base));
    size_t ob_len = strlen(old_base);
    if (ob_len > 0u && old_base[ob_len - 1u] == '?') {
        old_base[ob_len - 1u] = '\0';
    }
    bool same_identity_confirm = rosie_str_ieq(old_base, new_name);

    if (vault_opt) {
        const RosieSpeakerProfile *existing = rosie_spk_vault_find(vault_opt, new_name, s->backend);
        if (existing) {
            /* Never enroll remote observations into an OWNER profile, and block renaming
             * a distinct speaker onto an already-existing profile name of the same backend. */
            if (existing->role == ROSIE_ROLE_OWNER || !same_identity_confirm) {
                return 0u;
            }
        }
    }

    /* Find or allocate a locked Must-Link group for `new_name` */
    int lg = 0;
    for (int g = 1; g < s->next_locked_group && g <= ROSIE_SPK_MAX_CLUSTERS; g++) {
        if (rosie_str_ieq(s->locked_names[g - 1], new_name)) { lg = g; break; }
    }
    if (lg == 0 && s->next_locked_group <= ROSIE_SPK_MAX_CLUSTERS) {
        lg = s->next_locked_group++;
        rosie_strlcpy(s->locked_names[lg - 1], new_name, sizeof(s->locked_names[0]));
    }

    size_t updated = 0u;
    bool enrolled_any = false;
    char sugg_label[68];
    snprintf(sugg_label, sizeof(sugg_label), "%.63s?", old_label);
    for (size_t i = 0u; i < s->count; i++) {
        RosieSpkObs *o = &s->obs[i];
        if (o->is_you) continue;
        if (rosie_str_ieq(o->label, old_label) || rosie_str_ieq(o->label, sugg_label)) {
            rosie_strlcpy(o->label, new_name, sizeof(o->label));
            if (lg > 0) o->locked_group = lg;
            updated++;
            /* Enroll clean non-overlap exemplars with strong acoustic weight */
            if (vault_opt && !o->is_overlap && o->dim == s->dim && o->weight >= 0.8f) {
                if (rosie_spk_vault_adapt(vault_opt, new_name, s->backend, o->emb, o->dim, true)) {
                    enrolled_any = true;
                }
            }
        }
    }
    if (enrolled_any && vault_opt && vault_path_opt && *vault_path_opt) {
        (void)rosie_spk_vault_save(vault_opt, vault_path_opt);
    }
    return updated;
}

size_t rosie_spk_session_adapt_vault(const RosieSpkSession *s,
                                     RosieSpeakerVault     *vault,
                                     const char            *vault_path_opt) {
    if (!s || !vault || s->count == 0u || s->dim < 8u) return 0u;

    float high_t = 0.66f, margin_t = 0.06f;
    backend_thresholds(s->backend, NULL, &high_t, NULL, &margin_t);
    /* Strict continuous-adaptation thresholds: never unsupervised-adapt uncertain matches! */
    float adapt_sim_t    = high_t + 0.03f;
    float adapt_margin_t = margin_t + 0.04f;

    size_t adapted = 0u;
    bool cohort_grew = false;

    /* 1. C-07: Continuously adapt "You" ONLY when an explicit owner anchor ALREADY exists!
     * Passive audio MUST NEVER create or lock a new ROSIE_ROLE_OWNER slot-0 anchor. */
    const RosieSpeakerProfile *self_pr = rosie_spk_vault_find(vault, s->self_name, s->backend);
    if (self_pr && self_pr->n_protos > 0u) {
        for (size_t i = 0u; i < s->count; i++) {
            const RosieSpkObs *o = &s->obs[i];
            if (!o->is_you || o->is_overlap || o->dim != s->dim || o->weight < 1.2f) continue;
            if (rosie_spk_vault_adapt(vault, s->self_name, s->backend, o->emb, o->dim, false)) {
                adapted++;
            }
        }
    }

    /* 2. Continuously adapt high-confidence or user-confirmed remote speaker clusters */
    size_t n_be_profiles = rosie_spk_vault_backend_count(vault, s->backend);
    int max_cid = 0;
    for (size_t i = 0u; i < s->count; i++) {
        if (!s->obs[i].is_you && s->obs[i].cluster_id > max_cid) max_cid = s->obs[i].cluster_id;
    }

    for (int cid = 1; cid <= max_cid; cid++) {
        float cent[ROSIE_SPK_MAX_DIM];
        if (!compute_cluster_centroid(s, cid, cent)) continue;

        /* Check if this cluster was explicitly confirmed by the user */
        int lg = 0;
        for (size_t i = 0u; i < s->count; i++) {
            const RosieSpkObs *o = &s->obs[i];
            if (!o->is_you && o->cluster_id == cid && o->locked_group > 0) {
                lg = o->locked_group;
                break;
            }
        }

        char target_name[64] = "";
        bool confirmed = false;
        if (lg > 0 && lg <= ROSIE_SPK_MAX_CLUSTERS && s->locked_names[lg - 1][0]) {
            rosie_strlcpy(target_name, s->locked_names[lg - 1], sizeof(target_name));
            confirmed = true;
        } else {
            float sim = 0.0f, margin = 0.0f;
            RosieSpkMatchTier tr = rosie_spk_vault_match_ex(vault, s->backend, cent, s->dim,
                                                            target_name, sizeof(target_name),
                                                            &sim, &margin);
            /* H-11: disable wide_margin fast-adapt when < 2 profiles exist in the vault! */
            bool strong_adapt = (sim >= adapt_sim_t && margin >= adapt_margin_t);
            bool wide_margin  = (n_be_profiles >= 2u) && (sim >= high_t && margin >= (margin_t + 0.10f));
            if (tr != ROSIE_SPK_MATCH_HIGH || !target_name[0] || !(strong_adapt || wide_margin)) {
                /* Harvest truly unknown remote speakers as real background AS-Norm cohort vectors. */
                if (tr == ROSIE_SPK_MATCH_NONE &&
                    rosie_spk_vault_add_cohort(vault, s->backend, cent, s->dim)) {
                    cohort_grew = true;
                }
                continue;
            }
        }

        /* Adapt with cluster centroid first */
        if (rosie_spk_vault_adapt(vault, target_name, s->backend, cent, s->dim, confirmed)) {
            adapted++;
        }

        /* Also adapt with up to 3 cleanest individual non-overlap observations for condition diversity */
        size_t top_idx[3] = {0u, 0u, 0u};
        float  top_w[3]   = {-1.0f, -1.0f, -1.0f};
        for (size_t i = 0u; i < s->count; i++) {
            const RosieSpkObs *o = &s->obs[i];
            if (o->is_you || o->is_overlap || o->cluster_id != cid ||
                o->dim != s->dim || o->weight < 1.2f) {
                continue;
            }
            for (int r = 0; r < 3; r++) {
                if (o->weight > top_w[r]) {
                    for (int sh = 2; sh > r; sh--) {
                        top_w[sh]   = top_w[sh - 1];
                        top_idx[sh] = top_idx[sh - 1];
                    }
                    top_w[r]   = o->weight;
                    top_idx[r] = i;
                    break;
                }
            }
        }
        for (int r = 0; r < 3; r++) {
            if (top_w[r] < 1.2f) continue;
            const RosieSpkObs *o = &s->obs[top_idx[r]];
            if (rosie_spk_vault_adapt(vault, target_name, s->backend, o->emb, o->dim, confirmed)) {
                adapted++;
            }
        }
    }

    if ((adapted > 0u || cohort_grew) && vault_path_opt && *vault_path_opt) {
        (void)rosie_spk_vault_save(vault, vault_path_opt);
    }
    return adapted;
}

/* =========================================================================
 * 4. Sub-Segment Turn-Change Diarization & Direct PCM Enrollment
 * ========================================================================= */

static size_t snap_to_energy_valley(const float *pcm, size_t n, size_t center) {
    const size_t half_win = 320u;  /* 20 ms RMS window (40 ms total) */
    const size_t search   = 5120u; /* +/- 320 ms around candidate split */
    size_t lo = (center > search + half_win) ? (center - search) : half_win;
    size_t hi = (center + search + half_win < n) ? (center + search) : (n > half_win ? n - half_win : center);
    if (lo >= hi) return center;

    size_t best_pos = center;
    double best_e = 1e30;
    for (size_t pos = lo; pos <= hi; pos += 160u) { /* 10 ms stride */
        double e = 0.0;
        for (size_t i = pos - half_win; i < pos + half_win; i++) {
            e += (double)pcm[i] * (double)pcm[i];
        }
        if (e < best_e) {
            best_e = e;
            best_pos = pos;
        }
    }
    return best_pos;
}

size_t rosie_spk_detect_turn_splits(RosieSpeakerEncoder *enc,
                                    const float         *pcm,
                                    size_t               n,
                                    RosieSpkSpan        *spans_out,
                                    size_t               max_spans) {
    if (!spans_out || max_spans == 0u || n == 0u) return 0u;
    spans_out[0].start_sample = 0u;
    spans_out[0].end_sample   = n;
    if (!pcm || max_spans == 1u || n < 70400u) return 1u; /* < 4.4 s -> single turn */

    const size_t win_n = 25600u; /* 1.6 s window */
    const size_t hop_n = 12800u; /* 0.8 s hop */
    const size_t max_w = 30u;
    float  w_emb[30][ROSIE_SPK_MAX_DIM];
    size_t w_mid[30];
    bool   w_ok[30];
    memset(w_ok, 0, sizeof(w_ok));

    uint32_t dim = 0u;
    size_t nw = 0u;
    for (size_t off = 0u; off + win_n <= n && nw < max_w; off += hop_n) {
        double e = 0.0;
        for (size_t i = 0u; i < win_n; i += 4u) e += (double)pcm[off + i] * (double)pcm[off + i];
        float rms = (float)sqrt(e / (double)(win_n / 4u));
        w_mid[nw] = off + win_n / 2u;
        if (rms >= 0.014f) {
            uint32_t wd = 0u;
            bool wov = false;
            if (rosie_spk_encoder_extract(enc, pcm + off, win_n, w_emb[nw], &wd, NULL, &wov) &&
                wd > 0u && !wov) {
                if (dim == 0u) dim = wd;
                if (wd == dim) w_ok[nw] = true;
            }
        }
        nw++;
    }
    if (nw < 4u || dim == 0u) return 1u;

    bool is_neural = rosie_spk_encoder_is_neural(enc);
    /* Strict turn-change threshold: prevents false splits on single-speaker intonation shifts,
     * while reliably catching real back-to-back speaker turns! */
    float split_t = is_neural ? 0.44f : 0.64f;

    /* Compute adjacent-window similarity curve for local-minimum detection */
    float adj[30];
    for (size_t i = 0u; i + 1u < nw; i++) {
        adj[i] = (w_ok[i] && w_ok[i + 1u]) ? rosie_spk_cosine(w_emb[i], w_emb[i + 1u], dim) : 1.0f;
    }

    size_t split_pts[ROSIE_SPK_MAX_SPLITS];
    size_t n_splits = 0u;
    size_t max_sp = (max_spans > ROSIE_SPK_MAX_SPLITS ? ROSIE_SPK_MAX_SPLITS : max_spans) - 1u;
    size_t last_split_w = 0u;

    for (size_t k = 1u; k + 2u < nw && n_splits < max_sp; k++) {
        if (k < last_split_w + 2u) continue; /* Enforce >= 1.6 s minimum turn length */
        if (!w_ok[k] || !w_ok[k + 1u]) continue;
        if (adj[k] >= split_t) continue;
        /* Require local minimum on the similarity curve */
        if (k > 0u && adj[k] > adj[k - 1u]) continue;
        if (k + 2u < nw && adj[k] > adj[k + 1u]) continue;

        /* Confirm genuine turn change via left-segment vs right-lookahead centroids */
        float lc[ROSIE_SPK_MAX_DIM] = {0}, rc[ROSIE_SPK_MAX_DIM] = {0};
        int ln = 0, rn = 0;
        for (size_t i = last_split_w; i <= k; i++) {
            if (!w_ok[i]) continue;
            for (uint32_t d = 0u; d < dim; d++) lc[d] += w_emb[i][d];
            ln++;
        }
        size_t r_end = (k + 3u < nw) ? (k + 3u) : (nw - 1u);
        for (size_t i = k + 1u; i <= r_end; i++) {
            if (!w_ok[i]) continue;
            for (uint32_t d = 0u; d < dim; d++) rc[d] += w_emb[i][d];
            rn++;
        }
        if (ln < 1 || rn < 1) continue;
        if (!l2_normalize(lc, dim) || !l2_normalize(rc, dim)) continue;
        if (rosie_spk_cosine(lc, rc, dim) >= split_t) continue;

        size_t raw_cut = (w_mid[k] + w_mid[k + 1u]) / 2u;
        size_t snapped = snap_to_energy_valley(pcm, n, raw_cut);
        /* Ensure snapped cut leaves >= 1.2 s on both sides */
        size_t prev_cut = (n_splits > 0u) ? split_pts[n_splits - 1u] : 0u;
        if (snapped > prev_cut + 19200u && snapped + 19200u < n) {
            split_pts[n_splits++] = snapped;
            last_split_w = k + 1u;
        }
    }

    if (n_splits == 0u) return 1u;

    size_t out_n = 0u;
    size_t cur = 0u;
    for (size_t i = 0u; i < n_splits; i++) {
        spans_out[out_n].start_sample = cur;
        spans_out[out_n].end_sample   = split_pts[i];
        cur = split_pts[i];
        out_n++;
    }
    spans_out[out_n].start_sample = cur;
    spans_out[out_n].end_sample   = n;
    out_n++;
    return out_n;
}

static int spk_cmp_float_asc(const void *a, const void *b) {
    float fa = *(const float *)a;
    float fb = *(const float *)b;
    return (fa > fb) - (fa < fb);
}

/* 80 Hz DC/rumble high-pass filter + robust P90-frame RMS gain normalization to -18 dBFS (0.125).
 * Brings quiet tablet/Bluetooth mics and hot desktop condenser mics onto the exact same loudness
 * operating point without amplifying pure silence or letting single tap/plosive spikes crush gain.
 * Caller owns returned buffer and frees with free(). */
static float *spk_normalize_pcm_hpf(const float *pcm, size_t n) {
    if (!pcm || n == 0u) return NULL;
    float *out = (float *)malloc(n * sizeof(float));
    if (!out) return NULL;

    /* 1st-order HPF (~80 Hz @ 16 kHz): alpha = 1 / (1 + 2*pi*80/16000) ~= 0.9695 */
    float prev_x = 0.0f, prev_y = 0.0f;
    for (size_t i = 0u; i < n; i++) {
        float x = isfinite(pcm[i]) ? pcm[i] : 0.0f;
        if (x > 1.0f) x = 1.0f;
        else if (x < -1.0f) x = -1.0f;
        float y = 0.9695f * (prev_y + x - prev_x);
        prev_x = x;
        prev_y = y;
        out[i] = y;
    }

    const size_t hop = 320u; /* 20 ms @ 16 kHz */
    size_t n_frames = n / hop;
    if (n_frames < 4u) return out;

    float *active_rms = (float *)malloc(n_frames * sizeof(float));
    if (!active_rms) return out;
    size_t n_act = 0u;
    for (size_t f = 0u; f < n_frames; f++) {
        const float *p = out + f * hop;
        double e = 0.0;
        for (size_t k = 0u; k < hop; k++) e += (double)p[k] * (double)p[k];
        float r = sqrtf((float)(e / (double)hop));
        if (r >= 0.002f) active_rms[n_act++] = r;
    }
    if (n_act >= 4u) {
        qsort(active_rms, n_act, sizeof(float), spk_cmp_float_asc);
        size_t p90_idx = (n_act * 90u) / 100u;
        if (p90_idx >= n_act) p90_idx = n_act - 1u;
        float p90 = active_rms[p90_idx];
        if (p90 >= 0.003f) {
            float gain = 0.125f / p90; /* Target -18 dBFS foreground speech */
            if (gain < 0.5f)  gain = 0.5f;
            if (gain > 12.0f) gain = 12.0f;
            for (size_t i = 0u; i < n; i++) {
                float s = out[i] * gain;
                /* Soft knee above 0.92 so peaks never hard-clip into anti-spoof territory */
                if (s > 0.92f)       s = 0.92f + 0.07f * tanhf((s - 0.92f) * 4.0f);
                else if (s < -0.92f) s = -0.92f + 0.07f * tanhf((s + 0.92f) * 4.0f);
                out[i] = s;
            }
        }
    }
    free(active_rms);
    return out;
}

static bool spk_extract_voiced_pcm(const float *pcm,
                                   size_t       n,
                                   float      **voiced_out,
                                   size_t      *voiced_n_out,
                                   size_t      *active_samples_out);

size_t rosie_spk_enroll_pcm(RosieSpeakerEncoder *enc,
                            RosieSpeakerVault   *vault,
                            const char          *name,
                            const float         *pcm,
                            size_t               n) {
    if (!vault || !name || !*name || !pcm || n < 16000u) return 0u;

    /* 1. High-pass filter + robust P90 gain normalization so quiet tablet/headset mics
     *    and loud studio mics enroll identically! */
    float *norm_buf = spk_normalize_pcm_hpf(pcm, n);
    const float *base_pcm = norm_buf ? norm_buf : pcm;

    /* 2. Near-field foreground VAD strips tap pauses, silence, and distant room chatter! */
    float *voiced_buf = NULL;
    size_t voiced_n   = 0u;
    size_t active_n   = n;
    const float *src_pcm = base_pcm;
    size_t       src_n   = n;
    if (spk_extract_voiced_pcm(base_pcm, n, &voiced_buf, &voiced_n, &active_n) &&
        voiced_buf != NULL && voiced_n >= 16000u) {
        src_pcm = voiced_buf;
        src_n   = voiced_n;
    } else {
        free(voiced_buf);
        voiced_buf = NULL;
    }

    const char *be = rosie_spk_encoder_backend_name(enc);
    const size_t seg_n = 32000u; /* 2.0 s exemplar windows */
    const size_t hop_n = 19200u; /* 1.2 s hop (extracts up to 24 windows across a 40s guided session!) */
    size_t enrolled = 0u;

    if (src_n <= seg_n + 8000u) {
        float emb[ROSIE_SPK_MAX_DIM];
        uint32_t dim = 0u;
        float q = 0.0f;
        bool ov = false;
        if (rosie_spk_encoder_extract(enc, src_pcm, src_n, emb, &dim, &q, &ov) && !ov && q >= 0.28f) {
            if (rosie_spk_vault_enroll(vault, name, be, emb, dim)) enrolled++;
        }
        free(voiced_buf);
        free(norm_buf);
        return enrolled;
    }

    /* 3. Extract up to 24 overlapping 2.0 s windows across the full clip (handles 5s..40s+!). */
    enum { ENR_MAX_W = 24 };
    float (*w_embs)[ROSIE_SPK_MAX_DIM] = (float (*)[ROSIE_SPK_MAX_DIM])calloc(ENR_MAX_W, sizeof(*w_embs));
    float w_qs[ENR_MAX_W] = {0};
    if (!w_embs) {
        free(voiced_buf);
        free(norm_buf);
        return 0u;
    }

    size_t step = hop_n;
    if (src_n > seg_n) {
        size_t span = src_n - seg_n;
        size_t min_step = span / (ENR_MAX_W - 1u);
        if (min_step > step) step = min_step;
    }

    uint32_t dim = 0u;
    size_t   nw = 0u;
    for (size_t off = 0u; off + seg_n <= src_n && nw < ENR_MAX_W; off += step) {
        uint32_t wd = 0u;
        float q = 0.0f;
        bool ov = false;
        if (rosie_spk_encoder_extract(enc, src_pcm + off, seg_n, w_embs[nw], &wd, &q, &ov) &&
            wd > 0u && !ov && q >= 0.30f) {
            if (dim == 0u) dim = wd;
            if (wd == dim) {
                w_qs[nw] = q;
                nw++;
            }
        }
    }
    if (nw == 0u || dim == 0u) {
        free(w_embs);
        free(voiced_buf);
        free(norm_buf);
        return 0u;
    }

    /* 4. Self-consistency outlier rejection: if someone talked in the background during one
     *    prompt or a window caught noise, its median cosine to the rest of the session drops
     *    sharply — discard outliers BEFORE computing the confirmed anchor centroid! */
    float med_sim[ENR_MAX_W] = {0};
    bool  keep_w[ENR_MAX_W];
    for (size_t k = 0u; k < nw; k++) keep_w[k] = true;

    if (nw >= 3u) {
        float row_s[ENR_MAX_W];
        float all_med[ENR_MAX_W];
        for (size_t i = 0u; i < nw; i++) {
            size_t cnt = 0u;
            for (size_t j = 0u; j < nw; j++) {
                if (i == j) continue;
                row_s[cnt++] = rosie_spk_cosine(w_embs[i], w_embs[j], dim);
            }
            qsort(row_s, cnt, sizeof(float), spk_cmp_float_asc);
            med_sim[i] = row_s[cnt / 2u];
            all_med[i] = med_sim[i];
        }
        qsort(all_med, nw, sizeof(float), spk_cmp_float_asc);
        float global_med = all_med[nw / 2u];
        float cut = global_med - 0.13f;
        if (cut < 0.32f) cut = 0.32f;
        size_t kept = 0u;
        for (size_t i = 0u; i < nw; i++) {
            keep_w[i] = (med_sim[i] >= cut);
            if (keep_w[i]) kept++;
        }
        if (kept == 0u) {
            size_t best_i = 0u;
            for (size_t i = 1u; i < nw; i++) {
                if (med_sim[i] > med_sim[best_i]) best_i = i;
            }
            keep_w[best_i] = true;
        }
    } else {
        for (size_t i = 0u; i < nw; i++) med_sim[i] = 1.0f;
    }

    /* 5. Compute quality x coherence-weighted denoised centroid as the primary confirmed anchor! */
    double acc[ROSIE_SPK_MAX_DIM] = {0};
    double wsum = 0.0;
    float  cent[ROSIE_SPK_MAX_DIM] = {0};
    bool   have_cent = false;
    for (size_t k = 0u; k < nw; k++) {
        if (!keep_w[k]) continue;
        double w = (double)w_qs[k] * (double)(med_sim[k] > 0.25f ? med_sim[k] : 0.25f);
        for (uint32_t d = 0u; d < dim; d++) acc[d] += (double)w_embs[k][d] * w;
        wsum += w;
    }
    if (wsum > 0.0) {
        for (uint32_t d = 0u; d < dim; d++) cent[d] = (float)(acc[d] / wsum);
        if (l2_normalize(cent, dim)) {
            have_cent = true;
            if (rosie_spk_vault_enroll(vault, name, be, cent, dim)) enrolled++;
        }
    }

    /* 6. Farthest-point selection of up to 3 clean, diverse style exemplars from the inlier cluster
     *    (captures loud/command, soft/close, and conversational variations without flooding slots!). */
    float chosen[4][ROSIE_SPK_MAX_DIM];
    size_t n_chosen = 0u;
    if (have_cent) {
        memcpy(chosen[n_chosen++], cent, dim * sizeof(float));
    }
    const size_t max_exemplars = 3u;
    for (size_t ex = 0u; ex < max_exemplars; ex++) {
        int best_idx = -1;
        float best_min_dist = -1.0f;
        for (size_t k = 0u; k < nw; k++) {
            if (!keep_w[k]) continue;
            float max_sim_to_chosen = -2.0f;
            for (size_t c = 0u; c < n_chosen; c++) {
                float s = rosie_spk_cosine(w_embs[k], chosen[c], dim);
                if (s > max_sim_to_chosen) max_sim_to_chosen = s;
            }
            /* Only add genuinely diverse exemplars (< 0.88 cosine to already-chosen anchors) */
            if (n_chosen > 0u && max_sim_to_chosen >= 0.88f) continue;
            float dist = (n_chosen > 0u) ? (1.0f - max_sim_to_chosen) : w_qs[k];
            if (dist > best_min_dist) {
                best_min_dist = dist;
                best_idx = (int)k;
            }
        }
        if (best_idx < 0) break;
        if (rosie_spk_vault_enroll(vault, name, be, w_embs[best_idx], dim)) {
            enrolled++;
            if (n_chosen < 4u) memcpy(chosen[n_chosen++], w_embs[best_idx], dim * sizeof(float));
        }
        keep_w[best_idx] = false;
    }

    free(w_embs);
    free(voiced_buf);
    free(norm_buf);
    return enrolled;
}

/* Extract a high-SNR unit embedding from arbitrary-length 16 kHz mono PCM (>= 1.0 s).
 * For clips > 4.0 s, averages up to 3 cleanest non-overlap 2.5 s windows so leading/trailing
 * silence never degrades identification or owner verification accuracy! */
static bool extract_clean_query_emb_ex(RosieSpeakerEncoder *enc,
                                       const float         *pcm,
                                       size_t               n,
                                       float               *emb_out,
                                       uint32_t            *dim_out,
                                       float               *quality_out,
                                       bool                *overlap_out) {
    if (quality_out) *quality_out = 0.0f;
    if (overlap_out) *overlap_out = false;
    if (!pcm || n < 16000u || !emb_out || !dim_out) return false;
    *dim_out = 0u;

    const size_t win_n = 40000u; /* 2.5 s */
    if (n <= 64000u) {
        float q = 0.0f;
        bool ov = false;
        uint32_t dim = 0u;
        bool extracted = rosie_spk_encoder_extract(enc, pcm, n, emb_out, &dim, &q, &ov);
        if (quality_out) *quality_out = q;
        if (overlap_out) *overlap_out = ov;
        if (!extracted || dim == 0u || ov || q < 0.25f) {
            return false;
        }
        *dim_out = dim;
        return true;
    }

    double acc[ROSIE_SPK_MAX_DIM] = {0};
    double wsum = 0.0;
    uint32_t dim = 0u;
    size_t used = 0u;
    bool saw_overlap = false;
    float best_q = 0.0f;
    size_t step = (n - win_n) / 3u;
    if (step < 16000u) step = 16000u;

    for (size_t off = 0u; off + win_n <= n && used < 3u; off += step) {
        float w_emb[ROSIE_SPK_MAX_DIM];
        uint32_t wd = 0u;
        float q = 0.0f;
        bool ov = false;
        if (!rosie_spk_encoder_extract(enc, pcm + off, win_n, w_emb, &wd, &q, &ov)) {
            continue;
        }
        if (q > best_q) best_q = q;
        if (ov) { saw_overlap = true; continue; }
        if (wd == 0u || q < 0.28f) continue;
        if (dim == 0u) dim = wd;
        if (wd != dim) continue;
        for (uint32_t d = 0u; d < dim; d++) acc[d] += (double)w_emb[d] * (double)q;
        wsum += (double)q;
        used++;
    }
    if (used == 0u || dim == 0u || wsum <= 0.0) {
        if (quality_out) *quality_out = best_q;
        if (overlap_out) *overlap_out = saw_overlap;
        return false;
    }
    for (uint32_t d = 0u; d < dim; d++) emb_out[d] = (float)(acc[d] / wsum);
    if (!l2_normalize(emb_out, dim)) return false;
    *dim_out = dim;
    if (quality_out) *quality_out = (float)(wsum / (double)used);
    if (overlap_out) *overlap_out = saw_overlap;
    return true;
}

static bool extract_clean_query_emb(RosieSpeakerEncoder *enc,
                                    const float         *pcm,
                                    size_t               n,
                                    float               *emb_out,
                                    uint32_t            *dim_out) {
    return extract_clean_query_emb_ex(enc, pcm, n, emb_out, dim_out, NULL, NULL);
}

static uint64_t spk_splitmix64(uint64_t *state) {
    uint64_t z = (*state += 0x9E3779B97F4A7C15ULL);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31);
}

/* Lightweight pure-C17 acoustic liveness / replay heuristic (`RosieSpkAntispoofFn`).
 * Conservative by design: real live microphones (and clean synthetic unit-test voices) score
 * well below 0.65, while hard-clipped loudspeaker replays, looped digital buffers, or broadband
 * flat-noise spoofs exceed 0.65 and trigger `spoof_suspected`. */
float rosie_spk_antispoof_heuristic(const float *pcm, size_t n, void *userdata) {
    (void)userdata;
    if (!pcm || n < 4800u) return 0.0f;

    size_t clipped = 0u;
    size_t active_samples = 0u;
    double dc_sum = 0.0;
    double sq_sum = 0.0;
    for (size_t i = 0u; i < n; i++) {
        float x = pcm[i];
        float ax = fabsf(x);
        dc_sum += (double)x;
        sq_sum += (double)x * (double)x;
        if (ax >= 0.01f) {
            active_samples++;
            if (ax >= 0.992f) clipped++;
        }
    }
    double rms = sqrt(sq_sum / (double)n);
    if (rms < 1e-4) return 0.0f;
    double dc = fabs(dc_sum / (double)n);

    float score = 0.0f;

    /* 1. Severe loudspeaker/DAC saturation clipping (>18% of active samples pinned at rail) */
    if (active_samples >= 1600u) {
        double clip_ratio = (double)clipped / (double)active_samples;
        if (clip_ratio > 0.18) score += 0.55f;
        else if (clip_ratio > 0.10) score += 0.25f;
    }

    /* 2. Severe DC bias (broken playback/loopback line-in injection) */
    if (dc > 0.25 * rms && dc > 0.04) {
        score += 0.35f;
    }

    /* 3. Exact digital buffer-loop replay check (identical 200 ms windows separated by >= 0.5 s) */
    const size_t blk = 3200u; /* 200 ms */
    if (n >= blk * 4u) {
        size_t exact_matches = 0u;
        for (size_t a = 0u; a + blk <= n / 2u; a += blk) {
            double ae = 0.0;
            for (size_t k = 0u; k < blk; k += 8u) ae += (double)pcm[a + k] * (double)pcm[a + k];
            if (ae < 0.02) continue;
            for (size_t b = a + blk * 2u; b + blk <= n; b += blk) {
                double diff = 0.0;
                for (size_t k = 0u; k < blk; k += 8u) {
                    double d = (double)pcm[a + k] - (double)pcm[b + k];
                    diff += d * d;
                }
                if (diff < 1e-8 * ae) {
                    exact_matches++;
                    break;
                }
            }
        }
        if (exact_matches >= 1u) score += 0.75f;
    }

    /* 4. Broadband spectral flatness check over the core speech band (125 Hz .. 3800 Hz, bins 4..122).
     * Evaluating core speech bins avoids false rejects on Opus-VOIP / tablet MEMS mics whose upper
     * 4-8 kHz spectrum is band-limited while still catching white/pink noise & metallic vocoder spoofs! */
    float re[SPK_FFT_N], im[SPK_FFT_N];
    double sfm_sum = 0.0;
    int sfm_cnt = 0;
    size_t step = (n > SPK_FFT_N * 16u) ? ((n - SPK_FFT_N) / 12u) : SPK_FFT_N;
    if (step < SPK_FFT_N) step = SPK_FFT_N;
    for (size_t off = 0u; off + SPK_FFT_N <= n && sfm_cnt < 12; off += step) {
        double fe = 0.0;
        for (size_t k = 0u; k < SPK_FFT_N; k++) {
            float v = pcm[off + k];
            fe += (double)v * (double)v;
            re[k] = v * (0.54f - 0.46f * (float)cos(2.0 * M_PI * (double)k / (double)(SPK_FFT_N - 1u)));
            im[k] = 0.0f;
        }
        if (sqrt(fe / (double)SPK_FFT_N) < 0.015) continue;
        fft_radix2(re, im, SPK_FFT_N);
        double log_sum = 0.0, arith_sum = 0.0;
        int bins = 0;
        for (size_t k = 4u; k <= 122u; k++) {
            double p = (double)re[k] * (double)re[k] + (double)im[k] * (double)im[k] + 1e-12;
            log_sum += log(p);
            arith_sum += p;
            bins++;
        }
        if (bins > 0 && arith_sum > 0.0) {
            double geo = exp(log_sum / (double)bins);
            double arith = arith_sum / (double)bins;
            sfm_sum += geo / arith;
            sfm_cnt++;
        }
    }
    if (sfm_cnt >= 4) {
        double mean_sfm = sfm_sum / (double)sfm_cnt;
        if (mean_sfm > 0.65) score += 0.55f;
        else if (mean_sfm > 0.50) score += 0.25f;
    }

    return ROSIE_CLAMP(score, 0.0f, 1.0f);
}

/* Helper: keep top-K largest cosine scores for adaptive s-norm (AS-Norm). */
static void asnorm_insert_topk(float *arr, size_t *cnt, size_t cap, float val) {
    if (*cnt < cap) {
        arr[(*cnt)++] = val;
        return;
    }
    size_t min_i = 0u;
    for (size_t i = 1u; i < cap; i++) {
        if (arr[i] < arr[min_i]) min_i = i;
    }
    if (val > arr[min_i]) arr[min_i] = val;
}

/* H-11: Real stored-profile + vault-cohort + structured speech-band AS-Norm z-score.
 * Replaces isotropic Gaussian noise with:
 *   1. Real negative/background embeddings persisted in `vault->cohort` (matching backend & dim).
 *   2. Real non-target enrolled speaker prototypes in `vault->items` (pr != win).
 *   3. When real cohort count < 16, supplements with deterministic speech-band structured cohort
 *      vectors (non-isotropic formant/cepstral decay for dsp32; speech-cone subspace for onnx).
 * Sets `*real_cohort_out` to the count of genuine (non-synthetic) cohort embeddings used so
 * callers can gate HIGH matches on calibrated `asnorm_z` whenever a real cohort is populated. */
static float compute_asnorm_z(const RosieSpeakerVault   *vault,
                              const char                *backend,
                              const RosieSpeakerProfile *win,
                              const float               *q_emb,
                              const float               *m_emb,
                              uint32_t                   dim,
                              float                      raw_sim,
                              uint32_t                  *real_cohort_out) {
    if (real_cohort_out) *real_cohort_out = 0u;
    if (!q_emb || !m_emb || dim < 8u || dim > ROSIE_SPK_MAX_DIM) return 0.0f;

    const size_t k_top = 24u;
    float top_q[24], top_m[24];
    size_t nq = 0u, nm = 0u;
    uint32_t real_cnt = 0u;

    /* 1. Real background/imposter cohort stored in vault */
    if (vault && vault->cohort) {
        for (size_t i = 0u; i < vault->cohort_count; i++) {
            const RosieSpkCohortEntry *e = &vault->cohort[i];
            if (e->dim != dim || !rosie_str_ieq(e->backend, backend)) continue;
            float dq = rosie_spk_cosine(q_emb, e->emb, dim);
            float dm = rosie_spk_cosine(m_emb, e->emb, dim);
            asnorm_insert_topk(top_q, &nq, k_top, dq);
            asnorm_insert_topk(top_m, &nm, k_top, dm);
            real_cnt++;
        }
    }

    /* 2. Real non-target enrolled profiles in vault (anchor + up to 2 diverse slots each) */
    if (vault && vault->items) {
        for (size_t i = 0u; i < vault->count; i++) {
            const RosieSpeakerProfile *pr = &vault->items[i];
            if (pr == win || pr->dim != dim || !rosie_str_ieq(pr->backend, backend) || pr->n_protos == 0u) {
                continue;
            }
            uint32_t lim = pr->n_protos < 3u ? pr->n_protos : 3u;
            for (uint32_t k = 0u; k < lim; k++) {
                float dq = rosie_spk_cosine(q_emb, pr->protos[k], dim);
                float dm = rosie_spk_cosine(m_emb, pr->protos[k], dim);
                asnorm_insert_topk(top_q, &nq, k_top, dq);
                asnorm_insert_topk(top_m, &nm, k_top, dm);
                real_cnt++;
            }
        }
    }
    if (real_cohort_out) *real_cohort_out = real_cnt;

    /* 3. Structured speech-band cohort supplement when real cohort has < 16 vectors
     * (never isotropic white noise: models realistic cepstral decay for dsp32 or a
     * non-zero speech-cone subspace for neural embeddings). */
    if (nq < 16u) {
        uint64_t rng = 0x524F53494553504BULL ^ ((uint64_t)dim * 0x9E3779B97F4A7C15ULL);
        bool is_dsp = (dim == ROSIE_SPK_DSP_DIM);
        float cone[ROSIE_SPK_MAX_DIM];
        if (!is_dsp) {
            for (uint32_t d = 0u; d < dim; d++) {
                uint64_t r = spk_splitmix64(&rng);
                int32_t u = (int32_t)(r & 0xFFFFu) - 32768;
                cone[d] = (float)u;
            }
            (void)l2_normalize(cone, dim);
        }

        uint32_t need = (uint32_t)(24u - nq);
        float c[ROSIE_SPK_MAX_DIM];
        for (uint32_t k = 0u; k < need; k++) {
            for (uint32_t d = 0u; d < dim; d++) {
                uint64_t r = spk_splitmix64(&rng);
                int32_t u0 = (int32_t)((r >>  0) & 0xFFFFu) - 32768;
                int32_t u1 = (int32_t)((r >> 16) & 0xFFFFu) - 32768;
                int32_t u2 = (int32_t)((r >> 32) & 0xFFFFu) - 32768;
                int32_t u3 = (int32_t)((r >> 48) & 0xFFFFu) - 32768;
                float g = (float)(u0 + u1 + u2 + u3) / 65536.0f;
                if (is_dsp) {
                    /* Match extract_dsp32_and_quality() feature energy distribution:
                     * DCT cepstra [0..15] decay with order, std [16..23] smaller, F0 [24] strong. */
                    float w = 0.35f;
                    if (d < 16u)      w = 1.0f / (1.0f + 0.28f * (float)d);
                    else if (d < 24u) w = 0.28f;
                    else if (d == 24u) w = 1.65f;
                    else if (d < 28u) w = 0.45f;
                    else              w = 0.38f;
                    c[d] = g * w;
                } else {
                    /* Neural speech embeddings occupy a shared speech cone (mean cos ~0.18). */
                    c[d] = 0.42f * cone[d] + g * (1.0f / sqrtf((float)dim));
                }
            }
            if (!l2_normalize(c, dim)) continue;
            float dq = rosie_spk_cosine(q_emb, c, dim);
            float dm = rosie_spk_cosine(m_emb, c, dim);
            asnorm_insert_topk(top_q, &nq, k_top, dq);
            asnorm_insert_topk(top_m, &nm, k_top, dm);
        }
    }

    if (nq == 0u || nm == 0u) return 0.0f;

    double sq = 0.0, sq2 = 0.0;
    for (size_t i = 0u; i < nq; i++) { sq += (double)top_q[i]; sq2 += (double)top_q[i] * (double)top_q[i]; }
    double mu_q  = sq / (double)nq;
    double var_q = sq2 / (double)nq - mu_q * mu_q;
    double sd_q  = (var_q > 1e-4) ? sqrt(var_q) : 0.08;

    double sm = 0.0, sm2 = 0.0;
    for (size_t i = 0u; i < nm; i++) { sm += (double)top_m[i]; sm2 += (double)top_m[i] * (double)top_m[i]; }
    double mu_m  = sm / (double)nm;
    double var_m = sm2 / (double)nm - mu_m * mu_m;
    double sd_m  = (var_m > 1e-4) ? sqrt(var_m) : 0.08;

    double z_q = ((double)raw_sim - mu_q) / sd_q;
    double z_m = ((double)raw_sim - mu_m) / sd_m;
    return (float)(0.5 * (z_q + z_m));
}

/* Frame-RMS VAD speech extractor: strips leading/trailing auto-stop silence (e.g. 3.0s tail)
 * and long inter-word pauses so CAM++ embeddings are never diluted by silence and short <1.2s
 * utterances report their true voiced duration rather than raw silence-padded buffer length.
 * Allocates `*voiced_out` (caller frees) when silence trimming occurs; returns false if original
 * `pcm` is already mostly active speech (use `pcm` directly without allocation). */
static bool spk_extract_voiced_pcm(const float *pcm,
                                   size_t       n,
                                   float      **voiced_out,
                                   size_t      *voiced_n_out,
                                   size_t      *active_samples_out) {
    if (voiced_out)         *voiced_out         = NULL;
    if (voiced_n_out)       *voiced_n_out       = 0u;
    if (active_samples_out) *active_samples_out = n;
    if (!pcm || n < 3200u) return false;

    const size_t hop = 320u; /* 20 ms @ 16 kHz */
    size_t n_frames = n / hop;
    if (n_frames < 10u) return false;

    float *rms = (float *)malloc(n_frames * sizeof(float));
    float *sorted_rms = (float *)malloc(n_frames * sizeof(float));
    if (!rms || !sorted_rms) {
        free(rms);
        free(sorted_rms);
        return false;
    }

    float peak_rms = 0.0f;
    float min_rms  = 1e9f;
    size_t n_act = 0u;
    for (size_t f = 0u; f < n_frames; f++) {
        const float *p = pcm + f * hop;
        double e = 0.0;
        for (size_t k = 0u; k < hop; k++) {
            float s = isfinite(p[k]) ? p[k] : 0.0f;
            if (s > 1.0f) s = 1.0f;
            else if (s < -1.0f) s = -1.0f;
            e += (double)s * (double)s;
        }
        float r = sqrtf((float)(e / (double)hop));
        rms[f] = r;
        if (r > peak_rms) peak_rms = r;
        if (r < min_rms)  min_rms  = r;
        if (r >= 0.004f)  sorted_rms[n_act++] = r;
    }

    if (peak_rms < 0.005f || n_act == 0u) {
        free(rms);
        free(sorted_rms);
        if (active_samples_out) *active_samples_out = 0u;
        return false;
    }

    /* Near-field foreground gate using P90 active RMS (immune to single clicks/plosives while
     * rejecting distant room conversations that sit >12 dB below the foreground talker!). */
    qsort(sorted_rms, n_act, sizeof(float), spk_cmp_float_asc);
    size_t p90_idx = (n_act * 90u) / 100u;
    if (p90_idx >= n_act) p90_idx = n_act - 1u;
    float p90_rms = sorted_rms[p90_idx];
    free(sorted_rms);

    float thr = min_rms * 2.4f + 0.004f;
    float fg_thr = p90_rms * 0.24f; /* ~-12.4 dB below foreground speaker */
    if (fg_thr > thr) thr = fg_thr;
    if (thr < 0.006f) thr = 0.006f;
    if (thr > 0.060f) thr = 0.060f;

    uint8_t *keep = (uint8_t *)calloc(n_frames, 1u);
    if (!keep) {
        free(rms);
        return false;
    }

    size_t raw_active = 0u;
    for (size_t f = 0u; f < n_frames; f++) {
        if (rms[f] >= thr) {
            raw_active++;
            /* Keep 100 ms (5 frames) lead-in and hangover so consonants/tails stay intact. */
            size_t lo = (f > 5u) ? (f - 5u) : 0u;
            size_t hi = (f + 5u < n_frames) ? (f + 5u) : (n_frames - 1u);
            for (size_t j = lo; j <= hi; j++) keep[j] = 1u;
        }
    }
    free(rms);

    size_t kept_frames = 0u;
    for (size_t f = 0u; f < n_frames; f++) {
        if (keep[f]) kept_frames++;
    }
    size_t kept_samples = kept_frames * hop;
    if (active_samples_out) *active_samples_out = kept_samples;

    /* If >= 80% of clip is already voiced speech, keep original buffer untouched (zero alloc). */
    if (raw_active == 0u || kept_frames * 5u >= n_frames * 4u) {
        free(keep);
        return false;
    }

    float *buf = (float *)malloc((kept_samples > 0u ? kept_samples : 1u) * sizeof(float));
    if (!buf) {
        free(keep);
        return false;
    }
    size_t out_pos = 0u;
    for (size_t f = 0u; f < n_frames; f++) {
        if (!keep[f]) continue;
        memcpy(buf + out_pos, pcm + f * hop, hop * sizeof(float));
        out_pos += hop;
    }
    free(keep);

    if (voiced_out)   *voiced_out   = buf;
    else              free(buf);
    if (voiced_n_out) *voiced_n_out = out_pos;
    return (voiced_out != NULL && *voiced_out != NULL);
}

/* Score a single extracted unit embedding against all same-backend vault profiles. */
static void score_query_embedding(const RosieSpeakerVault *vault,
                                  const char              *be,
                                  const float             *emb,
                                  uint32_t                 dim,
                                  size_t                   eval_n,
                                  RosieSpkIdResult        *res) {
    if (!vault || !be || !emb || dim == 0u || !res) return;

    float high_t = 0.66f, med_t = 0.52f, margin_t = 0.06f;
    backend_thresholds(be, NULL, &high_t, &med_t, &margin_t);

    /* Stricter bar for 1.2-2.2 s voiced clips; full calibrated bar for >= 2.2 s clips. */
    float short_bump   = (eval_n < 35200u) ? 0.03f : 0.0f;
    float eff_high_t   = high_t + short_bump;
    float eff_margin_t = (eval_n < 35200u) ? (margin_t + 0.03f) : margin_t;

    float best1 = -2.0f, best2 = -2.0f;
    size_t n_same = 0u;
    uint32_t win_slot = 0u;
    const RosieSpeakerProfile *win = NULL;
    for (size_t i = 0u; i < vault->count; i++) {
        const RosieSpeakerProfile *pr = &vault->items[i];
        if (pr->dim != dim || !rosie_str_ieq(pr->backend, be) || pr->n_protos == 0u) continue;
        n_same++;
        uint32_t slot = 0u;
        float s = profile_best_sim_slot(pr, emb, dim, &slot);
        if (s > best1) {
            best2    = best1;
            best1    = s;
            win      = pr;
            win_slot = slot;
        } else if (s > best2) {
            best2 = s;
        }
    }
    if (!win) return;

    float a_floor = backend_anchor_floor(be);
    float margin = compute_real_margin(vault, be, emb, dim, best1, best2, med_t);
    if (n_same < 2u) {
        float bumped = high_t + SPK_SINGLE_HIGH_BUMP;
        if (bumped > eff_high_t) eff_high_t = bumped;
        a_floor += SPK_SINGLE_ANCHOR_BUMP;
    }

    uint32_t real_cohort_sz = 0u;
    res->emb_dim     = dim;
    memcpy(res->emb, emb, dim * sizeof(float));
    res->sim         = best1;
    res->margin      = margin;
    res->anchor_sim  = profile_anchor_sim(win, emb, dim);
    /* Compare against the ACTUAL winning prototype slot (`win->protos[win_slot]`), never hardcoded slot 0! */
    res->asnorm_z    = compute_asnorm_z(vault, be, win, emb, win->protos[win_slot], dim, best1, &real_cohort_sz);
    res->cohort_size = real_cohort_sz;

    bool asnorm_pass = true;
    if (real_cohort_sz >= ROSIE_SPK_COHORT_MIN_GATE) {
        res->asnorm_gated = true;
        float z_min = (eval_n < 35200u) ? 2.0f : 1.5f;
        asnorm_pass = (res->asnorm_z >= z_min);
    }

    if (best1 >= eff_high_t && margin >= eff_margin_t && asnorm_pass &&
        (!win->anchor_locked || res->anchor_sim >= a_floor)) {
        res->tier = ROSIE_SPK_MATCH_HIGH;
    } else if (best1 >= med_t) {
        res->tier = ROSIE_SPK_MATCH_MEDIUM;
    } else {
        res->tier = ROSIE_SPK_MATCH_NONE;
    }

    if (res->tier != ROSIE_SPK_MATCH_NONE) {
        rosie_strlcpy(res->name, win->name, sizeof(res->name));
        res->role = win->role;
        rosie_strlcpy(res->preferred_lang, win->preferred_lang, sizeof(res->preferred_lang));
        rosie_strlcpy(res->tts_voice, win->tts_voice, sizeof(res->tts_voice));
        rosie_strlcpy(res->agent_prompt, win->agent_prompt, sizeof(res->agent_prompt));
    } else {
        res->name[0] = '\0';
        res->role    = ROSIE_ROLE_SANDBOX;
    }
}

RosieSpkMatchTier rosie_spk_identify_pcm_ex(RosieSpeakerEncoder     *enc,
                                            const RosieSpeakerVault *vault,
                                            const float             *pcm,
                                            size_t                   n,
                                            RosieSpkAntispoofFn      antispoof_opt,
                                            void                    *antispoof_ud,
                                            RosieSpkIdResult        *out) {
    RosieSpkIdResult res;
    memset(&res, 0, sizeof(res));
    res.tier       = ROSIE_SPK_MATCH_NONE;
    res.role       = ROSIE_ROLE_SANDBOX;
    res.duration_s = (float)n / (float)SPK_SR;

    /* 1. Anti-spoof runs on RAW un-normalized audio first so clipping / DC bias spoofs are caught! */
    if (pcm && n >= 3200u) {
        RosieSpkAntispoofFn spoof_fn = antispoof_opt ? antispoof_opt : rosie_spk_antispoof_heuristic;
        float spoof_prob = spoof_fn(pcm, n, antispoof_opt ? antispoof_ud : NULL);
        res.spoof_prob = spoof_prob;
        if (spoof_prob > 0.65f) {
            res.spoof_suspected = true;
            res.tier = ROSIE_SPK_MATCH_NONE;
            if (out) *out = res;
            return ROSIE_SPK_MATCH_NONE;
        }
    }

    /* 2. High-pass filter + robust P90 RMS normalization so quiet tablet mics NEVER get starved by VAD! */
    float *norm_buf = (pcm && n >= 3200u) ? spk_normalize_pcm_hpf(pcm, n) : NULL;
    const float *base_pcm = norm_buf ? norm_buf : pcm;

    /* 3. Near-field foreground VAD strips silence & distant room chatter before CAM++. */
    float *voiced_buf = NULL;
    size_t voiced_n = 0u;
    size_t active_n = n;
    const float *eval_pcm = base_pcm;
    size_t       eval_n   = n;
    if (base_pcm && n >= 3200u) {
        if (spk_extract_voiced_pcm(base_pcm, n, &voiced_buf, &voiced_n, &active_n)) {
            eval_pcm       = voiced_buf;
            eval_n         = voiced_n;
            res.duration_s = (float)voiced_n / (float)SPK_SR;
        } else if (active_n < n) {
            res.duration_s = (float)active_n / (float)SPK_SR;
        }
    }

    /* Duration gate: < 1.2 s (< 19200 voiced samples @ 16 kHz) NEVER returns HIGH or MEDIUM. */
    if (!eval_pcm || eval_n < 19200u || active_n < 19200u || !vault || vault->count == 0u) {
        free(voiced_buf);
        free(norm_buf);
        if (out) *out = res;
        return ROSIE_SPK_MATCH_NONE;
    }

    const char *be = rosie_spk_encoder_backend_name(enc);
    float emb[ROSIE_SPK_MAX_DIM];
    uint32_t dim = 0u;
    float q = 0.0f;
    bool ov = false;
    bool ok = extract_clean_query_emb_ex(enc, eval_pcm, eval_n, emb, &dim, &q, &ov);
    res.quality = q;
    res.overlap = ov;
    if (ok && dim > 0u) {
        score_query_embedding(vault, be, emb, dim, eval_n, &res);
    }

    /* 4. Cocktail-party foreground sliding-window rescue:
     *    When background people talk before/after/between the owner's words on a >= 2.0 s clip,
     *    full-clip pooling gets smeared. Scan up to 5 strictly-foreground 1.6 s windows
     *    (rms >= 0.72 * max_win_rms so a faint background talker can NEVER beat the foreground!)
     *    and promote ONLY if a clean non-overlap foreground window achieves a strictly better match! */
    if (eval_n >= 32000u && (res.tier != ROSIE_SPK_MATCH_HIGH || res.overlap)) {
        const size_t wlen = 25600u; /* 1.6 s */
        const size_t max_wins = 5u;
        size_t offs[5];
        float  wrms[5];
        size_t n_wins = 0u;
        size_t span = eval_n - wlen;
        size_t step = (span > 0u) ? (span / (max_wins - 1u)) : wlen;
        if (step < 6400u) step = 6400u; /* >= 0.4 s hop */

        float max_wrms = 0.0f;
        for (size_t off = 0u; off + wlen <= eval_n && n_wins < max_wins; off += step) {
            double e = 0.0;
            for (size_t k = 0u; k < wlen; k += 4u) {
                e += (double)eval_pcm[off + k] * (double)eval_pcm[off + k];
            }
            float r = sqrtf((float)(e / (double)(wlen / 4u)));
            offs[n_wins] = off;
            wrms[n_wins] = r;
            if (r > max_wrms) max_wrms = r;
            n_wins++;
        }

        RosieSpkIdResult best_win_res = res;
        bool improved = false;
        for (size_t wi = 0u; wi < n_wins; wi++) {
            /* Strictly foreground windows only: never rescue a quiet background voice! */
            if (max_wrms > 0.0f && wrms[wi] < max_wrms * 0.72f) continue;
            float w_emb[ROSIE_SPK_MAX_DIM];
            uint32_t w_dim = 0u;
            float w_q = 0.0f;
            bool w_ov = false;
            if (!rosie_spk_encoder_extract(enc, eval_pcm + offs[wi], wlen, w_emb, &w_dim, &w_q, &w_ov)) {
                continue;
            }
            if (w_ov || w_dim == 0u || w_q < 0.25f) continue;

            RosieSpkIdResult cand;
            memset(&cand, 0, sizeof(cand));
            cand.duration_s = res.duration_s;
            cand.spoof_prob = res.spoof_prob;
            cand.quality    = w_q;
            cand.overlap    = false;
            score_query_embedding(vault, be, w_emb, w_dim, eval_n, &cand);

            bool strictly_better =
                (cand.tier > best_win_res.tier) ||
                (cand.tier == best_win_res.tier && cand.tier != ROSIE_SPK_MATCH_NONE &&
                 cand.sim > best_win_res.sim + 0.02f);
            if (strictly_better || (res.overlap && cand.tier != ROSIE_SPK_MATCH_NONE)) {
                best_win_res = cand;
                improved = true;
            }
        }
        if (improved) {
            res = best_win_res;
        }
    }

    free(voiced_buf);
    free(norm_buf);
    if (out) *out = res;
    return res.tier;
}

RosieSpkMatchTier rosie_spk_identify_pcm(RosieSpeakerEncoder     *enc,
                                         const RosieSpeakerVault *vault,
                                         const float             *pcm,
                                         size_t                   n,
                                         char                    *name_out,
                                         size_t                   name_cap,
                                         float                   *sim_out,
                                         float                   *margin_out) {
    if (name_out && name_cap > 0u) name_out[0] = '\0';
    if (sim_out) *sim_out = 0.0f;
    if (margin_out) *margin_out = 0.0f;
    if (!vault || vault->count == 0u || !pcm || n < 16000u) return ROSIE_SPK_MATCH_NONE;

    float emb[ROSIE_SPK_MAX_DIM];
    uint32_t dim = 0u;
    if (!extract_clean_query_emb(enc, pcm, n, emb, &dim)) return ROSIE_SPK_MATCH_NONE;

    const char *be = rosie_spk_encoder_backend_name(enc);
    return rosie_spk_vault_match_ex(vault, be, emb, dim, name_out, name_cap, sim_out, margin_out);
}

bool rosie_spk_verify_speaker(RosieSpeakerEncoder     *enc,
                              const RosieSpeakerVault *vault,
                              const char              *expected_name,
                              const float             *pcm,
                              size_t                   n,
                              float                   *sim_out,
                              float                   *margin_out) {
    if (sim_out) *sim_out = 0.0f;
    if (margin_out) *margin_out = 0.0f;
    if (!vault || !expected_name || !*expected_name || !pcm || n < 16000u) return false;

    const char *be = rosie_spk_encoder_backend_name(enc);
    const RosieSpeakerProfile *target = rosie_spk_vault_find(vault, expected_name, be);
    if (!target || target->n_protos == 0u) return false;

    float emb[ROSIE_SPK_MAX_DIM];
    uint32_t dim = 0u;
    if (!extract_clean_query_emb(enc, pcm, n, emb, &dim) || dim != target->dim) return false;

    float target_sim = profile_best_sim(target, emb, dim);
    float anchor_sim = rosie_spk_cosine(target->protos[0], emb, dim);

    float best_other = -2.0f;
    size_t n_other = 0u;
    for (size_t i = 0u; i < vault->count; i++) {
        const RosieSpeakerProfile *pr = &vault->items[i];
        if (pr == target || pr->dim != dim || !rosie_str_ieq(pr->backend, be) || pr->n_protos == 0u) {
            continue;
        }
        n_other++;
        float os = profile_best_sim(pr, emb, dim);
        if (os > best_other) best_other = os;
    }

    float high_t = 0.66f, med_t = 0.52f, margin_t = 0.06f;
    backend_thresholds(be, NULL, &high_t, &med_t, &margin_t);
    float a_floor = backend_anchor_floor(be);
    float margin = compute_real_margin(vault, be, emb, dim, target_sim, best_other, med_t);
    if (n_other == 0u) {
        high_t  += SPK_SINGLE_HIGH_BUMP;
        a_floor += SPK_SINGLE_ANCHOR_BUMP;
    }
    if (sim_out) *sim_out = target_sim;
    if (margin_out) *margin_out = margin;

    uint32_t real_cohort_sz = 0u;
    float z = compute_asnorm_z(vault, be, target, emb, target->protos[0], dim, target_sim, &real_cohort_sz);
    bool asnorm_pass = (real_cohort_sz < ROSIE_SPK_COHORT_MIN_GATE) || (z >= 1.5f);

    return (target_sim >= high_t) &&
           (!target->anchor_locked || anchor_sim >= a_floor) &&
           (margin >= margin_t) &&
           asnorm_pass;
}
