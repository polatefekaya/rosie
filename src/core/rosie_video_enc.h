/* Pure C17 Open/Closed Hardware Video Encoder Vtable (`src/core/rosie_video_enc.h`).
 *
 * Decouples core streaming (`rosie_screen_stream.c`, `rosie_server.c`) from any video library:
 *   - `src/video/video_ffmpeg.c` : plugs system `libavcodec` + `libswscale` for hardware GPU
 *                                  AV1 / H.265 (HEVC) / H.264 (VA-API, NVENC, QSV, AMF) + libx264.
 *   - `src/video/video_none.c`   : zero-dependency stub when `SCREEN_CODEC=builtin` or Win32
 *                                  (falls back cleanly to built-in JPEG+Delta).
 *
 * ZERO FFmpeg / VA-API / GLib / Win32 headers in this contract!
 */
#ifndef ROSIE_CORE_VIDEO_ENC_H
#define ROSIE_CORE_VIDEO_ENC_H

#include "core/rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieVideoEnc RosieVideoEnc;

typedef struct {
    const char *name;

    /* Probe & cache bitmask of VWP_SCODEC_BIT_H264 | VWP_SCODEC_BIT_HEVC | VWP_SCODEC_BIT_AV1
     * actually runnable on this host's GPU/driver (safe to call repeatedly; cached after 1st run). */
    uint8_t (*probe_codecs)(void);

    /* Create a zero-B-frame low-latency encoder instance for `codec` at `width x height`.
     * Caller owns returned handle; free with `destroy()`. Returns NULL if unavailable. */
    RosieVideoEnc *(*create)(VwpScreenCodec codec,
                             int32_t        width,
                             int32_t        height,
                             int32_t        fps,
                             int32_t        bitrate_kbps,
                             char          *impl_name_out,
                             size_t         impl_cap);

    /* Scale + color-convert + encode one RGBA8 frame into Annex-B / AV1 OBU access unit.
     * `force_idr` emits an immediate IDR keyframe with inline parameter headers (SPS/PPS/VPS/SeqHdr).
     * Allocates `*out_buf` via malloc(); caller frees. */
    bool (*encode_rgba)(RosieVideoEnc *enc,
                        const uint8_t *rgba,
                        int32_t        src_w,
                        int32_t        src_h,
                        int32_t        src_stride,
                        bool           force_idr,
                        uint8_t      **out_buf,
                        size_t        *out_len,
                        bool          *is_idr_out);

    /* Live bitrate update (kbps) driven by EWMA network RTT feedback. */
    void (*set_bitrate)(RosieVideoEnc *enc, int32_t bitrate_kbps);

    void (*destroy)(RosieVideoEnc *enc);
} RosieVideoEncBackend;

/* Selected at compile time via `src/video/video_ffmpeg.c` or `src/video/video_none.c`. */
const RosieVideoEncBackend *rosie_video_enc_backend(void);

/* Pure-C17 codec negotiation (Auto prefers AV1 -> HEVC -> H.264 -> JPEG). */
VwpScreenCodec rosie_video_negotiate_codec(uint8_t server_mask,
                                           uint8_t client_mask,
                                           uint8_t pref_codec);

/* Convert VwpScreenCodec enum to its VWP_SCODEC_BIT_* bitmask bit. */
uint8_t rosie_video_codec_bit(VwpScreenCodec codec);

/* Human-readable short codec label ("AV1", "HEVC", "H.264", "JPEG"). */
const char *rosie_video_codec_name(VwpScreenCodec codec);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VIDEO_ENC_H */
