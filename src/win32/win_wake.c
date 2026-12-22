/* Native Windows openWakeWord ("Hey Volly") Voice Activation Engine in strict C17.
 * Dynamically loads `onnxruntime.dll` via LoadLibraryW so volly.exe runs cleanly even if
 * ONNX Runtime or wake models are omitted, and uses WASAPI 16 kHz mono capture when enabled.
 */
#define WIN32_LEAN_AND_MEAN

#include "win_wake.h"
#include "win_audio.h"
#include "win_gpu.h"
#include "core/volly_base.h"
#ifdef VOLLY_HAS_MTMD
  #include "core/volly_gemma_ctx.h"
#endif

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#if defined(__has_include)
  #if __has_include(<onnxruntime_c_api.h>)
    #define VOLLY_WIN_HAS_ORT 1
    #include <onnxruntime_c_api.h>
  #endif
#endif

#ifdef VOLLY_WIN_HAS_ORT

#define OWW_FRAME_SAMPLES 1280 /* 80 ms @ 16 kHz */
#define OWW_MEL_BINS      32
#define OWW_MEL_WINDOW    76
#define OWW_MEL_STEP      8
#define OWW_MEL_CAP       160
#define OWW_EMB_DIM       96
#define OWW_EMB_WINDOW    16
#define OWW_PCM_RING_CAP  (OWW_FRAME_SAMPLES * 8)
#define OWW_HIST_SAMPLES  (16000 * 2) /* 2.0 s rolling PCM history for Stage-2 Gemma 4 verification */

typedef const OrtApiBase *(ORT_API_CALL *OrtGetApiBaseFn)(void);

struct VollyWinWake {
    HMODULE                ort_dll;
    const OrtApi          *ort;
    OrtEnv                *env;
    OrtMemoryInfo         *mem_info;
    OrtSession            *mel_sess;
    OrtSession            *emb_sess;
    OrtSession            *wake_sess;
    char                  *mel_in;
    char                  *mel_out;
    char                  *emb_in;
    char                  *emb_out;
    char                  *wake_in;
    char                  *wake_out;
    char                   loaded_model[128];

    VollyWinAudio         *audio;
    HANDLE                 worker;
    CRITICAL_SECTION       lock;
    CONDITION_VARIABLE     cond;
    atomic_bool            active;

    float                  pcm_ring[OWW_PCM_RING_CAP];
    size_t                 pcm_len;

    float                  hist_ring[OWW_HIST_SAMPLES];
    size_t                 hist_head;
    size_t                 hist_filled;

    float                  mel_buf[OWW_MEL_CAP * OWW_MEL_BINS];
    size_t                 mel_frames;
    size_t                 mel_since_emb;

    float                  emb_buf[OWW_EMB_WINDOW * OWW_EMB_DIM];
    size_t                 emb_frames;

    const VollyConfig     *cfg_ref;
    double                 threshold;
    int                    cooldown_ms;
    int                    hit_streak;
    int64_t                last_trigger_us;
    int64_t                last_reject_us;
    VollyWinWakeTriggerFn  on_trigger;
    void                  *userdata;
};

static void ort_release_if_err(const OrtApi *ort, OrtStatus *st) {
    if (st) ort->ReleaseStatus(st);
}

static bool file_exists_w(const wchar_t *path) {
    if (!path || !*path) return false;
    DWORD attr = GetFileAttributesW(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void get_exe_dir_w(wchar_t *out, size_t cap) {
    out[0] = L'\0';
    DWORD n = GetModuleFileNameW(NULL, out, (DWORD)cap);
    if (n == 0 || n >= cap) { out[0] = L'\0'; return; }
    wchar_t *slash = wcsrchr(out, L'\\');
    if (slash) *slash = L'\0';
}

static bool find_wake_file_w(const wchar_t *filename, wchar_t *out, size_t cap) {
    wchar_t base[MAX_PATH];

    /* 1. %LOCALAPPDATA%\volly\models\wake\<file> */
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    if (n > 0 && n < MAX_PATH - 48) {
        swprintf(out, cap, L"%ls\\volly\\models\\wake\\%ls", base, filename);
        if (file_exists_w(out)) return true;

        /* 2. %LOCALAPPDATA%\volly\wake\<file> */
        swprintf(out, cap, L"%ls\\volly\\wake\\%ls", base, filename);
        if (file_exists_w(out)) return true;
    }

    /* 3. Portable ZIP sibling: <exe_dir>\models\wake\<file> */
    get_exe_dir_w(base, MAX_PATH);
    if (base[0]) {
        swprintf(out, cap, L"%ls\\models\\wake\\%ls", base, filename);
        if (file_exists_w(out)) return true;
        swprintf(out, cap, L"%ls\\wake\\%ls", base, filename);
        if (file_exists_w(out)) return true;
    }
    return false;
}

static bool resolve_wake_model_w(const char *spec, wchar_t *out, size_t cap) {
    if (!spec || !*spec) spec = "hey_volly";
    wchar_t wspec[260];
    int n = MultiByteToWideChar(CP_UTF8, 0, spec, -1, wspec, 260);
    if (n <= 0) return false;

    /* Absolute path? */
    if ((wspec[0] && wspec[1] == L':') || (wspec[0] == L'\\' && wspec[1] == L'\\')) {
        wcsncpy(out, wspec, cap - 1);
        out[cap - 1] = L'\0';
        return file_exists_w(out);
    }

    size_t len = wcslen(wspec);
    if (len > 5 && _wcsicmp(wspec + len - 5, L".onnx") == 0) {
        return find_wake_file_w(wspec, out, cap);
    }

    wchar_t cand[280];
    swprintf(cand, 280, L"%ls.onnx", wspec);
    if (find_wake_file_w(cand, out, cap)) return true;

    swprintf(cand, 280, L"%ls_v0.1.onnx", wspec);
    return find_wake_file_w(cand, out, cap);
}

static char *session_io_name(const OrtApi *ort, OrtSession *sess, bool is_input) {
    OrtAllocator *alloc = NULL;
    OrtStatus *st = ort->GetAllocatorWithDefaultOptions(&alloc);
    if (st) { ort->ReleaseStatus(st); return NULL; }
    char *raw = NULL;
    st = is_input
        ? ort->SessionGetInputName(sess, 0, alloc, &raw)
        : ort->SessionGetOutputName(sess, 0, alloc, &raw);
    if (st) { ort->ReleaseStatus(st); return NULL; }
    char *copy = volly_strdup(raw);
    ort_release_if_err(ort, ort->AllocatorFree(alloc, raw));
    return copy;
}

static OrtSession *load_ort_session_w(const OrtApi *ort, OrtEnv *env, const wchar_t *path) {
    if (!file_exists_w(path)) return NULL;
    OrtSessionOptions *opts = NULL;
    OrtStatus *st = ort->CreateSessionOptions(&opts);
    if (st) { ort->ReleaseStatus(st); return NULL; }
    ort_release_if_err(ort, ort->SetIntraOpNumThreads(opts, 1));
    ort_release_if_err(ort, ort->SetInterOpNumThreads(opts, 1));
    ort_release_if_err(ort, ort->SetSessionGraphOptimizationLevel(opts, ORT_ENABLE_BASIC));

    OrtSession *sess = NULL;
    st = ort->CreateSession(env, path, opts, &sess);
    ort->ReleaseSessionOptions(opts);
    if (st) {
        volly_win_log("wake: CreateSession failed (%s)", ort->GetErrorMessage(st));
        ort->ReleaseStatus(st);
        return NULL;
    }
    return sess;
}

static void release_models(VollyWinWake *w) {
    if (!w || !w->ort) return;
    if (w->mel_sess)  { w->ort->ReleaseSession(w->mel_sess);  w->mel_sess  = NULL; }
    if (w->emb_sess)  { w->ort->ReleaseSession(w->emb_sess);  w->emb_sess  = NULL; }
    if (w->wake_sess) { w->ort->ReleaseSession(w->wake_sess); w->wake_sess = NULL; }
    free(w->mel_in);   w->mel_in   = NULL;
    free(w->mel_out);  w->mel_out  = NULL;
    free(w->emb_in);   w->emb_in   = NULL;
    free(w->emb_out);  w->emb_out  = NULL;
    free(w->wake_in);  w->wake_in  = NULL;
    free(w->wake_out); w->wake_out = NULL;
    w->loaded_model[0] = '\0';
}

static bool ensure_models_loaded(VollyWinWake *w, const VollyConfig *cfg) {
    const char *spec = (cfg && cfg->wake_model && *cfg->wake_model) ? cfg->wake_model : "hey_volly";
    if (w->mel_sess && w->emb_sess && w->wake_sess && strcmp(w->loaded_model, spec) == 0) {
        return true;
    }
    release_models(w);

    wchar_t mel_path[MAX_PATH], emb_path[MAX_PATH], wake_path[MAX_PATH];
    if (!find_wake_file_w(L"melspectrogram.onnx", mel_path, MAX_PATH) ||
        !find_wake_file_w(L"embedding_model.onnx", emb_path, MAX_PATH) ||
        !resolve_wake_model_w(spec, wake_path, MAX_PATH)) {
        volly_win_log("wake: ONNX wake models missing for '%s' (expected melspectrogram.onnx, embedding_model.onnx, %s.onnx)", spec, spec);
        return false;
    }

    w->mel_sess  = load_ort_session_w(w->ort, w->env, mel_path);
    w->emb_sess  = load_ort_session_w(w->ort, w->env, emb_path);
    w->wake_sess = load_ort_session_w(w->ort, w->env, wake_path);
    if (!w->mel_sess || !w->emb_sess || !w->wake_sess) {
        release_models(w);
        return false;
    }

    w->mel_in   = session_io_name(w->ort, w->mel_sess,  true);
    w->mel_out  = session_io_name(w->ort, w->mel_sess,  false);
    w->emb_in   = session_io_name(w->ort, w->emb_sess,  true);
    w->emb_out  = session_io_name(w->ort, w->emb_sess,  false);
    w->wake_in  = session_io_name(w->ort, w->wake_sess, true);
    w->wake_out = session_io_name(w->ort, w->wake_sess, false);
    if (!w->mel_in || !w->mel_out || !w->emb_in || !w->emb_out || !w->wake_in || !w->wake_out) {
        release_models(w);
        return false;
    }

    volly_strlcpy(w->loaded_model, spec, sizeof(w->loaded_model));
    volly_win_log("wake: loaded ONNX openWakeWord models for '%s'", spec);
    return true;
}

static bool run_stage_mel(VollyWinWake *w, const float frame[OWW_FRAME_SAMPLES]) {
    float scaled[OWW_FRAME_SAMPLES];
    for (size_t i = 0; i < OWW_FRAME_SAMPLES; i++) scaled[i] = frame[i] * 32768.0f;

    int64_t dims[2] = { 1, OWW_FRAME_SAMPLES };
    OrtValue *in_val = NULL;
    OrtStatus *st = w->ort->CreateTensorWithDataAsOrtValue(
        w->mem_info, scaled, sizeof(scaled), dims, 2, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { w->ort->ReleaseStatus(st); return false; }

    const char *in_names[1]  = { w->mel_in };
    const char *out_names[1] = { w->mel_out };
    OrtValue *out_val = NULL;
    st = w->ort->Run(w->mel_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    w->ort->ReleaseValue(in_val);
    if (st) { w->ort->ReleaseStatus(st); return false; }

    OrtTensorTypeAndShapeInfo *info = NULL;
    size_t elem_count = 0;
    OrtStatus *ist = w->ort->GetTensorTypeAndShape(out_val, &info);
    if (!ist && info) {
        ort_release_if_err(w->ort, w->ort->GetTensorShapeElementCount(info, &elem_count));
        w->ort->ReleaseTensorTypeAndShapeInfo(info);
    } else if (ist) {
        w->ort->ReleaseStatus(ist);
    }

    float *mel_data = NULL;
    st = w->ort->GetTensorMutableData(out_val, (void **)&mel_data);
    if (st || !mel_data || elem_count < OWW_MEL_BINS) {
        if (st) w->ort->ReleaseStatus(st);
        w->ort->ReleaseValue(out_val);
        return false;
    }

    size_t new_frames = elem_count / OWW_MEL_BINS;
    if (w->mel_frames + new_frames > OWW_MEL_CAP) {
        size_t drop = (w->mel_frames + new_frames) - OWW_MEL_CAP;
        if (drop >= w->mel_frames) {
            w->mel_frames = 0;
        } else {
            memmove(w->mel_buf, w->mel_buf + drop * OWW_MEL_BINS,
                    (w->mel_frames - drop) * OWW_MEL_BINS * sizeof(float));
            w->mel_frames -= drop;
        }
    }
    for (size_t f = 0; f < new_frames && w->mel_frames < OWW_MEL_CAP; f++) {
        float *dst = w->mel_buf + w->mel_frames * OWW_MEL_BINS;
        const float *src = mel_data + f * OWW_MEL_BINS;
        for (size_t b = 0; b < OWW_MEL_BINS; b++) dst[b] = src[b] / 10.0f + 2.0f;
        w->mel_frames++;
        w->mel_since_emb++;
    }
    w->ort->ReleaseValue(out_val);
    return true;
}

static bool run_stage_embedding(VollyWinWake *w) {
    if (w->mel_frames < OWW_MEL_WINDOW) return false;
    float *win = w->mel_buf + (w->mel_frames - OWW_MEL_WINDOW) * OWW_MEL_BINS;
    int64_t dims[4] = { 1, OWW_MEL_WINDOW, OWW_MEL_BINS, 1 };
    OrtValue *in_val = NULL;
    OrtStatus *st = w->ort->CreateTensorWithDataAsOrtValue(
        w->mem_info, win, OWW_MEL_WINDOW * OWW_MEL_BINS * sizeof(float),
        dims, 4, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { w->ort->ReleaseStatus(st); return false; }

    const char *in_names[1]  = { w->emb_in };
    const char *out_names[1] = { w->emb_out };
    OrtValue *out_val = NULL;
    st = w->ort->Run(w->emb_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    w->ort->ReleaseValue(in_val);
    if (st) { w->ort->ReleaseStatus(st); return false; }

    float *emb_data = NULL;
    st = w->ort->GetTensorMutableData(out_val, (void **)&emb_data);
    if (st || !emb_data) {
        if (st) w->ort->ReleaseStatus(st);
        w->ort->ReleaseValue(out_val);
        return false;
    }

    if (w->emb_frames >= OWW_EMB_WINDOW) {
        memmove(w->emb_buf, w->emb_buf + OWW_EMB_DIM,
                (OWW_EMB_WINDOW - 1) * OWW_EMB_DIM * sizeof(float));
        w->emb_frames = OWW_EMB_WINDOW - 1;
    }
    memcpy(w->emb_buf + w->emb_frames * OWW_EMB_DIM, emb_data, OWW_EMB_DIM * sizeof(float));
    w->emb_frames++;
    w->ort->ReleaseValue(out_val);
    return true;
}

static float run_stage_wake(VollyWinWake *w) {
    if (w->emb_frames < OWW_EMB_WINDOW) return 0.0f;
    int64_t dims[3] = { 1, OWW_EMB_WINDOW, OWW_EMB_DIM };
    OrtValue *in_val = NULL;
    OrtStatus *st = w->ort->CreateTensorWithDataAsOrtValue(
        w->mem_info, w->emb_buf, OWW_EMB_WINDOW * OWW_EMB_DIM * sizeof(float),
        dims, 3, ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT, &in_val
    );
    if (st) { w->ort->ReleaseStatus(st); return 0.0f; }

    const char *in_names[1]  = { w->wake_in };
    const char *out_names[1] = { w->wake_out };
    OrtValue *out_val = NULL;
    st = w->ort->Run(w->wake_sess, NULL, in_names, (const OrtValue *const *)&in_val, 1, out_names, 1, &out_val);
    w->ort->ReleaseValue(in_val);
    if (st) { w->ort->ReleaseStatus(st); return 0.0f; }

    float score = 0.0f;
    float *out_data = NULL;
    st = w->ort->GetTensorMutableData(out_val, (void **)&out_data);
    if (!st && out_data) score = out_data[0];
    else if (st) w->ort->ReleaseStatus(st);
    w->ort->ReleaseValue(out_val);
    return score;
}

static void on_wake_pcm(const float *samples, size_t count, void *userdata) {
    VollyWinWake *w = (VollyWinWake *)userdata;
    if (!w || !atomic_load(&w->active) || !samples || count == 0) return;

    EnterCriticalSection(&w->lock);
    for (size_t i = 0; i < count; i++) {
        w->hist_ring[w->hist_head] = samples[i];
        w->hist_head = (w->hist_head + 1) % OWW_HIST_SAMPLES;
    }
    w->hist_filled = (w->hist_filled + count < OWW_HIST_SAMPLES) ? (w->hist_filled + count) : OWW_HIST_SAMPLES;

    size_t space = (w->pcm_len < OWW_PCM_RING_CAP) ? (OWW_PCM_RING_CAP - w->pcm_len) : 0;
    size_t take  = (count < space) ? count : space;
    if (take > 0) {
        memcpy(w->pcm_ring + w->pcm_len, samples, take * sizeof(float));
        w->pcm_len += take;
    }
    if (w->pcm_len >= OWW_FRAME_SAMPLES) {
        WakeConditionVariable(&w->cond);
    }
    LeaveCriticalSection(&w->lock);
}

static size_t copy_win_hist_locked(const VollyWinWake *w, float *dst) {
    size_t n = w->hist_filled;
    if (n == 0) return 0;
    size_t start = (w->hist_head + OWW_HIST_SAMPLES - n) % OWW_HIST_SAMPLES;
    size_t first = (n < OWW_HIST_SAMPLES - start) ? n : (OWW_HIST_SAMPLES - start);
    memcpy(dst, w->hist_ring + start, first * sizeof(float));
    if (n > first) memcpy(dst + first, w->hist_ring, (n - first) * sizeof(float));
    return n;
}

static DWORD WINAPI wake_worker_proc(LPVOID arg) {
    VollyWinWake *w = (VollyWinWake *)arg;
    float frame[OWW_FRAME_SAMPLES];
    float *snap_2s = (float *)calloc(OWW_HIST_SAMPLES, sizeof(float));

    while (atomic_load(&w->active)) {
        EnterCriticalSection(&w->lock);
        while (atomic_load(&w->active) && w->pcm_len < OWW_FRAME_SAMPLES) {
            SleepConditionVariableCS(&w->cond, &w->lock, 250);
        }
        if (!atomic_load(&w->active)) {
            LeaveCriticalSection(&w->lock);
            break;
        }
        memcpy(frame, w->pcm_ring, OWW_FRAME_SAMPLES * sizeof(float));
        w->pcm_len -= OWW_FRAME_SAMPLES;
        if (w->pcm_len > 0) {
            memmove(w->pcm_ring, w->pcm_ring + OWW_FRAME_SAMPLES, w->pcm_len * sizeof(float));
        }
        LeaveCriticalSection(&w->lock);

        if (!run_stage_mel(w, frame)) continue;
        while (w->mel_frames >= OWW_MEL_WINDOW && w->mel_since_emb >= OWW_MEL_STEP) {
            w->mel_since_emb -= OWW_MEL_STEP;
            if (!run_stage_embedding(w)) break;
            float score = run_stage_wake(w);
            if ((double)score >= w->threshold) {
                w->hit_streak++;
            } else {
                w->hit_streak = 0;
                continue;
            }
            if (w->hit_streak < 2 && score < 0.90f) continue;

            int64_t now = volly_time_monotonic_us();
            if (now - w->last_trigger_us < (int64_t)w->cooldown_ms * 1000LL) continue;
            if (now - w->last_reject_us  < 900000LL) continue;

            bool confirmed = true;
#ifdef VOLLY_HAS_MTMD
            if (snap_2s && w->cfg_ref && w->cfg_ref->wake_verify_audio) {
                EnterCriticalSection(&w->lock);
                size_t snap_n = copy_win_hist_locked(w, snap_2s);
                LeaveCriticalSection(&w->lock);
                if (snap_n >= 4800) {
                    char heard[128] = {0};
                    double v_ms = 0.0;
                    VollyWakeVerifyResult vr = volly_gemma_verify_wake_audio(
                        w->cfg_ref, w->loaded_model, snap_2s, snap_n, heard, sizeof(heard), &v_ms
                    );
                    if (vr == VOLLY_WAKE_VERIFY_REJECTED) {
                        volly_win_log("wake: REJECTED by Gemma 4 gate (oww=%.2f, heard=\"%s\", %.0f ms)",
                                      (double)score, heard, v_ms);
                        w->last_reject_us = volly_time_monotonic_us();
                        w->hit_streak     = 0;
                        w->mel_frames     = 0;
                        w->mel_since_emb  = 0;
                        w->emb_frames     = 0;
                        confirmed         = false;
                    } else if (vr == VOLLY_WAKE_VERIFY_CONFIRMED) {
                        volly_win_log("wake: CONFIRMED by Gemma 4 gate (oww=%.2f, heard=\"%s\", %.0f ms)",
                                      (double)score, heard, v_ms);
                    } else {
                        double strict_thr = (w->threshold + 0.14 > 0.78) ? (w->threshold + 0.14) : 0.78;
                        if (w->hit_streak < 3 && (double)score < strict_thr) confirmed = false;
                    }
                }
            }
#else
            (void)copy_win_hist_locked;
#endif
            if (!confirmed) break;

            w->last_trigger_us = volly_time_monotonic_us();
            w->hit_streak      = 0;
            w->mel_frames      = 0;
            w->mel_since_emb   = 0;
            w->emb_frames      = 0;
            volly_win_log("wake: TRIGGERED score=%.3f (threshold=%.2f)", (double)score, w->threshold);
            if (w->on_trigger) w->on_trigger(score, w->userdata);
            break;
        }
    }
    free(snap_2s);
    return 0;
}

VollyWinWake *volly_win_wake_create(void) {
    HMODULE dll = LoadLibraryW(L"onnxruntime.dll");
    if (!dll) {
        wchar_t dir[MAX_PATH], full[MAX_PATH];
        get_exe_dir_w(dir, MAX_PATH);
        if (dir[0]) {
            swprintf(full, MAX_PATH, L"%ls\\onnxruntime.dll", dir);
            dll = LoadLibraryW(full);
        }
    }
    if (!dll) {
        volly_win_log("wake: onnxruntime.dll not found — voice activation disabled");
        return NULL;
    }

    OrtGetApiBaseFn get_base = NULL;
    FARPROC sym = GetProcAddress(dll, "OrtGetApiBase");
    if (sym) memcpy(&get_base, &sym, sizeof(get_base));
    if (!get_base) {
        volly_win_log("wake: OrtGetApiBase missing from onnxruntime.dll");
        FreeLibrary(dll);
        return NULL;
    }

    const OrtApiBase *base = get_base();
    const OrtApi *ort = base ? base->GetApi(17) : NULL;
    if (!ort && base) ort = base->GetApi(ORT_API_VERSION);
    if (!ort) {
        volly_win_log("wake: compatible OrtApi version unavailable");
        FreeLibrary(dll);
        return NULL;
    }

    VollyWinWake *w = (VollyWinWake *)calloc(1, sizeof(VollyWinWake));
    if (!w) { FreeLibrary(dll); return NULL; }
    w->ort_dll = dll;
    w->ort     = ort;

    OrtStatus *st = ort->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "volly-win-wake", &w->env);
    if (st) {
        ort->ReleaseStatus(st);
        FreeLibrary(dll);
        free(w);
        return NULL;
    }
    st = ort->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &w->mem_info);
    if (st) {
        ort->ReleaseStatus(st);
        ort->ReleaseEnv(w->env);
        FreeLibrary(dll);
        free(w);
        return NULL;
    }
    InitializeCriticalSection(&w->lock);
    InitializeConditionVariable(&w->cond);
    atomic_init(&w->active, false);
    volly_win_log("wake: ONNX Runtime initialized (%s)", base->GetVersionString());
    return w;
}

bool volly_win_wake_start(
    VollyWinWake         *w,
    const VollyConfig    *cfg,
    const char           *mic_device,
    VollyWinWakeTriggerFn on_trigger,
    void                 *userdata
) {
    if (!w || !cfg || !cfg->wake_enabled) return false;
    volly_win_wake_stop(w);
    if (!ensure_models_loaded(w, cfg)) return false;

    EnterCriticalSection(&w->lock);
    w->pcm_len       = 0;
    w->hist_head     = 0;
    w->hist_filled   = 0;
    w->mel_frames    = 0;
    w->mel_since_emb = 0;
    w->emb_frames    = 0;
    w->hit_streak    = 0;
    w->cfg_ref       = cfg;
    w->threshold     = (cfg->wake_threshold > 0.05 && cfg->wake_threshold < 0.99) ? cfg->wake_threshold : 0.60;
    w->cooldown_ms   = (cfg->wake_cooldown_ms >= 500) ? cfg->wake_cooldown_ms : 2500;
    w->on_trigger    = on_trigger;
    w->userdata      = userdata;
    LeaveCriticalSection(&w->lock);

    atomic_store(&w->active, true);
    w->audio = volly_win_audio_start(mic_device, on_wake_pcm, w);
    if (!w->audio) {
        atomic_store(&w->active, false);
        volly_win_log("wake: failed to open WASAPI mic for wake listener");
        return false;
    }

    w->worker = CreateThread(NULL, 0, wake_worker_proc, w, 0, NULL);
    if (!w->worker) {
        volly_win_audio_stop(w->audio);
        w->audio = NULL;
        atomic_store(&w->active, false);
        return false;
    }
    volly_win_log("wake: listening for '%s' (threshold=%.2f)", w->loaded_model, w->threshold);
    return true;
}

void volly_win_wake_stop(VollyWinWake *w) {
    if (!w) return;
    if (!atomic_exchange(&w->active, false)) return;

    if (w->audio) {
        volly_win_audio_stop(w->audio);
        w->audio = NULL;
    }
    EnterCriticalSection(&w->lock);
    WakeAllConditionVariable(&w->cond);
    LeaveCriticalSection(&w->lock);

    if (w->worker) {
        WaitForSingleObject(w->worker, 2500);
        CloseHandle(w->worker);
        w->worker = NULL;
    }
}

bool volly_win_wake_is_running(const VollyWinWake *w) {
    return w && atomic_load(&w->active);
}

void volly_win_wake_destroy(VollyWinWake *w) {
    if (!w) return;
    volly_win_wake_stop(w);
    release_models(w);
    if (w->mem_info) w->ort->ReleaseMemoryInfo(w->mem_info);
    if (w->env)      w->ort->ReleaseEnv(w->env);
    DeleteCriticalSection(&w->lock);
    if (w->ort_dll) FreeLibrary(w->ort_dll);
    free(w);
}

#else /* Built without onnxruntime_c_api.h in include path */

VollyWinWake *volly_win_wake_create(void) {
    volly_win_log("wake: built without onnxruntime_c_api.h — wake engine unavailable");
    return NULL;
}
bool volly_win_wake_start(VollyWinWake *w, const VollyConfig *cfg, const char *mic, VollyWinWakeTriggerFn cb, void *ud) {
    (void)w; (void)cfg; (void)mic; (void)cb; (void)ud;
    return false;
}
void volly_win_wake_stop(VollyWinWake *w) { (void)w; }
bool volly_win_wake_is_running(const VollyWinWake *w) { (void)w; return false; }
void volly_win_wake_destroy(VollyWinWake *w) { (void)w; }

#endif
