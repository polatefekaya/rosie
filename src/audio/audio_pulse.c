/* Universal PulseAudio / pipewire-pulse capture backend (AUDIO_BACKEND=pulse).
 *
 * Works on both classic PulseAudio desktops and PipeWire desktops running pipewire-pulse.
 */
#include "audio.h"

#include <glib.h>
#include <pulse/error.h>
#include <pulse/simple.h>
#include <stdatomic.h>
#include <stdbool.h>

#define PULSE_CHUNK_SAMPLES 1024 /* 64 ms at 16 kHz */

struct VoxAudioStream {
    pa_simple       *pa;
    GThread         *thread;
    atomic_bool      running;
    VoxAudioSampleCb cb;
    void            *userdata;
};

static gpointer pulse_reader_thread(gpointer arg) {
    VoxAudioStream *s = (VoxAudioStream *)arg;
    float buf[PULSE_CHUNK_SAMPLES];
    int err = 0;

    while (atomic_load(&s->running)) {
        if (pa_simple_read(s->pa, buf, sizeof(buf), &err) < 0) {
            break;
        }
        if (atomic_load(&s->running) && s->cb) {
            s->cb(buf, PULSE_CHUNK_SAMPLES, s->userdata);
        }
    }
    return NULL;
}

static VoxAudioStream *pulse_start(VoxAudioSampleCb cb, void *userdata) {
    if (!cb) return NULL;
    static const pa_sample_spec spec = {
        .format   = PA_SAMPLE_FLOAT32LE,
        .rate     = VOX_AUDIO_SAMPLE_RATE,
        .channels = 1,
    };

    int err = 0;
    pa_simple *pa = pa_simple_new(
        NULL, "voxglow", PA_STREAM_RECORD, NULL, "live-preview", &spec, NULL, NULL, &err
    );
    if (!pa) return NULL;

    VoxAudioStream *s = g_new0(VoxAudioStream, 1);
    s->pa       = pa;
    s->cb       = cb;
    s->userdata = userdata;
    atomic_init(&s->running, true);
    s->thread   = g_thread_new("voxglow-pulse", pulse_reader_thread, s);
    return s;
}

static void pulse_stop(VoxAudioStream *s) {
    if (!s) return;
    atomic_store(&s->running, false);
    if (s->thread) {
        g_thread_join(s->thread);
    }
    if (s->pa) {
        pa_simple_free(s->pa);
    }
    g_free(s);
}

static const VoxAudioBackend kPulseBackend = {
    .name  = "pulse",
    .start = pulse_start,
    .stop  = pulse_stop,
};

const VoxAudioBackend *vox_audio_backend(void) {
    return &kPulseBackend;
}
