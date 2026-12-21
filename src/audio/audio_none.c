/* No-op audio capture backend (selected when AUDIO_BACKEND=none in build.conf). */
#include "audio.h"

static VoxAudioStream *none_start(VoxAudioSampleCb cb, void *userdata) {
    (void)cb;
    (void)userdata;
    return NULL;
}

static void none_stop(VoxAudioStream *stream) {
    (void)stream;
}

static const VoxAudioBackend kNoneAudioBackend = {
    .name  = "none",
    .start = none_start,
    .stop  = none_stop,
};

const VoxAudioBackend *vox_audio_backend(void) {
    return &kNoneAudioBackend;
}
