/* Pure C17 Multi-Client TLS 1.3 Binary WebSocket Server. */
#include "rosie_server.h"
#include "rosie_audio_dsp.h"
#include "rosie_base.h"
#include "rosie_codec.h"
#include "rosie_history.h"
#include "rosie_pq_session.h"
#include "rosie_pqc.h"
#include "rosie_privacy.h"
#include "rosie_prompt.h"
#include "rosie_tls.h"
#include "rosie_vwp.h"
#include "rosie_ws.h"
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
  #include "rosie_gemma_ctx.h"
#endif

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

#define ROSIE_SERVER_AUTH_DEADLINE_US  (10LL * 1000LL * 1000LL)
#define ROSIE_SERVER_MAX_PENDING_JOBS  32u

typedef struct {
    atomic_bool cancelled;
    atomic_int  refcount;
} JobCancelToken;

static JobCancelToken *cancel_tok_create(void) {
    JobCancelToken *t = (JobCancelToken *)calloc(1, sizeof(*t));
    if (!t) return NULL;
    atomic_store(&t->cancelled, false);
    atomic_store(&t->refcount, 1);
    return t;
}

static JobCancelToken *cancel_tok_ref(JobCancelToken *t) {
    if (t) atomic_fetch_add(&t->refcount, 1);
    return t;
}

static void cancel_tok_unref(JobCancelToken *t) {
    if (t && atomic_fetch_sub(&t->refcount, 1) == 1) {
        free(t);
    }
}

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
    RosieCleanupMode   cleanup_mode;
    bool               preview_enabled;
    bool               commands_enabled;
    bool               trailing_space;
    bool               trailing_send;
    bool               submit_armed;
    bool               is_edit;
    bool               desktop_mic;
    int                sample_rate;
    char               lang[16];
    char               app_profile[32];
    char               cursor_context[192];
    char              *edit_selection;
    char              *pause_buffer;
    RosieAudioDecoder *decoder;

    /* Per-session cached host config (loaded ONCE on START -> 0 disk I/O on AUDIO!) */
    RosieConfig        sess_cfg;
    bool               has_sess_cfg;

    /* Dynamic 16 kHz mono float PCM buffer (allocated only while dictating) */
    float             *pcm;
    size_t             pcm_len;
    size_t             pcm_cap;
    size_t             committed_samples;     /* samples completed by JOB_BG_CHUNK */
    size_t             bg_dispatched_samples; /* samples already queued to JOB_BG_CHUNK */
    char              *committed_text;        /* background-chunked text prefix */
    uint32_t           bg_owner_seq;          /* session_seq owning committed_text across STOP */
    atomic_bool        bg_inflight;

    /* Phrase-commit + LCP live expressive preview state (mirrors Linux preview_gemma4.c) */
    size_t             preview_phrase_start;
    size_t             preview_silence_samples;
    size_t             preview_last_speech_sample;
    size_t             preview_last_inferred_len;
    size_t             preview_last_inferred_speech;
    bool               preview_phrase_has_speech;
    float              adaptive_peak_db;
    float              adaptive_floor_db;
    VwpPreviewWord    *committed_words;
    size_t             committed_words_len;
    size_t             committed_words_cap;
    VwpPreviewWord    *active_words;
    size_t             active_words_len;
    size_t             active_words_cap;

    int64_t            last_preview_us;
    atomic_bool        cancel;
    JobCancelToken    *cancel_tok;
    atomic_bool        preview_inflight;
} RemoteSession;

typedef struct {
    bool                   in_use;
    uint64_t               conn_id;
    ClientConnState        state;
    RosieTlsConn          *tls;
    RosieWsServerHandshake ws_hs;
    RosieWsReader          ws_rx;
    RosieMutex             send_mu;
    char                   peer_ip[64];
    char                   device_name[64];
    char                   active_lang[16];
    int64_t                connected_us;
    RosiePqSession         pq;
    bool                   pq_active;
    uint32_t               pq_outer_seq;
    bool                   is_satellite;
    char                   sat_room[48];
    RemoteSession          sess;
} ServerClient;

/* Extensible Inference Job Queue (fast path: 1 GPU worker; future: N parallel workers) */
typedef enum {
    JOB_FINAL = 0,
    JOB_BG_CHUNK,
    JOB_PREVIEW,
    JOB_LLM_REQ,
    JOB_TTS_REQ,
    JOB_CHAT_REQ,
} ServerJobKind;

typedef struct ServerJob {
    ServerJobKind      kind;
    uint64_t           conn_id;
    uint32_t           session_seq;
    uint32_t           req_id;
    uint16_t           max_tokens;
    uint16_t           speed_x100;
    uint8_t            chat_op;
    RosieCleanupMode   cleanup_mode;
    bool               commands_enabled;
    bool               trailing_space;
    bool               trailing_send;
    bool               submit_armed;
    bool               is_paused;
    bool               is_edit;
    bool               desktop_mic;
    char               lang[16];
    char               voice[64];
    char               app_profile[32];
    char               cursor_context[192];
    char              *edit_selection;
    char              *pause_buffer;
    char              *committed_prefix;
    char              *llm_sys;
    char              *llm_user;
    uint8_t           *llm_img;
    uint32_t           llm_img_len;
    float             *pcm;
    size_t             pcm_len;
    size_t             chunk_end;      /* absolute sample index for JOB_BG_CHUNK */
    const char        *chunk_reason;   /* static literal from rosie_audio_chunker_check */
    bool               commit_phrase;
    float              peak_db_ref;
    float              floor_db_ref;
    JobCancelToken    *cancel_tok;
    struct ServerJob  *next;
} ServerJob;

struct RosieServer {
    RosieServerHooks   hooks;
    RosieTlsServerCtx *tls_ctx;
    RosieSocket        listen_fd;
    int                port;
    char               bind_addr[64];
    char               local_ip[64];

    RosieMutex         mu; /* protects auth_token, clients[] table, status counters */
    char               auth_token[128];
    uint64_t           next_conn_id;
    uint64_t           total_requests;
    char               last_error[128];
    ServerClient       clients[ROSIE_SERVER_MAX_CLIENTS];

    /* Extensible job queue */
    RosieMutex         job_mu;
    ServerJob         *job_head;
    ServerJob         *job_tail;
    size_t             job_count;

    atomic_bool        stop_flag;
    SrvThread          io_thread;
    SrvThread          worker_thread;
};

/* ---------- Session & Job helpers ---------- */

static void preview_words_clear(VwpPreviewWord **arr, size_t *len, size_t *cap) {
    if (!arr || !*arr) {
        if (len) *len = 0;
        if (cap) *cap = 0;
        return;
    }
    for (size_t i = 0; i < *len; i++) free((*arr)[i].text);
    free(*arr);
    *arr = NULL;
    if (len) *len = 0;
    if (cap) *cap = 0;
}

static bool preview_words_push(VwpPreviewWord **arr, size_t *len, size_t *cap, const char *text, uint8_t loudness) {
    if (*len == *cap) {
        size_t ncap = (*cap) ? (*cap * 2u) : 16u;
        VwpPreviewWord *nw = (VwpPreviewWord *)realloc(*arr, ncap * sizeof(*nw));
        if (!nw) return false;
        *arr = nw;
        *cap = ncap;
    }
    (*arr)[*len].text     = rosie_strdup(text ? text : "");
    (*arr)[*len].loudness = loudness;
    (*len)++;
    return true;
}

static void session_reset_audio(RemoteSession *s) {
    if (!s) return;
    free(s->pcm);             s->pcm = NULL;
    s->pcm_len = 0;
    s->pcm_cap = 0;
    s->bg_dispatched_samples = 0;
    s->desktop_mic           = false;
    s->cursor_context[0]     = '\0';
    s->preview_phrase_start         = 0;
    s->preview_silence_samples      = 0;
    s->preview_last_speech_sample   = 0;
    s->preview_last_inferred_len    = 0;
    s->preview_last_inferred_speech = 0;
    s->preview_phrase_has_speech    = false;
    s->adaptive_peak_db             = -18.0f;
    s->adaptive_floor_db            = -52.0f;
    preview_words_clear(&s->committed_words, &s->committed_words_len, &s->committed_words_cap);
    preview_words_clear(&s->active_words, &s->active_words_len, &s->active_words_cap);
    if (s->has_sess_cfg) {
        rosie_config_clear(&s->sess_cfg);
        s->has_sess_cfg = false;
    }
    free(s->edit_selection);  s->edit_selection = NULL;
    if (s->decoder) {
        rosie_audio_dec_destroy(s->decoder);
        s->decoder = NULL;
    }
    s->active = false;
    atomic_store(&s->preview_inflight, false);
}

static void session_clear_all(RemoteSession *s) {
    session_reset_audio(s);
    s->committed_samples = 0;
    s->bg_owner_seq      = 0;
    free(s->committed_text);
    s->committed_text    = NULL;
    atomic_store(&s->bg_inflight, false);
    free(s->pause_buffer);
    s->pause_buffer = NULL;
    if (s->cancel_tok) {
        atomic_store(&s->cancel_tok->cancelled, true);
        cancel_tok_unref(s->cancel_tok);
        s->cancel_tok = NULL;
    }
}

static void job_free(ServerJob *j) {
    if (!j) return;
    free(j->edit_selection);
    free(j->pause_buffer);
    free(j->committed_prefix);
    free(j->llm_sys);
    free(j->llm_user);
    free(j->llm_img);
    free(j->pcm);
    cancel_tok_unref(j->cancel_tok);
    free(j);
}

/* Caller MUST hold cli->send_mu. */
static bool client_send_vwp_locked(ServerClient *cli, const VwpBuf *frame, bool allow_pq_wrap) {
    if (!cli || !cli->tls || !frame || frame->len == 0) return false;
    if (allow_pq_wrap && cli->pq_active) {
        VwpBuf wrapped;
        vwp_buf_init(&wrapped, frame->len + 64u);
        uint32_t oseq = ++cli->pq_outer_seq;
        bool ok = rosie_pq_session_wrap_frame(&cli->pq, oseq, frame->data, frame->len, &wrapped) &&
                  rosie_ws_send_frame(cli->tls, ROSIE_WS_OP_BINARY, false,
                                      wrapped.data, wrapped.len, 2500);
        vwp_buf_clear(&wrapped);
        return ok;
    }
    return rosie_ws_send_frame(cli->tls, ROSIE_WS_OP_BINARY, false, frame->data, frame->len, 2500);
}

static bool client_send_vwp(RosieServer *srv, uint64_t conn_id, const VwpBuf *frame) {
    if (!srv || !frame || frame->len == 0) return false;
    rosie_mutex_lock(&srv->mu);
    ServerClient *cli = NULL;
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].conn_id == conn_id && srv->clients[i].tls) {
            cli = &srv->clients[i];
            break;
        }
    }
    if (!cli) {
        rosie_mutex_unlock(&srv->mu);
        return false;
    }
    rosie_mutex_lock(&cli->send_mu);
    bool ok = client_send_vwp_locked(cli, frame, true);
    rosie_mutex_unlock(&cli->send_mu);
    rosie_mutex_unlock(&srv->mu);
    return ok;
}

static void client_send_vwp_direct(ServerClient *cli, const VwpBuf *frame) {
    if (!cli || !frame || frame->len == 0) return;
    rosie_mutex_lock(&cli->send_mu);
    (void)client_send_vwp_locked(cli, frame, true);
    rosie_mutex_unlock(&cli->send_mu);
}

static void client_send_vwp_raw_direct(ServerClient *cli, const VwpBuf *frame) {
    if (!cli || !frame || frame->len == 0) return;
    rosie_mutex_lock(&cli->send_mu);
    (void)client_send_vwp_locked(cli, frame, false);
    rosie_mutex_unlock(&cli->send_mu);
}

static bool job_enqueue(RosieServer *srv, ServerJob *j) {
    if (!srv || !j) return false;
    rosie_mutex_lock(&srv->job_mu);
    if (srv->job_count >= ROSIE_SERVER_MAX_PENDING_JOBS) {
        rosie_mutex_unlock(&srv->job_mu);
        return false;
    }
    if (j->kind != JOB_PREVIEW) {
        /* Priority: FINAL & BG_CHUNK stay in strict FIFO order ahead of any queued PREVIEW jobs! */
        if (!srv->job_head || srv->job_head->kind == JOB_PREVIEW) {
            j->next = srv->job_head;
            srv->job_head = j;
            if (!srv->job_tail) srv->job_tail = j;
        } else {
            ServerJob *cur = srv->job_head;
            while (cur->next && cur->next->kind != JOB_PREVIEW) cur = cur->next;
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
    srv->job_count++;
    rosie_mutex_unlock(&srv->job_mu);
    return true;
}

static ServerJob *job_dequeue(RosieServer *srv) {
    rosie_mutex_lock(&srv->job_mu);
    ServerJob *j = srv->job_head;
    if (j) {
        srv->job_head = j->next;
        if (!srv->job_head) srv->job_tail = NULL;
        j->next = NULL;
        if (srv->job_count > 0u) srv->job_count--;
    }
    rosie_mutex_unlock(&srv->job_mu);
    return j;
}

static void fetch_host_config(RosieServer *srv, RosieConfig *out_cfg) {
    memset(out_cfg, 0, sizeof(*out_cfg));
    if (srv->hooks.get_config) {
        srv->hooks.get_config(out_cfg, srv->hooks.userdata);
    } else {
        rosie_config_load(out_cfg, NULL, NULL, NULL);
    }
}

/* ---------- Worker Thread: Executes Live Preview & Final Pipeline Jobs ---------- */

typedef struct {
    RosieServer *srv;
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

static void normalize_alnum_key(const char *s, char *out, size_t cap) {
    if (!out || cap == 0) return;
    size_t j = 0;
    if (s) {
        for (const unsigned char *p = (const unsigned char *)s; *p && j + 1 < cap; p++) {
            if (*p >= 'A' && *p <= 'Z') {
                out[j++] = (char)(*p + ('a' - 'A'));
            } else if ((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p >= 0x80u) {
                out[j++] = (char)*p;
            }
        }
    }
    out[j] = '\0';
}

static size_t count_utf8_codepoints(const char *s) {
    size_t n = 0;
    if (!s) return 1;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if ((*p & 0xC0u) != 0x80u) n++;
    }
    return n > 0 ? n : 1;
}

static void pcm_chunk_rms_peak(const float *pcm, size_t n, float *rms_out, float *peak_out) {
    double sum_sq = 0.0;
    float  peak   = 0.0f;
    for (size_t i = 0; i < n; i++) {
        float a = fabsf(pcm[i]);
        if (a > peak) peak = a;
        sum_sq += (double)pcm[i] * (double)pcm[i];
    }
    if (peak_out) *peak_out = peak;
    if (rms_out)  *rms_out  = (n > 0) ? (float)sqrt(sum_sq / (double)n) : 0.0f;
}

static void find_phrase_speech_span(const float *pcm, size_t n, size_t *sp0_out, size_t *sp1_out) {
    float gr = 0.0f, gp = 0.0f;
    pcm_chunk_rms_peak(pcm, n, &gr, &gp);
    float thresh = gr * 0.35f;
    if (thresh < 0.002f) thresh = 0.002f;
    const size_t frame = 800u; /* 50 ms @ 16 kHz */
    size_t first = n, last = 0;
    for (size_t pos = 0; pos + frame <= n; pos += frame) {
        float r = 0.0f, p = 0.0f;
        pcm_chunk_rms_peak(pcm + pos, frame, &r, &p);
        if (r >= thresh || p >= thresh * 2.5f) {
            if (first == n) first = pos;
            last = pos + frame;
        }
    }
    if (first >= last) {
        *sp0_out = 0;
        *sp1_out = n;
    } else {
        *sp0_out = first;
        *sp1_out = last;
    }
}

static uint8_t measure_word_loudness_u8(const float *pcm, size_t n, float floor_db, float peak_db) {
    if (!pcm || n == 0) return 96u;
    float rms = 0.0f, pk = 0.0f;
    pcm_chunk_rms_peak(pcm, n, &rms, &pk);
    double rms_db = (rms > 1e-6f) ? (20.0 * log10((double)rms)) : -90.0;
    double pk_db  = (pk  > 1e-6f) ? (20.0 * log10((double)pk))  : -90.0;
    double eff_db = rms_db * 0.45 + pk_db * 0.55;

    /* Auto-calibrated dynamic range (works equally well on loud desktop mics & quiet phone AGC!) */
    double ceil_db = (double)peak_db;
    if (ceil_db < -28.0) ceil_db = -28.0;
    double gate_db = (double)floor_db + 4.0;
    if (gate_db > ceil_db - 14.0) gate_db = ceil_db - 14.0;
    double span = ceil_db - gate_db;
    if (span < 14.0) span = 14.0;

    double norm = ROSIE_CLAMP((eff_db - gate_db) / span, 0.0, 1.0);
    double shaped = pow(norm, 0.78);
    return (uint8_t)ROSIE_CLAMP((int)lrint(shaped * 255.0), 0, 255);
}

static void apply_and_send_expressive_preview(
    RosieServer   *srv,
    const ServerJob *j,
    const char    *text
) {
    if (!text || !*text) return;

    /* 1. Tokenize fresh phrase into whitespace-delimited words (keeping live punctuation!) */
    char **toks = NULL;
    size_t tok_cap = 0, tok_cnt = 0;
    const char *p = text;
    while (*p) {
        while (*p && isspace((unsigned char)*p)) p++;
        if (!*p) break;
        const char *s = p;
        while (*p && !isspace((unsigned char)*p)) p++;
        if (tok_cnt == tok_cap) {
            size_t ncap = tok_cap ? tok_cap * 2u : 32u;
            char **nt = (char **)realloc(toks, ncap * sizeof(*nt));
            if (!nt) break;
            toks = nt;
            tok_cap = ncap;
        }
        toks[tok_cnt++] = rosie_strndup(s, (size_t)(p - s));
        if (tok_cnt >= 128) break;
    }
    if (tok_cnt == 0) {
        free(toks);
        return;
    }

    /* 2. Compute per-word expressive loudness over the phrase's active speech span */
    size_t sp0 = 0, sp1 = j->pcm_len;
    if (j->pcm && j->pcm_len > 0) {
        find_phrase_speech_span(j->pcm, j->pcm_len, &sp0, &sp1);
    }
    size_t sp_len = (sp1 > sp0) ? (sp1 - sp0) : 1u;
    size_t total_chars = 0;
    for (size_t i = 0; i < tok_cnt; i++) total_chars += count_utf8_codepoints(toks[i]);

    uint8_t *loud = (uint8_t *)calloc(tok_cnt, sizeof(uint8_t));
    if (loud) {
        size_t cursor = 0;
        for (size_t i = 0; i < tok_cnt; i++) {
            size_t wch = count_utf8_codepoints(toks[i]);
            if (j->pcm && j->pcm_len > 0) {
                size_t s0 = sp0 + (sp_len * cursor) / total_chars;
                size_t s1 = sp0 + (sp_len * (cursor + wch)) / total_chars;
                if (s1 <= s0 + 160u) s1 = (s0 + 800u < sp1) ? (s0 + 800u) : sp1;
                if (s1 > j->pcm_len) s1 = j->pcm_len;
                size_t wlen = (s1 > s0) ? (s1 - s0) : 0u;
                loud[i] = measure_word_loudness_u8(j->pcm + s0, wlen, j->floor_db_ref, j->peak_db_ref);
            } else {
                loud[i] = 110u;
            }
            cursor += wch;
        }
    }

    /* 3. Under srv->mu, merge via strict LCP into session's active/committed word lists
     *    so already-spoken words NEVER jump, rewrite, or flicker in size!
     */
    VwpPreviewWord *send_words = NULL;
    size_t          send_count = 0;
    uint16_t        send_committed = 0;
    bool            session_valid = false;

    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        ServerClient *c = &srv->clients[i];
        if (!c->in_use || c->conn_id != j->conn_id) continue;
        if (!c->sess.active || c->sess.session_seq != j->session_seq) break;
        session_valid = true;

        RemoteSession *s = &c->sess;
        size_t lcp = 0;
        size_t lim = (s->active_words_len < tok_cnt) ? s->active_words_len : tok_cnt;
        while (lcp < lim) {
            char k1[64], k2[64];
            normalize_alnum_key(s->active_words[lcp].text, k1, sizeof(k1));
            normalize_alnum_key(toks[lcp], k2, sizeof(k2));
            if (strcmp(k1, k2) != 0) break;
            /* Allow punctuation/casing refinements without resetting word loudness! */
            if (strcmp(s->active_words[lcp].text, toks[lcp]) != 0) {
                free(s->active_words[lcp].text);
                s->active_words[lcp].text = rosie_strdup(toks[lcp]);
            }
            lcp++;
        }

        /* Replace unstable suffix only */
        for (size_t k = lcp; k < s->active_words_len; k++) free(s->active_words[k].text);
        s->active_words_len = lcp;
        for (size_t k = lcp; k < tok_cnt; k++) {
            preview_words_push(&s->active_words, &s->active_words_len, &s->active_words_cap,
                               toks[k], loud ? loud[k] : 110u);
        }

        /* Commit completed phrase on breath pause or 6s phrase cap */
        if (j->commit_phrase && s->active_words_len > 0) {
            for (size_t k = 0; k < s->active_words_len; k++) {
                preview_words_push(&s->committed_words, &s->committed_words_len, &s->committed_words_cap,
                                   s->active_words[k].text, s->active_words[k].loudness);
            }
            /* Cap committed ring at last 48 words for bounded memory */
            if (s->committed_words_len > 48u) {
                size_t drop = s->committed_words_len - 48u;
                for (size_t k = 0; k < drop; k++) free(s->committed_words[k].text);
                memmove(s->committed_words, s->committed_words + drop,
                        (s->committed_words_len - drop) * sizeof(VwpPreviewWord));
                s->committed_words_len -= drop;
            }
            for (size_t k = 0; k < s->active_words_len; k++) free(s->active_words[k].text);
            s->active_words_len = 0;
        }

        /* Snapshot last <= 24 words to send over the wire */
        size_t total = s->committed_words_len + s->active_words_len;
        size_t start = (total > 24u) ? (total - 24u) : 0u;
        send_count = total - start;
        if (send_count > 0) {
            send_words = (VwpPreviewWord *)calloc(send_count, sizeof(VwpPreviewWord));
            if (send_words) {
                for (size_t idx = start; idx < total; idx++) {
                    const VwpPreviewWord *src = (idx < s->committed_words_len)
                        ? &s->committed_words[idx]
                        : &s->active_words[idx - s->committed_words_len];
                    send_words[idx - start].text     = rosie_strdup(src->text);
                    send_words[idx - start].loudness = src->loudness;
                }
                send_committed = (s->committed_words_len > start)
                    ? (uint16_t)(s->committed_words_len - start)
                    : 0u;
            } else {
                send_count = 0;
            }
        }
        break;
    }
    rosie_mutex_unlock(&srv->mu);

    if (session_valid && send_words && send_count > 0) {
        VwpBuf buf;
        vwp_buf_init(&buf, 256);
        if (vwp_encode_preview(&buf, j->session_seq, send_committed, send_words, (uint16_t)send_count)) {
            client_send_vwp(srv, j->conn_id, &buf);
        }
        vwp_buf_clear(&buf);
    }

    if (send_words) {
        for (size_t i = 0; i < send_count; i++) free(send_words[i].text);
        free(send_words);
    }
    free(loud);
    for (size_t i = 0; i < tok_cnt; i++) free(toks[i]);
    free(toks);
}

static char *run_transcribe(
    RosieServer          *srv,
    const RosieConfig    *cfg,
    const float          *pcm,
    size_t                pcm_len,
    const char           *lang,
    const char           *app_profile,
    const char           *prev_context,
    bool                  is_edit,
    int                   max_tokens,
    const atomic_bool    *cancel,
    RosiePipelineStreamCb on_partial,
    void                 *partial_ud
) {
    if (srv->hooks.transcribe_audio) {
        return srv->hooks.transcribe_audio(
            cfg, pcm, pcm_len, lang, app_profile, is_edit, max_tokens,
            cancel, on_partial, partial_ud, srv->hooks.userdata
        );
    }
    return rosie_pipeline_transcribe_audio_ex(
        cfg, pcm, pcm_len, lang, app_profile, prev_context, is_edit, max_tokens,
        cancel, on_partial, partial_ud, NULL, NULL
    );
}

static bool cursor_needs_leading_space(const char *cursor_ctx, const char *paste_text) {
    if (!cursor_ctx || !*cursor_ctx || !paste_text || !*paste_text) return false;
    size_t clen = strlen(cursor_ctx);
    unsigned char last = (unsigned char)cursor_ctx[clen - 1];
    if (last == ' ' || last == '\t' || last == '\n' || last == '\r' ||
        last == '(' || last == '[' || last == '{' || last == '/' || last == '\'') {
        return false;
    }
    unsigned char first = (unsigned char)paste_text[0];
    if (first == ' ' || first == '\t' || first == '\n' ||
        first == '.' || first == ',' || first == '?' || first == '!' ||
        first == ';' || first == ':' || first == ')' || first == ']' || first == '}') {
        return false;
    }
    return true;
}

static void execute_job(RosieServer *srv, ServerJob *j) {
    RosieConfig cfg;
    fetch_host_config(srv, &cfg);

    /* Client overrides per-session while sharing server's [vocabulary], [snippets], [history]! */
    cfg.cleanup_mode           = j->cleanup_mode;
    cfg.commands_enabled       = j->commands_enabled;
    cfg.asr_trailing_space     = j->trailing_space;
    cfg.commands_trailing_send = j->trailing_send;

    if (j->kind == JOB_LLM_REQ) {
        VwpBuf frame;
        vwp_buf_init(&frame, 1024);
        char *reply = (char *)calloc(1u, 4096u);
        bool ok = false;
        if (reply) {
            if (srv->hooks.llm_generate) {
                ok = srv->hooks.llm_generate(
                    j->llm_sys ? j->llm_sys : "",
                    j->llm_user ? j->llm_user : "",
                    j->llm_img, j->llm_img_len,
                    j->max_tokens ? j->max_tokens : 256u,
                    reply, 4096u, srv->hooks.userdata
                );
            } else {
                const RosiePipelineLlmOps *ops = srv->hooks.llm_ops ? srv->hooks.llm_ops
                                                                    : rosie_pipeline_gemma_llm_ops();
                if (ops && ops->cleanup) {
                    char *r = ops->cleanup(&cfg, j->llm_sys ? j->llm_sys : "",
                                           j->llm_user ? j->llm_user : "", NULL, NULL);
                    if (r) {
                        rosie_strlcpy(reply, r, 4096u);
                        free(r);
                        ok = true;
                    }
                }
            }
        }
        if (vwp_encode_llm_resp(&frame, j->session_seq, j->req_id, ok, reply ? reply : "")) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        free(reply);
        vwp_buf_clear(&frame);
        rosie_mutex_lock(&srv->mu);
        srv->total_requests++;
        rosie_mutex_unlock(&srv->mu);
        rosie_config_clear(&cfg);
        return;
    }

    if (j->kind == JOB_TTS_REQ) {
        VwpBuf frame;
        vwp_buf_init(&frame, 4096);
        int16_t *pcm16 = NULL;
        size_t   nsamp = 0;
        uint32_t sr    = 24000u;
        bool     ok    = false;
        if (srv->hooks.tts_synthesize && j->llm_user && j->llm_user[0]) {
            double spd = (j->speed_x100 > 0u) ? ((double)j->speed_x100 / 100.0) : 1.0;
            ok = srv->hooks.tts_synthesize(
                j->llm_user, j->lang, j->voice, spd, &pcm16, &nsamp, &sr, srv->hooks.userdata
            );
        }
        /* Clamp audio bytes safely under VWP_MAX_FRAME_BYTES */
        size_t abytes = (ok && pcm16 && nsamp > 0u) ? (nsamp * sizeof(int16_t)) : 0u;
        if (abytes > VWP_MAX_FRAME_BYTES - 128u) {
            abytes = (VWP_MAX_FRAME_BYTES - 128u) & ~(size_t)1u;
        }
        VwpTtsAudioMsg am;
        memset(&am, 0, sizeof(am));
        am.req_id      = j->req_id;
        am.ok          = ok && abytes > 0u;
        am.codec       = (uint8_t)VWP_CODEC_PCM16;
        am.sample_rate = sr;
        am.audio_bytes = (uint8_t *)pcm16;
        am.audio_len   = (uint32_t)abytes;
        if (vwp_encode_tts_audio(&frame, j->session_seq, &am)) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        free(pcm16);
        vwp_buf_clear(&frame);
        rosie_mutex_lock(&srv->mu);
        srv->total_requests++;
        rosie_mutex_unlock(&srv->mu);
        rosie_config_clear(&cfg);
        return;
    }

    if (j->kind == JOB_CHAT_REQ) {
        VwpBuf frame;
        vwp_buf_init(&frame, 1024);
        RosieChatReply rep;
        memset(&rep, 0, sizeof(rep));
        bool ok = srv->hooks.chat_op &&
                  srv->hooks.chat_op((VwpChatOp)j->chat_op, j->lang,
                                     j->llm_user ? j->llm_user : "", &rep, srv->hooks.userdata);
        VwpChatRespMsg resp;
        memset(&resp, 0, sizeof(resp));
        resp.req_id      = j->req_id;
        resp.ok          = ok;
        resp.end_chat    = rep.end_chat;
        resp.look_cursor = rep.look_cursor;
        resp.say         = rep.say;
        rosie_strlcpy(resp.task, rep.task, sizeof(resp.task));
        rosie_strlcpy(resp.steer, rep.steer, sizeof(resp.steer));
        if (vwp_encode_chat_resp(&frame, j->session_seq, &resp)) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        vwp_buf_clear(&frame);
        rosie_mutex_lock(&srv->mu);
        srv->total_requests++;
        rosie_mutex_unlock(&srv->mu);
        rosie_config_clear(&cfg);
        return;
    }

    if (j->kind == JOB_PREVIEW) {
        /* Skip stale preview immediately if session already stopped or cancelled */
        bool still_active = false;
        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (c->in_use && c->conn_id == j->conn_id &&
                c->sess.active && c->sess.session_seq == j->session_seq) {
                still_active = true;
                break;
            }
        }
        rosie_mutex_unlock(&srv->mu);

        atomic_bool fallback_cancel = false;
        const atomic_bool *cancel_ptr = j->cancel_tok ? &j->cancel_tok->cancelled : &fallback_cancel;
        if (still_active && !atomic_load(cancel_ptr)) {
            double ms = 0.0;
            char *raw = srv->hooks.transcribe_audio
                ? run_transcribe(srv, &cfg, j->pcm, j->pcm_len, j->lang, j->app_profile, NULL, j->is_edit,
                                 72, cancel_ptr, NULL, NULL)
                : rosie_pipeline_transcribe_preview(&cfg, j->pcm, j->pcm_len, j->lang, cancel_ptr, &ms);
            if (raw && *raw && !atomic_load(cancel_ptr)) {
                apply_and_send_expressive_preview(srv, j, raw);
                if (!srv->hooks.transcribe_audio) {
                    fprintf(stderr, "rosie: net preview done in %.0f ms (phrase=%.1fs, commit=%d, peak=%.1fdB)\n",
                            ms, (double)j->pcm_len / 16000.0, j->commit_phrase ? 1 : 0, (double)j->peak_db_ref);
                    fflush(stderr);
                }
            }
            free(raw);
        }

        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            if (srv->clients[i].in_use && srv->clients[i].conn_id == j->conn_id) {
                atomic_store(&srv->clients[i].sess.preview_inflight, false);
                break;
            }
        }
        rosie_mutex_unlock(&srv->mu);
        rosie_config_clear(&cfg);
        return;
    }

    if (j->kind == JOB_BG_CHUNK) {
        /* Background pause-chunk transcription: runs silently while user keeps speaking so
         * STOP only transcribes the short tail (~120 ms instead of 800 ms!).
         */
        int64_t bg_t0 = rosie_time_monotonic_us();
        if (cfg.audio_noise_gate_db > -44.0) cfg.audio_noise_gate_db = -44.0;

        char prev_ctx[192] = "";
        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (c->in_use && c->conn_id == j->conn_id && c->sess.bg_owner_seq == j->session_seq) {
                if (c->sess.committed_text && *c->sess.committed_text) {
                    size_t clen = strlen(c->sess.committed_text);
                    const char *tail = (clen > 160u) ? (c->sess.committed_text + clen - 160u) : c->sess.committed_text;
                    rosie_strlcpy(prev_ctx, tail, sizeof(prev_ctx));
                } else if (j->cursor_context[0]) {
                    rosie_strlcpy(prev_ctx, j->cursor_context, sizeof(prev_ctx));
                }
                break;
            }
        }
        rosie_mutex_unlock(&srv->mu);

        atomic_bool fallback_cancel = false;
        const atomic_bool *cancel_ptr = j->cancel_tok ? &j->cancel_tok->cancelled : &fallback_cancel;
        char *chunk_raw = NULL;
        char *chunk_clean = NULL;
        double polish_ms = 0.0;
        if (!atomic_load(cancel_ptr) && j->pcm && j->pcm_len > 0 &&
            rosie_pipeline_has_speech(j->pcm, j->pcm_len, 16000, &cfg)) {
            chunk_raw = run_transcribe(
                srv, &cfg, j->pcm, j->pcm_len, j->lang, j->app_profile,
                prev_ctx[0] ? prev_ctx : NULL, false, 384, cancel_ptr, NULL, NULL
            );
            if (chunk_raw && *chunk_raw && !atomic_load(cancel_ptr)) {
                int64_t pt0 = rosie_time_monotonic_us();
                const RosiePipelineLlmOps *llm_ops = srv->hooks.llm_ops ? srv->hooks.llm_ops
                                                                        : rosie_pipeline_gemma_llm_ops();
                chunk_clean = rosie_pipeline_polish_chunk(&cfg, chunk_raw, j->app_profile, llm_ops, NULL, NULL, NULL);
                polish_ms = (double)(rosie_time_monotonic_us() - pt0) / 1000.0;
            }
            free(chunk_raw);
        }

        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (c->in_use && c->conn_id == j->conn_id) {
                if (c->sess.bg_owner_seq == j->session_seq) {
                    if (chunk_clean && *chunk_clean) {
                        char *joined = (c->sess.committed_text && *c->sess.committed_text)
                            ? rosie_join_transcript_chunks(c->sess.committed_text, chunk_clean)
                            : rosie_strdup(chunk_clean);
                        if (joined) {
                            free(c->sess.committed_text);
                            c->sess.committed_text = joined;
                        }
                    }
                    if (j->chunk_end > c->sess.committed_samples) {
                        c->sess.committed_samples = j->chunk_end;
                    }
                }
                atomic_store(&c->sess.bg_inflight, false);
                break;
            }
        }
        rosie_mutex_unlock(&srv->mu);

        if (!srv->hooks.transcribe_audio) {
            double bg_ms = (double)(rosie_time_monotonic_us() - bg_t0) / 1000.0;
            fprintf(stderr, "rosie: net bg chunk [%s] done in %.0f ms (polish=%.0f ms, chunk=%.1fs, committed=%.1fs)\n",
                    j->chunk_reason ? j->chunk_reason : "pause",
                    bg_ms, polish_ms, (double)j->pcm_len / 16000.0, (double)j->chunk_end / 16000.0);
            fflush(stderr);
        }
        free(chunk_clean);
        rosie_config_clear(&cfg);
        return;
    }

    /* JOB_FINAL */
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
    rosie_gemma_set_preempt_preview(false);
#endif
    int64_t final_t0 = rosie_time_monotonic_us();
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
        rosie_config_clear(&cfg);
        return;
    }

    atomic_bool fallback_cancel = false;
    const atomic_bool *cancel_ptr = j->cancel_tok ? &j->cancel_tok->cancelled : &fallback_cancel;
    if (atomic_load(cancel_ptr)) {
        vwp_buf_clear(&frame);
        rosie_config_clear(&cfg);
        return;
    }

    /* Harvest any completed background-chunked prefix & committed_samples from this session */
    size_t committed_off = 0;
    char *bg_prefix = j->committed_prefix;
    j->committed_prefix = NULL;
    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        ServerClient *c = &srv->clients[i];
        if (c->in_use && c->conn_id == j->conn_id && c->sess.bg_owner_seq == j->session_seq) {
            committed_off = c->sess.committed_samples;
            if (c->sess.committed_text) {
                free(bg_prefix);
                bg_prefix = c->sess.committed_text;
                c->sess.committed_text = NULL;
            }
            c->sess.committed_samples = 0;
            c->sess.bg_owner_seq      = 0;
            break;
        }
    }
    rosie_mutex_unlock(&srv->mu);

    if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_TRANSCRIBING, 0, "Transcribing")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    /* Phone mics often run quieter than desktop mics: widen noise gate floor to -44 dB for remote audio */
    if (cfg.audio_noise_gate_db > -44.0) cfg.audio_noise_gate_db = -44.0;

    StreamDeltaCtx dctx = { .srv = srv, .conn_id = j->conn_id, .session_seq = j->session_seq };
    char *raw = NULL;
    float final_rms = 0.0f, final_pk = 0.0f;
    if (committed_off > j->pcm_len) committed_off = j->pcm_len;
    const float *tail_pcm = (j->pcm && j->pcm_len > committed_off) ? (j->pcm + committed_off) : NULL;
    size_t       tail_len = (j->pcm && j->pcm_len > committed_off) ? (j->pcm_len - committed_off) : 0u;

    /* Pick best context cue: recent bg_prefix tail, else cursor_context before caret! */
    const char *prev_ctx = NULL;
    if (bg_prefix && *bg_prefix) {
        size_t blen = strlen(bg_prefix);
        prev_ctx = (blen > 160u) ? (bg_prefix + blen - 160u) : bg_prefix;
    } else if (j->cursor_context[0]) {
        prev_ctx = j->cursor_context;
    }

    if (tail_pcm && tail_len > 0 && !atomic_load(cancel_ptr)) {
        pcm_chunk_rms_peak(tail_pcm, tail_len, &final_rms, &final_pk);
        if (rosie_pipeline_has_speech(tail_pcm, tail_len, 16000, &cfg)) {
            raw = run_transcribe(
                srv, &cfg, tail_pcm, tail_len, j->lang, j->app_profile, prev_ctx, j->is_edit,
                512, cancel_ptr, on_pipeline_delta, &dctx
            );
        }
    }

    if (atomic_load(cancel_ptr)) {
        free(raw);
        free(bg_prefix);
        vwp_buf_clear(&frame);
        rosie_config_clear(&cfg);
        return;
    }

    const RosiePipelineLlmOps *llm = srv->hooks.llm_ops ? srv->hooks.llm_ops
                                                        : rosie_pipeline_gemma_llm_ops();
    bool has_bg_prefix = (bg_prefix != NULL && *bg_prefix != '\0');
    bool tail_send = false;

    /* If background chunks already ran, they were already polished! Polish ONLY the final short tail. */
    if (has_bg_prefix && raw && *raw && !j->is_edit) {
        if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_POLISHING, 0, "Polishing")) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        char *tp = rosie_pipeline_polish_chunk(&cfg, raw, j->app_profile, llm, on_pipeline_delta, &dctx, &tail_send);
        free(raw);
        raw = tp;
    }

    /* Join any background-chunked prefix with the final tail via smart seam joiner */
    char *combined_raw = NULL;
    if (has_bg_prefix && raw && *raw) {
        combined_raw = rosie_join_transcript_chunks(bg_prefix, raw);
        free(raw);
    } else if (has_bg_prefix) {
        combined_raw = rosie_strdup(bg_prefix);
        free(raw);
    } else {
        combined_raw = raw;
    }
    free(bg_prefix);

    if (!has_bg_prefix && vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_POLISHING, 0, "Polishing")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    RosiePipelineInput pin = {
        .cfg              = &cfg,
        .raw_transcript   = combined_raw,
        .pause_buffer     = j->pause_buffer,
        .edit_selection   = j->is_edit ? j->edit_selection : NULL,
        .app_profile      = j->app_profile,
        .active_lang      = j->lang,
        .is_paused        = j->is_paused,
        .submit_armed     = j->submit_armed || tail_send,
        .skip_llm_cleanup = has_bg_prefix && !j->is_edit,
        .llm              = llm,
        .on_partial       = on_pipeline_delta,
        .userdata         = &dctx,
    };
    RosiePipelineResult pres;
    rosie_pipeline_process_transcript(&pin, &pres);
    free(combined_raw);

    /* Persist pause buffer back to client session if paused */
    if (pres.action == ROSIE_PIPE_BUFFERED && pres.new_pause_buffer) {
        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            if (srv->clients[i].in_use && srv->clients[i].conn_id == j->conn_id) {
                free(srv->clients[i].sess.pause_buffer);
                srv->clients[i].sess.pause_buffer = rosie_strdup(pres.new_pause_buffer);
                break;
            }
        }
        rosie_mutex_unlock(&srv->mu);
    }

    /* Update host shared language if spoken language switch occurred */
    if (pres.action == ROSIE_PIPE_LANG_SWITCH && pres.next_lang[0]) {
        if (srv->hooks.set_active_lang) {
            srv->hooks.set_active_lang(pres.next_lang, srv->hooks.userdata);
        }
    }

    /* Record delivered dictation in shared server [history] */
    if (pres.action == ROSIE_PIPE_DELIVER && pres.final_text && *pres.final_text &&
        srv->hooks.get_history_paths) {
        char ram_path[512] = "", disk_path[512] = "";
        srv->hooks.get_history_paths(ram_path, sizeof(ram_path), disk_path, sizeof(disk_path),
                                     srv->hooks.userdata);
        if (ram_path[0]) {
            rosie_history_append(ram_path, disk_path[0] ? disk_path : NULL, &cfg,
                                 pres.final_text, pres.history_tag[0] ? pres.history_tag : j->app_profile);
        }
    }

    /* Smart cursor-seam leading space: eliminates "guess.Hi." when cursor sits right after text! */
    char *smart_paste = NULL;
    const char *deliver_paste = pres.paste_text;
    if (!j->desktop_mic && pres.action == ROSIE_PIPE_DELIVER && deliver_paste &&
        cursor_needs_leading_space(j->cursor_context, deliver_paste)) {
        smart_paste = rosie_asprintf(" %s", deliver_paste);
        if (smart_paste) deliver_paste = smart_paste;
    }

    /* Wireless Lapel Mic mode: type directly into the desktop's active window! */
    bool delivered_desktop = false;
    if (j->desktop_mic && srv->hooks.deliver_to_desktop) {
        if (pres.action == ROSIE_PIPE_DELIVER && deliver_paste && *deliver_paste) {
            srv->hooks.deliver_to_desktop(deliver_paste, pres.auto_submit, srv->hooks.userdata);
            delivered_desktop = true;
        } else if (pres.action == ROSIE_PIPE_SEND_ONLY) {
            srv->hooks.deliver_to_desktop("", true, srv->hooks.userdata);
            delivered_desktop = true;
        }
    }

    VwpFinalMsg fm;
    memset(&fm, 0, sizeof(fm));
    fm.action            = (uint8_t)pres.action;
    fm.auto_submit       = pres.auto_submit;
    fm.desktop_delivered = delivered_desktop;
    rosie_strlcpy(fm.history_tag, pres.history_tag, sizeof(fm.history_tag));
    rosie_strlcpy(fm.next_lang, pres.next_lang, sizeof(fm.next_lang));
    fm.final_text        = pres.final_text;
    fm.paste_text        = (char *)deliver_paste;

    if (vwp_encode_final(&frame, j->session_seq, &fm)) {
        client_send_vwp(srv, j->conn_id, &frame);
    }
    free(smart_paste);
    if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_DONE, 0, "")) {
        client_send_vwp(srv, j->conn_id, &frame);
    }

    rosie_mutex_lock(&srv->mu);
    srv->total_requests++;
    rosie_mutex_unlock(&srv->mu);

    if (!srv->hooks.transcribe_audio) {
        double total_ms = (double)(rosie_time_monotonic_us() - final_t0) / 1000.0;
        double pk_db = (final_pk > 1e-6f) ? (20.0 * log10((double)final_pk)) : -90.0;
        fprintf(stderr, "rosie: net final done in %.0f ms (tail=%.1fs, total=%.1fs, peak=%.1fdB, chars=%zu, desktop=%d)\n",
                total_ms, (double)tail_len / 16000.0, (double)j->pcm_len / 16000.0, pk_db,
                pres.final_text ? strlen(pres.final_text) : 0u, delivered_desktop ? 1 : 0);
        fflush(stderr);
    }

    rosie_pipeline_result_clear(&pres);
    vwp_buf_clear(&frame);
    rosie_config_clear(&cfg);
}

static void server_worker_main(void *arg) {
    RosieServer *srv = (RosieServer *)arg;
    while (!atomic_load(&srv->stop_flag)) {
        ServerJob *j = job_dequeue(srv);
        if (!j) {
            rosie_sleep_ms(5);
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

static void close_client_slot(RosieServer *srv, int idx) {
    char peer_copy[64] = "", dev_copy[64] = "";
    bool was_ready = false;
    rosie_mutex_lock(&srv->mu);
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use) {
        rosie_mutex_unlock(&srv->mu);
        return;
    }
    was_ready = (c->state == CLI_STATE_READY);
    rosie_strlcpy(peer_copy, c->peer_ip, sizeof(peer_copy));
    rosie_strlcpy(dev_copy, c->device_name, sizeof(dev_copy));
    rosie_mutex_lock(&c->send_mu);
    RosieTlsConn *tls = c->tls;
    c->tls = NULL;
    c->pq_active = false;
    rosie_pq_session_clear(&c->pq);
    rosie_mutex_unlock(&c->send_mu);
    atomic_store(&c->sess.cancel, true);
    session_clear_all(&c->sess);
    c->is_satellite = false;
    c->sat_room[0]  = '\0';
    c->in_use = false;
    rosie_mutex_unlock(&srv->mu);

    if (was_ready && !srv->hooks.transcribe_audio) {
        fprintf(stderr, "rosie: net client disconnected (%s @ %s)\n", dev_copy, peer_copy);
        fflush(stderr);
    }
    if (tls) rosie_tls_close(tls);
    rosie_ws_reader_clear(&c->ws_rx);
    rosie_mutex_destroy(&c->send_mu);
}

static bool append_session_pcm(RemoteSession *s, const float *samples, size_t n) {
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

    /* Update adaptive loudness floor/peak & speech-pause tracker for phrase-commit preview */
    float rms = 0.0f, pk = 0.0f;
    pcm_chunk_rms_peak(samples, n, &rms, &pk);
    float rms_db = (rms > 1e-6f) ? (float)(20.0 * log10((double)rms)) : -90.0f;
    float pk_db  = (pk  > 1e-6f) ? (float)(20.0 * log10((double)pk))  : -90.0f;
    float eff_db = rms_db * 0.45f + pk_db * 0.55f;

    if (eff_db > s->adaptive_peak_db) {
        s->adaptive_peak_db = s->adaptive_peak_db * 0.35f + eff_db * 0.65f;
    } else {
        s->adaptive_peak_db = s->adaptive_peak_db * 0.996f + eff_db * 0.004f;
    }
    if (eff_db < s->adaptive_floor_db) {
        s->adaptive_floor_db = s->adaptive_floor_db * 0.75f + eff_db * 0.25f;
    } else if (eff_db < s->adaptive_floor_db + 8.0f) {
        s->adaptive_floor_db = s->adaptive_floor_db * 0.97f + eff_db * 0.03f;
    }
    if (s->adaptive_floor_db < -62.0f) s->adaptive_floor_db = -62.0f;
    if (s->adaptive_peak_db  < -30.0f) s->adaptive_peak_db  = -30.0f;

    /* Detect active speech using adaptive threshold above noise floor */
    float speech_thresh_db = s->adaptive_floor_db + 9.0f;
    if (speech_thresh_db < -46.0f) speech_thresh_db = -46.0f;
    if (speech_thresh_db > -28.0f) speech_thresh_db = -28.0f;
    bool is_speech = (eff_db >= speech_thresh_db && pk >= 0.005f);

    if (is_speech) {
        s->preview_phrase_has_speech  = true;
        s->preview_silence_samples    = 0;
        s->preview_last_speech_sample = s->pcm_len;
    } else if (s->preview_phrase_has_speech) {
        s->preview_silence_samples += n;
    } else {
        /* Trim leading silence before first speech (keep 150 ms pre-roll) */
        const size_t kPreRoll = 2400u;
        if (s->pcm_len > kPreRoll) s->preview_phrase_start = s->pcm_len - kPreRoll;
    }
    return true;
}

static bool handle_vwp_message_ex(RosieServer *srv, ServerClient *cli,
                                  const uint8_t *msg, size_t len, bool from_pq) {
    VwpHeader hdr;
    if (!vwp_decode_header(msg, len, &hdr)) return false;
    const uint8_t *payload = msg + VWP_HDR_SIZE;
    size_t         plen    = len - VWP_HDR_SIZE;

    VwpBuf out;
    vwp_buf_init(&out, 256);

    /* Unauthenticated clients may ONLY send AUTH or PING */
    if (cli->state == CLI_STATE_AUTH_WAIT) {
        if (from_pq) {
            vwp_buf_clear(&out);
            return false;
        }
        if (hdr.type == VWP_MSG_PING) {
            int64_t cus = 0;
            if (vwp_decode_ping(payload, plen, &cus) &&
                vwp_encode_pong(&out, hdr.seq, cus, rosie_time_wall_secs() * 1000)) {
                client_send_vwp_raw_direct(cli, &out);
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
            rosie_secure_zero(&am, sizeof(am));
            vwp_buf_clear(&out);
            return false;
        }

        rosie_mutex_lock(&srv->mu);
        bool token_ok = rosie_tls_const_time_eq(am.token, srv->auth_token);
        rosie_mutex_unlock(&srv->mu);

        char dev_name_copy[64];
        rosie_strlcpy(dev_name_copy, am.device_name, sizeof(dev_name_copy));
        rosie_secure_zero(&am, sizeof(am));

        if (!token_ok) {
            /* Minimal pre-auth rejection: zeroed caps/model/langs to prevent info leak. */
            VwpHelloMsg hm;
            memset(&hm, 0, sizeof(hm));
            hm.status = VWP_AUTH_BAD_TOKEN;
            if (vwp_encode_hello(&out, hdr.seq, &hm)) {
                client_send_vwp_raw_direct(cli, &out);
            }
            vwp_buf_clear(&out);
            return false; /* Close unauthenticated peer immediately */
        }

        RosieConfig cfg;
        fetch_host_config(srv, &cfg);

        VwpHelloMsg hm;
        memset(&hm, 0, sizeof(hm));
        hm.status       = VWP_AUTH_OK;
        hm.caps         = (uint8_t)(VWP_CAP_PCM16 | (rosie_codec_has_opus() ? VWP_CAP_OPUS : 0u) |
                                    VWP_CAP_EDIT | VWP_CAP_HIST |
                                    ((srv->hooks.llm_generate || srv->hooks.llm_ops ||
                                      rosie_pipeline_gemma_llm_ops()) ? VWP_CAP_LLM : 0u) |
                                    (srv->hooks.tts_synthesize ? VWP_CAP_TTS : 0u) |
                                    (srv->hooks.agent_cmd ? VWP_CAP_AGENT : 0u) |
                                    (srv->hooks.chat_op ? VWP_CAP_CHAT : 0u));
        hm.cleanup_mode = (uint8_t)cfg.cleanup_mode;
        rosie_strlcpy(hm.model, cfg.llm_model ? cfg.llm_model : "gemma4:e4b", sizeof(hm.model));
        rosie_strlcpy(hm.primary_lang, cfg.primary_language ? cfg.primary_language : "en",
                      sizeof(hm.primary_lang));
        rosie_strlcpy(hm.secondary_lang, cfg.secondary_language ? cfg.secondary_language : "tr",
                      sizeof(hm.secondary_lang));
        if (srv->hooks.get_active_lang) {
            srv->hooks.get_active_lang(hm.active_lang, sizeof(hm.active_lang), srv->hooks.userdata);
        }
        if (!hm.active_lang[0]) rosie_strlcpy(hm.active_lang, hm.primary_lang, sizeof(hm.active_lang));

        rosie_mutex_lock(&srv->mu);
        rosie_strlcpy(cli->active_lang, hm.active_lang, sizeof(cli->active_lang));
        rosie_strlcpy(cli->device_name, dev_name_copy[0] ? dev_name_copy : cli->peer_ip,
                      sizeof(cli->device_name));
        cli->state = CLI_STATE_READY;
        rosie_mutex_unlock(&srv->mu);

        if (vwp_encode_hello(&out, hdr.seq, &hm)) {
            client_send_vwp_raw_direct(cli, &out);
        }
        rosie_config_clear(&cfg);
        vwp_buf_clear(&out);

        if (!srv->hooks.transcribe_audio) {
            fprintf(stderr, "rosie: net client connected (%s @ %s, lang=%s)\n",
                    cli->device_name, cli->peer_ip, cli->active_lang);
            fflush(stderr);
        }
        return true;
    }

    /* Once PQ-E2EE is active, reject plaintext downgrade frames (allow PQ_ENC and rekey PQ_INIT). */
    if (!from_pq && cli->pq_active &&
        hdr.type != VWP_MSG_PQ_ENC && hdr.type != VWP_MSG_PQ_INIT) {
        vwp_buf_clear(&out);
        return false;
    }

    /* Authenticated message dispatch */
    switch ((VwpMsgType)hdr.type) {
        case VWP_MSG_PQ_INIT: {
            if (from_pq) {
                vwp_buf_clear(&out);
                return false;
            }
            if (plen == 0u) {
                /* Client requests server ephemeral X25519 + ML-KEM-768 public key & nonce */
                uint8_t srv_pk[ROSIE_HYBRID_PK_BYTES];
                uint8_t srv_nonce[ROSIE_PQ_NONCE_BYTES];
                rosie_mutex_lock(&cli->send_mu);
                cli->pq_active = false;
                bool init_ok = rosie_pq_session_server_init(&cli->pq, srv_pk, srv_nonce);
                rosie_mutex_unlock(&cli->send_mu);
                if (!init_ok || !vwp_encode_pq_init_server(&out, hdr.seq, srv_pk, srv_nonce)) {
                    vwp_buf_clear(&out);
                    return false;
                }
                client_send_vwp_raw_direct(cli, &out);
                break;
            }
            VwpPqInitMsg pq_msg;
            if (!vwp_decode_pq_init(payload, plen, &pq_msg) ||
                pq_msg.kind != (uint8_t)VWP_PQ_INIT_CLIENT ||
                pq_msg.data_len != VWP_PQ_CT_BYTES) {
                vwp_buf_clear(&out);
                return false;
            }
            char tok_copy[128];
            rosie_mutex_lock(&srv->mu);
            rosie_strlcpy(tok_copy, srv->auth_token, sizeof(tok_copy));
            rosie_mutex_unlock(&srv->mu);

            rosie_mutex_lock(&cli->send_mu);
            bool fin_ok = rosie_pq_session_server_finish(&cli->pq, pq_msg.data, pq_msg.nonce, tok_copy);
            cli->pq_active = fin_ok;
            rosie_mutex_unlock(&cli->send_mu);
            rosie_secure_zero(tok_copy, sizeof(tok_copy));
            if (!fin_ok) {
                vwp_buf_clear(&out);
                return false;
            }
            break;
        }

        case VWP_MSG_PQ_ENC: {
            if (from_pq) {
                vwp_buf_clear(&out);
                return false;
            }
            VwpBuf inner;
            vwp_buf_init(&inner, len);
            rosie_mutex_lock(&cli->send_mu);
            bool unwrap_ok = cli->pq_active &&
                             rosie_pq_session_unwrap_frame(&cli->pq, msg, len, &inner);
            rosie_mutex_unlock(&cli->send_mu);
            if (!unwrap_ok || inner.len < VWP_HDR_SIZE) {
                if (inner.data && inner.len > 0u) rosie_secure_zero(inner.data, inner.len);
                vwp_buf_clear(&inner);
                vwp_buf_clear(&out);
                return false;
            }
            bool inner_ok = handle_vwp_message_ex(srv, cli, inner.data, inner.len, true);
            if (inner.data && inner.len > 0u) rosie_secure_zero(inner.data, inner.len);
            vwp_buf_clear(&inner);
            vwp_buf_clear(&out);
            return inner_ok;
        }

        case VWP_MSG_SAT_HELLO: {
            VwpSatHelloMsg sh;
            if (!vwp_decode_sat_hello(payload, plen, &sh)) break;
            rosie_mutex_lock(&srv->mu);
            cli->is_satellite = true;
            rosie_strlcpy(cli->sat_room, sh.room[0] ? sh.room : "default", sizeof(cli->sat_room));
            if (sh.room[0]) {
                rosie_strlcpy(cli->device_name, sh.room, sizeof(cli->device_name));
            }
            char room_log[48];
            rosie_strlcpy(room_log, cli->sat_room, sizeof(room_log));
            rosie_mutex_unlock(&srv->mu);

            fprintf(stderr, "rosie-satellite: paired room=%s hw=%s (pq=%d)\n",
                    room_log, sh.hw_class[0] ? sh.hw_class : "unknown",
                    cli->pq_active ? 1 : 0);
            fflush(stderr);

            VwpOrbStateMsg orb;
            memset(&orb, 0, sizeof(orb));
            orb.phase     = 0u; /* IDLE */
            orb.halo      = (uint8_t)ROSIE_HALO_OWNER;
            orb.rms_lo_u8 = 0u;
            orb.rms_hi_u8 = 0u;
            rosie_strlcpy(orb.caption, "Ready", sizeof(orb.caption));
            if (vwp_encode_orb_state(&out, hdr.seq, &orb)) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_APPROVAL_RESP: {
            VwpApprovalRespMsg aresp;
            if (!vwp_decode_approval_resp(payload, plen, &aresp)) break;
            if (srv->hooks.agent_cmd) {
                (void)srv->hooks.agent_cmd(aresp.approved ? "approve" : "deny",
                                           aresp.code, srv->hooks.userdata);
            }
            break;
        }

        case VWP_MSG_PING: {
            int64_t cus = 0;
            if (vwp_decode_ping(payload, plen, &cus) &&
                vwp_encode_pong(&out, hdr.seq, cus, rosie_time_wall_secs() * 1000)) {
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
            VwpCodecId cid = (sm.codec == VWP_CODEC_OPUS) ? VWP_CODEC_OPUS : VWP_CODEC_PCM16;
            RosieAudioDecoder *dec = rosie_audio_dec_create(cid, sm.sample_rate ? sm.sample_rate : 16000);
            if (!dec) {
                vwp_start_clear(&sm);
                if (vwp_encode_error(&out, hdr.seq, 400, "Unsupported audio codec")) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }
            RosieConfig fresh_cfg;
            fetch_host_config(srv, &fresh_cfg);
            JobCancelToken *new_tok = cancel_tok_create();

            rosie_mutex_lock(&srv->mu);
            session_reset_audio(&cli->sess);
            if (cli->sess.cancel_tok) {
                cancel_tok_unref(cli->sess.cancel_tok);
                cli->sess.cancel_tok = NULL;
            }
            cli->sess.cancel_tok       = new_tok;
            cli->sess.active           = true;
            cli->sess.session_seq      = hdr.seq;
            cli->sess.codec            = cid;
            cli->sess.cleanup_mode     = (sm.cleanup_mode <= ROSIE_CLEANUP_POLISHED)
                                             ? (RosieCleanupMode)sm.cleanup_mode
                                             : ROSIE_CLEANUP_FAITHFUL;
            cli->sess.preview_enabled  = sm.preview_enabled != 0;
            cli->sess.commands_enabled = sm.commands_enabled != 0;
            cli->sess.is_edit          = (hdr.flags & VWP_FLAG_EDIT) != 0;
            cli->sess.desktop_mic      = (hdr.flags & VWP_FLAG_DESKTOP_MIC) != 0;
            cli->sess.submit_armed     = (hdr.flags & VWP_FLAG_SUBMIT_ARMED) != 0;
            cli->sess.trailing_space   = (hdr.flags & VWP_FLAG_TRAILING_SPACE) != 0;
            cli->sess.trailing_send    = (hdr.flags & VWP_FLAG_TRAILING_SEND) != 0;
            cli->sess.sample_rate      = sm.sample_rate ? sm.sample_rate : 16000;
            rosie_strlcpy(cli->sess.lang, sm.lang[0] ? sm.lang : cli->active_lang, sizeof(cli->sess.lang));
            rosie_strlcpy(cli->sess.app_profile, sm.app_profile[0] ? sm.app_profile : "prose",
                          sizeof(cli->sess.app_profile));
            rosie_strlcpy(cli->sess.cursor_context, sm.cursor_context, sizeof(cli->sess.cursor_context));
            cli->sess.edit_selection   = sm.edit_selection; /* take ownership */
            sm.edit_selection          = NULL;
            free(cli->sess.committed_text);
            cli->sess.committed_text        = NULL;
            cli->sess.committed_samples     = 0;
            cli->sess.bg_dispatched_samples = 0;
            cli->sess.bg_owner_seq          = hdr.seq;
            atomic_store(&cli->sess.bg_inflight, false);
            cli->sess.decoder          = dec;
            cli->sess.last_preview_us  = rosie_time_monotonic_us();
            cli->sess.sess_cfg         = fresh_cfg;
            cli->sess.has_sess_cfg     = true;
            atomic_store(&cli->sess.cancel, false);
            rosie_mutex_unlock(&srv->mu);
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
            rosie_gemma_set_preempt_preview(false);
#endif
            vwp_start_clear(&sm);

            if (vwp_encode_stage(&out, hdr.seq, VWP_STAGE_LISTENING, 0, "Listening")) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_AUDIO: {
            if (!cli->sess.active || !cli->sess.decoder || plen == 0) break;
            float pcm_tmp[1920];
            int nsamp = rosie_audio_dec_frame(cli->sess.decoder, payload, plen, pcm_tmp, ROSIE_ARRAY_LEN(pcm_tmp));
            if (nsamp <= 0) break;

            /* ZERO disk I/O in hot 50 Hz audio loop — uses cached per-session config! */
            append_session_pcm(&cli->sess, pcm_tmp, (size_t)nsamp);

            /* 3-Zone Adaptive Background Pause-Chunker (identical to Linux asr_gemma4.c!):
             * silently commits finished sentences while user keeps speaking -> < 150 ms STOP!
             */
            if (!cli->sess.is_edit && !atomic_load(&cli->sess.bg_inflight) &&
                cli->sess.pcm_len >= cli->sess.bg_dispatched_samples + 16000u * 9u) {
                double bg_gate = (double)cli->sess.adaptive_floor_db + 7.0;
                if (bg_gate < -46.0) bg_gate = -46.0;
                if (bg_gate > -28.0) bg_gate = -28.0;
                RosieChunkDecision cd = rosie_audio_chunker_check(
                    cli->sess.pcm, cli->sess.pcm_len, cli->sess.bg_dispatched_samples, 16000, bg_gate
                );
                if (cd.should_split && cd.split_sample > cli->sess.bg_dispatched_samples &&
                    !atomic_exchange(&cli->sess.bg_inflight, true)) {
                    size_t cstart = cli->sess.bg_dispatched_samples;
                    size_t clen   = cd.split_sample - cstart;
                    ServerJob *bj = (ServerJob *)calloc(1, sizeof(*bj));
                    if (bj) {
                        bj->kind             = JOB_BG_CHUNK;
                        bj->conn_id          = cli->conn_id;
                        bj->session_seq      = cli->sess.session_seq;
                        bj->cleanup_mode     = cli->sess.cleanup_mode;
                        bj->commands_enabled = cli->sess.commands_enabled;
                        bj->trailing_space   = cli->sess.trailing_space;
                        bj->trailing_send    = cli->sess.trailing_send;
                        bj->chunk_end        = cd.split_sample;
                        bj->chunk_reason     = cd.reason;
                        bj->cancel_tok       = cancel_tok_ref(cli->sess.cancel_tok);
                        rosie_strlcpy(bj->lang, cli->sess.lang, sizeof(bj->lang));
                        rosie_strlcpy(bj->app_profile, cli->sess.app_profile, sizeof(bj->app_profile));
                        rosie_strlcpy(bj->cursor_context, cli->sess.cursor_context, sizeof(bj->cursor_context));
                        bj->pcm = (float *)malloc(clen * sizeof(float));
                        if (bj->pcm) {
                            memcpy(bj->pcm, cli->sess.pcm + cstart, clen * sizeof(float));
                            bj->pcm_len = clen;
                            if (job_enqueue(srv, bj)) {
                                cli->sess.bg_dispatched_samples = cd.split_sample;
                            } else {
                                job_free(bj);
                                atomic_store(&cli->sess.bg_inflight, false);
                            }
                        } else {
                            job_free(bj);
                            atomic_store(&cli->sess.bg_inflight, false);
                        }
                    } else {
                        atomic_store(&cli->sess.bg_inflight, false);
                    }
                }
            }

            /* Phrase-commit + rolling 6s live preview (mirrors Linux preview_gemma4.c!) */
            const size_t kPhraseMinSamples   = 16000u * 50u / 100u; /* 0.50s */
            const size_t kPhraseMinDelta     = 16000u * 35u / 100u; /* 0.35s new audio */
            const size_t kPhraseMaxSamples   = 16000u * 6u;         /* 6.0s cap -> commit */
            const size_t kPauseCommitSamples = 16000u * 75u / 100u; /* 0.75s breath pause -> commit */

            size_t phrase_start = cli->sess.preview_phrase_start;
            size_t phrase_len   = (cli->sess.pcm_len > phrase_start) ? (cli->sess.pcm_len - phrase_start) : 0u;
            bool pause_commit   = cli->sess.preview_phrase_has_speech &&
                                  phrase_len >= kPhraseMinSamples &&
                                  cli->sess.preview_silence_samples >= kPauseCommitSamples;
            bool cap_commit     = cli->sess.preview_phrase_has_speech &&
                                  phrase_len >= kPhraseMaxSamples;
            bool want_commit    = pause_commit || cap_commit;
            bool has_new_speech = (cli->sess.preview_last_speech_sample > cli->sess.preview_last_inferred_speech);
            bool enough_delta   = (cli->sess.pcm_len >= cli->sess.preview_last_inferred_len + kPhraseMinDelta);

            int64_t now_us = rosie_time_monotonic_us();
            int cfg_iv = cli->sess.has_sess_cfg ? cli->sess.sess_cfg.preview_interval_ms : 450;
            int64_t interval_us = (int64_t)(cfg_iv >= 250 ? cfg_iv : 450) * 1000;

            if (cli->sess.preview_enabled &&
                cli->sess.preview_phrase_has_speech &&
                phrase_len >= kPhraseMinSamples &&
                (want_commit || (has_new_speech && enough_delta && (now_us - cli->sess.last_preview_us) >= interval_us)) &&
                !atomic_exchange(&cli->sess.preview_inflight, true)) {

                cli->sess.last_preview_us              = now_us;
                cli->sess.preview_last_inferred_len    = cli->sess.pcm_len;
                cli->sess.preview_last_inferred_speech = cli->sess.preview_last_speech_sample;

                size_t snap_len = (phrase_len > kPhraseMaxSamples) ? kPhraseMaxSamples : phrase_len;
                size_t snap_off = phrase_start;
                if (want_commit) {
                    /* Advance active phrase window past this committed phrase immediately */
                    cli->sess.preview_phrase_start      = cli->sess.pcm_len;
                    cli->sess.preview_silence_samples   = 0;
                    cli->sess.preview_phrase_has_speech = false;
                }

                ServerJob *pj = (ServerJob *)calloc(1, sizeof(*pj));
                if (pj) {
                    pj->kind          = JOB_PREVIEW;
                    pj->conn_id       = cli->conn_id;
                    pj->session_seq   = cli->sess.session_seq;
                    pj->cleanup_mode  = cli->sess.cleanup_mode;
                    pj->is_edit       = cli->sess.is_edit;
                    pj->commit_phrase = want_commit;
                    pj->peak_db_ref   = cli->sess.adaptive_peak_db;
                    pj->floor_db_ref  = cli->sess.adaptive_floor_db;
                    pj->cancel_tok    = cancel_tok_ref(cli->sess.cancel_tok);
                    rosie_strlcpy(pj->lang, cli->sess.lang, sizeof(pj->lang));
                    rosie_strlcpy(pj->app_profile, cli->sess.app_profile, sizeof(pj->app_profile));
                    pj->pcm = (float *)malloc(snap_len * sizeof(float));
                    if (pj->pcm) {
                        memcpy(pj->pcm, cli->sess.pcm + snap_off, snap_len * sizeof(float));
                        pj->pcm_len = snap_len;
                        if (!job_enqueue(srv, pj)) {
                            job_free(pj);
                            atomic_store(&cli->sess.preview_inflight, false);
                        }
                    } else {
                        job_free(pj);
                        atomic_store(&cli->sess.preview_inflight, false);
                    }
                } else {
                    atomic_store(&cli->sess.preview_inflight, false);
                }
            }
            break;
        }

        case VWP_MSG_STOP: {
            ServerJob *fj = (ServerJob *)calloc(1, sizeof(*fj));
            bool was_active = false;
            rosie_mutex_lock(&srv->mu);
            was_active = cli->sess.active;
            if (was_active) {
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
                    fj->desktop_mic      = cli->sess.desktop_mic;
                    fj->cancel_tok       = cancel_tok_ref(cli->sess.cancel_tok);
                    rosie_strlcpy(fj->lang, cli->sess.lang, sizeof(fj->lang));
                    rosie_strlcpy(fj->app_profile, cli->sess.app_profile, sizeof(fj->app_profile));
                    rosie_strlcpy(fj->cursor_context, cli->sess.cursor_context, sizeof(fj->cursor_context));

                    /* Transfer ownership of audio & strings directly (ZERO copy!) */
                    fj->pcm              = cli->sess.pcm;
                    fj->pcm_len          = cli->sess.pcm_len;
                    cli->sess.pcm        = NULL;
                    cli->sess.pcm_len    = 0;
                    cli->sess.pcm_cap    = 0;

                    fj->edit_selection   = cli->sess.edit_selection;
                    cli->sess.edit_selection = NULL;

                    /* Leave cli->sess.committed_text / committed_samples intact so any in-flight
                     * JOB_BG_CHUNK finishes cleanly BEFORE JOB_FINAL harvests them on the worker!
                     */
                    fj->committed_prefix = NULL;

                    fj->pause_buffer     = cli->sess.pause_buffer;
                    cli->sess.pause_buffer = NULL;
                }
                session_reset_audio(&cli->sess);
            }
            rosie_mutex_unlock(&srv->mu);

            if (!was_active) {
                job_free(fj);
                break;
            }
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
            rosie_gemma_set_preempt_preview(true); /* Abort any inflight preview in < 8 ms! */
#endif
            if (fj) {
                if (!job_enqueue(srv, fj)) {
                    job_free(fj);
                    if (vwp_encode_error(&out, hdr.seq, VWP_AUTH_BUSY, "Server busy (job queue full)")) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            }
            break;
        }

        case VWP_MSG_CANCEL: {
            rosie_mutex_lock(&srv->mu);
            atomic_store(&cli->sess.cancel, true);
            session_clear_all(&cli->sess);
            rosie_mutex_unlock(&srv->mu);
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
            rosie_gemma_set_preempt_preview(true);
#endif
            if (vwp_encode_stage(&out, hdr.seq, VWP_STAGE_IDLE, 0, "Cancelled")) {
                client_send_vwp_direct(cli, &out);
            }
            break;
        }

        case VWP_MSG_LANG: {
            VwpLangMsg lm;
            if (!vwp_decode_lang(payload, plen, &lm)) break;
            RosieConfig cfg;
            fetch_host_config(srv, &cfg);
            const char *prim = cfg.primary_language ? cfg.primary_language : "en";
            const char *sec  = cfg.secondary_language ? cfg.secondary_language : "tr";

            char cur[16] = "";
            if (srv->hooks.get_active_lang) {
                srv->hooks.get_active_lang(cur, sizeof(cur), srv->hooks.userdata);
            }
            if (!cur[0]) rosie_strlcpy(cur, cli->active_lang[0] ? cli->active_lang : prim, sizeof(cur));

            char next[16] = "";
            if (lm.op == VWP_LANG_TOGGLE) {
                rosie_strlcpy(next, rosie_str_ieq(cur, prim) ? sec : prim, sizeof(next));
            } else if (lm.op == VWP_LANG_SET && lm.lang[0]) {
                rosie_strlcpy(next, lm.lang, sizeof(next));
            } else {
                rosie_strlcpy(next, cur, sizeof(next));
            }
            rosie_strlcpy(cli->active_lang, next, sizeof(cli->active_lang));
            if (srv->hooks.set_active_lang) {
                srv->hooks.set_active_lang(next, srv->hooks.userdata);
            }
            if (vwp_encode_lang(&out, hdr.seq, VWP_LANG_SYNC, next)) {
                client_send_vwp_direct(cli, &out);
            }
            rosie_config_clear(&cfg);
            break;
        }

        case VWP_MSG_HIST_REQ: {
            VwpHistReqMsg hreq;
            if (!vwp_decode_hist_req(payload, plen, &hreq)) break;
            RosieConfig cfg;
            fetch_host_config(srv, &cfg);

            RosieVec entries;
            rosie_vec_init(&entries, rosie_history_entry_free);
            if (srv->hooks.get_history_paths) {
                char ram_path[512] = "", disk_path[512] = "";
                srv->hooks.get_history_paths(ram_path, sizeof(ram_path), disk_path, sizeof(disk_path),
                                             srv->hooks.userdata);
                if (ram_path[0]) {
                    rosie_history_load(ram_path, disk_path[0] ? disk_path : NULL, &cfg, &entries);
                }
            }

            uint16_t max_items = hreq.limit ? hreq.limit : 50u;
            if (max_items > 200u) max_items = 200u;
            VwpHistItem *items = (VwpHistItem *)calloc(max_items, sizeof(VwpHistItem));
            uint16_t count = 0;
            if (items) {
                for (size_t i = 0; i < entries.len && count < max_items; i++) {
                    const RosieHistoryEntry *e = (const RosieHistoryEntry *)entries.items[i];
                    if (!e || e->ts <= hreq.since_ts) continue;
                    items[count].ts   = e->ts;
                    rosie_strlcpy(items[count].profile, e->profile ? e->profile : "prose",
                                  sizeof(items[count].profile));
                    items[count].text = e->text; /* borrowed while entries alive */
                    count++;
                }
                if (vwp_encode_hist_data(&out, hdr.seq, items, count)) {
                    client_send_vwp_direct(cli, &out);
                }
                free(items);
            }
            rosie_vec_clear(&entries);
            rosie_config_clear(&cfg);
            break;
        }

        case VWP_MSG_LLM_REQ: {
            VwpLlmReqMsg lreq;
            if (!vwp_decode_llm_req(payload, plen, &lreq)) break;
            ServerJob *lj = (ServerJob *)calloc(1, sizeof(*lj));
            if (lj) {
                lj->kind        = JOB_LLM_REQ;
                lj->conn_id     = cli->conn_id;
                lj->session_seq = hdr.seq;
                lj->req_id      = lreq.req_id;
                lj->max_tokens  = lreq.max_tokens;
                lj->llm_sys     = lreq.sys_prompt;  lreq.sys_prompt  = NULL;
                lj->llm_user    = lreq.user_prompt; lreq.user_prompt = NULL;
                lj->llm_img     = lreq.image_bytes; lreq.image_bytes = NULL;
                lj->llm_img_len = lreq.image_len;   lreq.image_len   = 0;
                if (!job_enqueue(srv, lj)) {
                    job_free(lj);
                    if (vwp_encode_llm_resp(&out, hdr.seq, lreq.req_id, false, "")) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            }
            vwp_llm_req_clear(&lreq);
            break;
        }

        case VWP_MSG_TTS_REQ: {
            VwpTtsReqMsg treq;
            if (!vwp_decode_tts_req(payload, plen, &treq)) break;
            ServerJob *tj = (ServerJob *)calloc(1, sizeof(*tj));
            if (tj) {
                tj->kind        = JOB_TTS_REQ;
                tj->conn_id     = cli->conn_id;
                tj->session_seq = hdr.seq;
                tj->req_id      = treq.req_id;
                tj->speed_x100  = treq.speed_x100;
                rosie_strlcpy(tj->lang, treq.lang, sizeof(tj->lang));
                rosie_strlcpy(tj->voice, treq.voice, sizeof(tj->voice));
                tj->llm_user    = treq.text; treq.text = NULL;
                if (!job_enqueue(srv, tj)) {
                    job_free(tj);
                    VwpTtsAudioMsg empty_am;
                    memset(&empty_am, 0, sizeof(empty_am));
                    empty_am.req_id = treq.req_id;
                    empty_am.ok     = false;
                    if (vwp_encode_tts_audio(&out, hdr.seq, &empty_am)) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            }
            vwp_tts_req_clear(&treq);
            break;
        }

        case VWP_MSG_AGENT_CMD: {
            VwpAgentCmdMsg acmd;
            if (!vwp_decode_agent_cmd(payload, plen, &acmd)) break;
            bool ok = srv->hooks.agent_cmd &&
                      srv->hooks.agent_cmd(acmd.cmd, acmd.arg ? acmd.arg : "", srv->hooks.userdata);
            if (!ok && vwp_encode_error(&out, hdr.seq, 501, "Remote agent command not enabled on host")) {
                client_send_vwp_direct(cli, &out);
            }
            vwp_agent_cmd_clear(&acmd);
            break;
        }

        case VWP_MSG_CHAT_REQ: {
            VwpChatReqMsg creq;
            if (!vwp_decode_chat_req(payload, plen, &creq)) break;
            ServerJob *cj = (ServerJob *)calloc(1, sizeof(*cj));
            if (cj) {
                cj->kind        = JOB_CHAT_REQ;
                cj->conn_id     = cli->conn_id;
                cj->session_seq = hdr.seq;
                cj->req_id      = creq.req_id;
                cj->chat_op     = creq.op;
                rosie_strlcpy(cj->lang, creq.lang[0] ? creq.lang : cli->active_lang, sizeof(cj->lang));
                cj->llm_user    = creq.text; creq.text = NULL;
                if (!job_enqueue(srv, cj)) {
                    job_free(cj);
                    VwpChatRespMsg empty_cr;
                    memset(&empty_cr, 0, sizeof(empty_cr));
                    empty_cr.req_id = creq.req_id;
                    empty_cr.ok     = false;
                    if (vwp_encode_chat_resp(&out, hdr.seq, &empty_cr)) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            }
            vwp_chat_req_clear(&creq);
            break;
        }

        default:
            break;
    }

    vwp_buf_clear(&out);
    return true;
}

static bool handle_vwp_message(RosieServer *srv, ServerClient *cli, const uint8_t *msg, size_t len) {
    return handle_vwp_message_ex(srv, cli, msg, len, false);
}

/* ---------- I/O Event Loop Thread (poll() / WSAPoll()) ---------- */

static void accept_new_client(RosieServer *srv) {
    char peer_ip[64] = "";
    RosieSocket cfd = rosie_sock_accept(srv->listen_fd, peer_ip, sizeof(peer_ip));
    if (cfd == ROSIE_INVALID_SOCKET) return;

    RosieTlsConn *tls = rosie_tls_accept_new(srv->tls_ctx, cfd);
    if (!tls) return;

    rosie_mutex_lock(&srv->mu);
    int slot = -1;
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (!srv->clients[i].in_use) { slot = i; break; }
    }
    if (slot < 0) {
        rosie_mutex_unlock(&srv->mu);
        rosie_tls_close(tls);
        return;
    }
    ServerClient *c = &srv->clients[slot];
    memset(c, 0, sizeof(*c));
    c->in_use       = true;
    c->conn_id      = ++srv->next_conn_id;
    c->state        = CLI_STATE_TLS_HS;
    c->tls          = tls;
    c->connected_us = rosie_time_monotonic_us();
    rosie_strlcpy(c->peer_ip, peer_ip, sizeof(c->peer_ip));
    rosie_mutex_init(&c->send_mu);
    rosie_ws_reader_init(&c->ws_rx, true);
    rosie_mutex_unlock(&srv->mu);
}

static void pump_client(RosieServer *srv, int idx) {
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use || !c->tls) return;

    if (c->state == CLI_STATE_TLS_HS) {
        int rc = rosie_tls_handshake_step(c->tls);
        if (rc == ROSIE_TLS_OK) {
            rosie_mutex_lock(&srv->mu);
            c->state = CLI_STATE_WS_HS;
            rosie_mutex_unlock(&srv->mu);
        } else if (rc == ROSIE_TLS_WANT_READ || rc == ROSIE_TLS_WANT_WRITE) {
            return;
        } else {
            close_client_slot(srv, idx);
            return;
        }
    }

    if (c->state == CLI_STATE_WS_HS) {
        int rc = rosie_ws_server_handshake_step(c->tls, &c->ws_hs, &c->ws_rx);
        if (rc == 1) {
            rosie_mutex_lock(&srv->mu);
            c->state = CLI_STATE_AUTH_WAIT;
            rosie_mutex_unlock(&srv->mu);
        } else if (rc == 0) {
            return;
        } else {
            close_client_slot(srv, idx);
            return;
        }
    }

    /* Authenticated or awaiting AUTH: drain all ready WebSocket frames */
    for (int iter = 0; iter < 32; iter++) {
        RosieWsEvent ev = rosie_ws_poll_read(c->tls, &c->ws_rx);
        if (ev == ROSIE_WS_MSG_NONE) break;
        if (ev == ROSIE_WS_MSG_PING) {
            rosie_mutex_lock(&c->send_mu);
            (void)rosie_ws_send_frame(c->tls, ROSIE_WS_OP_PONG, false,
                                      c->ws_rx.ctrl_buf, c->ws_rx.ctrl_len, 1000);
            rosie_mutex_unlock(&c->send_mu);
            continue;
        }
        if (ev == ROSIE_WS_MSG_PONG) continue;
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
            close_client_slot(srv, idx);
            return;
        }
        if (ev == ROSIE_WS_MSG_BINARY) {
            if (!handle_vwp_message(srv, c, c->ws_rx.msg_buf, c->ws_rx.msg_len)) {
                close_client_slot(srv, idx);
                return;
            }
        }
    }
}

static void server_io_main(void *arg) {
    RosieServer *srv = (RosieServer *)arg;
    rosie_sock_set_nonblocking(srv->listen_fd, true);

    while (!atomic_load(&srv->stop_flag)) {
#ifdef _WIN32
        WSAPOLLFD pfds[ROSIE_SERVER_MAX_CLIENTS + 1];
#else
        struct pollfd pfds[ROSIE_SERVER_MAX_CLIENTS + 1];
#endif
        int slot_map[ROSIE_SERVER_MAX_CLIENTS + 1];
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

        int64_t now_us = rosie_time_monotonic_us();
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            /* Enforce 10-second handshake/auth deadline to prevent Slowloris slot exhaustion. */
            if (srv->clients[i].state != CLI_STATE_READY &&
                (now_us - srv->clients[i].connected_us) >= ROSIE_SERVER_AUTH_DEADLINE_US) {
                close_client_slot(srv, i);
                continue;
            }
            if (srv->clients[i].sess.active) any_active = true;
            /* If mbedTLS already decrypted bytes sitting in its internal buffer, pump immediately! */
            if (rosie_tls_has_pending(srv->clients[i].tls)) {
                pump_client(srv, i);
                if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            }
#ifdef _WIN32
            pfds[nfds].fd     = (SOCKET)rosie_tls_fd(srv->clients[i].tls);
            pfds[nfds].events = POLLRDNORM;
#else
            pfds[nfds].fd     = rosie_tls_fd(srv->clients[i].tls);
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

    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use) close_client_slot(srv, i);
    }
}

/* ---------- Public Lifecycle API ---------- */

RosieServer *rosie_server_start(
    const char             *bind_addr,
    int                     port,
    const char             *auth_token,
    const RosieServerHooks *hooks
) {
    if (!rosie_tls_available()) return NULL;
    if (!rosie_net_init()) return NULL;

    char *cert_dir = (hooks && hooks->cert_dir_override && *hooks->cert_dir_override)
                         ? rosie_strdup(hooks->cert_dir_override)
                         : rosie_tls_default_cert_dir();
    if (!cert_dir) return NULL;

    char cert_path[512] = "", key_path[512] = "", fp[65] = "";
    bool cert_ok = rosie_tls_ensure_server_cert(cert_dir, cert_path, sizeof(cert_path),
                                                key_path, sizeof(key_path), fp);
    free(cert_dir);
    if (!cert_ok) return NULL;

    RosieTlsServerCtx *tls_ctx = rosie_tls_server_ctx_create(cert_path, key_path);
    if (!tls_ctx) return NULL;

    int actual_port = port;
    RosieSocket listen_fd = rosie_sock_listen(bind_addr ? bind_addr : "0.0.0.0", port, &actual_port);
    if (listen_fd == ROSIE_INVALID_SOCKET) {
        rosie_tls_server_ctx_destroy(tls_ctx);
        return NULL;
    }

    RosieServer *srv = (RosieServer *)calloc(1, sizeof(RosieServer));
    if (!srv) {
        rosie_sock_close(listen_fd);
        rosie_tls_server_ctx_destroy(tls_ctx);
        return NULL;
    }
    if (hooks) srv->hooks = *hooks;
    srv->tls_ctx   = tls_ctx;
    srv->listen_fd = listen_fd;
    srv->port      = actual_port;
    rosie_strlcpy(srv->bind_addr, (bind_addr && *bind_addr) ? bind_addr : "0.0.0.0", sizeof(srv->bind_addr));
    rosie_net_local_ipv4(srv->local_ip, sizeof(srv->local_ip));
    if (auth_token && *auth_token) {
        rosie_strlcpy(srv->auth_token, auth_token, sizeof(srv->auth_token));
    } else {
        if (!rosie_tls_generate_token(srv->auth_token)) {
            rosie_secure_zero(srv->auth_token, sizeof(srv->auth_token));
            rosie_sock_close(listen_fd);
            rosie_tls_server_ctx_destroy(tls_ctx);
            free(srv);
            return NULL;
        }
    }

    rosie_mutex_init(&srv->mu);
    rosie_mutex_init(&srv->job_mu);
    atomic_store(&srv->stop_flag, false);

    if (!srv_thread_start(&srv->worker_thread, server_worker_main, srv) ||
        !srv_thread_start(&srv->io_thread, server_io_main, srv)) {
        rosie_server_stop(srv);
        return NULL;
    }
    return srv;
}

void rosie_server_set_token(RosieServer *srv, const char *new_token) {
    if (!srv || !new_token || !*new_token) return;
    rosie_mutex_lock(&srv->mu);
    rosie_strlcpy(srv->auth_token, new_token, sizeof(srv->auth_token));
    rosie_mutex_unlock(&srv->mu);
}

void rosie_server_broadcast_agent_snap(RosieServer *srv, const VwpAgentSnapMsg *snap) {
    if (!srv || !snap) return;
    VwpBuf frame;
    vwp_buf_init(&frame, 512);
    if (!vwp_encode_agent_snap(&frame, 0u, snap)) {
        vwp_buf_clear(&frame);
        return;
    }
    uint64_t ids[ROSIE_SERVER_MAX_CLIENTS];
    int n_ids = 0;
    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].state == CLI_STATE_READY) {
            ids[n_ids++] = srv->clients[i].conn_id;
        }
    }
    rosie_mutex_unlock(&srv->mu);
    for (int i = 0; i < n_ids; i++) {
        (void)client_send_vwp(srv, ids[i], &frame);
    }
    vwp_buf_clear(&frame);
}

void rosie_server_broadcast_chat_snap(RosieServer *srv, const VwpChatSnapMsg *snap) {
    if (!srv || !snap) return;
    VwpBuf frame;
    vwp_buf_init(&frame, 512);
    if (!vwp_encode_chat_snap(&frame, 0u, snap)) {
        vwp_buf_clear(&frame);
        return;
    }
    uint64_t ids[ROSIE_SERVER_MAX_CLIENTS];
    int n_ids = 0;
    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].state == CLI_STATE_READY) {
            ids[n_ids++] = srv->clients[i].conn_id;
        }
    }
    rosie_mutex_unlock(&srv->mu);
    for (int i = 0; i < n_ids; i++) {
        (void)client_send_vwp(srv, ids[i], &frame);
    }
    vwp_buf_clear(&frame);
}

void rosie_server_get_status(const RosieServer *srv, RosieServerStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!srv) return;
    RosieServer *m = (RosieServer *)srv;
    rosie_mutex_lock(&m->mu);
    out->running = !atomic_load(&srv->stop_flag);
    out->port    = srv->port;
    rosie_strlcpy(out->bind_addr, srv->bind_addr, sizeof(out->bind_addr));
    rosie_strlcpy(out->local_ip, srv->local_ip, sizeof(out->local_ip));
    rosie_strlcpy(out->cert_fingerprint, rosie_tls_server_ctx_fingerprint(srv->tls_ctx),
                  sizeof(out->cert_fingerprint));
    out->total_requests = srv->total_requests;
    rosie_strlcpy(out->last_error, srv->last_error, sizeof(out->last_error));
    int connected = 0, active = 0;
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].state == CLI_STATE_READY) {
            connected++;
            if (srv->clients[i].sess.active) active++;
        }
    }
    out->connected_clients = connected;
    out->active_sessions   = active;
    rosie_mutex_unlock(&m->mu);
}

void rosie_server_stop(RosieServer *srv) {
    if (!srv) return;
    atomic_store(&srv->stop_flag, true);
    srv_thread_join(&srv->io_thread);
    srv_thread_join(&srv->worker_thread);
    rosie_sock_close(srv->listen_fd);
    rosie_tls_server_ctx_destroy(srv->tls_ctx);
    rosie_mutex_destroy(&srv->job_mu);
    rosie_mutex_destroy(&srv->mu);
    rosie_secure_zero(srv->auth_token, sizeof(srv->auth_token));
    free(srv);
}
