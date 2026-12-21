/* Native PipeWire audio capture backend (selected when AUDIO_BACKEND=pipewire).
 *
 * Passively taps the default PipeWire microphone at 16 kHz mono F32 alongside Voxtype
 * without locking the device (PipeWire multiplexes capture streams natively).
 */
#include "audio.h"

#include <glib.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdbool.h>
#include <stdint.h>

struct VoxAudioStream {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    VoxAudioSampleCb       cb;
    void                  *userdata;
};

static bool g_pw_initialized = false;

static void on_process(void *userdata) {
    VoxAudioStream *s = (VoxAudioStream *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(s->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL && buf->datas[0].chunk != NULL) {
        const float *samples = (const float *)buf->datas[0].data;
        uint32_t byte_size   = buf->datas[0].chunk->size;
        size_t n_samples     = byte_size / sizeof(float);
        if (n_samples > 0 && s->cb) {
            s->cb(samples, n_samples, s->userdata);
        }
    }
    pw_stream_queue_buffer(s->stream, b);
}

static const struct pw_stream_events kStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_process,
};

static VoxAudioStream *pipewire_start(VoxAudioSampleCb cb, void *userdata) {
    if (!cb) return NULL;
    if (!g_pw_initialized) {
        pw_init(NULL, NULL);
        g_pw_initialized = true;
    }

    VoxAudioStream *s = g_new0(VoxAudioStream, 1);
    s->cb       = cb;
    s->userdata = userdata;
    s->loop     = pw_thread_loop_new("voxglow-audio", NULL);
    if (!s->loop) {
        g_free(s);
        return NULL;
    }

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,     "Audio",
        PW_KEY_MEDIA_CATEGORY, "Capture",
        PW_KEY_MEDIA_ROLE,     "Communication",
        PW_KEY_APP_NAME,       "voxglow",
        PW_KEY_NODE_NAME,      "voxglow-preview-capture",
        NULL
    );

    s->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(s->loop),
        "voxglow-preview",
        props,
        &kStreamEvents,
        s
    );
    if (!s->stream) {
        pw_thread_loop_destroy(s->loop);
        g_free(s);
        return NULL;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_audio_info_raw info = {
        .format   = SPA_AUDIO_FORMAT_F32,
        .channels = 1,
        .rate     = VOX_AUDIO_SAMPLE_RATE,
    };

    /* SPA's inline pod builder macros use GNU statement expressions; isolate warning scope. */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    const struct spa_pod *params[1] = {
        spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info),
    };
#pragma GCC diagnostic pop

    enum pw_stream_flags flags =
        PW_STREAM_FLAG_AUTOCONNECT |
        PW_STREAM_FLAG_MAP_BUFFERS |
        PW_STREAM_FLAG_RT_PROCESS;

    if (pw_stream_connect(s->stream, PW_DIRECTION_INPUT, PW_ID_ANY, flags, params, 1) < 0 ||
        pw_thread_loop_start(s->loop) < 0) {
        pw_stream_destroy(s->stream);
        pw_thread_loop_destroy(s->loop);
        g_free(s);
        return NULL;
    }

    return s;
}

static void pipewire_stop(VoxAudioStream *s) {
    if (!s) return;
    pw_thread_loop_stop(s->loop);
    pw_stream_destroy(s->stream);
    pw_thread_loop_destroy(s->loop);
    g_free(s);
}

static const VoxAudioBackend kPipeWireBackend = {
    .name  = "pipewire",
    .start = pipewire_start,
    .stop  = pipewire_stop,
};

const VoxAudioBackend *vox_audio_backend(void) {
    return &kPipeWireBackend;
}
