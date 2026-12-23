/* No-op tactile sound backend (used for minimal/headless builds & unit tests). */
#include "core/volly_sound.h"

static bool none_play_pcm(const float *samples, size_t n_samples, int sample_rate) {
    (void)samples; (void)n_samples; (void)sample_rate;
    return false;
}

static const VollySoundBackend kNoneSoundBackend = {
    .name     = "none",
    .play_pcm = none_play_pcm,
};

const VollySoundBackend *volly_sound_backend(void) {
    return &kNoneSoundBackend;
}
