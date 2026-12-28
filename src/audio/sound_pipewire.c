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

static pthread_once_t g_pw_init_once = PTHREAD_ONCE_INIT;

static void pw_init_once_cb(void) {
    pw_init(NULL, NULL);
}

static void on_sfx_process(void *userdata) {
    PwSoundJob *job = (PwSoundJob *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(job->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL) {
        float *dst = (float *)buf->datas[0].data;
        uint32_t max_frames = buf->datas[0].maxsize / (uint32_t)sizeof(float);
        if (max_frames == 0u) {
            if (buf->datas[0].chunk) {
                buf->datas[0].chunk->offset = 0;
                buf->datas[0].chunk->stride = (int32_t)sizeof(float);
                buf->datas[0].chunk->size   = 0;
            }
            pw_stream_queue_buffer(job->stream, b);
            return;
        }
        if (max_frames > 1024u) max_frames = 1024u;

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
            /* Let PipeWire drain its hardware playback ring cleanly without dead air
             * (~115 ms for speech streams so endings never clip while mic handoff feels instant!). */
            int drain_need = (job->total > (size_t)(job->sample_rate / 2)) ? 5 : 4;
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
    (void)pthread_once(&g_pw_init_once, pw_init_once_cb);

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

/* ---------- Gapless Continuous PipeWire Speech Stream (Zero Inter-Sentence Gaps!) ---------- */

struct RosieSoundStream {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    pthread_mutex_t        mu;
    pthread_cond_t         cv;
    float                 *ring;
    size_t                 cap;
    size_t                 head;
    size_t                 len;
    int                    sample_rate;
    const atomic_bool     *cancel;
    bool                   eof;
    int                    tail_empty;
    atomic_bool            done;
};

static void on_speech_stream_process(void *userdata) {
    RosieSoundStream *st = (RosieSoundStream *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(st->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL) {
        float *dst = (float *)buf->datas[0].data;
        uint32_t max_frames = buf->datas[0].maxsize / (uint32_t)sizeof(float);
        if (max_frames == 0u) {
            if (buf->datas[0].chunk) {
                buf->datas[0].chunk->offset = 0;
                buf->datas[0].chunk->stride = (int32_t)sizeof(float);
                buf->datas[0].chunk->size   = 0;
            }
            pw_stream_queue_buffer(st->stream, b);
            return;
        }
        if (max_frames > 1024u) max_frames = 1024u;

        bool cancelled = (st->cancel && atomic_load(st->cancel));
        size_t take = 0u;

        pthread_mutex_lock(&st->mu);
        if (!cancelled && st->len > 0u) {
            take = (st->len < (size_t)max_frames) ? st->len : (size_t)max_frames;
            size_t first = st->cap - st->head;
            if (first > take) first = take;
            memcpy(dst, st->ring + st->head, first * sizeof(float));
            if (take > first) {
                memcpy(dst + first, st->ring, (take - first) * sizeof(float));
            }
            st->head = (st->head + take) % st->cap;
            st->len -= take;
            st->tail_empty = 0;
        }
        if (take < (size_t)max_frames) {
            memset(dst + take, 0, ((size_t)max_frames - take) * sizeof(float));
            if (cancelled) {
                atomic_store(&st->done, true);
                pthread_cond_signal(&st->cv);
            } else if (st->eof) {
                st->tail_empty++;
                if (st->tail_empty >= 5) {
                    atomic_store(&st->done, true);
                    pthread_cond_signal(&st->cv);
                }
            }
        }
        pthread_mutex_unlock(&st->mu);

        buf->datas[0].chunk->offset = 0;
        buf->datas[0].chunk->stride = (int32_t)sizeof(float);
        buf->datas[0].chunk->size   = max_frames * (uint32_t)sizeof(float);
    }
    pw_stream_queue_buffer(st->stream, b);
}

static const struct pw_stream_events kSpeechStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_speech_stream_process,
};

static RosieSoundStream *pw_speech_stream_open(int sample_rate, const atomic_bool *cancel) {
    if (sample_rate < 8000) return NULL;
    (void)pthread_once(&g_pw_init_once, pw_init_once_cb);

    RosieSoundStream *st = (RosieSoundStream *)calloc(1u, sizeof(*st));
    if (!st) return NULL;
    st->sample_rate = sample_rate;
    st->cancel      = cancel;
    st->cap         = (size_t)sample_rate * 4u; /* initial 4s ring, grows automatically if needed */
    st->ring        = (float *)malloc(st->cap * sizeof(float));
    if (!st->ring) {
        free(st);
        return NULL;
    }
    pthread_mutex_init(&st->mu, NULL);
    pthread_cond_init(&st->cv, NULL);
    atomic_init(&st->done, false);

    st->loop = pw_thread_loop_new("rosie-voice-tts", NULL);
    if (!st->loop) {
        free(st->ring);
        pthread_cond_destroy(&st->cv);
        pthread_mutex_destroy(&st->mu);
        free(st);
        return NULL;
    }

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,     "Audio",
        PW_KEY_MEDIA_CATEGORY, "Playback",
        PW_KEY_MEDIA_ROLE,     "Assistant",
        PW_KEY_APP_NAME,       "rosie",
        PW_KEY_NODE_NAME,      "rosie-voice-tts",
        NULL
    );
    st->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(st->loop),
        "rosie-voice-tts",
        props,
        &kSpeechStreamEvents,
        st
    );
    if (!st->stream) {
        pw_thread_loop_destroy(st->loop);
        free(st->ring);
        pthread_cond_destroy(&st->cv);
        pthread_mutex_destroy(&st->mu);
        free(st);
        return NULL;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder pb = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_audio_info_raw info = {
        .format   = SPA_AUDIO_FORMAT_F32,
        .channels = 1,
        .rate     = (uint32_t)sample_rate,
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

    if (pw_stream_connect(st->stream, PW_DIRECTION_OUTPUT, PW_ID_ANY, flags, params, 1) != 0 ||
        pw_thread_loop_start(st->loop) != 0) {
        pw_stream_destroy(st->stream);
        pw_thread_loop_destroy(st->loop);
        free(st->ring);
        pthread_cond_destroy(&st->cv);
        pthread_mutex_destroy(&st->mu);
        free(st);
        return NULL;
    }
    return st;
}

static bool pw_speech_stream_write(RosieSoundStream *st, const float *samples, size_t n_samples) {
    if (!st || !samples || n_samples == 0u) return false;
    if (st->cancel && atomic_load(st->cancel)) return false;

    pthread_mutex_lock(&st->mu);
    if (st->len + n_samples > st->cap) {
        size_t new_cap = st->cap ? st->cap : 65536u;
        while (new_cap < st->len + n_samples) new_cap *= 2u;
        float *nr = (float *)malloc(new_cap * sizeof(float));
        if (!nr) {
            pthread_mutex_unlock(&st->mu);
            return false;
        }
        if (st->len > 0u) {
            size_t first = st->cap - st->head;
            if (first > st->len) first = st->len;
            memcpy(nr, st->ring + st->head, first * sizeof(float));
            if (st->len > first) {
                memcpy(nr + first, st->ring, (st->len - first) * sizeof(float));
            }
        }
        free(st->ring);
        st->ring = nr;
        st->cap  = new_cap;
        st->head = 0u;
    }

    size_t tail = (st->head + st->len) % st->cap;
    size_t first = st->cap - tail;
    if (first > n_samples) first = n_samples;
    memcpy(st->ring + tail, samples, first * sizeof(float));
    if (n_samples > first) {
        memcpy(st->ring, samples + first, (n_samples - first) * sizeof(float));
    }
    st->len += n_samples;
    pthread_mutex_unlock(&st->mu);
    return true;
}

static bool pw_speech_stream_close(RosieSoundStream *st, bool drain) {
    if (!st) return false;
    pthread_mutex_lock(&st->mu);
    st->eof = true;
    if (!drain) atomic_store(&st->done, true);
    int waited_ms = 0;
    while (drain && !atomic_load(&st->done) && waited_ms < 90000) {
        if (st->cancel && atomic_load(st->cancel)) break;
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ts.tv_nsec += 50000000L; /* 50 ms polling slice for snappy <20ms cancel wakeup */
        if (ts.tv_nsec >= 1000000000L) {
            ts.tv_sec += 1;
            ts.tv_nsec -= 1000000000L;
        }
        (void)pthread_cond_timedwait(&st->cv, &st->mu, &ts);
        waited_ms += 50;
    }
    pthread_mutex_unlock(&st->mu);

    bool ok = !(st->cancel && atomic_load(st->cancel));
    pw_thread_loop_stop(st->loop);
    pw_stream_destroy(st->stream);
    pw_thread_loop_destroy(st->loop);
    free(st->ring);
    pthread_cond_destroy(&st->cv);
    pthread_mutex_destroy(&st->mu);
    free(st);
    return ok;
}

static const RosieSoundBackend kPwSoundBackend = {
    .name              = "pipewire",
    .play_pcm          = pw_sound_play_pcm,
    .play_pcm_blocking = pw_sound_play_pcm_blocking,
    .stream_open       = pw_speech_stream_open,
    .stream_write      = pw_speech_stream_write,
    .stream_close      = pw_speech_stream_close,
};

const RosieSoundBackend *rosie_sound_backend(void) {
    return &kPwSoundBackend;
}
