/* No-op System-Audio Loopback Backend (used when AUDIO_BACKEND=none, in tests, and Win32 placeholder). */
#include "core/rosie_loopback.h"

static RosieLoopbackStream *none_start(RosieLoopbackSampleCb cb, void *userdata) {
    (void)cb;
    (void)userdata;
    return NULL;
}

static void none_stop(RosieLoopbackStream *s) {
    (void)s;
}

static bool none_detect_call(char *app_out, size_t app_cap) {
    if (app_out && app_cap > 0) app_out[0] = '\0';
    return false;
}

static const RosieLoopbackBackend kNoneLoopback = {
    .name               = "none",
    .start              = none_start,
    .stop               = none_stop,
    .detect_active_call = none_detect_call,
    .start_hifi         = NULL,
};

const RosieLoopbackBackend *rosie_loopback_backend(void) {
    return &kNoneLoopback;
}
