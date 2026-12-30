/* Pure C17 codec negotiation helpers (`src/core/rosie_video_enc.c`). */
#include "core/rosie_video_enc.h"

uint8_t rosie_video_codec_bit(VwpScreenCodec codec) {
    switch (codec) {
    case VWP_SCODEC_JPEG: return VWP_SCODEC_BIT_JPEG;
    case VWP_SCODEC_H264: return VWP_SCODEC_BIT_H264;
    case VWP_SCODEC_HEVC: return VWP_SCODEC_BIT_HEVC;
    case VWP_SCODEC_AV1:  return VWP_SCODEC_BIT_AV1;
    default:              return 0u;
    }
}

const char *rosie_video_codec_name(VwpScreenCodec codec) {
    switch (codec) {
    case VWP_SCODEC_AV1:  return "AV1";
    case VWP_SCODEC_HEVC: return "HEVC";
    case VWP_SCODEC_H264: return "H.264";
    case VWP_SCODEC_JPEG: return "JPEG";
    default:              return "Auto";
    }
}

VwpScreenCodec rosie_video_negotiate_codec(uint8_t server_mask,
                                           uint8_t client_mask,
                                           uint8_t pref_codec) {
    uint8_t common = (uint8_t)((server_mask | VWP_SCODEC_BIT_JPEG) &
                               (client_mask | VWP_SCODEC_BIT_JPEG));

    /* Explicit user preference honored whenever both endpoints support it */
    if (pref_codec == (uint8_t)VWP_SCODEC_JPEG) return VWP_SCODEC_JPEG;
    if (pref_codec == (uint8_t)VWP_SCODEC_AV1  && (common & VWP_SCODEC_BIT_AV1))  return VWP_SCODEC_AV1;
    if (pref_codec == (uint8_t)VWP_SCODEC_HEVC && (common & VWP_SCODEC_BIT_HEVC)) return VWP_SCODEC_HEVC;
    if (pref_codec == (uint8_t)VWP_SCODEC_H264 && (common & VWP_SCODEC_BIT_H264)) return VWP_SCODEC_H264;

    /* Auto (or unsupported preference fallback): best hardware codec first */
    if (common & VWP_SCODEC_BIT_AV1)  return VWP_SCODEC_AV1;
    if (common & VWP_SCODEC_BIT_HEVC) return VWP_SCODEC_HEVC;
    if (common & VWP_SCODEC_BIT_H264) return VWP_SCODEC_H264;
    return VWP_SCODEC_JPEG;
}
