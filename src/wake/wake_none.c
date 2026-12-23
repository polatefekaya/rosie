/* No-op wake-word backend (selected when WAKE_BACKEND=none in build.conf). */
#include "wake.h"

#include <glib.h>
#include <stdio.h>

char *vox_wake_models_dir(void) {
    return g_build_filename(g_get_user_data_dir(), "rosie", "wake", NULL);
}

static VoxWakeEngine *none_create(void) { return NULL; }

static bool none_start(VoxWakeEngine *e, const VoxConfig *cfg, VoxWakeTriggerCb cb, void *userdata) {
    (void)e;
    (void)cfg;
    (void)cb;
    (void)userdata;
    return false;
}

static void none_stop(VoxWakeEngine *e)    { (void)e; }
static void none_destroy(VoxWakeEngine *e) { (void)e; }

static bool none_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (cfg && cfg->wake_enabled) {
        snprintf(detail_out, detail_cap,
                 "enabled in config, but compiled with WAKE_BACKEND=none (install onnxruntime-cpu & rebuild with WAKE_BACKEND=openwakeword)");
        return false;
    }
    snprintf(detail_out, detail_cap, "disabled (compiled with WAKE_BACKEND=none — 0.00%% idle CPU)");
    return true;
}

static const VoxWakeBackend kNoneWake = {
    .name         = "none",
    .create       = none_create,
    .start        = none_start,
    .stop         = none_stop,
    .destroy      = none_destroy,
    .check_health = none_check_health,
};

const VoxWakeBackend *vox_wake_backend(void) {
    return &kNoneWake;
}
