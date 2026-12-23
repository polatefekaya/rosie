/* Pure C17 Platform-Agnostic Tactile Sound Playback Vtable (Dependency Inversion Principle).
 *
 * Core code synthesizes short (< 70 ms) PCM foley buffers via volly_synth.h and dispatches
 * playback through this tiny 1-method vtable. Each platform supplies its own implementation:
 *   - Linux   : src/audio/sound_pipewire.c (native libpipewire-0.3 fire-and-forget stream)
 *   - Minimal : src/audio/sound_none.c (no-op when AUDIO_BACKEND=none)
 *   - Windows : future src/win32/win_sound.c (WASAPI / waveOut)
 *   - macOS   : future AudioUnit / AVAudioEngine
 */
#ifndef VOLLY_CORE_SOUND_H
#define VOLLY_CORE_SOUND_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;
    /* Asynchronously play mono float32 PCM (`samples` in [-1..1]) at `sample_rate` Hz.
     * Must copy `samples` if playing asynchronously and return immediately without blocking HUD!
     */
    bool (*play_pcm)(const float *samples, size_t n_samples, int sample_rate);
} VollySoundBackend;

/* Provided by whichever sound backend is linked in for the target platform. */
const VollySoundBackend *volly_sound_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_SOUND_H */
