/* Native PipeWire tactile SFX + cancellable TTS speech playback backend (zero subprocesses, 0% idle CPU). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_sound.h"

#include <glib.h>
#include <pipewire/pipewire.h>
#include <pthread.h>
#include <spa/param/audio/format-utils.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    float                 *pcm;
    size_t                 total;
    size_t                 pos;
    int                    sample_rate;
    atomic_bool            done;
    int                    tail_empty;
    const atomic_bool     *cancel;
    bool                   owns_pcm;
    const char            *role;
    const char            *node_name;
} PwSoundJob;

static pthread_mutex_t g_pw_init_mu = PTHREAD_MUTEX_INITIALIZER;
static bool            g_pw_sfx_init = false;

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

        bool cancelled = (job->cancel && atomic_load(job->cancel));
        size_t rem  = (!cancelled && job->pos < job->total) ? (job->total - job->pos) : 0u;
        size_t copy = (rem < (size_t)max_frames) ? rem : (size_t)max_frames;
        if (copy > 0u) {
            memcpy(dst, job->pcm + job->pos, copy * sizeof(float));
            job->pos += copy;
        }
        if (copy < (size_t)max_frames) {
            memset(dst + copy, 0, ((size_t)max_frames - copy) * sizeof(float));
            job->tail_empty++;
            /* Let PipeWire drain its hardware playback ring completely before closing stream
             * (~350 ms for speech streams so endings never clip, while barge-in exits in <20 ms!). */
            int drain_need = (job->total > (size_t)(job->sample_rate / 2)) ? 18 : 5;
            if (cancelled || job->tail_empty >= drain_need) {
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

static bool pw_run_job_sync(PwSoundJob *job) {
    pthread_mutex_lock(&g_pw_init_mu);
    if (!g_pw_sfx_init) {
        pw_init(NULL, NULL);
        g_pw_sfx_init = true;
    }
    pthread_mutex_unlock(&g_pw_init_mu);

    job->loop = pw_thread_loop_new(job->node_name ? job->node_name : "rosie-audio", NULL);
    if (!job->loop) return false;

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,     "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE,     job->role ? job->role : "Notification",
        PW_KEY_APP_NAME,       "rosie",
        PW_KEY_NODE_NAME,      job->node_name ? job->node_name : "rosie-tactile-sfx",
        NULL
    );

    job->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(job->loop),
        job->node_name ? job->node_name : "rosie-sfx",
        props,
        &kSfxEvents,
        job
    );
    if (!job->stream) {
        pw_thread_loop_destroy(job->loop);
        return false;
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

    bool ok = false;
    if (pw_stream_connect(job->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) == 0 &&
        pw_thread_loop_start(job->loop) == 0) {
        ok = true;
        int max_wait_s = (int)(job->total / (size_t)(job->sample_rate > 0 ? job->sample_rate : 16000)) + 4;
        if (max_wait_s < 2) max_wait_s = 2;
        if (max_wait_s > 60) max_wait_s = 60;

        /* Poll in 1-second slices (or wake immediately on done) so barge-in cancel exits fast */
        pw_thread_loop_lock(job->loop);
        for (int s = 0; s < max_wait_s && !atomic_load(&job->done); s++) {
            if (job->cancel && atomic_load(job->cancel)) break;
            pw_thread_loop_timed_wait(job->loop, 1);
        }
        pw_thread_loop_unlock(job->loop);
        pw_thread_loop_stop(job->loop);
    }

    pw_stream_destroy(job->stream);
    pw_thread_loop_destroy(job->loop);
    return ok && !(job->cancel && atomic_load(job->cancel));
}

static gpointer sfx_worker_thread(gpointer arg) {
    PwSoundJob *job = (PwSoundJob *)arg;
    (void)pw_run_job_sync(job);
    if (job->owns_pcm) free(job->pcm);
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
    job->owns_pcm    = true;
    job->role        = "Notification";
    job->node_name   = "rosie-tactile-sfx";
    atomic_init(&job->done, false);

    GThread *th = g_thread_new("rosie-sfx", sfx_worker_thread, job);
    if (!th) {
        free(job->pcm);
        free(job);
        return false;
    }
    g_thread_unref(th);
    return true;
}

static bool pw_sound_play_pcm_blocking(const float *samples, size_t n_samples, int sample_rate,
                                       const atomic_bool *cancel) {
    if (!samples || n_samples == 0 || sample_rate < 8000) return false;
    PwSoundJob job;
    memset(&job, 0, sizeof(job));
    job.pcm         = (float *)(uintptr_t)samples;
    job.total       = n_samples;
    job.sample_rate = sample_rate;
    job.cancel      = cancel;
    job.owns_pcm    = false;
    job.role        = "Assistant";
    job.node_name   = "rosie-voice-tts";
    atomic_init(&job.done, false);
    return pw_run_job_sync(&job);
}

static const RosieSoundBackend kPwSoundBackend = {
    .name              = "pipewire",
    .play_pcm          = pw_sound_play_pcm,
    .play_pcm_blocking = pw_sound_play_pcm_blocking,
};

const RosieSoundBackend *rosie_sound_backend(void) {
    return &kPwSoundBackend;
}
