/* Volly for Windows — Native C17 Single-Binary Entrypoint (src/win32/win_main.c).
 *
 * Unifies:
 *  - Pure-C17 portable `src/core/` (config, prompts, voice commands, history, spring physics, glow)
 *  - Unified Gemma 4 Audio + LLM engine (`volly_gemma_ctx` via llama.cpp + libmtmd)
 *  - Native WASAPI 16 kHz mic capture (`win_audio`)
 *  - Native CPU-only ONNX "Hey Volly" Wake-Word listener (`win_wake`) + Auto-Stop on Silence
 *  - OS-level RegisterHotKey + AltGr-safe WH_KEYBOARD_LL chord hotkeys (`win_hotkeys`)
 *  - Active-window App-Aware SendInput delivery (`win_deliver`)
 *  - 3-layer windowed/fullscreen/DXGI Game Guard (`win_game_guard`) -> 0 MB VRAM while gaming!
 *  - 144 Hz DirectComposition + Direct2D + DirectWrite GPU HUD, History Picker & Quick Settings
 */
#define WIN32_LEAN_AND_MEAN

#include "core/volly_audio_dsp.h"
#include "core/volly_base.h"
#include "core/volly_config.h"
#include "core/volly_hallucination.h"
#include "core/volly_history.h"
#include "core/volly_media.h"
#include "core/volly_prompt.h"
#include "core/volly_voice_cmd.h"
#ifdef VOLLY_HAS_LLAMA
  #include "core/volly_gemma_ctx.h"
#endif

#include "win_audio.h"
#include "win_deliver.h"
#include "win_game_guard.h"
#include "win_gpu.h"
#include "win_hotkeys.h"
#include "win_hud.h"
#include "win_picker.h"
#include "win_settings.h"
#include "win_tray.h"
#include "win_wake.h"

#include <math.h>
#include <shellapi.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define GUARD_TIMER_ID         2
#define GUARD_INTERVAL_MS      3000
#define WM_VOLLY_HUD_LEVEL     (WM_APP + 201)
#define WM_VOLLY_HUD_CAPTION   (WM_APP + 202)
#define WM_VOLLY_JOB_DONE      (WM_APP + 203)
#define WM_VOLLY_HUD_KINETIC   (WM_APP + 204)
#define WM_VOLLY_WAKE_TRIGGER  (WM_APP + 205)
#define WM_VOLLY_AUTO_STOP     (WM_APP + 206)
#define WM_VOLLY_BG_CHUNK      (WM_APP + 207)
#define WIN_CHUNK_POLL_SAMPLES (VOLLY_WIN_SAMPLE_RATE / 5) /* 200 ms */

typedef struct {
    size_t count;
    char   words[28][64];
    float  u_start[28];
    float  u_peak[28];
    float  u_end[28];
} WinKineticMsg;

typedef enum {
    WIN_STATE_IDLE = 0,
    WIN_STATE_RECORDING,
    WIN_STATE_PROCESSING,
} WinState;

typedef struct {
    HINSTANCE        hinst;
    HWND             msg_hwnd;
    VollyWinHud     *hud;
    VollyWinWake    *wake;
    char             wake_mic_bound[128];
    VollyConfig      cfg;
    char            *cfg_path;
    char            *ram_hist_path;
    char            *disk_hist_path;
    char             active_lang[16];
    char             active_mic[128];
    VollyWinMicInfo  tray_mics[VOLLY_WIN_MAX_MICS];
    size_t           tray_mic_count;

    WinState         state;
    bool             manual_game_mode;
    bool             auto_game_mode;
    bool             model_loaded;
    bool             paused;
    bool             voice_edit_active;
    bool             auto_submit_armed;
    bool             wake_session;
    char            *edit_selection;
    char            *pause_buffer;
    char             last_sentence[200];
    int64_t          last_activity_us;

    /* Auto-stop on silence tracking (accessed on WASAPI callback thread under pcm_lock) */
    int64_t          rec_start_us;
    int64_t          last_speech_us;
    bool             speech_heard;
    atomic_bool      auto_stop_posted;

    VollyMutex       pcm_lock;
    VollyWinAudio   *audio;
    float           *pcm;
    size_t           pcm_len;
    size_t           pcm_cap;
    size_t           max_samples;

    /* 3-zone smart pause-based background chunking (matches Linux asr_gemma4.c!) */
    size_t           committed_samples;
    size_t           last_chunk_check_samples;
    size_t           pending_split_sample;
    const char      *pending_split_reason;
    char            *committed_text;
    bool             chunk_running;
    bool             chunk_queued;
    HANDLE           chunk_thread;

    atomic_bool      cancel_req;
    atomic_bool      preview_active;
    atomic_bool      hud_level_pending;
    atomic_int       hud_level_milli;
    HANDLE           preview_thread;
    HANDLE           worker_thread;
} WinApp;

static WinApp g_app;

static void sync_wake_listener(void);

static void update_tray_tooltip(void) {
    wchar_t tip[128];
    if (g_app.state == WIN_STATE_RECORDING) {
        swprintf(tip, 128, L"Volly — Recording (%hs)...", g_app.active_lang);
    } else if (g_app.state == WIN_STATE_PROCESSING) {
        swprintf(tip, 128, L"Volly — Polishing (%hs)...", g_app.active_lang);
    } else if (g_app.manual_game_mode || g_app.auto_game_mode) {
        swprintf(tip, 128, L"Volly — Game Mode (0 MB VRAM)");
    } else if (volly_win_wake_is_running(g_app.wake)) {
        swprintf(tip, 128, L"Volly — Ready (%hs) | \"Hey Volly\" or RCtrl+RAlt", g_app.active_lang);
    } else {
        swprintf(tip, 128, L"Volly — Ready (%hs) | RCtrl+RAlt", g_app.active_lang);
    }
    volly_win_tray_set_tooltip(tip);
}

static void unload_models_now(void) {
#ifdef VOLLY_HAS_LLAMA
    volly_gemma_unload();
#endif
    g_app.model_loaded = false;
}

static void on_win_wake_triggered(float score, void *userdata) {
    WinApp *a = (WinApp *)userdata;
    if (!a || !a->msg_hwnd) return;
    PostMessageW(a->msg_hwnd, WM_VOLLY_WAKE_TRIGGER, (WPARAM)(int)(score * 1000.0f), 0);
}

static void sync_wake_listener(void) {
    if (!g_app.wake) return;
    bool want = g_app.cfg.wake_enabled
             && g_app.state == WIN_STATE_IDLE
             && !g_app.manual_game_mode
             && !g_app.auto_game_mode
             && !volly_win_settings_is_open()
             && !volly_win_picker_is_open();

    bool running = volly_win_wake_is_running(g_app.wake);
    bool mic_changed = strcmp(g_app.wake_mic_bound, g_app.active_mic) != 0;

    if (!want) {
        if (running) {
            volly_win_wake_stop(g_app.wake);
            update_tray_tooltip();
        }
        return;
    }

    if (!running || mic_changed) {
        if (volly_win_wake_start(g_app.wake, &g_app.cfg, g_app.active_mic, on_win_wake_triggered, &g_app)) {
            volly_strlcpy(g_app.wake_mic_bound, g_app.active_mic, sizeof(g_app.wake_mic_bound));
        }
        update_tray_tooltip();
    }
}

#ifdef VOLLY_HAS_LLAMA
static void post_hud_caption(const char *text) {
    if (!g_app.msg_hwnd) return;
    char *copy = volly_strdup(text ? text : "");
    if (copy && !PostMessageW(g_app.msg_hwnd, WM_VOLLY_HUD_CAPTION, 0, (LPARAM)copy)) {
        free(copy);
    }
}
#endif

/* Real-time WASAPI callback: updates HUD waveform level, appends 16 kHz mono PCM, checks auto-stop silence. */
static void on_win_pcm(const float *samples, size_t count, void *userdata) {
    WinApp *a = (WinApp *)userdata;
    if (!a || !samples || count == 0) return;

    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < count; i++) {
        float aabs = fabsf(samples[i]);
        if (aabs > peak) peak = aabs;
        sum_sq += (double)samples[i] * (double)samples[i];
    }
    float rms     = (float)sqrt(sum_sq / (double)count);
    double gain   = a->cfg.audio_gain > 0.1 ? a->cfg.audio_gain : 1.0;
    double rms_db = (rms  > 1e-6f) ? (20.0 * log10((double)rms  * gain)) : -90.0;
    double pk_db  = (peak > 1e-6f) ? (20.0 * log10((double)peak * gain)) : -90.0;
    double eff_db = rms_db * 0.55 + pk_db * 0.45;
    double span   = (a->cfg.audio_ceiling_db - a->cfg.audio_noise_gate_db);
    if (span < 10.0) span = 10.0;
    double norm   = (eff_db - a->cfg.audio_noise_gate_db) / span;
    if (norm < 0.0) norm = 0.0;
    if (norm > 1.0) norm = 1.0;
    norm = pow(norm, 0.80);

    atomic_store(&a->hud_level_milli, (int)(norm * 1000.0));
    if (!atomic_exchange(&a->hud_level_pending, true)) {
        PostMessageW(a->msg_hwnd, WM_VOLLY_HUD_LEVEL, 0, 0);
    }

    bool trigger_auto_stop = false;
    bool had_speech        = false;
    bool trigger_bg_chunk  = false;

    volly_mutex_lock(&a->pcm_lock);
    if (a->state == WIN_STATE_RECORDING) {
        size_t avail = (a->pcm_len < a->max_samples) ? (a->max_samples - a->pcm_len) : 0;
        size_t take  = (count < avail) ? count : avail;
        if (take > 0) {
            if (a->pcm_len + take > a->pcm_cap) {
                size_t nc = a->pcm_cap ? a->pcm_cap * 2 : (size_t)(VOLLY_WIN_SAMPLE_RATE * 8);
                while (nc < a->pcm_len + take) nc *= 2;
                if (nc > a->max_samples) nc = a->max_samples;
                float *nb = (float *)realloc(a->pcm, nc * sizeof(float));
                if (nb) {
                    a->pcm     = nb;
                    a->pcm_cap = nc;
                }
            }
            if (a->pcm && a->pcm_len + take <= a->pcm_cap) {
                memcpy(a->pcm + a->pcm_len, samples, take * sizeof(float));
                a->pcm_len += take;
            }
        }

        /* 3-zone smart pause-based background chunking (9-24s sentence pause, 24-32s aggressive breath, 32s cap) */
        if (!a->voice_edit_active && !a->chunk_running && !a->chunk_queued &&
            a->pcm_len > a->committed_samples &&
            a->pcm_len >= a->last_chunk_check_samples + WIN_CHUNK_POLL_SAMPLES) {
            a->last_chunk_check_samples = a->pcm_len;
            VollyChunkDecision cdec = volly_audio_chunker_check(
                a->pcm, a->pcm_len, a->committed_samples, VOLLY_WIN_SAMPLE_RATE, a->cfg.audio_noise_gate_db
            );
            if (cdec.should_split && cdec.split_sample > a->committed_samples) {
                a->pending_split_sample = cdec.split_sample;
                a->pending_split_reason = cdec.reason;
                a->chunk_queued         = true;
                trigger_bg_chunk        = true;
            }
        }

        /* Auto-Stop on Silence (matches Linux Volly hands-free ergonomics). */
        int64_t now = volly_time_monotonic_us();
        if (norm > 0.08) {
            a->speech_heard   = true;
            a->last_speech_us = now;
        }
        bool want_auto = (a->cfg.auto_stop_enabled || a->wake_session) && a->cfg.auto_stop_silence_ms >= 500;
        if (want_auto && !atomic_load(&a->auto_stop_posted)) {
            int64_t sil_us = (int64_t)a->cfg.auto_stop_silence_ms * 1000LL;
            if (a->speech_heard) {
                if ((now - a->last_speech_us) >= sil_us) {
                    trigger_auto_stop = true;
                    had_speech        = true;
                }
            } else if (a->wake_session) {
                int64_t no_speech_limit = (sil_us * 2 > 4500000LL) ? (sil_us * 2) : 4500000LL;
                if ((now - a->rec_start_us) >= no_speech_limit) {
                    trigger_auto_stop = true;
                    had_speech        = false;
                }
            }
        }
    }
    volly_mutex_unlock(&a->pcm_lock);

    if (trigger_bg_chunk) {
        PostMessageW(a->msg_hwnd, WM_VOLLY_BG_CHUNK, 0, 0);
    }
    if (trigger_auto_stop && !atomic_exchange(&a->auto_stop_posted, true)) {
        PostMessageW(a->msg_hwnd, WM_VOLLY_AUTO_STOP, (WPARAM)(had_speech ? 1 : 0), 0);
    }
}

#ifdef VOLLY_HAS_LLAMA
static float win_slice_energy(const float *pcm, size_t n, size_t s0, size_t s1, const VollyConfig *cfg) {
    if (!pcm || n == 0 || s1 <= s0) return 0.40f;
    if (s1 > n) s1 = n;
    double sum = 0.0;
    float  pk  = 0.0f;
    for (size_t i = s0; i < s1; i++) {
        float aabs = fabsf(pcm[i]);
        if (aabs > pk) pk = aabs;
        sum += (double)pcm[i] * (double)pcm[i];
    }
    double gain   = (cfg && cfg->audio_gain > 0.1) ? cfg->audio_gain : 1.0;
    double rms    = sqrt(sum / (double)(s1 - s0));
    double rms_db = (rms > 1e-6) ? (20.0 * log10(rms * gain)) : -90.0;
    double pk_db  = (pk  > 1e-6f) ? (20.0 * log10((double)pk * gain)) : -90.0;
    double eff_db = rms_db * 0.45 + pk_db * 0.55;
    double gate   = cfg ? cfg->audio_noise_gate_db : -32.0;
    double ceil_d = cfg ? cfg->audio_ceiling_db : -8.0;
    double span   = ceil_d - gate;
    if (span < 12.0) span = 12.0;
    double u = (eff_db - gate) / span;
    if (u < 0.0) u = 0.0;
    if (u > 1.0) u = 1.0;
    return (float)pow(u, 0.78);
}

static size_t win_find_speech_span(
    const float *pcm, size_t n, float min_rms, size_t *start_out, size_t *end_out
) {
    const size_t frame = VOLLY_WIN_SAMPLE_RATE / 20; /* 50 ms */
    size_t first = n, last = 0, active = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        double sq = 0.0;
        for (size_t i = 0; i < frame; i++) sq += (double)pcm[pos + i] * (double)pcm[pos + i];
        float r = (float)sqrt(sq / (double)frame);
        if (r >= min_rms * 0.80f) {
            if (first == n) first = pos;
            last = pos + frame;
            active++;
        }
    }
    if (start_out) *start_out = (first < last) ? first : 0;
    if (end_out)   *end_out   = (first < last) ? last  : n;
    return active * 50; /* active speech ms */
}

static bool win_preview_looks_like_refusal(const char *s) {
    if (!s || !*s) return true;
    char *low = volly_utf8_tolower(s);
    if (!low) return true;
    bool bad = strstr(low, "no speech") || strstr(low, "cannot transcribe") ||
               strstr(low, "didn't hear") || strstr(low, "audio is silent") ||
               strstr(low, "nothing to transcribe") || strstr(low, "short audio clip") ||
               strstr(low, "domain spelling") || strstr(low, "active window") ||
               strstr(low, "prior sentence") || strstr(low, "output nothing");
    free(low);
    return bad;
}

typedef struct {
    char  text[64];
    float u_start, u_peak, u_end;
} WinPrevWord;

static void post_hud_kinetic_words(const WinPrevWord *committed, size_t c_cnt, const WinPrevWord *active, size_t a_cnt) {
    if (!g_app.msg_hwnd) return;
    size_t total = c_cnt + a_cnt;
    if (total == 0) return;
    WinKineticMsg *km = (WinKineticMsg *)calloc(1, sizeof(WinKineticMsg));
    if (!km) return;
    size_t start = (total > 28) ? (total - 28) : 0;
    for (size_t idx = start; idx < total && km->count < 28; idx++) {
        const WinPrevWord *w = (idx < c_cnt) ? &committed[idx] : &active[idx - c_cnt];
        volly_strlcpy(km->words[km->count], w->text, sizeof(km->words[0]));
        km->u_start[km->count] = w->u_start;
        km->u_peak[km->count]  = w->u_peak;
        km->u_end[km->count]   = w->u_end;
        km->count++;
    }
    if (km->count == 0 || !PostMessageW(g_app.msg_hwnd, WM_VOLLY_HUD_KINETIC, 0, (LPARAM)km)) free(km);
}

static size_t split_words_with_energy(
    const char *text, const float *pcm, size_t n, const VollyConfig *cfg, WinPrevWord *out, size_t cap
) {
    size_t cnt = 0;
    const char *p = text;
    while (*p && cnt < cap) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - st);
        if (len >= sizeof(out[0].text)) len = sizeof(out[0].text) - 1;
        memcpy(out[cnt].text, st, len);
        out[cnt].text[len] = '\0';
        cnt++;
    }
    for (size_t i = 0; i < cnt; i++) {
        size_t w0  = (i * n) / cnt;
        size_t w1  = ((i + 1) * n) / cnt;
        size_t wm1 = w0 + (w1 - w0) / 3;
        size_t wm2 = w0 + ((w1 - w0) * 2) / 3;
        float e0 = win_slice_energy(pcm, n, w0, wm1 > w0 ? wm1 : w1, cfg);
        float ep = win_slice_energy(pcm, n, wm1, wm2 > wm1 ? wm2 : w1, cfg);
        float e1 = win_slice_energy(pcm, n, wm2, w1, cfg);
        float pk = (ep > e0 ? ep : e0); if (e1 > pk) pk = e1;
        out[i].u_start = e0;
        out[i].u_peak  = pk;
        out[i].u_end   = e1;
    }
    return cnt;
}

static DWORD WINAPI win_preview_worker(LPVOID arg) {
    WinApp *a = (WinApp *)arg;
    const size_t max_win = (size_t)VOLLY_WIN_SAMPLE_RATE * 6;
    float *snap = (float *)malloc(max_win * sizeof(float));
    if (!snap) return 0;

    WinPrevWord committed[128];
    size_t committed_n = 0;
    WinPrevWord active[32];
    size_t active_n = 0;

    size_t phrase_start = 0;
    size_t last_seen    = 0;

    while (atomic_load(&a->preview_active)) {
        Sleep((DWORD)(a->cfg.preview_interval_ms >= 250 ? a->cfg.preview_interval_ms : 450));
        if (!atomic_load(&a->preview_active)) break;

        size_t n = 0;
        size_t total_len = 0;
        volly_mutex_lock(&a->pcm_lock);
        total_len = a->pcm_len;
        if (a->pcm && total_len > phrase_start && total_len > last_seen + (size_t)(VOLLY_WIN_SAMPLE_RATE / 4)) {
            if (total_len - phrase_start > max_win) {
                /* Commit previous active phrase words before sliding the window! */
                for (size_t i = 0; i < active_n; i++) {
                    if (committed_n >= 128) {
                        memmove(&committed[0], &committed[1], 127 * sizeof(WinPrevWord));
                        committed_n = 127;
                    }
                    committed[committed_n++] = active[i];
                }
                active_n = 0;
                phrase_start = total_len - (size_t)(VOLLY_WIN_SAMPLE_RATE / 2);
            }
            n = total_len - phrase_start;
            if (n > max_win) n = max_win;
            memcpy(snap, a->pcm + phrase_start, n * sizeof(float));
            last_seen = total_len;
        }
        volly_mutex_unlock(&a->pcm_lock);

        if (n < (size_t)(VOLLY_WIN_SAMPLE_RATE / 2)) continue;

        double gain = a->cfg.audio_gain > 0.1 ? a->cfg.audio_gain : 1.0;
        float min_rms = (float)(pow(10.0, a->cfg.audio_noise_gate_db / 20.0) / gain);
        size_t sp0 = 0, sp1 = n;
        size_t speech_ms = win_find_speech_span(snap, n, min_rms, &sp0, &sp1);
        if (speech_ms < 200) continue;

        /* Trim leading/trailing silence (100/140 ms pad) so Gemma 4 never hallucinates on room noise! */
        const size_t lead_pad  = VOLLY_WIN_SAMPLE_RATE / 10;
        const size_t trail_pad = (VOLLY_WIN_SAMPLE_RATE * 14) / 100;
        size_t t0 = (sp0 > lead_pad) ? (sp0 - lead_pad) : 0;
        size_t t1 = (sp1 + trail_pad < n) ? (sp1 + trail_pad) : n;
        if (t1 <= t0 + (VOLLY_WIN_SAMPLE_RATE / 5)) continue;

        const float *trimmed = snap + t0;
        size_t       trim_n  = t1 - t0;
        double       secs    = (double)trim_n / (double)VOLLY_WIN_SAMPLE_RATE;
        int          max_tok = (int)(secs * 8.0) + 12;
        if (max_tok < 16) max_tok = 16;
        if (max_tok > 72) max_tok = 72;

        char *sys = volly_llm_build_audio_preview_prompt(&a->cfg, a->active_lang);
        if (!sys) continue;
        char *raw = volly_gemma_generate_audio(
            &a->cfg, sys, NULL, trimmed, trim_n, 0.0f, max_tok,
            &a->cancel_req, true, NULL, NULL, NULL, NULL
        );
        free(sys);

        if (raw && *raw && atomic_load(&a->preview_active) && !win_preview_looks_like_refusal(raw)) {
            char *clean = volly_strip_whisper_hallucinations(raw, speech_ms < 600);
            if (clean && *clean) {
                active_n = split_words_with_energy(clean, trimmed, trim_n, &a->cfg, active, 32);
                post_hud_kinetic_words(committed, committed_n, active, active_n);
                a->model_loaded = true;

                /* If speaker paused >= 750 ms after speech, commit this phrase cleanly! */
                if (n > sp1 + (size_t)(VOLLY_WIN_SAMPLE_RATE * 75 / 100)) {
                    for (size_t i = 0; i < active_n; i++) {
                        if (committed_n >= 128) {
                            memmove(&committed[0], &committed[1], 127 * sizeof(WinPrevWord));
                            committed_n = 127;
                        }
                        committed[committed_n++] = active[i];
                    }
                    active_n = 0;
                    phrase_start = total_len;
                }
            }
            free(clean);
        }
        free(raw);
    }

    free(snap);
    return 0;
}

static void on_win_stream_partial(const char *partial, void *userdata) {
    (void)userdata;
    if (partial && *partial) post_hud_caption(partial);
}
#endif

typedef struct {
    float      *pcm;
    size_t      pcm_len;
    size_t      chunk_end;
    const char *reason;
    char        lang[16];
} WinChunkJob;

static DWORD WINAPI win_chunk_worker(LPVOID arg) {
    WinChunkJob *job = (WinChunkJob *)arg;
    WinApp *a = &g_app;
    char *text = NULL;
    double enc_ms = 0.0, tot_ms = 0.0;

#ifdef VOLLY_HAS_LLAMA
    if (!atomic_load(&a->cancel_req) && job->pcm && job->pcm_len > (size_t)(VOLLY_WIN_SAMPLE_RATE / 2)) {
        const char *profile = a->cfg.app_aware ? volly_win_active_app_profile() : "prose";
        VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(a->cfg.audio_noise_gate_db);
        VollyAudioDspStats st = {0};
        size_t dsp_len = 0;
        float *dsp_pcm = volly_audio_dsp_process(job->pcm, job->pcm_len, VOLLY_WIN_SAMPLE_RATE, &dopts, &dsp_len, &st);
        if (st.has_speech) {
            char *sys = volly_llm_build_audio_dictation_prompt(&a->cfg, job->lang, profile);
            if (sys) {
                const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : job->pcm;
                size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : job->pcm_len;
                text = volly_gemma_generate_audio(
                    &a->cfg, sys, "Transcribe and clean this dictation.",
                    use_pcm, use_len, 0.0f, 384, &a->cancel_req, false, NULL, NULL, &enc_ms, &tot_ms
                );
                free(sys);
                if (text) a->model_loaded = true;
            }
        }
        free(dsp_pcm);
    }
#endif

    volly_mutex_lock(&a->pcm_lock);
    if (!atomic_load(&a->cancel_req)) {
        if (text && *text) {
            if (a->committed_text && *a->committed_text) {
                char *joined = volly_join_transcript_chunks(a->committed_text, text);
                if (joined) { free(a->committed_text); a->committed_text = joined; }
            } else {
                free(a->committed_text);
                a->committed_text = volly_strdup(text);
            }
            volly_win_log("chunk [%s]: %.1fs -> %.0f ms (enc=%.0f ms)",
                          job->reason ? job->reason : "pause",
                          (double)job->pcm_len / (double)VOLLY_WIN_SAMPLE_RATE, tot_ms, enc_ms);
        }
        a->committed_samples = job->chunk_end;
    }
    a->chunk_running = false;
    volly_mutex_unlock(&a->pcm_lock);

    free(text);
    free(job->pcm);
    free(job);
    return 0;
}

typedef struct {
    float *pcm;
    size_t pcm_len;
    size_t tail_start;
    bool   voice_edit;
    bool   paused_seg;
    bool   auto_submit;
    char  *selection;
    char   lang[16];
} WinJob;

static DWORD WINAPI win_transcribe_worker(LPVOID arg) {
    WinJob *job = (WinJob *)arg;
    WinApp *a   = &g_app;

    /* Wait for any in-flight background chunk first so committed_samples & committed_text are final. */
    volly_mutex_lock(&a->pcm_lock);
    HANDLE ct = a->chunk_thread;
    a->chunk_thread = NULL;
    volly_mutex_unlock(&a->pcm_lock);
    if (ct) {
        WaitForSingleObject(ct, 10000);
        CloseHandle(ct);
        volly_mutex_lock(&a->pcm_lock);
        job->tail_start = a->committed_samples;
        volly_mutex_unlock(&a->pcm_lock);
    }

    const char *profile = a->cfg.app_aware ? volly_win_active_app_profile() : "prose";
    char *tail_result = NULL;

#ifdef VOLLY_HAS_LLAMA
    size_t tail_len = (job->pcm && job->pcm_len > job->tail_start) ? (job->pcm_len - job->tail_start) : 0;
    if (!atomic_load(&a->cancel_req) && job->pcm && tail_len > (size_t)(VOLLY_WIN_SAMPLE_RATE / 5)) {
        VollyAudioDspOpts dopts = volly_audio_dsp_default_opts(a->cfg.audio_noise_gate_db);
        VollyAudioDspStats st = {0};
        size_t dsp_len = 0;
        float *dsp_pcm = volly_audio_dsp_process(
            job->pcm + job->tail_start, tail_len, VOLLY_WIN_SAMPLE_RATE, &dopts, &dsp_len, &st
        );
        if (st.has_speech || job->tail_start == 0) {
            const float *use_pcm = (dsp_pcm && dsp_len > 0) ? dsp_pcm : (job->pcm + job->tail_start);
            size_t       use_len = (dsp_pcm && dsp_len > 0) ? dsp_len : tail_len;

            char *sys = job->voice_edit
                ? volly_llm_build_audio_raw_prompt(&a->cfg, job->lang)
                : volly_llm_build_audio_dictation_prompt(&a->cfg, job->lang, profile);
            if (sys) {
                tail_result = volly_gemma_generate_audio(
                    &a->cfg,
                    sys,
                    job->voice_edit ? "Transcribe the instruction." : "Transcribe and clean this dictation.",
                    use_pcm,
                    use_len,
                    0.0f,
                    512,
                    &a->cancel_req,
                    false,
                    job->voice_edit ? NULL : on_win_stream_partial,
                    NULL,
                    NULL,
                    NULL
                );
                free(sys);
                if (tail_result) a->model_loaded = true;
            }
        }
        free(dsp_pcm);
    }
#endif

    free(job->pcm);

    volly_mutex_lock(&a->pcm_lock);
    char *bg_prefix = a->committed_text;
    a->committed_text    = NULL;
    a->committed_samples = 0;
    volly_mutex_unlock(&a->pcm_lock);

    char *result = NULL;
    if (bg_prefix && *bg_prefix && tail_result && *tail_result) {
        result = volly_join_transcript_chunks(bg_prefix, tail_result);
    } else if (bg_prefix && *bg_prefix) {
        result = volly_strdup(bg_prefix);
    } else if (tail_result && *tail_result) {
        result = volly_strdup(tail_result);
    }
    free(bg_prefix);
    free(tail_result);

    if (atomic_load(&a->cancel_req)) {
        free(result);
        free(job->selection);
        free(job);
        PostMessageW(a->msg_hwnd, WM_VOLLY_JOB_DONE, 0, 0);
        return 0;
    }

    char *clean = volly_strip_whisper_hallucinations(result, false);
    free(result);

    if (job->paused_seg) {
        if (clean && *clean) {
            if (a->pause_buffer && *a->pause_buffer) {
                char *joined = volly_join_transcript_chunks(a->pause_buffer, clean);
                free(a->pause_buffer);
                a->pause_buffer = joined;
            } else {
                free(a->pause_buffer);
                a->pause_buffer = volly_strdup(clean);
            }
        }
        free(clean);
        free(job->selection);
        free(job);
        PostMessageW(a->msg_hwnd, WM_VOLLY_JOB_DONE, 0, 0);
        return 0;
    }

    char *full = NULL;
    if (a->pause_buffer && *a->pause_buffer && clean && *clean) {
        full = volly_join_transcript_chunks(a->pause_buffer, clean);
    } else if (a->pause_buffer && *a->pause_buffer) {
        full = volly_strdup(a->pause_buffer);
    } else if (clean && *clean) {
        full = volly_strdup(clean);
    }
    free(a->pause_buffer);
    a->pause_buffer = NULL;
    free(clean);

    bool do_submit = job->auto_submit;
    if (full && *full && !job->voice_edit && a->cfg.commands_enabled) {
        VollyVoiceCmdResult vcmd = volly_voice_cmd_match(&a->cfg, full);
        if (vcmd.kind == VOLLY_VCMD_CANCEL) {
            volly_voice_cmd_clear(&vcmd);
            free(full);
            full = NULL;
            do_submit = false;
        } else if (vcmd.kind == VOLLY_VCMD_SEND_ONLY) {
            volly_voice_cmd_clear(&vcmd);
            free(full);
            full = NULL;
            do_submit = true;
        } else if (vcmd.kind == VOLLY_VCMD_SEND_TRAILING && vcmd.stripped_text) {
            free(full);
            full = vcmd.stripped_text;
            vcmd.stripped_text = NULL;
            do_submit = true;
            volly_voice_cmd_clear(&vcmd);
        } else if (vcmd.kind == VOLLY_VCMD_LANG_TOGGLE ||
                   vcmd.kind == VOLLY_VCMD_LANG_PRIMARY ||
                   vcmd.kind == VOLLY_VCMD_LANG_SECONDARY) {
            const char *p = a->cfg.primary_language ? a->cfg.primary_language : "en";
            const char *s = a->cfg.secondary_language ? a->cfg.secondary_language : "tr";
            const char *nx = (vcmd.kind == VOLLY_VCMD_LANG_SECONDARY) ? s
                           : (vcmd.kind == VOLLY_VCMD_LANG_PRIMARY)   ? p
                           : (volly_str_ieq(a->active_lang, p) ? s : p);
            volly_strlcpy(a->active_lang, nx, sizeof(a->active_lang));
            volly_voice_cmd_clear(&vcmd);
            free(full);
            full = NULL;
        } else {
            volly_voice_cmd_clear(&vcmd);
        }
    }

    char *final_out = NULL;
    const char *hist_tag = profile;
    bool is_snippet = false;
    bool was_edit   = job->voice_edit;
    if (job->voice_edit && job->selection && full && *full) {
#ifdef VOLLY_HAS_LLAMA
        char *esys  = volly_llm_build_edit_prompt(&a->cfg, profile);
        char *euser = volly_asprintf("Instruction: %s\n\nDraft text:\n%s", full, job->selection);
        final_out = volly_gemma_generate_text(&a->cfg, esys, euser, 0.1f, 512, on_win_stream_partial, NULL);
        free(esys);
        free(euser);
#endif
        if (!final_out || !*final_out) {
            free(final_out);
            final_out = volly_strdup(job->selection);
        }
        hist_tag = "edit";
    } else if (full && *full) {
        const char *snip = volly_config_match_snippet(&a->cfg, full);
        if (snip) {
            final_out  = volly_strdup(snip);
            hist_tag   = "snippet";
            is_snippet = true;
        } else if (a->cfg.cleanup_mode == VOLLY_CLEANUP_FAITHFUL ||
                   a->cfg.cleanup_mode == VOLLY_CLEANUP_POLISHED) {
            char *polished = NULL;
#ifdef VOLLY_HAS_LLAMA
            char *psys  = volly_llm_build_cleanup_prompt(&a->cfg, profile);
            char *puser = volly_asprintf("<transcript>\n%s\n</transcript>", full);
            if (psys && puser) {
                polished = volly_gemma_generate_text(&a->cfg, psys, puser, 0.0f, 512, on_win_stream_partial, NULL);
            }
            free(psys);
            free(puser);
#endif
            const char *src_t = (polished && *polished) ? polished : full;
            char *scrub = volly_llm_strip_fillers_ex(src_t, a->cfg.cleanup_mode == VOLLY_CLEANUP_POLISHED);
            final_out = scrub ? scrub : volly_strdup(src_t);
            free(polished);
        } else {
            final_out = volly_strdup(full);
        }
    }

    free(full);
    free(job->selection);
    free(job);

    if (final_out && *final_out) {
        size_t fl = strlen(final_out);
        volly_strlcpy(a->last_sentence, (fl > 180) ? (final_out + fl - 180) : final_out, sizeof(a->last_sentence));
        volly_history_append(a->ram_hist_path, a->disk_hist_path, &a->cfg, final_out, hist_tag);
        bool looks_url = volly_str_starts_with(final_out, "http://") || volly_str_starts_with(final_out, "https://");
        bool add_space = a->cfg.asr_trailing_space && !do_submit && !was_edit && !is_snippet &&
                         !looks_url && fl > 0 && final_out[fl - 1] != ' ' && final_out[fl - 1] != '\n';
        char *paste_str = add_space ? volly_asprintf("%s ", final_out) : NULL;
        volly_win_paste_text(paste_str ? paste_str : final_out, a->cfg.asr_restore_clipboard, do_submit);
        free(paste_str);
    } else if (do_submit) {
        volly_win_send_return();
    }
    free(final_out);

    if (a->manual_game_mode || a->auto_game_mode || a->cfg.asr_on_demand_loading) {
        unload_models_now();
    }

    PostMessageW(a->msg_hwnd, WM_VOLLY_JOB_DONE, 0, 0);
    return 0;
}

static void start_recording(bool voice_edit, bool from_wake) {
    if (g_app.state != WIN_STATE_IDLE) return;
    if (volly_win_settings_is_open()) volly_win_settings_request_close();
    if (volly_win_picker_is_open())   volly_win_picker_close();

    /* Stop idle wake listener first so WASAPI hands the mic cleanly to recording. */
    if (g_app.wake) volly_win_wake_stop(g_app.wake);

    if (g_app.worker_thread) {
        WaitForSingleObject(g_app.worker_thread, 3000);
        CloseHandle(g_app.worker_thread);
        g_app.worker_thread = NULL;
    }

    free(g_app.edit_selection);
    g_app.edit_selection    = voice_edit ? volly_win_capture_selection() : NULL;
    g_app.voice_edit_active = (g_app.edit_selection != NULL);
    g_app.auto_submit_armed = false;
    g_app.paused            = false;
    g_app.wake_session      = from_wake;
    atomic_store(&g_app.cancel_req, false);
    atomic_store(&g_app.auto_stop_posted, false);

    int64_t now = volly_time_monotonic_us();
    volly_mutex_lock(&g_app.pcm_lock);
    free(g_app.pcm);
    free(g_app.committed_text);
    g_app.committed_text           = NULL;
    g_app.committed_samples        = 0;
    g_app.last_chunk_check_samples = 0;
    g_app.pending_split_sample     = 0;
    g_app.pending_split_reason     = NULL;
    g_app.chunk_running            = false;
    g_app.chunk_queued             = false;
    g_app.pcm_cap        = (size_t)(VOLLY_WIN_SAMPLE_RATE * 8);
    g_app.pcm            = (float *)calloc(g_app.pcm_cap, sizeof(float));
    g_app.pcm_len        = 0;
    g_app.max_samples    = (size_t)g_app.cfg.asr_max_duration_secs * (size_t)VOLLY_WIN_SAMPLE_RATE;
    g_app.rec_start_us   = now;
    g_app.last_speech_us = now;
    g_app.speech_heard   = false;
    g_app.state          = WIN_STATE_RECORDING;
    volly_mutex_unlock(&g_app.pcm_lock);

    g_app.audio = volly_win_audio_start(g_app.active_mic, on_win_pcm, &g_app);
    if (!g_app.audio) {
        volly_win_log("audio: failed to open WASAPI capture device '%s'", g_app.active_mic);
        g_app.state = WIN_STATE_IDLE;
        sync_wake_listener();
        return;
    }

    if (g_app.cfg.audio_auto_pause_media) {
        volly_media_pause_if_playing();
    }

    volly_win_hotkeys_set_recording(true);
    volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_RECORDING, g_app.voice_edit_active);
    update_tray_tooltip();

#ifdef VOLLY_HAS_LLAMA
    if (g_app.cfg.preview_enabled) {
        volly_gemma_set_preempt_preview(false);
        atomic_store(&g_app.preview_active, true);
        g_app.preview_thread = CreateThread(NULL, 0, win_preview_worker, &g_app, 0, NULL);
    }
#endif
}

static void stop_recording(bool paused_seg, bool auto_submit) {
    if (g_app.state != WIN_STATE_RECORDING) return;

    volly_win_hotkeys_set_recording(false);
    atomic_store(&g_app.preview_active, false);
#ifdef VOLLY_HAS_LLAMA
    volly_gemma_set_preempt_preview(true);
#endif
    if (g_app.audio) {
        volly_win_audio_stop(g_app.audio);
        g_app.audio = NULL;
    }
    if (g_app.preview_thread) {
        WaitForSingleObject(g_app.preview_thread, 2000);
        CloseHandle(g_app.preview_thread);
        g_app.preview_thread = NULL;
    }
#ifdef VOLLY_HAS_LLAMA
    volly_gemma_set_preempt_preview(false);
#endif

    WinJob *job = (WinJob *)calloc(1, sizeof(WinJob));
    if (!job) {
        g_app.state = WIN_STATE_IDLE;
        volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_HIDDEN, false);
        sync_wake_listener();
        return;
    }

    volly_mutex_lock(&g_app.pcm_lock);
    job->pcm        = g_app.pcm;
    job->pcm_len    = g_app.pcm_len;
    job->tail_start = g_app.committed_samples;
    g_app.pcm       = NULL;
    g_app.pcm_len   = 0;
    g_app.pcm_cap   = 0;
    g_app.state     = WIN_STATE_PROCESSING;
    volly_mutex_unlock(&g_app.pcm_lock);

    job->voice_edit  = g_app.voice_edit_active;
    job->paused_seg  = paused_seg;
    job->auto_submit = auto_submit;
    job->selection   = g_app.edit_selection;
    g_app.edit_selection = NULL;
    volly_strlcpy(job->lang, g_app.active_lang, sizeof(job->lang));

    volly_win_hud_set_stage(g_app.hud, job->voice_edit ? "Editing" : "Polishing");
    volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_TRANSCRIBING, job->voice_edit);
    update_tray_tooltip();

    g_app.worker_thread = CreateThread(NULL, 0, win_transcribe_worker, job, 0, NULL);
}

static void cancel_recording(void) {
    atomic_store(&g_app.cancel_req, true);
    atomic_store(&g_app.preview_active, false);
    volly_win_hotkeys_set_recording(false);
#ifdef VOLLY_HAS_LLAMA
    volly_gemma_set_preempt_preview(true);
#endif
    if (g_app.audio) {
        volly_win_audio_stop(g_app.audio);
        g_app.audio = NULL;
    }
    if (g_app.preview_thread) {
        WaitForSingleObject(g_app.preview_thread, 2000);
        CloseHandle(g_app.preview_thread);
        g_app.preview_thread = NULL;
    }
#ifdef VOLLY_HAS_LLAMA
    volly_gemma_set_preempt_preview(false);
#endif
    volly_mutex_lock(&g_app.pcm_lock);
    HANDLE ct = g_app.chunk_thread;
    g_app.chunk_thread = NULL;
    free(g_app.pcm);
    free(g_app.committed_text);
    g_app.pcm               = NULL;
    g_app.committed_text    = NULL;
    g_app.committed_samples = 0;
    g_app.pcm_len = g_app.pcm_cap = 0;
    g_app.state = WIN_STATE_IDLE;
    volly_mutex_unlock(&g_app.pcm_lock);
    if (ct) {
        WaitForSingleObject(ct, 3000);
        CloseHandle(ct);
    }

    free(g_app.pause_buffer);   g_app.pause_buffer   = NULL;
    free(g_app.edit_selection); g_app.edit_selection = NULL;
    g_app.paused       = false;
    g_app.wake_session = false;

    if (g_app.cfg.audio_auto_pause_media) {
        volly_media_resume_paused();
    }

    volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_HIDDEN, false);
    sync_wake_listener();
    update_tray_tooltip();
}

static void switch_language(void) {
    if (g_app.state != WIN_STATE_IDLE) return;
    const char *p = g_app.cfg.primary_language ? g_app.cfg.primary_language : "en";
    const char *s = g_app.cfg.secondary_language ? g_app.cfg.secondary_language : "tr";
    char prev[16];
    volly_strlcpy(prev, g_app.active_lang, sizeof(prev));
    const char *nx = volly_str_ieq(g_app.active_lang, p) ? s : p;
    volly_strlcpy(g_app.active_lang, nx, sizeof(g_app.active_lang));
    volly_win_hud_show_lang_badge(g_app.hud, prev, g_app.active_lang, &g_app.cfg);
    update_tray_tooltip();
}

static void on_win_picker_done(const char *selected_text, bool copy_only, void *userdata) {
    (void)userdata;
    if (selected_text && *selected_text) {
        if (copy_only) volly_win_copy_text(selected_text);
        else           volly_win_paste_text(selected_text, g_app.cfg.asr_restore_clipboard, false);
    }
    sync_wake_listener();
}

static void open_history_picker(void) {
    if (volly_win_picker_is_open()) {
        volly_win_picker_close();
        return;
    }
    if (g_app.state != WIN_STATE_IDLE) return;
    if (volly_win_settings_is_open()) volly_win_settings_request_close();

    VollyVec entries;
    volly_history_load(g_app.ram_hist_path, g_app.disk_hist_path, &g_app.cfg, &entries);
    if (entries.len == 0) {
        volly_vec_clear(&entries);
        return;
    }
    if (g_app.wake) volly_win_wake_stop(g_app.wake);
    volly_win_picker_open(g_app.hinst, &g_app.cfg, g_app.active_lang, &entries, on_win_picker_done, NULL);
    volly_vec_clear(&entries);
}

static void on_win_settings_changed(const VollyConfig *cfg, void *userdata) {
    (void)userdata;
    if (g_app.hud && cfg) {
        volly_win_hud_reload_config(g_app.hud, cfg);
    }
    sync_wake_listener();
    update_tray_tooltip();
}

static void open_quick_settings(void) {
    if (volly_win_settings_is_open()) {
        volly_win_settings_request_close();
        return;
    }
    if (volly_win_picker_is_open()) volly_win_picker_close();
    if (g_app.state == WIN_STATE_RECORDING) cancel_recording();
    if (g_app.state != WIN_STATE_IDLE) return;

    /* Pause idle wake listener while Settings is open so Custom Theme Studio can open the mic cleanly. */
    if (g_app.wake) volly_win_wake_stop(g_app.wake);

    volly_win_settings_open(
        g_app.hinst,
        &g_app.cfg,
        g_app.cfg_path,
        g_app.active_lang,
        g_app.active_mic,
        on_win_settings_changed,
        NULL
    );
    update_tray_tooltip();
}

static void run_guard_and_idle_tick(void) {
    if (g_app.state != WIN_STATE_IDLE) return;

    VollyGameGuardStatus gs = volly_win_game_guard_check(&g_app.cfg);
    if (gs.active && !g_app.auto_game_mode) {
        g_app.auto_game_mode = true;
        if (g_app.model_loaded) unload_models_now();
        sync_wake_listener();
        update_tray_tooltip();
    } else if (!gs.active && g_app.auto_game_mode) {
        g_app.auto_game_mode = false;
        sync_wake_listener();
        update_tray_tooltip();
    } else {
        sync_wake_listener();
    }

    int limit_s = g_app.cfg.asr_idle_unload_secs > 0
        ? g_app.cfg.asr_idle_unload_secs : g_app.cfg.llm_idle_unload_secs;
    if (limit_s > 0 && g_app.model_loaded && g_app.last_activity_us > 0) {
        int64_t idle_s = (volly_time_monotonic_us() - g_app.last_activity_us) / 1000000LL;
        if (idle_s >= limit_s) {
            unload_models_now();
        }
    }
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_HOTKEY:
            volly_win_hotkeys_handle_wm_hotkey(wp);
            return 0;

        case WM_VOLLY_HOTKEY:
            switch ((VollyWinHotkeyAction)wp) {
                case VOLLY_HK_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false, false);
                    break;
                case VOLLY_HK_PAUSE_TOGGLE:
                    if (g_app.state == WIN_STATE_RECORDING) {
                        g_app.paused = true;
                        stop_recording(true, false);
                    } else if (g_app.state == WIN_STATE_IDLE && g_app.paused) {
                        g_app.paused = false;
                        start_recording(false, false);
                    }
                    break;
                case VOLLY_HK_SWITCH_LANG:
                    switch_language();
                    break;
                case VOLLY_HK_SUBMIT_ENTER:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, true);
                    break;
                case VOLLY_HK_CANCEL:
                    cancel_recording();
                    break;
                case VOLLY_HK_VOICE_EDIT:
                    if (g_app.state == WIN_STATE_IDLE) start_recording(true, false);
                    else if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    break;
                case VOLLY_HK_HISTORY_PICK:
                    open_history_picker();
                    break;
                case VOLLY_HK_SETTINGS:
                    open_quick_settings();
                    break;
            }
            return 0;

        case WM_VOLLY_WAKE_TRIGGER:
            if (g_app.state == WIN_STATE_IDLE && !volly_win_settings_is_open() && !volly_win_picker_is_open()) {
                start_recording(false, true);
            }
            return 0;

        case WM_VOLLY_AUTO_STOP:
            if (g_app.state == WIN_STATE_RECORDING) {
                if (wp) stop_recording(false, false);
                else    cancel_recording();
            }
            return 0;

        case WM_VOLLY_BG_CHUNK: {
            WinChunkJob *cj = NULL;
            HANDLE old_ct = NULL;
            volly_mutex_lock(&g_app.pcm_lock);
            g_app.chunk_queued = false;
            if (g_app.state == WIN_STATE_RECORDING && !g_app.chunk_running) {
                size_t cut = g_app.pending_split_sample;
                if (cut > g_app.pcm_len) cut = g_app.pcm_len;
                if (cut > g_app.committed_samples) {
                    size_t n = cut - g_app.committed_samples;
                    cj = (WinChunkJob *)calloc(1, sizeof(WinChunkJob));
                    if (cj) {
                        cj->pcm = (float *)malloc(n * sizeof(float));
                        if (cj->pcm) {
                            memcpy(cj->pcm, g_app.pcm + g_app.committed_samples, n * sizeof(float));
                            cj->pcm_len   = n;
                            cj->chunk_end = cut;
                            cj->reason    = g_app.pending_split_reason;
                            volly_strlcpy(cj->lang, g_app.active_lang, sizeof(cj->lang));
                            g_app.chunk_running = true;
                            old_ct = g_app.chunk_thread;
                            g_app.chunk_thread = NULL;
                        } else {
                            free(cj);
                            cj = NULL;
                        }
                    }
                }
            }
            volly_mutex_unlock(&g_app.pcm_lock);
            if (old_ct) {
                WaitForSingleObject(old_ct, 3000);
                CloseHandle(old_ct);
            }
            if (cj) {
                HANDLE th = CreateThread(NULL, 0, win_chunk_worker, cj, 0, NULL);
                if (th) {
                    volly_mutex_lock(&g_app.pcm_lock);
                    g_app.chunk_thread = th;
                    volly_mutex_unlock(&g_app.pcm_lock);
                } else {
                    volly_mutex_lock(&g_app.pcm_lock);
                    g_app.chunk_running = false;
                    volly_mutex_unlock(&g_app.pcm_lock);
                    free(cj->pcm);
                    free(cj);
                }
            }
            return 0;
        }

        case WM_VOLLY_HUD_LEVEL:
            atomic_store(&g_app.hud_level_pending, false);
            volly_win_hud_set_level(g_app.hud, (float)atomic_load(&g_app.hud_level_milli) / 1000.0f);
            return 0;

        case WM_VOLLY_HUD_CAPTION: {
            char *txt = (char *)lp;
            if (txt) {
                volly_win_hud_set_caption(g_app.hud, txt);
                free(txt);
            }
            return 0;
        }

        case WM_VOLLY_HUD_KINETIC: {
            WinKineticMsg *km = (WinKineticMsg *)lp;
            if (km) {
                VollyWinCaptionWord words[28];
                for (size_t i = 0; i < km->count; i++) {
                    words[i].text    = km->words[i];
                    words[i].u_start = km->u_start[i];
                    words[i].u_peak  = km->u_peak[i];
                    words[i].u_end   = km->u_end[i];
                }
                volly_win_hud_set_kinetic_caption(g_app.hud, words, km->count, g_app.cfg.preview_expressive);
                free(km);
            }
            return 0;
        }

        case WM_VOLLY_JOB_DONE:
            g_app.state            = WIN_STATE_IDLE;
            g_app.wake_session     = false;
            g_app.last_activity_us = volly_time_monotonic_us();
            if (!g_app.paused && g_app.cfg.audio_auto_pause_media) {
                volly_media_resume_paused();
            }
            volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_HIDDEN, false);
            sync_wake_listener();
            update_tray_tooltip();
            return 0;

        case WM_VOLLY_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                g_app.tray_mic_count = volly_win_audio_list_devices(g_app.tray_mics, VOLLY_WIN_MAX_MICS);
                volly_win_tray_show_menu(
                    hwnd,
                    g_app.state == WIN_STATE_RECORDING,
                    g_app.active_lang,
                    g_app.manual_game_mode || g_app.auto_game_mode,
                    g_app.active_mic,
                    g_app.tray_mics,
                    g_app.tray_mic_count
                );
            } else if (lp == WM_LBUTTONDBLCLK) {
                if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                else if (g_app.state == WIN_STATE_IDLE) start_recording(false, false);
            }
            return 0;

        case WM_COMMAND: {
            UINT cmd = LOWORD(wp);
            if (cmd == VOLLY_TRAY_CMD_MIC_DEFAULT) {
                g_app.active_mic[0] = '\0';
                sync_wake_listener();
                return 0;
            }
            if (cmd >= VOLLY_TRAY_CMD_MIC_BASE &&
                cmd < (UINT)(VOLLY_TRAY_CMD_MIC_BASE + (int)g_app.tray_mic_count)) {
                size_t idx = (size_t)(cmd - VOLLY_TRAY_CMD_MIC_BASE);
                volly_strlcpy(g_app.active_mic, g_app.tray_mics[idx].name, sizeof(g_app.active_mic));
                sync_wake_listener();
                return 0;
            }
            switch (cmd) {
                case VOLLY_TRAY_CMD_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false, false);
                    break;
                case VOLLY_TRAY_CMD_SWITCH_LANG:
                    switch_language();
                    break;
                case VOLLY_TRAY_CMD_HISTORY_PICK:
                    open_history_picker();
                    break;
                case VOLLY_TRAY_CMD_SETTINGS:
                    open_quick_settings();
                    break;
                case VOLLY_TRAY_CMD_GAME_MODE:
                    g_app.manual_game_mode = !g_app.manual_game_mode;
                    if (g_app.manual_game_mode) unload_models_now();
                    sync_wake_listener();
                    update_tray_tooltip();
                    break;
                case VOLLY_TRAY_CMD_FREE_VRAM:
                    unload_models_now();
                    break;
                case VOLLY_TRAY_CMD_OPEN_CONFIG:
                    if (g_app.cfg_path) {
                        ShellExecuteA(NULL, "open", g_app.cfg_path, NULL, NULL, SW_SHOWNORMAL);
                    }
                    break;
                case VOLLY_TRAY_CMD_QUIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;
        }

        case WM_TIMER:
            if (volly_win_hotkeys_on_timer(hwnd, wp)) return 0;
            if (wp == GUARD_TIMER_ID) run_guard_and_idle_tick();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ensure_starter_config(const char *path) {
    if (!path || volly_fs_exists(path)) return;
    static const char *kStarter =
        "# Volly for Windows configuration (%APPDATA%\\volly\\config.toml)\n\n"
        "[hud]\n"
        "position = \"bottom-center\"\n"
        "palette = \"gemini\"\n"
        "glow_intensity = 1.0\n\n"
        "[llm]\n"
        "model = \"gemma4:e4b\"\n"
        "cleanup_mode = \"faithful\"\n"
        "idle_unload_secs = 300\n"
        "app_aware = true\n"
        "vocabulary = [\"Volly\", \"C17\", \"Vulkan\"]\n\n"
        "[asr]\n"
        "idle_unload_secs = 300\n"
        "restore_clipboard = true\n\n"
        "[audio]\n"
        "# Leave empty for Windows default mic, or switch anytime from System Tray -> Microphone\n"
        "device = \"\"\n"
        "noise_gate_db = -32.0\n\n"
        "[preview]\n"
        "enabled = true\n"
        "interval_ms = 450\n\n"
        "[language]\n"
        "primary = \"en\"\n"
        "secondary = \"tr\"\n\n"
        "[wake]\n"
        "enabled = true\n"
        "model = \"hey_volly\"\n"
        "threshold = 0.50\n"
        "auto_stop = true\n"
        "auto_stop_silence_ms = 2200\n\n"
        "[game_mode]\n"
        "# Automatically frees 100% of VRAM when fullscreen, windowed, or DXGI high-VRAM games run\n"
        "enabled = true\n"
        "vram_pressure_pct = 75\n"
        "processes = []\n\n"
        "[commands]\n"
        "enabled = true\n"
        "trailing_send = true\n";
    volly_fs_write_atomic(path, kStarter, strlen(kStarter));
}

int WINAPI WinMain(HINSTANCE hinst, HINSTANCE hprev, LPSTR cmdline, int show) {
    (void)hprev; (void)show;

    volly_win_init_dpi();

    /* Live GPU showcase mode (`volly.exe --preview`) for verifying 144 Hz DirectComposition HUD */
    if (cmdline && strstr(cmdline, "--preview")) {
        VollyConfig pcfg = {0};
        volly_config_load(&pcfg, NULL, NULL, NULL);
        VollyWinHud *phud = volly_win_hud_create(hinst, &pcfg);
        if (phud) {
            static const VollyWinCaptionWord kDemo[] = {
                { "whisper", 0.06f, 0.10f, 0.08f },
                { "softly,", 0.12f, 0.16f, 0.14f },
                { "speak",   0.42f, 0.50f, 0.45f },
                { "normal,", 0.44f, 0.52f, 0.46f },
                { "or",      0.55f, 0.65f, 0.60f },
                { "SHOUT",   0.92f, 1.00f, 0.94f },
                { "LOUD!",   0.95f, 1.00f, 0.90f },
            };
            volly_win_hud_set_mode(phud, VOLLY_GLOW_RECORDING, false);
            volly_win_hud_set_kinetic_caption(phud, kDemo, VOLLY_ARRAY_LEN(kDemo), VOLLY_EXPR_CHAR);
            int64_t t0 = volly_time_monotonic_us();
            MSG pmsg;
            bool stage_set = false, lang_set = false;
            while ((volly_time_monotonic_us() - t0) < 9500000LL) {
                double el = (double)(volly_time_monotonic_us() - t0) / 1000000.0;
                if (el < 4.2) {
                    volly_win_hud_set_level(phud, 0.25f + 0.65f * fabsf(sinf((float)el * 5.2f)));
                } else if (el < 7.0) {
                    if (!stage_set) {
                        stage_set = true;
                        volly_win_hud_set_stage(phud, "Polishing");
                        volly_win_hud_set_mode(phud, VOLLY_GLOW_TRANSCRIBING, false);
                    }
                } else if (!lang_set) {
                    lang_set = true;
                    volly_win_hud_set_mode(phud, VOLLY_GLOW_HIDDEN, false);
                    volly_win_hud_set_caption(phud, "");
                    volly_map_set(&pcfg.lang_themes, "tr", volly_strdup("crimson"));
                    volly_win_hud_show_lang_badge(phud, "en", "tr", &pcfg);
                }
                while (PeekMessageW(&pmsg, NULL, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&pmsg);
                    DispatchMessageW(&pmsg);
                }
                volly_win_dwm_flush();
                volly_win_hud_tick(phud);
            }
            volly_win_hud_destroy(phud);
        }
        volly_config_clear(&pcfg);
        return 0;
    }

    /* Single-instance guard */
    HANDLE inst_mtx = CreateMutexW(NULL, TRUE, L"Local\\VollyWindowsDaemonMutex");
    if (!inst_mtx || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (inst_mtx) CloseHandle(inst_mtx);
        return 0;
    }

    memset(&g_app, 0, sizeof(g_app));
    g_app.hinst = hinst;
    volly_mutex_init(&g_app.pcm_lock);

    g_app.cfg_path = volly_config_default_path();
    ensure_starter_config(g_app.cfg_path);
    volly_config_load(&g_app.cfg, g_app.cfg_path, NULL, NULL);
    volly_strlcpy(g_app.active_lang,
                  g_app.cfg.primary_language ? g_app.cfg.primary_language : "en",
                  sizeof(g_app.active_lang));
    volly_strlcpy(g_app.active_mic,
                  g_app.cfg.audio_device ? g_app.cfg.audio_device : "",
                  sizeof(g_app.active_mic));

    char *rt_dir   = volly_user_runtime_dir();
    char *data_dir = volly_user_data_dir();
    g_app.ram_hist_path  = volly_fs_join(rt_dir, "history.jsonl");
    g_app.disk_hist_path = volly_fs_join3(data_dir, "volly", "history.jsonl");
    free(rt_dir);
    free(data_dir);
    g_app.last_activity_us = volly_time_monotonic_us();

    volly_win_log("startup: Volly Windows GPU v1.0 (dpi=%.2f, lang=%s, wake=%d)",
                  (double)volly_win_get_dpi_scale(NULL), g_app.active_lang, g_app.cfg.wake_enabled ? 1 : 0);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = main_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"VollyWinMainClass";
    RegisterClassExW(&wc);

    g_app.msg_hwnd = CreateWindowExW(
        0, L"VollyWinMainClass", L"Volly", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, hinst, NULL
    );
    if (!g_app.msg_hwnd) {
        CloseHandle(inst_mtx);
        return 1;
    }

    g_app.hud  = volly_win_hud_create(hinst, &g_app.cfg);
    g_app.wake = volly_win_wake_create();
    volly_win_tray_create(g_app.msg_hwnd);
    volly_win_hotkeys_install(g_app.msg_hwnd, g_app.cfg.double_tap_ms);
    SetTimer(g_app.msg_hwnd, GUARD_TIMER_ID, GUARD_INTERVAL_MS, NULL);
    sync_wake_listener();
    update_tray_tooltip();

    /* Hardware DWM-VSync locked animation loop (144/165/240 Hz when visible, 0.00% idle CPU when hidden!) */
    MSG msg;
    for (;;) {
        bool animating = volly_win_hud_is_animating(g_app.hud)
                      || volly_win_settings_is_open()
                      || volly_win_picker_is_open();
        if (!animating) {
            BOOL r = GetMessageW(&msg, NULL, 0, 0);
            if (r <= 0) break;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            continue;
        }

        bool quit = false;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { quit = true; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (quit) break;

        volly_win_dwm_flush();
        volly_win_hud_tick(g_app.hud);
        volly_win_settings_tick();
        volly_win_picker_tick();
    }

    KillTimer(g_app.msg_hwnd, GUARD_TIMER_ID);
    if (volly_win_settings_is_open()) volly_win_settings_request_close();
    if (volly_win_picker_is_open())   volly_win_picker_close();
    cancel_recording();
    volly_win_wake_destroy(g_app.wake);
    g_app.wake = NULL;
    volly_media_reset();
    if (g_app.worker_thread) {
        WaitForSingleObject(g_app.worker_thread, 3000);
        CloseHandle(g_app.worker_thread);
    }
    volly_win_hotkeys_uninstall();
    volly_win_tray_destroy();
    volly_win_hud_destroy(g_app.hud);
    unload_models_now();

    free(g_app.cfg_path);
    free(g_app.ram_hist_path);
    free(g_app.disk_hist_path);
    volly_config_clear(&g_app.cfg);
    volly_mutex_destroy(&g_app.pcm_lock);
    CloseHandle(inst_mtx);
    return 0;
}
