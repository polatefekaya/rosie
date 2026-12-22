/* Volly for Windows — Native C17 Single-Binary Entrypoint (src/win32/win_main.c).
 *
 * Unifies:
 *  - Pure-C17 portable `src/core/` (config, prompts, voice commands, history, spring physics, glow)
 *  - Unified Gemma 4 Audio + LLM engine (`volly_gemma_ctx` via llama.cpp + libmtmd)
 *  - Native WASAPI 16 kHz mic capture (`win_audio`)
 *  - Global WH_KEYBOARD_LL hotkeys (`win_hotkeys`)
 *  - Active-window App-Aware SendInput delivery (`win_deliver`)
 *  - 3-layer windowed/fullscreen/DXGI Game Guard (`win_game_guard`) -> 0 MB VRAM while gaming!
 *  - Borderless layered ambient-glow HUD (`win_hud`) & System Tray (`win_tray`)
 */
#define WIN32_LEAN_AND_MEAN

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
#include "win_hotkeys.h"
#include "win_hud.h"
#include "win_picker.h"
#include "win_settings.h"
#include "win_tray.h"

#include <math.h>
#include <shellapi.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define GUARD_TIMER_ID        2
#define GUARD_INTERVAL_MS     3000
#define WM_VOLLY_HUD_LEVEL    (WM_APP + 201)
#define WM_VOLLY_HUD_CAPTION  (WM_APP + 202)
#define WM_VOLLY_JOB_DONE     (WM_APP + 203)
#define WM_VOLLY_HUD_KINETIC  (WM_APP + 204)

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
    HINSTANCE      hinst;
    HWND           msg_hwnd;
    VollyWinHud   *hud;
    VollyConfig    cfg;
    char          *cfg_path;
    char          *ram_hist_path;
    char          *disk_hist_path;
    char           active_lang[16];
    char           active_mic[128]; /* "" = Windows default mic; selectable from Tray or [audio] device */
    VollyWinMicInfo tray_mics[VOLLY_WIN_MAX_MICS];
    size_t         tray_mic_count;

    WinState       state;
    bool           manual_game_mode;
    bool           auto_game_mode;
    bool           model_loaded;
    bool           paused;
    bool           voice_edit_active;
    bool           auto_submit_armed;
    char          *edit_selection;
    char          *pause_buffer;
    int64_t        last_activity_us;

    VollyMutex     pcm_lock;
    VollyWinAudio *audio;
    float         *pcm;
    size_t         pcm_len;
    size_t         pcm_cap;
    size_t         max_samples;

    atomic_bool    cancel_req;
    atomic_bool    preview_active;
    HANDLE         preview_thread;
    HANDLE         worker_thread;
} WinApp;

static WinApp g_app;

static void update_tray_tooltip(void) {
    wchar_t tip[128];
    if (g_app.state == WIN_STATE_RECORDING) {
        swprintf(tip, 128, L"Volly — Recording (%hs)...", g_app.active_lang);
    } else if (g_app.state == WIN_STATE_PROCESSING) {
        swprintf(tip, 128, L"Volly — Polishing (%hs)...", g_app.active_lang);
    } else if (g_app.manual_game_mode || g_app.auto_game_mode) {
        swprintf(tip, 128, L"Volly — Game Mode (0 MB VRAM)");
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

#ifdef VOLLY_HAS_LLAMA
static void post_hud_caption(const char *text) {
    if (!g_app.msg_hwnd) return;
    char *copy = volly_strdup(text ? text : "");
    if (copy && !PostMessageW(g_app.msg_hwnd, WM_VOLLY_HUD_CAPTION, 0, (LPARAM)copy)) {
        free(copy);
    }
}
#endif

/* Real-time WASAPI callback: updates HUD waveform level + appends 16 kHz mono F32 PCM. */
static void on_win_pcm(const float *samples, size_t count, void *userdata) {
    WinApp *a = (WinApp *)userdata;
    if (!a || !samples || count == 0) return;

    double sum_sq = 0.0;
    for (size_t i = 0; i < count; i++) sum_sq += (double)samples[i] * (double)samples[i];
    float rms = (float)sqrt(sum_sq / (double)count);
    double db = (rms > 1e-6f) ? (20.0 * log10((double)rms * a->cfg.audio_gain)) : -90.0;
    double span = (a->cfg.audio_ceiling_db - a->cfg.audio_noise_gate_db);
    if (span < 10.0) span = 10.0;
    double norm = (db - a->cfg.audio_noise_gate_db) / span;
    if (norm < 0.0) norm = 0.0;
    if (norm > 1.0) norm = 1.0;

    int lvl_milli = (int)(norm * 1000.0);
    PostMessageW(a->msg_hwnd, WM_VOLLY_HUD_LEVEL, (WPARAM)lvl_milli, 0);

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
    }
    volly_mutex_unlock(&a->pcm_lock);
}

#ifdef VOLLY_HAS_LLAMA
static float win_slice_energy(const float *pcm, size_t n, size_t s0, size_t s1, const VollyConfig *cfg) {
    if (!pcm || n == 0 || s1 <= s0) return 0.45f;
    if (s1 > n) s1 = n;
    double sum = 0.0;
    for (size_t i = s0; i < s1; i++) sum += (double)pcm[i] * (double)pcm[i];
    double rms = sqrt(sum / (double)(s1 - s0));
    double db  = (rms > 1e-6) ? (20.0 * log10(rms * cfg->audio_gain)) : -90.0;
    double span = cfg->audio_ceiling_db - cfg->audio_noise_gate_db;
    if (span < 10.0) span = 10.0;
    double u = (db - cfg->audio_noise_gate_db) / span;
    if (u < 0.0) u = 0.0;
    if (u > 1.0) u = 1.0;
    return (float)u;
}

static void post_hud_kinetic(const char *text, const float *pcm, size_t n, const VollyConfig *cfg) {
    if (!g_app.msg_hwnd || !text || !*text) return;
    WinKineticMsg *km = (WinKineticMsg *)calloc(1, sizeof(WinKineticMsg));
    if (!km) return;
    const char *p = text;
    while (*p && km->count < 28) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - st);
        if (len >= sizeof(km->words[0])) len = sizeof(km->words[0]) - 1;
        memcpy(km->words[km->count], st, len);
        km->words[km->count][len] = '\0';
        km->count++;
    }
    if (km->count == 0) { free(km); return; }
    for (size_t i = 0; i < km->count; i++) {
        size_t w0 = (i * n) / km->count;
        size_t w1 = ((i + 1) * n) / km->count;
        size_t wm1 = w0 + (w1 - w0) / 3;
        size_t wm2 = w0 + ((w1 - w0) * 2) / 3;
        float e0 = win_slice_energy(pcm, n, w0, wm1 > w0 ? wm1 : w1, cfg);
        float ep = win_slice_energy(pcm, n, wm1, wm2 > wm1 ? wm2 : w1, cfg);
        float e1 = win_slice_energy(pcm, n, wm2, w1, cfg);
        float pk = (ep > e0 ? ep : e0); if (e1 > pk) pk = e1;
        km->u_start[i] = e0;
        km->u_peak[i]  = pk;
        km->u_end[i]   = e1;
    }
    if (!PostMessageW(g_app.msg_hwnd, WM_VOLLY_HUD_KINETIC, 0, (LPARAM)km)) free(km);
}

/* Rolling live-caption preview worker sharing the resident Gemma 4 Audio context. */
static DWORD WINAPI win_preview_worker(LPVOID arg) {
    WinApp *a = (WinApp *)arg;
    const size_t max_win = (size_t)VOLLY_WIN_SAMPLE_RATE * 9;
    float *snap = (float *)malloc(max_win * sizeof(float));
    if (!snap) return 0;

    size_t last_seen = 0;
    while (atomic_load(&a->preview_active)) {
        Sleep((DWORD)(a->cfg.preview_interval_ms >= 250 ? a->cfg.preview_interval_ms : 450));
        if (!atomic_load(&a->preview_active)) break;

        size_t n = 0;
        volly_mutex_lock(&a->pcm_lock);
        if (a->pcm && a->pcm_len > last_seen + (size_t)(VOLLY_WIN_SAMPLE_RATE / 3)) {
            size_t start = (a->pcm_len > max_win) ? (a->pcm_len - max_win) : 0;
            n = a->pcm_len - start;
            memcpy(snap, a->pcm + start, n * sizeof(float));
            last_seen = a->pcm_len;
        }
        volly_mutex_unlock(&a->pcm_lock);

        if (n < (size_t)(VOLLY_WIN_SAMPLE_RATE / 2)) continue;

        char *sys = volly_llm_build_audio_preview_prompt(&a->cfg, a->active_lang);
        if (!sys) continue;
        char *out = volly_gemma_generate_audio(
            &a->cfg, sys, NULL, snap, n, 0.0f, 64,
            &a->cancel_req, true, NULL, NULL, NULL, NULL
        );
        free(sys);

        if (out && *out && atomic_load(&a->preview_active)) {
            post_hud_kinetic(out, snap, n, &a->cfg);
            a->model_loaded = true;
        }
        free(out);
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
    float *pcm;
    size_t pcm_len;
    bool   voice_edit;
    bool   paused_seg;
    bool   auto_submit;
    char  *selection;
    char   lang[16];
} WinJob;

static DWORD WINAPI win_transcribe_worker(LPVOID arg) {
    WinJob *job = (WinJob *)arg;
    WinApp *a   = &g_app;

    const char *profile = a->cfg.app_aware ? volly_win_active_app_profile() : "prose";
    char *result = NULL;

#ifdef VOLLY_HAS_LLAMA
    if (!atomic_load(&a->cancel_req) && job->pcm && job->pcm_len > (size_t)(VOLLY_WIN_SAMPLE_RATE / 5)) {
        char *sys = job->voice_edit
            ? volly_llm_build_audio_raw_prompt(&a->cfg, job->lang)
            : volly_llm_build_audio_dictation_prompt(&a->cfg, job->lang, profile);
        if (sys) {
            result = volly_gemma_generate_audio(
                &a->cfg,
                sys,
                job->voice_edit ? "Transcribe the instruction." : "Transcribe and clean this dictation.",
                job->pcm,
                job->pcm_len,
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
            if (result) a->model_loaded = true;
        }
    }
#endif

    free(job->pcm);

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
                char *joined = volly_asprintf("%s %s", a->pause_buffer, clean);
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

    /* Stitch any paused prefix + final segment. */
    char *full = NULL;
    if (a->pause_buffer && *a->pause_buffer && clean && *clean) {
        full = volly_asprintf("%s %s", a->pause_buffer, clean);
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
            final_out = volly_strdup(snip);
            hist_tag  = "snippet";
        } else if (a->cfg.cleanup_mode == VOLLY_CLEANUP_FAITHFUL) {
            char *scrub = volly_llm_strip_fillers(full);
            final_out = scrub ? scrub : volly_strdup(full);
        } else {
            final_out = volly_strdup(full);
        }
    }

    free(full);
    free(job->selection);
    free(job);

    if (final_out && *final_out) {
        volly_history_append(a->ram_hist_path, a->disk_hist_path, &a->cfg, final_out, hist_tag);
        volly_win_paste_text(final_out, a->cfg.asr_restore_clipboard, do_submit);
    } else if (do_submit) {
        volly_win_send_return();
    }
    free(final_out);

    /* If user triggered recording while Game Mode was active, evict VRAM right after pasting! */
    if (a->manual_game_mode || a->auto_game_mode || a->cfg.asr_on_demand_loading) {
        unload_models_now();
    }

    PostMessageW(a->msg_hwnd, WM_VOLLY_JOB_DONE, 0, 0);
    return 0;
}

static void start_recording(bool voice_edit) {
    if (g_app.state != WIN_STATE_IDLE) return;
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
    atomic_store(&g_app.cancel_req, false);

    volly_mutex_lock(&g_app.pcm_lock);
    free(g_app.pcm);
    g_app.pcm_cap     = (size_t)(VOLLY_WIN_SAMPLE_RATE * 8);
    g_app.pcm         = (float *)calloc(g_app.pcm_cap, sizeof(float));
    g_app.pcm_len     = 0;
    g_app.max_samples = (size_t)g_app.cfg.asr_max_duration_secs * (size_t)VOLLY_WIN_SAMPLE_RATE;
    g_app.state       = WIN_STATE_RECORDING;
    volly_mutex_unlock(&g_app.pcm_lock);

    g_app.audio = volly_win_audio_start(g_app.active_mic, on_win_pcm, &g_app);
    if (!g_app.audio) {
        g_app.state = WIN_STATE_IDLE;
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
        return;
    }

    volly_mutex_lock(&g_app.pcm_lock);
    job->pcm      = g_app.pcm;
    job->pcm_len  = g_app.pcm_len;
    g_app.pcm     = NULL;
    g_app.pcm_len = 0;
    g_app.pcm_cap = 0;
    g_app.state   = WIN_STATE_PROCESSING;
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
    free(g_app.pcm);
    g_app.pcm = NULL;
    g_app.pcm_len = g_app.pcm_cap = 0;
    g_app.state = WIN_STATE_IDLE;
    volly_mutex_unlock(&g_app.pcm_lock);

    free(g_app.pause_buffer);   g_app.pause_buffer   = NULL;
    free(g_app.edit_selection); g_app.edit_selection = NULL;
    g_app.paused = false;

    if (g_app.cfg.audio_auto_pause_media) {
        volly_media_resume_paused();
    }

    volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_HIDDEN, false);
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

static void open_history_picker(void) {
    if (g_app.state != WIN_STATE_IDLE) return;
    VollyVec entries;
    volly_history_load(g_app.ram_hist_path, g_app.disk_hist_path, &g_app.cfg, &entries);
    if (entries.len == 0) {
        volly_vec_clear(&entries);
        return;
    }
    bool copy_only = false;
    char *picked = volly_win_picker_select(g_app.hinst, &g_app.cfg, g_app.active_lang, &entries, &copy_only);
    volly_vec_clear(&entries);
    if (picked && *picked) {
        if (copy_only) volly_win_copy_text(picked);
        else           volly_win_paste_text(picked, g_app.cfg.asr_restore_clipboard, false);
    }
    free(picked);
}

static void on_win_settings_changed(const VollyConfig *cfg, void *userdata) {
    (void)userdata;
    if (g_app.hud && cfg) {
        volly_win_hud_reload_config(g_app.hud, cfg);
    }
    update_tray_tooltip();
}

static void open_quick_settings(void) {
    if (volly_win_settings_is_open()) {
        volly_win_settings_request_close();
        return;
    }
    if (g_app.state == WIN_STATE_RECORDING) {
        cancel_recording();
    }
    if (g_app.state != WIN_STATE_IDLE) return;
    volly_win_settings_run(
        g_app.hinst,
        &g_app.cfg,
        g_app.cfg_path,
        g_app.active_lang,
        g_app.active_mic,
        on_win_settings_changed,
        NULL
    );
    if (g_app.hud) volly_win_hud_reload_config(g_app.hud, &g_app.cfg);
    update_tray_tooltip();
}

static void run_guard_and_idle_tick(void) {
    if (g_app.state != WIN_STATE_IDLE) return;

    VollyGameGuardStatus gs = volly_win_game_guard_check(&g_app.cfg);
    if (gs.active && !g_app.auto_game_mode) {
        g_app.auto_game_mode = true;
        if (g_app.model_loaded) unload_models_now();
        update_tray_tooltip();
    } else if (!gs.active && g_app.auto_game_mode) {
        g_app.auto_game_mode = false;
        update_tray_tooltip();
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
        case WM_VOLLY_HOTKEY:
            switch ((VollyWinHotkeyAction)wp) {
                case VOLLY_HK_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false);
                    break;
                case VOLLY_HK_PAUSE_TOGGLE:
                    if (g_app.state == WIN_STATE_RECORDING) {
                        g_app.paused = true;
                        stop_recording(true, false);
                    } else if (g_app.state == WIN_STATE_IDLE && g_app.paused) {
                        g_app.paused = false;
                        start_recording(false);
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
                    if (g_app.state == WIN_STATE_IDLE) start_recording(true);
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

        case WM_VOLLY_HUD_LEVEL:
            volly_win_hud_set_level(g_app.hud, (float)wp / 1000.0f);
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
            g_app.last_activity_us = volly_time_monotonic_us();
            if (!g_app.paused && g_app.cfg.audio_auto_pause_media) {
                volly_media_resume_paused();
            }
            volly_win_hud_set_mode(g_app.hud, VOLLY_GLOW_HIDDEN, false);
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
                else if (g_app.state == WIN_STATE_IDLE) start_recording(false);
            }
            return 0;

        case WM_COMMAND: {
            UINT cmd = LOWORD(wp);
            if (cmd == VOLLY_TRAY_CMD_MIC_DEFAULT) {
                g_app.active_mic[0] = '\0';
                return 0;
            }
            if (cmd >= VOLLY_TRAY_CMD_MIC_BASE &&
                cmd < (UINT)(VOLLY_TRAY_CMD_MIC_BASE + (int)g_app.tray_mic_count)) {
                size_t idx = (size_t)(cmd - VOLLY_TRAY_CMD_MIC_BASE);
                volly_strlcpy(g_app.active_mic, g_app.tray_mics[idx].name, sizeof(g_app.active_mic));
                return 0;
            }
            switch (cmd) {
                case VOLLY_TRAY_CMD_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false);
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
        "vocabulary = [\"Volly\", \"C17\", \"Ollama\", \"Vulkan\"]\n\n"
        "[asr]\n"
        "idle_unload_secs = 300\n"
        "restore_clipboard = true\n\n"
        "[audio]\n"
        "# Leave empty for Windows default mic, or set a substring like \"HyperX QuadCast\" (also switchable from System Tray!)\n"
        "device = \"\"\n"
        "noise_gate_db = -32.0\n\n"
        "[preview]\n"
        "enabled = true\n"
        "interval_ms = 450\n\n"
        "[language]\n"
        "primary = \"en\"\n"
        "secondary = \"tr\"\n\n"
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

    /* Quick-Settings HUD 1:1 Linux visual parity snapshot dump (`--settings-dump <dir>`)! */
    if (cmdline && strstr(cmdline, "--settings-dump")) {
        SetProcessDPIAware();
        VollyConfig scfg = {0};
        volly_config_load(&scfg, NULL, NULL, NULL);
        scfg.edge_margin_px = 26;
        const char *dir = strstr(cmdline, "--settings-dump");
        dir += strlen("--settings-dump");
        while (*dir == ' ') dir++;
        char out_dir[260] = ".";
        if (*dir) volly_strlcpy(out_dir, dir, sizeof(out_dir));

        char b1[320], b2[320], b3[320], b4[320], b5[320], b6[320], b7[320];
        snprintf(b1, sizeof(b1), "%s\\win_set_browse.bmp",        out_dir);
        snprintf(b2, sizeof(b2), "%s\\win_set_position.bmp",      out_dir);
        snprintf(b3, sizeof(b3), "%s\\win_set_theme.bmp",         out_dir);
        snprintf(b4, sizeof(b4), "%s\\win_set_custom_studio.bmp", out_dir);
        snprintf(b5, sizeof(b5), "%s\\win_set_captions.bmp",      out_dir);
        snprintf(b6, sizeof(b6), "%s\\win_set_slider.bmp",        out_dir);
        snprintf(b7, sizeof(b7), "%s\\win_set_top_right.bmp",     out_dir);

        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_BROWSE,        b1);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_POSITION,      b2);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_THEME,         b3);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_CUSTOM_STUDIO, b4);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_CAPTIONS,      b5);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_SLIDER_MARGIN, b6);
        volly_win_settings_render_snapshot_bmp(hinst, &scfg, "en", VOLLY_WIN_SET_SNAP_TOP_RIGHT,     b7);

        volly_config_clear(&scfg);
        return 0;
    }

    /* Headless/live visual showcase flags (`--preview-dump <dir>` or `--preview`) for testing Windows HUD! */
    if (cmdline && strstr(cmdline, "--preview-dump")) {
        SetProcessDPIAware();
        VollyConfig pcfg = {0};
        volly_config_load(&pcfg, NULL, NULL, NULL);
        VollyWinHud *phud = volly_win_hud_create(hinst, &pcfg);
        if (phud) {
            const char *dir = strstr(cmdline, "--preview-dump");
            dir += strlen("--preview-dump");
            while (*dir == ' ') dir++;
            char out_dir[260] = ".";
            if (*dir) volly_strlcpy(out_dir, dir, sizeof(out_dir));
            char p1[320], p2[320], p3[320], p4[320], p5[320], p6[320], p7[320];
            snprintf(p1, sizeof(p1), "%s\\win_preview_recording.bmp",     out_dir);
            snprintf(p2, sizeof(p2), "%s\\win_preview_polishing.bmp",     out_dir);
            snprintf(p3, sizeof(p3), "%s\\win_preview_edit.bmp",          out_dir);
            snprintf(p4, sizeof(p4), "%s\\win_preview_lang_tr.bmp",       out_dir);
            snprintf(p5, sizeof(p5), "%s\\win_preview_picker.bmp",        out_dir);
            snprintf(p6, sizeof(p6), "%s\\win_preview_picker_search.bmp", out_dir);
            snprintf(p7, sizeof(p7), "%s\\win_preview_top_right.bmp",     out_dir);

            /* 1. Recording with exact Linux expressive volume-mapped captions! */
            static const VollyWinCaptionWord kDemo[] = {
                { "whisper", 0.05f, 0.08f, 0.06f },
                { "softly,", 0.10f, 0.14f, 0.12f },
                { "speak",   0.40f, 0.48f, 0.44f },
                { "normal,", 0.42f, 0.50f, 0.45f },
                { "or",      0.52f, 0.62f, 0.58f },
                { "SHOUT",   0.92f, 1.00f, 0.94f },
                { "LOUD!",   0.95f, 1.00f, 0.90f },
            };
            volly_win_hud_set_mode(phud, VOLLY_GLOW_RECORDING, false);
            for (int i = 0; i < 26; i++) {
                float env = sinf((float)i / 25.0f * 3.14159f);
                float v = 0.18f + 0.72f * env * (0.45f + 0.55f * fabsf(sinf((float)i * 0.55f)));
                volly_win_hud_set_level(phud, v);
            }
            volly_win_hud_set_kinetic_caption(phud, kDemo, VOLLY_ARRAY_LEN(kDemo), VOLLY_EXPR_CHAR);
            volly_win_hud_render_snapshot_bmp(phud, 1.4, 5, 1.0, p1);

            /* 2. Polishing with multi-line streaming caption & single feathered sine wave */
            volly_win_hud_set_mode(phud, VOLLY_GLOW_TRANSCRIBING, false);
            volly_win_hud_set_stage(phud, "Polishing");
            volly_win_hud_set_caption(phud, "Whisper softly, speak normal, or shout loud — buttery spring captions.");
            volly_win_hud_render_snapshot_bmp(phud, 2.2, 5, 1.0, p2);

            /* 3. Voice Edit mode (warm gold-rose glow + gold "Editing" label) */
            volly_win_hud_set_mode(phud, VOLLY_GLOW_TRANSCRIBING, true);
            volly_win_hud_set_stage(phud, "Editing");
            volly_win_hud_set_caption(phud, "Voice Edit shifts to a warm gold-rose glow while transforming text.");
            volly_win_hud_render_snapshot_bmp(phud, 2.8, 5, 1.0, p3);

            /* 4. Language Switch capsule (`[ TR ] · Türkçe` + crimson glow) */
            volly_win_hud_set_mode(phud, VOLLY_GLOW_HIDDEN, false);
            volly_win_hud_set_caption(phud, "");
            volly_map_set(&pcfg.lang_themes, "tr", volly_strdup("crimson"));
            volly_win_hud_show_lang_badge(phud, "en", "tr", &pcfg);
            volly_win_hud_render_snapshot_bmp(phud, 3.4, 0, 1.0, p4);

            volly_win_hud_destroy(phud);

            /* 5. Interactive History Picker with depth-of-field blurred wheel! */
            VollyVec demo_hist;
            volly_vec_init(&demo_hist, free);
            static const char *const kHist[] = {
                "Don't stop until the Windows version looks identical to Linux...",
                "I want you to take a screenshot of the Linux one and use it as base design.",
                "Automatic 3-layer Game Mode unloads VRAM to 0 MB when games start.",
                "Switch microphones anytime from the Windows System Tray menu.",
            };
            for (size_t i = 0; i < VOLLY_ARRAY_LEN(kHist); i++) {
                VollyHistoryEntry *e = (VollyHistoryEntry *)calloc(1, sizeof(VollyHistoryEntry));
                if (e) {
                    e->ts      = 1700000000 - (int64_t)(i * 60);
                    e->profile = volly_strdup("terminal");
                    e->text    = volly_strdup(kHist[i]);
                    volly_vec_push(&demo_hist, e);
                }
            }
            volly_win_picker_render_snapshot_bmp(hinst, &pcfg, "en", &demo_hist, "", p5);
            /* 6. Interactive History Picker with active search query ("Linux" luminous match glow!) */
            volly_win_picker_render_snapshot_bmp(hinst, &pcfg, "en", &demo_hist, "Linux", p6);
            for (size_t i = 0; i < demo_hist.len; i++) {
                VollyHistoryEntry *e = (VollyHistoryEntry *)demo_hist.items[i];
                free(e->profile);
                free(e->text);
            }
            volly_vec_clear(&demo_hist);

            /* 7. Top-Right orientation check (right-aligned pill, captions flipped BELOW, top-edge glow!) */
            pcfg.position = VOLLY_POS_TOP_RIGHT;
            VollyWinHud *thud = volly_win_hud_create(hinst, &pcfg);
            if (thud) {
                volly_win_hud_set_mode(thud, VOLLY_GLOW_RECORDING, false);
                for (int i = 0; i < 26; i++) {
                    float env = sinf((float)i / 25.0f * 3.14159f);
                    volly_win_hud_set_level(thud, 0.22f + 0.68f * env * (0.45f + 0.55f * fabsf(sinf((float)i * 0.55f))));
                }
                volly_win_hud_set_kinetic_caption(thud, kDemo, VOLLY_ARRAY_LEN(kDemo), VOLLY_EXPR_CHAR);
                volly_win_hud_render_snapshot_bmp(thud, 1.4, 5, 1.0, p7);
                volly_win_hud_destroy(thud);
            }
        }
        volly_config_clear(&pcfg);
        return 0;
    }

    if (cmdline && strstr(cmdline, "--preview")) {
        SetProcessDPIAware();
        VollyConfig pcfg = {0};
        volly_config_load(&pcfg, NULL, NULL, NULL);
        VollyWinHud *phud = volly_win_hud_create(hinst, &pcfg);
        if (phud) {
            volly_win_hud_set_mode(phud, VOLLY_GLOW_RECORDING, false);
            volly_win_hud_set_caption(phud, "Volly Windows HUD — live ambient glow preview");
            int64_t t0 = volly_time_monotonic_us();
            MSG pmsg;
            while ((volly_time_monotonic_us() - t0) < 9000000LL) {
                double el = (double)(volly_time_monotonic_us() - t0) / 1000000.0;
                if (el < 4.0) {
                    volly_win_hud_set_level(phud, 0.30f + 0.60f * fabsf(sinf((float)el * 5.2f)));
                } else if (el < 6.8) {
                    volly_win_hud_set_mode(phud, VOLLY_GLOW_TRANSCRIBING, false);
                    volly_win_hud_set_stage(phud, "Polishing");
                } else {
                    volly_win_hud_set_mode(phud, VOLLY_GLOW_HIDDEN, false);
                    volly_win_hud_set_caption(phud, "");
                    volly_map_set(&pcfg.lang_themes, "tr", volly_strdup("crimson"));
                    volly_win_hud_show_lang_badge(phud, "en", "tr", &pcfg);
                }
                while (PeekMessageW(&pmsg, NULL, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&pmsg);
                    DispatchMessageW(&pmsg);
                }
                Sleep(30);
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

    SetProcessDPIAware();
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

    g_app.hud = volly_win_hud_create(hinst, &g_app.cfg);
    volly_win_tray_create(g_app.msg_hwnd);
    volly_win_hotkeys_install(g_app.msg_hwnd, g_app.cfg.double_tap_ms);
    SetTimer(g_app.msg_hwnd, GUARD_TIMER_ID, GUARD_INTERVAL_MS, NULL);
    update_tray_tooltip();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    KillTimer(g_app.msg_hwnd, GUARD_TIMER_ID);
    cancel_recording();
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
