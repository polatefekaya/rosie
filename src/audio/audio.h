/* Pluggable microphone capture interface (compile-time selectable via AUDIO_BACKEND).
 *
 * Captures 16 kHz mono 32-bit float PCM — the exact native format expected by Whisper —
 * only while recording is active (0.0% idle CPU and mic closed when hidden).
 */
#ifndef VOXGLOW_AUDIO_H
#define VOXGLOW_AUDIO_H

#include <stddef.h>

#define VOX_AUDIO_SAMPLE_RATE 16000

/* Opaque handle representing an active capture stream. */
typedef struct VoxAudioStream VoxAudioStream;

/* Callback invoked from the audio capture thread with fresh mono float samples [-1.0, 1.0]. */
typedef void (*VoxAudioSampleCb)(const float *samples, size_t count, void *userdata);

typedef struct {
    const char *name;

    /* Start capturing 16 kHz mono float audio from the default mic. Returns NULL on error. */
    VoxAudioStream *(*start)(VoxAudioSampleCb cb, void *userdata);

    /* Stop capturing and free all stream resources (safe to pass NULL). */
    void (*stop)(VoxAudioStream *stream);
} VoxAudioBackend;

/* Provided by src/audio/audio_<AUDIO_BACKEND>.c selected in build.conf. */
const VoxAudioBackend *vox_audio_backend(void);

#endif /* VOXGLOW_AUDIO_H */
