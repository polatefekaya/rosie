/* Pure C17 Low-Latency Live Desktop Screen Streamer Core implementation. */
#include "core/rosie_screen_stream.h"
#include "core/rosie_net_profile.h"

#include <stdlib.h>
#include <string.h>

static uint64_t hash_tile_32x32(const uint8_t *rgba, int32_t w, int32_t h,
                                int32_t tx, int32_t ty) {
    int32_t x0 = tx * ROSIE_SSTREAM_TILE_PX;
    int32_t y0 = ty * ROSIE_SSTREAM_TILE_PX;
    int32_t x1 = x0 + ROSIE_SSTREAM_TILE_PX;
    int32_t y1 = y0 + ROSIE_SSTREAM_TILE_PX;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;

    /* Fast 64-bit word FNV-1a over RGBA pixels (2 pixels per multiply -> 2x faster, zero UB). */
    uint64_t hval = 14695981039346656037ULL;
    size_t stride = (size_t)w * 4u;
    for (int32_t y = y0; y < y1; y++) {
        const uint8_t *row = rgba + (size_t)y * stride + (size_t)x0 * 4u;
        int32_t count = x1 - x0;
        int32_t i = 0;
        for (; i + 1 < count; i += 2) {
            uint64_t pair = 0u;
            memcpy(&pair, row, 8u);
            hval ^= pair;
            hval *= 1099511628211ULL;
            row += 8;
        }
        if (i < count) {
            uint32_t px = 0u;
            memcpy(&px, row, 4u);
            hval ^= (uint64_t)px;
            hval *= 1099511628211ULL;
        }
    }
    return hval;
}

void rosie_screen_calc_dims(int32_t src_w, int32_t src_h, uint16_t max_dim,
                            int32_t *out_w, int32_t *out_h) {
    if (!out_w || !out_h) return;
    if (src_w <= 0 || src_h <= 0) {
        *out_w = 0;
        *out_h = 0;
        return;
    }
    int32_t limit = (max_dim == 0u) ? 4096 :
                    ((max_dim >= 320u && max_dim <= 4096u) ? (int32_t)max_dim : (int32_t)ROSIE_SSTREAM_DEFAULT_DIM);
    int32_t dw = src_w;
    int32_t dh = src_h;
    if (src_w > limit || src_h > limit) {
        if (src_w >= src_h) {
            dw = limit;
            dh = (int32_t)(((int64_t)src_h * (int64_t)limit + src_w / 2) / src_w);
        } else {
            dh = limit;
            dw = (int32_t)(((int64_t)src_w * (int64_t)limit + src_h / 2) / src_h);
        }
    }
    /* Round to even dimensions >= 16 for crisp 4:2:0 JPEG subsampling */
    if (dw < 16) dw = (src_w < 16) ? src_w : 16;
    if (dh < 16) dh = (src_h < 16) ? src_h : 16;
    if (dw > 16) dw &= ~1;
    if (dh > 16) dh &= ~1;
    *out_w = dw;
    *out_h = dh;
}

static uint64_t hash_frame_sampled_rgba(const uint8_t *rgba, int32_t w, int32_t h, int32_t stride) {
    /* Ultra-fast sampled 64-bit FNV-1a over every 4th row for static-frame skip during HW video encode. */
    uint64_t hval = 14695981039346656037ULL ^ ((uint64_t)(uint32_t)w << 32) ^ (uint64_t)(uint32_t)h;
    int32_t step_y = (h >= 256) ? 4 : 1;
    int32_t step_x = (w >= 256) ? 4 : 1;
    for (int32_t y = 0; y < h; y += step_y) {
        const uint8_t *row = rgba + (size_t)y * (size_t)stride;
        for (int32_t x = 0; x + 1 < w; x += step_x) {
            uint64_t pair = 0u;
            memcpy(&pair, row + (size_t)x * 4u, 8u);
            hval ^= pair;
            hval *= 1099511628211ULL;
        }
    }
    return hval;
}

static void destroy_video_enc(RosieScreenStream *st) {
    if (!st || !st->video_enc) return;
    const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
    if (vbe && vbe->destroy) vbe->destroy(st->video_enc);
    st->video_enc       = NULL;
    st->video_enc_w     = 0;
    st->video_enc_h     = 0;
    st->video_enc_codec = VWP_SCODEC_JPEG;
    st->video_impl[0]   = '\0';
}

void rosie_screen_stream_init(RosieScreenStream *st, const RosieScreenEncoder *encoder_opt) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
    st->encoder            = encoder_opt ? encoder_opt : rosie_screen_encoder_fast();
    st->active_codec       = VWP_SCODEC_JPEG;
    st->video_bitrate_kbps = 10000;
    st->min_bitrate_kbps   = 2500;
    st->max_bitrate_kbps   = 14000;
    st->max_dim            = ROSIE_SSTREAM_DEFAULT_DIM;
    st->target_fps         = ROSIE_SSTREAM_DEFAULT_FPS;
    st->target_quality     = ROSIE_SSTREAM_DEFAULT_QUAL;
    st->active_quality     = ROSIE_SSTREAM_DEFAULT_QUAL;
    st->native_res         = false;
    st->auto_quality       = true;
    st->force_keyframe     = true;
    st->next_seq           = 1u;
}

void rosie_screen_stream_clear(RosieScreenStream *st) {
    if (!st) return;
    destroy_video_enc(st);
    free(st->scaled_rgba);
    free(st->tile_hashes);
    free(st->patch_rgba);
    memset(st, 0, sizeof(*st));
}

void rosie_screen_stream_set_codec(RosieScreenStream *st, VwpScreenCodec codec) {
    if (!st) return;
    if (codec == VWP_SCODEC_AUTO) codec = VWP_SCODEC_JPEG;
    if (st->active_codec != codec) {
        destroy_video_enc(st);
        st->active_codec    = codec;
        st->last_video_hash = 0u;
        st->last_gpu_seq    = 0u;
        st->force_keyframe  = true;
    }
}

void rosie_screen_stream_configure_ext(RosieScreenStream *st,
                                       uint16_t           max_dim,
                                       bool               native_res,
                                       uint8_t            target_fps,
                                       uint8_t            quality,
                                       bool               auto_quality,
                                       uint32_t           min_bitrate_kbps,
                                       uint32_t           max_bitrate_kbps) {
    if (!st) return;
    uint16_t eff_dim = native_res ? 0u : max_dim;
    if (native_res || (eff_dim >= 320u && eff_dim <= 4096u)) {
        if (eff_dim != st->max_dim || native_res != st->native_res) {
            st->max_dim        = eff_dim;
            st->native_res     = native_res;
            st->force_keyframe = true;
        }
    }
    if (target_fps >= 5u && target_fps <= 120u) {
        st->target_fps = target_fps;
    }
    if (quality >= 25u && quality <= 95u) {
        st->target_quality = quality;
        st->active_quality = quality;
    }
    st->auto_quality = auto_quality;

    if (max_bitrate_kbps > 0u || min_bitrate_kbps > 0u) {
        int32_t lo = (int32_t)(min_bitrate_kbps > 0u ? min_bitrate_kbps : 1500u);
        int32_t hi = (int32_t)(max_bitrate_kbps > 0u ? max_bitrate_kbps : 14000u);
        if (lo < 500)    lo = 500;
        if (hi > 500000) hi = 500000;
        if (hi < lo)     hi = lo;
        st->min_bitrate_kbps = lo;
        st->max_bitrate_kbps = hi;
        /* In Adaptive mode, start at a rock-stable 24 Mbps sweet spot (clamped to [lo, hi]) and let
         * AIMD smoothly ramp up ONLY on clean zero-loss windows — NEVER blast 500 Mbps on frame 1! */
        int32_t next_br = hi;
        if (auto_quality) {
            int32_t safe_start = 24000;
            if (safe_start > hi) safe_start = hi;
            if (safe_start < lo) safe_start = lo;
            /* Keep current adapted bitrate if stream is already running within [lo, hi]; on fresh start use safe_start */
            if (st->video_enc != NULL &&
                st->video_bitrate_kbps >= lo && st->video_bitrate_kbps <= hi &&
                st->video_bitrate_kbps <= safe_start * 2) {
                next_br = st->video_bitrate_kbps;
            } else {
                next_br = safe_start;
            }
        }
        if (next_br != st->video_bitrate_kbps) {
            st->video_bitrate_kbps = next_br;
            if (st->video_enc) {
                const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
                if (vbe && vbe->set_bitrate) vbe->set_bitrate(st->video_enc, next_br);
            }
        }
    }
}

void rosie_screen_stream_configure(RosieScreenStream *st,
                                   uint16_t           max_dim,
                                   uint8_t            target_fps,
                                   uint8_t            quality,
                                   bool               auto_quality) {
    rosie_screen_stream_configure_ext(st, max_dim, false, target_fps, quality, auto_quality, 0u, 0u);
}

void rosie_screen_stream_set_udp(RosieScreenStream *st, bool udp_mode) {
    if (st) st->udp_mode = udp_mode;
}

void rosie_screen_stream_set_10bit(RosieScreenStream *st, bool enable_10bit) {
    if (!st) return;
    if (st->hdr10_p010 != enable_10bit) {
        st->hdr10_p010 = enable_10bit;
        if (st->video_enc) {
            const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
            if (vbe && vbe->set_10bit) {
                (void)vbe->set_10bit(st->video_enc, enable_10bit);
            }
        }
        st->force_keyframe = true;
    }
}

void rosie_screen_stream_set_net_profile(RosieScreenStream *st, uint8_t profile_id) {
    if (!st) return;
    uint8_t norm = (uint8_t)rosie_net_profile_get(profile_id)->id;
    if (st->net_profile != norm) {
        st->net_profile = norm;
        if (st->video_enc) {
            const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
            if (vbe && vbe->set_net_profile) {
                vbe->set_net_profile(st->video_enc, norm);
            }
        }
        st->force_keyframe = true;
    }
}

void rosie_screen_stream_set_multi_slice(RosieScreenStream *st, bool enable) {
    if (!st) return;
    if (st->multi_slice != enable) {
        st->multi_slice = enable;
        if (st->video_enc) {
            const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
            if (vbe && vbe->set_multi_slice) {
                (void)vbe->set_multi_slice(st->video_enc, enable);
            }
        }
        st->force_keyframe = true;
    }
}

void rosie_screen_stream_set_chroma_444(RosieScreenStream *st, bool enable) {
    if (!st) return;
    if (st->chroma_444 != enable) {
        st->chroma_444 = enable;
        st->chroma_444_active = false;
        if (st->video_enc) {
            const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
            if (vbe && vbe->set_chroma_444) {
                st->chroma_444_active = vbe->set_chroma_444(st->video_enc, enable);
            }
        }
        st->force_keyframe = true;
    }
}

void rosie_screen_stream_request_keyframe(RosieScreenStream *st) {
    if (st) st->force_keyframe = true;
}

uint64_t rosie_screen_stream_next_wait_us(const RosieScreenStream *st, uint64_t now_us) {
    if (!st) return 16000ULL;
    uint8_t fps = st->target_fps ? st->target_fps : (uint8_t)ROSIE_SSTREAM_DEFAULT_FPS;
    /* In UDP mode, capture backends (Wayland ext-image-copy-capture, PipeWire, DXGI) are already
     * VBlank-synchronized by the compositor/GPU! Keep pacing floor at 70% of 1/fps (~11.6ms@60,
     * ~5.8ms@120) so capture is ALWAYS re-armed before the next VBlank (never dropping to 1/2 Hz!). */
    uint64_t min_interval_us = st->udp_mode
        ? ((1000000ULL * 70ULL) / ((uint64_t)fps * 100ULL))
        : (1000000ULL / (uint64_t)fps);
    if (st->last_sent_us == 0u || now_us <= st->last_sent_us) return 0ULL;
    uint64_t elapsed = now_us - st->last_sent_us;
    if (elapsed >= min_interval_us) return 0ULL;
    return min_interval_us - elapsed;
}

bool rosie_screen_stream_can_send(RosieScreenStream *st, uint64_t now_us) {
    if (!st) return false;
    uint8_t fps = st->target_fps ? st->target_fps : (uint8_t)ROSIE_SSTREAM_DEFAULT_FPS;
    uint64_t min_interval_us = st->udp_mode
        ? ((1000000ULL * 70ULL) / ((uint64_t)fps * 100ULL))
        : (1000000ULL / (uint64_t)fps);
    if (st->last_sent_us > 0u && now_us >= st->last_sent_us &&
        (now_us - st->last_sent_us) < min_interval_us) {
        return false;
    }

    /* Over unreliable AEAD-UDP, never stall for 500 ms if a single ACK packet drops!
     * ACKs still drive EWMA RTT telemetry and instant IDR NACK recovery. */
    if (st->udp_mode) {
        return true;
    }

    uint32_t in_flight = (st->last_sent_seq >= st->last_acked_seq)
                       ? (st->last_sent_seq - st->last_acked_seq)
                       : 0u;
    if (in_flight >= ROSIE_SSTREAM_MAX_IN_FLIGHT) {
        /* Stale-ACK recovery guard (500 ms): prevents permanent deadlock if a Wi-Fi ACK drops. */
        if (st->last_sent_us > 0u && now_us >= st->last_sent_us &&
            (now_us - st->last_sent_us) >= 500000ULL) {
            st->last_acked_seq = st->last_sent_seq;
            return true;
        }
        st->stats.frames_dropped_backpressure++;
        return false;
    }
    return true;
}

void rosie_screen_stream_on_ack(RosieScreenStream *st, const VwpScreenAckMsg *ack, uint64_t now_us) {
    if (!st || !ack) return;
    if (ack->acked_seq > st->last_acked_seq && ack->acked_seq <= st->last_sent_seq) {
        st->last_acked_seq = ack->acked_seq;
    }
    st->last_ack_us = now_us;

    if (ack->flags & 1u) {
        st->force_keyframe = true;
        /* Burst-aware AIMD Congestion Control:
         *  - 1 isolated NACK within 1.5s -> gentle x 0.85 trim (prevents collapsing to 1.6 Mbps on a stray blip!)
         *  - 2+ NACKs within 1.5s -> real congestion backoff (x 0.70) with 700ms guard. */
        if (st->nack_window_start_us == 0u || now_us > st->nack_window_start_us + 1500000ULL) {
            st->nack_window_start_us = now_us;
            st->nack_window_count    = 1u;
        } else {
            st->nack_window_count++;
        }
        if (st->auto_quality && st->video_enc &&
            (st->last_nack_us == 0u || now_us >= st->last_nack_us + 700000ULL)) {
            int32_t lo = st->min_bitrate_kbps >= 500 ? st->min_bitrate_kbps : 1500;
            int64_t num = (st->nack_window_count >= 2u) ? 70LL : 85LL;
            int32_t next_br = (int32_t)(((int64_t)st->video_bitrate_kbps * num) / 100LL);
            if (next_br < lo) next_br = lo;
            if (next_br < st->video_bitrate_kbps) {
                st->video_bitrate_kbps = next_br;
                const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
                if (vbe && vbe->set_bitrate) vbe->set_bitrate(st->video_enc, next_br);
            }
        }
        st->last_nack_us = now_us;
    }

    /* Update EWMA decode & RTT telemetry */
    double dec = (double)ack->decode_us;
    if (dec > 0.0) {
        st->stats.ewma_decode_us = (st->stats.ewma_decode_us <= 0.0)
                                 ? dec : (0.75 * st->stats.ewma_decode_us + 0.25 * dec);
    }

    uint64_t sent_t = st->sent_ts_ring[ack->acked_seq & 31u];
    if (sent_t > 0u && now_us >= sent_t && (now_us - sent_t) < 2000000ULL) {
        double rtt = (double)(now_us - sent_t);
        st->stats.ewma_rtt_us = (st->stats.ewma_rtt_us <= 0.0)
                              ? rtt : (0.60 * st->stats.ewma_rtt_us + 0.40 * rtt);

        /* Smooth AIMD adaptive quality & bitrate: crisp +15%/s recovery on clean low-RTT links! */
        if (st->auto_quality) {
            if (st->stats.ewma_rtt_us > 55000.0 && st->active_quality > 45u) {
                uint8_t step = (st->stats.ewma_rtt_us > 100000.0) ? 8u : 4u;
                st->active_quality = (st->active_quality > 45u + step) ? (uint8_t)(st->active_quality - step) : 45u;
            } else if (st->stats.ewma_rtt_us < 30000.0 && st->active_quality < st->target_quality) {
                uint8_t next_q = (uint8_t)(st->active_quality + 3u);
                st->active_quality = next_q > st->target_quality ? st->target_quality : next_q;
            }
            if (st->video_enc &&
                (st->last_br_step_us == 0u || now_us >= st->last_br_step_us + 900000ULL)) {
                int32_t lo = st->min_bitrate_kbps >= 500 ? st->min_bitrate_kbps : 1500;
                int32_t hi = st->max_bitrate_kbps >= lo  ? st->max_bitrate_kbps : 24000;
                int32_t next_br = st->video_bitrate_kbps;
                bool loss_free = (st->last_nack_us == 0u || now_us >= st->last_nack_us + 1200000ULL);
                if (st->stats.ewma_rtt_us > 45000.0 && next_br > lo) {
                    next_br = (int32_t)(((int64_t)next_br * 82LL) / 100LL);
                    if (next_br < lo) next_br = lo;
                } else if (loss_free && st->stats.ewma_rtt_us < 22000.0 && next_br < hi) {
                    int32_t bump = (int32_t)(((int64_t)next_br * 15LL) / 100LL);
                    if (bump < 1500) bump = 1500;
                    if (bump > 25000) bump = 25000;
                    next_br += bump;
                    if (next_br > hi) next_br = hi;
                }
                if (next_br != st->video_bitrate_kbps) {
                    st->last_br_step_us    = now_us;
                    st->video_bitrate_kbps = next_br;
                    const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
                    if (vbe && vbe->set_bitrate) vbe->set_bitrate(st->video_enc, next_br);
                }
            }
        }
    }
}

RosieScreenFrameResult rosie_screen_stream_process_gpu(RosieScreenStream   *st,
                                                       const RosieGpuFrame *gpu,
                                                       int32_t              src_origin_x,
                                                       int32_t              src_origin_y,
                                                       bool                 has_cursor,
                                                       uint16_t             cursor_x_norm,
                                                       uint16_t             cursor_y_norm,
                                                       uint64_t             now_us,
                                                       VwpScreenFrameMsg   *frame_out) {
    if (!st || !gpu || gpu->kind == ROSIE_GPU_FRAME_NONE ||
        gpu->width <= 0 || gpu->height <= 0 || !frame_out) {
        return ROSIE_SFRAME_ERROR;
    }
    if (st->active_codec == VWP_SCODEC_JPEG) return ROSIE_SFRAME_ERROR;
    const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
    if (!vbe || !vbe->create || !vbe->encode_gpu) return ROSIE_SFRAME_ERROR;

    memset(frame_out, 0, sizeof(*frame_out));
    st->last_src_x = src_origin_x;
    st->last_src_y = src_origin_y;
    st->last_src_w = gpu->width;
    st->last_src_h = gpu->height;

    int32_t dw = 0, dh = 0;
    rosie_screen_calc_dims(gpu->width, gpu->height, st->max_dim, &dw, &dh);
    if (dw <= 0 || dh <= 0) return ROSIE_SFRAME_ERROR;

    /* Zero-cost compositor-sequence skip when screen has not changed at all!
     * Exception: allow 1 tiny ~25 B skip P-frame right after an IDR so mobile VPUs flush AU immediately. */
    if (!st->force_keyframe && st->idr_flush_pframes == 0u && st->stats.keyframes_sent > 0u &&
        gpu->frame_seq != 0u && gpu->frame_seq == st->last_gpu_seq &&
        st->video_enc && st->video_enc_w == dw && st->video_enc_h == dh &&
        st->video_enc_codec == st->active_codec) {
        st->stats.frames_skipped_static++;
        return ROSIE_SFRAME_UNCHANGED;
    }

    if (!st->video_enc || st->video_enc_w != dw || st->video_enc_h != dh ||
        st->video_enc_codec != st->active_codec) {
        destroy_video_enc(st);
        int32_t br = st->video_bitrate_kbps >= 500 ? st->video_bitrate_kbps :
                     (st->target_quality >= 80u ? 14000 : (st->target_quality <= 62u ? 4000 : 10000));
        st->video_bitrate_kbps = br;
        st->video_enc = vbe->create(st->active_codec, dw, dh,
                                    (int32_t)(st->target_fps ? st->target_fps : 60u),
                                    br, st->video_impl, sizeof(st->video_impl));
        if (!st->video_enc) return ROSIE_SFRAME_ERROR;
        if (st->hdr10_p010 && vbe->set_10bit) (void)vbe->set_10bit(st->video_enc, true);
        if (st->multi_slice && vbe->set_multi_slice) (void)vbe->set_multi_slice(st->video_enc, true);
        if (st->chroma_444 && vbe->set_chroma_444) {
            st->chroma_444_active = vbe->set_chroma_444(st->video_enc, true);
        }
        if (st->net_profile != 0u && vbe->set_net_profile) {
            vbe->set_net_profile(st->video_enc, st->net_profile);
        }
        st->video_enc_w     = dw;
        st->video_enc_h     = dh;
        st->video_enc_codec = st->active_codec;
        st->force_keyframe  = true;
    }

    uint64_t t0 = (uint64_t)rosie_time_monotonic_us();
    uint8_t *encoded = NULL;
    size_t   enc_len = 0u;
    bool     is_idr  = false;
    bool     want_idr = st->force_keyframe || st->stats.keyframes_sent == 0u;
    if (!vbe->encode_gpu(st->video_enc, gpu, want_idr, &encoded, &enc_len, &is_idr) ||
        !encoded || enc_len == 0u || enc_len > VWP_MAX_FRAME_BYTES - 128u) {
        free(encoded);
        return ROSIE_SFRAME_ERROR;
    }
    uint64_t t1 = (uint64_t)rosie_time_monotonic_us();
    uint32_t enc_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0u;

    uint32_t fseq = st->next_seq++;
    st->last_sent_seq = fseq;
    st->last_sent_us  = now_us;
    st->last_gpu_seq  = gpu->frame_seq;
    st->sent_ts_ring[fseq & 31u] = now_us;
    st->force_keyframe = false;
    if (is_idr) st->idr_flush_pframes = 1u;
    else if (st->idr_flush_pframes > 0u) st->idr_flush_pframes--;

    st->stats.frames_encoded++;
    if (is_idr) st->stats.keyframes_sent++;
    else        st->stats.deltas_sent++;
    st->stats.total_bytes_sent += (uint64_t)enc_len;
    st->stats.ewma_encode_us = (st->stats.ewma_encode_us <= 0.0)
                             ? (double)enc_us
                             : (0.75 * st->stats.ewma_encode_us + 0.25 * (double)enc_us);

    frame_out->frame_seq     = fseq;
    frame_out->flags         = (uint8_t)((is_idr ? VWP_SFRAME_FLAG_KEYFRAME : VWP_SFRAME_FLAG_DELTA) |
                                         (has_cursor ? VWP_SFRAME_FLAG_HAS_CURSOR : 0u));
    frame_out->codec         = (uint8_t)st->active_codec;
    frame_out->src_w         = (uint16_t)(gpu->width > 65535 ? 65535 : gpu->width);
    frame_out->src_h         = (uint16_t)(gpu->height > 65535 ? 65535 : gpu->height);
    frame_out->stream_w      = (uint16_t)dw;
    frame_out->stream_h      = (uint16_t)dh;
    frame_out->rect_x        = 0u;
    frame_out->rect_y        = 0u;
    frame_out->rect_w        = (uint16_t)dw;
    frame_out->rect_h        = (uint16_t)dh;
    frame_out->cursor_x      = cursor_x_norm > 10000u ? 10000u : cursor_x_norm;
    frame_out->cursor_y      = cursor_y_norm > 10000u ? 10000u : cursor_y_norm;
    frame_out->capture_ts_us = now_us;
    frame_out->encode_us     = enc_us;
    frame_out->data          = encoded;
    frame_out->data_len      = (uint32_t)enc_len;
    return is_idr ? ROSIE_SFRAME_KEYFRAME : ROSIE_SFRAME_DELTA;
}

RosieScreenFrameResult rosie_screen_stream_process(RosieScreenStream *st,
                                                   const uint8_t     *src_rgba,
                                                   int32_t            src_w,
                                                   int32_t            src_h,
                                                   int32_t            src_stride,
                                                   int32_t            src_origin_x,
                                                   int32_t            src_origin_y,
                                                   bool               has_cursor,
                                                   uint16_t           cursor_x_norm,
                                                   uint16_t           cursor_y_norm,
                                                   uint64_t           now_us,
                                                   VwpScreenFrameMsg *frame_out) {
    if (!st || !st->encoder || !st->encoder->encode_rgba || !src_rgba || !frame_out) {
        return ROSIE_SFRAME_ERROR;
    }
    memset(frame_out, 0, sizeof(*frame_out));
    if (src_w <= 0 || src_h <= 0 || src_stride < src_w * 4) return ROSIE_SFRAME_ERROR;

    st->last_src_x = src_origin_x;
    st->last_src_y = src_origin_y;
    st->last_src_w = src_w;
    st->last_src_h = src_h;

    int32_t dw = 0, dh = 0;
    rosie_screen_calc_dims(src_w, src_h, st->max_dim, &dw, &dh);
    if (dw <= 0 || dh <= 0) return ROSIE_SFRAME_ERROR;

    /* Hardware/FFmpeg Video Codec Fast Path (AV1 / H.265 / H.264) */
    if (st->active_codec != VWP_SCODEC_JPEG) {
        const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
        uint64_t fhash = hash_frame_sampled_rgba(src_rgba, src_w, src_h, src_stride);
        if (!st->force_keyframe && st->idr_flush_pframes == 0u && st->stats.keyframes_sent > 0u &&
            st->video_enc && st->video_enc_w == dw && st->video_enc_h == dh &&
            fhash == st->last_video_hash) {
            st->stats.frames_skipped_static++;
            return ROSIE_SFRAME_UNCHANGED;
        }

        if (!st->video_enc || st->video_enc_w != dw || st->video_enc_h != dh ||
            st->video_enc_codec != st->active_codec) {
            destroy_video_enc(st);
            if (vbe && vbe->create) {
                int32_t br = st->video_bitrate_kbps >= 500 ? st->video_bitrate_kbps :
                             (st->target_quality >= 80u ? 14000 : (st->target_quality <= 62u ? 4000 : 10000));
                st->video_bitrate_kbps = br;
                st->video_enc = vbe->create(st->active_codec, dw, dh,
                                            (int32_t)(st->target_fps ? st->target_fps : 60u),
                                            br, st->video_impl, sizeof(st->video_impl));
                if (st->video_enc) {
                    if (st->hdr10_p010 && vbe->set_10bit) (void)vbe->set_10bit(st->video_enc, true);
                    if (st->multi_slice && vbe->set_multi_slice) (void)vbe->set_multi_slice(st->video_enc, true);
                    if (st->chroma_444 && vbe->set_chroma_444) {
                        st->chroma_444_active = vbe->set_chroma_444(st->video_enc, true);
                    }
                    if (st->net_profile != 0u && vbe->set_net_profile) {
                        vbe->set_net_profile(st->video_enc, st->net_profile);
                    }
                    st->video_enc_w     = dw;
                    st->video_enc_h     = dh;
                    st->video_enc_codec = st->active_codec;
                    st->force_keyframe  = true;
                }
            }
        }

        if (st->video_enc && vbe && vbe->encode_rgba) {
            uint64_t t0 = (uint64_t)rosie_time_monotonic_us();
            uint8_t *encoded = NULL;
            size_t   enc_len = 0u;
            bool     is_idr  = false;
            bool     want_idr = st->force_keyframe || st->stats.keyframes_sent == 0u;
            if (vbe->encode_rgba(st->video_enc, src_rgba, src_w, src_h, src_stride,
                                 want_idr, &encoded, &enc_len, &is_idr) &&
                encoded && enc_len > 0u && enc_len <= VWP_MAX_FRAME_BYTES - 128u) {
                uint64_t t1 = (uint64_t)rosie_time_monotonic_us();
                uint32_t enc_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0u;

                uint32_t fseq = st->next_seq++;
                st->last_sent_seq   = fseq;
                st->last_sent_us    = now_us;
                st->last_video_hash = fhash;
                st->sent_ts_ring[fseq & 31u] = now_us;
                st->force_keyframe  = false;
                if (is_idr) st->idr_flush_pframes = 1u;
                else if (st->idr_flush_pframes > 0u) st->idr_flush_pframes--;

                st->stats.frames_encoded++;
                if (is_idr) st->stats.keyframes_sent++;
                else        st->stats.deltas_sent++;
                st->stats.total_bytes_sent += (uint64_t)enc_len;
                st->stats.ewma_encode_us = (st->stats.ewma_encode_us <= 0.0)
                                         ? (double)enc_us
                                         : (0.75 * st->stats.ewma_encode_us + 0.25 * (double)enc_us);

                frame_out->frame_seq     = fseq;
                frame_out->flags         = (uint8_t)((is_idr ? VWP_SFRAME_FLAG_KEYFRAME : VWP_SFRAME_FLAG_DELTA) |
                                                     (has_cursor ? VWP_SFRAME_FLAG_HAS_CURSOR : 0u));
                frame_out->codec         = (uint8_t)st->active_codec;
                frame_out->src_w         = (uint16_t)(src_w > 65535 ? 65535 : src_w);
                frame_out->src_h         = (uint16_t)(src_h > 65535 ? 65535 : src_h);
                frame_out->stream_w      = (uint16_t)dw;
                frame_out->stream_h      = (uint16_t)dh;
                frame_out->rect_x        = 0u;
                frame_out->rect_y        = 0u;
                frame_out->rect_w        = (uint16_t)dw;
                frame_out->rect_h        = (uint16_t)dh;
                frame_out->cursor_x      = cursor_x_norm > 10000u ? 10000u : cursor_x_norm;
                frame_out->cursor_y      = cursor_y_norm > 10000u ? 10000u : cursor_y_norm;
                frame_out->capture_ts_us = now_us;
                frame_out->encode_us     = enc_us;
                frame_out->data          = encoded;
                frame_out->data_len      = (uint32_t)enc_len;
                return is_idr ? ROSIE_SFRAME_KEYFRAME : ROSIE_SFRAME_DELTA;
            }
            free(encoded);
        }
        /* Hardware video unavailable/failed -> seamless automatic fallback to built-in JPEG+Delta! */
        destroy_video_enc(st);
        st->active_codec   = VWP_SCODEC_JPEG;
        st->force_keyframe = true;
    }

    int32_t cols = (dw + ROSIE_SSTREAM_TILE_PX - 1) / ROSIE_SSTREAM_TILE_PX;
    int32_t rows = (dh + ROSIE_SSTREAM_TILE_PX - 1) / ROSIE_SSTREAM_TILE_PX;
    bool dims_changed = (dw != st->stream_w || dh != st->stream_h || !st->scaled_rgba || !st->tile_hashes);

    if (dims_changed) {
        uint8_t  *nb = (uint8_t *)malloc((size_t)dw * (size_t)dh * 4u);
        uint64_t *nh = (uint64_t *)calloc((size_t)cols * (size_t)rows, sizeof(uint64_t));
        if (!nb || !nh) {
            free(nb);
            free(nh);
            return ROSIE_SFRAME_ERROR;
        }
        free(st->scaled_rgba);
        free(st->tile_hashes);
        st->scaled_rgba    = nb;
        st->tile_hashes    = nh;
        st->stream_w       = dw;
        st->stream_h       = dh;
        st->tile_cols      = cols;
        st->tile_rows      = rows;
        st->force_keyframe = true;
    }

    uint64_t t0 = (uint64_t)rosie_time_monotonic_us();
    if (!rosie_rgba_downscale(src_rgba, src_w, src_h, src_stride, st->scaled_rgba, dw, dh)) {
        return ROSIE_SFRAME_ERROR;
    }

    /* 32x32 tile FNV-1a diffing */
    int32_t min_tx = cols, min_ty = rows, max_tx = -1, max_ty = -1;
    int32_t dirty_tiles = 0;
    for (int32_t ty = 0; ty < rows; ty++) {
        for (int32_t tx = 0; tx < cols; tx++) {
            uint64_t h = hash_tile_32x32(st->scaled_rgba, dw, dh, tx, ty);
            size_t idx = (size_t)ty * (size_t)cols + (size_t)tx;
            if (dims_changed || st->tile_hashes[idx] != h) {
                st->tile_hashes[idx] = h;
                dirty_tiles++;
                if (tx < min_tx) min_tx = tx;
                if (ty < min_ty) min_ty = ty;
                if (tx > max_tx) max_tx = tx;
                if (ty > max_ty) max_ty = ty;
            }
        }
    }

    if (dirty_tiles == 0 && !st->force_keyframe && st->stats.keyframes_sent > 0u) {
        st->stats.frames_skipped_static++;
        return ROSIE_SFRAME_UNCHANGED;
    }

    bool send_delta = false;
    int32_t rx = 0, ry = 0, rw = dw, rh = dh;
    if (!st->force_keyframe && st->stats.keyframes_sent > 0u && dirty_tiles > 0) {
        rx = min_tx * ROSIE_SSTREAM_TILE_PX;
        ry = min_ty * ROSIE_SSTREAM_TILE_PX;
        int32_t rx1 = (max_tx + 1) * ROSIE_SSTREAM_TILE_PX;
        int32_t ry1 = (max_ty + 1) * ROSIE_SSTREAM_TILE_PX;
        if (rx1 > dw) rx1 = dw;
        if (ry1 > dh) ry1 = dh;
        rw = rx1 - rx;
        rh = ry1 - ry;
        uint64_t dirty_area  = (uint64_t)rw * (uint64_t)rh;
        uint64_t stream_area = (uint64_t)dw * (uint64_t)dh;
        if (dirty_area * 100ULL <= stream_area * 48ULL && rw >= 16 && rh >= 16) {
            send_delta = true;
        } else {
            rx = 0; ry = 0; rw = dw; rh = dh;
        }
    }

    const uint8_t *enc_ptr    = st->scaled_rgba;
    int32_t        enc_stride = dw * 4;
    if (send_delta) {
        size_t need = (size_t)rw * (size_t)rh * 4u;
        if (need > st->patch_cap) {
            uint8_t *np = (uint8_t *)realloc(st->patch_rgba, need);
            if (!np) return ROSIE_SFRAME_ERROR;
            st->patch_rgba = np;
            st->patch_cap  = need;
        }
        size_t src_s = (size_t)dw * 4u;
        size_t dst_s = (size_t)rw * 4u;
        for (int32_t y = 0; y < rh; y++) {
            memcpy(st->patch_rgba + (size_t)y * dst_s,
                   st->scaled_rgba + (size_t)(ry + y) * src_s + (size_t)rx * 4u,
                   dst_s);
        }
        enc_ptr    = st->patch_rgba;
        enc_stride = rw * 4;
    }

    uint8_t *encoded = NULL;
    size_t   enc_len = 0u;
    if (!st->encoder->encode_rgba(st->encoder->ctx, enc_ptr, rw, rh, enc_stride,
                                  (int)st->active_quality, &encoded, &enc_len) ||
        !encoded || enc_len == 0u || enc_len > VWP_MAX_FRAME_BYTES - 128u) {
        free(encoded);
        return ROSIE_SFRAME_ERROR;
    }

    uint64_t t1 = (uint64_t)rosie_time_monotonic_us();
    uint32_t enc_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0u;

    uint32_t fseq = st->next_seq++;
    st->last_sent_seq = fseq;
    st->last_sent_us  = now_us;
    st->sent_ts_ring[fseq & 31u] = now_us;
    st->force_keyframe = false;

    st->stats.frames_encoded++;
    if (send_delta) st->stats.deltas_sent++;
    else            st->stats.keyframes_sent++;
    st->stats.total_bytes_sent += (uint64_t)enc_len;
    st->stats.ewma_encode_us = (st->stats.ewma_encode_us <= 0.0)
                             ? (double)enc_us
                             : (0.75 * st->stats.ewma_encode_us + 0.25 * (double)enc_us);

    frame_out->frame_seq     = fseq;
    frame_out->flags         = (uint8_t)((send_delta ? VWP_SFRAME_FLAG_DELTA : VWP_SFRAME_FLAG_KEYFRAME) |
                                         (has_cursor ? VWP_SFRAME_FLAG_HAS_CURSOR : 0u));
    frame_out->codec         = st->encoder->codec_id;
    frame_out->src_w         = (uint16_t)(src_w > 65535 ? 65535 : src_w);
    frame_out->src_h         = (uint16_t)(src_h > 65535 ? 65535 : src_h);
    frame_out->stream_w      = (uint16_t)dw;
    frame_out->stream_h      = (uint16_t)dh;
    frame_out->rect_x        = (uint16_t)rx;
    frame_out->rect_y        = (uint16_t)ry;
    frame_out->rect_w        = (uint16_t)rw;
    frame_out->rect_h        = (uint16_t)rh;
    frame_out->cursor_x      = cursor_x_norm > 10000u ? 10000u : cursor_x_norm;
    frame_out->cursor_y      = cursor_y_norm > 10000u ? 10000u : cursor_y_norm;
    frame_out->capture_ts_us = now_us;
    frame_out->encode_us     = enc_us;
    frame_out->data          = encoded;
    frame_out->data_len      = (uint32_t)enc_len;

    return send_delta ? ROSIE_SFRAME_DELTA : ROSIE_SFRAME_KEYFRAME;
}

int32_t rosie_remote_norm_to_px(uint16_t norm_0_10000, int32_t origin, int32_t span) {
    if (span <= 1) return origin;
    uint32_t n = norm_0_10000 > 10000u ? 10000u : (uint32_t)norm_0_10000;
    int64_t off = ((int64_t)n * (int64_t)(span - 1) + 5000LL) / 10000LL;
    return origin + (int32_t)off;
}

uint16_t rosie_remote_px_to_norm(int32_t px, int32_t origin, int32_t span) {
    if (span <= 1) return 0u;
    int64_t rel = (int64_t)px - (int64_t)origin;
    if (rel <= 0) return 0u;
    if (rel >= (int64_t)(span - 1)) return 10000u;
    return (uint16_t)((rel * 10000LL + (span - 1) / 2) / (int64_t)(span - 1));
}
