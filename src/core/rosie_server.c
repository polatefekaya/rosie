/* Pure C17 Multi-Client TLS 1.3 Binary WebSocket Server. */
#include "rosie_server.h"
#include "rosie_audio_dsp.h"
#include "rosie_base.h"
#include "rosie_codec.h"
#include "rosie_cursor_plane.h"
#include "rosie_history.h"
#include "rosie_net_profile.h"
#include "rosie_net_usb.h"
#include "rosie_pmtud.h"
#include "rosie_pq_session.h"
#include "rosie_pqc.h"
#include "rosie_privacy.h"
#include "rosie_prompt.h"
#include "rosie_spsc_ring.h"
#include "rosie_tls.h"
#include "rosie_udp_media.h"
#include "rosie_video_enc.h"
#include "rosie_vwp.h"
#include "rosie_ws.h"
#if defined(ROSIE_HAS_MTMD) || defined(ROSIE_HAS_LLAMA)
  #include "rosie_gemma_ctx.h"
#endif
#ifdef ROSIE_HAS_OPUS
  #include <opus/opus.h>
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
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <unistd.h>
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

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

typedef struct {
    HANDLE ev;
    HANDLE hrtimer;
} SrvEvent;

static void srv_event_init(SrvEvent *e) {
    e->ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    /* Win10 1803+ sub-millisecond waitable timer eliminates 15.6 ms timer tick stutter at 120 Hz! */
    e->hrtimer = CreateWaitableTimerExW(NULL, NULL, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (!e->hrtimer) {
        e->hrtimer = CreateWaitableTimerW(NULL, FALSE, NULL);
    }
}
static void srv_event_destroy(SrvEvent *e) {
    if (e->hrtimer) { CloseHandle(e->hrtimer); e->hrtimer = NULL; }
    if (e->ev) { CloseHandle(e->ev); e->ev = NULL; }
}
static void srv_event_signal(SrvEvent *e) {
    if (e->ev) SetEvent(e->ev);
}
static void srv_event_wait_us(SrvEvent *e, uint64_t us) {
    if (!e || !e->ev) return;
    if (us == 0ULL) {
        WaitForSingleObject(e->ev, INFINITE);
        return;
    }
    if (e->hrtimer) {
        LARGE_INTEGER due;
        due.QuadPart = -(LONGLONG)(us * 10ULL); /* 100-ns relative intervals */
        if (SetWaitableTimer(e->hrtimer, &due, 0, NULL, NULL, FALSE)) {
            HANDLE hs[2] = { e->ev, e->hrtimer };
            WaitForMultipleObjects(2, hs, FALSE, INFINITE);
            CancelWaitableTimer(e->hrtimer);
            return;
        }
    }
    DWORD ms = (DWORD)((us + 999ULL) / 1000ULL);
    if (ms < 1u) ms = 1u;
    WaitForSingleObject(e->ev, ms);
}
static void srv_event_wait_ms(SrvEvent *e, uint32_t ms) {
    srv_event_wait_us(e, (uint64_t)ms * 1000ULL);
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

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    bool            signaled;
} SrvEvent;

static void srv_event_init(SrvEvent *e) {
    pthread_mutex_init(&e->mu, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&e->cv, &attr);
    pthread_condattr_destroy(&attr);
    e->signaled = false;
}
static void srv_event_destroy(SrvEvent *e) {
    pthread_cond_destroy(&e->cv);
    pthread_mutex_destroy(&e->mu);
}
static void srv_event_signal(SrvEvent *e) {
    pthread_mutex_lock(&e->mu);
    e->signaled = true;
    pthread_cond_signal(&e->cv);
    pthread_mutex_unlock(&e->mu);
}
static void srv_event_wait_us(SrvEvent *e, uint64_t us) {
    pthread_mutex_lock(&e->mu);
    if (!e->signaled) {
        if (us == 0ULL) {
            pthread_cond_wait(&e->cv, &e->mu);
        } else {
            struct timespec ts;
            clock_gettime(CLOCK_MONOTONIC, &ts);
            uint64_t ns = (uint64_t)ts.tv_nsec + us * 1000ULL;
            ts.tv_sec  += (time_t)(ns / 1000000000ULL);
            ts.tv_nsec  = (long)(ns % 1000000000ULL);
            (void)pthread_cond_timedwait(&e->cv, &e->mu, &ts);
        }
    }
    e->signaled = false;
    pthread_mutex_unlock(&e->mu);
}
static void srv_event_wait_ms(SrvEvent *e, uint32_t ms) {
    srv_event_wait_us(e, (uint64_t)ms * 1000ULL);
}
#endif

/* ---------- Server Client & Session Structures ---------- */

#define ROSIE_SERVER_AUTH_DEADLINE_US     (10LL * 1000LL * 1000LL)
#define ROSIE_SERVER_MAX_PENDING_JOBS     32u
#define ROSIE_SERVER_MAX_TX_BYTES         (8u * 1024u * 1024u)
#define ROSIE_SERVER_MAX_TX_FRAMES        256u
#define ROSIE_SERVER_MAX_APPROVALS        16u
#define ROSIE_SERVER_APPROVAL_TTL_US      (120LL * 1000LL * 1000LL)
#define ROSIE_SERVER_APPROVAL_MAX_TRIES   3u

typedef struct ServerOutFrame {
    uint8_t               *data;
    size_t                 len;
    size_t                 sent;
    struct ServerOutFrame *next;
} ServerOutFrame;

typedef struct {
    bool     active;
    uint32_t req_id;
    char     code[8];
    int64_t  expires_us;
    uint8_t  bad_tries;
} PendingApproval;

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
    bool               incognito;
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
    RosiePqSession         pq_pending;
    bool                   pq_pending_active;
    bool                   pq_active;
    uint32_t               pq_outer_seq;
    bool                   is_owner;
    bool                   is_satellite;
    char                   sat_room[48];
    bool                   tls_want_write;
    /* Bounded non-blocking outbound WS queue (drained exclusively by server_io_main) */
    ServerOutFrame        *tx_head;
    ServerOutFrame        *tx_tail;
    ServerOutFrame        *io_cur_tx; /* owned solely by server_io_main */
    size_t                 tx_queued_bytes;
    size_t                 tx_queued_frames;
    /* Slice 4/5: Per-client on-demand live screen, audio & AEAD-UDP fast lane (guarded by srv->screen_mu) */
    bool                   screen_active;
    bool                   screen_paused;
    int64_t                screen_pause_deadline_us;
    bool                   screen_initialized;
    bool                   screen_audio_active;
    bool                   cursor_plane_active;
    RosieCursorDeduper     cursor_dedup;
    uint64_t               screen_win_id;
    RosieScreenStream      screen_stream;
    bool                   udp_configured;
    bool                   udp_peer_ready;
    uint32_t               udp_session_id;
    uint8_t                udp_key[ROSIE_AES256_KEY_BYTES];
    RosieAeadCtx          *udp_aead; /* hardware AES-NI GCM context (owned by ServerClient) */
    uint64_t               udp_tx_seq;
    RosieUdpReplayWin      udp_rx_replay;
    RosieUdpReplayWin      udp_input_dedup;
    RosieUdpReplayWin      udp_game_key_dedup;
    RosieUdpFecAdapt       udp_fec_adapt;
    RosieUdpAddr           udp_peer;
    bool                   udp_peer_is_lan;
    RosieUdpPathTier       udp_path_tier;
    int64_t                udp_last_tier_us;
    uint32_t               udp_mtu_chunk;   /* PMTUD-verified chunk bytes (0 = use path default) */
    uint8_t                udp_net_profile; /* RosieNetProfileId (0=LAN, 1=Remote Wi-Fi, 2=Hotspot/5G) */
    int64_t                udp_last_lan_us;
    /* Automatic zero-config symmetric LAN-UDP hole-punching (opens ufw/firewalld/Windows/macOS!) */
    RosieUdpAddr           udp_punch_addr;
    int                    udp_punch_left;
    int64_t                udp_punch_next_us;
    /* Lock-free atomic bridge so UDP mouse input & IDR NACKs NEVER stall on video encoding! */
    atomic_int             screen_src_x;
    atomic_int             screen_src_y;
    atomic_int             screen_src_w;
    atomic_int             screen_src_h;
    atomic_bool            udp_nack_idr;
    atomic_bool            udp_ack_pending;
    atomic_uint            udp_last_ack_seq;
    atomic_uint            udp_last_ack_dec_us;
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
    JOB_VAULT_QUERY,
    JOB_VAULT_BLOB,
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
    bool               incognito;
    bool               is_owner;
    bool               is_satellite;
    char               device_name[64];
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
    VwpVaultBlobReqMsg blob_req;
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

/* Lock-free cache-line-aligned SPSC ring types for 120 Hz video & 1000 Hz gaming input */
typedef struct {
    VwpScreenFrameMsg frame;
    RosieUdpAddr      peer;
    uint8_t           key[ROSIE_AES256_KEY_BYTES];
    uint32_t          sid;
    uint32_t          chunk_sz;
    uint32_t          fec_grp;
    uint32_t          target_kbps;
    uint32_t          extra_parity;
    uint8_t           net_profile;
} SrvUdpTxItem;

typedef struct {
    RosieUdpAddr peer;
    uint8_t      key[ROSIE_AES256_KEY_BYTES];
    uint32_t     sid;
    uint32_t     frame_seq;
    uint16_t     missing_idx[ROSIE_UDP_NACK_MAX_INDICES];
    uint32_t     missing_count;
} SrvUdpRetxItem;

typedef struct {
    VwpRemoteInputMsg msg;
    int32_t           src_x;
    int32_t           src_y;
    int32_t           src_w;
    int32_t           src_h;
} SrvInputItem;

typedef struct {
    uint8_t kind; /* 1=key, 2=rel_mouse, 3=gamepad, 4=release_all(disconnect) */
    union {
        RosieGameKeyEvent      key;
        RosieGameRelMouseEvent mse;
        RosieGamepadReport     pad;
    } u;
} SrvGameItem;

ROSIE_SPSC_DEFINE(SrvUdpTxRing,   SrvUdpTxItem,   4)
ROSIE_SPSC_DEFINE(SrvUdpRetxRing, SrvUdpRetxItem, 16)
ROSIE_SPSC_DEFINE(SrvInputRing,   SrvInputItem,   32)
ROSIE_SPSC_DEFINE(SrvGameRing,    SrvGameItem,    64)

struct RosieServer {
    RosieServerHooks   hooks;
    RosieTlsServerCtx *tls_ctx;
    RosieSocket        listen_fd;
    int                port;
    char               bind_addr[64];
    char               local_ip[64];

    RosieMutex         mu; /* protects auth_token, pq_pin, approvals[], clients[] table, status counters */
    char               auth_token[128];
    char               pq_pin[128];
    PendingApproval    approvals[ROSIE_SERVER_MAX_APPROVALS];
    uint64_t           next_conn_id;
    uint64_t           total_requests;
    char               last_error[128];
    ServerClient       clients[ROSIE_SERVER_MAX_CLIENTS];

    /* Extensible job queue */
    RosieMutex         job_mu;
    ServerJob         *job_head;
    ServerJob         *job_tail;
    size_t             job_count;

    /* Slice 4/5/8B: Dedicated zero-idle live screen streaming, AEAD-UDP fast lane & 48kHz stereo Opus */
    RosieMutex                 screen_mu;
    RosieMutex                 vdisplay_mu;
    RosieVirtualDisplayManager vdisplay_mgr;
    RosieMicBridge             mic_bridge; /* Owned exclusively by server_io_main -> 0 mutex contention! */
    SrvEvent                   screen_ev;
    atomic_int         screen_subs;
    atomic_int         audio_subs;
    uint32_t           audio_seq;
    RosieMutex         audio_enc_mu;
#ifdef ROSIE_HAS_OPUS
    OpusEncoder       *desk_opus_enc;
    float              desk_opus_ring[240 * 2]; /* 5 ms ultra-low-latency stereo @ 48 kHz accumulator */
    size_t             desk_opus_fill;          /* frames currently buffered (0..239) */
#endif
    uint8_t            video_codec_mask;
    RosieSocket        udp_fd;
    uint16_t           udp_port;
    uint32_t           next_udp_sid;
    SrvThread          screen_thread;

    /* Dedicated zero-idle lock-free SPSC UDP TX pacer (RS-FEC + AES-NI + smooth wire pacing)
     * so GPU capture/encode runs 100% in parallel with STRICTLY SERIALIZED network TX! */
    SrvEvent           udp_tx_ev;
    SrvEvent           udp_tx_space_ev;
    SrvUdpTxRing       udp_tx_ring;
    /* High-priority lock-free SPSC sub-frame NACK retransmission queue drained FIRST on udp_tx_thread. */
    SrvUdpRetxRing     udp_retx_ring;
    SrvThread          udp_tx_thread;

    SrvEvent           input_ev;
    SrvInputRing       input_ring;
    /* Dedicated 64-slot lock-free SPSC gaming input ring (HID held keys, FPS rel mouse, Xbox/DS4). */
    SrvGameRing        game_ring;
    SrvThread          input_thread;

#ifndef _WIN32
    int                wake_pipe[2];
#endif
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
    s->incognito             = false;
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
    if (j->incognito) {
        if (j->edit_selection)   rosie_secure_zero(j->edit_selection, strlen(j->edit_selection));
        if (j->pause_buffer)     rosie_secure_zero(j->pause_buffer, strlen(j->pause_buffer));
        if (j->committed_prefix) rosie_secure_zero(j->committed_prefix, strlen(j->committed_prefix));
        if (j->pcm && j->pcm_len > 0u) rosie_secure_zero(j->pcm, j->pcm_len * sizeof(float));
        rosie_secure_zero(j->cursor_context, sizeof(j->cursor_context));
    }
    free(j->edit_selection);
    free(j->pause_buffer);
    free(j->committed_prefix);
    free(j->llm_sys);
    free(j->llm_user);
    free(j->llm_img);
    vwp_vault_blob_req_clear(&j->blob_req);
    free(j->pcm);
    cancel_tok_unref(j->cancel_tok);
    free(j);
}

/* ---------- Non-blocking I/O Wakeup & Bounded Outbound Send Queue ---------- */

static void srv_wake_init(RosieServer *srv) {
#ifndef _WIN32
    srv->wake_pipe[0] = -1;
    srv->wake_pipe[1] = -1;
    if (pipe(srv->wake_pipe) == 0) {
        for (int k = 0; k < 2; k++) {
            int fl = fcntl(srv->wake_pipe[k], F_GETFL, 0);
            if (fl >= 0) (void)fcntl(srv->wake_pipe[k], F_SETFL, fl | O_NONBLOCK);
            int fdfl = fcntl(srv->wake_pipe[k], F_GETFD, 0);
            if (fdfl >= 0) (void)fcntl(srv->wake_pipe[k], F_SETFD, fdfl | FD_CLOEXEC);
        }
    }
#else
    (void)srv;
#endif
}

static void srv_wake_signal(RosieServer *srv) {
#ifndef _WIN32
    if (!srv || srv->wake_pipe[1] < 0) return;
    uint8_t b = 1u;
    ssize_t rc = write(srv->wake_pipe[1], &b, 1u);
    (void)rc;
#else
    (void)srv;
#endif
}

#ifndef _WIN32
static void srv_wake_drain(RosieServer *srv) {
    if (!srv || srv->wake_pipe[0] < 0) return;
    uint8_t buf[64];
    while (read(srv->wake_pipe[0], buf, sizeof(buf)) > 0) {}
}
#endif

static void srv_wake_close(RosieServer *srv) {
#ifndef _WIN32
    if (!srv) return;
    if (srv->wake_pipe[0] >= 0) { close(srv->wake_pipe[0]); srv->wake_pipe[0] = -1; }
    if (srv->wake_pipe[1] >= 0) { close(srv->wake_pipe[1]); srv->wake_pipe[1] = -1; }
#else
    (void)srv;
#endif
}

static void out_frame_free_list(ServerOutFrame *head) {
    while (head) {
        ServerOutFrame *next = head->next;
        if (head->data && head->len > 0u) {
            rosie_secure_zero(head->data, head->len);
        }
        free(head->data);
        free(head);
        head = next;
    }
}

/* Caller MUST hold cli->send_mu. Never performs blocking network I/O. */
static bool client_enqueue_ws_locked(ServerClient *cli, uint8_t opcode,
                                     const uint8_t *payload, size_t payload_len) {
    if (!cli || !cli->tls) return false;
    if (cli->tx_queued_frames >= ROSIE_SERVER_MAX_TX_FRAMES) return false;
    size_t max_len = payload_len + 16u;
    if (max_len > ROSIE_SERVER_MAX_TX_BYTES ||
        cli->tx_queued_bytes > ROSIE_SERVER_MAX_TX_BYTES - max_len) {
        return false;
    }
    ServerOutFrame *f = (ServerOutFrame *)calloc(1, sizeof(*f));
    if (!f) return false;
    f->data = (uint8_t *)malloc(max_len);
    if (!f->data) {
        free(f);
        return false;
    }
    size_t n = rosie_ws_encode_frame(f->data, max_len, opcode, false, payload, payload_len);
    if (n == 0u) {
        free(f->data);
        free(f);
        return false;
    }
    f->len = n;
    if (cli->tx_tail) cli->tx_tail->next = f;
    else cli->tx_head = f;
    cli->tx_tail = f;
    cli->tx_queued_bytes  += n;
    cli->tx_queued_frames += 1u;
    return true;
}

/* Caller MUST hold cli->send_mu. Wraps in PQ_ENC when active, then enqueues (non-blocking). */
static bool client_send_vwp_locked(ServerClient *cli, const VwpBuf *frame, bool allow_pq_wrap) {
    if (!cli || !cli->tls || !frame || frame->len == 0u) return false;
    if (allow_pq_wrap && cli->pq_active) {
        VwpBuf wrapped;
        vwp_buf_init(&wrapped, frame->len + 64u);
        uint32_t oseq = ++cli->pq_outer_seq;
        bool ok = rosie_pq_session_wrap_frame(&cli->pq, oseq, frame->data, frame->len, &wrapped) &&
                  client_enqueue_ws_locked(cli, ROSIE_WS_OP_BINARY, wrapped.data, wrapped.len);
        if (wrapped.data && wrapped.len > 0u) rosie_secure_zero(wrapped.data, wrapped.len);
        vwp_buf_clear(&wrapped);
        return ok;
    }
    return client_enqueue_ws_locked(cli, ROSIE_WS_OP_BINARY, frame->data, frame->len);
}

static bool client_send_vwp(RosieServer *srv, uint64_t conn_id, const VwpBuf *frame) {
    if (!srv || !frame || frame->len == 0u) return false;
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
    /* Release srv->mu immediately before PQ encryption & queue append (zero I/O under srv->mu!). */
    rosie_mutex_unlock(&srv->mu);
    bool ok = client_send_vwp_locked(cli, frame, true);
    rosie_mutex_unlock(&cli->send_mu);
    if (ok) srv_wake_signal(srv);
    return ok;
}

static void client_send_vwp_direct(ServerClient *cli, const VwpBuf *frame) {
    if (!cli || !frame || frame->len == 0u) return;
    rosie_mutex_lock(&cli->send_mu);
    (void)client_send_vwp_locked(cli, frame, true);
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
        bool ok = false;
        if (srv->hooks.chat_op_stream) {
            StreamDeltaCtx dctx = { .srv = srv, .conn_id = j->conn_id, .session_seq = j->session_seq };
            ok = srv->hooks.chat_op_stream((VwpChatOp)j->chat_op, j->lang,
                                           j->llm_user ? j->llm_user : "", &rep,
                                           on_pipeline_delta, &dctx, srv->hooks.userdata);
        } else if (srv->hooks.chat_op) {
            ok = srv->hooks.chat_op((VwpChatOp)j->chat_op, j->lang,
                                    j->llm_user ? j->llm_user : "", &rep, srv->hooks.userdata);
        }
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

    if (j->kind == JOB_VAULT_BLOB) {
        VwpBuf frame;
        vwp_buf_init(&frame, 2048);
        VwpVaultBlobRespMsg resp;
        memset(&resp, 0, sizeof(resp));
        resp.req_id = j->blob_req.req_id;
        resp.op     = j->blob_req.op;
        if (srv->hooks.vault_blob) {
            resp.ok = srv->hooks.vault_blob(&j->blob_req, &resp, srv->hooks.userdata);
        } else {
            rosie_strlcpy(resp.meta_json, "{\"error\":\"Vault blob service unavailable\"}", sizeof(resp.meta_json));
        }
        if (vwp_encode_vault_blob_resp(&frame, j->session_seq, &resp)) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        vwp_vault_blob_resp_clear(&resp);
        vwp_buf_clear(&frame);
        rosie_mutex_lock(&srv->mu);
        srv->total_requests++;
        rosie_mutex_unlock(&srv->mu);
        rosie_config_clear(&cfg);
        return;
    }

    if (j->kind == JOB_VAULT_QUERY) {
        VwpBuf frame;
        vwp_buf_init(&frame, 2048);
        const size_t kResCap = 65536u;
        char *res_buf = (char *)calloc(1u, kResCap);
        bool ok = false;
        if (res_buf && srv->hooks.vault_query) {
            ok = srv->hooks.vault_query(j->llm_user ? j->llm_user : "",
                                        res_buf, kResCap, srv->hooks.userdata);
        }
        VwpVaultRespMsg vr;
        memset(&vr, 0, sizeof(vr));
        vr.req_id  = j->req_id;
        vr.ok      = ok;
        vr.results = res_buf ? res_buf : "";
        if (vwp_encode_vault_resp(&frame, j->session_seq, &vr)) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        if (res_buf) {
            rosie_secure_zero(res_buf, strlen(res_buf));
            free(res_buf);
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
                if (!srv->hooks.transcribe_audio && !j->incognito) {
                    fprintf(stderr, "rosie: net preview done in %.0f ms (commit=%d)\n",
                            ms, j->commit_phrase ? 1 : 0);
                    fflush(stderr);
                }
            }
            if (j->incognito && raw) rosie_secure_zero(raw, strlen(raw));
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

        if (!srv->hooks.transcribe_audio && !j->incognito) {
            double bg_ms = (double)(rosie_time_monotonic_us() - bg_t0) / 1000.0;
            fprintf(stderr, "rosie: net bg chunk [%s] done in %.0f ms (polish=%.0f ms)\n",
                    j->chunk_reason ? j->chunk_reason : "pause", bg_ms, polish_ms);
            fflush(stderr);
        }
        if (j->incognito && chunk_clean) rosie_secure_zero(chunk_clean, strlen(chunk_clean));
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

    /* Remote companion mic voice enrollment (`app_profile = "@enroll:<profileName>"`).
     * Strictly owner-authenticated and non-satellite; bypasses ASR/cleanup/history completely! */
    if (strncmp(j->app_profile, "@enroll:", 8u) == 0) {
        char detail[192] = "";
        size_t n_enr = 0u;
        if (!j->is_owner || j->is_satellite) {
            rosie_strlcpy(detail, "ERR:Owner connection required for voice enrollment", sizeof(detail));
        } else if (!srv->hooks.enroll_speaker_pcm) {
            rosie_strlcpy(detail, "ERR:Voice enrollment not available on host", sizeof(detail));
        } else if (!j->pcm || j->pcm_len < 16000u) {
            rosie_strlcpy(detail, "ERR:Recording too short; speak for 3 to 5 seconds", sizeof(detail));
        } else {
            const char *target_name = j->app_profile + 8;
            if (!*target_name) target_name = "You";
            n_enr = srv->hooks.enroll_speaker_pcm(target_name, j->pcm, j->pcm_len,
                                                  detail, sizeof(detail), srv->hooks.userdata);
            if (!detail[0]) {
                if (n_enr > 0u) {
                    snprintf(detail, sizeof(detail), "OK:%zu", n_enr);
                } else {
                    rosie_strlcpy(detail, "ERR:Could not extract clear voice sample; speak closer to mic",
                                  sizeof(detail));
                }
            }
        }
        VwpFinalMsg fm;
        memset(&fm, 0, sizeof(fm));
        fm.action     = (n_enr > 0u) ? (uint8_t)ROSIE_PIPE_DELIVER : (uint8_t)ROSIE_PIPE_EMPTY;
        fm.final_text = detail;
        fm.paste_text = detail;
        if (vwp_encode_final(&frame, j->session_seq, &fm)) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        if (vwp_encode_stage(&frame, j->session_seq, VWP_STAGE_DONE, 0, "")) {
            client_send_vwp(srv, j->conn_id, &frame);
        }
        free(j->committed_prefix);
        j->committed_prefix = NULL;
        vwp_buf_clear(&frame);
        rosie_config_clear(&cfg);
        return;
    }

    /* Strip optional "@trusted" suffix from app_profile (honored ONLY for owner non-satellite links). */
    char clean_profile[32] = "";
    bool device_trusted_owner = false;
    rosie_strlcpy(clean_profile, j->app_profile, sizeof(clean_profile));
    char *tsuf = strstr(clean_profile, "@trusted");
    if (tsuf) {
        *tsuf = '\0';
        if (j->is_owner && !j->is_satellite) device_trusted_owner = true;
    }
    const char *eff_profile = clean_profile[0] ? clean_profile : "prose";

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

    /* Run biometric speaker ID on full remote session audio BEFORE sending VWP_MSG_FINAL so
     * any follow-up VWP_CHAT_OP_TURN immediately inherits the verified speaker identity! */
    if (!j->incognito && j->pcm && j->pcm_len >= 16000u && srv->hooks.on_remote_voice_audio) {
        bool is_chat_sess = (strcmp(eff_profile, "chat") == 0);
        srv->hooks.on_remote_voice_audio(j->pcm, j->pcm_len,
                                         j->is_owner && !j->is_satellite,
                                         device_trusted_owner,
                                         is_chat_sess,
                                         j->device_name,
                                         srv->hooks.userdata);
    }

    if (tail_pcm && tail_len > 0 && !atomic_load(cancel_ptr)) {
        pcm_chunk_rms_peak(tail_pcm, tail_len, &final_rms, &final_pk);
        if (rosie_pipeline_has_speech(tail_pcm, tail_len, 16000, &cfg)) {
            raw = run_transcribe(
                srv, &cfg, tail_pcm, tail_len, j->lang, eff_profile, prev_ctx, j->is_edit,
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
        char *tp = rosie_pipeline_polish_chunk(&cfg, raw, eff_profile, llm, on_pipeline_delta, &dctx, &tail_send);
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
        .app_profile      = eff_profile,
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

    /* Record delivered dictation in shared server [history] (NEVER when VWP_FLAG_INCOGNITO set!) */
    if (!j->incognito && pres.action == ROSIE_PIPE_DELIVER && pres.final_text && *pres.final_text &&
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

    if (!srv->hooks.transcribe_audio && !j->incognito) {
        double total_ms = (double)(rosie_time_monotonic_us() - final_t0) / 1000.0;
        (void)final_pk;
        (void)tail_len;
        fprintf(stderr, "rosie: net final done in %.0f ms (desktop=%d)\n",
                total_ms, delivered_desktop ? 1 : 0);
        fflush(stderr);
    }

    if (j->incognito) {
        if (pres.final_text) rosie_secure_zero(pres.final_text, strlen(pres.final_text));
        if (pres.paste_text) rosie_secure_zero(pres.paste_text, strlen(pres.paste_text));
        if (pres.new_pause_buffer) {
            rosie_secure_zero(pres.new_pause_buffer, strlen(pres.new_pause_buffer));
        }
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

static void server_apply_vdisplay_output(RosieServer *srv, const char *output_name) {
    if (!srv) return;
    if (srv->hooks.screen_capture && srv->hooks.screen_capture->set_target_output) {
        srv->hooks.screen_capture->set_target_output(srv->hooks.screen_capture->ctx, output_name);
    }
    if (srv->hooks.on_target_output_changed) {
        srv->hooks.on_target_output_changed(output_name, srv->hooks.userdata);
    }
}

static void server_push_game_release_all(RosieServer *srv) {
    if (!srv || !srv->hooks.game_input) return;
    SrvGameItem ev;
    memset(&ev, 0, sizeof(ev));
    ev.kind = 4u;
    (void)SrvGameRing_try_push(&srv->game_ring, &ev);
    srv_event_signal(&srv->input_ev);
}

static void server_on_gamepad_rumble(const RosieRumbleMsg *rmb, void *ud) {
    RosieServer *srv = (RosieServer *)ud;
    if (!srv || !rmb || srv->udp_fd == ROSIE_INVALID_SOCKET) return;
    uint8_t pt[ROSIE_GAME_RMB_WIRE_BYTES];
    if (!rosie_game_encode_rumble(rmb, pt)) return;

    RosieUdpAddr peer;
    uint8_t      pkt[ROSIE_UDP_MAX_PACKET];
    size_t       pkt_len = 0u;
    memset(&peer, 0, sizeof(peer));

    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        ServerClient *c = &srv->clients[i];
        if (c->in_use && c->state == CLI_STATE_READY && c->is_owner && !c->is_satellite &&
            c->udp_configured && c->udp_peer_ready && c->udp_session_id != 0u) {
            uint64_t nseq = ++c->udp_tx_seq;
            pkt_len = c->udp_aead
                ? rosie_udp_seal_ctx(c->udp_aead, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_RUMBLE,
                                     c->udp_session_id, nseq, pt, sizeof(pt), pkt, sizeof(pkt))
                : rosie_udp_seal(c->udp_key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_RUMBLE,
                                 c->udp_session_id, nseq, pt, sizeof(pt), pkt, sizeof(pkt));
            peer = c->udp_peer;
            break;
        }
    }
    rosie_mutex_unlock(&srv->mu);

    if (pkt_len > 0u && peer.valid) {
        (void)rosie_udp_sendto(srv->udp_fd, &peer, pkt, pkt_len);
    }
}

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
    c->pq_pending_active = false;
    rosie_pq_session_clear(&c->pq);
    rosie_pq_session_clear(&c->pq_pending);
    ServerOutFrame *q_head = c->tx_head;
    c->tx_head = c->tx_tail = NULL;
    c->tx_queued_bytes = 0u;
    c->tx_queued_frames = 0u;
    ServerOutFrame *cur_tx = c->io_cur_tx;
    c->io_cur_tx = NULL;
    rosie_mutex_unlock(&c->send_mu);
    atomic_store(&c->sess.cancel, true);
    session_clear_all(&c->sess);
    c->is_owner     = false;
    c->is_satellite = false;
    c->sat_room[0]  = '\0';
    rosie_mutex_lock(&srv->screen_mu);
    bool had_screen = c->screen_active || c->screen_paused;
    c->screen_paused = false;
    c->screen_pause_deadline_us = 0;
    if (c->screen_active) {
        c->screen_active = false;
        atomic_fetch_sub(&srv->screen_subs, 1);
    }
    bool disable_audio = false;
    if (c->screen_audio_active) {
        c->screen_audio_active = false;
        if (atomic_fetch_sub(&srv->audio_subs, 1) == 1) disable_audio = true;
    }
    if (c->screen_initialized) {
        rosie_screen_stream_clear(&c->screen_stream);
        c->screen_initialized = false;
    }
    c->screen_win_id  = 0u;
    c->udp_configured = false;
    c->udp_peer_ready = false;
    c->udp_peer_is_lan = false;
    c->udp_punch_left = 0;
    c->udp_session_id = 0u;
    rosie_aead_free(c->udp_aead);
    c->udp_aead = NULL;
    rosie_secure_zero(c->udp_key, sizeof(c->udp_key));
    memset(&c->udp_peer, 0, sizeof(c->udp_peer));
    memset(&c->udp_punch_addr, 0, sizeof(c->udp_punch_addr));
    rosie_udp_replay_reset(&c->udp_rx_replay);
    rosie_mutex_unlock(&srv->screen_mu);
    if (disable_audio && srv->hooks.desktop_audio_toggle) {
        srv->hooks.desktop_audio_toggle(false, srv->hooks.userdata);
    }
    if (had_screen) {
        server_push_game_release_all(srv);
    }
    c->in_use = false;
    rosie_mutex_unlock(&srv->mu);

    if (had_screen && srv->hooks.virtual_display) {
        rosie_mutex_lock(&srv->vdisplay_mu);
        rosie_vdisplay_mgr_release(&srv->vdisplay_mgr);
        server_apply_vdisplay_output(srv, rosie_vdisplay_mgr_active_output(&srv->vdisplay_mgr));
        rosie_mutex_unlock(&srv->vdisplay_mu);
    }

    out_frame_free_list(cur_tx);
    out_frame_free_list(q_head);

    if (was_ready && !srv->hooks.transcribe_audio) {
        fprintf(stderr, "rosie: net client disconnected (%s)\n", peer_copy);
        fflush(stderr);
    }
    (void)dev_copy;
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

static bool srv_is_allowed_agent_cmd(const char *cmd) {
    if (!cmd || !*cmd) return false;
    /* Explicitly excludes "approve": Tier-2 approvals MUST arrive via VWP_MSG_APPROVAL_RESP
     * with a matching pending req_id and constant-time verified confirmation code. */
    static const char *const kAllowed[] = {
        "run", "chat", "steer", "reply", "pause", "resume",
        "stop", "cancel", "next", "look-cursor",
        "chat-start", "chat-end", "chat-input", "deny"
    };
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(kAllowed); i++) {
        if (rosie_str_ieq(cmd, kAllowed[i])) return true;
    }
    return false;
}

static bool srv_str_has_ctrl(const char *s) {
    if (!s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p == '\r' || *p == '\n' || *p < 0x20u || *p == 0x7Fu) {
            if (*p != '\t') return true;
        }
    }
    return false;
}

static bool handle_vwp_message_ex(RosieServer *srv, ServerClient *cli,
                                  const uint8_t *msg, size_t len, bool from_pq) {
    if (!srv || !cli || !msg) return false;
    VwpHeader hdr;
    if (!vwp_decode_header(msg, len, &hdr)) return false;
    const uint8_t *payload = msg + VWP_HDR_SIZE;
    size_t         plen    = len - VWP_HDR_SIZE;

    VwpBuf out;
    vwp_buf_init(&out, 256);

    /* C-03 / M69 #1: Once PQ-E2EE is active, NEVER accept any unencrypted frame (including
     * plaintext VWP_MSG_PQ_INIT!). Only VWP_MSG_PQ_ENC is permitted on the wire. */
    if (!from_pq && cli->pq_active && hdr.type != VWP_MSG_PQ_ENC) {
        vwp_buf_clear(&out);
        return false;
    }

    /* Unwrap outer PQ-E2EE frame (allowed both pre-AUTH for encrypted AUTH and post-AUTH). */
    if (hdr.type == VWP_MSG_PQ_ENC) {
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

    /* 1-RTT Hybrid X25519 + ML-KEM-768 Handshake / Encrypted Rekey.
     * - Initial handshake: allowed pre-AUTH or post-AUTH ONLY when !cli->pq_active && !from_pq.
     * - Rekey: allowed ONLY inside decrypted VWP_MSG_PQ_ENC (from_pq && cli->pq_active).
     * NEVER resets cli->pq_active; stages new keys in cli->pq_pending and swaps atomically. */
    if (hdr.type == VWP_MSG_PQ_INIT) {
        if (cli->pq_active != from_pq) {
            vwp_buf_clear(&out);
            return false;
        }
        if (plen == 0u) {
            uint8_t srv_pk[ROSIE_HYBRID_PK_BYTES];
            uint8_t srv_nonce[ROSIE_PQ_NONCE_BYTES];
            rosie_mutex_lock(&cli->send_mu);
            bool init_ok = rosie_pq_session_server_init(&cli->pq_pending, srv_pk, srv_nonce);
            cli->pq_pending_active = init_ok;
            rosie_mutex_unlock(&cli->send_mu);
            if (!init_ok || !vwp_encode_pq_init_server(&out, hdr.seq, srv_pk, srv_nonce)) {
                rosie_secure_zero(srv_pk, sizeof(srv_pk));
                rosie_secure_zero(srv_nonce, sizeof(srv_nonce));
                vwp_buf_clear(&out);
                return false;
            }
            /* Uses current PQ key when rekeying (from_pq==true), or raw during initial handshake. */
            client_send_vwp_direct(cli, &out);
            rosie_secure_zero(srv_pk, sizeof(srv_pk));
            rosie_secure_zero(srv_nonce, sizeof(srv_nonce));
            vwp_buf_clear(&out);
            return true;
        }
        VwpPqInitMsg pq_msg;
        if (!vwp_decode_pq_init(payload, plen, &pq_msg) ||
            pq_msg.kind != (uint8_t)VWP_PQ_INIT_CLIENT ||
            pq_msg.data_len != VWP_PQ_CT_BYTES) {
            vwp_buf_clear(&out);
            return false;
        }
        char pin_copy[128];
        rosie_mutex_lock(&srv->mu);
        const char *pin_src = srv->pq_pin[0] ? srv->pq_pin : srv->auth_token;
        rosie_strlcpy(pin_copy, pin_src, sizeof(pin_copy));
        rosie_mutex_unlock(&srv->mu);

        const char *srv_fp = rosie_tls_server_ctx_fingerprint(srv->tls_ctx);
        size_t srv_fp_len = srv_fp ? strlen(srv_fp) : 0u;

        rosie_mutex_lock(&cli->send_mu);
        bool fin_ok = cli->pq_pending_active &&
                      rosie_pq_session_server_finish_ex(&cli->pq_pending, pq_msg.data, pq_msg.nonce,
                                                        pin_copy, (const uint8_t *)srv_fp, srv_fp_len);
        if (fin_ok) {
            rosie_pq_session_clear(&cli->pq);
            cli->pq = cli->pq_pending;
            rosie_pq_session_clear(&cli->pq_pending);
            cli->pq_pending_active = false;
            cli->pq_active = true;
            cli->pq_outer_seq = 0u;
        } else {
            rosie_pq_session_clear(&cli->pq_pending);
            cli->pq_pending_active = false;
        }
        rosie_mutex_unlock(&cli->send_mu);
        rosie_secure_zero(pin_copy, sizeof(pin_copy));
        if (!fin_ok) {
            vwp_buf_clear(&out);
            return false;
        }
        /* For encrypted rekey, emit an empty PQ_INIT ACK under the new session key so the peer
         * can immediately commit RX key rotation and wipe its previous session key. */
        if (from_pq && vwp_encode_simple(&out, VWP_MSG_PQ_INIT, 0u, hdr.seq)) {
            client_send_vwp_direct(cli, &out);
        }
        vwp_buf_clear(&out);
        return true;
    }

    /* Unauthenticated clients may ONLY send AUTH or PING (encrypted under PQ or legacy plaintext
     * when !srv->hooks.require_pq). */
    if (cli->state == CLI_STATE_AUTH_WAIT) {
        if (srv->hooks.require_pq && !from_pq) {
            vwp_buf_clear(&out);
            return false;
        }
        if (hdr.type == VWP_MSG_PING) {
            int64_t cus = 0;
            if (vwp_decode_ping(payload, plen, &cus) &&
                vwp_encode_pong(&out, hdr.seq, cus, rosie_time_wall_secs() * 1000)) {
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
                client_send_vwp_direct(cli, &out);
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
        hm.ext_caps     = (uint8_t)((srv->hooks.screen_capture ? VWP_EXT_CAP_SCREEN : 0u) |
                                    (srv->hooks.remote_input ? VWP_EXT_CAP_REMOTE_INPUT : 0u) |
                                    ((srv->video_codec_mask & VWP_SCODEC_BIT_H264) ? VWP_EXT_CAP_H264 : 0u) |
                                    ((srv->video_codec_mask & VWP_SCODEC_BIT_HEVC) ? VWP_EXT_CAP_HEVC : 0u) |
                                    ((srv->video_codec_mask & VWP_SCODEC_BIT_AV1)  ? VWP_EXT_CAP_AV1  : 0u) |
                                    ((srv->udp_fd != ROSIE_INVALID_SOCKET && srv->udp_port > 0u) ? VWP_EXT_CAP_UDP_MEDIA : 0u) |
                                    (srv->hooks.desktop_audio_toggle ? VWP_EXT_CAP_DESKTOP_AUDIO : 0u) |
                                    ((srv->hooks.clipboard_get || srv->hooks.clipboard_set) ? VWP_EXT_CAP_CLIPBOARD : 0u));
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
        cli->is_owner = true;
        cli->state    = CLI_STATE_READY;
        rosie_mutex_unlock(&srv->mu);

        if (vwp_encode_hello(&out, hdr.seq, &hm)) {
            client_send_vwp_direct(cli, &out);
        }
        rosie_config_clear(&cfg);
        vwp_buf_clear(&out);

        if (!srv->hooks.transcribe_audio) {
            fprintf(stderr, "rosie: net client connected (%s, pq=%d)\n",
                    cli->peer_ip, cli->pq_active ? 1 : 0);
            fflush(stderr);
        }
        return true;
    }

    if (srv->hooks.require_pq && !from_pq) {
        vwp_buf_clear(&out);
        return false;
    }

    /* Authenticated message dispatch */
    switch ((VwpMsgType)hdr.type) {
        case VWP_MSG_SAT_HELLO: {
            VwpSatHelloMsg sh;
            if (!vwp_decode_sat_hello(payload, plen, &sh)) break;
            rosie_mutex_lock(&srv->mu);
            cli->is_satellite = true;
            /* Satellites are ambient room devices, never privileged owner controllers. */
            cli->is_owner     = false;
            rosie_strlcpy(cli->sat_room, sh.room[0] ? sh.room : "default", sizeof(cli->sat_room));
            if (sh.room[0]) {
                rosie_strlcpy(cli->device_name, sh.room, sizeof(cli->device_name));
            }
            rosie_mutex_unlock(&srv->mu);

            fprintf(stderr, "rosie-satellite: paired hw=%s (pq=%d)\n",
                    sh.hw_class[0] ? sh.hw_class : "unknown",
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
            if (!cli->is_owner || cli->is_satellite || !cli->pq_active) {
                rosie_secure_zero(&aresp, sizeof(aresp));
                if (vwp_encode_error(&out, hdr.seq, 403,
                                     "Privileged PQ-E2EE owner role required for approval")) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }
            bool matched = false;
            bool code_bad = false;
            int64_t now_us = rosie_time_monotonic_us();
            rosie_mutex_lock(&srv->mu);
            for (size_t i = 0; i < ROSIE_SERVER_MAX_APPROVALS; i++) {
                PendingApproval *pa = &srv->approvals[i];
                if (!pa->active) continue;
                if (now_us >= pa->expires_us) {
                    pa->active = false;
                    rosie_secure_zero(pa->code, sizeof(pa->code));
                    continue;
                }
                if (aresp.req_id != 0u && pa->req_id == aresp.req_id) {
                    if (aresp.approved) {
                        if (pa->code[0] != '\0' && rosie_tls_const_time_eq(aresp.code, pa->code)) {
                            matched = true;
                            pa->active = false;
                            rosie_secure_zero(pa->code, sizeof(pa->code));
                        } else {
                            code_bad = true;
                            pa->bad_tries++;
                            if (pa->bad_tries >= ROSIE_SERVER_APPROVAL_MAX_TRIES) {
                                pa->active = false;
                                rosie_secure_zero(pa->code, sizeof(pa->code));
                            }
                        }
                    } else {
                        /* Denying an active pending req_id does not require the code; consume it. */
                        matched = true;
                        pa->active = false;
                        rosie_secure_zero(pa->code, sizeof(pa->code));
                    }
                    break;
                }
            }
            rosie_mutex_unlock(&srv->mu);

            if (!matched) {
                rosie_secure_zero(&aresp, sizeof(aresp));
                if (vwp_encode_error(&out, hdr.seq, 403,
                                     code_bad ? "Invalid approval confirmation code"
                                              : "No matching pending approval request")) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }
            if (srv->hooks.agent_cmd) {
                char req_id_arg[24];
                snprintf(req_id_arg, sizeof(req_id_arg), "%u", (unsigned)aresp.req_id);
                (void)srv->hooks.agent_cmd(aresp.approved ? "approve" : "deny",
                                           req_id_arg, srv->hooks.userdata);
            }
            rosie_secure_zero(&aresp, sizeof(aresp));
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
            cli->sess.incognito        = (hdr.flags & VWP_FLAG_INCOGNITO) != 0;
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
                        bj->incognito        = cli->sess.incognito;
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
                    pj->incognito     = cli->sess.incognito;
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
                    fj->incognito        = cli->sess.incognito;
                    fj->is_owner         = cli->is_owner;
                    fj->is_satellite     = cli->is_satellite;
                    rosie_strlcpy(fj->device_name, cli->device_name, sizeof(fj->device_name));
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
            if (!cli->is_owner || cli->is_satellite || !cli->pq_active) {
                if (vwp_encode_error(&out, hdr.seq, 403,
                                     "Privileged PQ-E2EE owner role required for agent commands")) {
                    client_send_vwp_direct(cli, &out);
                }
                vwp_agent_cmd_clear(&acmd);
                break;
            }
            if (!srv_is_allowed_agent_cmd(acmd.cmd) ||
                srv_str_has_ctrl(acmd.cmd) ||
                srv_str_has_ctrl(acmd.arg)) {
                if (vwp_encode_error(&out, hdr.seq, 403,
                                     "Disallowed or malformed remote agent command")) {
                    client_send_vwp_direct(cli, &out);
                }
                vwp_agent_cmd_clear(&acmd);
                break;
            }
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

        case VWP_MSG_VAULT_QUERY: {
            VwpVaultQueryMsg vq;
            if (!vwp_decode_vault_query(payload, plen, &vq)) break;
            if (!cli->is_owner || cli->is_satellite) {
                VwpVaultRespMsg deny_vr = { .req_id = vq.req_id, .ok = false, .results = "Owner role required" };
                if (vwp_encode_vault_resp(&out, hdr.seq, &deny_vr)) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }
            ServerJob *vj = (ServerJob *)calloc(1, sizeof(*vj));
            if (vj) {
                vj->kind        = JOB_VAULT_QUERY;
                vj->conn_id     = cli->conn_id;
                vj->session_seq = hdr.seq;
                vj->req_id      = vq.req_id;
                vj->llm_user    = rosie_strdup(vq.query);
                if (!job_enqueue(srv, vj)) {
                    job_free(vj);
                    VwpVaultRespMsg busy_vr = { .req_id = vq.req_id, .ok = false, .results = "" };
                    if (vwp_encode_vault_resp(&out, hdr.seq, &busy_vr)) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            }
            break;
        }

        case VWP_MSG_VAULT_BLOB_REQ: {
            VwpVaultBlobReqMsg br;
            if (!vwp_decode_vault_blob_req(payload, plen, &br)) break;
            if (!cli->is_owner || cli->is_satellite) {
                VwpVaultBlobRespMsg deny;
                memset(&deny, 0, sizeof(deny));
                deny.req_id = br.req_id;
                deny.op     = br.op;
                deny.ok     = false;
                rosie_strlcpy(deny.meta_json, "{\"error\":\"Owner role required\"}", sizeof(deny.meta_json));
                if (vwp_encode_vault_blob_resp(&out, hdr.seq, &deny)) {
                    client_send_vwp_direct(cli, &out);
                }
                vwp_vault_blob_req_clear(&br);
                break;
            }
            ServerJob *bj = (ServerJob *)calloc(1, sizeof(*bj));
            if (bj) {
                bj->kind        = JOB_VAULT_BLOB;
                bj->conn_id     = cli->conn_id;
                bj->session_seq = hdr.seq;
                bj->req_id      = br.req_id;
                bj->blob_req    = br; /* transfers ownership of br.data */
                if (!job_enqueue(srv, bj)) {
                    vwp_vault_blob_req_clear(&bj->blob_req);
                    job_free(bj);
                    VwpVaultBlobRespMsg busy;
                    memset(&busy, 0, sizeof(busy));
                    busy.req_id = br.req_id;
                    busy.op     = br.op;
                    busy.ok     = false;
                    rosie_strlcpy(busy.meta_json, "{\"error\":\"Server busy\"}", sizeof(busy.meta_json));
                    if (vwp_encode_vault_blob_resp(&out, hdr.seq, &busy)) {
                        client_send_vwp_direct(cli, &out);
                    }
                }
            } else {
                vwp_vault_blob_req_clear(&br);
            }
            break;
        }

        case VWP_MSG_SCREEN_CTRL: {
            VwpScreenCtrlMsg sc;
            if (!vwp_decode_screen_ctrl(payload, plen, &sc)) break;
            if (!cli->is_owner || cli->is_satellite || !srv->hooks.screen_capture) break;

            if (sc.op == (uint8_t)VWP_SCTRL_LIST_WINDOWS) {
                VwpScreenWindowsMsg wm;
                memset(&wm, 0, sizeof(wm));
                if (srv->hooks.screen_capture->list_windows) {
                    (void)srv->hooks.screen_capture->list_windows(srv->hooks.screen_capture->ctx, &wm);
                }
                if (vwp_encode_screen_windows(&out, hdr.seq, &wm)) {
                    client_send_vwp_direct(cli, &out);
                }
                break;
            }

            bool stop_audio_hw = false;
            bool vd_do_stop    = false;
            bool vd_do_acquire = false;
            bool vd_is_new     = false;
            bool vd_native     = false;
            uint16_t vd_max_dim = 0u;
            uint16_t vd_cli_w   = 0u;
            uint16_t vd_cli_h   = 0u;
            uint8_t  vd_fps     = 0u;
            uint8_t  vd_dmode   = 0u;
            rosie_mutex_lock(&srv->screen_mu);
            if (sc.op == (uint8_t)VWP_SCTRL_STOP) {
                if (cli->screen_active) {
                    cli->screen_active = false;
                    vd_do_stop = true;
                    atomic_fetch_sub(&srv->screen_subs, 1);
                } else if (cli->screen_paused) {
                    vd_do_stop = true;
                }
                cli->screen_paused = false;
                cli->screen_pause_deadline_us = 0;
                if (cli->screen_audio_active) {
                    cli->screen_audio_active = false;
                    if (atomic_fetch_sub(&srv->audio_subs, 1) == 1) stop_audio_hw = true;
                }
                if (cli->screen_initialized) {
                    rosie_screen_stream_clear(&cli->screen_stream);
                    cli->screen_initialized = false;
                }
                cli->udp_peer_ready  = false;
                cli->udp_peer_is_lan = false;
                cli->udp_path_tier   = ROSIE_UDP_PATH_WAN;
                cli->udp_last_tier_us = 0;
                cli->udp_mtu_chunk   = 0u;
                cli->udp_net_profile = 0u;
                cli->udp_last_lan_us = 0;
                cli->udp_punch_left  = 0;
                cli->udp_configured  = false;
                cli->udp_session_id = 0u;
                cli->udp_tx_seq     = 0u;
                rosie_aead_free(cli->udp_aead);
                cli->udp_aead = NULL;
                rosie_udp_replay_reset(&cli->udp_rx_replay);
                rosie_udp_replay_reset(&cli->udp_input_dedup);
                rosie_udp_replay_reset(&cli->udp_game_key_dedup);
                rosie_secure_zero(cli->udp_key, sizeof(cli->udp_key));
                server_push_game_release_all(srv);
            } else if (sc.op == (uint8_t)VWP_SCTRL_PAUSE) {
                /* Warm Session Keep-Alive: pause capture/encode at 0% CPU for up to 20 s
                 * while keeping virtual 2nd monitor + AEAD-UDP session ready for <50 ms resume! */
                if (cli->screen_active) {
                    cli->screen_active = false;
                    atomic_fetch_sub(&srv->screen_subs, 1);
                }
                if (cli->screen_initialized) {
                    cli->screen_paused = true;
                    cli->screen_pause_deadline_us = rosie_time_monotonic_us() + 20000000LL;
                }
                server_push_game_release_all(srv);
            } else {
                if (!cli->screen_initialized) {
                    rosie_screen_stream_init(&cli->screen_stream, NULL);
                    cli->screen_initialized = true;
                }
                if (sc.op == (uint8_t)VWP_SCTRL_START || sc.op == (uint8_t)VWP_SCTRL_CONFIG) {
                    bool native_res  = (sc.flags & VWP_SCTRL_FLAG_NATIVE_RES) != 0u;
                    bool hdr10_p010  = (sc.flags & VWP_SCTRL_FLAG_HDR10_P010) != 0u;
                    bool multi_slice = (sc.flags & VWP_SCTRL_FLAG_MULTI_SLICE) != 0u;
                    bool chroma_444  = (sc.flags & VWP_SCTRL_FLAG_CHROMA_444) != 0u;
                    bool auto_q      = (sc.flags & VWP_SCTRL_FLAG_AUTO_QUALITY) != 0u || sc.quality == 0u;
                    rosie_screen_stream_configure_ext(&cli->screen_stream, sc.max_dim, native_res,
                                                      sc.target_fps, sc.quality, auto_q,
                                                      sc.min_bitrate_kbps, sc.max_bitrate_kbps);
                    rosie_screen_stream_set_10bit(&cli->screen_stream, hdr10_p010);
                    rosie_screen_stream_set_multi_slice(&cli->screen_stream, multi_slice);
                    rosie_screen_stream_set_chroma_444(&cli->screen_stream, chroma_444);
                    rosie_screen_stream_set_net_profile(&cli->screen_stream, sc.net_profile);
                    cli->udp_net_profile = cli->screen_stream.net_profile;
                    vd_do_acquire = (sc.win_id == 0u);
                    vd_native     = native_res;
                    vd_max_dim    = sc.max_dim;
                    vd_fps        = sc.target_fps;
                    vd_dmode      = sc.display_mode;
                    if ((sc.flags & VWP_SCTRL_FLAG_MATCH_ASPECT) != 0u) {
                        vd_cli_w = sc.client_w;
                        vd_cli_h = sc.client_h;
                    }
                    if (sc.op == (uint8_t)VWP_SCTRL_START) {
                        cli->screen_win_id = sc.win_id;
                        cli->screen_paused = false;
                        cli->screen_pause_deadline_us = 0;
                        rosie_screen_stream_request_keyframe(&cli->screen_stream);
                        if (!cli->screen_active) {
                            cli->screen_active = true;
                            vd_is_new = true;
                            atomic_fetch_add(&srv->screen_subs, 1);
                            if (!srv->hooks.transcribe_audio) {
                                fprintf(stderr, "rosie: live screen stream started (%s, win=%llu, %s @ %ufps, %u..%u kbps)\n",
                                        cli->peer_ip, (unsigned long long)sc.win_id,
                                        native_res ? "native" : (sc.max_dim ? "scaled" : "default"),
                                        (unsigned)sc.target_fps,
                                        (unsigned)cli->screen_stream.min_bitrate_kbps,
                                        (unsigned)cli->screen_stream.max_bitrate_kbps);
                                fflush(stderr);
                            }
                        }
                    }
                } else if (sc.op == (uint8_t)VWP_SCTRL_KEYFRAME) {
                    if (cli->screen_paused && cli->screen_initialized) {
                        cli->screen_paused = false;
                        cli->screen_pause_deadline_us = 0;
                        if (!cli->screen_active) {
                            cli->screen_active = true;
                            atomic_fetch_add(&srv->screen_subs, 1);
                        }
                    }
                    rosie_screen_stream_request_keyframe(&cli->screen_stream);
                } else if (sc.op == (uint8_t)VWP_SCTRL_SELECT_WINDOW) {
                    cli->screen_win_id = sc.win_id;
                    rosie_screen_stream_request_keyframe(&cli->screen_stream);
                }
            }
            rosie_mutex_unlock(&srv->screen_mu);
            if (srv->hooks.virtual_display && (vd_do_stop || vd_do_acquire)) {
                rosie_mutex_lock(&srv->vdisplay_mu);
                if (vd_do_stop) {
                    rosie_vdisplay_mgr_release(&srv->vdisplay_mgr);
                } else if (vd_do_acquire) {
                    RosieVirtualDisplayInfo vinfo;
                    (void)rosie_vdisplay_mgr_acquire_mode(&srv->vdisplay_mgr, vd_is_new,
                                                          vd_max_dim, vd_native, vd_fps,
                                                          vd_cli_w, vd_cli_h,
                                                          (RosieDisplayMode)vd_dmode, &vinfo);
                }
                server_apply_vdisplay_output(srv, rosie_vdisplay_mgr_active_output(&srv->vdisplay_mgr));
                rosie_mutex_unlock(&srv->vdisplay_mu);
            }
            if (stop_audio_hw && srv->hooks.desktop_audio_toggle) {
                srv->hooks.desktop_audio_toggle(false, srv->hooks.userdata);
            }
            srv_event_signal(&srv->screen_ev);
            break;
        }

        case VWP_MSG_SCREEN_ACK: {
            VwpScreenAckMsg ack;
            if (!vwp_decode_screen_ack(payload, plen, &ack)) break;
            if (!cli->is_owner || cli->is_satellite) break;
            uint64_t now_us = (uint64_t)rosie_time_monotonic_us();
            rosie_mutex_lock(&srv->screen_mu);
            if (cli->screen_active && cli->screen_initialized) {
                rosie_screen_stream_on_ack(&cli->screen_stream, &ack, now_us);
            }
            rosie_mutex_unlock(&srv->screen_mu);
            srv_event_signal(&srv->screen_ev);
            break;
        }

        case VWP_MSG_REMOTE_INPUT: {
            VwpRemoteInputMsg ri;
            if (!vwp_decode_remote_input(payload, plen, &ri)) break;
            if (!cli->is_owner || cli->is_satellite || !srv->hooks.remote_input) break;

            int32_t sx = 0, sy = 0, sw = 0, sh = 0;
            rosie_mutex_lock(&srv->screen_mu);
            if (cli->screen_initialized) {
                sx = cli->screen_stream.last_src_x;
                sy = cli->screen_stream.last_src_y;
                sw = cli->screen_stream.last_src_w;
                sh = cli->screen_stream.last_src_h;
            }
            rosie_mutex_unlock(&srv->screen_mu);

            SrvInputItem item = { .msg = ri, .src_x = sx, .src_y = sy, .src_w = sw, .src_h = sh };
            (void)SrvInputRing_try_push(&srv->input_ring, &item);
            srv_event_signal(&srv->input_ev);
            break;
        }

        case VWP_MSG_MEDIA_SETUP: {
            VwpMediaSetupMsg req;
            if (!vwp_decode_media_setup(payload, plen, &req)) break;
            if (!cli->is_owner || cli->is_satellite || !srv->hooks.screen_capture) break;

            VwpScreenCodec chosen = rosie_video_negotiate_codec(
                srv->video_codec_mask, req.codec_mask, req.codec_pref);
            bool want_udp   = (req.flags & VWP_MSETUP_FLAG_WANT_UDP) != 0u &&
                              srv->udp_fd != ROSIE_INVALID_SOCKET && srv->udp_port > 0u;
            bool want_audio = (req.flags & VWP_MSETUP_FLAG_WANT_AUDIO) != 0u &&
                              srv->hooks.desktop_audio_toggle != NULL;
            bool want_cplane = rosie_cursor_plane_should_hide_host(
                (req.flags & VWP_MSETUP_FLAG_CURSOR_PLANE) != 0u,
                srv->hooks.screen_capture->capture_cursor_shape != NULL);

            VwpMediaSetupMsg rep;
            memset(&rep, 0, sizeof(rep));
            rep.codec_mask  = srv->video_codec_mask | VWP_SCODEC_BIT_JPEG;
            rep.codec_pref  = (uint8_t)chosen;
#ifdef ROSIE_HAS_OPUS
            rep.audio_codec = 1u; /* 48 kHz stereo 10 ms Opus (96 kbps, LBRR FEC) */
#else
            rep.audio_codec = 2u; /* 16 kHz mono PCM16 fallback */
#endif
            rep.flags       = (uint8_t)(VWP_MSETUP_FLAG_IS_REPLY |
                                        (want_udp ? VWP_MSETUP_FLAG_WANT_UDP : 0u) |
                                        (want_audio ? VWP_MSETUP_FLAG_WANT_AUDIO : 0u) |
                                        (want_cplane ? VWP_MSETUP_FLAG_CURSOR_PLANE : 0u));

            int audio_delta = 0;
            bool do_lan_punch = false;
            RosieUdpAddr punch_dst;
            memset(&punch_dst, 0, sizeof(punch_dst));
            uint8_t punch_pkt[ROSIE_UDP_MAX_PACKET];
            size_t  punch_len = 0u;

            rosie_mutex_lock(&srv->mu);
            rosie_mutex_lock(&srv->screen_mu);
            if (!cli->screen_initialized) {
                rosie_screen_stream_init(&cli->screen_stream, NULL);
                cli->screen_initialized = true;
            }
            rosie_screen_stream_set_codec(&cli->screen_stream, chosen);
            cli->cursor_plane_active = want_cplane;
            rosie_cursor_deduper_reset(&cli->cursor_dedup);
            if (srv->hooks.screen_capture->set_hide_cursor) {
                srv->hooks.screen_capture->set_hide_cursor(srv->hooks.screen_capture->ctx, want_cplane);
            }
            if (want_udp) {
                /* Always issue a fresh ephemeral AEAD-UDP session ID + key + replay window on every
                 * MEDIA_SETUP! Otherwise reopening Live Screen on the same TLS connection would send
                 * nonceSeq=1 probes that get silently dropped by the previous session's replay window. */
                if (rosie_csprng(cli->udp_key, sizeof(cli->udp_key))) {
                    uint32_t sid = ++srv->next_udp_sid;
                    if (sid == 0u) sid = ++srv->next_udp_sid;
                    rosie_aead_free(cli->udp_aead);
                    cli->udp_aead       = rosie_aead_new(cli->udp_key);
                    cli->udp_session_id = sid;
                    cli->udp_tx_seq      = 0u;
                    cli->udp_peer_ready  = false;
                    cli->udp_peer_is_lan = false;
                    cli->udp_path_tier   = ROSIE_UDP_PATH_WAN;
                    cli->udp_last_tier_us = 0;
                    cli->udp_mtu_chunk   = 0u;
                    cli->udp_last_lan_us = 0;
                    cli->udp_punch_left  = 0;
                    memset(&cli->udp_punch_addr, 0, sizeof(cli->udp_punch_addr));
                    rosie_udp_replay_reset(&cli->udp_rx_replay);
                    rosie_udp_replay_reset(&cli->udp_input_dedup);
                    rosie_udp_replay_reset(&cli->udp_game_key_dedup);
                    rosie_udp_fec_adapt_init(&cli->udp_fec_adapt);
                    cli->udp_configured = true;
                }
                if (cli->udp_configured) {
                    rep.udp_port       = srv->udp_port;
                    rep.udp_session_id = cli->udp_session_id;
                    memcpy(rep.udp_key, cli->udp_key, sizeof(rep.udp_key));
                    if (srv->local_ip[0] != '\0' && strcmp(srv->local_ip, "127.0.0.1") != 0) {
                        rosie_strlcpy(rep.lan_ip, srv->local_ip, sizeof(rep.lan_ip));
                    }
                    (void)rosie_net_host_usb_ipv4(rep.usb_ip, sizeof(rep.usb_ip));
                    /* Automatic Symmetric LAN-UDP Hole-Punching (ICE-Lite):
                     * If client announced a private RFC1918 LAN IP + pre-bound UDP port, punch
                     * outbound from srv->udp_fd so stateful firewalls (ufw/firewalld/Windows/macOS)
                     * automatically allow the client's direct LAN return packets with ZERO sudo! */
                    if (req.udp_port > 0u && req.lan_ip[0] != '\0') {
                        RosieUdpAddr cand;
                        if (rosie_udp_make_addr(req.lan_ip, req.udp_port, &cand) &&
                            rosie_udp_addr_is_lan(&cand)) {
                            cli->udp_punch_addr    = cand;
                            cli->udp_punch_left    = 3;
                            cli->udp_punch_next_us = rosie_time_monotonic_us() + 60000LL;
                            uint8_t marker[9] = { 0, 0, 0, 0, 0, 0, 0, 0, 2 }; /* server-initiated LAN punch */
                            uint64_t pseq = ++cli->udp_tx_seq;
                            punch_len = cli->udp_aead
                                ? rosie_udp_seal_ctx(cli->udp_aead, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                                     cli->udp_session_id, pseq, marker, sizeof(marker),
                                                     punch_pkt, sizeof(punch_pkt))
                                : rosie_udp_seal(cli->udp_key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                                 cli->udp_session_id, pseq, marker, sizeof(marker),
                                                 punch_pkt, sizeof(punch_pkt));
                            if (punch_len > 0u) {
                                punch_dst    = cand;
                                do_lan_punch = true;
                            }
                        }
                    }
                }
            } else {
                cli->udp_peer_ready  = false;
                cli->udp_peer_is_lan = false;
                cli->udp_net_profile = 0u;
                cli->udp_last_lan_us = 0;
                cli->udp_punch_left  = 0;
                cli->udp_configured  = false;
                rosie_aead_free(cli->udp_aead);
                cli->udp_aead = NULL;
            }
            if (want_audio && !cli->screen_audio_active) {
                cli->screen_audio_active = true;
                if (atomic_fetch_add(&srv->audio_subs, 1) == 0) audio_delta = 1;
            } else if (!want_audio && cli->screen_audio_active) {
                cli->screen_audio_active = false;
                if (atomic_fetch_sub(&srv->audio_subs, 1) == 1) audio_delta = -1;
            }
            rosie_mutex_unlock(&srv->screen_mu);
            rosie_mutex_unlock(&srv->mu);

            if (audio_delta != 0 && srv->hooks.desktop_audio_toggle) {
                srv->hooks.desktop_audio_toggle(audio_delta > 0, srv->hooks.userdata);
            }
            if (!srv->hooks.transcribe_audio) {
                fprintf(stderr, "rosie: media setup (%s, codec=%s, udp=%u, audio=%d%s)\n",
                        cli->peer_ip, rosie_video_codec_name(chosen),
                        (unsigned)rep.udp_port, want_audio ? 1 : 0,
                        do_lan_punch ? ", lan-punch=on" : "");
                fflush(stderr);
            }
            if (vwp_encode_media_setup(&out, hdr.seq, &rep)) {
                client_send_vwp_direct(cli, &out);
            }
            if (do_lan_punch && srv->udp_fd != ROSIE_INVALID_SOCKET) {
                (void)rosie_udp_sendto(srv->udp_fd, &punch_dst, punch_pkt, punch_len);
            }
            rosie_secure_zero(&rep, sizeof(rep));
            srv_event_signal(&srv->screen_ev);
            break;
        }

        case VWP_MSG_CLIPBOARD: {
            VwpClipboardMsg cm;
            if (!vwp_decode_clipboard(payload, plen, &cm)) break;
            if (!cli->is_owner || cli->is_satellite) {
                vwp_clipboard_clear(&cm);
                break;
            }
            if (cm.op == (uint8_t)VWP_CLIP_SET_HOST && srv->hooks.clipboard_set && cm.text) {
                (void)srv->hooks.clipboard_set(cm.text, srv->hooks.userdata);
            } else if (cm.op == (uint8_t)VWP_CLIP_GET_HOST && srv->hooks.clipboard_get) {
                char *cbuf = (char *)calloc(1u, 32768u);
                if (cbuf) {
                    if (srv->hooks.clipboard_get(cbuf, 32768u, srv->hooks.userdata)) {
                        VwpClipboardMsg rep = {
                            .op       = (uint8_t)VWP_CLIP_HOST_TEXT,
                            .text     = cbuf,
                            .text_len = (uint32_t)strlen(cbuf)
                        };
                        if (vwp_encode_clipboard(&out, hdr.seq, &rep)) {
                            client_send_vwp_direct(cli, &out);
                        }
                    }
                    free(cbuf);
                }
            }
            vwp_clipboard_clear(&cm);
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

/* Drain queued outbound WS frames non-blockingly (called ONLY on server_io_main).
 * Returns false if the client connection encountered a fatal error and was closed. */
static bool flush_client_tx(RosieServer *srv, int idx) {
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use || !c->tls) return false;
    for (int iter = 0; iter < 64; iter++) {
        if (!c->io_cur_tx) {
            rosie_mutex_lock(&c->send_mu);
            ServerOutFrame *f = c->tx_head;
            if (f) {
                c->tx_head = f->next;
                if (!c->tx_head) c->tx_tail = NULL;
                f->next = NULL;
                if (c->tx_queued_bytes >= f->len) c->tx_queued_bytes -= f->len;
                else c->tx_queued_bytes = 0u;
                if (c->tx_queued_frames > 0u) c->tx_queued_frames--;
                c->io_cur_tx = f;
            }
            rosie_mutex_unlock(&c->send_mu);
        }
        ServerOutFrame *f = c->io_cur_tx;
        if (!f) {
            c->tls_want_write = false;
            return true;
        }
        int rc = rosie_tls_write(c->tls, f->data + f->sent, f->len - f->sent);
        if (rc > 0) {
            f->sent += (size_t)rc;
            if (f->sent >= f->len) {
                if (f->data && f->len > 0u) rosie_secure_zero(f->data, f->len);
                free(f->data);
                free(f);
                c->io_cur_tx = NULL;
            }
            continue;
        }
        if (rc == ROSIE_TLS_WANT_WRITE) {
            c->tls_want_write = true;
            return true;
        }
        if (rc == ROSIE_TLS_WANT_READ) {
            c->tls_want_write = false;
            return true;
        }
        close_client_slot(srv, idx);
        return false;
    }
    return true;
}

static bool client_has_pending_tx(ServerClient *c) {
    if (c->io_cur_tx) return true;
    rosie_mutex_lock(&c->send_mu);
    bool has = (c->tx_head != NULL);
    rosie_mutex_unlock(&c->send_mu);
    return has;
}

static void pump_client(RosieServer *srv, int idx) {
    ServerClient *c = &srv->clients[idx];
    if (!c->in_use || !c->tls) return;

    if (c->state == CLI_STATE_TLS_HS) {
        int rc = rosie_tls_handshake_step(c->tls);
        if (rc == ROSIE_TLS_OK) {
            c->tls_want_write = false;
            rosie_mutex_lock(&srv->mu);
            c->state = CLI_STATE_WS_HS;
            rosie_mutex_unlock(&srv->mu);
        } else if (rc == ROSIE_TLS_WANT_READ) {
            c->tls_want_write = false;
            return;
        } else if (rc == ROSIE_TLS_WANT_WRITE) {
            c->tls_want_write = true;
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

    /* Flush any queued outbound frames first */
    if (!flush_client_tx(srv, idx)) return;

    /* Authenticated or awaiting AUTH: drain all ready WebSocket frames */
    for (int iter = 0; iter < 32; iter++) {
        RosieWsEvent ev = rosie_ws_poll_read(c->tls, &c->ws_rx);
        if (ev == ROSIE_WS_MSG_NONE) break;
        if (ev == ROSIE_WS_MSG_PING) {
            rosie_mutex_lock(&c->send_mu);
            (void)client_enqueue_ws_locked(c, ROSIE_WS_OP_PONG,
                                           c->ws_rx.ctrl_buf, c->ws_rx.ctrl_len);
            rosie_mutex_unlock(&c->send_mu);
            if (!flush_client_tx(srv, idx)) return;
            continue;
        }
        if (ev == ROSIE_WS_MSG_PONG) continue;
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
            close_client_slot(srv, idx);
            return;
        }
        if (ev == ROSIE_WS_MSG_BINARY) {
            bool ok = handle_vwp_message(srv, c, c->ws_rx.msg_buf, c->ws_rx.msg_len);
            /* Flush any reply (e.g. AUTH_BAD_TOKEN or HELLO) before closing on !ok */
            if (!flush_client_tx(srv, idx)) return;
            if (!ok) {
                close_client_slot(srv, idx);
                return;
            }
        }
    }
    (void)flush_client_tx(srv, idx);
}

static void pump_udp_rx(RosieServer *srv) {
    if (!srv || srv->udp_fd == ROSIE_INVALID_SOCKET) return;
    uint8_t buf[ROSIE_UDP_MAX_PACKET];
    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];

    for (int iter = 0; iter < 32; iter++) {
        RosieUdpAddr from;
        memset(&from, 0, sizeof(from));
        int n = rosie_udp_recvfrom(srv->udp_fd, buf, sizeof(buf), &from);
        if (n <= 0) break;

        RosieUdpHeader uh;
        if (!rosie_udp_peek_header(buf, (size_t)n, &uh)) continue;

        bool matched = false;
        size_t pt_len = 0u;
        uint8_t reply_pkt[ROSIE_UDP_MAX_PACKET];
        size_t  reply_len = 0u;
        bool    push_inp = false;
        VwpRemoteInputMsg ri;
        memset(&ri, 0, sizeof(ri));
        int32_t sx = 0, sy = 0, sw = 0, sh = 0;
        bool    wake_scr = false;
        bool    push_retx = false;
        RosieUdpAddr retx_peer;
        uint8_t      retx_key[ROSIE_AES256_KEY_BYTES];
        uint32_t     retx_sid = 0u, retx_fseq = 0u, retx_mcnt = 0u;
        uint16_t     retx_idx[ROSIE_UDP_NACK_MAX_INDICES];
        memset(&retx_peer, 0, sizeof(retx_peer));
        uint8_t                 game_kind = 0u;
        RosieGameKeyEvent       game_key;
        RosieGameRelMouseEvent  game_mse;
        RosieGamepadReport      game_pad;
        memset(&game_key, 0, sizeof(game_key));
        memset(&game_mse, 0, sizeof(game_mse));
        memset(&game_pad, 0, sizeof(game_pad));

        /* Lock ONLY srv->mu (NEVER srv->screen_mu!) so incoming UDP mouse moves, probes, and
         * IDR NACKs execute with 0.0 ms contention even while GPU/CPU video encoding runs! */
        rosie_mutex_lock(&srv->mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (!c->in_use || c->state != CLI_STATE_READY || !c->is_owner || c->is_satellite ||
                !c->udp_configured || c->udp_session_id != uh.session_id) {
                continue;
            }
            RosieUdpHeader auth_h;
            bool opened_ok = c->udp_aead
                ? rosie_udp_open_ctx(c->udp_aead, ROSIE_UDP_DIR_C2S, &c->udp_rx_replay,
                                     buf, (size_t)n, &auth_h, pt, sizeof(pt), &pt_len)
                : rosie_udp_open(c->udp_key, ROSIE_UDP_DIR_C2S, &c->udp_rx_replay,
                                 buf, (size_t)n, &auth_h, pt, sizeof(pt), &pt_len);
            if (!opened_ok) {
                break;
            }
            matched = true;
            /* 3-Tier Sticky Transport Promotion: USB-UDP (2) > LAN-UDP (1) > TS-UDP (0).
             * Upgrades immediately; never downgrades while higher tier was active within 3s! */
            bool from_is_lan = rosie_udp_addr_is_lan(&from);
            bool probe_says_usb = (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_PROBE &&
                                   pt_len >= 9u && pt[8] == 3u);
            RosieUdpPathTier cand_tier = probe_says_usb ? ROSIE_UDP_PATH_USB :
                                         (from_is_lan ? ROSIE_UDP_PATH_LAN : ROSIE_UDP_PATH_WAN);
            int64_t rx_now = rosie_time_monotonic_us();
            if (!c->udp_peer_ready ||
                rosie_net_should_switch_path(c->udp_path_tier, cand_tier, rx_now,
                                             c->udp_last_tier_us, 3000000LL)) {
                if (cand_tier != c->udp_path_tier) {
                    c->udp_mtu_chunk = 0u; /* Re-discover optimal MTU on path tier change! */
                }
                c->udp_peer         = from;
                c->udp_path_tier    = cand_tier;
                c->udp_last_tier_us = rx_now;
                c->udp_peer_is_lan  = (cand_tier >= ROSIE_UDP_PATH_LAN);
                if (c->udp_peer_is_lan) {
                    c->udp_last_lan_us = rx_now;
                    c->udp_punch_left  = 0;
                }
            }
            c->udp_peer_ready = true;

            if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_PROBE) {
                uint64_t nseq = ++c->udp_tx_seq;
                reply_len = c->udp_aead
                    ? rosie_udp_seal_ctx(c->udp_aead, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                         c->udp_session_id, nseq, pt, pt_len,
                                         reply_pkt, sizeof(reply_pkt))
                    : rosie_udp_seal(c->udp_key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                     c->udp_session_id, nseq, pt, pt_len,
                                     reply_pkt, sizeof(reply_pkt));
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_MTU_PROBE && pt_len >= 8u) {
                /* Bidirectional Dynamic PMTUD echo: adopt client-verified MTU chunk & echo exact padded size */
                uint16_t confirmed = (uint16_t)((uint16_t)pt[6] | ((uint16_t)pt[7] << 8));
                if (confirmed >= ROSIE_PMTUD_MIN_CHUNK && confirmed <= ROSIE_PMTUD_MAX_CHUNK) {
                    c->udp_mtu_chunk = (uint32_t)confirmed;
                }
                uint64_t nseq = ++c->udp_tx_seq;
                reply_len = c->udp_aead
                    ? rosie_udp_seal_ctx(c->udp_aead, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_MTU_PROBE,
                                         c->udp_session_id, nseq, pt, pt_len,
                                         reply_pkt, sizeof(reply_pkt))
                    : rosie_udp_seal(c->udp_key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_MTU_PROBE,
                                     c->udp_session_id, nseq, pt, pt_len,
                                     reply_pkt, sizeof(reply_pkt));
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_MIC_AUDIO && pt_len >= ROSIE_VMIC_WIRE_HDR_BYTES) {
                /* Bidirectional Audio: feed wireless/wired companion microphone into host virtual mic! */
                (void)rosie_mic_bridge_on_packet(&srv->mic_bridge, pt, pt_len, rx_now);
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_INPUT_MOVE && pt_len >= 6u) {
                ri.kind   = pt[0];
                ri.button = pt[1];
                ri.x_norm = (uint16_t)((uint16_t)pt[2] | ((uint16_t)pt[3] << 8));
                ri.y_norm = (uint16_t)((uint16_t)pt[4] | ((uint16_t)pt[5] << 8));
                sx = (int32_t)atomic_load(&c->screen_src_x);
                sy = (int32_t)atomic_load(&c->screen_src_y);
                sw = (int32_t)atomic_load(&c->screen_src_w);
                sh = (int32_t)atomic_load(&c->screen_src_h);
                push_inp = true;
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_INPUT_REL && pt_len >= 15u) {
                /* 2x redundant reliable-UDP input (clicks, down/up, scroll, keys): deduplicate by input_seq! */
                uint32_t iseq = (uint32_t)pt[0] | ((uint32_t)pt[1] << 8) |
                                ((uint32_t)pt[2] << 16) | ((uint32_t)pt[3] << 24);
                if (rosie_udp_replay_check_and_accept(&c->udp_input_dedup, (uint64_t)iseq)) {
                    ri.req_id = iseq;
                    ri.kind   = pt[4];
                    ri.button = pt[5];
                    ri.x_norm = (uint16_t)((uint16_t)pt[6] | ((uint16_t)pt[7] << 8));
                    ri.y_norm = (uint16_t)((uint16_t)pt[8] | ((uint16_t)pt[9] << 8));
                    ri.dx     = (int16_t)((uint16_t)pt[10] | ((uint16_t)pt[11] << 8));
                    ri.dy     = (int16_t)((uint16_t)pt[12] | ((uint16_t)pt[13] << 8));
                    size_t tlen = (size_t)pt[14];
                    if (tlen > 0u && 15u + tlen <= pt_len) {
                        if (tlen >= sizeof(ri.text)) tlen = sizeof(ri.text) - 1u;
                        memcpy(ri.text, pt + 15u, tlen);
                        ri.text[tlen] = '\0';
                    }
                    sx = (int32_t)atomic_load(&c->screen_src_x);
                    sy = (int32_t)atomic_load(&c->screen_src_y);
                    sw = (int32_t)atomic_load(&c->screen_src_w);
                    sh = (int32_t)atomic_load(&c->screen_src_h);
                    push_inp = true;
                }
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_IDR_NACK && pt_len >= 9u) {
                uint32_t aseq = (uint32_t)pt[0] | ((uint32_t)pt[1] << 8) |
                                ((uint32_t)pt[2] << 16) | ((uint32_t)pt[3] << 24);
                uint32_t dus  = (uint32_t)pt[4] | ((uint32_t)pt[5] << 8) |
                                ((uint32_t)pt[6] << 16) | ((uint32_t)pt[7] << 24);
                uint8_t  fl   = pt[8];
                atomic_store(&c->udp_last_ack_seq, aseq);
                atomic_store(&c->udp_last_ack_dec_us, dus);
                if (fl & 1u) {
                    atomic_store(&c->udp_nack_idr, true);
                    rosie_udp_fec_adapt_on_loss(&c->udp_fec_adapt, rx_now);
                }
                atomic_store(&c->udp_ack_pending, true);
                wake_scr = true;
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_VIDEO_NACK) {
                uint16_t fcnt = 0u;
                if (rosie_net_profile_get(c->udp_net_profile)->enable_arq &&
                    rosie_udp_decode_video_nack(pt, pt_len, &retx_fseq, &fcnt,
                                                retx_idx, &retx_mcnt)) {
                    rosie_udp_fec_adapt_on_loss(&c->udp_fec_adapt, rx_now);
                    retx_peer = c->udp_peer;
                    retx_sid  = c->udp_session_id;
                    memcpy(retx_key, c->udp_key, sizeof(retx_key));
                    push_retx = true;
                }
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_INPUT_KEY) {
                if (rosie_game_decode_key(pt, pt_len, &game_key) &&
                    (game_key.seq == 0u ||
                     rosie_udp_replay_check_and_accept(&c->udp_game_key_dedup, (uint64_t)game_key.seq))) {
                    game_kind = 1u;
                }
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_INPUT_REL_MSE) {
                if (rosie_game_decode_rel_mouse(pt, pt_len, &game_mse)) {
                    game_kind = 2u;
                }
            } else if (auth_h.pkt_type == (uint8_t)ROSIE_UDP_PKT_GAMEPAD) {
                if (rosie_game_decode_gamepad(pt, pt_len, &game_pad)) {
                    game_kind = 3u;
                }
            }
            break;
        }
        rosie_mutex_unlock(&srv->mu);

        if (!matched) continue;
        if (reply_len > 0u) (void)rosie_udp_sendto(srv->udp_fd, &from, reply_pkt, reply_len);
        if (game_kind != 0u && srv->hooks.game_input) {
            SrvGameItem ev;
            memset(&ev, 0, sizeof(ev));
            ev.kind = game_kind;
            if (game_kind == 1u)      ev.u.key = game_key;
            else if (game_kind == 2u) ev.u.mse = game_mse;
            else if (game_kind == 3u) ev.u.pad = game_pad;
            (void)SrvGameRing_try_push(&srv->game_ring, &ev);
            srv_event_signal(&srv->input_ev);
        }
        if (push_retx) {
            SrvUdpRetxItem ritem;
            memset(&ritem, 0, sizeof(ritem));
            ritem.peer          = retx_peer;
            memcpy(ritem.key, retx_key, sizeof(retx_key));
            ritem.sid           = retx_sid;
            ritem.frame_seq     = retx_fseq;
            ritem.missing_count = retx_mcnt;
            memcpy(ritem.missing_idx, retx_idx, (size_t)retx_mcnt * sizeof(uint16_t));
            (void)SrvUdpRetxRing_try_push(&srv->udp_retx_ring, &ritem);
            rosie_secure_zero(&ritem, sizeof(ritem));
            rosie_secure_zero(retx_key, sizeof(retx_key));
            srv_event_signal(&srv->udp_tx_ev);
        }
        if (wake_scr) srv_event_signal(&srv->screen_ev);
        if (push_inp && srv->hooks.remote_input) {
            SrvInputItem item = { .msg = ri, .src_x = sx, .src_y = sy, .src_w = sw, .src_h = sh };
            (void)SrvInputRing_try_push(&srv->input_ring, &item);
            srv_event_signal(&srv->input_ev);
        }
    }
}

static void server_io_main(void *arg) {
    RosieServer *srv = (RosieServer *)arg;
    rosie_sock_set_nonblocking(srv->listen_fd, true);

    while (!atomic_load(&srv->stop_flag)) {
#ifdef _WIN32
        WSAPOLLFD pfds[ROSIE_SERVER_MAX_CLIENTS + 3];
#else
        struct pollfd pfds[ROSIE_SERVER_MAX_CLIENTS + 3];
#endif
        int slot_map[ROSIE_SERVER_MAX_CLIENTS + 3];
        int nfds = 0;
        bool any_active = false;
        bool any_tx = false;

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

        int udp_idx = -1;
        if (srv->udp_fd != ROSIE_INVALID_SOCKET) {
            udp_idx = nfds;
#ifdef _WIN32
            pfds[nfds].fd     = (SOCKET)srv->udp_fd;
            pfds[nfds].events = POLLRDNORM;
#else
            pfds[nfds].fd     = srv->udp_fd;
            pfds[nfds].events = POLLIN;
#endif
            slot_map[nfds] = -3;
            nfds++;
        }

#ifndef _WIN32
        int wake_idx = -1;
        if (srv->wake_pipe[0] >= 0) {
            wake_idx = nfds;
            pfds[nfds].fd     = srv->wake_pipe[0];
            pfds[nfds].events = POLLIN;
            slot_map[nfds]    = -2;
            nfds++;
        }
#endif

        int64_t now_us = rosie_time_monotonic_us();
        rosie_mic_bridge_poll_idle(&srv->mic_bridge, now_us);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            /* Enforce 10-second handshake/auth deadline to prevent Slowloris slot exhaustion. */
            if (srv->clients[i].state != CLI_STATE_READY &&
                (now_us - srv->clients[i].connected_us) >= ROSIE_SERVER_AUTH_DEADLINE_US) {
                close_client_slot(srv, i);
                continue;
            }
            /* Flush any frames enqueued by worker/broadcast threads right away */
            if (srv->clients[i].state >= CLI_STATE_AUTH_WAIT && client_has_pending_tx(&srv->clients[i])) {
                if (!flush_client_tx(srv, i)) continue;
            }
            /* Staggered outbound LAN-UDP hole-punch retries (60 ms cadence while awaiting LAN reply) */
            if (srv->udp_fd != ROSIE_INVALID_SOCKET &&
                srv->clients[i].udp_configured &&
                !srv->clients[i].udp_peer_is_lan &&
                srv->clients[i].udp_punch_left > 0 &&
                now_us >= srv->clients[i].udp_punch_next_us) {
                uint8_t ppkt[ROSIE_UDP_MAX_PACKET];
                size_t  plen = 0u;
                RosieUdpAddr pdst;
                memset(&pdst, 0, sizeof(pdst));
                rosie_mutex_lock(&srv->mu);
                ServerClient *pc = &srv->clients[i];
                if (pc->udp_configured && !pc->udp_peer_is_lan && pc->udp_punch_left > 0 &&
                    pc->udp_punch_addr.valid) {
                    uint8_t marker[9] = { 0, 0, 0, 0, 0, 0, 0, 0, 2 };
                    uint64_t pseq = ++pc->udp_tx_seq;
                    plen = pc->udp_aead
                        ? rosie_udp_seal_ctx(pc->udp_aead, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                             pc->udp_session_id, pseq, marker, sizeof(marker),
                                             ppkt, sizeof(ppkt))
                        : rosie_udp_seal(pc->udp_key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_PROBE,
                                         pc->udp_session_id, pseq, marker, sizeof(marker),
                                         ppkt, sizeof(ppkt));
                    pdst = pc->udp_punch_addr;
                    pc->udp_punch_left--;
                    pc->udp_punch_next_us = now_us + 60000LL;
                }
                rosie_mutex_unlock(&srv->mu);
                if (plen > 0u) (void)rosie_udp_sendto(srv->udp_fd, &pdst, ppkt, plen);
            }
            /* Warm Session Keep-Alive expiry: auto-release paused virtual display after 20 s grace! */
            if (srv->clients[i].screen_paused &&
                srv->clients[i].screen_pause_deadline_us > 0 &&
                now_us >= srv->clients[i].screen_pause_deadline_us) {
                rosie_mutex_lock(&srv->screen_mu);
                if (srv->clients[i].screen_paused && now_us >= srv->clients[i].screen_pause_deadline_us) {
                    srv->clients[i].screen_paused = false;
                    srv->clients[i].screen_pause_deadline_us = 0;
                    if (srv->clients[i].screen_initialized) {
                        rosie_screen_stream_clear(&srv->clients[i].screen_stream);
                        srv->clients[i].screen_initialized = false;
                    }
                    srv->clients[i].udp_peer_ready = false;
                    srv->clients[i].udp_configured = false;
                }
                rosie_mutex_unlock(&srv->screen_mu);
                if (srv->hooks.virtual_display) {
                    rosie_mutex_lock(&srv->vdisplay_mu);
                    rosie_vdisplay_mgr_release(&srv->vdisplay_mgr);
                    server_apply_vdisplay_output(srv, rosie_vdisplay_mgr_active_output(&srv->vdisplay_mgr));
                    rosie_mutex_unlock(&srv->vdisplay_mu);
                }
            }
            if (srv->clients[i].sess.active || srv->clients[i].udp_punch_left > 0 || srv->clients[i].screen_paused) {
                any_active = true;
            }
            /* If mbedTLS already decrypted bytes sitting in its internal buffer, pump immediately! */
            if (rosie_tls_has_pending(srv->clients[i].tls)) {
                pump_client(srv, i);
                if (!srv->clients[i].in_use || !srv->clients[i].tls) continue;
            }
            RosieSocket cfd = rosie_tls_fd(srv->clients[i].tls);
            if (cfd == ROSIE_INVALID_SOCKET) continue;
            bool want_out = srv->clients[i].tls_want_write || client_has_pending_tx(&srv->clients[i]);
            if (want_out) any_tx = true;
#ifdef _WIN32
            pfds[nfds].fd     = (SOCKET)cfd;
            pfds[nfds].events = (SHORT)(POLLRDNORM | (want_out ? POLLWRNORM : 0));
#else
            pfds[nfds].fd     = cfd;
            pfds[nfds].events = (short)(POLLIN | (want_out ? POLLOUT : 0));
#endif
            slot_map[nfds] = i;
            nfds++;
        }

        int timeout_ms = (any_active || any_tx) ? 5 : 50;
#ifdef _WIN32
        int rc = WSAPoll(pfds, (ULONG)nfds, timeout_ms);
#else
        int rc = poll(pfds, (nfds_t)nfds, timeout_ms);
#endif
        if (rc <= 0) continue;

        if (pfds[0].revents != 0) {
            accept_new_client(srv);
        }
        if (udp_idx >= 0 && pfds[udp_idx].revents != 0) {
            pump_udp_rx(srv);
        }
#ifndef _WIN32
        if (wake_idx >= 0 && pfds[wake_idx].revents != 0) {
            srv_wake_drain(srv);
        }
#endif
        for (int i = 1; i < nfds; i++) {
            int slot = slot_map[i];
            if (slot < 0) continue;
            if (pfds[i].revents != 0) {
                pump_client(srv, slot);
            }
        }
    }

    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use) close_client_slot(srv, i);
    }
}

/* ---------- Slice 4: Zero-Idle On-Demand Live Screen Stream Thread ---------- */

static void server_on_capture_frame_ready(void *ud) {
    RosieServer *srv = (RosieServer *)ud;
    if (srv && !atomic_load(&srv->stop_flag) && atomic_load(&srv->screen_subs) > 0) {
        srv_event_signal(&srv->screen_ev);
    }
}

static bool server_alloc_udp_tx_seq(RosieServer *srv,
                                    uint32_t     sid,
                                    uint32_t     count,
                                    uint64_t    *base_seq_out) {
    if (!srv || sid == 0u || count == 0u || !base_seq_out) return false;
    bool ok = false;
    rosie_mutex_lock(&srv->mu);
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        ServerClient *c = &srv->clients[i];
        if (c->in_use && c->udp_configured && c->udp_session_id == sid) {
            *base_seq_out = c->udp_tx_seq;
            c->udp_tx_seq += (uint64_t)count;
            ok = true;
            break;
        }
    }
    rosie_mutex_unlock(&srv->mu);
    return ok;
}

static void server_udp_tx_main(void *ud) {
    RosieServer *srv = (RosieServer *)ud;
    RosieUdpRetxCache retx_cache;
    rosie_udp_retx_cache_init(&retx_cache);

    while (!atomic_load(&srv->stop_flag)) {
        /* Priority 1: Drain lock-free SPSC sub-frame NACK retransmissions immediately (~2ms LAN ARQ!) */
        SrvUdpRetxItem ritem;
        if (SrvUdpRetxRing_try_pop(&srv->udp_retx_ring, &ritem)) {
            uint64_t r_seq = 0u;
            if (srv->udp_fd != ROSIE_INVALID_SOCKET &&
                server_alloc_udp_tx_seq(srv, ritem.sid, ritem.missing_count, &r_seq)) {
                (void)rosie_udp_retx_send_missing(&retx_cache, srv->udp_fd, &ritem.peer, ritem.key,
                                                  ritem.sid, &r_seq, ritem.frame_seq,
                                                  ritem.missing_idx, ritem.missing_count);
            }
            rosie_secure_zero(&ritem, sizeof(ritem));
            continue;
        }

        /* Priority 2: Pop next queued video frame from lock-free SPSC ring in strict monotonic tx_seq order */
        SrvUdpTxItem tx_item;
        if (!SrvUdpTxRing_try_pop(&srv->udp_tx_ring, &tx_item)) {
            srv_event_wait_ms(&srv->udp_tx_ev, 0u); /* 0.00% idle CPU when no frame queued! */
            continue;
        }
        srv_event_signal(&srv->udp_tx_space_ev);

        bool is_idr = (tx_item.frame.flags & VWP_SFRAME_FLAG_KEYFRAME) != 0u;
        const RosieNetProfileSpec *prof = rosie_net_profile_get(tx_item.net_profile);
        uint32_t npkts = rosie_udp_video_packet_count_rs_ex(
            tx_item.frame.data_len, tx_item.chunk_sz, tx_item.fec_grp, is_idr, tx_item.extra_parity);
        uint64_t tx_seq = 0u;
        if (srv->udp_fd != ROSIE_INVALID_SOCKET && npkts > 0u &&
            server_alloc_udp_tx_seq(srv, tx_item.sid, npkts, &tx_seq)) {
            (void)rosie_udp_send_video_frame_profile(srv->udp_fd, &tx_item.peer, tx_item.key,
                                                     tx_item.sid, &tx_seq, &tx_item.frame,
                                                     tx_item.chunk_sz, tx_item.fec_grp,
                                                     tx_item.target_kbps, tx_item.extra_parity, prof);
            /* Zero-copy move into 4-frame ARQ cache only when profile enables sub-frame ARQ! */
            if (prof->enable_arq) {
                rosie_udp_retx_cache_put(&retx_cache, tx_item.sid, tx_item.chunk_sz, &tx_item.frame);
            }
        }
        rosie_secure_zero(tx_item.key, sizeof(tx_item.key));
        vwp_screen_frame_clear(&tx_item.frame);
    }

    rosie_udp_retx_cache_clear(&retx_cache);
}

static bool server_enqueue_udp_frame(RosieServer             *srv,
                                     const RosieUdpAddr      *peer,
                                     const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                     uint32_t                 sid,
                                     uint32_t                 chunk_sz,
                                     uint32_t                 fec_grp,
                                     uint32_t                 target_kbps,
                                     uint32_t                 extra_parity,
                                     uint8_t                  net_profile,
                                     VwpScreenFrameMsg       *frame_take) {
    /* Strict FIFO serialization: wait briefly for a ring slot instead of EVER racing udp_tx_thread
     * concurrently on the same socket (which sent newer tx_seq ahead of older IDRs and triggered
     * AntiReplay rejections + Drop/IDR death spirals!). */
    SrvUdpTxItem item;
    memset(&item, 0, sizeof(item));
    item.frame        = *frame_take;
    item.peer         = *peer;
    memcpy(item.key, key, ROSIE_AES256_KEY_BYTES);
    item.sid          = sid;
    item.chunk_sz     = chunk_sz;
    item.fec_grp      = fec_grp;
    item.target_kbps  = target_kbps;
    item.extra_parity = extra_parity;
    item.net_profile  = net_profile;
    for (int tries = 0; tries < 25 && !atomic_load(&srv->stop_flag); tries++) {
        if (SrvUdpTxRing_try_push(&srv->udp_tx_ring, &item)) {
            memset(frame_take, 0, sizeof(*frame_take)); /* ownership transferred to udp_tx_thread */
            rosie_secure_zero(item.key, sizeof(item.key));
            srv_event_signal(&srv->udp_tx_ev);
            return true;
        }
        srv_event_wait_us(&srv->udp_tx_space_ev, 2500ULL);
    }
    rosie_secure_zero(item.key, sizeof(item.key));
    return false;
}

static void server_screen_main(void *ud) {
    RosieServer *srv = (RosieServer *)ud;
    const RosieScreenCaptureBackend *cap = srv->hooks.screen_capture;
    if (!cap || !cap->capture_rgba) return;

    if (cap->set_frame_notify) {
        cap->set_frame_notify(cap->ctx, server_on_capture_frame_ready, srv);
    }

    VwpBuf wire;
    vwp_buf_init(&wire, 65536u);

    while (!atomic_load(&srv->stop_flag)) {
        if (atomic_load(&srv->screen_subs) <= 0) {
            srv_event_wait_ms(&srv->screen_ev, 0u); /* 0.00% idle CPU when nobody is viewing! */
            continue;
        }

        uint64_t now_us = (uint64_t)rosie_time_monotonic_us();
        typedef struct {
            uint64_t conn_id;
            uint64_t win_id;
            uint8_t  fps;
        } ReadySub;
        ReadySub subs[ROSIE_SERVER_MAX_CLIENTS];
        int n_subs = 0;
        uint64_t min_wait_us = 16000ULL;

        rosie_mutex_lock(&srv->mu);
        rosie_mutex_lock(&srv->screen_mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (!c->in_use || c->state != CLI_STATE_READY || !c->screen_active || !c->screen_initialized) {
                continue;
            }
            /* Skip if TCP outbound queue is congested (ignored when streaming over UDP!) */
            bool tx_busy = false;
            if (!c->udp_peer_ready) {
                rosie_mutex_lock(&c->send_mu);
                tx_busy = (c->tx_queued_frames >= 2u);
                rosie_mutex_unlock(&c->send_mu);
            }
            if (tx_busy) {
                if (4000ULL < min_wait_us) min_wait_us = 4000ULL;
                continue;
            }

            rosie_screen_stream_set_udp(&c->screen_stream, c->udp_peer_ready);
            bool urgent_idr = atomic_load(&c->udp_nack_idr) || c->screen_stream.force_keyframe;
            if (urgent_idr || rosie_screen_stream_can_send(&c->screen_stream, now_us)) {
                subs[n_subs].conn_id = c->conn_id;
                subs[n_subs].win_id  = c->screen_win_id;
                subs[n_subs].fps     = c->screen_stream.target_fps ? c->screen_stream.target_fps : 60u;
                n_subs++;
            } else {
                uint64_t rem_us = rosie_screen_stream_next_wait_us(&c->screen_stream, now_us);
                if (rem_us < min_wait_us) min_wait_us = rem_us;
            }
        }
        rosie_mutex_unlock(&srv->screen_mu);
        rosie_mutex_unlock(&srv->mu);

        if (n_subs == 0) {
            uint64_t wait_us = min_wait_us;
            if (wait_us < 500ULL)   wait_us = 500ULL;
            if (wait_us > 12000ULL) wait_us = 12000ULL;
            srv_event_wait_us(&srv->screen_ev, wait_us);
            continue;
        }

        /* Deduplicate captures by target `win_id` so multiple viewers share ONE capture pass! */
        bool handled[ROSIE_SERVER_MAX_CLIENTS];
        memset(handled, 0, sizeof(handled));

        for (int i = 0; i < n_subs && !atomic_load(&srv->stop_flag); i++) {
            if (handled[i]) continue;
            uint64_t target_win = subs[i].win_id;

            RosieGpuFrame gpu_frame;
            memset(&gpu_frame, 0, sizeof(gpu_frame));
            gpu_frame.dmabuf_fd = -1;
            uint8_t *rgba = NULL;
            int32_t  sw = 0, sh = 0, sstride = 0, ox = 0, oy = 0;
            bool     has_cur = false;
            uint16_t cx_n = 0u, cy_n = 0u;
            bool     got_gpu = false;
            bool     got_rgba = false;

            if (cap->capture_gpu) {
                got_gpu = cap->capture_gpu(cap->ctx, target_win, &gpu_frame,
                                           &ox, &oy, &has_cur, &cx_n, &cy_n);
            }
            if (!got_gpu) {
                got_rgba = cap->capture_rgba(cap->ctx, target_win, &rgba, &sw, &sh, &sstride,
                                             &ox, &oy, &has_cur, &cx_n, &cy_n);
            }
            uint64_t cap_us = (uint64_t)rosie_time_monotonic_us();

            for (int j = i; j < n_subs; j++) {
                if (subs[j].win_id != target_win) continue;
                handled[j] = true;
                if (!got_gpu && (!got_rgba || !rgba || sw <= 0 || sh <= 0)) continue;

                VwpScreenFrameMsg frame;
                memset(&frame, 0, sizeof(frame));
                RosieScreenFrameResult res = ROSIE_SFRAME_UNCHANGED;
                bool         use_udp = false;
                RosieUdpAddr udp_peer;
                uint8_t      udp_key[ROSIE_AES256_KEY_BYTES];
                uint32_t     udp_sid = 0u;
                memset(&udp_peer, 0, sizeof(udp_peer));
                memset(udp_key, 0, sizeof(udp_key));

                /* Step 1: Encode under ONLY srv->screen_mu (NEVER hold srv->mu during GPU/CPU encode!) */
                rosie_mutex_lock(&srv->screen_mu);
                for (int k = 0; k < ROSIE_SERVER_MAX_CLIENTS; k++) {
                    ServerClient *c = &srv->clients[k];
                    if (c->in_use && c->conn_id == subs[j].conn_id &&
                        c->screen_active && c->screen_initialized) {
                        if (atomic_exchange(&c->udp_ack_pending, false)) {
                            VwpScreenAckMsg uack;
                            memset(&uack, 0, sizeof(uack));
                            uack.acked_seq = (uint32_t)atomic_load(&c->udp_last_ack_seq);
                            uack.decode_us = (uint32_t)atomic_load(&c->udp_last_ack_dec_us);
                            uack.flags     = atomic_exchange(&c->udp_nack_idr, false) ? 1u : 0u;
                            rosie_screen_stream_on_ack(&c->screen_stream, &uack, cap_us);
                        } else if (atomic_exchange(&c->udp_nack_idr, false)) {
                            rosie_screen_stream_request_keyframe(&c->screen_stream);
                        }
                        rosie_screen_stream_set_udp(&c->screen_stream, c->udp_peer_ready);
                        if (got_gpu) {
                            res = rosie_screen_stream_process_gpu(&c->screen_stream, &gpu_frame,
                                                                  ox, oy, has_cur, cx_n, cy_n,
                                                                  cap_us, &frame);
                            if (res == ROSIE_SFRAME_ERROR) {
                                /* Seamless fallback if active codec is JPEG or GPU import rejected! */
                                if (!got_rgba) {
                                    got_rgba = cap->capture_rgba(cap->ctx, target_win, &rgba,
                                                                 &sw, &sh, &sstride,
                                                                 &ox, &oy, &has_cur, &cx_n, &cy_n);
                                }
                                if (got_rgba && rgba && sw > 0 && sh > 0) {
                                    res = rosie_screen_stream_process(&c->screen_stream,
                                                                      rgba, sw, sh, sstride, ox, oy,
                                                                      has_cur, cx_n, cy_n, cap_us, &frame);
                                }
                            }
                        } else {
                            res = rosie_screen_stream_process(&c->screen_stream,
                                                              rgba, sw, sh, sstride, ox, oy,
                                                              has_cur, cx_n, cy_n, cap_us, &frame);
                        }
                        atomic_store(&c->screen_src_x, (int)c->screen_stream.last_src_x);
                        atomic_store(&c->screen_src_y, (int)c->screen_stream.last_src_y);
                        atomic_store(&c->screen_src_w, (int)c->screen_stream.last_src_w);
                        atomic_store(&c->screen_src_h, (int)c->screen_stream.last_src_h);
                        break;
                    }
                }
                rosie_mutex_unlock(&srv->screen_mu);

                /* Step 2: Microsecond lock on srv->mu strictly to snapshot UDP peer & data-driven profile */
                uint32_t udp_chunk_sz    = ROSIE_UDP_VIDEO_MAX_CHUNK;
                uint32_t udp_fec_grp     = ROSIE_UDP_FEC_GROUP;
                uint32_t udp_target_br   = 40000u;
                uint32_t udp_extra_par   = 0u;
                uint8_t  udp_net_prof    = 0u;
                if ((res == ROSIE_SFRAME_KEYFRAME || res == ROSIE_SFRAME_DELTA) &&
                    srv->udp_fd != ROSIE_INVALID_SOCKET &&
                    frame.data_len > 0u &&
                    frame.data_len <= ROSIE_UDP_VIDEO_MAX_FRAGS * ROSIE_UDP_VIDEO_MAX_CHUNK) {
                    int64_t fec_now = rosie_time_monotonic_us();
                    rosie_mutex_lock(&srv->mu);
                    for (int k = 0; k < ROSIE_SERVER_MAX_CLIENTS; k++) {
                        ServerClient *c = &srv->clients[k];
                        if (c->in_use && c->conn_id == subs[j].conn_id &&
                            c->udp_configured && c->udp_peer_ready) {
                            const RosieNetProfileSpec *prof = rosie_net_profile_get(c->udp_net_profile);
                            udp_net_prof  = (uint8_t)prof->id;
                            uint32_t mtu_chunk = (c->udp_mtu_chunk >= ROSIE_PMTUD_MIN_CHUNK &&
                                                  c->udp_mtu_chunk <= ROSIE_PMTUD_MAX_CHUNK)
                                               ? c->udp_mtu_chunk
                                               : (rosie_udp_addr_is_lan(&c->udp_peer)
                                                  ? ROSIE_UDP_VIDEO_MAX_CHUNK : ROSIE_UDP_VIDEO_WAN_CHUNK);
                            udp_chunk_sz  = (prof->chunk_bytes < mtu_chunk) ? prof->chunk_bytes : mtu_chunk;
                            udp_target_br = c->screen_stream.video_bitrate_kbps > 0
                                          ? (uint32_t)c->screen_stream.video_bitrate_kbps : 40000u;
                            uint32_t adapt_par = rosie_udp_fec_adapt_extra(&c->udp_fec_adapt, fec_now);
                            udp_extra_par = prof->base_extra_fec + adapt_par;
                            if (udp_extra_par > 2u) udp_extra_par = 2u;
                            use_udp       = true;
                            udp_peer      = c->udp_peer;
                            udp_sid       = c->udp_session_id;
                            memcpy(udp_key, c->udp_key, sizeof(udp_key));
                            break;
                        }
                    }
                    rosie_mutex_unlock(&srv->mu);
                }

                if (res == ROSIE_SFRAME_KEYFRAME || res == ROSIE_SFRAME_DELTA) {
                    bool sent_udp = false;
                    if (use_udp) {
                        sent_udp = server_enqueue_udp_frame(srv, &udp_peer, udp_key, udp_sid,
                                                            udp_chunk_sz, udp_fec_grp, udp_target_br,
                                                            udp_extra_par, udp_net_prof, &frame);
                        rosie_secure_zero(udp_key, sizeof(udp_key));
                    }
                    if (!sent_udp && vwp_encode_screen_frame(&wire, frame.frame_seq, &frame)) {
                        (void)client_send_vwp(srv, subs[j].conn_id, &wire);
                    }
                    vwp_screen_frame_clear(&frame);
                }
            }
            rosie_gpu_frame_release(&gpu_frame);
            free(rgba);
        }

        /* Deduplicated Client-Side Hardware Cursor Plane sprite sync (0 bytes/sec when unchanged!) */
        if (cap->capture_cursor_shape) {
            RosieCursorShape raw_shape;
            memset(&raw_shape, 0, sizeof(raw_shape));
            if (cap->capture_cursor_shape(cap->ctx, &raw_shape)) {
                for (int j = 0; j < n_subs; j++) {
                    bool send_cur = false;
                    RosieCursorShape send_shape;
                    rosie_mutex_lock(&srv->screen_mu);
                    for (int k = 0; k < ROSIE_SERVER_MAX_CLIENTS; k++) {
                        ServerClient *c = &srv->clients[k];
                        if (c->in_use && c->conn_id == subs[j].conn_id && c->cursor_plane_active) {
                            send_cur = rosie_cursor_deduper_update(
                                &c->cursor_dedup, raw_shape.rgba, raw_shape.width, raw_shape.height,
                                raw_shape.hot_x, raw_shape.hot_y, raw_shape.visible, &send_shape);
                            break;
                        }
                    }
                    rosie_mutex_unlock(&srv->screen_mu);
                    if (send_cur && vwp_encode_cursor_shape(&wire, 0u, &send_shape)) {
                        (void)client_send_vwp(srv, subs[j].conn_id, &wire);
                    }
                }
            }
        }

        /* Precision sub-ms deadline pacing: sleep ONLY the exact remaining microseconds until next slot! */
        uint64_t after_us = (uint64_t)rosie_time_monotonic_us();
        uint64_t next_due_us = 16000ULL;
        rosie_mutex_lock(&srv->screen_mu);
        for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
            ServerClient *c = &srv->clients[i];
            if (!c->in_use || !c->screen_active || !c->screen_initialized) continue;
            uint64_t rem = rosie_screen_stream_next_wait_us(&c->screen_stream, after_us);
            if (rem < next_due_us) next_due_us = rem;
        }
        rosie_mutex_unlock(&srv->screen_mu);
        if (next_due_us >= 250ULL) {
            if (next_due_us > 16000ULL) next_due_us = 16000ULL;
            srv_event_wait_us(&srv->screen_ev, next_due_us);
        }
    }

    if (cap->set_frame_notify) {
        cap->set_frame_notify(cap->ctx, NULL, NULL);
    }
    vwp_buf_clear(&wire);
}

/* ---------- Slice 4: Dedicated Ultra-Low-Latency Remote Input Fast-Path Thread ---------- */

static void server_input_main(void *ud) {
    RosieServer *srv = (RosieServer *)ud;
    if (!srv->hooks.remote_input && !srv->hooks.game_input) return;

    RosieGameInputState gstate;
    rosie_game_input_state_init(&gstate);

    while (!atomic_load(&srv->stop_flag)) {
        bool has_game = false;
        uint8_t gkind = 0u;
        RosieGameKeyEvent      gkey;
        RosieGameRelMouseEvent gmse;
        RosieGamepadReport     gpad;
        memset(&gkey, 0, sizeof(gkey));
        memset(&gmse, 0, sizeof(gmse));
        memset(&gpad, 0, sizeof(gpad));

        VwpRemoteInputMsg msg;
        int32_t sx = 0, sy = 0, sw = 0, sh = 0;
        bool has = false;

        SrvGameItem  gitem;
        SrvInputItem iitem;
        has_game = SrvGameRing_try_pop(&srv->game_ring, &gitem);
        has      = !has_game && SrvInputRing_try_pop(&srv->input_ring, &iitem);
        if (has_game) {
            gkind = gitem.kind;
            if (gkind == 1u)      gkey = gitem.u.key;
            else if (gkind == 2u) gmse = gitem.u.mse;
            else if (gkind == 3u) gpad = gitem.u.pad;
        } else if (has) {
            msg = iitem.msg;
            sx  = iitem.src_x;
            sy  = iitem.src_y;
            sw  = iitem.src_w;
            sh  = iitem.src_h;
        }

        int64_t now_us = rosie_time_monotonic_us();
        if (has_game && srv->hooks.game_input) {
            if (gkind == 1u) {
                (void)rosie_game_input_apply_key(&gstate, srv->hooks.game_input, &gkey, now_us);
            } else if (gkind == 2u) {
                (void)rosie_game_input_apply_rel_mouse(&gstate, srv->hooks.game_input, &gmse, now_us);
            } else if (gkind == 3u) {
                (void)rosie_game_input_apply_gamepad(&gstate, srv->hooks.game_input, &gpad, now_us);
            } else if (gkind == 4u) {
                rosie_game_input_release_all(&gstate, srv->hooks.game_input, true);
            }
            continue;
        }
        if (has && srv->hooks.remote_input) {
            (void)srv->hooks.remote_input(&msg, sx, sy, sw, sh, srv->hooks.userdata);
            continue;
        }

        if (srv->hooks.game_input) {
            (void)rosie_game_input_check_watchdog(&gstate, srv->hooks.game_input, now_us, 1500000LL);
        }
        /* Wait 250ms only if any key/button/pad is actively held (for 1.5s dead-man safety), else
         * block indefinitely for 0.00% idle CPU! */
        bool any_held = (gstate.held_keys[0] | gstate.held_keys[1] | gstate.held_keys[2] | gstate.held_keys[3]) != 0ULL ||
                        gstate.held_mouse_btns != 0u;
        for (uint32_t i = 0u; !any_held && i < ROSIE_GAMEPAD_MAX_PADS; i++) {
            if (gstate.pad_connected[i] &&
                (gstate.pad_last[i].buttons != 0u || gstate.pad_last[i].lx != 0 ||
                 gstate.pad_last[i].ly != 0 || gstate.pad_last[i].rx != 0 ||
                 gstate.pad_last[i].ry != 0 || gstate.pad_last[i].lt != 0u || gstate.pad_last[i].rt != 0u)) {
                any_held = true;
            }
        }
        srv_event_wait_ms(&srv->input_ev, any_held ? 250u : 0u);
    }

    if (srv->hooks.game_input) {
        rosie_game_input_release_all(&gstate, srv->hooks.game_input, true);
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

    if (hooks && hooks->pq_pairing_pin && *hooks->pq_pairing_pin) {
        rosie_strlcpy(srv->pq_pin, hooks->pq_pairing_pin, sizeof(srv->pq_pin));
        srv->hooks.pq_pairing_pin = NULL; /* never retain caller's borrowed pointer */
    }
    rosie_mutex_init(&srv->mu);
    rosie_mutex_init(&srv->job_mu);
    rosie_mutex_init(&srv->screen_mu);
    rosie_mutex_init(&srv->vdisplay_mu);
    rosie_vdisplay_mgr_init(&srv->vdisplay_mgr, srv->hooks.virtual_display);
    rosie_mic_bridge_init(&srv->mic_bridge, srv->hooks.virtual_mic);
    SrvUdpTxRing_init(&srv->udp_tx_ring);
    SrvUdpRetxRing_init(&srv->udp_retx_ring);
    SrvInputRing_init(&srv->input_ring);
    SrvGameRing_init(&srv->game_ring);
    rosie_mutex_init(&srv->audio_enc_mu);
    srv_event_init(&srv->screen_ev);
    srv_event_init(&srv->udp_tx_ev);
    srv_event_init(&srv->udp_tx_space_ev);
    srv_event_init(&srv->input_ev);
    atomic_store(&srv->screen_subs, 0);
    atomic_store(&srv->audio_subs, 0);
    srv->udp_fd = ROSIE_INVALID_SOCKET;
    srv->udp_port = 0u;
    srv->next_udp_sid = 0x52000000u;
    if (srv->hooks.screen_capture) {
        const RosieVideoEncBackend *vbe = rosie_video_enc_backend();
        srv->video_codec_mask = (vbe && vbe->probe_codecs) ? vbe->probe_codecs() : VWP_SCODEC_BIT_JPEG;
        srv->udp_fd = rosie_udp_bind(srv->bind_addr, (uint16_t)actual_port, &srv->udp_port);
    }
    srv_wake_init(srv);
    atomic_store(&srv->stop_flag, false);

    if (srv->hooks.game_input && srv->hooks.game_input->set_rumble_cb) {
        srv->hooks.game_input->set_rumble_cb(srv->hooks.game_input->ctx, server_on_gamepad_rumble, srv);
    }

    if (!srv_thread_start(&srv->worker_thread, server_worker_main, srv) ||
        !srv_thread_start(&srv->io_thread, server_io_main, srv) ||
        (srv->hooks.screen_capture && !srv_thread_start(&srv->udp_tx_thread, server_udp_tx_main, srv)) ||
        (srv->hooks.screen_capture && !srv_thread_start(&srv->screen_thread, server_screen_main, srv)) ||
        ((srv->hooks.remote_input || srv->hooks.game_input) &&
         !srv_thread_start(&srv->input_thread, server_input_main, srv))) {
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

void rosie_server_set_pq_pin(RosieServer *srv, const char *pin) {
    if (!srv) return;
    rosie_mutex_lock(&srv->mu);
    rosie_secure_zero(srv->pq_pin, sizeof(srv->pq_pin));
    if (pin && *pin) {
        rosie_strlcpy(srv->pq_pin, pin, sizeof(srv->pq_pin));
    }
    rosie_mutex_unlock(&srv->mu);
}

bool rosie_server_send_approval_req(RosieServer *srv, const VwpApprovalReqMsg *req) {
    if (!srv || !req || req->req_id == 0u || !req->tier2_code[0]) return false;

    int64_t now_us = rosie_time_monotonic_us();
    uint64_t ids[ROSIE_SERVER_MAX_CLIENTS];
    int n_ids = 0;

    rosie_mutex_lock(&srv->mu);
    int slot = -1;
    int oldest_slot = 0;
    int64_t oldest_exp = INT64_MAX;
    for (int i = 0; i < (int)ROSIE_SERVER_MAX_APPROVALS; i++) {
        PendingApproval *pa = &srv->approvals[i];
        if (pa->active && now_us >= pa->expires_us) {
            pa->active = false;
            rosie_secure_zero(pa->code, sizeof(pa->code));
        }
        if (pa->active && pa->req_id == req->req_id) {
            slot = i;
            break;
        }
        if (!pa->active && slot < 0) {
            slot = i;
        }
        if (pa->active && pa->expires_us < oldest_exp) {
            oldest_exp = pa->expires_us;
            oldest_slot = i;
        }
    }
    if (slot < 0) slot = oldest_slot;
    PendingApproval *pa = &srv->approvals[slot];
    rosie_secure_zero(pa->code, sizeof(pa->code));
    pa->active     = true;
    pa->req_id     = req->req_id;
    pa->expires_us = now_us + ROSIE_SERVER_APPROVAL_TTL_US;
    pa->bad_tries  = 0u;
    rosie_strlcpy(pa->code, req->tier2_code, sizeof(pa->code));

    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        if (srv->clients[i].in_use && srv->clients[i].state == CLI_STATE_READY &&
            srv->clients[i].is_owner && !srv->clients[i].is_satellite &&
            srv->clients[i].pq_active) {
            ids[n_ids++] = srv->clients[i].conn_id;
        }
    }
    rosie_mutex_unlock(&srv->mu);

    VwpBuf frame;
    vwp_buf_init(&frame, 512);
    bool enc_ok = vwp_encode_approval_req(&frame, 0u, req);
    if (enc_ok) {
        for (int i = 0; i < n_ids; i++) {
            (void)client_send_vwp(srv, ids[i], &frame);
        }
    }
    if (frame.data && frame.len > 0u) rosie_secure_zero(frame.data, frame.len);
    vwp_buf_clear(&frame);
    return enc_ok;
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

void rosie_server_broadcast_speaker_ctx(RosieServer *srv, const VwpSpeakerCtxMsg *ctx) {
    if (!srv || !ctx) return;
    VwpBuf frame;
    vwp_buf_init(&frame, 192);
    if (!vwp_encode_speaker_ctx(&frame, 0u, ctx)) {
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

static void server_broadcast_desktop_audio_pkt(RosieServer *srv, const VwpScreenAudioMsg *am_in) {
    if (!srv || !am_in || !am_in->data || am_in->data_len == 0u) return;
    VwpScreenAudioMsg am = *am_in;

    typedef struct {
        uint64_t     conn_id;
        bool         use_udp;
        RosieUdpAddr peer;
        uint8_t      key[ROSIE_AES256_KEY_BYTES];
        uint32_t     sid;
        uint64_t     tx_seq;
    } AudioSub;
    AudioSub targets[ROSIE_SERVER_MAX_CLIENTS];
    int n_targets = 0;

    rosie_mutex_lock(&srv->mu);
    rosie_mutex_lock(&srv->screen_mu);
    am.audio_seq = ++srv->audio_seq;
    for (int i = 0; i < ROSIE_SERVER_MAX_CLIENTS; i++) {
        ServerClient *c = &srv->clients[i];
        if (!c->in_use || c->state != CLI_STATE_READY || !c->screen_audio_active) continue;
        AudioSub *t = &targets[n_targets++];
        memset(t, 0, sizeof(*t));
        t->conn_id = c->conn_id;
        if (c->udp_peer_ready && srv->udp_fd != ROSIE_INVALID_SOCKET) {
            t->use_udp = true;
            t->peer    = c->udp_peer;
            t->sid     = c->udp_session_id;
            t->tx_seq  = c->udp_tx_seq++;
            memcpy(t->key, c->udp_key, sizeof(t->key));
        }
    }
    rosie_mutex_unlock(&srv->screen_mu);
    rosie_mutex_unlock(&srv->mu);

    VwpBuf wire;
    bool wire_init = false;
    for (int i = 0; i < n_targets; i++) {
        bool sent = false;
        if (targets[i].use_udp) {
            sent = rosie_udp_send_audio(srv->udp_fd, &targets[i].peer, targets[i].key,
                                        targets[i].sid, &targets[i].tx_seq, &am);
            rosie_secure_zero(targets[i].key, sizeof(targets[i].key));
        }
        if (!sent) {
            if (!wire_init) {
                vwp_buf_init(&wire, (size_t)am.data_len + 48u);
                wire_init = vwp_encode_screen_audio(&wire, am.audio_seq, &am);
            }
            if (wire_init) (void)client_send_vwp(srv, targets[i].conn_id, &wire);
        }
    }
    if (wire_init) vwp_buf_clear(&wire);
}

void rosie_server_push_desktop_audio_ex(RosieServer *srv, const float *interleaved_pcm,
                                        size_t n_frames, int sample_rate, int channels) {
    if (!srv || !interleaved_pcm || n_frames == 0u || atomic_load(&srv->audio_subs) <= 0) return;
    if (channels < 1) channels = 1;
    if (channels > 2) channels = 2;

#ifdef ROSIE_HAS_OPUS
    /* Fast Hi-Fi path: 48 kHz stereo -> exact 10 ms (480-frame) RESTRICTED_LOWDELAY Opus @ 96 kbps! */
    if (sample_rate == 48000 && channels == 2) {
        size_t pos = 0u;
        while (pos < n_frames) {
            uint8_t opus_pkt[512];
            int opus_len = 0;
            rosie_mutex_lock(&srv->audio_enc_mu);
            if (!srv->desk_opus_enc) {
                int err = OPUS_OK;
                OpusEncoder *enc = opus_encoder_create(48000, 2, OPUS_APPLICATION_RESTRICTED_LOWDELAY, &err);
                if (enc && err == OPUS_OK) {
                    (void)opus_encoder_ctl(enc, OPUS_SET_BITRATE(96000));
                    (void)opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(5));
                    (void)opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_MUSIC));
                    (void)opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
                    (void)opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
                    srv->desk_opus_enc = enc;
                } else if (enc) {
                    opus_encoder_destroy(enc);
                }
            }
            size_t need = 240u - srv->desk_opus_fill;
            size_t take = n_frames - pos;
            if (take > need) take = need;
            memcpy(srv->desk_opus_ring + srv->desk_opus_fill * 2u,
                   interleaved_pcm + pos * 2u, take * 2u * sizeof(float));
            srv->desk_opus_fill += take;
            pos += take;
            if (srv->desk_opus_fill == 240u) {
                srv->desk_opus_fill = 0u;
                if (srv->desk_opus_enc) {
                    opus_len = opus_encode_float(srv->desk_opus_enc, srv->desk_opus_ring, 240,
                                                 opus_pkt, (opus_int32)sizeof(opus_pkt));
                }
            }
            rosie_mutex_unlock(&srv->audio_enc_mu);

            if (opus_len > 0) {
                VwpScreenAudioMsg am;
                memset(&am, 0, sizeof(am));
                am.sample_rate = 48000u;
                am.channels    = 2u;
                am.codec       = 1u; /* Opus */
                am.data        = opus_pkt;
                am.data_len    = (uint32_t)opus_len;
                server_broadcast_desktop_audio_pkt(srv, &am);
            }
        }
        return;
    }
#endif

    /* Universal PCM16 fallback: slice into <= 640-byte packets so each fits in 1 UDP datagram. */
    size_t max_chunk_frames = (channels == 2) ? 160u : 320u;
    size_t off = 0u;
    while (off < n_frames) {
        size_t chunk = n_frames - off;
        if (chunk > max_chunk_frames) chunk = max_chunk_frames;
        size_t n_floats = chunk * (size_t)channels;
        uint8_t pcm16[640];
        for (size_t i = 0u; i < n_floats; i++) {
            float s = interleaved_pcm[off * (size_t)channels + i];
            if (s > 1.0f) s = 1.0f;
            if (s < -1.0f) s = -1.0f;
            int16_t v = (int16_t)(s * 32767.0f);
            pcm16[i * 2u + 0u] = (uint8_t)(v & 0xFF);
            pcm16[i * 2u + 1u] = (uint8_t)((v >> 8) & 0xFF);
        }
        off += chunk;

        VwpScreenAudioMsg am;
        memset(&am, 0, sizeof(am));
        am.sample_rate = (uint16_t)(sample_rate > 0 ? sample_rate : 16000);
        am.channels    = (uint8_t)channels;
        am.codec       = 2u; /* PCM16 LE */
        am.data        = pcm16;
        am.data_len    = (uint32_t)(n_floats * 2u);
        server_broadcast_desktop_audio_pkt(srv, &am);
    }
}

void rosie_server_push_desktop_audio(RosieServer *srv, const float *pcm, size_t n_samples, int sample_rate) {
    rosie_server_push_desktop_audio_ex(srv, pcm, n_samples, sample_rate, 1);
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
    if (srv->hooks.game_input && srv->hooks.game_input->set_rumble_cb) {
        srv->hooks.game_input->set_rumble_cb(srv->hooks.game_input->ctx, NULL, NULL);
    }
    atomic_store(&srv->stop_flag, true);
    srv_event_signal(&srv->screen_ev);
    srv_event_signal(&srv->udp_tx_ev);
    srv_event_signal(&srv->udp_tx_space_ev);
    srv_event_signal(&srv->input_ev);
    srv_wake_signal(srv);
    srv_thread_join(&srv->screen_thread);
    srv_thread_join(&srv->udp_tx_thread);
    srv_thread_join(&srv->input_thread);
    srv_thread_join(&srv->io_thread);
    srv_thread_join(&srv->worker_thread);
    SrvUdpTxItem drain_tx;
    while (SrvUdpTxRing_try_pop(&srv->udp_tx_ring, &drain_tx)) {
        vwp_screen_frame_clear(&drain_tx.frame);
        rosie_secure_zero(drain_tx.key, sizeof(drain_tx.key));
    }
    SrvUdpRetxItem drain_rx;
    while (SrvUdpRetxRing_try_pop(&srv->udp_retx_ring, &drain_rx)) {
        rosie_secure_zero(&drain_rx, sizeof(drain_rx));
    }
    srv_wake_close(srv);
    if (srv->udp_fd != ROSIE_INVALID_SOCKET) {
        rosie_sock_close(srv->udp_fd);
        srv->udp_fd = ROSIE_INVALID_SOCKET;
    }
    srv_event_destroy(&srv->screen_ev);
    srv_event_destroy(&srv->udp_tx_ev);
    srv_event_destroy(&srv->udp_tx_space_ev);
    srv_event_destroy(&srv->input_ev);
    rosie_sock_close(srv->listen_fd);
    rosie_tls_server_ctx_destroy(srv->tls_ctx);
#ifdef ROSIE_HAS_OPUS
    if (srv->desk_opus_enc) {
        opus_encoder_destroy(srv->desk_opus_enc);
        srv->desk_opus_enc = NULL;
    }
#endif
    rosie_mic_bridge_clear(&srv->mic_bridge);
    rosie_vdisplay_mgr_clear(&srv->vdisplay_mgr);
    rosie_mutex_destroy(&srv->vdisplay_mu);
    rosie_mutex_destroy(&srv->audio_enc_mu);
    rosie_mutex_destroy(&srv->screen_mu);
    rosie_mutex_destroy(&srv->job_mu);
    rosie_mutex_destroy(&srv->mu);
    rosie_secure_zero(srv->auth_token, sizeof(srv->auth_token));
    rosie_secure_zero(srv->pq_pin, sizeof(srv->pq_pin));
    rosie_secure_zero(srv->approvals, sizeof(srv->approvals));
    free(srv);
}
