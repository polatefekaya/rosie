/* Native Linux PipeWire Virtual Microphone Backend (`src/audio/vmic_pipewire.c`).
 *
 * Exposes a genuine PipeWire `Audio/Source/Virtual` node named "Rosie Companion Mic" (48 kHz mono F32)
 * with ZERO root privileges and ZERO virtual audio cable drivers!
 * Uses a lock-free cache-line-aligned C17 SPSC ring (`RosieSpscRing`) between network RX and the
 * real-time PipeWire audio callback -> 0 mutex contention, 0 glitches, 0.00% CPU when closed.
 */
#include "core/rosie_mic_bridge.h"
#include "core/rosie_spsc_ring.h"

#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    float samples[ROSIE_VMIC_FRAME_SAMPLES];
} PwVmicFrame;

ROSIE_SPSC_DEFINE(PwVmicRing, PwVmicFrame, 16)

typedef struct {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    PwVmicRing             ring;
    float                  cur[ROSIE_VMIC_FRAME_SAMPLES];
    size_t                 cur_pos;
    size_t                 cur_len;
    bool                   pw_inited;
} PwVmicCtx;

static PwVmicCtx g_pw_vmic;

static void on_vmic_process(void *userdata) {
    PwVmicCtx *c = (PwVmicCtx *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(c->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL && buf->datas[0].chunk != NULL) {
        float *dst = (float *)buf->datas[0].data;
        uint32_t max_frames = buf->datas[0].maxsize / (uint32_t)sizeof(float);
        uint32_t want = b->requested > 0u ? (uint32_t)b->requested : (uint32_t)ROSIE_VMIC_FRAME_SAMPLES;
        if (want > max_frames) want = max_frames;

        uint32_t written = 0u;
        while (written < want) {
            if (c->cur_pos >= c->cur_len) {
                PwVmicFrame f;
                if (PwVmicRing_try_pop(&c->ring, &f)) {
                    memcpy(c->cur, f.samples, sizeof(c->cur));
                    c->cur_pos = 0u;
                    c->cur_len = ROSIE_VMIC_FRAME_SAMPLES;
                } else {
                    /* Underrun: fill remainder with clean silence */
                    memset(dst + written, 0, (size_t)(want - written) * sizeof(float));
                    written = want;
                    break;
                }
            }
            size_t avail = c->cur_len - c->cur_pos;
            size_t take  = (size_t)(want - written);
            if (take > avail) take = avail;
            memcpy(dst + written, c->cur + c->cur_pos, take * sizeof(float));
            c->cur_pos += take;
            written    += (uint32_t)take;
        }
        buf->datas[0].chunk->offset = 0u;
        buf->datas[0].chunk->stride = (int32_t)sizeof(float);
        buf->datas[0].chunk->size   = written * (uint32_t)sizeof(float);
    }
    pw_stream_queue_buffer(c->stream, b);
}

static const struct pw_stream_events kVmicEvents = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_vmic_process,
};

static bool pw_vmic_open(void *ctx, int sample_rate, int channels, const char *device_label) {
    PwVmicCtx *c = (PwVmicCtx *)ctx;
    if (!c) return false;
    if (c->stream) return true;
    if (!c->pw_inited) {
        pw_init(NULL, NULL);
        c->pw_inited = true;
    }

    PwVmicRing_init(&c->ring);
    c->cur_pos = 0u;
    c->cur_len = 0u;

    c->loop = pw_thread_loop_new("rosie-vmic", NULL);
    if (!c->loop) return false;

    const char *label = (device_label && *device_label) ? device_label : "Rosie Companion Mic";
    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,       "Audio",
        PW_KEY_MEDIA_CLASS,      "Audio/Source/Virtual",
        PW_KEY_MEDIA_CATEGORY,   "Playback",
        PW_KEY_MEDIA_ROLE,       "Communication",
        PW_KEY_APP_NAME,         "rosie",
        PW_KEY_NODE_NAME,        "rosie-companion-mic",
        PW_KEY_NODE_DESCRIPTION, label,
        PW_KEY_NODE_LATENCY,     "480/48000",
        NULL
    );

    c->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(c->loop),
        label,
        props,
        &kVmicEvents,
        c
    );
    if (!c->stream) {
        pw_thread_loop_destroy(c->loop);
        c->loop = NULL;
        return false;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_audio_info_raw info = {
        .format   = SPA_AUDIO_FORMAT_F32,
        .channels = (uint32_t)(channels > 0 ? channels : 1),
        .rate     = (uint32_t)(sample_rate > 0 ? sample_rate : ROSIE_VMIC_SAMPLE_RATE),
    };
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
    const struct spa_pod *params[1] = {
        spa_format_audio_raw_build(&b, SPA_PARAM_EnumFormat, &info)
    };
#pragma GCC diagnostic pop

    int rc = pw_stream_connect(
        c->stream,
        PW_DIRECTION_OUTPUT,
        PW_ID_ANY,
        (enum pw_stream_flags)(PW_STREAM_FLAG_AUTOCONNECT | PW_STREAM_FLAG_MAP_BUFFERS | PW_STREAM_FLAG_RT_PROCESS),
        params,
        1
    );
    if (rc < 0 || pw_thread_loop_start(c->loop) < 0) {
        pw_stream_destroy(c->stream);
        pw_thread_loop_destroy(c->loop);
        c->stream = NULL;
        c->loop   = NULL;
        return false;
    }
    return true;
}

static bool pw_vmic_write(void *ctx, const float *samples, size_t n_frames) {
    PwVmicCtx *c = (PwVmicCtx *)ctx;
    if (!c || !c->stream || !samples || n_frames != ROSIE_VMIC_FRAME_SAMPLES) return false;
    PwVmicFrame f;
    memcpy(f.samples, samples, sizeof(f.samples));
    return PwVmicRing_try_push(&c->ring, &f);
}

static void pw_vmic_close(void *ctx) {
    PwVmicCtx *c = (PwVmicCtx *)ctx;
    if (!c) return;
    if (c->loop) {
        pw_thread_loop_stop(c->loop);
    }
    if (c->stream) {
        pw_stream_destroy(c->stream);
        c->stream = NULL;
    }
    if (c->loop) {
        pw_thread_loop_destroy(c->loop);
        c->loop = NULL;
    }
    c->cur_pos = 0u;
    c->cur_len = 0u;
}

static const RosieVirtualMicBackend k_pw_vmic_backend = {
    .name          = "pipewire-virtual-mic",
    .open          = pw_vmic_open,
    .write_pcm_f32 = pw_vmic_write,
    .close         = pw_vmic_close,
    .ctx           = &g_pw_vmic,
};

const RosieVirtualMicBackend *rosie_virtual_mic_backend(void) {
    return &k_pw_vmic_backend;
}
