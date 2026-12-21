/* Voxtype ASR backend (selected when ASR_BACKEND=voxtype in build.conf). */
#include "asr.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

VoxAsrState vox_asr_parse_state(const char *s) {
    if (!s) return VOX_ASR_IDLE;
    if (g_ascii_strcasecmp(s, "recording") == 0)    return VOX_ASR_RECORDING;
    if (g_ascii_strcasecmp(s, "transcribing") == 0) return VOX_ASR_TRANSCRIBING;
    if (g_ascii_strcasecmp(s, "stopped") == 0)      return VOX_ASR_STOPPED;
    return VOX_ASR_IDLE;
}

static bool run_voxtype_cmd(const char *arg1, const char *arg2) {
    const char *argv[] = {"voxtype", arg1, arg2, NULL};
    int exit_status = 0;
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, NULL, NULL, &exit_status, NULL)) {
        return false;
    }
    return exit_status == 0;
}

static VoxAsrState voxtype_get_state(const VoxPaths *paths) {
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool voxtype_start(void)  { return run_voxtype_cmd("record", "start"); }
static bool voxtype_stop(void)   { return run_voxtype_cmd("record", "stop"); }
static bool voxtype_toggle(void) { return run_voxtype_cmd("record", "toggle"); }
static bool voxtype_cancel(void) { return run_voxtype_cmd("record", "cancel"); }

static int voxtype_max_duration(void) {
    g_autofree char *path = g_build_filename(g_get_user_config_dir(), "voxtype", "config.toml", NULL);
    g_autofree char *raw = NULL;
    if (!g_file_get_contents(path, &raw, NULL, NULL)) return 180;

    g_auto(GStrv) lines = g_strsplit(raw, "\n", -1);
    for (size_t i = 0; lines && lines[i]; i++) {
        char *l = g_strstrip(lines[i]);
        if (g_str_has_prefix(l, "max_duration_secs")) {
            char *eq = strchr(l, '=');
            if (eq) {
                int v = (int)strtol(eq + 1, NULL, 10);
                if (v > 0) return v;
            }
        }
    }
    return 180;
}

static bool voxtype_check_health(char *detail_out, size_t detail_cap) {
    g_autofree char *bin = g_find_program_in_path("voxtype");
    if (!bin) {
        snprintf(detail_out, detail_cap, "voxtype binary not found on PATH");
        return false;
    }
    g_autofree char *stdout_str = NULL;
    int status = 0;
    const char *argv[] = {"voxtype", "status", "--format", "json", NULL};
    if (!g_spawn_sync(NULL, (char **)argv, NULL,
                      G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL,
                      NULL, NULL, &stdout_str, NULL, &status, NULL) || status != 0) {
        snprintf(detail_out, detail_cap, "voxtype installed (%s), daemon not responding", bin);
        return false;
    }
    snprintf(detail_out, detail_cap, "voxtype daemon reachable (%s)", bin);
    return true;
}

static const VoxAsrBackend kVoxtypeBackend = {
    .name              = "voxtype",
    .get_state         = voxtype_get_state,
    .start_recording   = voxtype_start,
    .stop_recording    = voxtype_stop,
    .toggle_recording  = voxtype_toggle,
    .cancel_recording  = voxtype_cancel,
    .max_duration_secs = voxtype_max_duration,
    .check_health      = voxtype_check_health,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kVoxtypeBackend;
}
