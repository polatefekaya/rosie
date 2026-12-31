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

/* Portable, OS-agnostic GPU surface handle for zero-copy capture -> hardware encode.
 * ZERO Linux DRM / Windows D3D11 / macOS CoreVideo headers leak into core! */
typedef enum {
    ROSIE_GPU_FRAME_NONE          = 0,
    ROSIE_GPU_FRAME_DMABUF        = 1, /* Linux PipeWire / DRM PRIME FD -> VA-API / NVENC */
    ROSIE_GPU_FRAME_D3D11         = 2, /* Windows DXGI Desktop Duplication ID3D11Texture2D -> MF */
    ROSIE_GPU_FRAME_CVPIXELBUFFER = 3  /* macOS ScreenCaptureKit CVPixelBufferRef -> VideoToolbox */
} RosieGpuFrameKind;

typedef struct RosieGpuFrame {
    RosieGpuFrameKind kind;
    int32_t           width;
    int32_t           height;
    uint64_t          frame_seq; /* monotonic compositor sequence for 0-cost static skip */

    /* Linux DMA-BUF fields (kind == ROSIE_GPU_FRAME_DMABUF) */
    int               dmabuf_fd;
    uint32_t          drm_fourcc;
    uint64_t          drm_modifier;
    uint32_t          dmabuf_offset;
    uint32_t          dmabuf_stride;

    /* Windows D3D11 / macOS CVPixelBuffer opaque handles */
    void             *gpu_device;
    void             *gpu_texture;

    /* Optional ownership release hook called after encode completes (safe if NULL). */
    void            (*release)(struct RosieGpuFrame *frame);
    void             *release_ctx;
} RosieGpuFrame;

static inline void rosie_gpu_frame_release(RosieGpuFrame *frame) {
    if (!frame) return;
    if (frame->release) {
        void (*fn)(RosieGpuFrame *) = frame->release;
        frame->release = NULL;
        fn(frame);
    }
    frame->kind = ROSIE_GPU_FRAME_NONE;
}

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

    /* Optional zero-copy GPU surface encode (DMA-BUF on Linux, D3D11 on Windows, CVPixelBuffer on macOS).
     * Returns false to trigger automatic seamless fallback to CPU `encode_rgba`. */
    bool (*encode_gpu)(RosieVideoEnc       *enc,
                       const RosieGpuFrame *gpu,
                       bool                 force_idr,
                       uint8_t            **out_buf,
                       size_t              *out_len,
                       bool                *is_idr_out);

    /* Live bitrate update (kbps) driven by EWMA network RTT feedback. */
    void (*set_bitrate)(RosieVideoEnc *enc, int32_t bitrate_kbps);

    /* Optional 10-bit P010 toggle (HEVC Main10 / AV1 10-bit). Returns true if active. */
    bool (*set_10bit)(RosieVideoEnc *enc, bool enable_10bit);

    /* Optional data-driven network profile update (LAN / Remote Wi-Fi / Cellular VBV bounds). */
    void (*set_net_profile)(RosieVideoEnc *enc, uint8_t profile_id);

    /* Optional Multi-Slice Encode toggle (4 slices per frame, single-AU) for parallel VPU decode. */
    bool (*set_multi_slice)(RosieVideoEnc *enc, bool enable);

    /* Optional 4:4:4 Crisp-Text chroma mode toggle (returns true if GPU accepted 4:4:4, false if 4:2:0 fallback). */
    bool (*set_chroma_444)(RosieVideoEnc *enc, bool enable);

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
