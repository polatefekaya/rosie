/* Native C17 openWakeWord ONNX Runtime backend (WAKE_BACKEND=openwakeword in build.conf).
 *
 * Implements openWakeWord's 3-stage CPU-only pipeline on 16 kHz mono audio (~1-2% CPU, 0% GPU):
 *   1. melspectrogram.onnx  : 1280 float samples (80 ms, int16-scaled) -> 5 x 32 mel frames (x/10 + 2)
 *   2. embedding_model.onnx : 76-frame sliding mel window (step 8)     -> 96-dim speech embedding
 *   3. <wake_model>.onnx    : 16-frame sliding embedding window        -> wake probability [0..1]
 *
 * Strictly opt-in ([wake] enabled = true in ~/.config/volly/config.toml).
 */
#include "wake.h"

#include "audio/audio.h"

#include <glib.h>
#include <math.h>
#include <onnxruntime_c_api.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OWW_FRAME_SAMPLES   1280 /* 80 ms @ 16 kHz */
#define OWW_MEL_BINS        32
#define OWW_MEL_WINDOW      76
#define OWW_MEL_STEP        8
#define OWW_MEL_CAP         160
#define OWW_EMB_DIM         96
#define OWW_EMB_WINDOW      16
#define OWW_PCM_RING_CAP    (OWW_FRAME_SAMPLES * 8)
/* RMS energy pre-gate with 320 ms pre-roll + 2.0 s hangover:
 * Skips ONNX inference in dead silence (~1.0% -> ~0.1-0.2% CPU) with 0 ms added wake latency!
 */
#define OWW_PREROLL_FRAMES  4      /* 4 x 80 ms = 320 ms pre-roll catches full consonant onset */
#define OWW_HANGOVER_FRAMES 25     /* 25 x 80 ms = 2.0 s hot window after any sound > -52 dB */
#define OWW_GATE_MIN_RMS    0.0025f /* ~ -52 dBFS (20 dB below normal speech gate) */

char *vox_wake_models_dir(void) {
    return g_build_filename(g_get_user_data_dir(), "volly", "wake", NULL);
}

static char *resolve_wake_model_path(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (g_path_is_absolute(spec)) return g_strdup(spec);
    g_autofree char *dir = vox_wake_models_dir();
    if (g_str_has_suffix(spec, ".onnx")) {
        return g_build_filename(dir, spec, NULL);
    }
    /* Try exact <name>.onnx first, then openWakeWord's <name>_v0.1.onnx convention. */
    char *exact = g_strdup_printf("%s/%s.onnx", dir, spec);
    if (g_file_test(exact, G_FILE_TEST_EXISTS)) return exact;
    g_free(exact);
    return g_strdup_printf("%s/%s_v0.1.onnx", dir, spec);
}

struct VoxWakeEngine {
    const OrtApi    *ort;
    OrtEnv          *env;
    OrtSession      *mel_sess;
    OrtSession      *emb_sess;
    OrtSession      *wake_sess;
    OrtMemoryInfo   *mem_info;
    char            *mel_in;
    char            *mel_out;
    char            *emb_in;
    char            *emb_out;
    char            *wake_in;
    char            *wake_out;

    VoxAudioStream  *audio;
    GThread         *worker;
    GMutex           lock;
    GCond            cond;
    atomic_bool      active;

    float            pcm_ring[OWW_PCM_RING_CAP];
    size_t           pcm_len;

    float            mel_buf[OWW_MEL_CAP * OWW_MEL_BINS];
    size_t           mel_frames;
    size_t           mel_since_emb;

    float            emb_buf[OWW_EMB_WINDOW * OWW_EMB_DIM];
    size_t           emb_frames;

    /* Pre-roll ring buffer & hangover counter for zero-latency RMS silence pre-gate. */
    float            preroll[OWW_PREROLL_FRAMES][OWW_FRAME_SAMPLES];
    size_t           preroll_head;
    size_t           preroll_count;
    int              hangover_frames;
    float            gate_min_rms;

    double           threshold;
    int              cooldown_ms;
    int64_t          last_trigger_us;
    VoxWakeTriggerCb on_wake;
    void            *userdata;
};

static void ort_release_if_err(const OrtApi *ort, OrtStatus *st) {
    if (st) ort->ReleaseStatus(st);
}

static char *session_io_name(const OrtApi *ort, OrtSession *sess, bool is_input) {
    OrtAllocator *alloc = NULL;
    OrtStatus *st = ort->GetAllocatorWithDefaultOptions(&alloc);
    if (st) {
        ort->ReleaseStatus(st);
        return NULL;
    }
    char *raw = NULL;
    st = is_input
        ? ort->SessionGetInputName(sess, 0, alloc, &raw)
        : ort->SessionGetOutputName(sess, 0, alloc, &raw);
    if (st) {
        ort->ReleaseStatus(st);
        return NULL;
    }
    char *copy = g_strdup(raw);
    ort_release_if_err(ort, ort->AllocatorFree(alloc, raw));
    return copy;
}

static OrtSession *load_ort_session(const OrtApi *ort, OrtEnv *env, const char *path) {
    if (!path || !g_file_test(path, G_FILE_TEST_EXISTS)) return NULL;
    OrtSessionOptions *opts = NULL;
    OrtStatus *st = ort->CreateSessionOptions(&opts);
    if (st) {
        ort->ReleaseStatus(st);
        return NULL;
    }
    ort_release_if_err(ort, ort->SetIntraOpNumThreads(opts, 1));
    ort_release_if_err(ort, ort->SetInterOpNumThreads(opts, 1));
    ort_release_if_err(ort, ort->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_BASIC));

    OrtSession *sess = NULL;
    st = ort->CreateSession(env, path, opts, &sess);
    ort->ReleaseSessionOptions(opts);
    if (st) {
        ort->ReleaseStatus(st);
        return NULL;
    }
    return sess;
}

static void release_models(VoxWakeEngine *e) {
    if (!e || !e->ort) return;
    if (e->mel_sess)  { e->ort->ReleaseSession(e->mel_sess);  e->mel_sess  = NULL; }
    if (e->emb_sess)  { e->ort->ReleaseSession(e->emb_sess);  e->emb_sess  = NULL; }
    if (e->wake_sess) { e->ort->ReleaseSession(e->wake_sess); e->wake_sess = NULL; }
    g_clear_pointer(&e->mel_in,   g_free);
    g_clear_pointer(&e->mel_out,  g_free);
    g_clear_pointer(&e->emb_in,   g_free);
    g_clear_pointer(&e->emb_out,  g_free);
    g_clear_pointer(&e->wake_in,  g_free);
    g_clear_pointer(&e->wake_out, g_free);
}

static bool load_models(VoxWakeEngine *e, const VoxConfig *cfg) {
    release_models(e);
    g_autofree char *dir       = vox_wake_models_dir();
    g_autofree char *mel_path  = g_build_filename(dir, "melspectrogram.onnx", NULL);
    g_autofree char *emb_path  = g_build_filename(dir, "embedding_model.onnx", NULL);
    g_autofree char *wake_path = resolve_wake_model_path(cfg->wake_model);

    e->mel_sess  = load_ort_session(e->ort, e->env, mel_path);
    e->emb_sess  = load_ort_session(e->ort, e->env, emb_path);
    e->wake_sess = load_ort_session(e->ort, e->env, wake_path);

    if (!e->mel_sess || !e->emb_sess || !e->wake_sess) {
        release_models(e);
        return false;
    }

    e->mel_in   = session_io_name(e->ort, e->mel_sess,  true);
    e->mel_out  = session_io_name(e->ort, e->mel_sess,  false);
    e->emb_in   = session_io_name(e->ort, e->emb_sess,  true);
    e->emb_out  = session_io_name(e->ort, e->emb_sess,  false);
    e->wake_in  = session_io_name(e->ort, e->wake_sess, true);
    e->wake_out = session_io_name(e->ort, e->wake_sess, false);

    if (!e->mel_in || !e->mel_out || !e->emb_in || !e->emb_out || !e->wake_in || !e->wake_out) {
        release_models(e);
        return false;
    }
    return true;
}

static bool run_stage_mel(VoxWakeEngine *e, const float frame[OWW_FRAME_SAMPLES]) {
    float scaled[OWW_FRAME_SAMPLES];
    for (size_t i = 0; i < OWW_FRAME_SAMPLES; i++) {
        scaled[i] = frame[i] * 32768.0f;
    }
    int64_t dims[2] = {1, OWW_FRAME_SAMPLES};
    OrtValue *in_val = NULL;
    OrtStatus *st = e->ort->CreateTensorWithDataAsOrtValue(
        e->mem_info, scaled, sizeof(scaled), dims, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { e->ort->ReleaseStatus(st); return false; }

    const char *in_names[1]  = {e->mel_in};
    const char *out_names[1] = {e->mel_out};
    OrtValue *out_val = NULL;
    st = e->ort->Run(e->mel_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    e->ort->ReleaseValue(in_val);
    if (st) { e->ort->ReleaseStatus(st); return false; }

    OrtTensorTypeAndShapeInfo *info = NULL;
    size_t elem_count = 0;
    OrtStatus *info_st = e->ort->GetTensorTypeAndShape(out_val, &info);
    if (!info_st && info) {
        ort_release_if_err(e->ort, e->ort->GetTensorShapeElementCount(info, &elem_count));
        e->ort->ReleaseTensorTypeAndShapeInfo(info);
    } else if (info_st) {
        e->ort->ReleaseStatus(info_st);
    }

    float *mel_data = NULL;
    st = e->ort->GetTensorMutableData(out_val, (void **)&mel_data);
    if (st || !mel_data || elem_count < OWW_MEL_BINS) {
        if (st) e->ort->ReleaseStatus(st);
        e->ort->ReleaseValue(out_val);
        return false;
    }

    size_t new_frames = elem_count / OWW_MEL_BINS;
    if (e->mel_frames + new_frames > OWW_MEL_CAP) {
        size_t drop = (e->mel_frames + new_frames) - OWW_MEL_CAP;
        if (drop >= e->mel_frames) {
            e->mel_frames = 0;
        } else {
            memmove(e->mel_buf, e->mel_buf + drop * OWW_MEL_BINS,
                    (e->mel_frames - drop) * OWW_MEL_BINS * sizeof(float));
            e->mel_frames -= drop;
        }
    }
    for (size_t f = 0; f < new_frames && e->mel_frames < OWW_MEL_CAP; f++) {
        float *dst = e->mel_buf + e->mel_frames * OWW_MEL_BINS;
        const float *src = mel_data + f * OWW_MEL_BINS;
        for (size_t b = 0; b < OWW_MEL_BINS; b++) {
            dst[b] = src[b] / 10.0f + 2.0f;
        }
        e->mel_frames++;
        e->mel_since_emb++;
    }

    e->ort->ReleaseValue(out_val);
    return true;
}

static bool run_stage_embedding(VoxWakeEngine *e) {
    if (e->mel_frames < OWW_MEL_WINDOW) return false;
    float *win = e->mel_buf + (e->mel_frames - OWW_MEL_WINDOW) * OWW_MEL_BINS;
    int64_t dims[4] = {1, OWW_MEL_WINDOW, OWW_MEL_BINS, 1};
    OrtValue *in_val = NULL;
    OrtStatus *st = e->ort->CreateTensorWithDataAsOrtValue(
        e->mem_info, win, OWW_MEL_WINDOW * OWW_MEL_BINS * sizeof(float),
        dims, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { e->ort->ReleaseStatus(st); return false; }

    const char *in_names[1]  = {e->emb_in};
    const char *out_names[1] = {e->emb_out};
    OrtValue *out_val = NULL;
    st = e->ort->Run(e->emb_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    e->ort->ReleaseValue(in_val);
    if (st) { e->ort->ReleaseStatus(st); return false; }

    float *emb_data = NULL;
    st = e->ort->GetTensorMutableData(out_val, (void **)&emb_data);
    if (st || !emb_data) {
        if (st) e->ort->ReleaseStatus(st);
        e->ort->ReleaseValue(out_val);
        return false;
    }

    if (e->emb_frames >= OWW_EMB_WINDOW) {
        memmove(e->emb_buf, e->emb_buf + OWW_EMB_DIM,
                (OWW_EMB_WINDOW - 1) * OWW_EMB_DIM * sizeof(float));
        e->emb_frames = OWW_EMB_WINDOW - 1;
    }
    memcpy(e->emb_buf + e->emb_frames * OWW_EMB_DIM, emb_data, OWW_EMB_DIM * sizeof(float));
    e->emb_frames++;

    e->ort->ReleaseValue(out_val);
    return true;
}

static float run_stage_wake(VoxWakeEngine *e) {
    if (e->emb_frames < OWW_EMB_WINDOW) return 0.0f;
    int64_t dims[3] = {1, OWW_EMB_WINDOW, OWW_EMB_DIM};
    OrtValue *in_val = NULL;
    OrtStatus *st = e->ort->CreateTensorWithDataAsOrtValue(
        e->mem_info, e->emb_buf, OWW_EMB_WINDOW * OWW_EMB_DIM * sizeof(float),
        dims, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { e->ort->ReleaseStatus(st); return 0.0f; }

    const char *in_names[1]  = {e->wake_in};
    const char *out_names[1] = {e->wake_out};
    OrtValue *out_val = NULL;
    st = e->ort->Run(e->wake_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    e->ort->ReleaseValue(in_val);
    if (st) { e->ort->ReleaseStatus(st); return 0.0f; }

    float score = 0.0f;
    float *out_data = NULL;
    st = e->ort->GetTensorMutableData(out_val, (void **)&out_data);
    if (!st && out_data) {
        score = out_data[0];
    } else if (st) {
        e->ort->ReleaseStatus(st);
    }
    e->ort->ReleaseValue(out_val);
    return score;
}

static void on_wake_audio(const float *samples, size_t count, void *userdata) {
    VoxWakeEngine *e = (VoxWakeEngine *)userdata;
    if (!atomic_load(&e->active) || !samples || count == 0) return;

    g_mutex_lock(&e->lock);
    size_t space = (e->pcm_len < OWW_PCM_RING_CAP) ? (OWW_PCM_RING_CAP - e->pcm_len) : 0;
    size_t take  = MIN(count, space);
    if (take > 0) {
        memcpy(e->pcm_ring + e->pcm_len, samples, take * sizeof(float));
        e->pcm_len += take;
    }
    if (e->pcm_len >= OWW_FRAME_SAMPLES) {
        g_cond_signal(&e->cond);
    }
    g_mutex_unlock(&e->lock);
}

static float frame_rms(const float frame[OWW_FRAME_SAMPLES]) {
    double sum = 0.0;
    for (size_t i = 0; i < OWW_FRAME_SAMPLES; i++) {
        double v = (double)frame[i];
        sum += v * v;
    }
    return (float)sqrt(sum / (double)OWW_FRAME_SAMPLES);
}

static bool process_wake_frame(VoxWakeEngine *e, const float frame[OWW_FRAME_SAMPLES]) {
    if (!run_stage_mel(e, frame)) return false;
    while (e->mel_frames >= OWW_MEL_WINDOW && e->mel_since_emb >= OWW_MEL_STEP) {
        e->mel_since_emb -= OWW_MEL_STEP;
        if (!run_stage_embedding(e)) break;
        float score = run_stage_wake(e);
        if ((double)score >= e->threshold) {
            int64_t now = g_get_monotonic_time();
            if (now - e->last_trigger_us >= (int64_t)e->cooldown_ms * 1000LL) {
                e->last_trigger_us = now;
                e->mel_frames      = 0;
                e->mel_since_emb   = 0;
                e->emb_frames      = 0;
                e->preroll_count   = 0;
                e->hangover_frames = 0;
                if (e->on_wake) {
                    e->on_wake(score, e->userdata);
                }
                return true;
            }
        }
    }
    return false;
}

static gpointer wake_worker_thread(gpointer arg) {
    VoxWakeEngine *e = (VoxWakeEngine *)arg;
    float frame[OWW_FRAME_SAMPLES];

    while (atomic_load(&e->active)) {
        g_mutex_lock(&e->lock);
        while (atomic_load(&e->active) && e->pcm_len < OWW_FRAME_SAMPLES) {
            g_cond_wait(&e->cond, &e->lock);
        }
        if (!atomic_load(&e->active)) {
            g_mutex_unlock(&e->lock);
            break;
        }
        memcpy(frame, e->pcm_ring, OWW_FRAME_SAMPLES * sizeof(float));
        e->pcm_len -= OWW_FRAME_SAMPLES;
        if (e->pcm_len > 0) {
            memmove(e->pcm_ring, e->pcm_ring + OWW_FRAME_SAMPLES, e->pcm_len * sizeof(float));
        }
        g_mutex_unlock(&e->lock);

        bool has_energy = (frame_rms(frame) >= e->gate_min_rms);
        if (has_energy) {
            bool was_sleeping = (e->hangover_frames == 0);
            e->hangover_frames = OWW_HANGOVER_FRAMES;
            if (was_sleeping && e->preroll_count > 0) {
                /* Flush the 320 ms pre-roll ring oldest-first so consonant onset is never clipped. */
                size_t start = (e->preroll_head + OWW_PREROLL_FRAMES - e->preroll_count) % OWW_PREROLL_FRAMES;
                bool triggered = false;
                for (size_t i = 0; i < e->preroll_count; i++) {
                    size_t idx = (start + i) % OWW_PREROLL_FRAMES;
                    if (process_wake_frame(e, e->preroll[idx])) {
                        triggered = true;
                        break;
                    }
                }
                e->preroll_count = 0;
                if (triggered) continue;
            }
        }

        if (e->hangover_frames > 0) {
            e->hangover_frames--;
            (void)process_wake_frame(e, frame);
        } else {
            /* Silent room: park frame in 320 ms pre-roll ring and skip ONNX completely! */
            memcpy(e->preroll[e->preroll_head], frame, sizeof(frame));
            e->preroll_head = (e->preroll_head + 1) % OWW_PREROLL_FRAMES;
            if (e->preroll_count < OWW_PREROLL_FRAMES) e->preroll_count++;
        }
    }
    return NULL;
}

static VoxWakeEngine *oww_create(void) {
    const OrtApi *ort = OrtGetApiBase()->GetApi(ORT_API_VERSION);
    if (!ort) return NULL;

    VoxWakeEngine *e = g_new0(VoxWakeEngine, 1);
    e->ort = ort;
    OrtStatus *st = ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "volly-wake", &e->env);
    if (st) {
        ort->ReleaseStatus(st);
        g_free(e);
        return NULL;
    }
    st = ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &e->mem_info);
    if (st) {
        ort->ReleaseStatus(st);
        ort->ReleaseEnv(e->env);
        g_free(e);
        return NULL;
    }
    g_mutex_init(&e->lock);
    g_cond_init(&e->cond);
    atomic_init(&e->active, false);
    return e;
}

static void oww_stop(VoxWakeEngine *e) {
    if (!e) return;
    if (!atomic_exchange(&e->active, false)) return;

    if (e->audio) {
        vox_audio_backend()->stop(e->audio);
        e->audio = NULL;
    }
    g_mutex_lock(&e->lock);
    g_cond_signal(&e->cond);
    g_mutex_unlock(&e->lock);

    if (e->worker) {
        g_thread_join(e->worker);
        e->worker = NULL;
    }
}

static bool oww_start(VoxWakeEngine *e, const VoxConfig *cfg, VoxWakeTriggerCb cb, void *userdata) {
    if (!e || !cfg || !cfg->wake_enabled) return false;
    if (g_strcmp0(vox_audio_backend()->name, "none") == 0) return false;

    oww_stop(e);
    if (!load_models(e, cfg)) return false;

    g_mutex_lock(&e->lock);
    e->pcm_len       = 0;
    e->mel_frames      = 0;
    e->mel_since_emb   = 0;
    e->emb_frames      = 0;
    e->preroll_head    = 0;
    e->preroll_count   = 0;
    e->hangover_frames = 0;
    /* Calibrate wake RMS pre-gate 8 dB below user's [audio] noise_gate_db (clamped [-54..-38] dB)
     * so room/fan noise sleeps cleanly while even a soft whisper of "Hey Volly" opens instantly!
     */
    double gate_db     = CLAMP(cfg->audio_noise_gate_db - 8.0, -54.0, -38.0);
    e->gate_min_rms    = (float)pow(10.0, gate_db / 20.0);
    e->threshold       = cfg->wake_threshold;
    e->cooldown_ms   = cfg->wake_cooldown_ms;
    e->on_wake       = cb;
    e->userdata      = userdata;
    g_mutex_unlock(&e->lock);

    atomic_store(&e->active, true);
    e->audio = vox_audio_backend()->start(on_wake_audio, e);
    if (!e->audio) {
        atomic_store(&e->active, false);
        return false;
    }

    e->worker = g_thread_new("volly-wake", wake_worker_thread, e);
    return true;
}

static void oww_destroy(VoxWakeEngine *e) {
    if (!e) return;
    oww_stop(e);
    release_models(e);
    if (e->mem_info) e->ort->ReleaseMemoryInfo(e->mem_info);
    if (e->env)      e->ort->ReleaseEnv(e->env);
    g_mutex_clear(&e->lock);
    g_cond_clear(&e->cond);
    g_free(e);
}

static bool oww_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (!cfg || !cfg->wake_enabled) {
        snprintf(detail_out, detail_cap, "opt-in off ([wake] enabled = false — 0.00%% idle CPU)");
        return true;
    }
    g_autofree char *dir       = vox_wake_models_dir();
    g_autofree char *mel_path  = g_build_filename(dir, "melspectrogram.onnx", NULL);
    g_autofree char *emb_path  = g_build_filename(dir, "embedding_model.onnx", NULL);
    g_autofree char *wake_path = resolve_wake_model_path(cfg->wake_model);

    bool ok_mel  = g_file_test(mel_path, G_FILE_TEST_EXISTS);
    bool ok_emb  = g_file_test(emb_path, G_FILE_TEST_EXISTS);
    bool ok_wake = wake_path && g_file_test(wake_path, G_FILE_TEST_EXISTS);

    if (!ok_mel || !ok_emb || !ok_wake) {
        snprintf(detail_out, detail_cap, "missing ONNX models in %s (run: volly wake setup %s)",
                 dir, cfg->wake_model ? cfg->wake_model : "hey_jarvis");
        return false;
    }
    snprintf(detail_out, detail_cap, "openWakeWord ready (model=%s | threshold=%.2f | auto_stop=%dms)",
             cfg->wake_model ? cfg->wake_model : "hey_jarvis",
             cfg->wake_threshold,
             cfg->auto_stop_enabled ? cfg->auto_stop_silence_ms : 0);
    return true;
}

static const VoxWakeBackend kOpenWakeWord = {
    .name         = "openwakeword",
    .create       = oww_create,
    .start        = oww_start,
    .stop         = oww_stop,
    .destroy      = oww_destroy,
    .check_health = oww_check_health,
};

const VoxWakeBackend *vox_wake_backend(void) {
    return &kOpenWakeWord;
}
