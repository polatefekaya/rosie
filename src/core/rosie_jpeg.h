/* Pure C17 Zero-Dependency Fast Baseline JPEG Encoder & RGBA Downscaler (`src/core/rosie_jpeg.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Win32 GUI headers — compiles identically on Linux, Windows (MinGW),
 * and macOS. Exposes an Open/Closed `RosieScreenEncoder` vtable so Linux builds with `libturbojpeg`
 * (`ROSIE_HAS_TURBOJPEG=1`) automatically accelerate encoding to ~1 ms/frame via SIMD while every
 * other platform and pure-C17 test suite works out of the box with zero external dependencies.
 */
#ifndef ROSIE_CORE_JPEG_H
#define ROSIE_CORE_JPEG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fast integer bilinear RGBA8 downscaler (src_stride >= src_w * 4; dst tightly packed dst_w * 4).
 * Works cleanly for arbitrary ratios including 1:1 fast-path copy and odd dimensions. */
bool rosie_rgba_downscale(const uint8_t *src_rgba,
                          int32_t        src_w,
                          int32_t        src_h,
                          int32_t        src_stride,
                          uint8_t       *dst_rgba,
                          int32_t        dst_w,
                          int32_t        dst_h);

/* Pure-C17 standard Baseline DCT 4:2:0 JPEG encoder from tightly or strided RGBA8 pixels.
 *   quality : 10..95 (clamped automatically; 65..78 recommended for low-latency desktop text).
 *   out_buf : Caller receives malloc'd JPEG bytes (`*out_buf`) and frees with `free()`.
 *   out_len : Byte length of encoded JPEG bitstream. */
bool rosie_jpeg_encode_rgba(const uint8_t *rgba,
                            int32_t        width,
                            int32_t        height,
                            int32_t        stride,
                            int            quality,
                            uint8_t      **out_buf,
                            size_t        *out_len);

/* Open/Closed pluggable screen frame encoder vtable (DIP / OCP). */
typedef struct {
    const char *name;
    uint8_t     codec_id; /* 1 = Baseline JPEG */
    bool (*encode_rgba)(void          *ctx,
                        const uint8_t *rgba,
                        int32_t        width,
                        int32_t        height,
                        int32_t        stride,
                        int            quality,
                        uint8_t      **out_buf,
                        size_t        *out_len);
    void *ctx;
} RosieScreenEncoder;

/* Always-available zero-dependency pure-C17 Baseline JPEG encoder. */
const RosieScreenEncoder *rosie_screen_encoder_builtin(void);

/* Fastest available encoder for this build (`turbojpeg` SIMD if `ROSIE_HAS_TURBOJPEG`, else builtin). */
const RosieScreenEncoder *rosie_screen_encoder_fast(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_JPEG_H */
