/* Pure C17 Platform-Agnostic System-Audio Loopback Vtable (Dependency Inversion).
 *
 * Captures desktop/system playback audio (Zoom, Meet, Discord, YouTube, lectures) at 16 kHz
 * mono F32 without joining calls as a bot or installing virtual audio cables.
 * Each platform provides a thin backend:
 *   - Linux PipeWire : src/audio/loopback_pipewire.c (PW_KEY_STREAM_CAPTURE_SINK="true")
 *   - Windows WASAPI : future src/win32/win_loopback.c (AUDCLNT_STREAMFLAGS_LOOPBACK)
 *   - Minimal / None : src/audio/loopback_none.c
 */
#ifndef ROSIE_CORE_LOOPBACK_H
#define ROSIE_CORE_LOOPBACK_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_LOOPBACK_SAMPLE_RATE 16000
#define ROSIE_LOOPBACK_HIFI_RATE   48000
#define ROSIE_LOOPBACK_HIFI_CH     2

typedef struct RosieLoopbackStream RosieLoopbackStream;

/* Called from audio capture thread with 16 kHz mono F32 samples in [-1, 1]. */
typedef void (*RosieLoopbackSampleCb)(
    const float *samples,
    size_t       n_samples,
    void        *userdata
);

/* Called from audio capture thread with interleaved Hi-Fi F32 frames (e.g. 48 kHz stereo). */
typedef void (*RosieLoopbackHiFiCb)(
    const float *interleaved_pcm,
    size_t       n_frames,
    int          sample_rate,
    int          channels,
    void        *userdata
);

typedef struct {
    const char *name;
    /* Start capturing default system output sink monitor (16 kHz mono for Meeting ASR). */
    RosieLoopbackStream *(*start)(RosieLoopbackSampleCb cb, void *userdata);
    /* Stop and release loopback stream (safe to call with NULL). */
    void (*stop)(RosieLoopbackStream *stream);
    /* Optional non-blocking call detector: returns true if an active call app (Zoom/Meet/
     * Discord/Teams/Slack/Jitsi) is currently holding audio, writing display name to `app_out`.
     */
    bool (*detect_active_call)(char *app_out, size_t app_cap);
    /* Optional Hi-Fi 48 kHz stereo low-latency capture (10 ms quantum) for live desktop audio. */
    RosieLoopbackStream *(*start_hifi)(RosieLoopbackHiFiCb cb, void *userdata);
} RosieLoopbackBackend;

/* Provided by whichever loopback backend is linked in for the target platform. */
const RosieLoopbackBackend *rosie_loopback_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_LOOPBACK_H */
