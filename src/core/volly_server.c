/* Pure C17 Multi-Client TLS 1.3 Binary WebSocket Server. */
#include "volly_server.h"
#include "volly_audio_dsp.h"
#include "volly_base.h"
#include "volly_codec.h"
#include "volly_history.h"
#include "volly_tls.h"
#include "volly_vwp.h"
#include "volly_ws.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <windows.h>
#else
#include <poll.h>
#include <pthread.h>
#endif

/* ---------- Portable minimal thread + condition wrapper (POSIX pthread / Win32) ---------- */

typedef struct {
#ifdef _WIN32
    HANDLE handle;
#else
    pthread_t handle;
#endif
    bool started;
} SrvThread;

#ifdef _WIN32
typedef struct {
    void (*fn)(void *);
    void *arg;
} WinThreadBoot;

static DWORD WINAPI win_thread_trampoline(LPVOID p) {
    WinThreadBoot *b = (WinThreadBoot *)p;
    void (*fn)(void *) = b->fn;
    void *arg = b->arg;
    free(b);
    fn(arg);
    return 0;
}

static bool srv_thread_start(SrvThread *t, void (*fn)(void *), void *arg) {
    WinThreadBoot *b = (WinThreadBoot *)malloc(sizeof(*b));
    if (!b) return false;
    b->fn  = fn;
    b->arg = arg;
    t->handle = CreateThread(NULL, 0, win_thread_trampoline, b, 0, NULL);
    if (!t->handle) { free(b); return false; }
    t->started = true;
    return true;
}

static void srv_thread_join(SrvThread *t) {
    if (!t || !t->started) return;
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    t->handle  = NULL;
    t->started = false;
}
#else
typedef struct {
    void (*fn)(void *);
    void *arg;
} PosixThreadBoot;

static void *posix_thread_trampoline(void *p) {
    PosixThreadBoot *b = (PosixThreadBoot *)p;
    void (*fn)(void *) = b->fn;
    void *arg = b->arg;
    free(b);
    fn(arg);
    return NULL;
}

static bool srv_thread_start(SrvThread *t, void (*fn)(void *), void *arg) {
    PosixThreadBoot *b = (PosixThreadBoot *)malloc(sizeof(*b));
    if (!b) return false;
    b->fn  = fn;
    b->arg = arg;
    if (pthread_create(&t->handle, NULL, posix_thread_trampoline, b) != 0) {
        free(b);
        return false;
    }
    t->started = true;
    return true;
}

static void srv_thread_join(SrvThread *t) {
    if (!t || !t->started) return;
    pthread_join(t->handle, NULL);
    t->started = false;
}
#endif

/* ---------- Server Client & Session Structures ---------- */

typedef enum {
    CLI_STATE_TLS_HS = 0,
    CLI_STATE_WS_HS,
    CLI_STATE_AUTH_WAIT,
    CLI_STATE_READY,
} ClientConnState;

typedef struct {
    bool               active;
    uint32_t           session_seq;
    VwpCodecId         codec;
    VollyCleanupMode   cleanup_mode;
    bool               preview_enabled;
    bool               commands_enabled;
    bool               trailing_space;
    bool               trailing_send;
    bool               submit_armed;
    bool               is_edit;
    int                sample_rate;
    char               lang[16];
    char               app_profile[32];
    char              *edit_selection;
    char              *pause_buffer;
    VollyAudioDecoder *decoder;

    /* Dynamic 16 kHz mono float PCM buffer (allocated only while dictating) */
    float             *pcm;
    size_t             pcm_len;
    size_t             pcm_cap;
    size_t             committed_samples; /* samples already background-chunked */
    char              *committed_text;    /* background-chunked text prefix */

    /* Coarse loudness envelope (1 uint8 per 50 ms = 800 samples) for expressive PREVIEW */
    uint8_t           *env_u8;
    size_t             env_len;
    size_t             env_cap;
    int64_t            last_preview_us;
    atomic_bool        cancel;
    atomic_bool        preview_inflight;
} RemoteSession;

typedef struct {
    bool                   in_use;
    uint64_t               conn_id;
    ClientConnState        state;
    VollyTlsConn          *tls;
    VollyWsServerHandshake ws_hs;
    VollyWsReader          ws_rx;
    VollyMutex             send_mu;
    char                   peer_ip[64];
    char                   device_name[64];
    char                   active_lang[16];
    int64_t                connected_us;
    RemoteSession          sess;
} ServerClient;

/* Extensible Inference Job Queue (fast path: 1 GPU worker; future: N parallel workers) */
typedef enum {
    JOB_FINAL = 0,
    JOB_PREVIEW,
} ServerJobKind;

typedef struct ServerJob {
    ServerJobKind      kind;
    uint64_t           conn_id;
    uint32_t           session_seq;
    VollyCleanupMode   cleanup_mode;
    bool               commands_enabled;
    bool               trailing_space;
    bool               trailing_send;
    bool               submit_armed;
    bool               is_paused;
    bool               is_edit;
    char               lang[16];
    char               app_profile[32];
    char              *edit_selection;
    char              *pause_buffer;
    char              *committed_prefix;
    float             *pcm;
    size_t             pcm_len;
    uint8_t           *env_u8;
    size_t             env_len;
    struct ServerJob  *next;
} ServerJob;

struct VollyServer {
    VollyServerHooks   hooks;
    VollyTlsServerCtx *tls_ctx;
    VollySocket        listen_fd;
    int                port;
    char               bind_addr[64];
    char               local_ip[64];

    VollyMutex         mu; /* protects auth_token, clients[] table, status counters */
    char               auth_token[128];
    uint64_t           next_conn_id;
    uint64_t           total_requests;
    char               last_error[128];
    ServerClient       clients[VOLLY_SERVER_MAX_CLIENTS];

    /* Extensible job queue */
    VollyMutex         job_mu;
    ServerJob         *job_head;
    ServerJob         *job_tail;

    atomic_bool        stop_flag;
    SrvThread          io_thread;
    SrvThread          worker_thread;
};

/* ---------- Session & Job helpers ---------- */

static void session_reset_audio(RemoteSession *s) {
    if (!s) return;
    free(s->pcm);             s->pcm = NULL;
    s->pcm_len = 0;
    s->pcm_cap = 0;
    s->committed_samples = 0;
    free(s->committed_text);  s->committed_text = NULL;
    free(s->env_u8);          s->env_u8 = NULL;
    s->env_len = 0;
    s->env_cap = 0;
    free(s->edit_selection);  s->edit_selection = NULL;
    if (s->decoder) {
        volly_audio_dec_destroy(s->decoder);
        s->decoder = NULL;
    }
    s->active = false;
    atomic_store(&s->preview_inflight, false);
}

static void session_clear_all(RemoteSession *s) {
    session_reset_audio(s);
    free(s->pause_buffer);
    s->pause_buffer = NULL;
}

static void job_free(ServerJob *j) {
    if (!j) return;
    free(j->edit_selection);
    free(j->pause_buffer);
    free(j->committed_prefix);
    free(j->pcm);
    free(j->env_u8);
    free(j);
}

static bool client_send_vwp(VollyServer *srv, uint64_t conn_id, const VwpBuf *frame) {
    if (!srv || !frame || frame->len == 0) return false;
    volly_mutex_lock(&srv->mu);
    ServerClient *cli = NULL;
    for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].conn_id == conn_id && srv->clients[i].tls) {
            cli = &srv->clients[i];
            break;
        }
    }
    if (!cli) {
        volly_mutex_unlock(&srv->mu);
        return false;
    }
    volly_mutex_lock(&cli->send_mu);
    bool ok = volly_ws_send_frame(cli->tls, VOLLY_WS_OP_BINARY, false, frame->data, frame->len, 2500);
    volly_mutex_unlock(&cli->send_mu);
    volly_mutex_unlock(&srv->mu);
    return ok;
}

static void client_send_vwp_direct(ServerClient *cli, const VwpBuf *frame) {
    if (!cli || !cli->tls || !frame || frame->len == 0) return;
    volly_mutex_lock(&cli->send_mu);
    (void)volly_ws_send_frame(cli->tls, VOLLY_WS_OP_BINARY, false, frame->data, frame->len, 2500);
    volly_mutex_unlock(&cli->send_mu);
}

static void job_enqueue(VollyServer *srv, ServerJob *j) {
    volly_mutex_lock(&srv->job_mu);
    if (j->kind == JOB_FINAL) {
        /* Priority: FINAL jobs jump ahead of any queued PREVIEW jobs! */
        if (!srv->job_head || srv->job_head->kind == JOB_PREVIEW) {
            j->next = srv->job_head;
            srv->job_head = j;
            if (!srv->job_tail) srv->job_tail = j;
        } else {
            ServerJob *cur = srv->job_head;
            while (cur->next && cur->next->kind == JOB_FINAL) cur = cur->next;
            j->next = cur->next;
            cur->next = j;
            if (!j->next) srv->job_tail = j;
        }
    } else {
        j->next = NULL;
        if (srv->job_tail) srv->job_tail->next = j;
        else srv->job_head = j;
        srv->job_tail = j;
    }
    volly_mutex_unlock(&srv->job_mu);
}

static ServerJob *job_dequeue(VollyServer *srv) {
    volly_mutex_lock(&srv->job_mu);
    ServerJob *j = srv->job_head;
    if (j) {
        srv->job_head = j->next;
        if (!srv->job_head) srv->job_tail = NULL;
        j->next = NULL;
    }
    volly_mutex_unlock(&srv->job_mu);
    return j;
}

static void fetch_host_config(VollyServer *srv, VollyConfig *out_cfg) {
    memset(out_cfg, 0, sizeof(*out_cfg));
    if (srv->hooks.get_config) {
        srv->hooks.get_config(out_cfg, srv->hooks.userdata);
    } else {
        volly_config_load(out_cfg, NULL, NULL, NULL);
    }
}

/* ---------- Worker Thread: Executes Live Preview & Final Pipeline Jobs ---------- */

typedef struct {
    VollyServer *srv;
    uint64_t     conn_id;
    uint32_t     session_seq;
} StreamDeltaCtx;

static void on_pipeline_delta(const char *partial_text, void *userdata) {
    StreamDeltaCtx *dc = (StreamDeltaCtx *)userdata;
    if (!dc || !partial_text || !*partial_text) return;
    VwpBuf buf;
    vwp_buf_init(&buf, strlen(partial_text) + 16);
    if (vwp_encode_delta(&buf, dc->session_seq, partial_text, strlen(partial_text))) {
        client_send_vwp(dc->srv, dc->conn_id, &buf);
    }
    vwp_buf_clear(&buf);
}

static void send_expressive_preview(
    VollyServer   *srv,
    uint64_t       conn_id,
    uint32_t       session_seq,
    const char    *text,
    const uint8_t *env_u8,
    size_t         env_len
) {
    if (!text || !*text) return;
    /* Split text into whitespace-delimited words and map each word's loudness from env_u8 */
    VwpPreviewWord *words = NULL;
    size_t cap = 0, count = 0;
    const char *p = text;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 32;
            VwpPreviewWord *nw = (VwpPreviewWord *)realloc(words, ncap * sizeof(*nw));
            if (!nw) break;
            words = nw;
            cap   = ncap;
        }
        words[count].text     = volly_strndup(s, (size_t)(p - s));
        words[count].loudness = 128u;
        count++;
        if (count >= 512) break;
    }
    if (count > 0) {
        for (size_t i = 0; i < count; i++) {
            if (env_u8 && env_len > 0) {
                size_t idx = (i * env_len) / count;
                if (idx >= env_len) idx = env_len - 1;
                words[i].loudness = env_u8[idx];
            }
        }
        VwpBuf buf;
        vwp_buf_init(&buf, 256);
        uint16_t committed = (count > 3) ? (uint16_t)(count - 3) : 0u;
        if (vwp_encode_preview(&buf, session_seq, committed, words, (uint16_t)count)) {
            client_send_vwp(srv, conn_id, &buf);
        }
        vwp_buf_clear(&buf);
    }
    for (size_t i = 0; i < count; i++) free(words[i].text);
    free(words);
}

static char *run_transcribe(
    VollyServer          *srv,
    const VollyConfig    *cfg,
    const float          *pcm,
    size_t                pcm_len,
    const char           *lang,
    const char           *app_profile,
    bool                  is_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    VollyPipelineStreamCb on_partial,
    void                 *partial_ud
) {
    if (srv->hooks.transcribe_audio) {
        return srv->hooks.transcribe_audio(
            cfg, pcm, pcm_len, lang, app_profile, is_edit, max_tokens,
            cancel, on_partial, partial_ud, srv->hooks.userdata
        );
    }
    return volly_pipeline_transcribe_audio(
        cfg, pcm, pcm_len, lang, app_profile, is_edit, max_tokens,
        cancel, on_partial, partial_ud, NULL, NULL
    );
}

static void execute_job(VollyServer *srv, ServerJob *j) {
    VollyConfig cfg;
    fetch_host_config(srv, &cfg);

    /* Client overrides per-session while sharing server's [vocabulary], [snippets], [history]! */
    cfg.cleanup_mode           = j->cleanup_mode;
    cfg.commands_enabled       = j->commands_enabled;
    cfg.asr_trailing_space     = j->trailing_space;
    cfg.commands_trailing_send = j->trailing_send;

    if (j->kind == JOB_PREVIEW) {
        /* Skip stale preview if client already stopped or cancelled */
        atomic_bool dummy_cancel = false;
        char *raw = run_transcribe(
            srv, &cfg, j->pcm, j->pcm_len, j->lang, j->app_profile, j->is_edit,
            128, &dummy_cancel, NULL, NULL
        );
        if (raw && *raw) {
            send_expressive_preview(srv, j->conn_id, j->session_seq, raw, j->env_u8, j->env_len);
        }
        free(raw);

        volly_mutex_lock(&srv->mu);
        for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
            if (srv->clients[i].in_use && srv->clients[i].conn_id == j->conn_id) {
                atomic_store(&srv->clients[i].sess.preview_inflight, false);
                break;
            }
        }
        volly_mutex_unlock(&srv->mu);
        volly_config_clear(&cfg);
        return;
    }

    /* JOB_FINAL */
    VwpBuf frame;
    vwp_buf_init(&frame, 256);

    /* Respect Game Mode pause if host is actively gaming */
    if (cfg.server_pause_in_game_mode && srv->hooks.is_game_mode_active &&
        srv->hooks.is_game_mode_active(srv->hooks.userdata)) {
        if (vwp_encode_error(&frame, j->session_seq, VWP_AUTH_GAME_PAUSED,
                             "Host GPU paused (Game Mode active)")) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        vwp_buf_clear(&frame);
        volly_config_clear(&cfg);
        return;
    }

    if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_TRANSCRIBING, 0, "Transcribing")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    StreamDeltaCtx dctx = { .srv = srv, .conn_id = j->conn_id, .session_seq = j->session_seq };
    atomic_bool cancel = false;
    char *raw = NULL;
    if (j->pcm && j->pcm_len > 0 && volly_pipeline_has_speech(j->pcm, j->pcm_len, 16000, &cfg)) {
        raw = run_transcribe(
            srv, &cfg, j->pcm, j->pcm_len, j->lang, j->app_profile, j->is_edit,
            512, &cancel, on_pipeline_delta, &dctx
        );
    }

    /* Join any background-chunked prefix with the final tail seamlessly */
    char *combined_raw = NULL;
    if (j->committed_prefix && *j->committed_prefix && raw && *raw) {
        combined_raw = volly_asprintf("%s %s", j->committed_prefix, raw);
        free(raw);
    } else if (j->committed_prefix && *j->committed_prefix) {
        combined_raw = volly_strdup(j->committed_prefix);
        free(raw);
    } else {
        combined_raw = raw;
    }

    if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_POLISHING, 0, "Polishing")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    const VollyPipelineLlmOps *llm = srv->hooks.llm_ops ? srv->hooks.llm_ops
                                                        : volly_pipeline_gemma_llm_ops();
    VollyPipelineInput pin = {
        .cfg            = &cfg,
        .raw_transcript = combined_raw,
        .pause_buffer   = j->pause_buffer,
        .edit_selection = j->is_edit ? j->edit_selection : NULL,
        .app_profile    = j->app_profile,
        .active_lang    = j->lang,
        .is_paused      = j->is_paused,
        .submit_armed   = j->submit_armed,
        .llm            = llm,
        .on_partial     = on_pipeline_delta,
        .userdata       = &dctx,
    };
    VollyPipelineResult pres;
    volly_pipeline_process_transcript(&pin, &pres);
    free(combined_raw);

    /* Persist pause buffer back to client session if paused */
    if (pres.action == VOLLY_PIPE_BUFFERED && pres.new_pause_buffer) {
        volly_mutex_lock(&srv->mu);
        for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
            if (srv->clients[i].in_use && srv->clients[i].conn_id == j->conn_id) {
                free(srv->clients[i].sess.pause_buffer);
                srv->clients[i].sess.pause_buffer = volly_strdup(pres.new_pause_buffer);
                break;
            }
        }
        volly_mutex_unlock(&srv->mu);
    }

    /* Update host shared language if spoken language switch occurred */
    if (pres.action == VOLLY_PIPE_LANG_SWITCH && pres.next_lang[0]) {
        if (srv->hooks.set_active_lang) {
            srv->hooks.set_active_lang(pres.next_lang, srv->hooks.userdata);
        }
    }

    /* Record delivered dictation in shared server [history] */
    if (pres.action == VOLLY_PIPE_DELIVER && pres.final_text && *pres.final_text &&
        srv->hooks.get_history_paths) {
        char ram_path[512] = "", disk_path[512] = "";
        srv->hooks.get_history_paths(ram_path, sizeof(ram_path), disk_path, sizeof(disk_path),
                                     srv->hooks.userdata);
        if (ram_path[0]) {
            volly_history_append(ram_path, disk_path[0] ? disk_path : NULL, &cfg,
                                 pres.final_text, pres.history_tag[0] ? pres.history_tag : j->app_profile);
        }
    }

    VwpFinalMsg fm;
    memset(&fm, 0, sizeof(fm));
    fm.action      = (uint8_t)pres.action;
    fm.auto_submit = pres.auto_submit;
    volly_strlcpy(fm.history_tag, pres.history_tag, sizeof(fm.history_tag));
    volly_strlcpy(fm.next_lang, pres.next_lang, sizeof(fm.next_lang));
    fm.final_text  = pres.final_text;
    fm.paste_text  = pres.paste_text;

    if (vwp_encode_final(&frame, j->session_seq, &fm)) {
        client_send_vwp(srv, j->conn_id, &frame);
    }
    if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_DONE, 0, "")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    volly_mutex_lock(&srv->mu);
    srv->total_requests++;
    volly_mutex_unlock(&srv->mu);

    volly_pipeline_result_clear(&pres);
    vwp_buf_clear(&frame);
    volly_config_clear(&cfg);
}

static void server_worker_main(void *arg) {
    VollyServer *srv = (VollyServer *)arg;
    while (!atomic_load(&srv->stop_flag)) {
        ServerJob *j = job_dequeue(srv);
        if (!j) {
            volly_sleep_ms(5);
            continue;
        }
        execute_job(srv, j);
        job_free(j);
    }
    /* Drain remaining queued jobs cleanly on shutdown */
    ServerJob *j;
    while ((j = job_dequeue(srv)) != NULL) job_free(j);
}

/* ---------- Protocol Message Handlers (called on I/O thread) ---------- */

static void close_client_slot(VollyServer *srv, int idx) {
    volly_mutex_lock(&srv->mu);
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use) {
        volly_mutex_unlock(&srv->mu);
        return;
    }
    volly_mutex_lock(&c->send_mu);
    VollyTlsConn *tls = c->tls;
    c->tls = NULL;
    volly_mutex_unlock(&c->send_mu);
    c->in_use = false;
    volly_mutex_unlock(&srv->mu);

    if (tls) volly_tls_close(tls);
    volly_ws_reader_clear(&c->ws_rx);
    session_clear_all(&c->sess);
    volly_mutex_destroy(&c->send_mu);
}

static bool append_session_pcm(RemoteSession *s, const float *samples, size_t n, const VollyConfig *cfg) {
    if (!s || !samples || n == 0) return true;
    /* Cap at 10 minutes (9.6M floats = ~38 MB max per active session) */
    const size_t kMaxSamples = 16000u * 600u;
    if (s->pcm_len >= kMaxSamples) return false;
    if (n > kMaxSamples - s->pcm_len) n = kMaxSamples - s->pcm_len;

    if (s->pcm_len + n > s->pcm_cap) {
        size_t ncap = s->pcm_cap ? s->pcm_cap * 2u : 16000u * 4u; /* start 4s = 256 KB */
        while (ncap < s->pcm_len + n) ncap *= 2u;
        if (ncap > kMaxSamples) ncap = kMaxSamples;
        float *nb = (float *)realloc(s->pcm, ncap * sizeof(float));
        if (!nb) return false;
        s->pcm     = nb;
        s->pcm_cap = ncap;
    }
    memcpy(s->pcm + s->pcm_len, samples, n * sizeof(float));
    s->pcm_len += n;

    /* Record 20 ms loudness sample into compact uint8 envelope for expressive PREVIEW */
    double lvl = volly_pipeline_measure_level(samples, n, cfg);
    uint8_t u = (uint8_t)VOLLY_CLAMP((int)lrint(lvl * 255.0), 0, 255);
    if (s->env_len + 1 > s->env_cap) {
        size_t ncap = s->env_cap ? s->env_cap * 2u : 256u;
        uint8_t *nb = (uint8_t *)realloc(s->env_u8, ncap);
        if (nb) { s->env_u8 = nb; s->env_cap = ncap; }
    }
    if (s->env_len < s->env_cap) s->env_u8[s->env_len++] = u;
    return true;
}

static bool handle_vwp_message(VollyServer *srv, ServerClient *cli, const uint8_t *msg, size_t len) {
    VwpHeader hdr;
    if (!vwp_decode_header(msg, len, &hdr)) return false;
    const uint8_t *payload = msg + VWP_HDR_SIZE;
    size_t         plen    = len - VWP_HDR_SIZE;

    VwpBuf out;
    vwp_buf_init(&out, 256);

    /* Unauthenticated clients may ONLY send AUTH or PING */
    if (cli->state == CLI_STATE_AUTH_WAIT) {
        if (hdr.type == VWP_MSG_PING) {
            int64_t cus = 0;
            if (vwp_decode_ping(payload, plen, &cus) &&
                vwp_encode_pong(&out, hdr.seq, cus, volly_time_wall_secs() * 1000)) {
                client_send_vwp_direct(cli, &out);
            }
            vwp_buf_clear(&out);
            return true;
        }
        if (hdr.type != VWP_MSG_AUTH) {
            vwp_buf_clear(&out);
            return false;
        }
        VwpAuthMsg am;
        if (!vwp_decode_auth(payload, plen, &am)) {
            vwp_buf_clear(&out);
            return false;
        }

        volly_mutex_lock(&srv->mu);
        bool token_ok = volly_tls_const_time_eq(am.token, srv->auth_token);
        volly_mutex_unlock(&srv->mu);

        VollyConfig cfg;
        fetch_host_config(srv, &cfg);

        VwpHelloMsg hm;
        memset(&hm, 0, sizeof(hm));
        hm.status       = token_ok ? VWP_AUTH_OK : VWP_AUTH_BAD_TOKEN;
        hm.caps         = (uint8_t)(VWP_CAP_PCM16 | (volly_codec_has_opus() ? VWP_CAP_OPUS : 0u) |
                                    VWP_CAP_EDIT | VWP_CAP_HIST);
        hm.cleanup_mode = (uint8_t)cfg.cleanup_mode;
        volly_strlcpy(hm.model, cfg.llm_model ? cfg.llm_model : "gemma4:e4b", sizeof(hm.model));
        volly_strlcpy(hm.primary_lang, cfg.primary_language ? cfg.primary_language : "en",
                      sizeof(hm.primary_lang));
        volly_strlcpy(hm.secondary_lang, cfg.secondary_language ? cfg.secondary_language : "tr",
                      sizeof(hm.secondary_lang));
        if (srv->hooks.get_active_lang) {
            srv->hooks.get_active_lang(hm.active_lang, sizeof(hm.active_lang), srv->hooks.userdata);
        }
        if (!hm.active_lang[0]) volly_strlcpy(hm.active_lang, hm.primary_lang, sizeof(hm.active_lang));
        volly_strlcpy(cli->active_lang, hm.active_lang, sizeof(cli->active_lang));

        if (vwp_encode_hello(&out, hdr.seq, &hm)) {
            client_send_vwp_direct(cli, &out);
        }
        volly_config_clear(&cfg);
        vwp_buf_clear(&out);

        if (!token_ok) return false; /* Close unauthenticated peer immediately */
        volly_strlcpy(cli->device_name, am.device_name[0] ? am.device_name : cli->peer_ip,
                      sizeof(cli->device_name));
        cli->state = CLI_STATE_READY;
        return true;
    }

    /* Authenticated message dispatch */
    switch ((VwpMsgType)hdr.type) {
        case VWP_MSG_PING: {
            int64_t cus = 0;
            if (vwp_decode_ping(payload, plen, &cus) &&
                vwp_encode_pong(&out, hdr.seq, cus, volly_time_wall_secs() * 1000)) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_START: {
            VwpStartMsg sm;
            if (!vwp_decode_start(payload, plen, &sm)) {
                vwp_buf_clear(&out);
                return false;
            }
            session_reset_audio(&cli->sess);
            VwpCodecId cid = (sm.codec == VWP_CODEC_OPUS) ? VWP_CODEC_OPUS : VWP_CODEC_PCM16;
            VollyAudioDecoder *dec = volly_audio_dec_create(cid, sm.sample_rate ? sm.sample_rate : 16000);
            if (!dec) {
                vwp_start_clear(&sm);
                if (vwp_encode_error(&out, hdr.seq, 400, "Unsupported audio codec")) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }
            cli->sess.active           = true;
            cli->sess.session_seq      = hdr.seq;
            cli->sess.codec            = cid;
            cli->sess.cleanup_mode     = (sm.cleanup_mode <= VOLLY_CLEANUP_POLISHED)
                                             ? (VollyCleanupMode)sm.cleanup_mode
                                             : VOLLY_CLEANUP_FAITHFUL;
            cli->sess.preview_enabled  = sm.preview_enabled != 0;
            cli->sess.commands_enabled = sm.commands_enabled != 0;
            cli->sess.is_edit          = (hdr.flags & VWP_FLAG_EDIT) != 0;
            cli->sess.submit_armed     = (hdr.flags & VWP_FLAG_SUBMIT_ARMED) != 0;
            cli->sess.trailing_space   = (hdr.flags & VWP_FLAG_TRAILING_SPACE) != 0;
            cli->sess.trailing_send    = (hdr.flags & VWP_FLAG_TRAILING_SEND) != 0;
            cli->sess.sample_rate      = sm.sample_rate ? sm.sample_rate : 16000;
            volly_strlcpy(cli->sess.lang, sm.lang[0] ? sm.lang : cli->active_lang, sizeof(cli->sess.lang));
            volly_strlcpy(cli->sess.app_profile, sm.app_profile[0] ? sm.app_profile : "prose",
                          sizeof(cli->sess.app_profile));
            cli->sess.edit_selection   = sm.edit_selection; /* take ownership */
            sm.edit_selection          = NULL;
            cli->sess.decoder          = dec;
            cli->sess.last_preview_us  = volly_time_monotonic_us();
            atomic_store(&cli->sess.cancel, false);
            vwp_start_clear(&sm);

            if (vwp_encode_stage(&out, hdr.seq, VWP_STAGE_LISTENING, 0, "Listening")) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_AUDIO: {
            if (!cli->sess.active || !cli->sess.decoder || plen == 0) break;
            float pcm_tmp[1920];
            int nsamp = volly_audio_dec_frame(cli->sess.decoder, payload, plen, pcm_tmp, VOLLY_ARRAY_LEN(pcm_tmp));
            if (nsamp <= 0) break;

            VollyConfig cfg;
            fetch_host_config(srv, &cfg);
            append_session_pcm(&cli->sess, pcm_tmp, (size_t)nsamp, &cfg);

            /* Periodic live expressive preview (every ~600 ms when speech >= 0.8s and none inflight) */
            int64_t now_us = volly_time_monotonic_us();
            int64_t interval_us = (int64_t)(cfg.preview_interval_ms > 250 ? cfg.preview_interval_ms : 600) * 1000;
            if (cli->sess.preview_enabled &&
                cli->sess.pcm_len >= 12800u && /* >= 0.8s */
                (now_us - cli->sess.last_preview_us) >= interval_us &&
                !atomic_exchange(&cli->sess.preview_inflight, true)) {
                cli->sess.last_preview_us = now_us;
                /* Snapshot last <= 12 seconds for fast rolling preview */
                size_t win = (cli->sess.pcm_len > 16000u * 12u) ? (16000u * 12u) : cli->sess.pcm_len;
                size_t off = cli->sess.pcm_len - win;
                ServerJob *pj = (ServerJob *)calloc(1, sizeof(*pj));
                if (pj) {
                    pj->kind        = JOB_PREVIEW;
                    pj->conn_id     = cli->conn_id;
                    pj->session_seq = cli->sess.session_seq;
                    pj->cleanup_mode = cli->sess.cleanup_mode;
                    pj->is_edit     = cli->sess.is_edit;
                    volly_strlcpy(pj->lang, cli->sess.lang, sizeof(pj->lang));
                    volly_strlcpy(pj->app_profile, cli->sess.app_profile, sizeof(pj->app_profile));
                    pj->pcm = (float *)malloc(win * sizeof(float));
                    if (pj->pcm) {
                        memcpy(pj->pcm, cli->sess.pcm + off, win * sizeof(float));
                        pj->pcm_len = win;
                        if (cli->sess.env_len > 0) {
                            pj->env_u8 = (uint8_t *)malloc(cli->sess.env_len);
                            if (pj->env_u8) {
                                memcpy(pj->env_u8, cli->sess.env_u8, cli->sess.env_len);
                                pj->env_len = cli->sess.env_len;
                            }
                        }
                        job_enqueue(srv, pj);
                    } else {
                        job_free(pj);
                        atomic_store(&cli->sess.preview_inflight, false);
                    }
                } else {
                    atomic_store(&cli->sess.preview_inflight, false);
                }
            }
            volly_config_clear(&cfg);
            break;
        }

        case VWP_MSG_STOP: {
            if (!cli->sess.active) break;
            ServerJob *fj = (ServerJob *)calloc(1, sizeof(*fj));
            if (fj) {
                fj->kind             = JOB_FINAL;
                fj->conn_id          = cli->conn_id;
                fj->session_seq      = cli->sess.session_seq;
                fj->cleanup_mode     = cli->sess.cleanup_mode;
                fj->commands_enabled = cli->sess.commands_enabled;
                fj->trailing_space   = cli->sess.trailing_space;
                fj->trailing_send    = cli->sess.trailing_send;
                fj->submit_armed     = cli->sess.submit_armed || ((hdr.flags & VWP_FLAG_SUBMIT_ARMED) != 0);
                fj->is_paused        = (hdr.flags & VWP_FLAG_PAUSED) != 0;
                fj->is_edit          = cli->sess.is_edit;
                volly_strlcpy(fj->lang, cli->sess.lang, sizeof(fj->lang));
                volly_strlcpy(fj->app_profile, cli->sess.app_profile, sizeof(fj->app_profile));

                /* Transfer ownership of audio & strings directly (ZERO copy!) */
                fj->pcm              = cli->sess.pcm;
                fj->pcm_len          = cli->sess.pcm_len;
                cli->sess.pcm        = NULL;
                cli->sess.pcm_len    = 0;
                cli->sess.pcm_cap    = 0;

                fj->edit_selection   = cli->sess.edit_selection;
                cli->sess.edit_selection = NULL;

                fj->committed_prefix = cli->sess.committed_text;
                cli->sess.committed_text = NULL;

                fj->pause_buffer     = cli->sess.pause_buffer;
                cli->sess.pause_buffer = NULL;

                session_reset_audio(&cli->sess);
                job_enqueue(srv, fj);
            } else {
                session_reset_audio(&cli->sess);
            }
            break;
        }

        case VWP_MSG_CANCEL: {
            atomic_store(&cli->sess.cancel, true);
            session_clear_all(&cli->sess);
            if (vwp_encode_stage(&out, hdr.seq, VWP_STAGE_IDLE, 0, "Cancelled")) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_LANG: {
            VwpLangMsg lm;
            if (!vwp_decode_lang(payload, plen, &lm)) break;
            VollyConfig cfg;
            fetch_host_config(srv, &cfg);
            const char *prim = cfg.primary_language ? cfg.primary_language : "en";
            const char *sec  = cfg.secondary_language ? cfg.secondary_language : "tr";

            char cur[16] = "";
            if (srv->hooks.get_active_lang) {
                srv->hooks.get_active_lang(cur, sizeof(cur), srv->hooks.userdata);
            }
            if (!cur[0]) volly_strlcpy(cur, cli->active_lang[0] ? cli->active_lang : prim, sizeof(cur));

            char next[16] = "";
            if (lm.op == VWP_LANG_TOGGLE) {
                volly_strlcpy(next, volly_str_ieq(cur, prim) ? sec : prim, sizeof(next));
            } else if (lm.op == VWP_LANG_SET && lm.lang[0]) {
                volly_strlcpy(next, lm.lang, sizeof(next));
            } else {
                volly_strlcpy(next, cur, sizeof(next));
            }
            volly_strlcpy(cli->active_lang, next, sizeof(cli->active_lang));
            if (srv->hooks.set_active_lang) {
                srv->hooks.set_active_lang(next, srv->hooks.userdata);
            }
            if (vwp_encode_lang(&out, hdr.seq, VWP_LANG_SYNC, next)) {
                client_send_vwp_direct(cli, &out);
            }
            volly_config_clear(&cfg);
            break;
        }

        case VWP_MSG_HIST_REQ: {
            VwpHistReqMsg hreq;
            if (!vwp_decode_hist_req(payload, plen, &hreq)) break;
            VollyConfig cfg;
            fetch_host_config(srv, &cfg);

            VollyVec entries;
            volly_vec_init(&entries, volly_history_entry_free);
            if (srv->hooks.get_history_paths) {
                char ram_path[512] = "", disk_path[512] = "";
                srv->hooks.get_history_paths(ram_path, sizeof(ram_path), disk_path, sizeof(disk_path),
                                             srv->hooks.userdata);
                if (ram_path[0]) {
                    volly_history_load(ram_path, disk_path[0] ? disk_path : NULL, &cfg, &entries);
                }
            }

            uint16_t max_items = hreq.limit ? hreq.limit : 50u;
            if (max_items > 200u) max_items = 200u;
            VwpHistItem *items = (VwpHistItem *)calloc(max_items, sizeof(VwpHistItem));
            uint16_t count = 0;
            if (items) {
                for (size_t i = 0; i < entries.len && count < max_items; i++) {
                    const VollyHistoryEntry *e = (const VollyHistoryEntry *)entries.items[i];
                    if (!e || e->ts <= hreq.since_ts) continue;
                    items[count].ts   = e->ts;
                    volly_strlcpy(items[count].profile, e->profile ? e->profile : "prose",
                                  sizeof(items[count].profile));
                    items[count].text = e->text; /* borrowed while entries alive */
                    count++;
                }
                if (vwp_encode_hist_data(&out, hdr.seq, items, count)) {
                    client_send_vwp_direct(cli, &out);
                }
                free(items);
            }
            volly_vec_clear(&entries);
            volly_config_clear(&cfg);
            break;
        }

        default:
            break;
    }

    vwp_buf_clear(&out);
    return true;
}

/* ---------- I/O Event Loop Thread (poll() / WSAPoll()) ---------- */

static void accept_new_client(VollyServer *srv) {
    char peer_ip[64] = "";
    VollySocket cfd = volly_sock_accept(srv->listen_fd, peer_ip, sizeof(peer_ip));
    if (cfd == VOLLY_INVALID_SOCKET) return;

    VollyTlsConn *tls = volly_tls_accept_new(srv->tls_ctx, cfd);
    if (!tls) return;

    volly_mutex_lock(&srv->mu);
    int slot = -1;
    for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
        if (!srv->clients[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        volly_mutex_unlock(&srv->mu);
        volly_tls_close(tls);
        return;
    }
    ServerClient *c = &srv->clients[slot];
    memset(c, 0, sizeof(*c));
    c->in_use       = true;
    c->conn_id      = ++srv->next_conn_id;
    c->state        = CLI_STATE_TLS_HS;
    c->tls          = tls;
    c->connected_us = volly_time_monotonic_us();
    volly_strlcpy(c->peer_ip, peer_ip, sizeof(c->peer_ip));
    volly_mutex_init(&c->send_mu);
    volly_ws_reader_init(&c->ws_rx, true);
    volly_mutex_unlock(&srv->mu);
}

static void pump_client(VollyServer *srv, int idx) {
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use || !c->tls) return;

    if (c->state == CLI_STATE_TLS_HS) {
        int rc = volly_tls_handshake_step(c->tls);
        if (rc == VOLLY_TLS_OK) {
            c->state = CLI_STATE_WS_HS;
        } else if (rc == VOLLY_TLS_WANT_READ || rc == VOLLY_TLS_WANT_WRITE) {
            return;
        } else {
            close_client_slot(srv, idx);
            return;
        }
    }

    if (c->state == CLI_STATE_WS_HS) {
        int rc = volly_ws_server_handshake_step(c->tls, &c->ws_hs, &c->ws_rx);
        if (rc == 1) {
            c->state = CLI_STATE_AUTH_WAIT;
        } else if (rc == 0) {
            return;
        } else {
            close_client_slot(srv, idx);
            return;
        }
    }

    /* Authenticated or awaiting AUTH: drain all ready WebSocket frames */
    for (int iter = 0; iter < 32; iter++) {
        VollyWsEvent ev = volly_ws_poll_read(c->tls, &c->ws_rx);
        if (ev == VOLLY_WS_MSG_NONE) break;
        if (ev == VOLLY_WS_MSG_PING) {
            volly_mutex_lock(&c->send_mu);
            (void)volly_ws_send_frame(c->tls, VOLLY_WS_OP_PONG, false,
                                      c->ws_rx.ctrl_buf, c->ws_rx.ctrl_len, 1000);
            volly_mutex_unlock(&c->send_mu);
            continue;
        }
        if (ev == VOLLY_WS_MSG_PONG) continue;
        if (ev == VOLLY_WS_MSG_CLOSE || ev == VOLLY_WS_MSG_ERR) {
            close_client_slot(srv, idx);
            return;
        }
        if (ev == VOLLY_WS_MSG_BINARY) {
            if (!handle_vwp_message(srv, c, c->ws_rx.msg_buf, c->ws_rx.msg_len)) {
                close_client_slot(srv, idx);
                return;
            }
        }
    }
}

static void server_io_main(void *arg) {
    VollyServer *srv = (VollyServer *)arg;
    volly_sock_set_nonblocking(srv->listen_fd, true);

    while (!atomic_load(&srv->stop_flag)) {
#ifdef _WIN32
        WSAPOLLFD pfds[VOLLY_SERVER_MAX_CLIENTS + 1];
#else
        struct pollfd pfds[VOLLY_SERVER_MAX_CLIENTS + 1];
#endif
        int slot_map[VOLLY_SERVER_MAX_CLIENTS + 1];
        int nfds = 0;
        bool any_active = false;

        memset(pfds, 0, sizeof(pfds));
#ifdef _WIN32
        pfds[0].fd     = (SOCKET)srv->listen_fd;
        pfds[0].events = POLLRDNORM;
#else
        pfds[0].fd     = srv->listen_fd;
        pfds[0].events = POLLIN;
#endif
        slot_map[0] = -1;
        nfds = 1;

        for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
            if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            if (srv->clients[i].sess.active) any_active = true;
            /* If mbedTLS already decrypted bytes sitting in its internal buffer, pump immediately! */
            if (volly_tls_has_pending(srv->clients[i].tls)) {
                pump_client(srv, i);
                if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            }
#ifdef _WIN32
            pfds[nfds].fd     = (SOCKET)volly_tls_fd(srv->clients[i].tls);
            pfds[nfds].events = POLLRDNORM;
#else
            pfds[nfds].fd     = volly_tls_fd(srv->clients[i].tls);
            pfds[nfds].events = POLLIN;
#endif
            slot_map[nfds] = i;
            nfds++;
        }

        int timeout_ms = any_active ? 10 : 50;
#ifdef _WIN32
        int rc = WSAPoll(pfds, (ULONG)nfds, timeout_ms);
#else
        int rc = poll(pfds, (nfds_t)nfds, timeout_ms);
#endif
        if (rc <= 0) continue;

        if (pfds[0].revents != 0) {
            accept_new_client(srv);
        }
        for (int i = 1; i < nfds; i++) {
            if (pfds[i].revents != 0) {
                pump_client(srv, slot_map[i]);
            }
        }
    }

    for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use) close_client_slot(srv, i);
    }
}

/* ---------- Public Lifecycle API ---------- */

VollyServer *volly_server_start(
    const char             *bind_addr,
    int                     port,
    const char             *auth_token,
    const VollyServerHooks *hooks
) {
    if (!volly_tls_available()) return NULL;
    if (!volly_net_init()) return NULL;

    char *cert_dir = (hooks && hooks->cert_dir_override && *hooks->cert_dir_override)
                         ? volly_strdup(hooks->cert_dir_override)
                         : volly_tls_default_cert_dir();
    if (!cert_dir) return NULL;

    char cert_path[512] = "", key_path[512] = "", fp[65] = "";
    bool cert_ok = volly_tls_ensure_server_cert(cert_dir, cert_path, sizeof(cert_path),
                                                key_path, sizeof(key_path), fp);
    free(cert_dir);
    if (!cert_ok) return NULL;

    VollyTlsServerCtx *tls_ctx = volly_tls_server_ctx_create(cert_path, key_path);
    if (!tls_ctx) return NULL;

    int actual_port = port;
    VollySocket listen_fd = volly_sock_listen(bind_addr ? bind_addr : "0.0.0.0", port, &actual_port);
    if (listen_fd == VOLLY_INVALID_SOCKET) {
        volly_tls_server_ctx_destroy(tls_ctx);
        return NULL;
    }

    VollyServer *srv = (VollyServer *)calloc(1, sizeof(VollyServer));
    if (!srv) {
        volly_sock_close(listen_fd);
        volly_tls_server_ctx_destroy(tls_ctx);
        return NULL;
    }
    if (hooks) srv->hooks = *hooks;
    srv->tls_ctx   = tls_ctx;
    srv->listen_fd = listen_fd;
    srv->port      = actual_port;
    volly_strlcpy(srv->bind_addr, (bind_addr && *bind_addr) ? bind_addr : "0.0.0.0", sizeof(srv->bind_addr));
    volly_net_local_ipv4(srv->local_ip, sizeof(srv->local_ip));
    if (auth_token && *auth_token) {
        volly_strlcpy(srv->auth_token, auth_token, sizeof(srv->auth_token));
    } else {
        volly_tls_generate_token(srv->auth_token);
    }

    volly_mutex_init(&srv->mu);
    volly_mutex_init(&srv->job_mu);
    atomic_store(&srv->stop_flag, false);

    if (!srv_thread_start(&srv->worker_thread, server_worker_main, srv) ||
        !srv_thread_start(&srv->io_thread, server_io_main, srv)) {
        volly_server_stop(srv);
        return NULL;
    }
    return srv;
}

void volly_server_set_token(VollyServer *srv, const char *new_token) {
    if (!srv || !new_token || !*new_token) return;
    volly_mutex_lock(&srv->mu);
    volly_strlcpy(srv->auth_token, new_token, sizeof(srv->auth_token));
    volly_mutex_unlock(&srv->mu);
}

void volly_server_get_status(const VollyServer *srv, VollyServerStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!srv) return;
    VollyServer *m = (VollyServer *)srv;
    volly_mutex_lock(&m->mu);
    out->running = !atomic_load(&srv->stop_flag);
    out->port    = srv->port;
    volly_strlcpy(out->bind_addr, srv->bind_addr, sizeof(out->bind_addr));
    volly_strlcpy(out->local_ip, srv->local_ip, sizeof(out->local_ip));
    volly_strlcpy(out->cert_fingerprint, volly_tls_server_ctx_fingerprint(srv->tls_ctx),
                  sizeof(out->cert_fingerprint));
    out->total_requests = srv->total_requests;
    volly_strlcpy(out->last_error, srv->last_error, sizeof(out->last_error));
    int connected = 0, active = 0;
    for (int i = 0; i < VOLLY_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].state == CLI_STATE_READY) {
            connected++;
            if (srv->clients[i].sess.active) active++;
        }
    }
    out->connected_clients = connected;
    out->active_sessions   = active;
    volly_mutex_unlock(&m->mu);
}

void volly_server_stop(VollyServer *srv) {
    if (!srv) return;
    atomic_store(&srv->stop_flag, true);
    srv_thread_join(&srv->io_thread);
    srv_thread_join(&srv->worker_thread);
    volly_sock_close(srv->listen_fd);
    volly_tls_server_ctx_destroy(srv->tls_ctx);
    volly_mutex_destroy(&srv->job_mu);
    volly_mutex_destroy(&srv->mu);
    free(srv);
}
