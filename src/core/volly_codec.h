/* Pure C17 Audio Codec Abstraction for Volly Network Streaming (PCM16 + Opus).
 *
 * Frame geometry: 16 kHz mono, 20 ms frames (320 samples):
 *  - VWP_CODEC_PCM16: lossless 16-bit LE PCM (640 bytes/frame = 32 KB/s, 0.00 ms CPU)
 *  - VWP_CODEC_OPUS : libopus VOIP 24 kbps VBR (~40-65 bytes/frame, <0.1 ms CPU, in-band FEC)
 */
#ifndef VOLLY_CORE_CODEC_H
#define VOLLY_CORE_CODEC_H

#include "volly_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_NET_SAMPLE_RATE 16000
#define VOLLY_NET_FRAME_SAMPLES 320 /* 20 ms at 16 kHz */
#define VOLLY_NET_MAX_PACKET_BYTES 1280

typedef struct VollyAudioEncoder VollyAudioEncoder;
typedef struct VollyAudioDecoder VollyAudioDecoder;

/* Returns true when compiled with libopus support (VOLLY_HAS_OPUS=1). */
bool volly_codec_has_opus(void);

/* Resolve VollyNetCodec ("auto" | "pcm16" | "opus") + target host + server caps -> concrete VwpCodecId.
 * "auto" picks PCM16 on loopback / RFC1918 LAN for zero-loss, and Opus over WAN/Tailscale/5G!
 */
VwpCodecId volly_codec_negotiate(VollyNetCodec pref, const char *host, uint8_t server_caps);

/* Create/destroy encoder (16 kHz mono). Returns NULL on unsupported codec or error. */
VollyAudioEncoder *volly_audio_enc_create(VwpCodecId codec, int sample_rate);
void               volly_audio_enc_destroy(VollyAudioEncoder *enc);

/* Encode `n_samples` (must be 320 for Opus, any <=640 for PCM16) of [-1, 1] float PCM.
 * Returns encoded byte length (>0) or -1 on error.
 */
int volly_audio_enc_frame(
    VollyAudioEncoder *enc,
    const float       *pcm,
    size_t             n_samples,
    uint8_t           *out,
    size_t             out_cap
);

/* Create/destroy decoder (16 kHz mono). */
VollyAudioDecoder *volly_audio_dec_create(VwpCodecId codec, int sample_rate);
void               volly_audio_dec_destroy(VollyAudioDecoder *dec);

/* Decode one packet into [-1, 1] float PCM. Returns decoded sample count (>0) or -1 on error. */
int volly_audio_dec_frame(
    VollyAudioDecoder *dec,
    const uint8_t     *in,
    size_t             in_len,
    float             *out_pcm,
    size_t             out_cap_samples
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_CODEC_H */
