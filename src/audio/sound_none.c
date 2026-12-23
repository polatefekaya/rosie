/* No-op tactile sound backend (used for minimal/headless builds & unit tests). */
#include "core/rosie_sound.h"

static bool none_play_pcm(const float *samples, size_t n_samples, int sample_rate) {
    (void)samples; (void)n_samples; (void)sample_rate;
    return false;
}

static const RosieSoundBackend kNoneSoundBackend = {
    .name     = "none",
    .play_pcm = none_play_pcm,
};

const RosieSoundBackend *rosie_sound_backend(void) {
    return &kNoneSoundBackend;
}
