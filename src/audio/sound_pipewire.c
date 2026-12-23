/* Native PipeWire non-blocking fire-and-forget tactile sound backend (zero subprocesses, 0% idle CPU). */
#include "core/rosie_sound.h"

#include <glib.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    float                 *pcm;
    size_t                 total;
    size_t                 pos;
    int                    sample_rate;
    atomic_bool            done;
    int                    tail_empty;
} PwSoundJob;

static bool g_pw_sfx_init = false;

static void on_sfx_process(void *userdata) {
    PwSoundJob *job = (PwSoundJob *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(job->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL) {
        float *dst = (float *)buf->datas[0].data;
        uint32_t max_frames = buf->datas[0].maxsize / (uint32_t)sizeof(float);
        if (max_frames > 1024) max_frames = 1024;
        if (max_frames == 0)   max_frames = 256;

        size_t rem  = (job->pos < job->total) ? (job->total - job->pos) : 0;
        size_t copy = (rem < (size_t)max_frames) ? rem : (size_t)max_frames;
        if (copy > 0) {
            memcpy(dst, job->pcm + job->pos, copy * sizeof(float));
            job->pos += copy;
        }
        if (copy < (size_t)max_frames) {
            memset(dst + copy, 0, ((size_t)max_frames - copy) * sizeof(float));
            job->tail_empty++;
            if (job->tail_empty >= 3) {
                atomic_store(&job->done, true);
                pw_thread_loop_signal(job->loop, false);
            }
        }
        buf->datas[0].chunk->offset = 0;
        buf->datas[0].chunk->stride = (int32_t)sizeof(float);
        buf->datas[0].chunk->size   = max_frames * (uint32_t)sizeof(float);
    }
    pw_stream_queue_buffer(job->stream, b);
}

static const struct pw_stream_events kSfxEvents = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_sfx_process,
};

static gpointer sfx_worker_thread(gpointer arg) {
    PwSoundJob *job = (PwSoundJob *)arg;
    if (!g_pw_sfx_init) {
        pw_init(NULL, NULL);
        g_pw_sfx_init = true;
    }

    job->loop = pw_thread_loop_new("rosie-sfx", NULL);
    if (!job->loop) {
        free(job->pcm);
        free(job);
        return NULL;
    }

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,     "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE,     "Notification",
        PW_KEY_APP_NAME,       "rosie",
        PW_KEY_NODE_NAME,      "rosie-tactile-sfx",
        NULL
    );

    job->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(job->loop),
        "rosie-sfx",
        props,
        &kSfxEvents,
        job
    );
    if (!job->stream) {
        pw_thread_loop_destroy(job->loop);
        free(job->pcm);
        free(job);
        return NULL;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder pb = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_audio_info_raw info = {
        .format   = SPA_AUDIO_FORMAT_F32,
        .channels = 1,
        .rate     = (uint32_t)job->sample_rate,
    };

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    const struct spa_pod *params[1] = {
        spa_format_audio_raw_build(&pb, SPA_PARAM_EnumFormat, &info),
    };
#pragma GCC diagnostic pop

    enum pw_stream_flags flags =
        PW_STREAM_FLAG_AUTOCONNECT |
        PW_STREAM_FLAG_MAP_BUFFERS |
        PW_STREAM_FLAG_RT_PROCESS;

    if (pw_stream_connect(job->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) == 0 &&
        pw_thread_loop_start(job->loop) == 0) {
        pw_thread_loop_lock(job->loop);
        /* Wait cleanly up to 350 ms for the ~60 ms sound + PipeWire drain tail */
        if (!atomic_load(&job->done)) {
            pw_thread_loop_timed_wait(job->loop, 1);
        }
        pw_thread_loop_unlock(job->loop);
        pw_thread_loop_stop(job->loop);
    }

    pw_stream_destroy(job->stream);
    pw_thread_loop_destroy(job->loop);
    free(job->pcm);
    free(job);
    return NULL;
}

static bool pw_sound_play_pcm(const float *samples, size_t n_samples, int sample_rate) {
    if (!samples || n_samples == 0 || sample_rate < 8000) return false;
    PwSoundJob *job = (PwSoundJob *)calloc(1, sizeof(*job));
    if (!job) return false;
    job->pcm = (float *)malloc(n_samples * sizeof(float));
    if (!job->pcm) {
        free(job);
        return false;
    }
    memcpy(job->pcm, samples, n_samples * sizeof(float));
    job->total       = n_samples;
    job->sample_rate = sample_rate;
    atomic_store(&job->done, false);

    GThread *th = g_thread_new("rosie-sfx-play", sfx_worker_thread, job);
    if (!th) {
        free(job->pcm);
        free(job);
        return false;
    }
    g_thread_unref(th);
    return true;
}

static const RosieSoundBackend kPipeWireSoundBackend = {
    .name     = "pipewire",
    .play_pcm = pw_sound_play_pcm,
};

const RosieSoundBackend *rosie_sound_backend(void) {
    return &kPipeWireSoundBackend;
}
