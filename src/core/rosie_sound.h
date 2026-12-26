/* Pure C17 Platform-Agnostic Audio Playback Vtable (Tactile SFX + Local Neural TTS).
 *
 * Core code synthesizes short PCM foley buffers (rosie_synth.h) or neural speech PCM
 * (rosie_tts.h) and dispatches playback through this narrow vtable:
 *   - Linux   : src/audio/sound_pipewire.c (native libpipewire-0.3 stream)
 *   - Minimal : src/audio/sound_none.c (no-op when AUDIO_BACKEND=none)
 *   - Windows : future src/win32/win_sound.c (WASAPI / waveOut)
 */
#ifndef ROSIE_CORE_SOUND_H
#define ROSIE_CORE_SOUND_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieSoundStream RosieSoundStream;

typedef struct {
    const char *name;
    /* Asynchronously play mono float32 PCM (`samples` in [-1..1]) at `sample_rate` Hz.
     * Copies `samples` and returns immediately without blocking HUD. */
    bool (*play_pcm)(const float *samples, size_t n_samples, int sample_rate);
    /* Synchronously play mono float32 PCM (used on TTS worker thread for exact end-of-speech
     * timing & <20 ms barge-in cancellation when `*cancel` turns true). Optional (NULL-safe). */
    bool (*play_pcm_blocking)(const float *samples, size_t n_samples, int sample_rate,
                              const atomic_bool *cancel);
    /* Optional gapless continuous PCM stream for zero-gap multi-sentence TTS playback.
     * When NULL, `RosieTts` automatically falls back to `play_pcm_blocking`. */
    RosieSoundStream *(*stream_open)(int sample_rate, const atomic_bool *cancel);
    bool              (*stream_write)(RosieSoundStream *st, const float *samples, size_t n_samples);
    bool              (*stream_close)(RosieSoundStream *st, bool drain);
} RosieSoundBackend;

/* Provided by whichever sound backend is linked in for the target platform. */
const RosieSoundBackend *rosie_sound_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SOUND_H */
