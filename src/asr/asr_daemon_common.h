/* Shared header-only DRY helpers for native Linux ASR daemons (`asr_gemma4.c` & `asr_builtin.c`).
 *
 * Eliminates duplicate control-socket IPC, state serialization, PCM level metering,
 * growable PCM buffering, Auto-Hush / incognito checks, and safe `vox_config_clone()` snapshots.
 */
#ifndef ROSIE_ASR_DAEMON_COMMON_H
#define ROSIE_ASR_DAEMON_COMMON_H

#include "asr.h"
#include "audio/audio.h"
#include "compositor/compositor.h"
#include "config.h"
#include "core/rosie_privacy.h"
#include "state.h"

#include <errno.h>
#include <glib.h>
#include <glib/gstdio.h>
#include <math.h>
#include <poll.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

static inline VoxAsrState vox_asr_common_parse_state(const char *s) {
    if (!s) return VOX_ASR_IDLE;
    if (g_ascii_strcasecmp(s, "recording") == 0)    return VOX_ASR_RECORDING;
    if (g_ascii_strcasecmp(s, "transcribing") == 0) return VOX_ASR_TRANSCRIBING;
    if (g_ascii_strcasecmp(s, "stopped") == 0)      return VOX_ASR_STOPPED;
    return VOX_ASR_IDLE;
}

static inline const char *vox_asr_common_state_to_str(VoxAsrState st) {
    switch (st) {
        case VOX_ASR_RECORDING:    return "recording";
        case VOX_ASR_TRANSCRIBING: return "transcribing";
        case VOX_ASR_STOPPED:      return "stopped";
        case VOX_ASR_IDLE:
        default:                   return "idle";
    }
}

/* Safe deep-copy config snapshot via vox_config_clone() (immune to hot-reload UAF). */
static inline void vox_asr_common_clone_config(VoxConfig *dst, const VoxConfig *src) {
    if (!dst) return;
    if (src) {
        vox_config_clone(dst, src);
        return;
    }
    vox_config_clear(dst);
    g_autofree char *cfg_path = vox_config_default_path();
    vox_config_load(dst, cfg_path, NULL, NULL);
}

/* Compute min, max, RMS, and dBFS for an audio callback block. */
static inline void vox_asr_common_pcm_levels(
    const float *samples,
    size_t       count,
    float       *lo_out,
    float       *hi_out,
    float       *rms_out,
    float       *db_out
) {
    float lo = 0.0f, hi = 0.0f;
    double sum_sq = 0.0;
    for (size_t i = 0u; i < count; i++) {
        float s = samples[i];
        if (s < lo) lo = s;
        if (s > hi) hi = s;
        sum_sq += (double)s * (double)s;
    }
    float rms = (count > 0u) ? (float)sqrt(sum_sq / (double)count) : 0.0f;
    float db  = (rms > 1e-6f) ? (float)(20.0 * log10((double)rms)) : -90.0f;
    if (lo_out)  *lo_out  = lo;
    if (hi_out)  *hi_out  = hi;
    if (rms_out) *rms_out = rms;
    if (db_out)  *db_out  = db;
}

static inline void vox_asr_common_store_level_bits(
    atomic_int *lo_bits,
    atomic_int *hi_bits,
    atomic_int *db_bits,
    float       lo,
    float       hi,
    float       db
) {
    int lo_b = 0, hi_b = 0, db_b = 0;
    memcpy(&lo_b, &lo, sizeof(float));
    memcpy(&hi_b, &hi, sizeof(float));
    memcpy(&db_b, &db, sizeof(float));
    atomic_store(lo_bits, lo_b);
    atomic_store(hi_bits, hi_b);
    atomic_store(db_bits, db_b);
}

static inline void vox_asr_common_load_level_bits(
    const atomic_int *lo_bits,
    const atomic_int *hi_bits,
    const atomic_int *db_bits,
    float            *lo_out,
    float            *hi_out,
    float            *db_out
) {
    int lo_b = atomic_load((atomic_int *)lo_bits);
    int hi_b = atomic_load((atomic_int *)hi_bits);
    int db_b = atomic_load((atomic_int *)db_bits);
    float lo = 0.0f, hi = 0.0f, db = -90.0f;
    memcpy(&lo, &lo_b, sizeof(float));
    memcpy(&hi, &hi_b, sizeof(float));
    memcpy(&db, &db_b, sizeof(float));
    if (lo_out) *lo_out = lo;
    if (hi_out) *hi_out = hi;
    if (db_out) *db_out = db;
}

/* Append PCM samples into a growable session buffer capped at `max_samples`. */
static inline void vox_asr_common_append_pcm(
    float      **pcm,
    size_t      *pcm_len,
    size_t      *pcm_cap,
    size_t       max_samples,
    size_t       init_secs,
    const float *samples,
    size_t       count
) {
    size_t avail = (*pcm_len < max_samples) ? (max_samples - *pcm_len) : 0u;
    size_t take  = MIN(count, avail);
    if (take == 0u) return;
    if (*pcm_len + take > *pcm_cap) {
        size_t new_cap = *pcm_cap ? (*pcm_cap * 2u) : ((size_t)VOX_AUDIO_SAMPLE_RATE * init_secs);
        while (new_cap < *pcm_len + take) new_cap *= 2u;
        if (new_cap > max_samples) new_cap = max_samples;
        *pcm     = g_renew(float, *pcm, new_cap);
        *pcm_cap = new_cap;
    }
    memcpy(*pcm + *pcm_len, samples, take * sizeof(float));
    *pcm_len += take;
}

/* Check whether incognito mode is currently active via environment or runtime flag file. */
static inline bool vox_asr_common_is_incognito(const VoxPaths *paths) {
    const char *env = g_getenv("ROSIE_INCOGNITO");
    if (env && strcmp(env, "1") == 0) return true;
    if (paths && paths->dir) {
        g_autofree char *flag = g_build_filename(paths->dir, "incognito", NULL);
        if (g_file_test(flag, G_FILE_TEST_EXISTS)) return true;
    }
    return false;
}

/* Query active compositor window and check Auto-Hush sensitivity. */
static inline bool vox_asr_common_check_auto_hush(char *reason_out, size_t reason_cap) {
    VoxWindowContext hctx = {0};
    vox_compositor_query_active(&hctx);
    bool hushed = rosie_privacy_is_sensitive_window(hctx.app_class, hctx.title, reason_out, reason_cap);
    vox_compositor_clear(&hctx);
    return hushed;
}

/* Clean up ephemeral session files (including edit_selection on cancel/hush). */
static inline void vox_asr_common_unlink_ephemeral(const VoxPaths *paths, bool include_edit_selection) {
    if (!paths) return;
    if (paths->live_preview)      g_unlink(paths->live_preview);
    if (paths->live_preview_json) g_unlink(paths->live_preview_json);
    if (paths->stream_text)       g_unlink(paths->stream_text);
    if (paths->auto_submit)       g_unlink(paths->auto_submit);
    if (include_edit_selection && paths->edit_selection) {
        g_unlink(paths->edit_selection);
    }
}

/* Open a private 0600 non-blocking AF_UNIX control socket attached to the GLib main loop. */
static inline void vox_asr_common_open_ctl_socket(
    const char  *sock_path,
    GIOFunc      accept_cb,
    gpointer     userdata,
    int         *fd_out,
    GIOChannel **chan_out,
    guint       *watch_out
) {
    *fd_out    = -1;
    *chan_out  = NULL;
    *watch_out = 0u;
    if (!sock_path || !*sock_path) return;

    g_unlink(sock_path);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) return;

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, sock_path, sizeof(addr.sun_path));
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0 && listen(fd, 16) == 0) {
        chmod(sock_path, 0600);
        *fd_out    = fd;
        *chan_out  = g_io_channel_unix_new(fd);
        g_io_channel_set_close_on_unref(*chan_out, TRUE);
        *watch_out = g_io_add_watch(*chan_out, G_IO_IN, accept_cb, userdata);
    } else {
        close(fd);
    }
}

static inline void vox_asr_common_close_ctl_socket(
    const char  *sock_path,
    GIOChannel **chan,
    guint       *watch_id
) {
    if (watch_id && *watch_id) {
        g_source_remove(*watch_id);
        *watch_id = 0u;
    }
    if (chan && *chan) {
        g_io_channel_shutdown(*chan, FALSE, NULL);
        g_io_channel_unref(*chan);
        *chan = NULL;
    }
    if (sock_path) g_unlink(sock_path);
}

typedef struct {
    void (*on_start)(void *ctx);
    void (*on_stop)(void *ctx);
    void (*on_toggle)(void *ctx);
    void (*on_cancel)(void *ctx);
} VoxAsrCtlOps;

static inline void vox_asr_common_accept_ctl(int srv_fd, const VoxAsrCtlOps *ops, void *ctx) {
    if (srv_fd < 0 || !ops) return;
    for (;;) {
        int cfd = accept4(srv_fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            break;
        }
        struct pollfd pfd = { .fd = cfd, .events = POLLIN };
        int pr = poll(&pfd, 1, 150);
        if (pr > 0 && (pfd.revents & POLLIN)) {
            char buf[64] = {0};
            ssize_t n = read(cfd, buf, sizeof(buf) - 1u);
            if (n > 0) {
                g_strstrip(buf);
                if (g_strcmp0(buf, "start") == 0 && ops->on_start)         ops->on_start(ctx);
                else if (g_strcmp0(buf, "stop") == 0 && ops->on_stop)      ops->on_stop(ctx);
                else if (g_strcmp0(buf, "toggle") == 0 && ops->on_toggle)  ops->on_toggle(ctx);
                else if (g_strcmp0(buf, "cancel") == 0 && ops->on_cancel)  ops->on_cancel(ctx);
            }
        }
        ssize_t ignored = write(cfd, "ok\n", 3u);
        (void)ignored;
        close(cfd);
    }
}

/* Client IPC helper for CLI subcommands (`rosie pause`, `rosie edit`, etc.) with 2 s timeout. */
static inline bool vox_asr_common_send_ctl_cmd(const char *cmd) {
    if (!cmd || !*cmd) return false;
    VoxPaths paths = {0};
    vox_paths_init(&paths);
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        vox_paths_clear(&paths);
        return false;
    }
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));

    struct sockaddr_un addr = {0};
    addr.sun_family = AF_UNIX;
    g_strlcpy(addr.sun_path, paths.ctl_sock, sizeof(addr.sun_path));
    vox_paths_clear(&paths);

    if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return false;
    }
    size_t len = strlen(cmd);
    ssize_t nw = write(fd, cmd, len);
    char ack[16];
    ssize_t nr = read(fd, ack, sizeof(ack));
    (void)nr;
    close(fd);
    return (nw == (ssize_t)len);
}

#endif /* ROSIE_ASR_DAEMON_COMMON_H */
