/* Pure C17 Bidirectional Virtual PC Microphone Bridge Core implementation. */
#include "core/rosie_mic_bridge.h"

#ifdef ROSIE_HAS_OPUS
#include <opus/opus.h>
#endif

#include <math.h>
#include <stdlib.h>
#include <string.h>

static inline uint16_t rd_u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static inline uint32_t rd_u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline void wr_u16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static inline void wr_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void close_backend(RosieMicBridge *b) {
    if (!b) return;
    if (b->is_open && b->backend && b->backend->close) {
        b->backend->close(b->backend->ctx);
    }
    b->is_open = false;
    b->has_seq = false;
    memset(b->jitter, 0, sizeof(b->jitter));
    memset(b->last_pcm, 0, sizeof(b->last_pcm));
    b->mute_gain = 0.0f;
}

void rosie_mic_bridge_init(RosieMicBridge *b, const RosieVirtualMicBackend *backend) {
    if (!b) return;
    memset(b, 0, sizeof(*b));
    b->backend = backend;
#ifdef ROSIE_HAS_OPUS
    int err = 0;
    OpusDecoder *dec = opus_decoder_create(ROSIE_VMIC_SAMPLE_RATE, ROSIE_VMIC_CHANNELS, &err);
    if (err == OPUS_OK && dec) {
        b->opus_dec = dec;
    }
#endif
}

void rosie_mic_bridge_clear(RosieMicBridge *b) {
    if (!b) return;
    close_backend(b);
#ifdef ROSIE_HAS_OPUS
    if (b->opus_dec) {
        opus_decoder_destroy((OpusDecoder *)b->opus_dec);
        b->opus_dec = NULL;
    }
#endif
    memset(b, 0, sizeof(*b));
}

size_t rosie_mic_packet_pack(uint32_t       seq,
                             uint8_t        codec,
                             uint8_t        flags,
                             uint16_t       sample_rate,
                             const uint8_t *payload,
                             size_t         payload_len,
                             uint8_t       *out,
                             size_t         out_cap) {
    if (!out || seq == 0u || sample_rate == 0u) return 0u;
    if (codec != ROSIE_VMIC_CODEC_OPUS && codec != ROSIE_VMIC_CODEC_PCM16) return 0u;
    if (payload_len > ROSIE_VMIC_MAX_PAYLOAD || (payload_len > 0u && !payload)) return 0u;
    size_t total = ROSIE_VMIC_WIRE_HDR_BYTES + payload_len;
    if (out_cap < total) return 0u;

    wr_u32_le(out + 0, seq);
    out[4] = codec;
    out[5] = flags;
    wr_u16_le(out + 6, sample_rate);
    if (payload_len > 0u) {
        memcpy(out + ROSIE_VMIC_WIRE_HDR_BYTES, payload, payload_len);
    }
    return total;
}

/* Linear resample + PCM16 LE decode into exactly 480 samples (10 ms @ 48 kHz mono). */
static bool decode_pcm16_to_48k(const uint8_t *src, size_t len, uint16_t src_rate,
                                float out[ROSIE_VMIC_FRAME_SAMPLES]) {
    if (!src || len < 2u || (len & 1u) != 0u) return false;
    size_t n_in = len / 2u;
    if (n_in == 0u || n_in > ROSIE_VMIC_FRAME_SAMPLES) return false;
    if (src_rate == ROSIE_VMIC_SAMPLE_RATE && n_in == ROSIE_VMIC_FRAME_SAMPLES) {
        for (size_t i = 0u; i < ROSIE_VMIC_FRAME_SAMPLES; i++) {
            int16_t s = (int16_t)rd_u16_le(src + i * 2u);
            out[i] = (float)s / 32768.0f;
        }
        return true;
    }
    /* Smooth linear upsample (e.g. 16 kHz -> 48 kHz 160 -> 480 samples) */
    for (size_t i = 0u; i < ROSIE_VMIC_FRAME_SAMPLES; i++) {
        double pos = ((double)i * (double)(n_in > 1u ? (n_in - 1u) : 0u)) /
                     (double)(ROSIE_VMIC_FRAME_SAMPLES - 1u);
        size_t i0 = (size_t)pos;
        size_t i1 = (i0 + 1u < n_in) ? (i0 + 1u) : i0;
        float frac = (float)(pos - (double)i0);
        float s0 = (float)(int16_t)rd_u16_le(src + i0 * 2u) / 32768.0f;
        float s1 = (float)(int16_t)rd_u16_le(src + i1 * 2u) / 32768.0f;
        out[i] = s0 + (s1 - s0) * frac;
    }
    return true;
}

static void apply_mute_ramp_and_write(RosieMicBridge *b,
                                      const float     in[ROSIE_VMIC_FRAME_SAMPLES],
                                      bool            muted) {
    float buf[ROSIE_VMIC_FRAME_SAMPLES];
    float target = muted ? 0.0f : 1.0f;
    float g = b->mute_gain;
    const float step = 1.0f / 240.0f; /* 5 ms smooth ramp @ 48 kHz -> zero clicks/pops! */
    for (size_t i = 0u; i < ROSIE_VMIC_FRAME_SAMPLES; i++) {
        if (g < target) {
            g += step;
            if (g > target) g = target;
        } else if (g > target) {
            g -= step;
            if (g < target) g = target;
        }
        float v = in[i] * g;
        if (!isfinite(v)) v = 0.0f;
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        buf[i] = v;
    }
    b->mute_gain = g;
    memcpy(b->last_pcm, buf, sizeof(buf));
    if (b->is_open && b->backend && b->backend->write_pcm_f32) {
        (void)b->backend->write_pcm_f32(b->backend->ctx, buf, ROSIE_VMIC_FRAME_SAMPLES);
    }
    b->stats.frames_emitted++;
}

static void emit_plc_frame(RosieMicBridge *b) {
    float plc[ROSIE_VMIC_FRAME_SAMPLES];
    bool ok = false;
#ifdef ROSIE_HAS_OPUS
    if (b->opus_dec) {
        int n = opus_decode_float((OpusDecoder *)b->opus_dec, NULL, 0, plc,
                                  (int)ROSIE_VMIC_FRAME_SAMPLES, 0);
        if (n == (int)ROSIE_VMIC_FRAME_SAMPLES) ok = true;
    }
#endif
    if (!ok) {
        /* Smooth exponential decay from last frame -> zero DC step/click */
        for (size_t i = 0u; i < ROSIE_VMIC_FRAME_SAMPLES; i++) {
            float decay = 0.5f * (1.0f - (float)i / (float)ROSIE_VMIC_FRAME_SAMPLES);
            plc[i] = b->last_pcm[i] * decay;
        }
    }
    b->stats.frames_plc++;
    apply_mute_ramp_and_write(b, plc, false);
}

bool rosie_mic_bridge_step_emit(RosieMicBridge *b) {
    if (!b || !b->has_seq) return false;
    uint32_t idx = b->next_play_seq & (ROSIE_VMIC_JITTER_SLOTS - 1u);
    RosieMicJitterSlot *slot = &b->jitter[idx];
    if (slot->occupied && slot->seq == b->next_play_seq) {
        slot->occupied = false;
        b->next_play_seq++;
        apply_mute_ramp_and_write(b, slot->pcm, slot->muted);
        return true;
    }
    /* Missing packet -> synthesize smooth PLC frame & advance */
    b->next_play_seq++;
    emit_plc_frame(b);
    return true;
}

bool rosie_mic_bridge_on_packet(RosieMicBridge *b,
                                const uint8_t  *pkt,
                                size_t          pkt_len,
                                int64_t         now_us) {
    if (!b || !pkt || pkt_len < ROSIE_VMIC_WIRE_HDR_BYTES) {
        if (b) b->stats.packets_corrupt++;
        return false;
    }
    uint32_t seq         = rd_u32_le(pkt + 0);
    uint8_t  codec       = pkt[4];
    uint8_t  flags       = pkt[5];
    uint16_t sample_rate = rd_u16_le(pkt + 6);
    const uint8_t *pay   = pkt + ROSIE_VMIC_WIRE_HDR_BYTES;
    size_t pay_len       = pkt_len - ROSIE_VMIC_WIRE_HDR_BYTES;

    if (seq == 0u || sample_rate < 8000u || sample_rate > 48000u || pay_len > ROSIE_VMIC_MAX_PAYLOAD ||
        (codec != ROSIE_VMIC_CODEC_OPUS && codec != ROSIE_VMIC_CODEC_PCM16)) {
        b->stats.packets_corrupt++;
        return false;
    }

    bool muted = (flags & ROSIE_VMIC_FLAG_MUTED) != 0u;
    float pcm[ROSIE_VMIC_FRAME_SAMPLES];
    memset(pcm, 0, sizeof(pcm));

    if (!muted) {
        if (codec == ROSIE_VMIC_CODEC_PCM16) {
            if (!decode_pcm16_to_48k(pay, pay_len, sample_rate, pcm)) {
                b->stats.packets_corrupt++;
                return false;
            }
        } else {
#ifdef ROSIE_HAS_OPUS
            if (!b->opus_dec || pay_len == 0u) {
                b->stats.packets_corrupt++;
                return false;
            }
            int decoded = opus_decode_float((OpusDecoder *)b->opus_dec, pay, (opus_int32)pay_len,
                                            pcm, (int)ROSIE_VMIC_FRAME_SAMPLES, 0);
            if (decoded <= 0) {
                b->stats.packets_corrupt++;
                return false;
            }
            if ((size_t)decoded < ROSIE_VMIC_FRAME_SAMPLES) {
                memset(pcm + decoded, 0,
                       (ROSIE_VMIC_FRAME_SAMPLES - (size_t)decoded) * sizeof(float));
            }
#else
            b->stats.packets_corrupt++;
            return false;
#endif
        }
    }

    /* Lazy-open OS virtual mic device on first valid audio packet (0% idle overhead!) */
    if (!b->is_open && b->backend && b->backend->open) {
        b->is_open = b->backend->open(b->backend->ctx, ROSIE_VMIC_SAMPLE_RATE,
                                      ROSIE_VMIC_CHANNELS, "Rosie Companion Mic");
    }

    b->stats.packets_rx++;
    b->last_rx_us = now_us;

    if (!b->has_seq) {
        b->has_seq       = true;
        b->next_play_seq = seq;
        b->max_rx_seq    = seq;
    } else {
        int32_t rel = (int32_t)(seq - b->next_play_seq);
        if (rel < 0) {
            /* Late packet already passed playout cursor */
            b->stats.packets_dup_or_late++;
            return false;
        }
        if ((int32_t)(seq - b->max_rx_seq) > 0) {
            b->max_rx_seq = seq;
        }
        /* If burst jump > jitter window, flush intervening PLC slots cleanly (max 8 PLC frames) */
        if (rel >= (int32_t)ROSIE_VMIC_JITTER_SLOTS) {
            int32_t skip = rel - (int32_t)(ROSIE_VMIC_JITTER_SLOTS - 1u);
            if (skip > (int32_t)ROSIE_VMIC_JITTER_SLOTS) {
                /* Massive seq reset (e.g. client restarted mic): resync cleanly without storm */
                memset(b->jitter, 0, sizeof(b->jitter));
                b->next_play_seq = seq;
            } else {
                for (int32_t s = 0; s < skip; s++) {
                    (void)rosie_mic_bridge_step_emit(b);
                }
            }
        }
    }

    uint32_t idx = seq & (ROSIE_VMIC_JITTER_SLOTS - 1u);
    if (b->jitter[idx].occupied && b->jitter[idx].seq == seq) {
        b->stats.packets_dup_or_late++;
        return false;
    }
    b->jitter[idx].occupied = true;
    b->jitter[idx].seq      = seq;
    b->jitter[idx].muted    = muted;
    memcpy(b->jitter[idx].pcm, pcm, sizeof(pcm));

    /* Adaptive 2-frame (20 ms) playout target: drain whenever >= 2 frames buffered or head ready! */
    int32_t span = (int32_t)(b->max_rx_seq - b->next_play_seq);
    while (span >= 1) {
        uint32_t hidx = b->next_play_seq & (ROSIE_VMIC_JITTER_SLOTS - 1u);
        if (b->jitter[hidx].occupied && b->jitter[hidx].seq == b->next_play_seq) {
            (void)rosie_mic_bridge_step_emit(b);
            span = (int32_t)(b->max_rx_seq - b->next_play_seq);
        } else if (span >= 2) {
            /* Packet stayed missing for >= 20 ms -> emit PLC and keep moving! */
            (void)rosie_mic_bridge_step_emit(b);
            span = (int32_t)(b->max_rx_seq - b->next_play_seq);
        } else {
            break;
        }
    }
    return true;
}

void rosie_mic_bridge_poll_idle(RosieMicBridge *b, int64_t now_us) {
    if (!b || !b->is_open) return;
    if (b->last_rx_us > 0LL && now_us >= b->last_rx_us &&
        (now_us - b->last_rx_us) >= ROSIE_VMIC_IDLE_CLOSE_US) {
        close_backend(b);
    }
}
