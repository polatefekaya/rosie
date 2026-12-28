/* Pure C17 Meeting Audio DSP, Acoustic Echo/Bleed Gate, Speaker Diarizer & Seekable Opus Archive. */
#ifndef _WIN32
#  ifdef __linux__
#    ifndef _GNU_SOURCE
#      define _GNU_SOURCE
#    endif
#  else
#    ifndef _XOPEN_SOURCE
#      define _XOPEN_SOURCE 700
#    endif
#  endif
#endif

#include "rosie_meeting_dsp.h"

#include "rosie_base.h"
#include "rosie_codec.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#else
#  include <fcntl.h>
#  include <signal.h>
#  include <sys/stat.h>
#  include <sys/wait.h>
#  include <unistd.h>
#  ifdef __linux__
#    include <sys/syscall.h>
#  endif
#endif

#define ROSIE_MEETING_MAX_DECODE_SAMPLES ((size_t)ROSIE_MEETING_SR * 3600u * 4u) /* 4 hours @ 16 kHz */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static float block_rms(const float *pcm, size_t n) {
    if (!pcm || n == 0) return 0.0f;
    double sum = 0.0;
    for (size_t i = 0; i < n; i++) {
        double v = (double)pcm[i];
        sum += v * v;
    }
    return (float)sqrt(sum / (double)n);
}

/* =========================================================================
 * 1. Acoustic Echo / Speaker-Bleed Gate
 * ========================================================================= */

void rosie_echo_gate_init(RosieEchoGate *g) {
    if (!g) return;
    memset(g, 0, sizeof(*g));
    g->bleed_ratio = 0.28f;
}

float rosie_echo_gate_feed_sys(RosieEchoGate *g, const float *sys_pcm, size_t n) {
    if (!g || !sys_pcm || n == 0) return g ? g->sys_env : 0.0f;
    float rms = block_rms(sys_pcm, n);
    float alpha = (rms > g->sys_env) ? 0.45f : 0.08f;
    g->sys_env = g->sys_env * (1.0f - alpha) + rms * alpha;

    const size_t ring_n = ROSIE_ARRAY_LEN(g->sys_ring);
    for (size_t i = 0; i < n; i++) {
        g->sys_ring[g->sys_ring_pos] = sys_pcm[i];
        g->sys_ring_pos++;
        if (g->sys_ring_pos >= ring_n) {
            g->sys_ring_pos = 0;
            g->sys_ring_filled = true;
        }
    }
    return g->sys_env;
}

/* Normalized peak cross-correlation across acoustic lags 0..50 ms (subsampled by 4 for <0.02 ms CPU). */
static float compute_bleed_corr(const RosieEchoGate *g, const float *mic_pcm, size_t n) {
    const size_t ring_n = ROSIE_ARRAY_LEN(g->sys_ring);
    if (!g->sys_ring_filled || n < 64) return 0.0f;

    size_t win = n < 320 ? n : 320;
    double mic_e = 1e-9;
    for (size_t i = 0; i < win; i += 2) {
        mic_e += (double)mic_pcm[i] * (double)mic_pcm[i];
    }

    float best = 0.0f;
    /* Search delays from 0 to 800 samples (50 ms @ 16 kHz) in 16-sample (1 ms) steps */
    for (size_t lag = 0; lag <= 800; lag += 16) {
        double dot = 0.0;
        double sys_e = 1e-9;
        size_t base = (g->sys_ring_pos + ring_n - ((win + lag) % ring_n)) % ring_n;
        for (size_t i = 0; i < win; i += 2) {
            float sv = g->sys_ring[(base + i) % ring_n];
            float mv = mic_pcm[i];
            dot   += (double)sv * (double)mv;
            sys_e += (double)sv * (double)sv;
        }
        float c = (float)(fabs(dot) / sqrt(mic_e * sys_e));
        if (c > best) best = c;
    }
    return best;
}

bool rosie_echo_gate_is_bleed(RosieEchoGate *g, const float *mic_pcm, size_t n, float *mic_rms_out) {
    if (!g || !mic_pcm || n == 0) {
        if (mic_rms_out) *mic_rms_out = 0.0f;
        return false;
    }
    float rms = block_rms(mic_pcm, n);
    float alpha = (rms > g->mic_env) ? 0.45f : 0.12f;
    g->mic_env = g->mic_env * (1.0f - alpha) + rms * alpha;
    if (mic_rms_out) *mic_rms_out = g->mic_env;

    /* If system audio is quiet, never gate the microphone. */
    if (g->sys_env < 0.015f) return false;

    /* Strong direct voice override: user speaking loudly near mic overrides bleed gate (barge-in). */
    float expected_bleed = g->sys_env * g->bleed_ratio;
    float corr = compute_bleed_corr(g, mic_pcm, n);

    if (corr >= 0.46f && rms < g->sys_env * 1.15f) {
        /* Adapt estimated room speaker->mic coupling smoothly */
        float ratio = rms / (g->sys_env + 1e-6f);
        if (ratio > 0.05f && ratio < 0.90f) {
            g->bleed_ratio = g->bleed_ratio * 0.92f + ratio * 0.08f;
        }
        return true;
    }
    if (rms <= expected_bleed * 1.25f && corr >= 0.24f) {
        return true;
    }
    return false;
}

/* =========================================================================
 * 2. Crash-Safe Rolling VAD Track Chunker
 * ========================================================================= */

void rosie_track_chunker_init(RosieTrackChunker *c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    c->noise_floor    = 0.004f;
    c->min_chunk_ms   = 2400;
    c->pause_flush_ms = 900;
    c->max_chunk_ms   = 22000;
    c->overlap_ms     = 1200;
    c->speech_thresh  = 0.012f;
}

void rosie_track_chunker_clear(RosieTrackChunker *c) {
    if (!c) return;
    free(c->pcm);
    memset(c, 0, sizeof(*c));
}

static bool chunker_append(RosieTrackChunker *c, const float *pcm, size_t n) {
    if (c->len + n > c->cap) {
        size_t next = c->cap ? c->cap * 2 : 32768;
        while (next < c->len + n) next *= 2;
        float *grown = (float *)realloc(c->pcm, next * sizeof(float));
        if (!grown) return false;
        c->pcm = grown;
        c->cap = next;
    }
    memcpy(c->pcm + c->len, pcm, n * sizeof(float));
    c->len += n;
    return true;
}

static bool chunker_emit(RosieTrackChunker *c, float **out_pcm, size_t *out_len, int64_t *out_start_ms) {
    if (!c->pcm || c->len < (size_t)(ROSIE_MEETING_SR * 35 / 100)) {
        c->len = 0;
        c->speech_frames = 0;
        c->silence_frames = 0;
        c->in_speech = false;
        c->pending_overlap = false;
        return false;
    }
    float *copy = (float *)malloc(c->len * sizeof(float));
    if (!copy) return false;
    memcpy(copy, c->pcm, c->len * sizeof(float));
    if (out_pcm)      *out_pcm      = copy;
    else              free(copy);
    if (out_len)      *out_len      = c->len;
    if (out_start_ms) *out_start_ms = c->chunk_start_ms;

    c->last_chunk_overlapped = c->pending_overlap;
    c->pending_overlap = false;
    c->len = 0;
    c->speech_frames = 0;
    c->silence_frames = 0;
    c->in_speech = false;
    return true;
}

bool rosie_track_chunker_feed(
    RosieTrackChunker *c,
    const float       *pcm,
    size_t             n,
    int64_t            now_ms,
    bool               is_gated,
    float            **out_pcm,
    size_t            *out_len,
    int64_t           *out_start_ms
) {
    if (!c || !pcm || n == 0) return false;
    float rms = is_gated ? 0.0f : block_rms(pcm, n);
    int block_ms = (int)((n * 1000) / ROSIE_MEETING_SR);
    if (block_ms < 1) block_ms = 1;

    float dyn_thresh = c->noise_floor * 2.6f;
    if (dyn_thresh < c->speech_thresh) dyn_thresh = c->speech_thresh;
    bool voiced = !is_gated && (rms >= dyn_thresh);

    if (!voiced) {
        if (!is_gated) {
            c->noise_floor = c->noise_floor * 0.97f + rms * 0.03f;
            if (c->noise_floor < 0.0015f) c->noise_floor = 0.0015f;
            if (c->noise_floor > 0.015f)  c->noise_floor = 0.015f;
        }
        if (c->in_speech) {
            /* Keep short silence inside utterance for natural phrasing; do not count
             * echo-gated frames as genuine user silence. */
            if (!is_gated) {
                chunker_append(c, pcm, n);
                c->silence_frames += block_ms;
            }
            int total_ms = (int)((c->len * 1000) / ROSIE_MEETING_SR);
            int need_pause = (total_ms >= 14000) ? (c->pause_flush_ms / 2) : c->pause_flush_ms;
            if (c->silence_frames >= need_pause && c->speech_frames >= c->min_chunk_ms) {
                return chunker_emit(c, out_pcm, out_len, out_start_ms);
            }
            if (c->silence_frames >= c->pause_flush_ms * 2) {
                /* Short non-speech burst (< min_chunk_ms) -> flush if >= 0.45 s speech, else drop */
                if (c->speech_frames >= 450) {
                    return chunker_emit(c, out_pcm, out_len, out_start_ms);
                }
                c->len = 0;
                c->speech_frames = 0;
                c->silence_frames = 0;
                c->in_speech = false;
                c->pending_overlap = false;
            }
        }
        return false;
    }

    if (!c->in_speech) {
        c->in_speech = true;
        c->chunk_start_ms = now_ms;
        c->len = 0;
        c->speech_frames = 0;
        c->silence_frames = 0;
        c->pending_overlap = false;
    }
    chunker_append(c, pcm, n);
    c->speech_frames += block_ms;
    c->silence_frames = 0;

    int total_ms = (int)((c->len * 1000) / ROSIE_MEETING_SR);
    if (total_ms >= c->max_chunk_ms) {
        /* Hard upper cap hit mid-monologue: emit chunk AND retain `overlap_ms` pre-roll tail
         * so words right at the 22 s boundary are NEVER chopped in half! */
        size_t keep_n = (c->overlap_ms > 0)
                      ? (size_t)(((int64_t)c->overlap_ms * ROSIE_MEETING_SR) / 1000)
                      : 0u;
        if (keep_n >= c->len) keep_n = 0u;
        float *tail_copy = NULL;
        if (keep_n > 0u) {
            tail_copy = (float *)malloc(keep_n * sizeof(float));
            if (tail_copy) memcpy(tail_copy, c->pcm + (c->len - keep_n), keep_n * sizeof(float));
            else keep_n = 0u;
        }
        int64_t next_start = now_ms - (int64_t)((keep_n * 1000u) / ROSIE_MEETING_SR);
        if (next_start < 0) next_start = 0;
        bool emitted = chunker_emit(c, out_pcm, out_len, out_start_ms);
        if (tail_copy && keep_n > 0u) {
            if (chunker_append(c, tail_copy, keep_n)) {
                c->in_speech = true;
                c->chunk_start_ms = next_start;
                c->speech_frames = (int)((keep_n * 1000u) / ROSIE_MEETING_SR);
                c->silence_frames = 0;
                c->pending_overlap = true;
            }
            free(tail_copy);
        }
        return emitted;
    }
    return false;
}

bool rosie_track_chunker_flush(
    RosieTrackChunker *c,
    float            **out_pcm,
    size_t            *out_len,
    int64_t           *out_start_ms
) {
    if (!c || !c->in_speech || c->speech_frames < 350) {
        if (c) {
            c->len = 0;
            c->in_speech = false;
            c->speech_frames = 0;
            c->silence_frames = 0;
            c->pending_overlap = false;
        }
        return false;
    }
    return chunker_emit(c, out_pcm, out_len, out_start_ms);
}

/* =========================================================================
 * 3. Pure-C17 Lightweight Speaker Diarizer (Phase 12.3)
 *
 * Extracts a 16-dim acoustic voiceprint:
 *   [0..11]  : 12 log-mel band energies (120 Hz .. 4200 Hz via Goertzel resonators)
 *   [12]     : Mean fundamental frequency (F0 pitch via autocorrelation, 75..340 Hz)
 *   [13]     : Pitch variance / expressiveness
 *   [14]     : Spectral centroid / brightness (ZCR)
 *   [15]     : Low/high spectral tilt ratio
 * ========================================================================= */

static const float kMelFreqs[12] = {
    140.0f, 210.0f, 300.0f, 420.0f, 570.0f, 760.0f,
    1000.0f, 1300.0f, 1680.0f, 2150.0f, 2750.0f, 3550.0f
};

static float goertzel_power(const float *frame, size_t n, float freq_hz) {
    double w = 2.0 * M_PI * (double)freq_hz / (double)ROSIE_MEETING_SR;
    double coeff = 2.0 * cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (size_t i = 0; i < n; i++) {
        double hann = 0.5 * (1.0 - cos(2.0 * M_PI * (double)i / (double)(n - 1)));
        s0 = (double)frame[i] * hann + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    double p = s1 * s1 + s2 * s2 - coeff * s1 * s2;
    return (p > 0.0) ? (float)p : 0.0f;
}

static float estimate_pitch_hz(const float *frame, size_t n) {
    /* Lag range: 47 (~340 Hz) .. 213 (~75 Hz) at 16 kHz */
    if (n < 320) return 0.0f;
    double e0 = 1e-9;
    for (size_t i = 0; i < n; i++) e0 += (double)frame[i] * (double)frame[i];

    int best_lag = 0;
    double best_r = 0.0;
    for (int lag = 47; lag <= 213; lag += 2) {
        double acc = 0.0;
        size_t lim = n - (size_t)lag;
        for (size_t i = 0; i < lim; i++) {
            acc += (double)frame[i] * (double)frame[i + (size_t)lag];
        }
        double r = acc / e0;
        if (r > best_r) {
            best_r = r;
            best_lag = lag;
        }
    }
    if (best_r < 0.28 || best_lag <= 0) return 0.0f;
    return (float)ROSIE_MEETING_SR / (float)best_lag;
}

bool rosie_voiceprint_extract(const float *pcm, size_t n, float out_vec[ROSIE_VOICEPRINT_DIM]) {
    if (!pcm || !out_vec || n < 4800) return false; /* need >= 0.3 s */

    double band_sum[12] = {0};
    double f0_sum = 0.0, f0_sq = 0.0;
    double zcr_sum = 0.0;
    int voiced_frames = 0;
    int f0_frames = 0;

    const size_t step = 320; /* 20 ms hop */
    const size_t win  = 400; /* 25 ms frame */
    for (size_t off = 0; off + win <= n; off += step) {
        const float *fr = pcm + off;
        float rms = block_rms(fr, win);
        if (rms < 0.012f) continue;

        voiced_frames++;
        for (int b = 0; b < 12; b++) {
            float p = goertzel_power(fr, win, kMelFreqs[b]);
            band_sum[b] += log1p((double)p * 8.0);
        }
        int zc = 0;
        for (size_t i = 1; i < win; i++) {
            if ((fr[i] >= 0.0f) != (fr[i - 1] >= 0.0f)) zc++;
        }
        zcr_sum += (double)zc / (double)win;

        float f0 = estimate_pitch_hz(fr, win);
        if (f0 > 70.0f && f0 < 350.0f) {
            double log_f0 = log((double)f0 / 150.0);
            f0_sum += log_f0;
            f0_sq  += log_f0 * log_f0;
            f0_frames++;
        }
    }

    if (voiced_frames < 8) return false;

    /* Cepstral mean-subtraction across mel bands so volume/mic gain cancels out */
    double band_mean = 0.0;
    for (int b = 0; b < 12; b++) {
        band_sum[b] /= (double)voiced_frames;
        band_mean += band_sum[b];
    }
    band_mean /= 12.0;

    for (int b = 0; b < 12; b++) {
        out_vec[b] = (float)(band_sum[b] - band_mean);
    }
    double f0_mean = f0_frames > 0 ? (f0_sum / (double)f0_frames) : 0.0;
    double f0_var  = f0_frames > 2 ? (f0_sq / (double)f0_frames - f0_mean * f0_mean) : 0.0;
    if (f0_var < 0.0) f0_var = 0.0;

    /* Weight pitch strongly: male vs female vs distinct baritone/soprano separates cleanly */
    out_vec[12] = (float)(f0_mean * 2.6);
    out_vec[13] = (float)(sqrt(f0_var) * 1.4);
    out_vec[14] = (float)((zcr_sum / (double)voiced_frames - 0.12) * 3.5);
    double low_e  = (band_sum[0] + band_sum[1] + band_sum[2]) / 3.0;
    double high_e = (band_sum[8] + band_sum[9] + band_sum[10] + band_sum[11]) / 4.0;
    out_vec[15] = (float)((low_e - high_e) * 0.45);

    /* L2 normalize */
    double norm = 0.0;
    for (int i = 0; i < ROSIE_VOICEPRINT_DIM; i++) {
        norm += (double)out_vec[i] * (double)out_vec[i];
    }
    norm = sqrt(norm);
    if (norm < 1e-6) return false;
    for (int i = 0; i < ROSIE_VOICEPRINT_DIM; i++) {
        out_vec[i] = (float)((double)out_vec[i] / norm);
    }
    return true;
}

void rosie_speaker_cluster_init(RosieSpeakerCluster *sc) {
    if (!sc) return;
    memset(sc, 0, sizeof(*sc));
    sc->merge_threshold = 0.84f;
}

int rosie_speaker_cluster_assign(RosieSpeakerCluster *sc, const float *pcm, size_t n) {
    if (!sc || !pcm) return 0;
    float vp[ROSIE_VOICEPRINT_DIM];
    if (!rosie_voiceprint_extract(pcm, n, vp)) {
        return sc->num_speakers > 0 ? 1 : 0;
    }

    int best_idx = -1;
    float best_sim = -2.0f;
    for (int s = 0; s < sc->num_speakers; s++) {
        float dot = 0.0f;
        for (int i = 0; i < ROSIE_VOICEPRINT_DIM; i++) {
            dot += sc->centroids[s][i] * vp[i];
        }
        if (dot > best_sim) {
            best_sim = dot;
            best_idx = s;
        }
    }

    if (best_idx >= 0 && (best_sim >= sc->merge_threshold || sc->num_speakers >= ROSIE_MEETING_MAX_SPEAKERS)) {
        /* Running EMA update + re-normalize centroid */
        int cnt = sc->counts[best_idx];
        float w = (cnt < 8) ? (1.0f / (float)(cnt + 1)) : 0.12f;
        double norm = 0.0;
        for (int i = 0; i < ROSIE_VOICEPRINT_DIM; i++) {
            sc->centroids[best_idx][i] = sc->centroids[best_idx][i] * (1.0f - w) + vp[i] * w;
            norm += (double)sc->centroids[best_idx][i] * (double)sc->centroids[best_idx][i];
        }
        norm = sqrt(norm);
        if (norm > 1e-6) {
            for (int i = 0; i < ROSIE_VOICEPRINT_DIM; i++) {
                sc->centroids[best_idx][i] = (float)((double)sc->centroids[best_idx][i] / norm);
            }
        }
        sc->counts[best_idx]++;
        return best_idx + 1;
    }

    int slot = sc->num_speakers++;
    memcpy(sc->centroids[slot], vp, sizeof(vp));
    sc->counts[slot] = 1;
    return slot + 1;
}

/* =========================================================================
 * 4. Compact Seekable Opus Archive (.vma)
 *
 * File format (little-endian):
 *   Header (16 bytes):
 *     [0..3]   "VMA1" magic
 *     [4]      codec_id (VWP_CODEC_OPUS or VWP_CODEC_PCM16)
 *     [5]      reserved (0)
 *     [6..7]   sample_rate (16000)
 *     [8..11]  frame_count (uint32, updated on close)
 *     [12..15] frame_samples (320 = 20 ms)
 *   Body: sequence of [uint16_t packet_len][packet bytes]
 * ========================================================================= */

struct RosieOpusArchive {
    FILE              *fp;
    RosieAudioEncoder *enc;
    VwpCodecId         codec;
    float              pending[ROSIE_MEETING_FRAME_N];
    size_t             pending_len;
    uint32_t           frame_count;
};

static void put_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static uint16_t get_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t get_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

RosieOpusArchive *rosie_opus_archive_create(const char *path) {
    if (!path || !*path) return NULL;
    char *dir = rosie_fs_dirname(path);
    if (dir) {
        rosie_fs_mkdir_p(dir);
        free(dir);
    }

    VwpCodecId codec = rosie_codec_has_opus() ? VWP_CODEC_OPUS : VWP_CODEC_PCM16;
    RosieAudioEncoder *enc = rosie_audio_enc_create(codec, ROSIE_MEETING_SR);
    if (!enc) return NULL;

    FILE *fp = NULL;
#ifndef _WIN32
    {
        int oflags = O_WRONLY | O_CREAT | O_TRUNC;
#  ifdef O_NOFOLLOW
        oflags |= O_NOFOLLOW;
#  endif
#  ifdef O_CLOEXEC
        oflags |= O_CLOEXEC;
#  endif
        int fd = -1;
        do { fd = open(path, oflags, (mode_t)0600); } while (fd < 0 && errno == EINTR);
        if (fd >= 0) {
            (void)fchmod(fd, (mode_t)0600);
            fp = fdopen(fd, "wb");
            if (!fp) close(fd);
        }
    }
#else
    fp = fopen(path, "wb");
#endif
    if (!fp) {
        rosie_audio_enc_destroy(enc);
        return NULL;
    }

    uint8_t hdr[16] = {0};
    memcpy(hdr, "VMA1", 4);
    hdr[4] = (uint8_t)codec;
    put_u16_le(hdr + 6, (uint16_t)ROSIE_MEETING_SR);
    put_u32_le(hdr + 8, 0);
    put_u32_le(hdr + 12, ROSIE_MEETING_FRAME_N);
    if (fwrite(hdr, 1, sizeof(hdr), fp) != sizeof(hdr)) {
        fclose(fp);
        rosie_audio_enc_destroy(enc);
        return NULL;
    }

    RosieOpusArchive *ar = (RosieOpusArchive *)calloc(1, sizeof(RosieOpusArchive));
    if (!ar) {
        fclose(fp);
        rosie_audio_enc_destroy(enc);
        return NULL;
    }
    ar->fp = fp;
    ar->enc = enc;
    ar->codec = codec;
    return ar;
}

static bool archive_encode_frame(RosieOpusArchive *ar, const float *frame) {
    uint8_t pkt[ROSIE_NET_MAX_PACKET_BYTES];
    int pkt_len = rosie_audio_enc_frame(ar->enc, frame, ROSIE_MEETING_FRAME_N, pkt, sizeof(pkt));
    if (pkt_len <= 0 || pkt_len > 65535) return false;
    uint8_t len_le[2];
    put_u16_le(len_le, (uint16_t)pkt_len);
    if (fwrite(len_le, 1, 2, ar->fp) != 2 ||
        fwrite(pkt, 1, (size_t)pkt_len, ar->fp) != (size_t)pkt_len) {
        return false;
    }
    ar->frame_count++;
    return true;
}

bool rosie_opus_archive_write(RosieOpusArchive *ar, const float *pcm, size_t n) {
    if (!ar || !ar->fp || !pcm || n == 0) return false;
    size_t pos = 0;
    while (pos < n) {
        size_t need = ROSIE_MEETING_FRAME_N - ar->pending_len;
        size_t take = (n - pos < need) ? (n - pos) : need;
        memcpy(ar->pending + ar->pending_len, pcm + pos, take * sizeof(float));
        ar->pending_len += take;
        pos += take;
        if (ar->pending_len == ROSIE_MEETING_FRAME_N) {
            if (!archive_encode_frame(ar, ar->pending)) return false;
            ar->pending_len = 0;
        }
    }
    return true;
}

void rosie_opus_archive_close(RosieOpusArchive *ar) {
    if (!ar) return;
    if (ar->fp) {
        if (ar->pending_len > 0) {
            memset(ar->pending + ar->pending_len, 0,
                   (ROSIE_MEETING_FRAME_N - ar->pending_len) * sizeof(float));
            archive_encode_frame(ar, ar->pending);
            ar->pending_len = 0;
        }
        if (fseek(ar->fp, 8, SEEK_SET) == 0) {
            uint8_t fc[4];
            put_u32_le(fc, ar->frame_count);
            (void)fwrite(fc, 1, 4, ar->fp);
        }
        fclose(ar->fp);
    }
    rosie_audio_enc_destroy(ar->enc);
    free(ar);
}

int64_t rosie_opus_archive_duration_ms(const char *path) {
    if (!path || !*path) return 0;
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    uint8_t hdr[16];
    bool ok = (fread(hdr, 1, sizeof(hdr), fp) == sizeof(hdr) && memcmp(hdr, "VMA1", 4) == 0);
    fclose(fp);
    if (!ok) return 0;
    uint16_t sr = get_u16_le(hdr + 6);
    uint32_t frames = get_u32_le(hdr + 8);
    uint32_t frame_n = get_u32_le(hdr + 12);
    if (sr < 8000u || frame_n == 0u || frame_n > 4800u || frames > 7200000u) return 0;
    uint64_t ms = ((uint64_t)frames * (uint64_t)frame_n * 1000ULL) / (uint64_t)sr;
    return (int64_t)ms;
}

bool rosie_opus_archive_read_range(
    const char *path,
    int64_t     start_ms,
    int64_t     duration_ms,
    float     **out_pcm,
    size_t     *out_len
) {
    if (!path || !out_pcm || !out_len) return false;
    *out_pcm = NULL;
    *out_len = 0;

    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    uint8_t hdr[16];
    if (fread(hdr, 1, sizeof(hdr), fp) != sizeof(hdr) || memcmp(hdr, "VMA1", 4) != 0) {
        fclose(fp);
        return false;
    }

    VwpCodecId codec   = (VwpCodecId)hdr[4];
    uint16_t sr        = get_u16_le(hdr + 6);
    uint32_t hdr_frames = get_u32_le(hdr + 8);
    uint32_t frame_n   = get_u32_le(hdr + 12);
    if (sr == 0 || frame_n == 0 || frame_n > 1920) {
        fclose(fp);
        return false;
    }

    RosieAudioDecoder *dec = rosie_audio_dec_create(codec, (int)sr);
    if (!dec) {
        fclose(fp);
        return false;
    }

    if (start_ms < 0) start_ms = 0;
    uint32_t start_frame = (uint32_t)((start_ms * (int64_t)sr) / ((int64_t)frame_n * 1000));
    uint32_t max_4h_frames = (uint32_t)(((uint64_t)sr * 3600u * 4u + (uint64_t)frame_n - 1u) / (uint64_t)frame_n);
    uint32_t max_frames = 0u;
    if (duration_ms > 0) {
        uint64_t req = ((uint64_t)duration_ms * (uint64_t)sr + (uint64_t)frame_n * 1000u - 1u) /
                       ((uint64_t)frame_n * 1000u);
        max_frames = (req > (uint64_t)max_4h_frames) ? max_4h_frames : (uint32_t)req;
    } else if (hdr_frames > start_frame) {
        uint32_t avail = hdr_frames - start_frame;
        max_frames = (avail > max_4h_frames) ? max_4h_frames : avail;
    } else {
        /* Fallback when header frame_count is 0 (e.g. crash-recovered unclosed archive). */
        max_frames = max_4h_frames;
    }
    /* Decode 2 warm-up frames before start_frame so Opus MDCT overlap is click-free */
    uint32_t warmup_from = (start_frame >= 2) ? (start_frame - 2) : 0;

    size_t cap = (size_t)frame_n * 256;
    float *pcm = (float *)malloc(cap * sizeof(float));
    if (!pcm) {
        rosie_audio_dec_destroy(dec);
        fclose(fp);
        return false;
    }
    size_t len = 0;

    uint8_t pkt[ROSIE_NET_MAX_PACKET_BYTES];
    float frame_out[1920];
    uint32_t fidx = 0;
    uint8_t len_le[2];

    while (fread(len_le, 1, 2, fp) == 2) {
        uint16_t plen = get_u16_le(len_le);
        if (plen == 0 || plen > sizeof(pkt)) break;
        if (fidx < warmup_from) {
            if (fseek(fp, (long)plen, SEEK_CUR) != 0) break;
            fidx++;
            continue;
        }
        if (fidx >= start_frame && (fidx - start_frame) >= max_frames) break;
        if (fread(pkt, 1, plen, fp) != plen) break;

        int decoded = rosie_audio_dec_frame(dec, pkt, plen, frame_out, ROSIE_ARRAY_LEN(frame_out));
        if (decoded > 0 && fidx >= start_frame) {
            if (len + (size_t)decoded > cap) {
                size_t next = cap * 2;
                while (next < len + (size_t)decoded) next *= 2;
                float *grown = (float *)realloc(pcm, next * sizeof(float));
                if (!grown) break;
                pcm = grown;
                cap = next;
            }
            memcpy(pcm + len, frame_out, (size_t)decoded * sizeof(float));
            len += (size_t)decoded;
        }
        fidx++;
    }

    rosie_audio_dec_destroy(dec);
    fclose(fp);

    if (len == 0) {
        free(pcm);
        return false;
    }
    *out_pcm = pcm;
    *out_len = len;
    return true;
}

/* =========================================================================
 * 5. Pure-C17 WAV + ffmpeg Audio/Video File Decoder
 * ========================================================================= */

static bool decode_wav_native(const uint8_t *buf, size_t sz, float **out_pcm, size_t *out_len) {
    if (!buf || sz < 44 || memcmp(buf, "RIFF", 4) != 0 || memcmp(buf + 8, "WAVE", 4) != 0) {
        return false;
    }
    uint16_t fmt_tag = 0, channels = 0, bps = 0;
    uint32_t sr = 0;
    const uint8_t *data = NULL;
    size_t data_sz = 0;

    size_t off = 12;
    while (off + 8 <= sz) {
        uint32_t csz = get_u32_le(buf + off + 4);
        if ((size_t)csz > sz - off - 8u) break;
        if (memcmp(buf + off, "fmt ", 4) == 0 && csz >= 16) {
            fmt_tag  = get_u16_le(buf + off + 8);
            channels = get_u16_le(buf + off + 10);
            sr       = get_u32_le(buf + off + 12);
            bps      = get_u16_le(buf + off + 22);
        } else if (memcmp(buf + off, "data", 4) == 0) {
            data = buf + off + 8;
            data_sz = csz;
            break;
        }
        size_t pad = (size_t)(csz & 1u);
        if (pad > sz - off - 8u - (size_t)csz) break;
        off += 8u + (size_t)csz + pad;
    }

    if (!data || data_sz == 0 || channels == 0 || channels > 16u || sr < 8000u || sr > 384000u) {
        return false;
    }
    if (!(fmt_tag == 1 && (bps == 16 || bps == 24)) && !(fmt_tag == 3 && bps == 32)) return false;

    size_t bytes_per_sample = (size_t)bps / 8;
    size_t frame_bytes = bytes_per_sample * (size_t)channels;
    size_t in_frames = data_sz / frame_bytes;
    if (in_frames == 0) return false;
    uint64_t est_out = ((uint64_t)in_frames * (uint64_t)ROSIE_MEETING_SR) / (uint64_t)sr;
    if (est_out == 0u || est_out > (uint64_t)ROSIE_MEETING_MAX_DECODE_SAMPLES) return false;
    if ((uint64_t)in_frames > (uint64_t)sr * 3600u * 4u) return false;

    float *mono = (float *)malloc(in_frames * sizeof(float));
    if (!mono) return false;

    for (size_t i = 0; i < in_frames; i++) {
        double acc = 0.0;
        const uint8_t *fp = data + i * frame_bytes;
        for (uint16_t ch = 0; ch < channels; ch++) {
            const uint8_t *sp = fp + ch * bytes_per_sample;
            if (fmt_tag == 1 && bps == 16) {
                int16_t v = (int16_t)get_u16_le(sp);
                acc += (double)v / 32768.0;
            } else if (fmt_tag == 1 && bps == 24) {
                int32_t v = (int32_t)sp[0] | ((int32_t)sp[1] << 8) | ((int32_t)(int8_t)sp[2] << 16);
                acc += (double)v / 8388608.0;
            } else if (fmt_tag == 3 && bps == 32) {
                float v = 0.0f;
                memcpy(&v, sp, 4);
                acc += (double)v;
            }
        }
        mono[i] = (float)(acc / (double)channels);
    }

    if (sr == ROSIE_MEETING_SR) {
        *out_pcm = mono;
        *out_len = in_frames;
        return true;
    }

    /* Clean linear resample to 16 kHz */
    uint64_t out_n64 = ((uint64_t)in_frames * (uint64_t)ROSIE_MEETING_SR) / (uint64_t)sr;
    if (out_n64 == 0u || out_n64 > (uint64_t)ROSIE_MEETING_MAX_DECODE_SAMPLES) {
        free(mono);
        return false;
    }
    size_t out_n = (size_t)out_n64;
    float *resamp = (float *)malloc(out_n * sizeof(float));
    if (!resamp) {
        free(mono);
        return false;
    }
    double ratio = (double)sr / (double)ROSIE_MEETING_SR;
    for (size_t i = 0; i < out_n; i++) {
        double src = (double)i * ratio;
        size_t i0 = (size_t)src;
        double frac = src - (double)i0;
        size_t i1 = (i0 + 1 < in_frames) ? (i0 + 1) : (in_frames - 1);
        resamp[i] = (float)((1.0 - frac) * (double)mono[i0] + frac * (double)mono[i1]);
    }
    free(mono);
    *out_pcm = resamp;
    *out_len = out_n;
    return true;
}

#ifndef _WIN32
static void dsp_close_fds_from(int min_fd) {
#if defined(__linux__) && defined(SYS_close_range)
    if (syscall(SYS_close_range, (unsigned int)min_fd, ~0u, 0u) == 0) return;
#endif
    long max_fd = sysconf(_SC_OPEN_MAX);
    if (max_fd < 0 || max_fd > 4096) max_fd = 4096;
    for (int fd = min_fd; fd < (int)max_fd; fd++) {
        (void)close(fd);
    }
}

static void dsp_reap_child(pid_t pid, bool terminate_first) {
    int status = 0;
    if (terminate_first) {
        (void)kill(pid, SIGTERM);
        int64_t deadline = rosie_time_monotonic_us() + 500000LL;
        for (;;) {
            pid_t r = waitpid(pid, &status, WNOHANG);
            if (r == pid) return;
            if (r < 0) {
                if (errno == EINTR) continue;
                return;
            }
            if (rosie_time_monotonic_us() >= deadline) {
                (void)kill(pid, SIGKILL);
                break;
            }
            rosie_sleep_ms(10);
        }
    }
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
}
#endif

#ifdef _WIN32
static bool win32_utf8_to_wide(const char *s, wchar_t *out, size_t out_cap) {
    if (!s || !out || out_cap == 0u) return false;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, out, (int)out_cap);
    return n > 0 && (size_t)n <= out_cap;
}

/* Locate an executable on %PATH% without ever searching the current working directory (CWD). */
static bool win32_find_exe_no_cwd(const wchar_t *exe_name, wchar_t *out_path, size_t out_cap) {
    if (!exe_name || !out_path || out_cap == 0u) return false;
    DWORD need = GetEnvironmentVariableW(L"PATH", NULL, 0);
    if (need == 0u || need > 65536u) return false;
    wchar_t *path_env = (wchar_t *)malloc(((size_t)need + 1u) * sizeof(wchar_t));
    if (!path_env) return false;
    DWORD got = GetEnvironmentVariableW(L"PATH", path_env, need);
    if (got == 0u || got >= need) {
        free(path_env);
        return false;
    }

    bool found = false;
    wchar_t *cur = path_env;
    while (cur && *cur) {
        wchar_t *sep = wcschr(cur, L';');
        if (sep) *sep = L'\0';
        while (*cur == L' ' || *cur == L'\t' || *cur == L'"') cur++;
        size_t dlen = wcslen(cur);
        while (dlen > 0u && (cur[dlen - 1u] == L' ' || cur[dlen - 1u] == L'\t' || cur[dlen - 1u] == L'"')) {
            cur[--dlen] = L'\0';
        }
        if (dlen > 0u && !(dlen == 1u && cur[0] == L'.')) {
            wchar_t cand[MAX_PATH * 2];
            int n = _snwprintf(cand, ROSIE_ARRAY_LEN(cand), L"%ls\\%ls", cur, exe_name);
            if (n > 0 && (size_t)n < ROSIE_ARRAY_LEN(cand)) {
                DWORD attr = GetFileAttributesW(cand);
                if (attr != INVALID_FILE_ATTRIBUTES &&
                    (attr & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == 0u) {
                    if (wcslen(cand) + 1u <= out_cap) {
                        wcscpy(out_path, cand);
                        found = true;
                        break;
                    }
                }
            }
        }
        cur = sep ? (sep + 1) : NULL;
    }
    free(path_env);
    return found;
}

/* Append one argv token using exact Win32 CommandLineToArgvW escaping (handles trailing '\'). */
static bool win32_append_quoted_arg(wchar_t *dst, size_t cap, size_t *pos, const wchar_t *arg) {
    if (!dst || !pos || !arg) return false;
    if (*pos > 0u) {
        if (*pos + 1u >= cap) return false;
        dst[(*pos)++] = L' ';
    }
    if (*pos + 1u >= cap) return false;
    dst[(*pos)++] = L'"';
    for (const wchar_t *p = arg; *p; p++) {
        size_t bs = 0u;
        while (*p == L'\\') { bs++; p++; }
        if (*p == L'\0') {
            if (*pos + bs * 2u >= cap) return false;
            for (size_t k = 0u; k < bs * 2u; k++) dst[(*pos)++] = L'\\';
            break;
        } else if (*p == L'"') {
            if (*pos + bs * 2u + 2u >= cap) return false;
            for (size_t k = 0u; k < bs * 2u + 1u; k++) dst[(*pos)++] = L'\\';
            dst[(*pos)++] = L'"';
        } else {
            if (*pos + bs + 1u >= cap) return false;
            for (size_t k = 0u; k < bs; k++) dst[(*pos)++] = L'\\';
            dst[(*pos)++] = *p;
        }
    }
    if (*pos + 2u > cap) return false;
    dst[(*pos)++] = L'"';
    dst[*pos] = L'\0';
    return true;
}
#endif

bool rosie_meeting_decode_audio_file(const char *path, float **out_pcm, size_t *out_len) {
    if (!path || !*path || !out_pcm || !out_len) return false;
    *out_pcm = NULL;
    *out_len = 0;

    /* 0. Regular-file gate before any read/decode (blocks /dev/zero, FIFOs, directories, reparse points!) */
#ifdef _WIN32
    wchar_t wpath[4096];
    if (!win32_utf8_to_wide(path, wpath, ROSIE_ARRAY_LEN(wpath))) return false;
    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (!GetFileAttributesExW(wpath, GetFileExInfoStandard, &fad)) return false;
    if ((fad.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_DEVICE | FILE_ATTRIBUTE_REPARSE_POINT)) != 0u) {
        return false;
    }
    uint64_t win_fsize = ((uint64_t)fad.nFileSizeHigh << 32) | (uint64_t)fad.nFileSizeLow;
    if (win_fsize == 0u) return false;
#else
    struct stat pre_st;
    if (stat(path, &pre_st) != 0 || !S_ISREG(pre_st.st_mode) || pre_st.st_size <= 0) {
        return false;
    }
#endif

    /* 1. Try native .vma archive directly */
    if (rosie_str_ends_with(path, ".vma")) {
        return rosie_opus_archive_read_range(path, 0, 0, out_pcm, out_len);
    }

    /* 2. Try native zero-dependency WAV reader first (capped at 256 MiB in-memory) */
#ifdef _WIN32
    if (win_fsize >= 44u && win_fsize <= (uint64_t)(256ULL * 1024ULL * 1024ULL))
#else
    if (pre_st.st_size >= 44 && pre_st.st_size <= (off_t)(256LL * 1024LL * 1024LL))
#endif
    {
        size_t fsz = 0;
        char *raw = rosie_fs_read_file(path, &fsz);
        if (raw) {
            bool ok = decode_wav_native((const uint8_t *)raw, fsz, out_pcm, out_len);
            free(raw);
            if (ok) return true;
        }
    }

    /* 3. Fallback to ffmpeg for MP3 / M4A / OGG / OPUS / MP4 / MKV / WEBM */
#ifdef _WIN32
    /* Direct CreateProcessW + anonymous stdout pipe — ZERO cmd.exe / _popen shell invocation! */
    for (const char *p = path; *p; p++) {
        if (*p == '\r' || *p == '\n') return false;
    }
    wchar_t full_wpath[4096];
    DWORD full_n = GetFullPathNameW(wpath, (DWORD)ROSIE_ARRAY_LEN(full_wpath), full_wpath, NULL);
    if (full_n == 0u || full_n >= ROSIE_ARRAY_LEN(full_wpath)) return false;

    wchar_t ffmpeg_exe[MAX_PATH * 2];
    if (!win32_find_exe_no_cwd(L"ffmpeg.exe", ffmpeg_exe, ROSIE_ARRAY_LEN(ffmpeg_exe))) {
        return false;
    }

    wchar_t file_uri[4120];
    if (_snwprintf(file_uri, ROSIE_ARRAY_LEN(file_uri), L"file:%ls", full_wpath) <= 0) {
        return false;
    }

    const wchar_t *wargv[] = {
        ffmpeg_exe,
        L"-nostdin",
        L"-v", L"error",
        L"-protocol_whitelist", L"file",
        L"-i", file_uri,
        L"-f", L"f32le",
        L"-ac", L"1",
        L"-ar", L"16000",
        L"pipe:1",
        NULL
    };
    wchar_t cmdline[8192];
    size_t cpos = 0u;
    cmdline[0] = L'\0';
    for (size_t ai = 0u; wargv[ai]; ai++) {
        if (!win32_append_quoted_arg(cmdline, ROSIE_ARRAY_LEN(cmdline), &cpos, wargv[ai])) {
            return false;
        }
    }

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE h_read = NULL, h_write = NULL;
    if (!CreatePipe(&h_read, &h_write, &sa, 0)) return false;
    (void)SetHandleInformation(h_read, HANDLE_FLAG_INHERIT, 0);

    HANDLE h_nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
                               FILE_ATTRIBUTE_NORMAL, NULL);

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput  = (h_nul != INVALID_HANDLE_VALUE) ? h_nul : GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = h_write;
    si.hStdError  = (h_nul != INVALID_HANDLE_VALUE) ? h_nul : GetStdHandle(STD_ERROR_HANDLE);

    BOOL ok_proc = CreateProcessW(ffmpeg_exe, cmdline, NULL, NULL, TRUE,
                                  CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(h_write);
    if (h_nul != INVALID_HANDLE_VALUE) CloseHandle(h_nul);
    if (!ok_proc) {
        CloseHandle(h_read);
        return false;
    }

    size_t cap = 65536u;
    size_t len = 0u;
    float *pcm = (float *)malloc(cap * sizeof(float));
    if (!pcm) {
        CloseHandle(h_read);
        TerminateProcess(pi.hProcess, 1);
        WaitForSingleObject(pi.hProcess, 5000);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return false;
    }

    uint8_t rbuf[16384];
    size_t rem = 0u;
    bool hit_cap = false;
    for (;;) {
        DWORD nrd = 0u;
        BOOL rd_ok = ReadFile(h_read, rbuf + rem, (DWORD)(sizeof(rbuf) - rem), &nrd, NULL);
        if (!rd_ok || nrd == 0u) break;
        size_t total_b = rem + (size_t)nrd;
        size_t got = total_b / sizeof(float);
        rem = total_b % sizeof(float);

        if (got > 0u) {
            size_t avail = ROSIE_MEETING_MAX_DECODE_SAMPLES - len;
            if (got > avail) { got = avail; hit_cap = true; }
            if (len + got > cap) {
                size_t next = cap * 2u;
                while (next < len + got) next *= 2u;
                if (next > ROSIE_MEETING_MAX_DECODE_SAMPLES) next = ROSIE_MEETING_MAX_DECODE_SAMPLES;
                float *grown = (float *)realloc(pcm, next * sizeof(float));
                if (!grown) { hit_cap = true; break; }
                pcm = grown;
                cap = next;
            }
            memcpy(pcm + len, rbuf, got * sizeof(float));
            len += got;
        }
        if (rem > 0u && !hit_cap) {
            memmove(rbuf, rbuf + (total_b - rem), rem);
        }
        if (hit_cap || len >= ROSIE_MEETING_MAX_DECODE_SAMPLES) {
            hit_cap = true;
            break;
        }
    }
    CloseHandle(h_read);
    if (hit_cap) TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    /* Direct fork()+execvp() — ZERO shell invocation, regular files only, file: protocol lock. */
    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) return false;

    char resolved[PATH_MAX];
    if (!realpath(path, resolved)) return false;

    char *file_uri = rosie_asprintf("file:%s", resolved);
    if (!file_uri) return false;

    int pfd[2] = { -1, -1 };
#ifdef __linux__
    if (pipe2(pfd, O_CLOEXEC) != 0) {
        free(file_uri);
        return false;
    }
#else
    if (pipe(pfd) != 0) {
        free(file_uri);
        return false;
    }
    (void)fcntl(pfd[0], F_SETFD, FD_CLOEXEC);
    (void)fcntl(pfd[1], F_SETFD, FD_CLOEXEC);
#endif

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        free(file_uri);
        return false;
    }
    if (pid == 0) {
        int devnull_r = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (devnull_r >= 0) {
            (void)dup2(devnull_r, STDIN_FILENO);
            if (devnull_r > 2) close(devnull_r);
        }
        int devnull_w = open("/dev/null", O_WRONLY | O_CLOEXEC);
        if (devnull_w >= 0) {
            (void)dup2(devnull_w, STDERR_FILENO);
            if (devnull_w > 2) close(devnull_w);
        }
        (void)dup2(pfd[1], STDOUT_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        dsp_close_fds_from(3);

        char *argv[] = {
            "ffmpeg",
            "-nostdin",
            "-v", "error",
            "-protocol_whitelist", "file",
            "-i", file_uri,
            "-f", "f32le",
            "-ac", "1",
            "-ar", "16000",
            "pipe:1",
            NULL
        };
        execvp("ffmpeg", argv);
        _exit(127);
    }

    close(pfd[1]);
    free(file_uri);

    size_t cap = 65536u;
    size_t len = 0u;
    float *pcm = (float *)malloc(cap * sizeof(float));
    if (!pcm) {
        close(pfd[0]);
        dsp_reap_child(pid, true);
        return false;
    }

    uint8_t rbuf[16384];
    size_t rem = 0u;
    bool hit_cap = false;
    for (;;) {
        ssize_t nrd = read(pfd[0], rbuf + rem, sizeof(rbuf) - rem);
        if (nrd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (nrd == 0) break;
        size_t total_b = rem + (size_t)nrd;
        size_t got = total_b / sizeof(float);
        rem = total_b % sizeof(float);

        if (got > 0u) {
            size_t avail = ROSIE_MEETING_MAX_DECODE_SAMPLES - len;
            if (got > avail) {
                got = avail;
                hit_cap = true;
            }
            if (len + got > cap) {
                size_t next = cap * 2u;
                while (next < len + got) next *= 2u;
                if (next > ROSIE_MEETING_MAX_DECODE_SAMPLES) next = ROSIE_MEETING_MAX_DECODE_SAMPLES;
                float *grown = (float *)realloc(pcm, next * sizeof(float));
                if (!grown) {
                    hit_cap = true;
                    break;
                }
                pcm = grown;
                cap = next;
            }
            memcpy(pcm + len, rbuf, got * sizeof(float));
            len += got;
        }
        if (rem > 0u && !hit_cap) {
            memmove(rbuf, rbuf + (total_b - rem), rem);
        }
        if (hit_cap || len >= ROSIE_MEETING_MAX_DECODE_SAMPLES) {
            hit_cap = true;
            break;
        }
    }

    close(pfd[0]);
    dsp_reap_child(pid, hit_cap);
#endif

    if (len == 0) {
        free(pcm);
        return false;
    }
    *out_pcm = pcm;
    *out_len = len;
    return true;
}

/* =========================================================================
 * 6. Sample-Aligned Dual-Track Soft-Clip Mixer
 * ========================================================================= */

void rosie_dual_mixer_init(RosieDualTrackMixer *m) {
    if (m) memset(m, 0, sizeof(*m));
}

void rosie_dual_mixer_push_mic(RosieDualTrackMixer *m, const float *mic_pcm, size_t n) {
    if (!m || !mic_pcm || n == 0u) return;
    for (size_t i = 0u; i < n; i++) {
        m->mic_ring[m->mic_write] = mic_pcm[i];
        m->mic_write = (m->mic_write + 1u) % ROSIE_DUAL_MIX_RING;
        if (m->mic_avail < ROSIE_DUAL_MIX_RING) {
            m->mic_avail++;
        } else {
            /* Drop oldest mic sample if system stream stalled */
            m->mic_read = (m->mic_read + 1u) % ROSIE_DUAL_MIX_RING;
        }
    }
}

void rosie_dual_mixer_mix_sys(RosieDualTrackMixer *m, const float *sys_pcm, size_t n, float *mixed_out) {
    if (!sys_pcm || !mixed_out || n == 0u) return;
    if (!m || m->mic_avail == 0u) {
        memcpy(mixed_out, sys_pcm, n * sizeof(float));
        return;
    }
    for (size_t i = 0u; i < n; i++) {
        float mic_s = 0.0f;
        if (m->mic_avail > 0u) {
            mic_s = m->mic_ring[m->mic_read];
            m->mic_read = (m->mic_read + 1u) % ROSIE_DUAL_MIX_RING;
            m->mic_avail--;
        }
        float sum = sys_pcm[i] + mic_s;
        /* Soft-clip only above +/-0.85 so normal speech stays 100% linear */
        mixed_out[i] = (fabsf(sum) <= 0.85f) ? sum : tanhf(sum);
    }
}
