/* No-op audio playback backend (used for minimal/headless builds & unit tests). */
#include "core/rosie_sound.h"

static bool none_play_pcm(const float *samples, size_t n_samples, int sample_rate) {
    (void)samples; (void)n_samples; (void)sample_rate;
    return false;
}

static bool none_play_pcm_blocking(const float *samples, size_t n_samples, int sample_rate,
                                   const atomic_bool *cancel) {
    (void)samples; (void)n_samples; (void)sample_rate; (void)cancel;
    return false;
}

static const RosieSoundBackend kNoneSoundBackend = {
    .name              = "none",
    .play_pcm          = none_play_pcm,
    .play_pcm_blocking = none_play_pcm_blocking,
};

const RosieSoundBackend *rosie_sound_backend(void) {
    return &kNoneSoundBackend;
}
