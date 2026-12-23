/* Native Windows WASAPI 16 kHz mono F32 microphone capture & device enumeration (zero external deps). */
#ifndef ROSIE_WIN_AUDIO_H
#define ROSIE_WIN_AUDIO_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_WIN_SAMPLE_RATE 16000
#define ROSIE_WIN_MAX_MICS    16

typedef struct RosieWinAudio RosieWinAudio;

/* Invoked on the WASAPI capture thread with resampled 16 kHz mono F32 PCM samples. */
typedef void (*RosieWinAudioCb)(const float *samples, size_t count, void *userdata);

typedef struct {
    char name[128]; /* Friendly UTF-8 device name (e.g. "HyperX QuadCast S") */
} RosieWinMicInfo;

/* Enumerate active Windows microphone capture devices. Returns count written (<= max_out). */
size_t rosie_win_audio_list_devices(RosieWinMicInfo *out, size_t max_out);

/* Start capturing from `device_name` (UTF-8 exact/substring match; NULL/"" = Windows default mic). */
RosieWinAudio *rosie_win_audio_start(const char *device_name, RosieWinAudioCb cb, void *userdata);

/* Stop capture and join the WASAPI worker thread cleanly. */
void rosie_win_audio_stop(RosieWinAudio *aud);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_AUDIO_H */
