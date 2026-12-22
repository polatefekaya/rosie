/* Native Windows WASAPI 16 kHz mono F32 microphone capture & device enumeration (zero external deps). */
#ifndef VOLLY_WIN_AUDIO_H
#define VOLLY_WIN_AUDIO_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_WIN_SAMPLE_RATE 16000
#define VOLLY_WIN_MAX_MICS    16

typedef struct VollyWinAudio VollyWinAudio;

/* Invoked on the WASAPI capture thread with resampled 16 kHz mono F32 PCM samples. */
typedef void (*VollyWinAudioCb)(const float *samples, size_t count, void *userdata);

typedef struct {
    char name[128]; /* Friendly UTF-8 device name (e.g. "HyperX QuadCast S") */
} VollyWinMicInfo;

/* Enumerate active Windows microphone capture devices. Returns count written (<= max_out). */
size_t volly_win_audio_list_devices(VollyWinMicInfo *out, size_t max_out);

/* Start capturing from `device_name` (UTF-8 exact/substring match; NULL/"" = Windows default mic). */
VollyWinAudio *volly_win_audio_start(const char *device_name, VollyWinAudioCb cb, void *userdata);

/* Stop capture and join the WASAPI worker thread cleanly. */
void volly_win_audio_stop(VollyWinAudio *aud);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_AUDIO_H */
