/* Pure C17 Audio Codec Abstraction for Rosie Network Streaming (PCM16 + Opus).
 *
 * Frame geometry: 16 kHz mono, 20 ms frames (320 samples):
 *  - VWP_CODEC_PCM16: lossless 16-bit LE PCM (640 bytes/frame = 32 KB/s, 0.00 ms CPU)
 *  - VWP_CODEC_OPUS : libopus VOIP 24 kbps VBR (~40-65 bytes/frame, <0.1 ms CPU, in-band FEC)
 */
#ifndef ROSIE_CORE_CODEC_H
#define ROSIE_CORE_CODEC_H

#include "rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_NET_SAMPLE_RATE 16000
#define ROSIE_NET_FRAME_SAMPLES 320 /* 20 ms at 16 kHz */
#define ROSIE_NET_MAX_PACKET_BYTES 1280

typedef struct RosieAudioEncoder RosieAudioEncoder;
typedef struct RosieAudioDecoder RosieAudioDecoder;

/* Returns true when compiled with libopus support (ROSIE_HAS_OPUS=1). */
bool rosie_codec_has_opus(void);

/* Resolve RosieNetCodec ("auto" | "pcm16" | "opus") + target host + server caps -> concrete VwpCodecId.
 * "auto" picks PCM16 on loopback / RFC1918 LAN for zero-loss, and Opus over WAN/Tailscale/5G!
 */
VwpCodecId rosie_codec_negotiate(RosieNetCodec pref, const char *host, uint8_t server_caps);

/* Create/destroy encoder (16 kHz mono). Returns NULL on unsupported codec or error. */
RosieAudioEncoder *rosie_audio_enc_create(VwpCodecId codec, int sample_rate);
void               rosie_audio_enc_destroy(RosieAudioEncoder *enc);

/* Encode `n_samples` (must be 320 for Opus, any <=640 for PCM16) of [-1, 1] float PCM.
 * Returns encoded byte length (>0) or -1 on error.
 */
int rosie_audio_enc_frame(
    RosieAudioEncoder *enc,
    const float       *pcm,
    size_t             n_samples,
    uint8_t           *out,
    size_t             out_cap
);

/* Create/destroy decoder (16 kHz mono). */
RosieAudioDecoder *rosie_audio_dec_create(VwpCodecId codec, int sample_rate);
void               rosie_audio_dec_destroy(RosieAudioDecoder *dec);

/* Decode one packet into [-1, 1] float PCM. Returns decoded sample count (>0) or -1 on error. */
int rosie_audio_dec_frame(
    RosieAudioDecoder *dec,
    const uint8_t     *in,
    size_t             in_len,
    float             *out_pcm,
    size_t             out_cap_samples
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CODEC_H */
