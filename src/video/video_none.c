/* Zero-dependency video encoder stub (`src/video/video_none.c`).
 * Used when `SCREEN_CODEC=builtin` or on platforms without system `libavcodec`.
 * `RosieScreenStream` seamlessly falls back to pure-C17 JPEG+Delta streaming. */
#include "core/rosie_video_enc.h"

static uint8_t none_probe_codecs(void) {
    return VWP_SCODEC_BIT_JPEG;
}

static RosieVideoEnc *none_create(VwpScreenCodec codec, int32_t width, int32_t height,
                                  int32_t fps, int32_t bitrate_kbps,
                                  char *impl_name_out, size_t impl_cap) {
    (void)codec; (void)width; (void)height; (void)fps; (void)bitrate_kbps;
    if (impl_name_out && impl_cap > 0u) impl_name_out[0] = '\0';
    return NULL;
}

static bool none_encode_rgba(RosieVideoEnc *enc, const uint8_t *rgba,
                             int32_t src_w, int32_t src_h, int32_t src_stride,
                             bool force_idr, uint8_t **out_buf, size_t *out_len,
                             bool *is_idr_out) {
    (void)enc; (void)rgba; (void)src_w; (void)src_h; (void)src_stride;
    (void)force_idr; (void)out_buf; (void)out_len; (void)is_idr_out;
    return false;
}

static void none_set_bitrate(RosieVideoEnc *enc, int32_t bitrate_kbps) {
    (void)enc; (void)bitrate_kbps;
}

static void none_destroy(RosieVideoEnc *enc) {
    (void)enc;
}

static const RosieVideoEncBackend k_none_video_enc = {
    .name         = "builtin-jpeg-only",
    .probe_codecs = none_probe_codecs,
    .create       = none_create,
    .encode_rgba  = none_encode_rgba,
    .encode_gpu   = NULL,
    .set_bitrate     = none_set_bitrate,
    .set_10bit       = NULL,
    .set_net_profile = NULL,
    .set_multi_slice = NULL,
    .set_chroma_444  = NULL,
    .destroy         = none_destroy,
};

const RosieVideoEncBackend *rosie_video_enc_backend(void) {
    return &k_none_video_enc;
}
