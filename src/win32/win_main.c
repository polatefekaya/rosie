/* Rosie for Windows — Native C17 Single-Binary Entrypoint (src/win32/win_main.c).
 *
 * Unifies:
 *  - Pure-C17 portable `src/core/` (config, prompts, voice commands, history, spring physics, glow)
 *  - Unified Gemma 4 Audio + LLM engine (`rosie_gemma_ctx` via llama.cpp + libmtmd)
 *  - Native WASAPI 16 kHz mic capture (`win_audio`)
 *  - Native CPU-only ONNX "Hey Rosie" Wake-Word listener (`win_wake`) + Auto-Stop on Silence
 *  - OS-level RegisterHotKey + AltGr-safe WH_KEYBOARD_LL chord hotkeys (`win_hotkeys`)
 *  - Active-window App-Aware SendInput delivery (`win_deliver`)
 *  - 3-layer windowed/fullscreen/DXGI Game Guard (`win_game_guard`) -> 0 MB VRAM while gaming!
 *  - 144 Hz DirectComposition + Direct2D + DirectWrite GPU HUD, History Picker & Quick Settings
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include "core/rosie_audio_dsp.h"
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_hallucination.h"
#include "core/rosie_history.h"
#include "core/rosie_hub_model.h"
#include "core/rosie_media.h"
#include "core/rosie_pipeline.h"
#include "core/rosie_pqc.h"
#include "core/rosie_prompt.h"
#include "core/rosie_remote.h"
#include "core/rosie_runtime.h"
#include "core/rosie_loopback.h"
#include "core/rosie_server.h"
#include "core/rosie_speaker.h"
#include "core/rosie_tls.h"
#include "core/rosie_tts.h"
#ifdef ROSIE_HAS_LLAMA
  #include "core/rosie_gemma_ctx.h"
#endif

#undef WIN32_LEAN_AND_MEAN
#include "win_agent.h"
#include "win_vdisplay.h"
#include "win_game_input.h"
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
#define WM_ROSIE_HUD_LEVEL     (WM_APP + 201)
#define WM_ROSIE_HUD_CAPTION   (WM_APP + 202)
#define WM_ROSIE_JOB_DONE      (WM_APP + 203)
#define WM_ROSIE_HUD_KINETIC   (WM_APP + 204)
#define WM_ROSIE_WAKE_TRIGGER  (WM_APP + 205)
#define WM_ROSIE_AUTO_STOP     (WM_APP + 206)
#define WM_ROSIE_BG_CHUNK      (WM_APP + 207)
#define WM_ROSIE_HUB_ACTION    (WM_APP + 208)
#define WM_ROSIE_CHAT_CONTINUE (WM_APP + 209)
#define WM_ROSIE_HUD_STAGE     (WM_APP + 210)
#define WIN_CHUNK_POLL_SAMPLES (ROSIE_WIN_SAMPLE_RATE / 5) /* 200 ms */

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
    RosieWinHud     *hud;
    RosieWinWake    *wake;
    RosieWinAgent    *win_agent;
    RosieWinVDisplay *win_vdisplay;
    RosieWinGameInput *win_game_input;
    RosieRuntime     runtime;
    RosieSpeakerEncoder *spk_enc;
    RosieTts        *tts;
    bool             chat_mode_active;
    bool             chat_look_screen;
    char             wake_mic_bound[128];
    RosieConfig      cfg;
    char            *cfg_path;
    char            *ram_hist_path;
    char            *disk_hist_path;
    char             active_lang[16];
    char             active_mic[128];
    RosieWinMicInfo  tray_mics[ROSIE_WIN_MAX_MICS];
    size_t           tray_mic_count;

    WinState         state;
    bool             manual_game_mode;
    bool             auto_game_mode;
    bool             model_loaded;
    bool             paused;
    bool             voice_edit_active;
    bool             auto_submit_armed;
    bool             wake_session;
    bool             recording_hushed; /* Auto-Hush or Incognito: zero history/preview */
    bool             panic_locked;     /* Panic Lock / Idle Auto-Lock active */
    char            *edit_selection;
    char            *pause_buffer;
    char             last_sentence[200];
    int64_t          last_activity_us;

    /* Auto-stop on silence tracking (accessed on WASAPI callback thread under pcm_lock) */
    int64_t          rec_start_us;
    int64_t          last_speech_us;
    bool             speech_heard;
    atomic_bool      auto_stop_posted;

    RosieMutex       pcm_lock;
    RosieWinAudio   *audio;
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

    /* Symmetrical TLS 1.3 Server & Remote Thin-Client */
    RosieServer       *net_server;
    char               srv_bind_active[64];
    int                srv_port_active;
    char               srv_token_active[128];
    char               srv_pq_pin_active[128];

    RosieRemoteClient *remote;
    bool               remote_recording;
    char               rem_host_bound[128];
    int                rem_port_bound;
    char               rem_token_bound[128];
    char               rem_pin_bound[65];
    RosieNetCodec      rem_codec_bound;
} WinApp;

static WinApp g_app;

static void sync_wake_listener(void);
static void unload_models_now(void);
static void sync_network_server(void);
static void sync_remote_client(void);

/* ---------- Windows Symmetrical TLS 1.3 Server & Thin-Client Hooks ---------- */

static void win_srv_get_config(RosieConfig *out_cfg, void *ud) {
    (void)ud;
    rosie_config_load(out_cfg, g_app.cfg_path, NULL, NULL);
}

static bool win_srv_is_game_mode(void *ud) {
    (void)ud;
    return g_app.manual_game_mode || g_app.auto_game_mode;
}

static void win_srv_get_hist(char *ram_out, size_t rcap, char *disk_out, size_t dcap, void *ud) {
    (void)ud;
    if (ram_out && rcap > 0)   rosie_strlcpy(ram_out, g_app.ram_hist_path ? g_app.ram_hist_path : "", rcap);
    if (disk_out && dcap > 0)  rosie_strlcpy(disk_out, g_app.disk_hist_path ? g_app.disk_hist_path : "", dcap);
}

static void win_srv_get_lang(char *out, size_t cap, void *ud) {
    (void)ud;
    rosie_strlcpy(out, g_app.active_lang, cap);
}

static void win_srv_set_lang(const char *lang, void *ud) {
    (void)ud;
    if (lang && *lang) rosie_strlcpy(g_app.active_lang, lang, sizeof(g_app.active_lang));
}

static void win_srv_deliver_to_desktop(const char *text, bool auto_submit, void *ud) {
    (void)ud;
    if (text && *text) {
        bool hushed = g_app.cfg.privacy_incognito ||
                      (g_app.cfg.privacy_auto_hush && rosie_win_is_sensitive_foreground(NULL, 0));
        rosie_win_paste_text_ex(text, g_app.cfg.asr_restore_clipboard, auto_submit, hushed);
    } else if (auto_submit) {
        rosie_win_send_return();
    }
}

static RosieLoopbackStream *g_win_desk_audio = NULL;

static void on_win_desktop_audio_samples(const float *samples, size_t n_samples, void *ud) {
    (void)ud;
    if (!g_app.net_server || !samples || n_samples == 0u) return;
    rosie_server_push_desktop_audio(g_app.net_server, samples, n_samples, ROSIE_LOOPBACK_SAMPLE_RATE);
}

#ifdef ROSIE_HAS_OPUS
static void on_win_desktop_audio_hifi(const float *interleaved_pcm, size_t n_frames,
                                      int sample_rate, int channels, void *ud) {
    (void)ud;
    if (!g_app.net_server || !interleaved_pcm || n_frames == 0u) return;
    rosie_server_push_desktop_audio_ex(g_app.net_server, interleaved_pcm, n_frames, sample_rate, channels);
}
#endif

static void win_srv_desktop_audio_toggle(bool enable, void *ud) {
    (void)ud;
    const RosieLoopbackBackend *lb = rosie_loopback_backend();
    if (!lb) return;
    if (enable) {
        if (!g_win_desk_audio) {
#ifdef ROSIE_HAS_OPUS
            if (lb->start_hifi) {
                g_win_desk_audio = lb->start_hifi(on_win_desktop_audio_hifi, &g_app);
            }
#endif
            if (!g_win_desk_audio && lb->start) {
                g_win_desk_audio = lb->start(on_win_desktop_audio_samples, &g_app);
            }
        }
    } else if (g_win_desk_audio) {
        if (lb->stop) lb->stop(g_win_desk_audio);
        g_win_desk_audio = NULL;
    }
}

static bool win_srv_clipboard_set(const char *utf8_text, void *ud) {
    (void)ud;
    if (!utf8_text) return false;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, NULL, 0);
    if (wlen <= 0) return false;
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, (size_t)wlen * sizeof(wchar_t));
    if (!hmem) return false;
    wchar_t *dst = (wchar_t *)GlobalLock(hmem);
    if (!dst) { GlobalFree(hmem); return false; }
    MultiByteToWideChar(CP_UTF8, 0, utf8_text, -1, dst, wlen);
    GlobalUnlock(hmem);
    if (!OpenClipboard(NULL)) { GlobalFree(hmem); return false; }
    EmptyClipboard();
    if (!SetClipboardData(CF_UNICODETEXT, hmem)) {
        CloseClipboard();
        GlobalFree(hmem);
        return false;
    }
    CloseClipboard();
    return true;
}

static bool win_srv_clipboard_get(char *out_buf, size_t out_cap, void *ud) {
    (void)ud;
    if (!out_buf || out_cap == 0u) return false;
    out_buf[0] = '\0';
    if (!OpenClipboard(NULL)) return false;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    bool ok = false;
    if (h) {
        const wchar_t *src = (const wchar_t *)GlobalLock(h);
        if (src) {
            int n = WideCharToMultiByte(CP_UTF8, 0, src, -1, out_buf, (int)out_cap, NULL, NULL);
            if (n > 0) ok = true;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return ok;
}

static void win_srv_remote_voice_audio(
    const float *pcm_16k,
    size_t       n_samples,
    bool         is_owner_conn,
    bool         device_trusted_owner,
    bool         is_chat_session,
    const char  *device_name,
    void        *ud
) {
    (void)device_name;
    (void)ud;
    if (!g_app.runtime.initialized) return;
    RosieSpkIdResult spk_res;
    if (rosie_runtime_identify_remote_pcm(&g_app.runtime, g_app.spk_enc, pcm_16k, n_samples,
                                          is_owner_conn, device_trusted_owner, is_chat_session,
                                          &spk_res) && g_app.net_server) {
        VwpSpeakerCtxMsg sctx;
        memset(&sctx, 0, sizeof(sctx));
        if (spk_res.tier != ROSIE_SPK_MATCH_NONE && spk_res.name[0] && !spk_res.spoof_suspected) {
            rosie_strlcpy(sctx.speaker_name, spk_res.name, sizeof(sctx.speaker_name));
            sctx.role = (uint8_t)spk_res.role;
            sctx.halo = (uint8_t)((spk_res.role == ROSIE_ROLE_OWNER) ? ROSIE_HALO_OWNER
                                 : (spk_res.role == ROSIE_ROLE_TRUSTED) ? ROSIE_HALO_TRUSTED
                                 : ROSIE_HALO_LOCKED);
        } else {
            sctx.role = (uint8_t)ROSIE_ROLE_SANDBOX;
            sctx.halo = (uint8_t)ROSIE_HALO_LOCKED;
        }
        rosie_strlcpy(sctx.lang, spk_res.preferred_lang[0] ? spk_res.preferred_lang : "en",
                      sizeof(sctx.lang));
        rosie_server_broadcast_speaker_ctx(g_app.net_server, &sctx);
    }
}

static size_t win_srv_enroll_speaker_pcm(
    const char  *profile_name,
    const float *pcm_16k,
    size_t       n_samples,
    char        *detail_out,
    size_t       detail_cap,
    void        *ud
) {
    (void)ud;
    if (!g_app.runtime.initialized || !g_app.spk_enc) {
        if (detail_out && detail_cap > 0u) rosie_strlcpy(detail_out, "ERR:Speaker encoder unavailable", detail_cap);
        return 0u;
    }
    return rosie_runtime_enroll_speaker_pcm(&g_app.runtime, g_app.spk_enc, profile_name,
                                            pcm_16k, n_samples, detail_out, detail_cap);
}

static bool win_srv_remote_input(
    const VwpRemoteInputMsg *in,
    int32_t src_x, int32_t src_y, int32_t src_w, int32_t src_h,
    void *ud
) {
    (void)ud;
    if (!g_app.win_agent || !in) return false;
    return rosie_win_agent_remote_input(g_app.win_agent, in, src_x, src_y, src_w, src_h);
}

static void sync_network_server(void) {
    if (!g_app.cfg.server_enabled) {
        if (g_app.net_server) {
            rosie_server_stop(g_app.net_server);
            g_app.net_server = NULL;
        }
        return;
    }
    const char *bind_addr = (g_app.cfg.server_bind && *g_app.cfg.server_bind) ? g_app.cfg.server_bind : "0.0.0.0";
    int port = g_app.cfg.server_port > 0 ? g_app.cfg.server_port : 7878;
    const char *tok = (g_app.cfg.server_token && *g_app.cfg.server_token) ? g_app.cfg.server_token : "";

    char gen_tok[65] = "";
    if (!*tok && rosie_tls_generate_token(gen_tok)) {
        tok = gen_tok;
        if (g_app.cfg_path) {
            char qbuf[80];
            snprintf(qbuf, sizeof(qbuf), "\"%s\"", gen_tok);
            rosie_config_write_key(g_app.cfg_path, "server", "token", qbuf);
            free(g_app.cfg.server_token);
            g_app.cfg.server_token = rosie_strdup(gen_tok);
        }
    }

    const char *pq_pin = (g_app.cfg.server_pq_pin && *g_app.cfg.server_pq_pin)
                       ? g_app.cfg.server_pq_pin : rosie_env("ROSIE_PQ_PIN");
    if (!pq_pin) pq_pin = "";

    if (g_app.net_server) {
        if (port == g_app.srv_port_active && strcmp(bind_addr, g_app.srv_bind_active) == 0) {
            if (strcmp(tok, g_app.srv_token_active) != 0) {
                rosie_server_set_token(g_app.net_server, tok);
                rosie_strlcpy(g_app.srv_token_active, tok, sizeof(g_app.srv_token_active));
            }
            if (strcmp(pq_pin, g_app.srv_pq_pin_active) != 0) {
                rosie_server_set_pq_pin(g_app.net_server, pq_pin[0] ? pq_pin : NULL);
                rosie_secure_zero(g_app.srv_pq_pin_active, sizeof(g_app.srv_pq_pin_active));
                rosie_strlcpy(g_app.srv_pq_pin_active, pq_pin, sizeof(g_app.srv_pq_pin_active));
            }
            return;
        }
        rosie_server_stop(g_app.net_server);
        g_app.net_server = NULL;
    }

    RosieServerHooks hooks = {
        .get_config          = win_srv_get_config,
        .is_game_mode_active = win_srv_is_game_mode,
        .get_history_paths   = win_srv_get_hist,
        .get_active_lang     = win_srv_get_lang,
        .set_active_lang     = win_srv_set_lang,
        .deliver_to_desktop  = win_srv_deliver_to_desktop,
        .on_remote_voice_audio = win_srv_remote_voice_audio,
        .enroll_speaker_pcm    = win_srv_enroll_speaker_pcm,
        .screen_capture      = g_app.win_agent ? rosie_win_agent_screen_capture_backend(g_app.win_agent) : NULL,
        .virtual_display     = g_app.win_vdisplay ? rosie_win_vdisplay_backend(g_app.win_vdisplay) : NULL,
        .virtual_mic         = rosie_virtual_mic_backend(),
        .game_input          = g_app.win_game_input ? rosie_win_game_input_backend(g_app.win_game_input) : NULL,
        .remote_input        = win_srv_remote_input,
        .desktop_audio_toggle = win_srv_desktop_audio_toggle,
        .clipboard_set       = win_srv_clipboard_set,
        .clipboard_get       = win_srv_clipboard_get,
        .userdata            = &g_app,
        .pq_pairing_pin      = pq_pin[0] ? pq_pin : NULL,
    };
    g_app.net_server = rosie_server_start(bind_addr, port, tok, &hooks);
    if (g_app.net_server) {
        rosie_strlcpy(g_app.srv_bind_active, bind_addr, sizeof(g_app.srv_bind_active));
        g_app.srv_port_active = port;
        rosie_strlcpy(g_app.srv_token_active, tok, sizeof(g_app.srv_token_active));
        rosie_secure_zero(g_app.srv_pq_pin_active, sizeof(g_app.srv_pq_pin_active));
        rosie_strlcpy(g_app.srv_pq_pin_active, pq_pin, sizeof(g_app.srv_pq_pin_active));
        RosieServerStatus st;
        rosie_server_get_status(g_app.net_server, &st);
        rosie_win_log("server: TLS 1.3 listening on wss://%s:%d (fp=%.12s...)",
                      st.local_ip, st.port, st.cert_fingerprint);
    } else {
        rosie_win_log("server: FAILED to start TLS 1.3 listener on %s:%d (tls=%d)",
                      bind_addr, port, rosie_tls_available() ? 1 : 0);
    }
}

static void on_win_remote_preview(const VwpPreviewMsg *pm, void *ud) {
    (void)ud;
    if (!pm || pm->word_count == 0 || !g_app.msg_hwnd) return;
    WinKineticMsg *km = (WinKineticMsg *)calloc(1, sizeof(*km));
    if (!km) return;
    size_t n = pm->word_count > 28 ? 28 : pm->word_count;
    km->count = n;
    for (size_t i = 0; i < n; i++) {
        rosie_strlcpy(km->words[i], pm->words[i].text ? pm->words[i].text : "", sizeof(km->words[i]));
        float u = (float)pm->words[i].loudness / 255.0f;
        km->u_start[i] = u; km->u_peak[i] = u; km->u_end[i] = u;
    }
    if (!PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_KINETIC, 0, (LPARAM)km)) free(km);
}

static void on_win_remote_delta(const char *partial_text, void *ud) {
    (void)ud;
    if (!g_app.msg_hwnd || !partial_text || !*partial_text) return;
    char *copy = rosie_strdup(partial_text);
    if (copy && !PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_CAPTION, 0, (LPARAM)copy)) free(copy);
}

static void on_win_remote_final(const VwpFinalMsg *fm, void *ud) {
    (void)ud;
    if (!fm) return;
    if (!atomic_load(&g_app.cancel_req)) {
        if (fm->action == ROSIE_PIPE_LANG_SWITCH && fm->next_lang[0]) {
            rosie_strlcpy(g_app.active_lang, fm->next_lang, sizeof(g_app.active_lang));
        } else if (fm->action == ROSIE_PIPE_SEND_ONLY) {
            rosie_win_send_return();
        } else if (fm->action == ROSIE_PIPE_DELIVER && fm->final_text && *fm->final_text) {
            bool hushed = g_app.recording_hushed || g_app.cfg.privacy_incognito ||
                          (g_app.cfg.privacy_auto_hush && rosie_win_is_sensitive_foreground(NULL, 0));
            if (!hushed) {
                rosie_history_append(g_app.ram_hist_path, g_app.disk_hist_path, &g_app.cfg,
                                     fm->final_text, fm->history_tag[0] ? fm->history_tag : "remote");
            }
            rosie_win_paste_text_ex(fm->paste_text ? fm->paste_text : fm->final_text,
                                    g_app.cfg.asr_restore_clipboard, fm->auto_submit, hushed);
        }
    }
    if (g_app.msg_hwnd) PostMessageW(g_app.msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
}

static void on_win_remote_lang(const char *lang, void *ud) {
    (void)ud;
    if (lang && *lang) rosie_strlcpy(g_app.active_lang, lang, sizeof(g_app.active_lang));
}

static void on_win_remote_error(uint16_t code, const char *message, void *ud) {
    (void)code; (void)message; (void)ud;
    if (g_app.msg_hwnd) PostMessageW(g_app.msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
}

static void sync_remote_client(void) {
    if (!g_app.cfg.remote_enabled || !g_app.cfg.remote_host || !*g_app.cfg.remote_host) {
        if (g_app.remote) {
            rosie_remote_destroy(g_app.remote);
            g_app.remote = NULL;
        }
        return;
    }

    /* Thin-client mode: 0 MB local VRAM! */
    unload_models_now();

    const char *host = g_app.cfg.remote_host;
    int port = g_app.cfg.remote_port > 0 ? g_app.cfg.remote_port : 7878;
    const char *tok = g_app.cfg.remote_token ? g_app.cfg.remote_token : "";
    const char *pin = g_app.cfg.remote_cert_pin ? g_app.cfg.remote_cert_pin : "";
    RosieNetCodec codec = g_app.cfg.remote_codec;

    if (g_app.remote &&
        strcmp(host, g_app.rem_host_bound) == 0 &&
        port == g_app.rem_port_bound &&
        strcmp(tok, g_app.rem_token_bound) == 0 &&
        strcmp(pin, g_app.rem_pin_bound) == 0 &&
        codec == g_app.rem_codec_bound) {
        return;
    }
    if (g_app.remote) {
        rosie_remote_destroy(g_app.remote);
        g_app.remote = NULL;
    }

    RosieRemoteParams p;
    memset(&p, 0, sizeof(p));
    rosie_strlcpy(p.host, host, sizeof(p.host));
    p.port = port;
    rosie_strlcpy(p.token, tok, sizeof(p.token));
    rosie_strlcpy(p.cert_pin, pin, sizeof(p.cert_pin));
    rosie_strlcpy(p.device_name, "rosie-windows", sizeof(p.device_name));
    p.codec_pref = codec;

    const char *env_pq = rosie_env("ROSIE_PQ_PIN");
    if (env_pq && *env_pq) rosie_strlcpy(p.pq_pin, env_pq, sizeof(p.pq_pin));

    RosieRemoteCallbacks cbs = {
        .on_preview   = on_win_remote_preview,
        .on_delta     = on_win_remote_delta,
        .on_final     = on_win_remote_final,
        .on_lang_sync = on_win_remote_lang,
        .on_error     = on_win_remote_error,
        .userdata     = &g_app,
    };
    g_app.remote = rosie_remote_create(&p, &cbs);
    rosie_secure_zero(p.pq_pin, sizeof(p.pq_pin));
    rosie_secure_zero(p.token, sizeof(p.token));
    if (g_app.win_agent) rosie_win_agent_set_remote(g_app.win_agent, g_app.remote);
    rosie_strlcpy(g_app.rem_host_bound, host, sizeof(g_app.rem_host_bound));
    g_app.rem_port_bound = port;
    rosie_strlcpy(g_app.rem_token_bound, tok, sizeof(g_app.rem_token_bound));
    rosie_strlcpy(g_app.rem_pin_bound, pin, sizeof(g_app.rem_pin_bound));
    g_app.rem_codec_bound = codec;
}

static void update_tray_tooltip(void) {
    wchar_t tip[128];
    if (g_app.panic_locked) {
        swprintf(tip, 128, L"Rosie — Locked (Panic Lock)");
    } else if (g_app.state == WIN_STATE_RECORDING) {
        swprintf(tip, 128, L"Rosie — Recording (%hs)...", g_app.active_lang);
    } else if (g_app.state == WIN_STATE_PROCESSING) {
        swprintf(tip, 128, L"Rosie — Polishing (%hs)...", g_app.active_lang);
    } else if (g_app.manual_game_mode || g_app.auto_game_mode) {
        swprintf(tip, 128, L"Rosie — Game Mode (0 MB VRAM)");
    } else if (g_app.cfg.privacy_incognito) {
        swprintf(tip, 128, L"Rosie — Incognito (%hs) | Zero Disk Writes", g_app.active_lang);
    } else if (rosie_win_wake_is_running(g_app.wake)) {
        swprintf(tip, 128, L"Rosie — Ready (%hs) | \"Hey Rosie\" or RCtrl+RAlt", g_app.active_lang);
    } else {
        swprintf(tip, 128, L"Rosie — Ready (%hs) | RCtrl+RAlt", g_app.active_lang);
    }
    rosie_win_tray_set_tooltip(tip);
}

static void unload_models_now(void) {
#ifdef ROSIE_HAS_LLAMA
    rosie_gemma_unload();
#endif
    g_app.model_loaded = false;
}

static void on_win_wake_triggered(float score, void *userdata) {
    WinApp *a = (WinApp *)userdata;
    if (!a || !a->msg_hwnd) return;
    PostMessageW(a->msg_hwnd, WM_ROSIE_WAKE_TRIGGER, (WPARAM)(int)(score * 1000.0f), 0);
}

static void sync_wake_listener(void) {
    if (!g_app.wake) return;
    bool want = g_app.cfg.wake_enabled
             && g_app.state == WIN_STATE_IDLE
             && !g_app.panic_locked
             && !g_app.manual_game_mode
             && !g_app.auto_game_mode
             && !rosie_win_settings_is_open()
             && !rosie_win_picker_is_open();

    bool running = rosie_win_wake_is_running(g_app.wake);
    bool mic_changed = strcmp(g_app.wake_mic_bound, g_app.active_mic) != 0;

    if (!want) {
        if (running) {
            rosie_win_wake_stop(g_app.wake);
            update_tray_tooltip();
        }
        return;
    }

    if (!running || mic_changed) {
        if (rosie_win_wake_start(g_app.wake, &g_app.cfg, g_app.active_mic, on_win_wake_triggered, &g_app)) {
            rosie_strlcpy(g_app.wake_mic_bound, g_app.active_mic, sizeof(g_app.wake_mic_bound));
        }
        update_tray_tooltip();
    }
}

#ifdef ROSIE_HAS_LLAMA
static void post_hud_caption(const char *text) {
    if (!g_app.msg_hwnd) return;
    char *copy = rosie_strdup(text ? text : "");
    if (copy && !PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_CAPTION, 0, (LPARAM)copy)) {
        free(copy);
    }
}
#endif

/* Real-time WASAPI callback: updates HUD waveform level, appends 16 kHz mono PCM, checks auto-stop silence. */
static void on_win_pcm(const float *samples, size_t count, void *userdata) {
    WinApp *a = (WinApp *)userdata;
    if (!a || !samples || count == 0) return;

    double norm = rosie_pipeline_measure_level(samples, count, &a->cfg);
    atomic_store(&a->hud_level_milli, (int)(norm * 1000.0));
    if (!atomic_exchange(&a->hud_level_pending, true)) {
        PostMessageW(a->msg_hwnd, WM_ROSIE_HUD_LEVEL, 0, 0);
    }

    bool trigger_auto_stop = false;
    bool had_speech        = false;
    bool trigger_bg_chunk  = false;

    rosie_mutex_lock(&a->pcm_lock);
    if (a->state == WIN_STATE_RECORDING) {
        if (a->remote_recording && a->remote) {
            rosie_remote_feed_pcm(a->remote, samples, count);
        } else {
            size_t avail = (a->pcm_len < a->max_samples) ? (a->max_samples - a->pcm_len) : 0;
            size_t take  = (count < avail) ? count : avail;
            if (take > 0) {
                if (a->pcm_len + take > a->pcm_cap) {
                    size_t nc = a->pcm_cap ? a->pcm_cap * 2 : (size_t)(ROSIE_WIN_SAMPLE_RATE * 8);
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
                RosieChunkDecision cdec = rosie_audio_chunker_check(
                    a->pcm, a->pcm_len, a->committed_samples, ROSIE_WIN_SAMPLE_RATE, a->cfg.audio_noise_gate_db
                );
                if (cdec.should_split && cdec.split_sample > a->committed_samples) {
                    a->pending_split_sample = cdec.split_sample;
                    a->pending_split_reason = cdec.reason;
                    a->chunk_queued         = true;
                    trigger_bg_chunk        = true;
                }
            }
        }

        /* Auto-Stop on Silence (matches Linux Rosie hands-free ergonomics). */
        int64_t now = rosie_time_monotonic_us();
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
    rosie_mutex_unlock(&a->pcm_lock);

    if (trigger_bg_chunk) {
        PostMessageW(a->msg_hwnd, WM_ROSIE_BG_CHUNK, 0, 0);
    }
    if (trigger_auto_stop && !atomic_exchange(&a->auto_stop_posted, true)) {
        PostMessageW(a->msg_hwnd, WM_ROSIE_AUTO_STOP, (WPARAM)(had_speech ? 1 : 0), 0);
    }
}

#ifdef ROSIE_HAS_LLAMA
static float win_slice_energy(const float *pcm, size_t n, size_t s0, size_t s1, const RosieConfig *cfg) {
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
    const size_t frame = ROSIE_WIN_SAMPLE_RATE / 20; /* 50 ms */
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
        rosie_strlcpy(km->words[km->count], w->text, sizeof(km->words[0]));
        km->u_start[km->count] = w->u_start;
        km->u_peak[km->count]  = w->u_peak;
        km->u_end[km->count]   = w->u_end;
        km->count++;
    }
    if (km->count == 0 || !PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_KINETIC, 0, (LPARAM)km)) free(km);
}

static void win_norm_alnum(const char *s, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t j = 0;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p && j + 1 < cap; p++) {
            if (*p >= 'A' && *p <= 'Z') out[j++] = (char)(*p + ('a' - 'A'));
            else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p >= 0x80u) out[j++] = (char)*p;
        }
    }
    out[j] = '\0';
}

static size_t merge_words_lcp_with_energy(
    const WinPrevWord *prev, size_t prev_n,
    const char *text, const float *pcm, size_t n, const RosieConfig *cfg,
    WinPrevWord *out, size_t cap
) {
    char toks[32][64];
    size_t cnt = 0;
    const char *p = text;
    while (*p && cnt < cap && cnt < 32) {
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (!*p) break;
        const char *st = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        size_t len = (size_t)(p - st);
        if (len >= sizeof(toks[0])) len = sizeof(toks[0]) - 1;
        memcpy(toks[cnt], st, len);
        toks[cnt][len] = '\0';
        cnt++;
    }

    size_t lcp = 0;
    size_t lim = (prev_n < cnt) ? prev_n : cnt;
    while (lcp < lim) {
        char k1[64], k2[64];
        win_norm_alnum(prev[lcp].text, k1, sizeof(k1));
        win_norm_alnum(toks[lcp], k2, sizeof(k2));
        if (strcmp(k1, k2) != 0) break;
        out[lcp] = prev[lcp];
        rosie_strlcpy(out[lcp].text, toks[lcp], sizeof(out[lcp].text));
        lcp++;
    }

    for (size_t i = lcp; i < cnt; i++) {
        rosie_strlcpy(out[i].text, toks[i], sizeof(out[i].text));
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
    const size_t max_win = (size_t)ROSIE_WIN_SAMPLE_RATE * 6;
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
        if (rosie_win_is_sensitive_foreground(NULL, 0)) continue;

        size_t n = 0;
        size_t total_len = 0;
        rosie_mutex_lock(&a->pcm_lock);
        total_len = a->pcm_len;
        if (a->pcm && total_len > phrase_start && total_len > last_seen + (size_t)(ROSIE_WIN_SAMPLE_RATE / 4)) {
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
                phrase_start = total_len - (size_t)(ROSIE_WIN_SAMPLE_RATE / 2);
            }
            n = total_len - phrase_start;
            if (n > max_win) n = max_win;
            memcpy(snap, a->pcm + phrase_start, n * sizeof(float));
            last_seen = total_len;
        }
        rosie_mutex_unlock(&a->pcm_lock);

        if (n < (size_t)(ROSIE_WIN_SAMPLE_RATE / 2)) continue;

        double gain = a->cfg.audio_gain > 0.1 ? a->cfg.audio_gain : 1.0;
        float min_rms = (float)(pow(10.0, a->cfg.audio_noise_gate_db / 20.0) / gain) * 0.55f;
        size_t sp0 = 0, sp1 = n;
        size_t speech_ms = win_find_speech_span(snap, n, min_rms, &sp0, &sp1);
        if (speech_ms < 180) continue;

        /* Unified pure-C17 fast preview engine (auto-gain, UTF-8 sanitize, refusal & hallucination guard!) */
        char *clean = rosie_pipeline_transcribe_preview(
            &a->cfg, snap, n, a->active_lang, &a->cancel_req, NULL
        );

        if (clean && *clean && atomic_load(&a->preview_active)) {
            WinPrevWord merged[32];
            const float *span_pcm = snap + sp0;
            size_t span_n = (sp1 > sp0) ? (sp1 - sp0) : n;
            size_t new_n = merge_words_lcp_with_energy(
                active, active_n, clean, span_pcm, span_n, &a->cfg, merged, 32
            );
            memcpy(active, merged, new_n * sizeof(WinPrevWord));
            active_n = new_n;
            post_hud_kinetic_words(committed, committed_n, active, active_n);
            a->model_loaded = true;

            /* If speaker paused >= 750 ms after speech, commit this phrase cleanly! */
            if (n > sp1 + (size_t)(ROSIE_WIN_SAMPLE_RATE * 75 / 100)) {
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
    bool chunk_send = false;
    double enc_ms = 0.0, tot_ms = 0.0, polish_ms = 0.0;

#ifdef ROSIE_HAS_LLAMA
    if (!atomic_load(&a->cancel_req) && job->pcm && job->pcm_len > 0) {
        const char *profile = a->cfg.app_aware ? rosie_win_active_app_profile() : "prose";
        char prev_ctx[192] = {0};
        rosie_mutex_lock(&a->pcm_lock);
        if (a->committed_text && *a->committed_text) {
            size_t cl = strlen(a->committed_text);
            rosie_strlcpy(prev_ctx, cl > 160 ? (a->committed_text + cl - 160) : a->committed_text, sizeof(prev_ctx));
        }
        rosie_mutex_unlock(&a->pcm_lock);

        char *raw = rosie_pipeline_transcribe_audio_ex(
            &a->cfg, job->pcm, job->pcm_len, job->lang, profile, prev_ctx[0] ? prev_ctx : NULL,
            false, 384, &a->cancel_req, NULL, NULL, &enc_ms, &tot_ms
        );
        if (raw && *raw && !atomic_load(&a->cancel_req)) {
            a->model_loaded = true;
            int64_t pt0 = rosie_time_monotonic_us();
            text = rosie_pipeline_polish_chunk(&a->cfg, raw, profile, rosie_pipeline_gemma_llm_ops(), NULL, NULL, &chunk_send);
            polish_ms = (double)(rosie_time_monotonic_us() - pt0) / 1000.0;
        }
        free(raw);
    }
#endif

    bool trigger_send_stop = false;
    rosie_mutex_lock(&a->pcm_lock);
    if (!atomic_load(&a->cancel_req)) {
        if (text && *text) {
            if (a->committed_text && *a->committed_text) {
                char *joined = rosie_join_transcript_chunks(a->committed_text, text);
                if (joined) { free(a->committed_text); a->committed_text = joined; }
            } else {
                free(a->committed_text);
                a->committed_text = rosie_strdup(text);
            }
            rosie_win_log("chunk [%s]: %.1fs -> %.0f+%.0f ms (enc=%.0f ms%s)",
                          job->reason ? job->reason : "pause",
                          (double)job->pcm_len / (double)ROSIE_WIN_SAMPLE_RATE, tot_ms, polish_ms, enc_ms,
                          chunk_send ? ", SEND" : "");
        }
        a->committed_samples = job->chunk_end;
        if (chunk_send && a->state == WIN_STATE_RECORDING) trigger_send_stop = true;
    }
    a->chunk_running = false;
    rosie_mutex_unlock(&a->pcm_lock);

    if (trigger_send_stop && a->msg_hwnd) {
        PostMessageW(a->msg_hwnd, WM_ROSIE_HOTKEY, (WPARAM)ROSIE_HK_SUBMIT_ENTER, 0);
    }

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
    bool   chat_mode;
    bool   chat_look;
    bool   paused_seg;
    bool   auto_submit;
    bool   hushed;
    char  *selection;
    char   lang[16];
} WinJob;

static bool win_rt_llm_chat(void *ctx,
                            const char *sys_prompt,
                            const char *user_prompt,
                            char *out,
                            size_t out_cap) {
    WinApp *a = (WinApp *)ctx;
    if (!a || !out || out_cap == 0u) return false;
    out[0] = '\0';
#ifdef ROSIE_HAS_LLAMA
    char *gen = rosie_gemma_generate_text(&a->cfg, sys_prompt, user_prompt, 0.25f, 384, NULL, NULL);
    if (gen && *gen) {
        a->model_loaded = true;
        rosie_strlcpy(out, gen, out_cap);
        free(gen);
        return true;
    }
    free(gen);
#else
    (void)sys_prompt;
    (void)user_prompt;
#endif
    return false;
}

static bool win_rt_is_sensitive_window(void *ctx, char *reason_out, size_t reason_cap) {
    (void)ctx;
    return rosie_win_is_sensitive_foreground(reason_out, reason_cap);
}

static void win_rt_desktop_ctx(void *ctx, const char *utterance, char *out, size_t out_cap) {
    (void)ctx;
    (void)utterance;
    if (!out || out_cap == 0u) return;
    const char *prof = rosie_win_active_app_profile();
    snprintf(out, out_cap, "active_app_profile: %s\n", prof ? prof : "prose");
}

static void on_win_chat_tts_done(bool completed, void *userdata) {
    (void)userdata;
    if (!g_app.msg_hwnd) return;
    if (completed && g_app.chat_mode_active && g_app.cfg.tts_auto_listen &&
        !atomic_load(&g_app.cancel_req)) {
        PostMessageW(g_app.msg_hwnd, WM_ROSIE_CHAT_CONTINUE, 0, 0);
    } else {
        PostMessageW(g_app.msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
    }
}

static void win_post_hud_stage(const char *stage) {
    if (!g_app.msg_hwnd || !stage) return;
    char *dup = rosie_strdup(stage);
    if (dup && !PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_STAGE, 0, (LPARAM)dup)) {
        free(dup);
    }
}

static void win_post_hud_caption(const char *txt) {
    if (!g_app.msg_hwnd || !txt) return;
    char *dup = rosie_strdup(txt);
    if (dup && !PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUD_CAPTION, 0, (LPARAM)dup)) {
        free(dup);
    }
}

static DWORD WINAPI win_transcribe_worker(LPVOID arg) {
    WinJob *job = (WinJob *)arg;
    WinApp *a   = &g_app;

    /* Wait for any in-flight background chunk first so committed_samples & committed_text are final. */
    rosie_mutex_lock(&a->pcm_lock);
    HANDLE ct = a->chunk_thread;
    a->chunk_thread = NULL;
    rosie_mutex_unlock(&a->pcm_lock);
    if (ct) {
        WaitForSingleObject(ct, 10000);
        CloseHandle(ct);
        rosie_mutex_lock(&a->pcm_lock);
        job->tail_start = a->committed_samples;
        rosie_mutex_unlock(&a->pcm_lock);
    }

    const char *profile = a->cfg.app_aware ? rosie_win_active_app_profile() : "prose";
    char *tail_result = NULL;

    rosie_mutex_lock(&a->pcm_lock);
    char *bg_prefix = a->committed_text;
    a->committed_text    = NULL;
    a->committed_samples = 0;
    rosie_mutex_unlock(&a->pcm_lock);

    bool has_bg_prefix = (bg_prefix != NULL && *bg_prefix != '\0');
    bool tail_send = false;

#ifdef ROSIE_HAS_LLAMA
    const char *prev_ctx = NULL;
    if (has_bg_prefix) {
        size_t pl = strlen(bg_prefix);
        prev_ctx = (pl > 160) ? (bg_prefix + pl - 160) : bg_prefix;
    }
    size_t tail_len = (job->pcm && job->pcm_len > job->tail_start) ? (job->pcm_len - job->tail_start) : 0;
    if (!atomic_load(&a->cancel_req) && job->pcm && tail_len > 0) {
        tail_result = rosie_pipeline_transcribe_audio_ex(
            &a->cfg,
            job->pcm + job->tail_start,
            tail_len,
            job->lang,
            profile,
            prev_ctx,
            job->voice_edit,
            512,
            &a->cancel_req,
            job->voice_edit ? NULL : on_win_stream_partial,
            NULL,
            NULL,
            NULL
        );
        if (tail_result) a->model_loaded = true;
    }
    if (has_bg_prefix && tail_result && *tail_result && !job->voice_edit && !atomic_load(&a->cancel_req)) {
        char *tp = rosie_pipeline_polish_chunk(
            &a->cfg, tail_result, profile, rosie_pipeline_gemma_llm_ops(),
            on_win_stream_partial, NULL, &tail_send
        );
        free(tail_result);
        tail_result = tp;
    }
#endif

    char *combined = NULL;
    if (has_bg_prefix && tail_result && *tail_result) {
        combined = rosie_join_transcript_chunks(bg_prefix, tail_result);
    } else if (has_bg_prefix) {
        combined = rosie_strdup(bg_prefix);
    } else if (tail_result && *tail_result) {
        combined = rosie_strdup(tail_result);
    }
    free(bg_prefix);
    free(tail_result);

    if (atomic_load(&a->cancel_req)) {
        free(job->pcm);
        free(combined);
        free(job->selection);
        free(job);
        PostMessageW(a->msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
        return 0;
    }

    /* M77: Full Windows Voice Chat / Assistant Turn via Portable `RosieRuntime`
     * (Biometric Speaker ID + Drop-Vault RAG + Encrypted Memory + Dual MQTT/HA IoT + Local TTS)! */
    if (job->chat_mode) {
        bool speaking_async = false;
        if (combined && *combined) {
            win_post_hud_stage("Thinking");
            RosieChatReply rep;
            RosieTurnOutcome tout;
            memset(&rep, 0, sizeof(rep));
            memset(&tout, 0, sizeof(tout));
            bool ok = false;
            if (a->cfg.remote_enabled && a->remote &&
                (rosie_remote_get_caps(a->remote) & VWP_CAP_CHAT)) {
                ok = rosie_remote_chat_turn(a->remote, job->lang, combined, &rep, 30000);
            }
            if (!ok) {
                ok = rosie_runtime_chat_turn(&a->runtime, job->pcm, job->pcm_len,
                                             combined, job->lang, a->spk_enc, &rep, &tout);
            }
            if (ok && rep.say[0] && !atomic_load(&a->cancel_req)) {
                win_post_hud_stage(rep.end_chat ? "Bye" : "Rosie");
                win_post_hud_caption(rep.say);
                if (rep.end_chat) {
                    a->chat_mode_active = false;
                }
                bool silent = (!a->cfg.tts_enabled || tout.tts_text_only || tout.prefer_silent_display);
                if (!silent && a->tts) {
                    RosieConfig tcfg = a->cfg;
                    if (tout.tts_voice[0]) tcfg.tts_voice = tout.tts_voice;
                    if (tout.tts_gain > 0.0f && tout.tts_gain < 1.0f) {
                        tcfg.tts_volume *= tout.tts_gain;
                    }
                    speaking_async = rosie_tts_speak_async(a->tts, &tcfg, rep.say, job->lang,
                                                           on_win_chat_tts_done, NULL);
                }
            }
        }
        free(job->pcm);
        free(combined);
        free(job->selection);
        free(job);
        if (!speaking_async) {
            PostMessageW(a->msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
        }
        return 0;
    }

    free(job->pcm);

    /* Execute the EXACT SAME pure-C17 unified pipeline as Linux! */
    RosiePipelineInput pin = {
        .cfg              = &a->cfg,
        .raw_transcript   = combined,
        .pause_buffer     = a->pause_buffer,
        .edit_selection   = job->voice_edit ? job->selection : NULL,
        .app_profile      = profile,
        .active_lang      = a->active_lang,
        .is_paused        = job->paused_seg,
        .submit_armed     = job->auto_submit || tail_send,
        .skip_llm_cleanup = has_bg_prefix && !job->voice_edit,
        .llm              = rosie_pipeline_gemma_llm_ops(),
#ifdef ROSIE_HAS_LLAMA
        .on_partial       = on_win_stream_partial,
#else
        .on_partial       = NULL,
#endif
        .userdata         = NULL,
    };
    RosiePipelineResult pres;
    rosie_pipeline_process_transcript(&pin, &pres);
    free(combined);
    free(job->selection);
    bool job_hushed = job->hushed || a->cfg.privacy_incognito ||
                      (a->cfg.privacy_auto_hush && rosie_win_is_sensitive_foreground(NULL, 0));
    free(job);

    if (pres.action == ROSIE_PIPE_BUFFERED) {
        free(a->pause_buffer);
        a->pause_buffer = pres.new_pause_buffer;
        pres.new_pause_buffer = NULL;
        rosie_pipeline_result_clear(&pres);
        PostMessageW(a->msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
        return 0;
    }

    free(a->pause_buffer);
    a->pause_buffer = NULL;

    if (pres.action == ROSIE_PIPE_LANG_SWITCH && pres.next_lang[0]) {
        rosie_strlcpy(a->active_lang, pres.next_lang, sizeof(a->active_lang));
    } else if (pres.action == ROSIE_PIPE_SEND_ONLY) {
        rosie_win_send_return();
    } else if (pres.action == ROSIE_PIPE_DELIVER && pres.final_text && *pres.final_text) {
        if (!job_hushed) {
            size_t fl = strlen(pres.final_text);
            rosie_strlcpy(a->last_sentence, (fl > 180) ? (pres.final_text + fl - 180) : pres.final_text, sizeof(a->last_sentence));
            rosie_history_append(a->ram_hist_path, a->disk_hist_path, &a->cfg, pres.final_text, pres.history_tag);
        } else {
            a->last_sentence[0] = '\0';
        }
        rosie_win_paste_text_ex(pres.paste_text ? pres.paste_text : pres.final_text,
                                a->cfg.asr_restore_clipboard, pres.auto_submit, job_hushed);
    }
    rosie_pipeline_result_clear(&pres);

    if (a->manual_game_mode || a->auto_game_mode || a->cfg.asr_on_demand_loading) {
        unload_models_now();
    }

    PostMessageW(a->msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
    return 0;
}

static void start_recording(bool voice_edit, bool from_wake) {
    if (g_app.state != WIN_STATE_IDLE) return;
    if (rosie_win_settings_is_open()) rosie_win_settings_request_close();
    if (rosie_win_picker_is_open())   rosie_win_picker_close();

    /* Stop idle wake listener first so WASAPI hands the mic cleanly to recording. */
    if (g_app.wake) rosie_win_wake_stop(g_app.wake);

    if (g_app.worker_thread) {
        WaitForSingleObject(g_app.worker_thread, 3000);
        CloseHandle(g_app.worker_thread);
        g_app.worker_thread = NULL;
    }

    g_app.panic_locked = false;
    free(g_app.edit_selection);
    char hush_reason[64] = "";
    bool auto_hush_hit = g_app.cfg.privacy_auto_hush &&
                         rosie_win_is_sensitive_foreground(hush_reason, sizeof(hush_reason));
    g_app.recording_hushed  = g_app.cfg.privacy_incognito || auto_hush_hit;
    if (g_app.recording_hushed) {
        rosie_win_log("privacy: %s -> no history, preview, or selection capture",
                      g_app.cfg.privacy_incognito ? "incognito" : (hush_reason[0] ? hush_reason : "auto-hush"));
    }
    g_app.edit_selection    = (voice_edit && !g_app.recording_hushed) ? rosie_win_capture_selection() : NULL;
    g_app.voice_edit_active = (g_app.edit_selection != NULL);
    g_app.auto_submit_armed = false;
    g_app.paused            = false;
    g_app.wake_session      = from_wake;
    atomic_store(&g_app.cancel_req, false);
    atomic_store(&g_app.auto_stop_posted, false);

    int64_t now = rosie_time_monotonic_us();
    rosie_mutex_lock(&g_app.pcm_lock);
    free(g_app.pcm);
    free(g_app.committed_text);
    g_app.committed_text           = NULL;
    g_app.committed_samples        = 0;
    g_app.last_chunk_check_samples = 0;
    g_app.pending_split_sample     = 0;
    g_app.pending_split_reason     = NULL;
    g_app.chunk_running            = false;
    g_app.chunk_queued             = false;
    g_app.pcm_cap        = (size_t)(ROSIE_WIN_SAMPLE_RATE * 8);
    g_app.pcm            = (float *)calloc(g_app.pcm_cap, sizeof(float));
    g_app.pcm_len        = 0;
    g_app.max_samples    = (size_t)g_app.cfg.asr_max_duration_secs * (size_t)ROSIE_WIN_SAMPLE_RATE;
    g_app.rec_start_us   = now;
    g_app.last_speech_us = now;
    g_app.speech_heard   = false;
    g_app.state          = WIN_STATE_RECORDING;
    g_app.remote_recording = false;
    rosie_mutex_unlock(&g_app.pcm_lock);

    if (g_app.cfg.remote_enabled && g_app.remote) {
        const char *profile = g_app.cfg.app_aware ? rosie_win_active_app_profile() : "prose";
        RosieRemoteSessionOpts ropts = {
            .cleanup_mode     = g_app.cfg.cleanup_mode,
            .preview_enabled  = g_app.cfg.preview_enabled,
            .commands_enabled = g_app.cfg.commands_enabled,
            .trailing_space   = g_app.cfg.asr_trailing_space,
            .trailing_send    = g_app.cfg.commands_trailing_send,
            .submit_armed     = g_app.auto_submit_armed,
            .lang             = g_app.active_lang,
            .app_profile      = profile ? profile : "prose",
            .edit_selection   = g_app.edit_selection,
        };
        if (rosie_remote_start_session(g_app.remote, &ropts) > 0) {
            rosie_mutex_lock(&g_app.pcm_lock);
            g_app.remote_recording = true;
            rosie_mutex_unlock(&g_app.pcm_lock);
        } else if (!g_app.cfg.remote_auto_fallback) {
            g_app.state = WIN_STATE_IDLE;
            sync_wake_listener();
            return;
        }
    }

    g_app.audio = rosie_win_audio_start(g_app.active_mic, on_win_pcm, &g_app);
    if (!g_app.audio) {
        if (g_app.remote_recording && g_app.remote) rosie_remote_cancel_session(g_app.remote);
        g_app.remote_recording = false;
        rosie_win_log("audio: failed to open WASAPI capture device '%s'", g_app.active_mic);
        g_app.state = WIN_STATE_IDLE;
        sync_wake_listener();
        return;
    }

    if (g_app.cfg.audio_auto_pause_media) {
        rosie_media_pause_if_playing();
    }

    rosie_win_hotkeys_set_recording(true);
    rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_RECORDING, g_app.voice_edit_active);
    update_tray_tooltip();

#ifdef ROSIE_HAS_LLAMA
    if (!g_app.remote_recording && g_app.cfg.preview_enabled && !g_app.recording_hushed) {
        rosie_gemma_set_preempt_preview(false);
        atomic_store(&g_app.preview_active, true);
        g_app.preview_thread = CreateThread(NULL, 0, win_preview_worker, &g_app, 0, NULL);
    }
#endif
}

static void stop_recording(bool paused_seg, bool auto_submit) {
    if (g_app.state != WIN_STATE_RECORDING) return;

    rosie_win_hotkeys_set_recording(false);
    atomic_store(&g_app.preview_active, false);

    rosie_mutex_lock(&g_app.pcm_lock);
    bool was_remote = g_app.remote_recording;
    g_app.remote_recording = false;
    rosie_mutex_unlock(&g_app.pcm_lock);

    if (was_remote) {
        if (g_app.audio) {
            rosie_win_audio_stop(g_app.audio);
            g_app.audio = NULL;
        }
        g_app.state = WIN_STATE_PROCESSING;
        rosie_win_hud_set_stage(g_app.hud, g_app.voice_edit_active ? "Editing" : "Polishing");
        rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_TRANSCRIBING, g_app.voice_edit_active);
        update_tray_tooltip();
        if (!g_app.remote || !rosie_remote_stop_session(g_app.remote, auto_submit, paused_seg)) {
            PostMessageW(g_app.msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
        }
        return;
    }
#ifdef ROSIE_HAS_LLAMA
    rosie_gemma_set_preempt_preview(true);
#endif
    if (g_app.audio) {
        rosie_win_audio_stop(g_app.audio);
        g_app.audio = NULL;
    }
    if (g_app.preview_thread) {
        WaitForSingleObject(g_app.preview_thread, 2000);
        CloseHandle(g_app.preview_thread);
        g_app.preview_thread = NULL;
    }
#ifdef ROSIE_HAS_LLAMA
    rosie_gemma_set_preempt_preview(false);
#endif

    WinJob *job = (WinJob *)calloc(1, sizeof(WinJob));
    if (!job) {
        g_app.state = WIN_STATE_IDLE;
        rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_HIDDEN, false);
        sync_wake_listener();
        return;
    }

    rosie_mutex_lock(&g_app.pcm_lock);
    job->pcm        = g_app.pcm;
    job->pcm_len    = g_app.pcm_len;
    job->tail_start = g_app.committed_samples;
    g_app.pcm       = NULL;
    g_app.pcm_len   = 0;
    g_app.pcm_cap   = 0;
    g_app.state     = WIN_STATE_PROCESSING;
    rosie_mutex_unlock(&g_app.pcm_lock);

    job->voice_edit  = g_app.voice_edit_active;
    job->chat_mode   = g_app.chat_mode_active;
    job->chat_look   = g_app.chat_look_screen;
    g_app.chat_look_screen = false;
    job->paused_seg  = paused_seg;
    job->auto_submit = auto_submit;
    job->hushed      = g_app.recording_hushed;
    job->selection   = g_app.edit_selection;
    g_app.edit_selection = NULL;
    rosie_strlcpy(job->lang, g_app.active_lang, sizeof(job->lang));

    rosie_win_hud_set_stage(g_app.hud, job->chat_mode ? "Thinking" : (job->voice_edit ? "Editing" : "Polishing"));
    rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_TRANSCRIBING, job->voice_edit);
    update_tray_tooltip();

    g_app.worker_thread = CreateThread(NULL, 0, win_transcribe_worker, job, 0, NULL);
    if (!g_app.worker_thread) {
        rosie_win_log("transcribe: CreateThread failed (err=%lu)", (unsigned long)GetLastError());
        free(job->pcm);
        free(job->selection);
        free(job);
        PostMessageW(g_app.msg_hwnd, WM_ROSIE_JOB_DONE, 0, 0);
    }
}

static void cancel_recording(void) {
    atomic_store(&g_app.cancel_req, true);
    atomic_store(&g_app.preview_active, false);
    if (g_app.tts) rosie_tts_stop(g_app.tts);
    g_app.chat_mode_active = false;
    g_app.chat_look_screen = false;
    rosie_win_hotkeys_set_recording(false);
    if (g_app.remote_recording && g_app.remote) {
        g_app.remote_recording = false;
        rosie_remote_cancel_session(g_app.remote);
    }
#ifdef ROSIE_HAS_LLAMA
    rosie_gemma_set_preempt_preview(true);
#endif
    if (g_app.audio) {
        rosie_win_audio_stop(g_app.audio);
        g_app.audio = NULL;
    }
    if (g_app.preview_thread) {
        WaitForSingleObject(g_app.preview_thread, 2000);
        CloseHandle(g_app.preview_thread);
        g_app.preview_thread = NULL;
    }
#ifdef ROSIE_HAS_LLAMA
    rosie_gemma_set_preempt_preview(false);
#endif
    rosie_mutex_lock(&g_app.pcm_lock);
    HANDLE ct = g_app.chunk_thread;
    g_app.chunk_thread = NULL;
    free(g_app.pcm);
    free(g_app.committed_text);
    g_app.pcm               = NULL;
    g_app.committed_text    = NULL;
    g_app.committed_samples = 0;
    g_app.pcm_len = g_app.pcm_cap = 0;
    g_app.state = WIN_STATE_IDLE;
    rosie_mutex_unlock(&g_app.pcm_lock);
    if (ct) {
        WaitForSingleObject(ct, 3000);
        CloseHandle(ct);
    }

    free(g_app.pause_buffer);   g_app.pause_buffer   = NULL;
    free(g_app.edit_selection); g_app.edit_selection = NULL;
    g_app.paused       = false;
    g_app.wake_session = false;

    if (g_app.cfg.audio_auto_pause_media) {
        rosie_media_resume_paused();
    }

    rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_HIDDEN, false);
    sync_wake_listener();
    update_tray_tooltip();
}

static void switch_language(void) {
    if (g_app.state != WIN_STATE_IDLE) return;
    const char *p = g_app.cfg.primary_language ? g_app.cfg.primary_language : "en";
    const char *s = g_app.cfg.secondary_language ? g_app.cfg.secondary_language : "tr";
    char prev[16];
    rosie_strlcpy(prev, g_app.active_lang, sizeof(prev));
    const char *nx = rosie_str_ieq(g_app.active_lang, p) ? s : p;
    rosie_strlcpy(g_app.active_lang, nx, sizeof(g_app.active_lang));
    if (g_app.cfg.remote_enabled && g_app.remote) {
        rosie_remote_lang_op(g_app.remote, VWP_LANG_SET, g_app.active_lang);
    }
    rosie_win_hud_show_lang_badge(g_app.hud, prev, g_app.active_lang, &g_app.cfg);
    update_tray_tooltip();
}

static void on_win_picker_done(const char *selected_text, bool copy_only, void *userdata) {
    (void)userdata;
    if (selected_text && *selected_text) {
        if (copy_only) rosie_win_copy_text(selected_text);
        else           rosie_win_paste_text(selected_text, g_app.cfg.asr_restore_clipboard, false);
    }
    sync_wake_listener();
}

static void open_history_picker(void) {
    if (rosie_win_picker_is_open()) {
        rosie_win_picker_close();
        return;
    }
    if (g_app.state != WIN_STATE_IDLE) return;
    if (rosie_win_settings_is_open()) rosie_win_settings_request_close();

    RosieVec entries;
    rosie_history_load(g_app.ram_hist_path, g_app.disk_hist_path, &g_app.cfg, &entries);
    if (entries.len == 0) {
        rosie_vec_clear(&entries);
        return;
    }
    if (g_app.wake) rosie_win_wake_stop(g_app.wake);
    rosie_win_picker_open(g_app.hinst, &g_app.cfg, g_app.active_lang, &entries, on_win_picker_done, NULL);
    rosie_vec_clear(&entries);
}

static void on_win_settings_changed(const RosieConfig *cfg, void *userdata) {
    (void)userdata;
    if (g_app.hud && cfg) {
        rosie_win_hud_reload_config(g_app.hud, cfg);
    }
    if (g_app.win_agent && cfg) {
        rosie_win_agent_update_config(g_app.win_agent, cfg);
    }
    if (cfg) {
        rosie_runtime_set_privacy(&g_app.runtime,
                                  cfg->privacy_incognito,
                                  cfg->privacy_auto_hush,
                                  cfg->privacy_idle_lock_min,
                                  cfg->privacy_quiet_start_hour,
                                  cfg->privacy_quiet_end_hour);
        rosie_runtime_reload_configs(&g_app.runtime);
        if (g_app.tts && cfg->tts_engine && cfg->tts_engine[0]) {
            rosie_tts_set_engine(g_app.tts, cfg->tts_engine);
        }
    }
    sync_wake_listener();
    sync_network_server();
    sync_remote_client();
    update_tray_tooltip();
}

static void on_win_hub_action(RosieHubActionId action, void *userdata) {
    (void)userdata;
    if (g_app.msg_hwnd) {
        PostMessageW(g_app.msg_hwnd, WM_ROSIE_HUB_ACTION, (WPARAM)action, 0);
    }
}

static void open_quick_settings(bool start_in_settings) {
    if (rosie_win_settings_is_open()) {
        rosie_win_settings_request_close();
        return;
    }
    if (rosie_win_picker_is_open()) rosie_win_picker_close();
    if (g_app.state == WIN_STATE_RECORDING) cancel_recording();
    if (g_app.state != WIN_STATE_IDLE) return;

    /* Pause idle wake listener while Hub/Settings is open so mic meter / 5s enroll opens cleanly. */
    if (g_app.wake) rosie_win_wake_stop(g_app.wake);

    rosie_win_settings_open_ex(
        g_app.hinst,
        &g_app.cfg,
        g_app.cfg_path,
        g_app.active_lang,
        g_app.active_mic,
        start_in_settings,
        on_win_settings_changed,
        on_win_hub_action,
        NULL
    );
    update_tray_tooltip();
}

static void run_guard_and_idle_tick(void) {
    if (g_app.state != WIN_STATE_IDLE) return;

    RosieGameGuardStatus gs = rosie_win_game_guard_check(&g_app.cfg);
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
        int64_t idle_s = (rosie_time_monotonic_us() - g_app.last_activity_us) / 1000000LL;
        if (idle_s >= limit_s) {
            unload_models_now();
        }
    }

    if (g_app.cfg.privacy_idle_lock_min > 0 && !g_app.panic_locked && g_app.last_activity_us > 0 &&
        !rosie_win_settings_is_open() && !rosie_win_picker_is_open()) {
        int64_t idle_s = (rosie_time_monotonic_us() - g_app.last_activity_us) / 1000000LL;
        if (idle_s >= (int64_t)g_app.cfg.privacy_idle_lock_min * 60LL) {
            g_app.panic_locked = true;
            unload_models_now();
            rosie_secure_zero(g_app.last_sentence, sizeof(g_app.last_sentence));
            sync_wake_listener();
            update_tray_tooltip();
            rosie_win_log("privacy: idle auto-lock engaged after %d min", g_app.cfg.privacy_idle_lock_min);
        }
    }
}

static LRESULT CALLBACK main_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_HOTKEY:
            rosie_win_hotkeys_handle_wm_hotkey(wp);
            return 0;

        case WM_ROSIE_HOTKEY:
            switch ((RosieWinHotkeyAction)wp) {
                case ROSIE_HK_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false, false);
                    break;
                case ROSIE_HK_PAUSE_TOGGLE:
                    if (g_app.state == WIN_STATE_RECORDING) {
                        g_app.paused = true;
                        stop_recording(true, false);
                    } else if (g_app.state == WIN_STATE_IDLE && g_app.paused) {
                        g_app.paused = false;
                        start_recording(false, false);
                    }
                    break;
                case ROSIE_HK_SWITCH_LANG:
                    switch_language();
                    break;
                case ROSIE_HK_SUBMIT_ENTER:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, true);
                    break;
                case ROSIE_HK_CANCEL:
                    cancel_recording();
                    break;
                case ROSIE_HK_VOICE_EDIT:
                    if (g_app.state == WIN_STATE_IDLE) start_recording(true, false);
                    else if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    break;
                case ROSIE_HK_HISTORY_PICK:
                    open_history_picker();
                    break;
                case ROSIE_HK_SETTINGS:
                    open_quick_settings(false);
                    break;
            }
            return 0;

        case WM_ROSIE_HUB_ACTION: {
            RosieHubActionId act = (RosieHubActionId)wp;
            switch (act) {
                case ROSIE_HUB_ACT_CHAT_START:
                    rosie_win_settings_close_sync();
                    if (g_app.state == WIN_STATE_IDLE) {
                        g_app.chat_mode_active = true;
                        g_app.chat_look_screen = false;
                        start_recording(false, true);
                        if (g_app.state == WIN_STATE_RECORDING && g_app.hud) {
                            rosie_win_hud_set_stage(g_app.hud, "Voice Chat");
                        }
                    }
                    break;
                case ROSIE_HUB_ACT_CHAT_SCREEN:
                    rosie_win_settings_close_sync();
                    if (g_app.state == WIN_STATE_IDLE) {
                        g_app.chat_mode_active = true;
                        g_app.chat_look_screen = true;
                        start_recording(false, true);
                        if (g_app.state == WIN_STATE_RECORDING && g_app.hud) {
                            rosie_win_hud_set_stage(g_app.hud, "Screen Vision");
                        }
                    }
                    break;
                case ROSIE_HUB_ACT_MEETING_START:
                case ROSIE_HUB_ACT_MEETING_SYSTEM:
                    rosie_win_settings_close_sync();
                    if (g_app.state == WIN_STATE_IDLE) {
                        start_recording(false, false);
                        if (g_app.state == WIN_STATE_RECORDING && g_app.hud) {
                            rosie_win_hud_set_stage(g_app.hud,
                                act == ROSIE_HUB_ACT_MEETING_SYSTEM ? "System Audio" : "Meeting");
                        }
                    }
                    break;
                default:
                    break;
            }
            return 0;
        }

        case WM_ROSIE_WAKE_TRIGGER:
            if (g_app.state == WIN_STATE_IDLE && !rosie_win_settings_is_open() && !rosie_win_picker_is_open()) {
                start_recording(false, true);
            }
            return 0;

        case WM_ROSIE_AUTO_STOP:
            if (g_app.state == WIN_STATE_RECORDING) {
                if (wp) stop_recording(false, false);
                else    cancel_recording();
            }
            return 0;

        case WM_ROSIE_BG_CHUNK: {
            WinChunkJob *cj = NULL;
            HANDLE old_ct = NULL;
            rosie_mutex_lock(&g_app.pcm_lock);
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
                            rosie_strlcpy(cj->lang, g_app.active_lang, sizeof(cj->lang));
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
            rosie_mutex_unlock(&g_app.pcm_lock);
            if (old_ct) {
                WaitForSingleObject(old_ct, 3000);
                CloseHandle(old_ct);
            }
            if (cj) {
                HANDLE th = CreateThread(NULL, 0, win_chunk_worker, cj, 0, NULL);
                if (th) {
                    rosie_mutex_lock(&g_app.pcm_lock);
                    g_app.chunk_thread = th;
                    rosie_mutex_unlock(&g_app.pcm_lock);
                } else {
                    rosie_mutex_lock(&g_app.pcm_lock);
                    g_app.chunk_running = false;
                    rosie_mutex_unlock(&g_app.pcm_lock);
                    free(cj->pcm);
                    free(cj);
                }
            }
            return 0;
        }

        case WM_ROSIE_HUD_LEVEL:
            atomic_store(&g_app.hud_level_pending, false);
            rosie_win_hud_set_level(g_app.hud, (float)atomic_load(&g_app.hud_level_milli) / 1000.0f);
            return 0;

        case WM_ROSIE_HUD_CAPTION: {
            char *txt = (char *)lp;
            if (txt) {
                rosie_win_hud_set_caption(g_app.hud, txt);
                free(txt);
            }
            return 0;
        }

        case WM_ROSIE_HUD_STAGE: {
            char *st = (char *)lp;
            if (st) {
                if (g_app.hud) rosie_win_hud_set_stage(g_app.hud, st);
                free(st);
            }
            return 0;
        }

        case WM_ROSIE_CHAT_CONTINUE:
            g_app.state = WIN_STATE_IDLE;
            if (g_app.chat_mode_active && !atomic_load(&g_app.cancel_req)) {
                start_recording(false, true);
                if (g_app.state == WIN_STATE_RECORDING && g_app.hud) {
                    rosie_win_hud_set_stage(g_app.hud, "Listening");
                }
            } else {
                rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_HIDDEN, false);
                sync_wake_listener();
            }
            update_tray_tooltip();
            return 0;

        case WM_ROSIE_HUD_KINETIC: {
            WinKineticMsg *km = (WinKineticMsg *)lp;
            if (km) {
                RosieWinCaptionWord words[28];
                for (size_t i = 0; i < km->count; i++) {
                    words[i].text    = km->words[i];
                    words[i].u_start = km->u_start[i];
                    words[i].u_peak  = km->u_peak[i];
                    words[i].u_end   = km->u_end[i];
                }
                rosie_win_hud_set_kinetic_caption(g_app.hud, words, km->count, g_app.cfg.preview_expressive);
                free(km);
            }
            return 0;
        }

        case WM_ROSIE_JOB_DONE:
            g_app.state            = WIN_STATE_IDLE;
            g_app.wake_session     = false;
            g_app.last_activity_us = rosie_time_monotonic_us();
            if (!g_app.paused && g_app.cfg.audio_auto_pause_media) {
                rosie_media_resume_paused();
            }
            rosie_win_hud_set_mode(g_app.hud, ROSIE_GLOW_HIDDEN, false);
            sync_wake_listener();
            update_tray_tooltip();
            return 0;

        case WM_ROSIE_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_CONTEXTMENU) {
                g_app.tray_mic_count = rosie_win_audio_list_devices(g_app.tray_mics, ROSIE_WIN_MAX_MICS);
                rosie_win_tray_show_menu(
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
            if (cmd == ROSIE_TRAY_CMD_MIC_DEFAULT) {
                g_app.active_mic[0] = '\0';
                sync_wake_listener();
                return 0;
            }
            if (cmd >= ROSIE_TRAY_CMD_MIC_BASE &&
                cmd < (UINT)(ROSIE_TRAY_CMD_MIC_BASE + (int)g_app.tray_mic_count)) {
                size_t idx = (size_t)(cmd - ROSIE_TRAY_CMD_MIC_BASE);
                rosie_strlcpy(g_app.active_mic, g_app.tray_mics[idx].name, sizeof(g_app.active_mic));
                sync_wake_listener();
                return 0;
            }
            switch (cmd) {
                case ROSIE_TRAY_CMD_TOGGLE_RECORD:
                    if (g_app.state == WIN_STATE_RECORDING) stop_recording(false, false);
                    else if (g_app.state == WIN_STATE_IDLE) start_recording(false, false);
                    break;
                case ROSIE_TRAY_CMD_SWITCH_LANG:
                    switch_language();
                    break;
                case ROSIE_TRAY_CMD_HISTORY_PICK:
                    open_history_picker();
                    break;
                case ROSIE_TRAY_CMD_SETTINGS:
                    open_quick_settings(false);
                    break;
                case ROSIE_TRAY_CMD_GAME_MODE:
                    g_app.manual_game_mode = !g_app.manual_game_mode;
                    if (g_app.manual_game_mode) unload_models_now();
                    sync_wake_listener();
                    update_tray_tooltip();
                    break;
                case ROSIE_TRAY_CMD_FREE_VRAM:
                    unload_models_now();
                    break;
                case ROSIE_TRAY_CMD_OPEN_CONFIG:
                    if (g_app.cfg_path) {
                        /* UTF-16 ShellExecuteW so non-ASCII %APPDATA% user paths resolve correctly. */
                        int wl = MultiByteToWideChar(CP_UTF8, 0, g_app.cfg_path, -1, NULL, 0);
                        wchar_t *wpath = (wl > 1) ? (wchar_t *)malloc((size_t)wl * sizeof(wchar_t)) : NULL;
                        if (wpath && MultiByteToWideChar(CP_UTF8, 0, g_app.cfg_path, -1, wpath, wl) > 0) {
                            ShellExecuteW(NULL, L"open", wpath, NULL, NULL, SW_SHOWNORMAL);
                        }
                        free(wpath);
                    }
                    break;
                case ROSIE_TRAY_CMD_QUIT:
                    DestroyWindow(hwnd);
                    break;
            }
            return 0;
        }

        case WM_TIMER:
            if (rosie_win_hotkeys_on_timer(hwnd, wp)) return 0;
            if (wp == GUARD_TIMER_ID) run_guard_and_idle_tick();
            return 0;

        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void ensure_starter_config(const char *path) {
    if (!path || rosie_fs_exists(path)) return;
    static const char *kStarter =
        "# Rosie for Windows configuration (%APPDATA%\\rosie\\config.toml)\n\n"
        "[hud]\n"
        "position = \"bottom-center\"\n"
        "palette = \"rose\"\n"
        "glow_intensity = 1.0\n\n"
        "[server]\n"
        "enabled = true\n"
        "port = 7878\n\n"
        "[llm]\n"
        "model = \"gemma4:e4b\"\n"
        "cleanup_mode = \"faithful\"\n"
        "idle_unload_secs = 300\n"
        "app_aware = true\n"
        "vocabulary = [\"Rosie\", \"C17\", \"Vulkan\"]\n\n"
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
        "model = \"hey_rosie\"\n"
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
    rosie_fs_write_atomic(path, kStarter, strlen(kStarter));
}

int WINAPI WinMain(HINSTANCE hinst, HINSTANCE hprev, LPSTR cmdline, int show) {
    (void)hprev; (void)show;

    rosie_win_init_dpi();

    /* Live GPU showcase mode (`rosie.exe --preview`) for verifying 144 Hz DirectComposition HUD */
    if (cmdline && strstr(cmdline, "--preview")) {
        RosieConfig pcfg = {0};
        rosie_config_load(&pcfg, NULL, NULL, NULL);
        RosieWinHud *phud = rosie_win_hud_create(hinst, &pcfg);
        if (phud) {
            static const RosieWinCaptionWord kDemo[] = {
                { "whisper", 0.06f, 0.10f, 0.08f },
                { "softly,", 0.12f, 0.16f, 0.14f },
                { "speak",   0.42f, 0.50f, 0.45f },
                { "normal,", 0.44f, 0.52f, 0.46f },
                { "or",      0.55f, 0.65f, 0.60f },
                { "SHOUT",   0.92f, 1.00f, 0.94f },
                { "LOUD!",   0.95f, 1.00f, 0.90f },
            };
            rosie_win_hud_set_mode(phud, ROSIE_GLOW_RECORDING, false);
            rosie_win_hud_set_kinetic_caption(phud, kDemo, ROSIE_ARRAY_LEN(kDemo), ROSIE_EXPR_CHAR);
            int64_t t0 = rosie_time_monotonic_us();
            MSG pmsg;
            bool stage_set = false, lang_set = false;
            while ((rosie_time_monotonic_us() - t0) < 9500000LL) {
                double el = (double)(rosie_time_monotonic_us() - t0) / 1000000.0;
                if (el < 4.2) {
                    rosie_win_hud_set_level(phud, 0.25f + 0.65f * fabsf(sinf((float)el * 5.2f)));
                } else if (el < 7.0) {
                    if (!stage_set) {
                        stage_set = true;
                        rosie_win_hud_set_stage(phud, "Polishing");
                        rosie_win_hud_set_mode(phud, ROSIE_GLOW_TRANSCRIBING, false);
                    }
                } else if (!lang_set) {
                    lang_set = true;
                    rosie_win_hud_set_mode(phud, ROSIE_GLOW_HIDDEN, false);
                    rosie_win_hud_set_caption(phud, "");
                    rosie_map_set(&pcfg.lang_themes, "tr", rosie_strdup("crimson"));
                    rosie_win_hud_show_lang_badge(phud, "en", "tr", &pcfg);
                }
                while (PeekMessageW(&pmsg, NULL, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&pmsg);
                    DispatchMessageW(&pmsg);
                }
                rosie_win_dwm_flush();
                rosie_win_hud_tick(phud);
            }
            rosie_win_hud_destroy(phud);
        }
        rosie_config_clear(&pcfg);
        return 0;
    }

    /* Single-instance guard */
    HANDLE inst_mtx = CreateMutexW(NULL, TRUE, L"Local\\RosieWindowsDaemonMutex");
    if (!inst_mtx || GetLastError() == ERROR_ALREADY_EXISTS) {
        if (inst_mtx) CloseHandle(inst_mtx);
        return 0;
    }

    memset(&g_app, 0, sizeof(g_app));
    g_app.hinst = hinst;
    rosie_mutex_init(&g_app.pcm_lock);

    g_app.cfg_path = rosie_config_default_path();
    ensure_starter_config(g_app.cfg_path);
    rosie_config_load(&g_app.cfg, g_app.cfg_path, NULL, NULL);
    rosie_strlcpy(g_app.active_lang,
                  g_app.cfg.primary_language ? g_app.cfg.primary_language : "en",
                  sizeof(g_app.active_lang));
    rosie_strlcpy(g_app.active_mic,
                  g_app.cfg.audio_device ? g_app.cfg.audio_device : "",
                  sizeof(g_app.active_mic));

    char *rt_dir   = rosie_user_runtime_dir();
    char *data_dir = rosie_user_data_dir();
    /* Keep volatile RAM history in a private per-user `%TEMP%\Rosie\` subdirectory (never the shared
     * top-level `%TEMP%`), and scrub the legacy `%TEMP%\history.jsonl` left by older builds. */
    char *rt_rosie = rt_dir ? rosie_fs_join(rt_dir, "Rosie") : NULL;
    if (rt_rosie) (void)rosie_fs_mkdir_p(rt_rosie);
    char *legacy_ram = rt_dir ? rosie_fs_join(rt_dir, "history.jsonl") : NULL;
    if (legacy_ram) { (void)rosie_fs_unlink(legacy_ram); free(legacy_ram); }
    g_app.ram_hist_path  = rt_rosie ? rosie_fs_join(rt_rosie, "history.jsonl") : rosie_fs_join(rt_dir, "history.jsonl");
    g_app.disk_hist_path = rosie_fs_join3(data_dir, "rosie", "history.jsonl");
    free(rt_rosie);
    free(rt_dir);
    free(data_dir);
    g_app.last_activity_us = rosie_time_monotonic_us();

    rosie_win_log("startup: Rosie Windows GPU v1.0 (dpi=%.2f, lang=%s, wake=%d)",
                  (double)rosie_win_get_dpi_scale(NULL), g_app.active_lang, g_app.cfg.wake_enabled ? 1 : 0);

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = main_wnd_proc;
    wc.hInstance     = hinst;
    wc.lpszClassName = L"RosieWinMainClass";
    RegisterClassExW(&wc);

    g_app.msg_hwnd = CreateWindowExW(
        0, L"RosieWinMainClass", L"Rosie", 0, 0, 0, 0, 0, HWND_MESSAGE, NULL, hinst, NULL
    );
    if (!g_app.msg_hwnd) {
        CloseHandle(inst_mtx);
        return 1;
    }

    g_app.hud       = rosie_win_hud_create(hinst, &g_app.cfg);
    g_app.wake      = rosie_win_wake_create();
    g_app.win_agent    = rosie_win_agent_new(hinst, &g_app.cfg);
    g_app.win_vdisplay = rosie_win_vdisplay_new();
    g_app.win_game_input = rosie_win_game_input_new();
    {
        RosieRuntimeHost rhost;
        memset(&rhost, 0, sizeof(rhost));
        rhost.ctx                 = &g_app;
        rhost.llm_chat            = win_rt_llm_chat;
        rhost.desktop_ctx         = win_rt_desktop_ctx;
        rhost.is_sensitive_window = win_rt_is_sensitive_window;
        (void)rosie_runtime_init(&g_app.runtime, NULL, NULL, &rhost);
        rosie_runtime_set_privacy(&g_app.runtime,
                                  g_app.cfg.privacy_incognito,
                                  g_app.cfg.privacy_auto_hush,
                                  g_app.cfg.privacy_idle_lock_min,
                                  g_app.cfg.privacy_quiet_start_hour,
                                  g_app.cfg.privacy_quiet_end_hour);
    }
    g_app.spk_enc = rosie_spk_encoder_new(NULL);
    g_app.tts     = rosie_tts_new(NULL);
    if (g_app.tts && g_app.cfg.tts_engine && g_app.cfg.tts_engine[0]) {
        rosie_tts_set_engine(g_app.tts, g_app.cfg.tts_engine);
    }
    rosie_win_tray_create(g_app.msg_hwnd);
    rosie_win_hotkeys_install(g_app.msg_hwnd, g_app.cfg.double_tap_ms);
    SetTimer(g_app.msg_hwnd, GUARD_TIMER_ID, GUARD_INTERVAL_MS, NULL);
    sync_wake_listener();
    sync_network_server();
    sync_remote_client();
    update_tray_tooltip();

    /* Hardware DWM-VSync locked animation loop (144/165/240 Hz when visible, 0.00% idle CPU when hidden!) */
    MSG msg;
    for (;;) {
        bool animating = rosie_win_hud_is_animating(g_app.hud)
                      || rosie_win_settings_is_open()
                      || rosie_win_picker_is_open();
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

        rosie_win_dwm_flush();
        rosie_win_hud_tick(g_app.hud);
        rosie_win_settings_tick();
        rosie_win_picker_tick();
    }

    KillTimer(g_app.msg_hwnd, GUARD_TIMER_ID);
    rosie_win_settings_close_sync();
    if (rosie_win_picker_is_open())   rosie_win_picker_close();
    cancel_recording();
    if (g_app.win_game_input) { rosie_win_game_input_free(g_app.win_game_input); g_app.win_game_input = NULL; }
    if (g_app.win_vdisplay) { rosie_win_vdisplay_free(g_app.win_vdisplay); g_app.win_vdisplay = NULL; }
    if (g_app.win_agent) { rosie_win_agent_free(g_app.win_agent); g_app.win_agent = NULL; }
    if (g_app.tts) { rosie_tts_free(g_app.tts); g_app.tts = NULL; }
    if (g_app.spk_enc) { rosie_spk_encoder_free(g_app.spk_enc); g_app.spk_enc = NULL; }
    rosie_runtime_clear(&g_app.runtime);
    if (g_app.remote) { rosie_remote_destroy(g_app.remote); g_app.remote = NULL; }
    if (g_app.net_server) { rosie_server_stop(g_app.net_server); g_app.net_server = NULL; }
    rosie_win_wake_destroy(g_app.wake);
    g_app.wake = NULL;
    rosie_media_reset();
    if (g_app.worker_thread) {
        WaitForSingleObject(g_app.worker_thread, INFINITE);
        CloseHandle(g_app.worker_thread);
        g_app.worker_thread = NULL;
    }
    rosie_win_hotkeys_uninstall();
    rosie_win_tray_destroy();
    rosie_win_hud_destroy(g_app.hud);
    unload_models_now();

    rosie_secure_zero(g_app.srv_token_active, sizeof(g_app.srv_token_active));
    rosie_secure_zero(g_app.srv_pq_pin_active, sizeof(g_app.srv_pq_pin_active));
    rosie_secure_zero(g_app.rem_token_bound, sizeof(g_app.rem_token_bound));
    free(g_app.cfg_path);
    free(g_app.ram_hist_path);
    free(g_app.disk_hist_path);
    rosie_config_clear(&g_app.cfg);
    rosie_mutex_destroy(&g_app.pcm_lock);
    CloseHandle(inst_mtx);
    return 0;
}
