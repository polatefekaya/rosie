/* Pure C17 Audio Codec Engine: built-in 16-bit LE PCM + optional libopus VOIP. */
#include "volly_codec.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef VOLLY_HAS_OPUS
#include <opus.h>
#endif

struct VollyAudioEncoder {
    VwpCodecId codec;
    int        sample_rate;
#ifdef VOLLY_HAS_OPUS
    OpusEncoder *opus;
#endif
};

struct VollyAudioDecoder {
    VwpCodecId codec;
    int        sample_rate;
#ifdef VOLLY_HAS_OPUS
    OpusDecoder *opus;
#endif
};

bool volly_codec_has_opus(void) {
#ifdef VOLLY_HAS_OPUS
    return true;
#else
    return false;
#endif
}

static bool host_is_lan_or_local(const char *host) {
    if (!host || !*host) return true;
    if (volly_str_ieq(host, "localhost") || volly_str_eq(host, "::1") ||
        volly_str_starts_with(host, "127.") ||
        volly_str_starts_with(host, "192.168.") ||
        volly_str_starts_with(host, "10.")) {
        return true;
    }
    /* RFC1918 172.16.0.0 - 172.31.255.255 */
    if (volly_str_starts_with(host, "172.")) {
        int second = (int)strtol(host + 4, NULL, 10);
        if (second >= 16 && second <= 31) return true;
    }
    return false;
}

VwpCodecId volly_codec_negotiate(VollyNetCodec pref, const char *host, uint8_t server_caps) {
    bool opus_ok = volly_codec_has_opus() && ((server_caps & VWP_CAP_OPUS) != 0);
    if (pref == VOLLY_NET_CODEC_PCM16) return VWP_CODEC_PCM16;
    if (pref == VOLLY_NET_CODEC_OPUS)  return opus_ok ? VWP_CODEC_OPUS : VWP_CODEC_PCM16;
    /* AUTO: lossless PCM16 on LAN/loopback, bandwidth-sipping Opus over WAN/Tailscale/5G */
    if (host_is_lan_or_local(host)) return VWP_CODEC_PCM16;
    return opus_ok ? VWP_CODEC_OPUS : VWP_CODEC_PCM16;
}

VollyAudioEncoder *volly_audio_enc_create(VwpCodecId codec, int sample_rate) {
    if (sample_rate <= 0) sample_rate = VOLLY_NET_SAMPLE_RATE;
    VollyAudioEncoder *enc = (VollyAudioEncoder *)calloc(1, sizeof(VollyAudioEncoder));
    if (!enc) return NULL;
    enc->codec       = codec;
    enc->sample_rate = sample_rate;

    if (codec == VWP_CODEC_OPUS) {
#ifdef VOLLY_HAS_OPUS
        int err = 0;
        enc->opus = opus_encoder_create(sample_rate, 1, OPUS_APPLICATION_VOIP, &err);
        if (!enc->opus || err != OPUS_OK) {
            free(enc);
            return NULL;
        }
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_BITRATE(24000));
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_VBR(1));
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_COMPLEXITY(5));
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_INBAND_FEC(1));
        (void)opus_encoder_ctl(enc->opus, OPUS_SET_PACKET_LOSS_PERC(2));
        return enc;
#else
        free(enc);
        return NULL;
#endif
    }
    if (codec == VWP_CODEC_PCM16) return enc;
    free(enc);
    return NULL;
}

void volly_audio_enc_destroy(VollyAudioEncoder *enc) {
    if (!enc) return;
#ifdef VOLLY_HAS_OPUS
    if (enc->opus) opus_encoder_destroy(enc->opus);
#endif
    free(enc);
}

int volly_audio_enc_frame(
    VollyAudioEncoder *enc,
    const float       *pcm,
    size_t             n_samples,
    uint8_t           *out,
    size_t             out_cap
) {
    if (!enc || !pcm || !out || n_samples == 0) return -1;

    if (enc->codec == VWP_CODEC_PCM16) {
        size_t need = n_samples * 2u;
        if (out_cap < need) return -1;
        for (size_t i = 0; i < n_samples; i++) {
            float s = pcm[i];
            if (s > 1.0f) s = 1.0f;
            else if (s < -1.0f) s = -1.0f;
            int32_t v = (int32_t)lrintf(s * 32767.0f);
            if (v > 32767) v = 32767;
            else if (v < -32768) v = -32768;
            uint16_t u = (uint16_t)(int16_t)v;
            out[i * 2u]      = (uint8_t)(u & 0xFFu);
            out[i * 2u + 1u] = (uint8_t)((u >> 8) & 0xFFu);
        }
        return (int)need;
    }

#ifdef VOLLY_HAS_OPUS
    if (enc->codec == VWP_CODEC_OPUS && enc->opus) {
        opus_int32 n = opus_encode_float(enc->opus, pcm, (int)n_samples, out, (opus_int32)out_cap);
        return (n > 0) ? (int)n : -1;
    }
#endif
    return -1;
}

VollyAudioDecoder *volly_audio_dec_create(VwpCodecId codec, int sample_rate) {
    if (sample_rate <= 0) sample_rate = VOLLY_NET_SAMPLE_RATE;
    VollyAudioDecoder *dec = (VollyAudioDecoder *)calloc(1, sizeof(VollyAudioDecoder));
    if (!dec) return NULL;
    dec->codec       = codec;
    dec->sample_rate = sample_rate;

    if (codec == VWP_CODEC_OPUS) {
#ifdef VOLLY_HAS_OPUS
        int err = 0;
        dec->opus = opus_decoder_create(sample_rate, 1, &err);
        if (!dec->opus || err != OPUS_OK) {
            free(dec);
            return NULL;
        }
        return dec;
#else
        free(dec);
        return NULL;
#endif
    }
    if (codec == VWP_CODEC_PCM16) return dec;
    free(dec);
    return NULL;
}

void volly_audio_dec_destroy(VollyAudioDecoder *dec) {
    if (!dec) return;
#ifdef VOLLY_HAS_OPUS
    if (dec->opus) opus_decoder_destroy(dec->opus);
#endif
    free(dec);
}

int volly_audio_dec_frame(
    VollyAudioDecoder *dec,
    const uint8_t     *in,
    size_t             in_len,
    float             *out_pcm,
    size_t             out_cap_samples
) {
    if (!dec || !in || !out_pcm || in_len == 0) return -1;

    if (dec->codec == VWP_CODEC_PCM16) {
        if ((in_len & 1u) != 0) return -1;
        size_t n = in_len / 2u;
        if (out_cap_samples < n) return -1;
        for (size_t i = 0; i < n; i++) {
            uint16_t u = (uint16_t)in[i * 2u] | ((uint16_t)in[i * 2u + 1u] << 8);
            int16_t  s = (int16_t)u;
            out_pcm[i] = (float)s / 32768.0f;
        }
        return (int)n;
    }

#ifdef VOLLY_HAS_OPUS
    if (dec->codec == VWP_CODEC_OPUS && dec->opus) {
        int n = opus_decode_float(dec->opus, in, (opus_int32)in_len, out_pcm, (int)out_cap_samples, 0);
        return (n > 0) ? n : -1;
    }
#endif
    return -1;
}
