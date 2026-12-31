/* Zero-dependency Virtual Microphone stub (`src/audio/vmic_none.c`). */
#include "core/rosie_mic_bridge.h"

static bool none_vmic_open(void *ctx, int rate, int ch, const char *label) {
    (void)ctx; (void)rate; (void)ch; (void)label;
    return false;
}
static bool none_vmic_write(void *ctx, const float *s, size_t n) {
    (void)ctx; (void)s; (void)n;
    return false;
}
static void none_vmic_close(void *ctx) {
    (void)ctx;
}

static const RosieVirtualMicBackend k_none_vmic = {
    .name          = "none",
    .open          = none_vmic_open,
    .write_pcm_f32 = none_vmic_write,
    .close         = none_vmic_close,
    .ctx           = NULL,
};

const RosieVirtualMicBackend *rosie_virtual_mic_backend(void) {
    return &k_none_vmic;
}
