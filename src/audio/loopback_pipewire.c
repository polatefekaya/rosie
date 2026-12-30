/* Native PipeWire System-Audio Loopback Backend (Linux, AUDIO_BACKEND=pipewire).
 *
 * Captures the default output sink monitor at 16 kHz mono F32 (`PW_KEY_STREAM_CAPTURE_SINK="true"`),
 * working seamlessly across Zoom, Meet, Discord, Teams, YouTube, Spotify, and browsers with zero
 * virtual audio cables and zero bots joining calls.
 */
#include "core/rosie_loopback.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <glib.h>
#include <pipewire/pipewire.h>
#include <spa/param/audio/format-utils.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct RosieLoopbackStream {
    struct pw_thread_loop *loop;
    struct pw_stream      *stream;
    RosieLoopbackSampleCb  cb;
    RosieLoopbackHiFiCb    hifi_cb;
    void                  *userdata;
    int                    sample_rate;
    int                    channels;
};

static bool g_lb_pw_init = false;

static void on_lb_process(void *userdata) {
    RosieLoopbackStream *s = (RosieLoopbackStream *)userdata;
    struct pw_buffer *b = pw_stream_dequeue_buffer(s->stream);
    if (!b) return;

    struct spa_buffer *buf = b->buffer;
    if (buf && buf->n_datas > 0 && buf->datas[0].data != NULL && buf->datas[0].chunk != NULL) {
        const float *samples = (const float *)buf->datas[0].data;
        uint32_t byte_size   = buf->datas[0].chunk->size;
        size_t n_floats      = byte_size / sizeof(float);
        if (n_floats > 0u) {
            if (s->hifi_cb && s->channels > 0) {
                size_t n_frames = n_floats / (size_t)s->channels;
                if (n_frames > 0u) s->hifi_cb(samples, n_frames, s->sample_rate, s->channels, s->userdata);
            } else if (s->cb) {
                s->cb(samples, n_floats, s->userdata);
            }
        }
    }
    pw_stream_queue_buffer(s->stream, b);
}

static const struct pw_stream_events kLbStreamEvents = {
    PW_VERSION_STREAM_EVENTS,
    .process = on_lb_process,
};

static RosieLoopbackStream *pw_loopback_start_ex(RosieLoopbackSampleCb cb,
                                                 RosieLoopbackHiFiCb   hifi_cb,
                                                 int                   rate,
                                                 int                   channels,
                                                 const char           *node_name,
                                                 const char           *latency_hint,
                                                 void                 *userdata) {
    if (!cb && !hifi_cb) return NULL;
    if (!g_lb_pw_init) {
        pw_init(NULL, NULL);
        g_lb_pw_init = true;
    }

    RosieLoopbackStream *s = (RosieLoopbackStream *)calloc(1, sizeof(RosieLoopbackStream));
    if (!s) return NULL;
    s->cb          = cb;
    s->hifi_cb     = hifi_cb;
    s->userdata    = userdata;
    s->sample_rate = rate;
    s->channels    = channels;
    s->loop        = pw_thread_loop_new(node_name ? node_name : "rosie-loopback", NULL);
    if (!s->loop) {
        free(s);
        return NULL;
    }

    struct pw_properties *props = pw_properties_new(
        PW_KEY_MEDIA_TYPE,          "Audio",
        PW_KEY_MEDIA_CATEGORY,      "Capture",
        PW_KEY_MEDIA_ROLE,          "Music",
        PW_KEY_APP_NAME,            "rosie",
        PW_KEY_NODE_NAME,           node_name ? node_name : "rosie-meeting-loopback",
        PW_KEY_STREAM_CAPTURE_SINK, "true",
        NULL
    );
    if (latency_hint && *latency_hint) {
        pw_properties_set(props, PW_KEY_NODE_LATENCY, latency_hint);
    }

    s->stream = pw_stream_new_simple(
        pw_thread_loop_get_loop(s->loop),
        node_name ? node_name : "rosie-meeting-system",
        props,
        &kLbStreamEvents,
        s
    );
    if (!s->stream) {
        pw_thread_loop_destroy(s->loop);
        free(s);
        return NULL;
    }

    uint8_t pod_buf[1024];
    struct spa_pod_builder b = SPA_POD_BUILDER_INIT(pod_buf, sizeof(pod_buf));
    struct spa_audio_info_raw info = {
        .format   = SPA_AUDIO_FORMAT_F32,
        .channels = (uint32_t)channels,
        .rate     = (uint32_t)rate,
    };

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
        free(s);
        return NULL;
    }
    return s;
}

static RosieLoopbackStream *pw_loopback_start(RosieLoopbackSampleCb cb, void *userdata) {
    return pw_loopback_start_ex(cb, NULL, ROSIE_LOOPBACK_SAMPLE_RATE, 1,
                                "rosie-meeting-loopback", NULL, userdata);
}

static RosieLoopbackStream *pw_loopback_start_hifi(RosieLoopbackHiFiCb cb, void *userdata) {
    return pw_loopback_start_ex(NULL, cb, ROSIE_LOOPBACK_HIFI_RATE, ROSIE_LOOPBACK_HIFI_CH,
                                "rosie-desktop-audio", "480/48000", userdata);
}

static void pw_loopback_stop(RosieLoopbackStream *s) {
    if (!s) return;
    pw_thread_loop_stop(s->loop);
    pw_stream_destroy(s->stream);
    pw_thread_loop_destroy(s->loop);
    free(s);
}

/* Lightweight PipeWire active call detector via `wpctl status` (~3 ms, zero extra daemon).
 * Looks inside the Audio -> Streams section for active voice/video call apps.
 */
static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool pw_detect_active_call(char *app_out, size_t app_cap) {
    if (app_out && app_cap > 0) app_out[0] = '\0';
    FILE *fp = popen("wpctl status 2>/dev/null", "r");
    if (!fp) return false;

    static const struct {
        const char *needle;
        const char *label;
    } kCallApps[] = {
        { "zoom",        "Zoom" },
        { "webrtc",      "WebRTC Call" },
        { "discord",     "Discord" },
        { "vesktop",     "Discord" },
        { "teams",       "Teams" },
        { "slack",       "Slack Huddle" },
        { "jitsi",       "Jitsi" },
        { "meet",        "Google Meet" },
        { "telegram",    "Telegram Call" },
        { "signal",      "Signal Call" },
        { "element",     "Element Call" },
    };

    bool in_audio = false;
    bool in_streams = false;
    bool found = false;
    char current_app[64] = "";
    char line[256];

    while (fgets(line, sizeof(line), fp) != NULL) {
        if (strstr(line, "Audio") != NULL && line[0] != ' ') {
            in_audio = true;
            in_streams = false;
            continue;
        }
        if (strstr(line, "Video") != NULL && line[0] != ' ') {
            in_audio = false;
            in_streams = false;
            continue;
        }
        if (in_audio && strstr(line, "Streams:") != NULL) {
            in_streams = true;
            continue;
        }
        if (!in_streams) continue;
        if (strstr(line, "rosie") != NULL) continue;

        /* Stream header lines look like: "        89. WEBRTC VoiceEngine" */
        bool matched_header = false;
        for (size_t i = 0; i < ROSIE_ARRAY_LEN(kCallApps); i++) {
            if (str_contains_ci(line, kCallApps[i].needle)) {
                rosie_strlcpy(current_app, kCallApps[i].label, sizeof(current_app));
                matched_header = true;
                break;
            }
        }
        if (!matched_header && strstr(line, ".") != NULL && strstr(line, "[active]") == NULL &&
            strstr(line, "output_") == NULL && strstr(line, "input_") == NULL) {
            current_app[0] = '\0';
        }
        if (current_app[0] != '\0' && strstr(line, "[active]") != NULL &&
            (strstr(line, "input_") != NULL || strstr(line, "capture") != NULL)) {
            if (app_out && app_cap > 0) rosie_strlcpy(app_out, current_app, app_cap);
            found = true;
            break;
        }
    }
    pclose(fp);
    return found;
}

static const RosieLoopbackBackend kPipeWireLoopback = {
    .name               = "pipewire",
    .start              = pw_loopback_start,
    .stop               = pw_loopback_stop,
    .detect_active_call = pw_detect_active_call,
    .start_hifi         = pw_loopback_start_hifi,
};

const RosieLoopbackBackend *rosie_loopback_backend(void) {
    return &kPipeWireLoopback;
}
