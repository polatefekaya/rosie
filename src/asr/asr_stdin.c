/* Generic state-file ASR backend (selected when ASR_BACKEND=stdin in build.conf).
 *
 * Allows any custom speech-to-text script or external daemon to drive the volly HUD
 * simply by writing "recording", "transcribing", or "idle" to $XDG_RUNTIME_DIR/voxtype/state
 * without installing Voxtype at all.
 */
#include "asr.h"

#include <glib.h>
#include <stdio.h>

VoxAsrState vox_asr_parse_state(const char *s) {
    if (!s) return VOX_ASR_IDLE;
    if (g_ascii_strcasecmp(s, "recording") == 0)    return VOX_ASR_RECORDING;
    if (g_ascii_strcasecmp(s, "transcribing") == 0) return VOX_ASR_TRANSCRIBING;
    if (g_ascii_strcasecmp(s, "stopped") == 0)      return VOX_ASR_STOPPED;
    return VOX_ASR_IDLE;
}

static VoxAsrState stdin_get_state(const VoxPaths *paths) {
    g_autofree char *raw = vox_read_trimmed(paths->state_file);
    return vox_asr_parse_state(raw);
}

static bool write_state(const char *value) {
    VoxPaths p = {0};
    vox_paths_init(&p);
    bool ok = vox_write_atomic(p.state_file, value);
    vox_paths_clear(&p);
    return ok;
}

static bool stdin_start(void)  { return write_state("recording"); }
static bool stdin_stop(void)   { return write_state("transcribing"); }
static bool stdin_cancel(void) { return write_state("idle"); }

static bool stdin_toggle(void) {
    VoxPaths p = {0};
    vox_paths_init(&p);
    VoxAsrState st = stdin_get_state(&p);
    vox_paths_clear(&p);
    return (st == VOX_ASR_RECORDING) ? stdin_stop() : stdin_start();
}

static int stdin_max_duration(void) { return 180; }

static bool stdin_check_health(char *detail_out, size_t detail_cap) {
    snprintf(detail_out, detail_cap, "generic state-file ASR backend active (zero external daemon required)");
    return true;
}

static const VoxAsrBackend kStdinBackend = {
    .name              = "stdin",
    .get_state         = stdin_get_state,
    .start_recording   = stdin_start,
    .stop_recording    = stdin_stop,
    .toggle_recording  = stdin_toggle,
    .cancel_recording  = stdin_cancel,
    .max_duration_secs = stdin_max_duration,
    .set_language      = NULL,
    .check_health      = stdin_check_health,
    .daemon_start      = NULL,
    .daemon_reload     = NULL,
    .daemon_stop       = NULL,
};

const VoxAsrBackend *vox_asr_backend(void) {
    return &kStdinBackend;
}
