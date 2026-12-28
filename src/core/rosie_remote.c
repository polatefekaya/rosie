/* Pure C17 Persistent TLS 1.3 Binary WebSocket Thin Client. */
#include "rosie_remote.h"
#include "rosie_base.h"
#include "rosie_codec.h"
#include "rosie_pq_session.h"
#include "rosie_pqc.h"
#include "rosie_tls.h"
#include "rosie_ws.h"

#include <ctype.h>
#include <stdatomic.h>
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
#include <time.h>
#include <unistd.h>
#endif

#define ROSIE_REMOTE_MAX_TX_BYTES  (8u * 1024u * 1024u)
#define ROSIE_REMOTE_MAX_TX_FRAMES 512u
#define ROSIE_REMOTE_MAX_WAITERS   32u

typedef struct RemoteOutFrame {
    uint8_t               *data;
    size_t                 len;
    size_t                 sent;
    struct RemoteOutFrame *next;
} RemoteOutFrame;

typedef enum {
    RPC_KIND_NONE = 0,
    RPC_KIND_LLM  = 1,
    RPC_KIND_TTS  = 2,
    RPC_KIND_CHAT = 3,
} RemoteRpcKind;

typedef struct {
    bool           in_use;
    RemoteRpcKind  kind;
    uint32_t       req_id;
    bool           done;
    bool           ok;
    char          *llm_text;
    uint32_t       tts_sr;
    uint8_t       *tts_bytes;
    uint32_t       tts_len;
    RosieChatReply chat_reply;
} RemoteRpcWaiter;

struct RosieRemoteClient {
    atomic_int           refcount;
    atomic_bool          destroyed;

    RosieRemoteParams    params;
    RosieRemoteCallbacks cbs;

    RosieTlsClientCtx   *tls_ctx;
    RosieTlsConn        *conn;
    RosieWsReader        ws_rx;

    RosieMutex           mu;       /* protects status, conn pointer, encoder, pcm_accum */
    RosieMutex           send_mu;  /* protects PQ session + outbound WS send queue */

    /* Bounded non-blocking outbound WS queue (drained exclusively by remote_loop_main) */
    RemoteOutFrame      *tx_head;
    RemoteOutFrame      *tx_tail;
    RemoteOutFrame      *io_cur_tx; /* owned exclusively by remote_loop_main */
    size_t               tx_queued_bytes;
    size_t               tx_queued_frames;
#ifndef _WIN32
    int                  wake_pipe[2];
#endif

    /* VWP1.2 Hybrid PQ-E2EE session (X25519 + ML-KEM-768, bound to peer TLS cert pin) */
    RosiePqSession       pq;
    RosiePqSession       pq_prev;
    bool                 pq_active;
    bool                 pq_prev_valid;
    bool                 rekey_inflight;
    uint32_t             pq_outer_seq;
    char                 peer_fp[65];

    bool                 connected;
    bool                 authenticated;
    double               rtt_ms;
    VwpCodecId           negotiated_codec;
    VwpHelloMsg          hello;
    char                 tls_version[32];
    char                 last_error[128];

    uint32_t             next_seq;
    uint32_t             active_seq;
    bool                 session_active;
    RosieAudioEncoder   *encoder;
    float                pcm_accum[ROSIE_NET_FRAME_SAMPLES];
    size_t               pcm_accum_len;

    /* Multi-slot request-ID-matched synchronous RPC waiter table (LLM / TTS / Chat) */
    uint32_t             next_rpc_id;
    RemoteRpcWaiter      waiters[ROSIE_REMOTE_MAX_WAITERS];
#ifdef _WIN32
    CRITICAL_SECTION     rpc_mu;
    CONDITION_VARIABLE   rpc_cv;
#else
    pthread_mutex_t      rpc_mu;
    pthread_cond_t       rpc_cv;
#endif

    atomic_bool          stop_flag;
#ifdef _WIN32
    HANDLE               thread;
#else
    pthread_t            thread;
#endif
    bool                 thread_started;
};

/* ---------- Portable Wakeup Pipe & RPC Waiter Primitives ---------- */

static void remote_wake_init(RosieRemoteClient *cli) {
#ifndef _WIN32
    cli->wake_pipe[0] = -1;
    cli->wake_pipe[1] = -1;
    if (pipe(cli->wake_pipe) == 0) {
        for (int k = 0; k < 2; k++) {
            int fl = fcntl(cli->wake_pipe[k], F_GETFL, 0);
            if (fl >= 0) (void)fcntl(cli->wake_pipe[k], F_SETFL, fl | O_NONBLOCK);
            int fdfl = fcntl(cli->wake_pipe[k], F_GETFD, 0);
            if (fdfl >= 0) (void)fcntl(cli->wake_pipe[k], F_SETFD, fdfl | FD_CLOEXEC);
        }
    }
#else
    (void)cli;
#endif
}

static void remote_wake_signal(RosieRemoteClient *cli) {
#ifndef _WIN32
    if (!cli || cli->wake_pipe[1] < 0) return;
    uint8_t b = 1u;
    ssize_t rc = write(cli->wake_pipe[1], &b, 1u);
    (void)rc;
#else
    (void)cli;
#endif
}

#ifndef _WIN32
static void remote_wake_drain(RosieRemoteClient *cli) {
    if (!cli || cli->wake_pipe[0] < 0) return;
    uint8_t buf[64];
    while (read(cli->wake_pipe[0], buf, sizeof(buf)) > 0) {}
}
#endif

static void remote_wake_close(RosieRemoteClient *cli) {
#ifndef _WIN32
    if (!cli) return;
    if (cli->wake_pipe[0] >= 0) { close(cli->wake_pipe[0]); cli->wake_pipe[0] = -1; }
    if (cli->wake_pipe[1] >= 0) { close(cli->wake_pipe[1]); cli->wake_pipe[1] = -1; }
#else
    (void)cli;
#endif
}

static void rpc_sync_init(RosieRemoteClient *cli) {
#ifdef _WIN32
    InitializeCriticalSection(&cli->rpc_mu);
    InitializeConditionVariable(&cli->rpc_cv);
#else
    pthread_mutex_init(&cli->rpc_mu, NULL);
    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    (void)pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    pthread_cond_init(&cli->rpc_cv, &attr);
    pthread_condattr_destroy(&attr);
#endif
}

static void rpc_sync_destroy(RosieRemoteClient *cli) {
    for (size_t i = 0; i < ROSIE_REMOTE_MAX_WAITERS; i++) {
        free(cli->waiters[i].llm_text);
        free(cli->waiters[i].tts_bytes);
        cli->waiters[i].llm_text  = NULL;
        cli->waiters[i].tts_bytes = NULL;
        cli->waiters[i].in_use    = false;
    }
#ifdef _WIN32
    DeleteCriticalSection(&cli->rpc_mu);
#else
    pthread_cond_destroy(&cli->rpc_cv);
    pthread_mutex_destroy(&cli->rpc_mu);
#endif
}

static void rpc_lock(RosieRemoteClient *cli) {
#ifdef _WIN32
    EnterCriticalSection(&cli->rpc_mu);
#else
    pthread_mutex_lock(&cli->rpc_mu);
#endif
}

static void rpc_unlock(RosieRemoteClient *cli) {
#ifdef _WIN32
    LeaveCriticalSection(&cli->rpc_mu);
#else
    pthread_mutex_unlock(&cli->rpc_mu);
#endif
}

static void rpc_broadcast_locked(RosieRemoteClient *cli) {
#ifdef _WIN32
    WakeAllConditionVariable(&cli->rpc_cv);
#else
    pthread_cond_broadcast(&cli->rpc_cv);
#endif
}

/* Caller MUST hold rpc_mu. Waits up to wait_ms milliseconds. */
static void rpc_wait_locked(RosieRemoteClient *cli, int wait_ms) {
    if (wait_ms <= 0) return;
#ifdef _WIN32
    (void)SleepConditionVariableCS(&cli->rpc_cv, &cli->rpc_mu, (DWORD)wait_ms);
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return;
    ts.tv_sec  += (time_t)(wait_ms / 1000);
    ts.tv_nsec += (long)(wait_ms % 1000) * 1000000L;
    if (ts.tv_nsec >= 1000000000L) {
        ts.tv_sec  += 1;
        ts.tv_nsec -= 1000000000L;
    }
    (void)pthread_cond_timedwait(&cli->rpc_cv, &cli->rpc_mu, &ts);
#endif
}

static int rpc_waiter_alloc(RosieRemoteClient *cli, RemoteRpcKind kind, uint32_t *req_id_out) {
    rpc_lock(cli);
    int slot = -1;
    for (int i = 0; i < (int)ROSIE_REMOTE_MAX_WAITERS; i++) {
        if (!cli->waiters[i].in_use) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        rpc_unlock(cli);
        return -1;
    }
    uint32_t rid = ++cli->next_rpc_id;
    if (rid == 0u) rid = ++cli->next_rpc_id;
    RemoteRpcWaiter *w = &cli->waiters[slot];
    memset(w, 0, sizeof(*w));
    w->in_use = true;
    w->kind   = kind;
    w->req_id = rid;
    if (req_id_out) *req_id_out = rid;
    rpc_unlock(cli);
    return slot;
}

static void rpc_waiter_release_locked(RemoteRpcWaiter *w) {
    free(w->llm_text);
    free(w->tts_bytes);
    memset(w, 0, sizeof(*w));
}

static void rpc_waiter_abort_all(RosieRemoteClient *cli) {
    rpc_lock(cli);
    for (size_t i = 0; i < ROSIE_REMOTE_MAX_WAITERS; i++) {
        if (cli->waiters[i].in_use && !cli->waiters[i].done) {
            cli->waiters[i].ok   = false;
            cli->waiters[i].done = true;
        }
    }
    rpc_broadcast_locked(cli);
    rpc_unlock(cli);
}

/* ---------- Non-blocking Outbound WS Frame Queue ---------- */

static void remote_out_free_list(RemoteOutFrame *head) {
    while (head) {
        RemoteOutFrame *next = head->next;
        if (head->data && head->len > 0u) rosie_secure_zero(head->data, head->len);
        free(head->data);
        free(head);
        head = next;
    }
}

/* Caller MUST hold cli->send_mu. Never performs network I/O. */
static bool remote_enqueue_ws_locked(RosieRemoteClient *cli, uint8_t opcode,
                                     const uint8_t *payload, size_t payload_len) {
    if (!cli || !cli->conn) return false;
    if (cli->tx_queued_frames >= ROSIE_REMOTE_MAX_TX_FRAMES) return false;
    size_t max_len = payload_len + 16u;
    if (max_len > ROSIE_REMOTE_MAX_TX_BYTES ||
        cli->tx_queued_bytes > ROSIE_REMOTE_MAX_TX_BYTES - max_len) {
        return false;
    }
    RemoteOutFrame *f = (RemoteOutFrame *)calloc(1, sizeof(*f));
    if (!f) return false;
    f->data = (uint8_t *)malloc(max_len);
    if (!f->data) {
        free(f);
        return false;
    }
    size_t n = rosie_ws_encode_frame(f->data, max_len, opcode, true, payload, payload_len);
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

static bool remote_send_vwp(RosieRemoteClient *cli, const VwpBuf *buf) {
    if (!cli || !buf || buf->len == 0u) return false;
    rosie_mutex_lock(&cli->send_mu);
    if (!cli->conn) {
        rosie_mutex_unlock(&cli->send_mu);
        return false;
    }
    bool ok = false;
    if (cli->pq_active) {
        VwpBuf wrapped;
        vwp_buf_init(&wrapped, buf->len + 64u);
        uint32_t oseq = ++cli->pq_outer_seq;
        ok = rosie_pq_session_wrap_frame(&cli->pq, oseq, buf->data, buf->len, &wrapped) &&
             remote_enqueue_ws_locked(cli, ROSIE_WS_OP_BINARY, wrapped.data, wrapped.len);
        if (wrapped.data && wrapped.len > 0u) rosie_secure_zero(wrapped.data, wrapped.len);
        vwp_buf_clear(&wrapped);
    } else {
        ok = remote_enqueue_ws_locked(cli, ROSIE_WS_OP_BINARY, buf->data, buf->len);
    }
    rosie_mutex_unlock(&cli->send_mu);
    if (ok) remote_wake_signal(cli);
    return ok;
}

static bool remote_flush_tx(RosieRemoteClient *cli) {
    if (!cli || !cli->conn) return false;
    for (int iter = 0; iter < 64; iter++) {
        if (!cli->io_cur_tx) {
            rosie_mutex_lock(&cli->send_mu);
            RemoteOutFrame *f = cli->tx_head;
            if (f) {
                cli->tx_head = f->next;
                if (!cli->tx_head) cli->tx_tail = NULL;
                f->next = NULL;
                if (cli->tx_queued_bytes >= f->len) cli->tx_queued_bytes -= f->len;
                else cli->tx_queued_bytes = 0u;
                if (cli->tx_queued_frames > 0u) cli->tx_queued_frames--;
                cli->io_cur_tx = f;
            }
            rosie_mutex_unlock(&cli->send_mu);
        }
        RemoteOutFrame *f = cli->io_cur_tx;
        if (!f) return true;
        int rc = rosie_tls_write(cli->conn, f->data + f->sent, f->len - f->sent);
        if (rc > 0) {
            f->sent += (size_t)rc;
            if (f->sent >= f->len) {
                if (f->data && f->len > 0u) rosie_secure_zero(f->data, f->len);
                free(f->data);
                free(f);
                cli->io_cur_tx = NULL;
            }
            continue;
        }
        if (rc == ROSIE_TLS_WANT_WRITE || rc == ROSIE_TLS_WANT_READ) {
            return true;
        }
        return false;
    }
    return true;
}

static bool remote_has_pending_tx(RosieRemoteClient *cli) {
    if (cli->io_cur_tx) return true;
    rosie_mutex_lock(&cli->send_mu);
    bool has = (cli->tx_head != NULL);
    rosie_mutex_unlock(&cli->send_mu);
    return has;
}

static void drop_connection_ex(RosieRemoteClient *cli, const char *reason, bool notify_cb) {
    rosie_mutex_lock(&cli->send_mu);
    rosie_mutex_lock(&cli->mu);
    RosieTlsConn *c = cli->conn;
    cli->conn          = NULL;
    bool was_connected = cli->connected || cli->authenticated;
    cli->connected     = false;
    cli->authenticated = false;
    cli->session_active = false;
    if (cli->encoder) {
        rosie_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    cli->pcm_accum_len = 0;
    if (reason && *reason) rosie_strlcpy(cli->last_error, reason, sizeof(cli->last_error));
    rosie_mutex_unlock(&cli->mu);

    cli->pq_active      = false;
    cli->pq_prev_valid  = false;
    cli->rekey_inflight = false;
    cli->pq_outer_seq   = 0u;
    rosie_pq_session_clear(&cli->pq);
    rosie_pq_session_clear(&cli->pq_prev);
    RemoteOutFrame *q_head = cli->tx_head;
    cli->tx_head = cli->tx_tail = NULL;
    cli->tx_queued_bytes  = 0u;
    cli->tx_queued_frames = 0u;
    RemoteOutFrame *cur_tx = cli->io_cur_tx;
    cli->io_cur_tx = NULL;
    rosie_mutex_unlock(&cli->send_mu);

    remote_out_free_list(cur_tx);
    remote_out_free_list(q_head);
    rpc_waiter_abort_all(cli);

    if (c) rosie_tls_close(c);
    rosie_ws_reader_clear(&cli->ws_rx);
    rosie_ws_reader_init(&cli->ws_rx, false);

    if (notify_cb && was_connected && cli->cbs.on_state) {
        cli->cbs.on_state(false, NULL, 0.0, reason ? reason : "Disconnected", cli->cbs.userdata);
    }
}

static void drop_connection(RosieRemoteClient *cli, const char *reason) {
    drop_connection_ex(cli, reason, true);
}

static const char *remote_effective_pq_pin(const RosieRemoteParams *p) {
    if (!p) return NULL;
    if (p->pq_pin[0]) return p->pq_pin;
    if (p->token[0])  return p->token;
    return NULL;
}

static void dispatch_server_msg(RosieRemoteClient *cli, const uint8_t *msg, size_t len) {
    VwpHeader hdr;
    if (!vwp_decode_header(msg, len, &hdr)) return;
    const uint8_t *payload = msg + VWP_HDR_SIZE;
    size_t         plen    = len - VWP_HDR_SIZE;

    switch ((VwpMsgType)hdr.type) {
        case VWP_MSG_PQ_INIT: {
            /* Encrypted in-band PQ rekey response or ACK (arrives decrypted inside PQ_ENC). */
            if (plen == 0u) {
                /* Server ACK under new key: previous session key already retired on unwrap. */
                break;
            }
            VwpPqInitMsg pq_srv;
            if (!cli->rekey_inflight ||
                !vwp_decode_pq_init(payload, plen, &pq_srv) ||
                pq_srv.kind != (uint8_t)VWP_PQ_INIT_SERVER ||
                pq_srv.data_len != VWP_PQ_PK_BYTES) {
                drop_connection(cli, "Invalid PQ rekey challenge");
                break;
            }
            RosiePqSession next_pq;
            memset(&next_pq, 0, sizeof(next_pq));
            uint8_t cli_ct[ROSIE_HYBRID_CT_BYTES];
            uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES];
            const char *pin = remote_effective_pq_pin(&cli->params);
            size_t fp_len = strlen(cli->peer_fp);
            if (!rosie_pq_session_client_finish_ex(&next_pq, pq_srv.data, pq_srv.nonce,
                                                   cli_ct, cli_nonce, pin,
                                                   (const uint8_t *)cli->peer_fp, fp_len)) {
                rosie_pq_session_clear(&next_pq);
                drop_connection(cli, "PQ rekey encaps failed");
                break;
            }
            rosie_mutex_lock(&cli->mu);
            uint32_t rseq = ++cli->next_seq;
            rosie_mutex_unlock(&cli->mu);

            VwpBuf rbuf;
            vwp_buf_init(&rbuf, VWP_PQ_CT_BYTES + 64u);
            bool sent = vwp_encode_pq_init_client(&rbuf, rseq, cli_ct, cli_nonce) &&
                        remote_send_vwp(cli, &rbuf);
            rosie_secure_zero(cli_ct, sizeof(cli_ct));
            rosie_secure_zero(cli_nonce, sizeof(cli_nonce));
            vwp_buf_clear(&rbuf);
            if (!sent) {
                rosie_pq_session_clear(&next_pq);
                drop_connection(cli, "PQ rekey send failed");
                break;
            }
            /* Atomically activate next_pq for all subsequent TX; retain pq_prev only until
             * the first server frame arrives under next_pq (FIFO ordering guarantees safety). */
            rosie_mutex_lock(&cli->send_mu);
            rosie_pq_session_clear(&cli->pq_prev);
            cli->pq_prev        = cli->pq;
            cli->pq_prev_valid  = true;
            cli->pq             = next_pq;
            cli->pq_outer_seq   = 0u;
            cli->rekey_inflight = false;
            rosie_mutex_unlock(&cli->send_mu);
            rosie_pq_session_clear(&next_pq);
            break;
        }

        case VWP_MSG_HELLO: {
            VwpHelloMsg hm;
            if (!vwp_decode_hello(payload, plen, &hm)) break;
            if (hm.status != VWP_AUTH_OK) {
                const char *err = (hm.status == VWP_AUTH_BAD_TOKEN) ? "Authentication failed (bad token)"
                                  : "Server rejected connection";
                /* CM-17: pass notify_cb=false so on_state(false) is invoked exactly once! */
                drop_connection_ex(cli, err, false);
                if (cli->cbs.on_state) {
                    cli->cbs.on_state(false, &hm, 0.0, err, cli->cbs.userdata);
                }
                break;
            }
            VwpCodecId negotiated = rosie_codec_negotiate(cli->params.codec_pref, cli->params.host, hm.caps);
            rosie_mutex_lock(&cli->mu);
            cli->hello            = hm;
            cli->authenticated    = true;
            cli->negotiated_codec = negotiated;
            cli->last_error[0]    = '\0';
            double rtt            = cli->rtt_ms;
            rosie_mutex_unlock(&cli->mu);

            if (cli->cbs.on_state) {
                cli->cbs.on_state(true, &hm, rtt, NULL, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_PONG: {
            VwpPingPongMsg pm;
            if (vwp_decode_pong(payload, plen, &pm)) {
                int64_t dt_us = rosie_time_monotonic_us() - pm.client_us;
                if (dt_us >= 0 && dt_us < 60000000) {
                    rosie_mutex_lock(&cli->mu);
                    cli->rtt_ms = (double)dt_us / 1000.0;
                    rosie_mutex_unlock(&cli->mu);
                }
            }
            break;
        }

        case VWP_MSG_PREVIEW: {
            if (!cli->cbs.on_preview) break;
            VwpPreviewMsg pm;
            if (vwp_decode_preview(payload, plen, &pm)) {
                cli->cbs.on_preview(&pm, cli->cbs.userdata);
                vwp_preview_clear(&pm);
            }
            break;
        }

        case VWP_MSG_STAGE: {
            if (!cli->cbs.on_stage) break;
            VwpStageMsg sm;
            if (vwp_decode_stage(payload, plen, &sm)) {
                cli->cbs.on_stage(&sm, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_DELTA: {
            if (!cli->cbs.on_delta || plen == 0) break;
            char *txt = rosie_strndup((const char *)payload, plen);
            if (txt) {
                cli->cbs.on_delta(txt, cli->cbs.userdata);
                free(txt);
            }
            break;
        }

        case VWP_MSG_FINAL: {
            VwpFinalMsg fm;
            if (vwp_decode_final(hdr.flags, payload, plen, &fm)) {
                if (cli->cbs.on_final) cli->cbs.on_final(&fm, cli->cbs.userdata);
                vwp_final_clear(&fm);
            }
            break;
        }

        case VWP_MSG_LANG: {
            VwpLangMsg lm;
            if (vwp_decode_lang(payload, plen, &lm) && lm.lang[0]) {
                rosie_mutex_lock(&cli->mu);
                rosie_strlcpy(cli->hello.active_lang, lm.lang, sizeof(cli->hello.active_lang));
                rosie_mutex_unlock(&cli->mu);
                if (cli->cbs.on_lang_sync) cli->cbs.on_lang_sync(lm.lang, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_HIST_DATA: {
            if (!cli->cbs.on_history) break;
            VwpHistDataMsg hd;
            if (vwp_decode_hist_data(payload, plen, &hd)) {
                cli->cbs.on_history(&hd, cli->cbs.userdata);
                vwp_hist_data_clear(&hd);
            }
            break;
        }

        case VWP_MSG_LLM_RESP: {
            VwpLlmRespMsg lr;
            if (vwp_decode_llm_resp(payload, plen, &lr)) {
                rpc_lock(cli);
                for (size_t i = 0; i < ROSIE_REMOTE_MAX_WAITERS; i++) {
                    RemoteRpcWaiter *w = &cli->waiters[i];
                    if (w->in_use && !w->done && w->kind == RPC_KIND_LLM && w->req_id == lr.req_id) {
                        free(w->llm_text);
                        w->llm_text = lr.text;
                        lr.text     = NULL;
                        w->ok       = lr.ok;
                        w->done     = true;
                        rpc_broadcast_locked(cli);
                        break;
                    }
                }
                rpc_unlock(cli);
                vwp_llm_resp_clear(&lr);
            }
            break;
        }

        case VWP_MSG_TTS_AUDIO: {
            VwpTtsAudioMsg ta;
            if (vwp_decode_tts_audio(payload, plen, &ta)) {
                rpc_lock(cli);
                for (size_t i = 0; i < ROSIE_REMOTE_MAX_WAITERS; i++) {
                    RemoteRpcWaiter *w = &cli->waiters[i];
                    if (w->in_use && !w->done && w->kind == RPC_KIND_TTS && w->req_id == ta.req_id) {
                        free(w->tts_bytes);
                        w->tts_bytes   = ta.audio_bytes;
                        w->tts_len     = ta.audio_len;
                        w->tts_sr      = ta.sample_rate;
                        ta.audio_bytes = NULL;
                        ta.audio_len   = 0;
                        w->ok          = ta.ok;
                        w->done        = true;
                        rpc_broadcast_locked(cli);
                        break;
                    }
                }
                rpc_unlock(cli);
                vwp_tts_audio_clear(&ta);
            }
            break;
        }

        case VWP_MSG_AGENT_SNAP: {
            if (!cli->cbs.on_agent_snap) break;
            VwpAgentSnapMsg snap;
            if (vwp_decode_agent_snap(payload, plen, &snap)) {
                cli->cbs.on_agent_snap(&snap, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_CHAT_RESP: {
            VwpChatRespMsg cr;
            if (vwp_decode_chat_resp(payload, plen, &cr)) {
                rpc_lock(cli);
                for (size_t i = 0; i < ROSIE_REMOTE_MAX_WAITERS; i++) {
                    RemoteRpcWaiter *w = &cli->waiters[i];
                    if (w->in_use && !w->done && w->kind == RPC_KIND_CHAT && w->req_id == cr.req_id) {
                        memset(&w->chat_reply, 0, sizeof(w->chat_reply));
                        if (cr.say) rosie_strlcpy(w->chat_reply.say, cr.say, sizeof(w->chat_reply.say));
                        rosie_strlcpy(w->chat_reply.task, cr.task, sizeof(w->chat_reply.task));
                        rosie_strlcpy(w->chat_reply.steer, cr.steer, sizeof(w->chat_reply.steer));
                        w->chat_reply.end_chat    = cr.end_chat;
                        w->chat_reply.look_cursor = cr.look_cursor;
                        w->ok                     = cr.ok;
                        w->done                   = true;
                        rpc_broadcast_locked(cli);
                        break;
                    }
                }
                rpc_unlock(cli);
                vwp_chat_resp_clear(&cr);
            }
            break;
        }

        case VWP_MSG_CHAT_SNAP: {
            if (!cli->cbs.on_chat_snap) break;
            VwpChatSnapMsg csnap;
            if (vwp_decode_chat_snap(payload, plen, &csnap)) {
                cli->cbs.on_chat_snap(&csnap, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_ERROR: {
            VwpErrorMsg em;
            if (vwp_decode_error(payload, plen, &em)) {
                rosie_mutex_lock(&cli->mu);
                rosie_strlcpy(cli->last_error, em.message, sizeof(cli->last_error));
                rosie_mutex_unlock(&cli->mu);
                if (cli->cbs.on_error) cli->cbs.on_error(em.code, em.message, cli->cbs.userdata);
            }
            break;
        }

        default:
            break;
    }
}

static bool remote_is_loopback_host(const char *host) {
    if (!host || !*host) return false;
    return strcmp(host, "127.0.0.1") == 0 ||
           strcmp(host, "localhost") == 0 ||
           strcmp(host, "::1") == 0 ||
           strcmp(host, "[::1]") == 0;
}

static bool remote_is_hex_str(const char *s, size_t len) {
    if (!s || len == 0u) return false;
    for (size_t i = 0; i < len; i++) {
        if (!isxdigit((unsigned char)s[i])) return false;
    }
    return true;
}

static bool remote_validate_pin_for_connect(const char *host, const char *cert_pin,
                                            char *err_out, size_t err_cap) {
    if (cert_pin && cert_pin[0] != '\0') {
        size_t plen = strlen(cert_pin);
        if (plen != 64u || !remote_is_hex_str(cert_pin, plen)) {
            if (err_out && err_cap > 0u) {
                rosie_strlcpy(err_out, "Invalid certificate pin (expected 64 hex chars)", err_cap);
            }
            return false;
        }
        return true;
    }
    if (!remote_is_loopback_host(host)) {
        if (err_out && err_cap > 0u) {
            rosie_strlcpy(err_out, "Certificate pin required for remote host", err_cap);
        }
        return false;
    }
    return true;
}

/* Blocking helper used ONLY during initial pre-auth PQ-E2EE handshake (before conn is shared). */
static int remote_ws_recv_binary_until(RosieTlsConn *conn, RosieWsReader *rx,
                                       int64_t deadline_us, const atomic_bool *stop_opt) {
    for (;;) {
        RosieWsEvent ev = rosie_ws_poll_read(conn, rx);
        if (ev == ROSIE_WS_MSG_BINARY) return 1;
        if (ev == ROSIE_WS_MSG_PING) {
            (void)rosie_ws_send_frame(conn, ROSIE_WS_OP_PONG, true,
                                      rx->ctrl_buf, rx->ctrl_len, 1000);
            continue;
        }
        if (ev == ROSIE_WS_MSG_PONG) continue;
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) return -1;
        if (stop_opt && atomic_load(stop_opt)) return -1;
        int64_t rem_us = deadline_us - rosie_time_monotonic_us();
        if (rem_us <= 0) return 0;
        int wait_ms = (int)(rem_us / 1000LL);
        if (wait_ms > 50) wait_ms = 50;
        if (wait_ms < 1)  wait_ms = 1;
        if (!rosie_tls_has_pending(conn)) {
            (void)rosie_sock_wait_io(rosie_tls_fd(conn), true, false, wait_ms);
        }
    }
}

/* Perform 1-RTT X25519 + ML-KEM-768 PQ-E2EE handshake before VWP_MSG_AUTH, channel-bound
 * to the peer's TLS certificate SHA-256 fingerprint (`peer_fp`). */
static bool remote_perform_pq_handshake(RosieTlsConn *conn, RosieWsReader *rx,
                                        RosiePqSession *pq_out, const char *pin_opt,
                                        const char *peer_fp, int64_t deadline_us,
                                        const atomic_bool *stop_opt) {
    VwpBuf wire;
    vwp_buf_init(&wire, 1536u);
    bool ok = false;

    if (!vwp_encode_simple(&wire, VWP_MSG_PQ_INIT, 0u, 1u) ||
        !rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wire.data, wire.len, 3000)) {
        goto done;
    }
    if (remote_ws_recv_binary_until(conn, rx, deadline_us, stop_opt) != 1) {
        goto done;
    }

    VwpHeader hdr;
    VwpPqInitMsg pq_srv;
    if (!vwp_decode_header(rx->msg_buf, rx->msg_len, &hdr) ||
        hdr.type != VWP_MSG_PQ_INIT ||
        !vwp_decode_pq_init(rx->msg_buf + VWP_HDR_SIZE, rx->msg_len - VWP_HDR_SIZE, &pq_srv) ||
        pq_srv.kind != (uint8_t)VWP_PQ_INIT_SERVER ||
        pq_srv.data_len != VWP_PQ_PK_BYTES) {
        goto done;
    }

    uint8_t cli_ct[ROSIE_HYBRID_CT_BYTES];
    uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES];
    size_t fp_len = peer_fp ? strlen(peer_fp) : 0u;
    if (!rosie_pq_session_client_finish_ex(pq_out, pq_srv.data, pq_srv.nonce,
                                           cli_ct, cli_nonce, pin_opt,
                                           (const uint8_t *)peer_fp, fp_len)) {
        rosie_secure_zero(cli_ct, sizeof(cli_ct));
        rosie_secure_zero(cli_nonce, sizeof(cli_nonce));
        goto done;
    }
    ok = vwp_encode_pq_init_client(&wire, 2u, cli_ct, cli_nonce) &&
         rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wire.data, wire.len, 3000);
    rosie_secure_zero(cli_ct, sizeof(cli_ct));
    rosie_secure_zero(cli_nonce, sizeof(cli_nonce));

done:
    if (wire.data && wire.len > 0u) rosie_secure_zero(wire.data, wire.len);
    vwp_buf_clear(&wire);
    if (!ok) rosie_pq_session_clear(pq_out);
    return ok;
}

static bool connect_once(RosieRemoteClient *cli) {
    if (!cli->params.host[0] || cli->params.port <= 0) {
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, "Remote host not configured", sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    char pin_err[128] = "";
    if (!remote_validate_pin_for_connect(cli->params.host, cli->params.cert_pin, pin_err, sizeof(pin_err))) {
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, pin_err, sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        if (cli->cbs.on_state) cli->cbs.on_state(false, NULL, 0.0, pin_err, cli->cbs.userdata);
        return false;
    }

    RosieSocket fd = rosie_sock_connect(cli->params.host, cli->params.port, 4000);
    if (fd == ROSIE_INVALID_SOCKET) {
        rosie_mutex_lock(&cli->mu);
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot reach %.96s:%d",
                 cli->params.host, cli->params.port);
        rosie_mutex_unlock(&cli->mu);
        return false;
    }

    RosieTlsConn *conn = rosie_tls_connect_new(cli->tls_ctx, fd, cli->params.host,
                                               cli->params.cert_pin);
    if (!conn) return false;

    int hs = rosie_tls_handshake_blocking(conn, 5000);
    if (hs != ROSIE_TLS_OK) {
        const char *err = (hs == ROSIE_TLS_PIN_FAIL)
                              ? "Certificate fingerprint mismatch (blocked)"
                              : "TLS 1.3 handshake failed";
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, err, sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        rosie_tls_close(conn);
        if (cli->cbs.on_state) cli->cbs.on_state(false, NULL, 0.0, err, cli->cbs.userdata);
        return false;
    }

    char peer_fp[65] = "";
    (void)rosie_tls_conn_peer_fingerprint(conn, peer_fp);

    rosie_ws_reader_clear(&cli->ws_rx);
    rosie_ws_reader_init(&cli->ws_rx, false);
    if (!rosie_ws_client_handshake(conn, cli->params.host, cli->params.port, "/v1", &cli->ws_rx, 4000)) {
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, "WebSocket upgrade failed", sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        rosie_tls_close(conn);
        return false;
    }

    /* H-01: Establish 1-RTT Hybrid PQ-E2EE BEFORE VWP_MSG_AUTH, bound to peer TLS cert identity. */
    RosiePqSession pq;
    memset(&pq, 0, sizeof(pq));
    int64_t pq_deadline = rosie_time_monotonic_us() + 4000000LL;
    if (!remote_perform_pq_handshake(conn, &cli->ws_rx, &pq,
                                     remote_effective_pq_pin(&cli->params),
                                     peer_fp, pq_deadline, &cli->stop_flag)) {
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, "PQ-E2EE handshake failed", sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        rosie_tls_close(conn);
        return false;
    }

    rosie_mutex_lock(&cli->send_mu);
    rosie_mutex_lock(&cli->mu);
    cli->conn      = conn;
    cli->connected = true;
    rosie_strlcpy(cli->tls_version, rosie_tls_conn_version(conn), sizeof(cli->tls_version));
    rosie_strlcpy(cli->peer_fp, peer_fp, sizeof(cli->peer_fp));
    uint32_t auth_seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);
    rosie_pq_session_clear(&cli->pq);
    rosie_pq_session_clear(&cli->pq_prev);
    cli->pq             = pq;
    cli->pq_active      = true;
    cli->pq_prev_valid  = false;
    cli->rekey_inflight = false;
    cli->pq_outer_seq   = 0u;
    rosie_mutex_unlock(&cli->send_mu);
    rosie_pq_session_clear(&pq);

    VwpBuf auth_frame;
    vwp_buf_init(&auth_frame, 256);
    bool sent = vwp_encode_auth(&auth_frame, auth_seq, cli->params.token,
                                cli->params.device_name[0] ? cli->params.device_name : "rosie-client") &&
                remote_send_vwp(cli, &auth_frame);
    if (auth_frame.data && auth_frame.len > 0u) rosie_secure_zero(auth_frame.data, auth_frame.len);
    vwp_buf_clear(&auth_frame);
    if (!sent) {
        drop_connection(cli, "Failed to send AUTH");
        return false;
    }

    /* Send immediate encrypted PING right behind AUTH so RTT is populated within milliseconds */
    (void)rosie_remote_ping(cli);
    if (!remote_flush_tx(cli)) {
        drop_connection(cli, "Failed to flush AUTH");
        return false;
    }
    return true;
}

static bool remote_wait_io_or_wake(RosieRemoteClient *cli, RosieTlsConn *c, bool want_write, int timeout_ms) {
#ifdef _WIN32
    (void)cli;
    WSAPOLLFD pfd;
    memset(&pfd, 0, sizeof(pfd));
    pfd.fd     = (SOCKET)rosie_tls_fd(c);
    pfd.events = (SHORT)(POLLRDNORM | (want_write ? POLLWRNORM : 0));
    int rc = WSAPoll(&pfd, 1, want_write ? 5 : timeout_ms);
    return rc > 0;
#else
    struct pollfd pfds[2];
    memset(pfds, 0, sizeof(pfds));
    pfds[0].fd     = rosie_tls_fd(c);
    pfds[0].events = (short)(POLLIN | (want_write ? POLLOUT : 0));
    nfds_t nfds = 1;
    if (cli->wake_pipe[0] >= 0) {
        pfds[1].fd     = cli->wake_pipe[0];
        pfds[1].events = POLLIN;
        nfds = 2;
    }
    int rc = poll(pfds, nfds, timeout_ms);
    if (rc > 0 && nfds == 2 && pfds[1].revents != 0) {
        remote_wake_drain(cli);
    }
    return rc > 0;
#endif
}

static void remote_loop_main(RosieRemoteClient *cli) {
    if (!cli) return;
    int backoff_ms = 500;
    int64_t last_ping_us = 0;

    while (!atomic_load(&cli->stop_flag)) {
        if (!cli->conn) {
            if (connect_once(cli)) {
                backoff_ms   = 500;
                last_ping_us = rosie_time_monotonic_us();
            } else {
                for (int waited = 0; waited < backoff_ms && !atomic_load(&cli->stop_flag); waited += 50) {
                    rosie_sleep_ms(50);
                }
                if (backoff_ms < 5000) backoff_ms *= 2;
                continue;
            }
        }

        /* Keepalive ping every 10 seconds */
        int64_t now_us = rosie_time_monotonic_us();
        if (cli->authenticated && (now_us - last_ping_us) >= 10000000) {
            last_ping_us = now_us;
            (void)rosie_remote_ping(cli);
        }

        /* Proactive encrypted in-band PQ-E2EE rekey when 64 MiB or 30 min threshold hits */
        if (cli->authenticated && cli->pq_active && !cli->rekey_inflight) {
            rosie_mutex_lock(&cli->send_mu);
            bool need_rekey = cli->pq_active && !cli->rekey_inflight &&
                              rosie_pq_session_needs_rekey(&cli->pq, 0);
            if (need_rekey) cli->rekey_inflight = true;
            rosie_mutex_unlock(&cli->send_mu);
            if (need_rekey) {
                rosie_mutex_lock(&cli->mu);
                uint32_t rk_seq = ++cli->next_seq;
                rosie_mutex_unlock(&cli->mu);
                VwpBuf rk;
                vwp_buf_init(&rk, 32u);
                if (!vwp_encode_simple(&rk, VWP_MSG_PQ_INIT, 0u, rk_seq) ||
                    !remote_send_vwp(cli, &rk)) {
                    cli->rekey_inflight = false;
                }
                vwp_buf_clear(&rk);
            }
        }

        RosieTlsConn *c = cli->conn;
        if (!c) continue;

        /* Flush queued outbound frames non-blockingly on the single I/O thread */
        if (!remote_flush_tx(cli)) {
            drop_connection(cli, "Write error");
            continue;
        }

        bool want_write = remote_has_pending_tx(cli);
        bool ready = rosie_tls_has_pending(c) || want_write ||
                     remote_wait_io_or_wake(cli, c, want_write, 40);
        if (!ready) continue;

        if (cli->conn && !remote_flush_tx(cli)) {
            drop_connection(cli, "Write error");
            continue;
        }

        for (int iter = 0; iter < 32; iter++) {
            if (!cli->conn) break;
            RosieWsEvent ev = rosie_ws_poll_read(cli->conn, &cli->ws_rx);
            if (ev == ROSIE_WS_MSG_NONE) break;
            if (ev == ROSIE_WS_MSG_PING) {
                rosie_mutex_lock(&cli->send_mu);
                if (cli->conn) {
                    (void)remote_enqueue_ws_locked(cli, ROSIE_WS_OP_PONG,
                                                   cli->ws_rx.ctrl_buf, cli->ws_rx.ctrl_len);
                }
                rosie_mutex_unlock(&cli->send_mu);
                if (!remote_flush_tx(cli)) {
                    drop_connection(cli, "Write error");
                    break;
                }
                continue;
            }
            if (ev == ROSIE_WS_MSG_PONG) continue;
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
                drop_connection(cli, "Connection closed");
                break;
            }
            if (ev == ROSIE_WS_MSG_BINARY) {
                if (cli->pq_active) {
                    VwpBuf plain;
                    vwp_buf_init(&plain, cli->ws_rx.msg_len);
                    rosie_mutex_lock(&cli->send_mu);
                    bool unwrapped = rosie_pq_session_unwrap_frame(
                        &cli->pq, cli->ws_rx.msg_buf, cli->ws_rx.msg_len, &plain);
                    if (unwrapped) {
                        if (cli->pq_prev_valid) {
                            rosie_pq_session_clear(&cli->pq_prev);
                            cli->pq_prev_valid = false;
                        }
                    } else if (cli->pq_prev_valid) {
                        unwrapped = rosie_pq_session_unwrap_frame(
                            &cli->pq_prev, cli->ws_rx.msg_buf, cli->ws_rx.msg_len, &plain);
                    }
                    rosie_mutex_unlock(&cli->send_mu);
                    if (!unwrapped) {
                        if (plain.data && plain.len > 0u) rosie_secure_zero(plain.data, plain.len);
                        vwp_buf_clear(&plain);
                        drop_connection(cli, "PQ-E2EE authentication failed");
                        break;
                    }
                    dispatch_server_msg(cli, plain.data, plain.len);
                    if (plain.data && plain.len > 0u) rosie_secure_zero(plain.data, plain.len);
                    vwp_buf_clear(&plain);
                } else {
                    dispatch_server_msg(cli, cli->ws_rx.msg_buf, cli->ws_rx.msg_len);
                }
            }
        }
        if (cli->conn && !remote_flush_tx(cli)) {
            drop_connection(cli, "Write error");
        }
    }

    drop_connection(cli, "Client stopped");
}

#ifdef _WIN32
static DWORD WINAPI remote_win_thread(LPVOID p) {
    remote_loop_main((RosieRemoteClient *)p);
    return 0;
}
#else
static void *remote_posix_thread(void *p) {
    remote_loop_main((RosieRemoteClient *)p);
    return NULL;
}
#endif

/* ---------- Public Client API ---------- */

RosieRemoteClient *rosie_remote_create(
    const RosieRemoteParams    *params,
    const RosieRemoteCallbacks *callbacks
) {
    if (!params || !rosie_tls_available() || !rosie_net_init()) return NULL;
    RosieTlsClientCtx *tctx = rosie_tls_client_ctx_create();
    if (!tctx) return NULL;

    RosieRemoteClient *cli = (RosieRemoteClient *)calloc(1, sizeof(RosieRemoteClient));
    if (!cli) {
        rosie_tls_client_ctx_destroy(tctx);
        return NULL;
    }
    atomic_store(&cli->refcount, 1);
    atomic_store(&cli->destroyed, false);
    cli->params  = *params;
    if (callbacks) cli->cbs = *callbacks;
    cli->tls_ctx = tctx;
    cli->negotiated_codec = VWP_CODEC_PCM16;
    rosie_mutex_init(&cli->mu);
    rosie_mutex_init(&cli->send_mu);
    rpc_sync_init(cli);
    remote_wake_init(cli);
    rosie_ws_reader_init(&cli->ws_rx, false);
    atomic_store(&cli->stop_flag, false);

#ifdef _WIN32
    cli->thread = CreateThread(NULL, 0, remote_win_thread, cli, 0, NULL);
    cli->thread_started = (cli->thread != NULL);
#else
    cli->thread_started = (pthread_create(&cli->thread, NULL, remote_posix_thread, cli) == 0);
#endif
    if (!cli->thread_started) {
        rosie_remote_destroy(cli);
        return NULL;
    }
    return cli;
}

RosieRemoteClient *rosie_remote_ref(RosieRemoteClient *c) {
    if (!c) return NULL;
    int cur = atomic_load_explicit(&c->refcount, memory_order_acquire);
    while (cur > 0) {
        if (atomic_compare_exchange_weak_explicit(&c->refcount, &cur, cur + 1,
                                                  memory_order_acq_rel, memory_order_acquire)) {
            return c;
        }
    }
    return NULL;
}

void rosie_remote_unref(RosieRemoteClient *c) {
    if (!c) return;
    if (atomic_fetch_sub_explicit(&c->refcount, 1, memory_order_acq_rel) != 1) {
        return;
    }
    atomic_store(&c->stop_flag, true);
    remote_wake_signal(c);
    if (c->thread_started) {
#ifdef _WIN32
        WaitForSingleObject(c->thread, INFINITE);
        CloseHandle(c->thread);
#else
        pthread_join(c->thread, NULL);
#endif
        c->thread_started = false;
    }
    drop_connection_ex(c, NULL, false);
    rpc_sync_destroy(c);
    remote_wake_close(c);
    rosie_ws_reader_clear(&c->ws_rx);
    rosie_tls_client_ctx_destroy(c->tls_ctx);
    rosie_mutex_destroy(&c->send_mu);
    rosie_mutex_destroy(&c->mu);
    rosie_secure_zero(c->params.token, sizeof(c->params.token));
    rosie_secure_zero(c->params.pq_pin, sizeof(c->params.pq_pin));
    free(c);
}

void rosie_remote_destroy(RosieRemoteClient *cli) {
    if (!cli) return;
    if (atomic_exchange(&cli->destroyed, true)) return;
    atomic_store(&cli->stop_flag, true);
    remote_wake_signal(cli);
    rpc_waiter_abort_all(cli);
    rosie_remote_unref(cli);
}

bool rosie_remote_wait_ready(RosieRemoteClient *cli, int timeout_ms) {
    if (!cli) return false;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    while (rosie_time_monotonic_us() < deadline) {
        rosie_mutex_lock(&cli->mu);
        bool ok = cli->authenticated;
        rosie_mutex_unlock(&cli->mu);
        if (ok) return true;
        rosie_sleep_ms(10);
    }
    return false;
}

uint32_t rosie_remote_start_session(RosieRemoteClient *cli, const RosieRemoteSessionOpts *opts) {
    if (!cli || !opts) return 0;
    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        rosie_mutex_unlock(&cli->mu);
        return 0;
    }
    VwpCodecId cid = cli->negotiated_codec;
    if (cli->encoder) {
        rosie_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    cli->encoder = rosie_audio_enc_create(cid, ROSIE_NET_SAMPLE_RATE);
    if (!cli->encoder) {
        cid = VWP_CODEC_PCM16;
        cli->encoder = rosie_audio_enc_create(cid, ROSIE_NET_SAMPLE_RATE);
    }
    if (!cli->encoder) {
        rosie_mutex_unlock(&cli->mu);
        return 0;
    }
    uint32_t seq        = ++cli->next_seq;
    cli->active_seq     = seq;
    cli->session_active = true;
    cli->pcm_accum_len  = 0;
    rosie_mutex_unlock(&cli->mu);

    VwpStartMsg sm;
    memset(&sm, 0, sizeof(sm));
    sm.codec            = (uint8_t)cid;
    sm.cleanup_mode     = (uint8_t)opts->cleanup_mode;
    sm.preview_enabled  = opts->preview_enabled ? 1u : 0u;
    sm.commands_enabled = opts->commands_enabled ? 1u : 0u;
    sm.sample_rate      = ROSIE_NET_SAMPLE_RATE;
    rosie_strlcpy(sm.lang, (opts->lang && *opts->lang) ? opts->lang : "en", sizeof(sm.lang));
    rosie_strlcpy(sm.app_profile, (opts->app_profile && *opts->app_profile) ? opts->app_profile : "prose",
                  sizeof(sm.app_profile));
    sm.edit_selection   = (char *)opts->edit_selection; /* borrowed during encode */

    uint16_t flags = 0;
    if (opts->edit_selection && *opts->edit_selection) flags |= VWP_FLAG_EDIT;
    if (opts->submit_armed)   flags |= VWP_FLAG_SUBMIT_ARMED;
    if (opts->trailing_space) flags |= VWP_FLAG_TRAILING_SPACE;
    if (opts->trailing_send)  flags |= VWP_FLAG_TRAILING_SEND;
    if (opts->incognito)      flags |= VWP_FLAG_INCOGNITO;

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool ok = vwp_encode_start(&buf, seq, flags, &sm) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok ? seq : 0;
}

static bool send_one_audio_frame(RosieRemoteClient *cli, const float *pcm_320, size_t n_samples) {
    uint8_t enc_buf[ROSIE_NET_MAX_PACKET_BYTES];
    rosie_mutex_lock(&cli->mu);
    if (!cli->session_active || !cli->encoder) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq = cli->active_seq;
    int elen = rosie_audio_enc_frame(cli->encoder, pcm_320, n_samples, enc_buf, sizeof(enc_buf));
    rosie_mutex_unlock(&cli->mu);
    if (elen <= 0) return false;

    VwpBuf frame;
    vwp_buf_init(&frame, (size_t)elen + 16);
    bool ok = vwp_encode_audio(&frame, seq, enc_buf, (size_t)elen) && remote_send_vwp(cli, &frame);
    vwp_buf_clear(&frame);
    return ok;
}

bool rosie_remote_feed_pcm(RosieRemoteClient *cli, const float *pcm_16k, size_t n_samples) {
    if (!cli || !pcm_16k || n_samples == 0) return false;
    size_t pos = 0;
    while (pos < n_samples) {
        float frame[ROSIE_NET_FRAME_SAMPLES];
        bool ready = false;

        rosie_mutex_lock(&cli->mu);
        if (!cli->session_active || !cli->encoder) {
            rosie_mutex_unlock(&cli->mu);
            return false;
        }
        size_t need = ROSIE_NET_FRAME_SAMPLES - cli->pcm_accum_len;
        size_t take = (n_samples - pos < need) ? (n_samples - pos) : need;
        memcpy(cli->pcm_accum + cli->pcm_accum_len, pcm_16k + pos, take * sizeof(float));
        cli->pcm_accum_len += take;
        pos += take;
        if (cli->pcm_accum_len == ROSIE_NET_FRAME_SAMPLES) {
            memcpy(frame, cli->pcm_accum, sizeof(frame));
            cli->pcm_accum_len = 0;
            ready = true;
        }
        rosie_mutex_unlock(&cli->mu);

        if (ready && !send_one_audio_frame(cli, frame, ROSIE_NET_FRAME_SAMPLES)) {
            return false;
        }
    }
    return true;
}

bool rosie_remote_stop_session(RosieRemoteClient *cli, bool submit_armed, bool is_paused) {
    if (!cli) return false;

    /* Flush any partial tail frame (< 20 ms) zero-padded to 320 samples (required for Opus) */
    float tail[ROSIE_NET_FRAME_SAMPLES];
    bool has_tail = false;
    uint32_t seq = 0;

    rosie_mutex_lock(&cli->mu);
    if (!cli->session_active) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    seq = cli->active_seq;
    if (cli->pcm_accum_len > 0) {
        memset(tail, 0, sizeof(tail));
        memcpy(tail, cli->pcm_accum, cli->pcm_accum_len * sizeof(float));
        cli->pcm_accum_len = 0;
        has_tail = true;
    }
    rosie_mutex_unlock(&cli->mu);

    if (has_tail) (void)send_one_audio_frame(cli, tail, ROSIE_NET_FRAME_SAMPLES);

    rosie_mutex_lock(&cli->mu);
    cli->session_active = false;
    if (cli->encoder) {
        rosie_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    rosie_mutex_unlock(&cli->mu);

    uint16_t flags = 0;
    if (submit_armed) flags |= VWP_FLAG_SUBMIT_ARMED;
    if (is_paused)    flags |= VWP_FLAG_PAUSED;

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_simple(&buf, VWP_MSG_STOP, flags, seq) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool rosie_remote_cancel_session(RosieRemoteClient *cli) {
    if (!cli) return false;
    rosie_mutex_lock(&cli->mu);
    uint32_t seq = cli->active_seq;
    cli->session_active = false;
    cli->pcm_accum_len  = 0;
    if (cli->encoder) {
        rosie_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    rosie_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_simple(&buf, VWP_MSG_CANCEL, 0, seq) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool rosie_remote_lang_op(RosieRemoteClient *cli, VwpLangOp op, const char *lang) {
    if (!cli) return false;
    rosie_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 64);
    bool ok = vwp_encode_lang(&buf, seq, op, lang ? lang : "") && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool rosie_remote_request_history(RosieRemoteClient *cli, int64_t since_ts, uint16_t limit) {
    if (!cli) return false;
    rosie_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_hist_req(&buf, seq, since_ts, limit) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool rosie_remote_ping(RosieRemoteClient *cli) {
    if (!cli) return false;
    rosie_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_ping(&buf, seq, rosie_time_monotonic_us()) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

uint8_t rosie_remote_get_caps(const RosieRemoteClient *cli) {
    if (!cli) return 0u;
    RosieRemoteClient *m = (RosieRemoteClient *)cli;
    rosie_mutex_lock(&m->mu);
    uint8_t caps = cli->authenticated ? cli->hello.caps : 0u;
    rosie_mutex_unlock(&m->mu);
    return caps;
}

bool rosie_remote_llm_request(
    RosieRemoteClient *cli,
    const char        *sys_prompt,
    const char        *user_prompt,
    const uint8_t     *image_opt,
    uint32_t           image_len,
    uint16_t           max_tokens,
    char              *out,
    size_t             out_cap,
    int                timeout_ms
) {
    if (!cli || !out || out_cap == 0) return false;
    out[0] = '\0';
    if (!rosie_remote_ref(cli)) return false;
    if (timeout_ms <= 0) timeout_ms = 30000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        rosie_mutex_unlock(&cli->mu);
        rosie_remote_unref(cli);
        return false;
    }
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    uint32_t req_id = 0u;
    int slot = rpc_waiter_alloc(cli, RPC_KIND_LLM, &req_id);
    if (slot < 0) {
        rosie_remote_unref(cli);
        return false;
    }

    VwpLlmReqMsg req;
    memset(&req, 0, sizeof(req));
    req.req_id      = req_id;
    req.max_tokens  = max_tokens ? max_tokens : 256u;
    req.sys_prompt  = (char *)(sys_prompt ? sys_prompt : "");
    req.user_prompt = (char *)(user_prompt ? user_prompt : "");
    req.image_bytes = (uint8_t *)image_opt;
    req.image_len   = image_opt ? image_len : 0u;

    VwpBuf buf;
    vwp_buf_init(&buf, 512u + req.image_len);
    bool sent = vwp_encode_llm_req(&buf, seq, &req) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    if (!sent) {
        rpc_lock(cli);
        rpc_waiter_release_locked(&cli->waiters[slot]);
        rpc_unlock(cli);
        rosie_remote_unref(cli);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    bool ok = false;
    rpc_lock(cli);
    RemoteRpcWaiter *w = &cli->waiters[slot];
    while (!w->done && !atomic_load(&cli->stop_flag)) {
        int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000LL;
        if (rem_ms <= 0) break;
        rpc_wait_locked(cli, (int)(rem_ms > 200 ? 200 : rem_ms));
    }
    if (w->done) {
        ok = w->ok;
        if (ok && w->llm_text) rosie_strlcpy(out, w->llm_text, out_cap);
    }
    rpc_waiter_release_locked(w);
    rpc_unlock(cli);
    rosie_remote_unref(cli);
    return ok && out[0] != '\0';
}

bool rosie_remote_tts_request(
    RosieRemoteClient *cli,
    const char        *text,
    const char        *lang,
    const char        *voice,
    double             speed,
    double             volume,
    float            **pcm44_out,
    size_t            *n_out,
    int                timeout_ms
) {
    if (!cli || !text || !*text || !pcm44_out || !n_out) return false;
    *pcm44_out = NULL;
    *n_out     = 0;
    if (!rosie_remote_ref(cli)) return false;
    if (timeout_ms <= 0) timeout_ms = 25000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn || !(cli->hello.caps & VWP_CAP_TTS)) {
        rosie_mutex_unlock(&cli->mu);
        rosie_remote_unref(cli);
        return false;
    }
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    uint32_t req_id = 0u;
    int slot = rpc_waiter_alloc(cli, RPC_KIND_TTS, &req_id);
    if (slot < 0) {
        rosie_remote_unref(cli);
        return false;
    }

    VwpTtsReqMsg req;
    memset(&req, 0, sizeof(req));
    req.req_id     = req_id;
    double sp_cl   = ROSIE_CLAMP(speed > 0.1 ? speed : 1.0, 0.5, 2.0);
    req.speed_x100 = (uint16_t)(sp_cl * 100.0 + 0.5);
    rosie_strlcpy(req.lang, (lang && *lang) ? lang : "en", sizeof(req.lang));
    rosie_strlcpy(req.voice, (voice && *voice) ? voice : "default", sizeof(req.voice));
    req.text       = (char *)text;

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool sent = vwp_encode_tts_req(&buf, seq, &req) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    if (!sent) {
        rpc_lock(cli);
        rpc_waiter_release_locked(&cli->waiters[slot]);
        rpc_unlock(cli);
        rosie_remote_unref(cli);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    uint8_t *raw_bytes = NULL;
    uint32_t raw_len   = 0;
    uint32_t src_sr    = 24000u;
    bool ok = false;
    rpc_lock(cli);
    RemoteRpcWaiter *w = &cli->waiters[slot];
    while (!w->done && !atomic_load(&cli->stop_flag)) {
        int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000LL;
        if (rem_ms <= 0) break;
        rpc_wait_locked(cli, (int)(rem_ms > 200 ? 200 : rem_ms));
    }
    if (w->done) {
        ok        = w->ok;
        raw_bytes = w->tts_bytes;
        raw_len   = w->tts_len;
        src_sr    = w->tts_sr ? w->tts_sr : 24000u;
        w->tts_bytes = NULL;
        w->tts_len   = 0;
    }
    rpc_waiter_release_locked(w);
    rpc_unlock(cli);
    rosie_remote_unref(cli);

    if (!ok || !raw_bytes || raw_len < 2u) {
        free(raw_bytes);
        return false;
    }

    /* Convert LE PCM16 @ src_sr -> 44.1 kHz float mono with volume scaling */
    size_t src_n = raw_len / 2u;
    double ratio = 44100.0 / (double)src_sr;
    size_t dst_n = (size_t)((double)src_n * ratio + 0.5);
    if (dst_n == 0u) {
        free(raw_bytes);
        return false;
    }
    float *out_pcm = (float *)malloc(dst_n * sizeof(float));
    if (!out_pcm) {
        free(raw_bytes);
        return false;
    }
    float gain = (float)ROSIE_CLAMP(volume > 0.0 ? volume : 0.85, 0.05, 1.5);
    for (size_t i = 0; i < dst_n; i++) {
        double pos = (double)i / ratio;
        size_t i0  = (size_t)pos;
        if (i0 >= src_n) i0 = src_n - 1u;
        size_t i1  = (i0 + 1u < src_n) ? (i0 + 1u) : i0;
        double frac = pos - (double)i0;
        int16_t s0 = (int16_t)((uint16_t)raw_bytes[i0 * 2u] | ((uint16_t)raw_bytes[i0 * 2u + 1u] << 8));
        int16_t s1 = (int16_t)((uint16_t)raw_bytes[i1 * 2u] | ((uint16_t)raw_bytes[i1 * 2u + 1u] << 8));
        float f0 = (float)s0 / 32768.0f;
        float f1 = (float)s1 / 32768.0f;
        float v  = (f0 + (f1 - f0) * (float)frac) * gain;
        if (v > 0.98f) v = 0.98f;
        if (v < -0.98f) v = -0.98f;
        out_pcm[i] = v;
    }
    free(raw_bytes);
    *pcm44_out = out_pcm;
    *n_out     = dst_n;
    return true;
}

bool rosie_remote_agent_cmd(RosieRemoteClient *cli, const char *cmd, const char *arg) {
    if (!cli || !cmd || !*cmd) return false;
    if (!rosie_remote_ref(cli)) return false;
    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        rosie_mutex_unlock(&cli->mu);
        rosie_remote_unref(cli);
        return false;
    }
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    rpc_lock(cli);
    uint32_t req_id = ++cli->next_rpc_id;
    rpc_unlock(cli);

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool ok = vwp_encode_agent_cmd(&buf, seq, req_id, cmd, arg ? arg : "") &&
              remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    rosie_remote_unref(cli);
    return ok;
}

static bool remote_chat_rpc(
    RosieRemoteClient *cli,
    VwpChatOp          op,
    const char        *lang,
    const char        *text,
    RosieChatReply    *reply_out,
    int                timeout_ms
) {
    if (!cli) return false;
    if (reply_out) memset(reply_out, 0, sizeof(*reply_out));
    if (!rosie_remote_ref(cli)) return false;
    if (timeout_ms <= 0) timeout_ms = 30000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn || !(cli->hello.caps & VWP_CAP_CHAT)) {
        rosie_mutex_unlock(&cli->mu);
        rosie_remote_unref(cli);
        return false;
    }
    uint32_t seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    uint32_t req_id = 0u;
    int slot = rpc_waiter_alloc(cli, RPC_KIND_CHAT, &req_id);
    if (slot < 0) {
        rosie_remote_unref(cli);
        return false;
    }

    VwpChatReqMsg req;
    memset(&req, 0, sizeof(req));
    req.req_id = req_id;
    req.op     = (uint8_t)op;
    rosie_strlcpy(req.lang, (lang && *lang) ? lang : "en", sizeof(req.lang));
    req.text   = (char *)(text ? text : "");

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool sent = vwp_encode_chat_req(&buf, seq, &req) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    if (!sent) {
        rpc_lock(cli);
        rpc_waiter_release_locked(&cli->waiters[slot]);
        rpc_unlock(cli);
        rosie_remote_unref(cli);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000LL;
    bool ok = false;
    rpc_lock(cli);
    RemoteRpcWaiter *w = &cli->waiters[slot];
    while (!w->done && !atomic_load(&cli->stop_flag)) {
        int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000LL;
        if (rem_ms <= 0) break;
        rpc_wait_locked(cli, (int)(rem_ms > 200 ? 200 : rem_ms));
    }
    if (w->done) {
        ok = w->ok;
        if (reply_out) *reply_out = w->chat_reply;
    }
    rpc_waiter_release_locked(w);
    rpc_unlock(cli);
    rosie_remote_unref(cli);
    return ok;
}

bool rosie_remote_chat_start(RosieRemoteClient *cli, const char *lang, int timeout_ms) {
    return remote_chat_rpc(cli, VWP_CHAT_OP_START, lang, "", NULL, timeout_ms);
}

bool rosie_remote_chat_turn(
    RosieRemoteClient *cli,
    const char        *lang,
    const char        *text,
    RosieChatReply    *reply_out,
    int                timeout_ms
) {
    if (!text || !*text) return false;
    return remote_chat_rpc(cli, VWP_CHAT_OP_TURN, lang, text, reply_out, timeout_ms);
}

bool rosie_remote_chat_end(RosieRemoteClient *cli, int timeout_ms) {
    return remote_chat_rpc(cli, VWP_CHAT_OP_END, "", "", NULL, timeout_ms);
}

bool rosie_remote_chat_sync(RosieRemoteClient *cli, int timeout_ms) {
    return remote_chat_rpc(cli, VWP_CHAT_OP_SYNC, "", "", NULL, timeout_ms);
}

void rosie_remote_get_status(const RosieRemoteClient *cli, RosieRemoteStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!cli) return;
    RosieRemoteClient *m = (RosieRemoteClient *)cli;
    rosie_mutex_lock(&m->mu);
    out->connected        = cli->connected;
    out->authenticated    = cli->authenticated;
    out->rtt_ms           = cli->rtt_ms;
    out->negotiated_codec = cli->negotiated_codec;
    rosie_strlcpy(out->tls_version, cli->tls_version, sizeof(out->tls_version));
    rosie_strlcpy(out->server_model, cli->hello.model, sizeof(out->server_model));
    rosie_strlcpy(out->server_lang, cli->hello.active_lang, sizeof(out->server_lang));
    rosie_strlcpy(out->last_error, cli->last_error, sizeof(out->last_error));
    rosie_mutex_unlock(&m->mu);
}

bool rosie_remote_build_pair_uri(
    const char *host,
    int         port,
    const char *token,
    const char *pin,
    char       *uri_out,
    size_t      uri_cap
) {
    if (!host || !*host || port <= 0 || port > 65535 || !token || !*token || !uri_out || uri_cap < 32) {
        return false;
    }
    int n = (pin && *pin)
        ? snprintf(uri_out, uri_cap, "rosie://%s:%d?t=%s&fp=%s", host, port, token, pin)
        : snprintf(uri_out, uri_cap, "rosie://%s:%d?t=%s", host, port, token);
    return n > 0 && (size_t)n < uri_cap;
}

bool rosie_remote_parse_pair_uri(
    const char *uri,
    char       *host_out,
    size_t      host_cap,
    int        *port_out,
    char       *token_out,
    size_t      token_cap,
    char       *pin_out,
    size_t      pin_cap
) {
    if (!uri) return false;
    /* Trim leading/trailing whitespace & optional surrounding quotes (common when copying from terminal!) */
    while (*uri == ' ' || *uri == '\t' || *uri == '\r' || *uri == '\n' || *uri == '"' || *uri == '\'') uri++;
    if (!rosie_str_starts_with(uri, "rosie://")) return false;

    char clean[512];
    rosie_strlcpy(clean, uri, sizeof(clean));
    size_t clen = strlen(clean);
    while (clen > 0 && (clean[clen - 1] == ' ' || clean[clen - 1] == '\t' ||
                        clean[clen - 1] == '\r' || clean[clen - 1] == '\n' ||
                        clean[clen - 1] == '"' || clean[clen - 1] == '\'')) {
        clean[--clen] = '\0';
    }

    const char *p = clean + 8;
    const char *q = strchr(p, '?');
    if (!q || q == p) return false;

    /* Extract host[:port] (supports bracketed IPv6 literals like [::1]:7878) */
    const char *colon = NULL;
    size_t hlen = 0;
    const char *hstart = p;
    if (*p == '[') {
        const char *rb = strchr(p + 1, ']');
        if (!rb || rb >= q) return false;
        hstart = p + 1;
        hlen   = (size_t)(rb - hstart);
        if (rb + 1 < q) {
            if (rb[1] != ':') return false;
            colon = rb + 1;
        }
    } else {
        for (const char *c = p; c < q; c++) {
            if (*c == ':') colon = c;
        }
        hlen = colon ? (size_t)(colon - p) : (size_t)(q - p);
    }
    if (hlen == 0 || hlen >= host_cap) return false;
    memcpy(host_out, hstart, hlen);
    host_out[hlen] = '\0';

    int port = ROSIE_DEFAULT_PORT;
    if (colon && colon + 1 < q) {
        char *endp = NULL;
        long pv = strtol(colon + 1, &endp, 10);
        if (endp != q || pv <= 0 || pv > 65535) return false;
        port = (int)pv;
    }
    if (port_out) *port_out = port;

    /* Extract query params t=<token> and fp=<cert_pin> */
    if (token_out && token_cap > 0) token_out[0] = '\0';
    if (pin_out && pin_cap > 0)     pin_out[0]   = '\0';

    bool saw_tok = false;
    bool saw_fp  = false;
    const char *cur = q + 1;
    while (*cur) {
        const char *amp = strchr(cur, '&');
        size_t kvlen = amp ? (size_t)(amp - cur) : strlen(cur);
        if (kvlen >= 2 && cur[0] == 't' && cur[1] == '=') {
            size_t vlen = kvlen - 2;
            if (vlen == 0u) return false;
            saw_tok = true;
            if (token_out && token_cap > 0) {
                if (vlen >= token_cap) return false;
                memcpy(token_out, cur + 2, vlen);
                token_out[vlen] = '\0';
            }
        } else if (kvlen >= 3 && cur[0] == 'f' && cur[1] == 'p' && cur[2] == '=') {
            size_t vlen = kvlen - 3;
            /* Reject empty, overlong (>64 hex), or non-hex fingerprints! */
            if (vlen == 0u || vlen > 64u || !remote_is_hex_str(cur + 3, vlen)) {
                return false;
            }
            saw_fp = true;
            if (pin_out && pin_cap > 0) {
                if (vlen >= pin_cap) return false;
                memcpy(pin_out, cur + 3, vlen);
                pin_out[vlen] = '\0';
            }
        }
        if (!amp) break;
        cur = amp + 1;
    }
    if (!saw_tok || host_out[0] == '\0') return false;
    if (!saw_fp && !remote_is_loopback_host(host_out)) return false;
    return true;
}

bool rosie_remote_probe(
    const RosieRemoteParams *params,
    int                      timeout_ms,
    RosieRemoteProbeResult  *out
) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!params || !params->host[0] || params->port <= 0) {
        rosie_strlcpy(out->error, "Remote host not configured", sizeof(out->error));
        return false;
    }
    if (!remote_validate_pin_for_connect(params->host, params->cert_pin, out->error, sizeof(out->error))) {
        return false;
    }
    if (!rosie_tls_available() || !rosie_net_init()) {
        rosie_strlcpy(out->error, "TLS 1.3 not available", sizeof(out->error));
        return false;
    }
    if (timeout_ms <= 0) timeout_ms = 2500;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;

    RosieTlsClientCtx *tctx = rosie_tls_client_ctx_create();
    if (!tctx) {
        rosie_strlcpy(out->error, "TLS context init failed", sizeof(out->error));
        return false;
    }

    RosieSocket fd = rosie_sock_connect(params->host, params->port, timeout_ms);
    if (fd == ROSIE_INVALID_SOCKET) {
        snprintf(out->error, sizeof(out->error), "Cannot reach %.80s:%d", params->host, params->port);
        rosie_tls_client_ctx_destroy(tctx);
        return false;
    }

    RosieTlsConn *conn = rosie_tls_connect_new(tctx, fd, params->host, params->cert_pin);
    if (!conn) {
        rosie_strlcpy(out->error, "TLS connection alloc failed", sizeof(out->error));
        rosie_tls_client_ctx_destroy(tctx);
        return false;
    }

    int rem_ms = (int)((deadline - rosie_time_monotonic_us()) / 1000);
    if (rem_ms < 200) rem_ms = 200;
    int hs = rosie_tls_handshake_blocking(conn, rem_ms);
    if (hs != ROSIE_TLS_OK) {
        rosie_strlcpy(out->error,
                      (hs == ROSIE_TLS_PIN_FAIL) ? "Cert pin mismatch (blocked)" : "TLS 1.3 handshake failed",
                      sizeof(out->error));
        rosie_tls_close(conn);
        rosie_tls_client_ctx_destroy(tctx);
        return false;
    }
    rosie_strlcpy(out->tls_version, rosie_tls_conn_version(conn), sizeof(out->tls_version));

    char peer_fp[65] = "";
    (void)rosie_tls_conn_peer_fingerprint(conn, peer_fp);

    RosieWsReader rx;
    rosie_ws_reader_init(&rx, false);
    rem_ms = (int)((deadline - rosie_time_monotonic_us()) / 1000);
    if (rem_ms < 200) rem_ms = 200;
    if (!rosie_ws_client_handshake(conn, params->host, params->port, "/v1", &rx, rem_ms)) {
        rosie_strlcpy(out->error, "WebSocket upgrade failed", sizeof(out->error));
        rosie_ws_reader_clear(&rx);
        rosie_tls_close(conn);
        rosie_tls_client_ctx_destroy(tctx);
        return false;
    }

    RosiePqSession pq;
    memset(&pq, 0, sizeof(pq));
    if (!remote_perform_pq_handshake(conn, &rx, &pq, remote_effective_pq_pin(params),
                                     peer_fp, deadline, NULL)) {
        rosie_strlcpy(out->error, "PQ-E2EE handshake failed", sizeof(out->error));
        rosie_ws_reader_clear(&rx);
        rosie_tls_close(conn);
        rosie_tls_client_ctx_destroy(tctx);
        return false;
    }

    VwpBuf frame, wrapped, dec;
    vwp_buf_init(&frame, 256);
    vwp_buf_init(&wrapped, 512);
    vwp_buf_init(&dec, 512);
    bool sent_auth = vwp_encode_auth(&frame, 1, params->token,
                                     params->device_name[0] ? params->device_name : "rosie-probe") &&
                     rosie_pq_session_wrap_frame(&pq, 1u, frame.data, frame.len, &wrapped) &&
                     rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wrapped.data, wrapped.len, 1500);
    int64_t ping_t0 = rosie_time_monotonic_us();
    bool sent_ping = sent_auth &&
                     vwp_encode_ping(&frame, 2, ping_t0) &&
                     rosie_pq_session_wrap_frame(&pq, 2u, frame.data, frame.len, &wrapped) &&
                     rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, wrapped.data, wrapped.len, 1500);
    if (frame.data && frame.len > 0u) rosie_secure_zero(frame.data, frame.len);
    vwp_buf_clear(&frame);
    vwp_buf_clear(&wrapped);

    bool got_hello = false, got_pong = false;
    while (sent_ping && (!got_hello || !got_pong) && rosie_time_monotonic_us() < deadline) {
        int wait_ms = (int)((deadline - rosie_time_monotonic_us()) / 1000);
        if (wait_ms <= 0) break;
        if (!rosie_tls_has_pending(conn) &&
            !rosie_sock_wait_io(rosie_tls_fd(conn), true, false, wait_ms > 50 ? 50 : wait_ms)) {
            continue;
        }
        RosieWsEvent ev = rosie_ws_poll_read(conn, &rx);
        if (ev == ROSIE_WS_MSG_NONE) continue;
        if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) break;
        if (ev != ROSIE_WS_MSG_BINARY) continue;

        if (!rosie_pq_session_unwrap_frame(&pq, rx.msg_buf, rx.msg_len, &dec)) {
            rosie_strlcpy(out->error, "Auth rejected (bad token or PQ key)", sizeof(out->error));
            break;
        }
        VwpHeader hdr;
        if (!vwp_decode_header(dec.data, dec.len, &hdr)) continue;
        const uint8_t *pl = dec.data + VWP_HDR_SIZE;
        size_t         pn = dec.len - VWP_HDR_SIZE;

        if (hdr.type == VWP_MSG_HELLO) {
            VwpHelloMsg hm;
            if (vwp_decode_hello(pl, pn, &hm)) {
                if (hm.status != VWP_AUTH_OK) {
                    rosie_strlcpy(out->error,
                                  (hm.status == VWP_AUTH_BAD_TOKEN) ? "Auth rejected (bad token)" : "Server rejected",
                                  sizeof(out->error));
                    break;
                }
                out->negotiated_codec = rosie_codec_negotiate(params->codec_pref, params->host, hm.caps);
                rosie_strlcpy(out->server_model, hm.model, sizeof(out->server_model));
                rosie_strlcpy(out->server_lang, hm.active_lang, sizeof(out->server_lang));
                got_hello = true;
            }
        } else if (hdr.type == VWP_MSG_PONG) {
            VwpPingPongMsg pm;
            if (vwp_decode_pong(pl, pn, &pm)) {
                int64_t dt_us = rosie_time_monotonic_us() - pm.client_us;
                if (dt_us >= 0) out->rtt_ms = (double)dt_us / 1000.0;
                got_pong = true;
            }
        }
    }

    if (got_hello) {
        out->ok = true;
    } else if (!out->error[0]) {
        rosie_strlcpy(out->error, "Timed out waiting for server", sizeof(out->error));
    }

    if (dec.data && dec.len > 0u) rosie_secure_zero(dec.data, dec.len);
    vwp_buf_clear(&dec);
    rosie_pq_session_clear(&pq);
    rosie_ws_reader_clear(&rx);
    rosie_tls_close(conn);
    rosie_tls_client_ctx_destroy(tctx);
    return out->ok;
}
