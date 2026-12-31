/* Pure C17 Low-Latency Live Desktop Screen Streamer Core (`src/core/rosie_screen_stream.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 GUI headers — compiles identically across
 * Linux, Windows (MinGW), macOS, and ASan/UBSan unit tests.
 *
 * Key Low-Latency Engineering Features:
 *   1. 32x32 tile FNV-1a delta diffing -> 0 bytes/sec when screen is static!
 *   2. 16-px MCU-aligned tight dirty bounding-rect patch encoding (`VWP_SFRAME_FLAG_DELTA`)
 *      when < 48% of the screen changed -> ~4-15 KB/frame and sub-millisecond encode/decode!
 *   3. Credit-based sliding window (max 2 frames in flight, latest-frame-wins, stale-ACK
 *      auto-recovery) so slow Wi-Fi never builds latency queues!
 *   4. EWMA latency-driven adaptive JPEG quality (45..82) & dynamic FPS pacing!
 *   5. Exact fixed-point `0..10000` normalized coordinate mapper for zero-drift remote input!
 */
#ifndef ROSIE_CORE_SCREEN_STREAM_H
#define ROSIE_CORE_SCREEN_STREAM_H

#include "core/rosie_base.h"
#include "core/rosie_jpeg.h"
#include "core/rosie_video_enc.h"
#include "core/rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SSTREAM_TILE_PX        32
#define ROSIE_SSTREAM_MAX_IN_FLIGHT  2u
#define ROSIE_SSTREAM_DEFAULT_DIM    1280u
#define ROSIE_SSTREAM_DEFAULT_FPS    24u
#define ROSIE_SSTREAM_DEFAULT_QUAL   72u

typedef enum {
    ROSIE_SFRAME_ERROR     = -1,
    ROSIE_SFRAME_UNCHANGED = 0, /* 0 changed pixels -> emit nothing (0 bytes/sec!) */
    ROSIE_SFRAME_KEYFRAME  = 1, /* Full scaled frame encoded */
    ROSIE_SFRAME_DELTA     = 2  /* Tight dirty-rect patch encoded */
} RosieScreenFrameResult;

/* Platform-agnostic Live Screen Capture Vtable (Linux Portal/Wayland/X11 | Win32 DXGI/BitBlt). */
typedef struct {
    const char *name;
    bool (*capture_rgba)(void     *ctx,
                         uint64_t  win_id,
                         uint8_t **rgba_out,     /* Caller frees with free() */
                         int32_t  *w_out,
                         int32_t  *h_out,
                         int32_t  *stride_out,
                         int32_t  *origin_x_out, /* Virtual desktop origin X */
                         int32_t  *origin_y_out, /* Virtual desktop origin Y */
                         bool     *has_cursor_out,
                         uint16_t *cursor_x_norm_out,
                         uint16_t *cursor_y_norm_out);
    /* Optional zero-copy GPU capture (Linux PipeWire DMA-BUF, Windows DXGI D3D11).
     * Caller releases `*frame_out` via `rosie_gpu_frame_release()`. */
    bool (*capture_gpu)(void          *ctx,
                        uint64_t       win_id,
                        RosieGpuFrame *frame_out,
                        int32_t       *origin_x_out,
                        int32_t       *origin_y_out,
                        bool          *has_cursor_out,
                        uint16_t      *cursor_x_norm_out,
                        uint16_t      *cursor_y_norm_out);
    /* Optional event-driven push notification (e.g. PipeWire on_pw_process -> wake encoder
     * the exact microsecond a new compositor frame lands, 0.00% CPU when static!). */
    void (*set_frame_notify)(void *ctx, void (*cb)(void *ud), void *ud);
    /* Optional target output hint (e.g. "HEADLESS-2" when Rosie's virtual display is active;
     * NULL/"" restores automatic primary output selection). */
    void (*set_target_output)(void *ctx, const char *output_name);
    /* Optional Client-Side Hardware Cursor Plane hooks (NULL when backend bakes cursor into video!).
     * Atomic anti-double-cursor contract: host only hides baked cursor when BOTH client and backend
     * support separate shape extraction. */
    bool (*capture_cursor_shape)(void *ctx, RosieCursorShape *shape_out);
    void (*set_hide_cursor)(void *ctx, bool hide);
    bool (*list_windows)(void *ctx, VwpScreenWindowsMsg *out);
    void *ctx;
} RosieScreenCaptureBackend;

typedef struct {
    uint64_t frames_encoded;
    uint64_t keyframes_sent;
    uint64_t deltas_sent;
    uint64_t frames_skipped_static;
    uint64_t frames_dropped_backpressure;
    uint64_t total_bytes_sent;
    double   ewma_encode_us;
    double   ewma_decode_us;
    double   ewma_rtt_us;
} RosieScreenStreamStats;

typedef struct {
    const RosieScreenEncoder *encoder;
    VwpScreenCodec            active_codec;
    RosieVideoEnc            *video_enc;
    int32_t                   video_enc_w;
    int32_t                   video_enc_h;
    VwpScreenCodec            video_enc_codec;
    int32_t                   video_bitrate_kbps;
    int32_t                   min_bitrate_kbps;
    int32_t                   max_bitrate_kbps;
    uint64_t                  last_video_hash;
    uint64_t                  last_gpu_seq;
    char                      video_impl[32];

    uint16_t max_dim;        /* target longest edge in px (0 = native up to 3840) */
    uint8_t  target_fps;     /* requested ceiling FPS (5..120) */
    uint8_t  target_quality; /* requested ceiling JPEG quality (35..92) */
    uint8_t  active_quality; /* live EWMA-adapted quality */
    bool     native_res;     /* true -> preserve full source resolution without downscaling */
    bool     hdr10_p010;     /* true -> request 10-bit P010 hardware encode (AV1/HEVC Main10) */
    bool     multi_slice;    /* true -> 4-slice parallel single-AU encode (user-toggleable!) */
    bool     chroma_444;     /* true -> opt-in YUV444 crisp-text mode (auto-fallback to NV12) */
    bool     chroma_444_active;
    uint8_t  net_profile;    /* RosieNetProfileId (0=LAN, 1=Remote Wi-Fi, 2=Hotspot/5G) */
    bool     auto_quality;
    bool     force_keyframe;
    uint8_t  idr_flush_pframes; /* send 1 tiny skip P-frame after an IDR so mobile VPUs flush static screens! */
    bool     udp_mode; /* true when streaming over AEAD-UDP: never stall 500ms on a dropped ACK! */

    /* Last scaled frame state for 32x32 tile delta diffing */
    uint8_t  *scaled_rgba;
    int32_t   stream_w;
    int32_t   stream_h;
    uint64_t *tile_hashes;
    int32_t   tile_cols;
    int32_t   tile_rows;

    /* Scratch buffer for dirty patch extraction (reused across frames -> 0 per-frame churn!) */
    uint8_t  *patch_rgba;
    size_t    patch_cap;

    /* Credit-based latest-frame-wins pacing state */
    uint32_t next_seq;
    uint32_t last_sent_seq;
    uint32_t last_acked_seq;
    uint64_t last_sent_us;
    uint64_t last_ack_us;
    uint64_t last_nack_us;
    uint64_t nack_window_start_us;
    uint32_t nack_window_count;
    uint64_t last_br_step_us;
    uint64_t sent_ts_ring[32]; /* monotonic send time per (seq & 31) for exact RTT at 120 fps */

    /* Last source capture geometry (used for exact remote-input coordinate mapping!) */
    int32_t  last_src_x;
    int32_t  last_src_y;
    int32_t  last_src_w;
    int32_t  last_src_h;

    RosieScreenStreamStats stats;
} RosieScreenStream;

/* Initialize streamer (`encoder_opt == NULL` uses `rosie_screen_encoder_fast()`). */
void rosie_screen_stream_init(RosieScreenStream *st, const RosieScreenEncoder *encoder_opt);
void rosie_screen_stream_clear(RosieScreenStream *st);

/* Apply client `VWP_MSG_SCREEN_CTRL` configuration (resets keyframe if max_dim changed). */
void rosie_screen_stream_configure(RosieScreenStream *st,
                                   uint16_t           max_dim,
                                   uint8_t            target_fps,
                                   uint8_t            quality,
                                   bool               auto_quality);

/* Fine-grained stream tuning: optional native resolution + explicit [min, max] kbps bitrate bounds. */
void rosie_screen_stream_configure_ext(RosieScreenStream *st,
                                       uint16_t           max_dim,
                                       bool               native_res,
                                       uint8_t            target_fps,
                                       uint8_t            quality,
                                       bool               auto_quality,
                                       uint32_t           min_bitrate_kbps,
                                       uint32_t           max_bitrate_kbps);

/* Request immediate keyframe on next encode (e.g. client reconnect / window switch). */
void rosie_screen_stream_request_keyframe(RosieScreenStream *st);

/* Switch active video codec (`VWP_SCODEC_JPEG`, `H264`, `HEVC`, or `AV1`).
 * Destroys any prior hardware encoder immediately and forces a fresh IDR keyframe. */
void rosie_screen_stream_set_codec(RosieScreenStream *st, VwpScreenCodec codec);
void rosie_screen_stream_set_udp(RosieScreenStream *st, bool udp_mode);

void rosie_screen_stream_set_10bit(RosieScreenStream *st, bool enable_10bit);
void rosie_screen_stream_set_net_profile(RosieScreenStream *st, uint8_t profile_id);
void rosie_screen_stream_set_multi_slice(RosieScreenStream *st, bool enable);
void rosie_screen_stream_set_chroma_444(RosieScreenStream *st, bool enable);

/* Credit & FPS pacing check: returns true iff sliding window has open credit AND min frame interval passed. */
bool rosie_screen_stream_can_send(RosieScreenStream *st, uint64_t now_us);

/* Process client `VWP_MSG_SCREEN_ACK`: advances credit window & adapts JPEG quality via EWMA latency. */
void rosie_screen_stream_on_ack(RosieScreenStream *st, const VwpScreenAckMsg *ack, uint64_t now_us);

/* Compute even-aligned scaled stream dimensions fitting within `max_dim`. */
void rosie_screen_calc_dims(int32_t src_w, int32_t src_h, uint16_t max_dim,
                            int32_t *out_w, int32_t *out_h);

/* Exact microseconds until the next frame is eligible to send (0 if ready right now!). */
uint64_t rosie_screen_stream_next_wait_us(const RosieScreenStream *st, uint64_t now_us);

/* Zero-copy GPU frame fast path (Linux DMA-BUF / Windows D3D11 -> HW AV1/HEVC/H.264).
 * Returns ROSIE_SFRAME_ERROR when zero-copy is unsupported for the active codec/surface
 * so the caller can seamlessly fall back to CPU `rosie_screen_stream_process()`. */
RosieScreenFrameResult rosie_screen_stream_process_gpu(RosieScreenStream   *st,
                                                       const RosieGpuFrame *gpu,
                                                       int32_t              src_origin_x,
                                                       int32_t              src_origin_y,
                                                       bool                 has_cursor,
                                                       uint16_t             cursor_x_norm,
                                                       uint16_t             cursor_y_norm,
                                                       uint64_t             now_us,
                                                       VwpScreenFrameMsg   *frame_out);

/* Process one raw RGBA capture frame -> downscale -> 32x32 tile diff -> Keyframe or Delta JPEG.
 * On `ROSIE_SFRAME_KEYFRAME` or `ROSIE_SFRAME_DELTA`, `frame_out->data` is malloc'd (free via
 * `vwp_screen_frame_clear(frame_out)`). On `ROSIE_SFRAME_UNCHANGED`, zero bytes are allocated. */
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
                                                   VwpScreenFrameMsg *frame_out);

/* Exact fixed-point coordinate conversion (`0..10000` -> `[origin, origin + span - 1]`). */
int32_t rosie_remote_norm_to_px(uint16_t norm_0_10000, int32_t origin, int32_t span);

/* Convert a desktop pixel coordinate back to `0..10000` normalized fixed-point. */
uint16_t rosie_remote_px_to_norm(int32_t px, int32_t origin, int32_t span);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SCREEN_STREAM_H */
