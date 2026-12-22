/* Pure C17 Persistent TLS 1.3 Binary WebSocket Thin Client. */
#include "volly_remote.h"
#include "volly_base.h"
#include "volly_codec.h"
#include "volly_tls.h"
#include "volly_ws.h"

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
#include <poll.h>
#include <pthread.h>
#endif

struct VollyRemoteClient {
    VollyRemoteParams    params;
    VollyRemoteCallbacks cbs;

    VollyTlsClientCtx   *tls_ctx;
    VollyTlsConn        *conn;
    VollyWsReader        ws_rx;

    VollyMutex           mu;       /* protects status, conn pointer, encoder, pcm_accum */
    VollyMutex           send_mu;  /* serializes outgoing WS frames */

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
    VollyAudioEncoder   *encoder;
    float                pcm_accum[VOLLY_NET_FRAME_SAMPLES];
    size_t               pcm_accum_len;

    atomic_bool          stop_flag;
#ifdef _WIN32
    HANDLE               thread;
#else
    pthread_t            thread;
#endif
    bool                 thread_started;
};

static bool remote_send_vwp(VollyRemoteClient *cli, const VwpBuf *buf) {
    if (!cli || !buf || buf->len == 0) return false;
    volly_mutex_lock(&cli->send_mu);
    volly_mutex_lock(&cli->mu);
    VollyTlsConn *c = cli->conn;
    volly_mutex_unlock(&cli->mu);
    bool ok = c && volly_ws_send_frame(c, VOLLY_WS_OP_BINARY, true, buf->data, buf->len, 3000);
    volly_mutex_unlock(&cli->send_mu);
    return ok;
}

static void drop_connection(VollyRemoteClient *cli, const char *reason) {
    volly_mutex_lock(&cli->send_mu);
    volly_mutex_lock(&cli->mu);
    VollyTlsConn *c = cli->conn;
    cli->conn          = NULL;
    bool was_connected = cli->connected || cli->authenticated;
    cli->connected     = false;
    cli->authenticated = false;
    cli->session_active = false;
    if (cli->encoder) {
        volly_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    cli->pcm_accum_len = 0;
    if (reason && *reason) volly_strlcpy(cli->last_error, reason, sizeof(cli->last_error));
    volly_mutex_unlock(&cli->mu);
    volly_mutex_unlock(&cli->send_mu);

    if (c) volly_tls_close(c);
    volly_ws_reader_clear(&cli->ws_rx);
    volly_ws_reader_init(&cli->ws_rx, false);

    if (was_connected && cli->cbs.on_state) {
        cli->cbs.on_state(false, NULL, 0.0, reason ? reason : "Disconnected", cli->cbs.userdata);
    }
}

static void dispatch_server_msg(VollyRemoteClient *cli, const uint8_t *msg, size_t len) {
    VwpHeader hdr;
    if (!vwp_decode_header(msg, len, &hdr)) return;
    const uint8_t *payload = msg + VWP_HDR_SIZE;
    size_t         plen    = len - VWP_HDR_SIZE;

    switch ((VwpMsgType)hdr.type) {
        case VWP_MSG_HELLO: {
            VwpHelloMsg hm;
            if (!vwp_decode_hello(payload, plen, &hm)) break;
            if (hm.status != VWP_AUTH_OK) {
                const char *err = (hm.status == VWP_AUTH_BAD_TOKEN) ? "Authentication failed (bad token)"
                                  : "Server rejected connection";
                drop_connection(cli, err);
                if (cli->cbs.on_state) {
                    cli->cbs.on_state(false, &hm, 0.0, err, cli->cbs.userdata);
                }
                break;
            }
            VwpCodecId negotiated = volly_codec_negotiate(cli->params.codec_pref, cli->params.host, hm.caps);
            volly_mutex_lock(&cli->mu);
            cli->hello            = hm;
            cli->authenticated    = true;
            cli->negotiated_codec = negotiated;
            cli->last_error[0]    = '\0';
            double rtt            = cli->rtt_ms;
            volly_mutex_unlock(&cli->mu);

            if (cli->cbs.on_state) {
                cli->cbs.on_state(true, &hm, rtt, NULL, cli->cbs.userdata);
            }
            break;
        }

        case VWP_MSG_PONG: {
            VwpPingPongMsg pm;
            if (vwp_decode_pong(payload, plen, &pm)) {
                int64_t dt_us = volly_time_monotonic_us() - pm.client_us;
                if (dt_us >= 0 && dt_us < 60000000) {
                    volly_mutex_lock(&cli->mu);
                    cli->rtt_ms = (double)dt_us / 1000.0;
                    volly_mutex_unlock(&cli->mu);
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
            char *txt = volly_strndup((const char *)payload, plen);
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
                volly_mutex_lock(&cli->mu);
                volly_strlcpy(cli->hello.active_lang, lm.lang, sizeof(cli->hello.active_lang));
                volly_mutex_unlock(&cli->mu);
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

        case VWP_MSG_ERROR: {
            VwpErrorMsg em;
            if (vwp_decode_error(payload, plen, &em)) {
                volly_mutex_lock(&cli->mu);
                volly_strlcpy(cli->last_error, em.message, sizeof(cli->last_error));
                volly_mutex_unlock(&cli->mu);
                if (cli->cbs.on_error) cli->cbs.on_error(em.code, em.message, cli->cbs.userdata);
            }
            break;
        }

        default:
            break;
    }
}

static bool connect_once(VollyRemoteClient *cli) {
    if (!cli->params.host[0] || cli->params.port <= 0) {
        volly_mutex_lock(&cli->mu);
        volly_strlcpy(cli->last_error, "Remote host not configured", sizeof(cli->last_error));
        volly_mutex_unlock(&cli->mu);
        return false;
    }

    VollySocket fd = volly_sock_connect(cli->params.host, cli->params.port, 4000);
    if (fd == VOLLY_INVALID_SOCKET) {
        volly_mutex_lock(&cli->mu);
        snprintf(cli->last_error, sizeof(cli->last_error), "Cannot reach %.96s:%d",
                 cli->params.host, cli->params.port);
        volly_mutex_unlock(&cli->mu);
        return false;
    }

    VollyTlsConn *conn = volly_tls_connect_new(cli->tls_ctx, fd, cli->params.host,
                                               cli->params.cert_pin);
    if (!conn) return false;

    int hs = volly_tls_handshake_blocking(conn, 5000);
    if (hs != VOLLY_TLS_OK) {
        const char *err = (hs == VOLLY_TLS_PIN_FAIL)
                              ? "Certificate fingerprint mismatch (blocked)"
                              : "TLS 1.3 handshake failed";
        volly_mutex_lock(&cli->mu);
        volly_strlcpy(cli->last_error, err, sizeof(cli->last_error));
        volly_mutex_unlock(&cli->mu);
        volly_tls_close(conn);
        if (cli->cbs.on_state) cli->cbs.on_state(false, NULL, 0.0, err, cli->cbs.userdata);
        return false;
    }

    volly_ws_reader_clear(&cli->ws_rx);
    volly_ws_reader_init(&cli->ws_rx, false);
    if (!volly_ws_client_handshake(conn, cli->params.host, cli->params.port, "/v1", &cli->ws_rx, 4000)) {
        volly_mutex_lock(&cli->mu);
        volly_strlcpy(cli->last_error, "WebSocket upgrade failed", sizeof(cli->last_error));
        volly_mutex_unlock(&cli->mu);
        volly_tls_close(conn);
        return false;
    }

    volly_mutex_lock(&cli->mu);
    cli->conn      = conn;
    cli->connected = true;
    volly_strlcpy(cli->tls_version, volly_tls_conn_version(conn), sizeof(cli->tls_version));
    uint32_t auth_seq = ++cli->next_seq;
    volly_mutex_unlock(&cli->mu);

    VwpBuf auth_frame;
    vwp_buf_init(&auth_frame, 256);
    bool sent = vwp_encode_auth(&auth_frame, auth_seq, cli->params.token,
                                cli->params.device_name[0] ? cli->params.device_name : "volly-client") &&
                remote_send_vwp(cli, &auth_frame);
    vwp_buf_clear(&auth_frame);
    if (!sent) {
        drop_connection(cli, "Failed to send AUTH");
        return false;
    }

    /* Send immediate PING right behind AUTH so RTT is populated within milliseconds */
    (void)volly_remote_ping(cli);
    return true;
}

static void remote_loop_main(VollyRemoteClient *cli) {
    if (!cli) return;
    int backoff_ms = 500;
    int64_t last_ping_us = 0;

    while (!atomic_load(&cli->stop_flag)) {
        if (!cli->conn) {
            if (connect_once(cli)) {
                backoff_ms   = 500;
                last_ping_us = volly_time_monotonic_us();
            } else {
                for (int waited = 0; waited < backoff_ms && !atomic_load(&cli->stop_flag); waited += 50) {
                    volly_sleep_ms(50);
                }
                if (backoff_ms < 5000) backoff_ms *= 2;
                continue;
            }
        }

        /* Keepalive ping every 10 seconds */
        int64_t now_us = volly_time_monotonic_us();
        if (cli->authenticated && (now_us - last_ping_us) >= 10000000) {
            last_ping_us = now_us;
            (void)volly_remote_ping(cli);
        }

        VollyTlsConn *c = cli->conn;
        if (!c) continue;

        bool ready = volly_tls_has_pending(c) || volly_sock_wait_io(volly_tls_fd(c), true, false, 40);
        if (!ready) continue;

        for (int iter = 0; iter < 32; iter++) {
            if (!cli->conn) break;
            VollyWsEvent ev = volly_ws_poll_read(cli->conn, &cli->ws_rx);
            if (ev == VOLLY_WS_MSG_NONE) break;
            if (ev == VOLLY_WS_MSG_PING) {
                volly_mutex_lock(&cli->send_mu);
                if (cli->conn) {
                    (void)volly_ws_send_frame(cli->conn, VOLLY_WS_OP_PONG, true,
                                              cli->ws_rx.ctrl_buf, cli->ws_rx.ctrl_len, 1000);
                }
                volly_mutex_unlock(&cli->send_mu);
                continue;
            }
            if (ev == VOLLY_WS_MSG_PONG) continue;
            if (ev == VOLLY_WS_MSG_CLOSE || ev == VOLLY_WS_MSG_ERR) {
                drop_connection(cli, "Connection closed");
                break;
            }
            if (ev == VOLLY_WS_MSG_BINARY) {
                dispatch_server_msg(cli, cli->ws_rx.msg_buf, cli->ws_rx.msg_len);
            }
        }
    }

    drop_connection(cli, "Client stopped");
}

#ifdef _WIN32
static DWORD WINAPI remote_win_thread(LPVOID p) {
    remote_loop_main((VollyRemoteClient *)p);
    return 0;
}
#else
static void *remote_posix_thread(void *p) {
    remote_loop_main((VollyRemoteClient *)p);
    return NULL;
}
#endif

/* ---------- Public Client API ---------- */

VollyRemoteClient *volly_remote_create(
    const VollyRemoteParams    *params,
    const VollyRemoteCallbacks *callbacks
) {
    if (!params || !volly_tls_available() || !volly_net_init()) return NULL;
    VollyTlsClientCtx *tctx = volly_tls_client_ctx_create();
    if (!tctx) return NULL;

    VollyRemoteClient *cli = (VollyRemoteClient *)calloc(1, sizeof(VollyRemoteClient));
    if (!cli) {
        volly_tls_client_ctx_destroy(tctx);
        return NULL;
    }
    cli->params  = *params;
    if (callbacks) cli->cbs = *callbacks;
    cli->tls_ctx = tctx;
    cli->negotiated_codec = VWP_CODEC_PCM16;
    volly_mutex_init(&cli->mu);
    volly_mutex_init(&cli->send_mu);
    volly_ws_reader_init(&cli->ws_rx, false);
    atomic_store(&cli->stop_flag, false);

#ifdef _WIN32
    cli->thread = CreateThread(NULL, 0, remote_win_thread, cli, 0, NULL);
    cli->thread_started = (cli->thread != NULL);
#else
    cli->thread_started = (pthread_create(&cli->thread, NULL, remote_posix_thread, cli) == 0);
#endif
    if (!cli->thread_started) {
        volly_remote_destroy(cli);
        return NULL;
    }
    return cli;
}

void volly_remote_destroy(VollyRemoteClient *cli) {
    if (!cli) return;
    atomic_store(&cli->stop_flag, true);
    if (cli->thread_started) {
#ifdef _WIN32
        WaitForSingleObject(cli->thread, INFINITE);
        CloseHandle(cli->thread);
#else
        pthread_join(cli->thread, NULL);
#endif
    }
    drop_connection(cli, NULL);
    volly_ws_reader_clear(&cli->ws_rx);
    volly_tls_client_ctx_destroy(cli->tls_ctx);
    volly_mutex_destroy(&cli->send_mu);
    volly_mutex_destroy(&cli->mu);
    free(cli);
}

bool volly_remote_wait_ready(VollyRemoteClient *cli, int timeout_ms) {
    if (!cli) return false;
    int64_t deadline = volly_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    while (volly_time_monotonic_us() < deadline) {
        volly_mutex_lock(&cli->mu);
        bool ok = cli->authenticated;
        volly_mutex_unlock(&cli->mu);
        if (ok) return true;
        volly_sleep_ms(10);
    }
    return false;
}

uint32_t volly_remote_start_session(VollyRemoteClient *cli, const VollyRemoteSessionOpts *opts) {
    if (!cli || !opts) return 0;
    volly_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        volly_mutex_unlock(&cli->mu);
        return 0;
    }
    VwpCodecId cid = cli->negotiated_codec;
    if (cli->encoder) {
        volly_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    cli->encoder = volly_audio_enc_create(cid, VOLLY_NET_SAMPLE_RATE);
    if (!cli->encoder) {
        cid = VWP_CODEC_PCM16;
        cli->encoder = volly_audio_enc_create(cid, VOLLY_NET_SAMPLE_RATE);
    }
    if (!cli->encoder) {
        volly_mutex_unlock(&cli->mu);
        return 0;
    }
    uint32_t seq        = ++cli->next_seq;
    cli->active_seq     = seq;
    cli->session_active = true;
    cli->pcm_accum_len  = 0;
    volly_mutex_unlock(&cli->mu);

    VwpStartMsg sm;
    memset(&sm, 0, sizeof(sm));
    sm.codec            = (uint8_t)cid;
    sm.cleanup_mode     = (uint8_t)opts->cleanup_mode;
    sm.preview_enabled  = opts->preview_enabled ? 1u : 0u;
    sm.commands_enabled = opts->commands_enabled ? 1u : 0u;
    sm.sample_rate      = VOLLY_NET_SAMPLE_RATE;
    volly_strlcpy(sm.lang, (opts->lang && *opts->lang) ? opts->lang : "en", sizeof(sm.lang));
    volly_strlcpy(sm.app_profile, (opts->app_profile && *opts->app_profile) ? opts->app_profile : "prose",
                  sizeof(sm.app_profile));
    sm.edit_selection   = (char *)opts->edit_selection; /* borrowed during encode */

    uint16_t flags = 0;
    if (opts->edit_selection && *opts->edit_selection) flags |= VWP_FLAG_EDIT;
    if (opts->submit_armed)   flags |= VWP_FLAG_SUBMIT_ARMED;
    if (opts->trailing_space) flags |= VWP_FLAG_TRAILING_SPACE;
    if (opts->trailing_send)  flags |= VWP_FLAG_TRAILING_SEND;

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool ok = vwp_encode_start(&buf, seq, flags, &sm) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok ? seq : 0;
}

static bool send_one_audio_frame(VollyRemoteClient *cli, const float *pcm_320, size_t n_samples) {
    uint8_t enc_buf[VOLLY_NET_MAX_PACKET_BYTES];
    volly_mutex_lock(&cli->mu);
    if (!cli->session_active || !cli->encoder) {
        volly_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq = cli->active_seq;
    int elen = volly_audio_enc_frame(cli->encoder, pcm_320, n_samples, enc_buf, sizeof(enc_buf));
    volly_mutex_unlock(&cli->mu);
    if (elen <= 0) return false;

    VwpBuf frame;
    vwp_buf_init(&frame, (size_t)elen + 16);
    bool ok = vwp_encode_audio(&frame, seq, enc_buf, (size_t)elen) && remote_send_vwp(cli, &frame);
    vwp_buf_clear(&frame);
    return ok;
}

bool volly_remote_feed_pcm(VollyRemoteClient *cli, const float *pcm_16k, size_t n_samples) {
    if (!cli || !pcm_16k || n_samples == 0) return false;
    size_t pos = 0;
    while (pos < n_samples) {
        float frame[VOLLY_NET_FRAME_SAMPLES];
        bool ready = false;

        volly_mutex_lock(&cli->mu);
        if (!cli->session_active || !cli->encoder) {
            volly_mutex_unlock(&cli->mu);
            return false;
        }
        size_t need = VOLLY_NET_FRAME_SAMPLES - cli->pcm_accum_len;
        size_t take = (n_samples - pos < need) ? (n_samples - pos) : need;
        memcpy(cli->pcm_accum + cli->pcm_accum_len, pcm_16k + pos, take * sizeof(float));
        cli->pcm_accum_len += take;
        pos += take;
        if (cli->pcm_accum_len == VOLLY_NET_FRAME_SAMPLES) {
            memcpy(frame, cli->pcm_accum, sizeof(frame));
            cli->pcm_accum_len = 0;
            ready = true;
        }
        volly_mutex_unlock(&cli->mu);

        if (ready && !send_one_audio_frame(cli, frame, VOLLY_NET_FRAME_SAMPLES)) {
            return false;
        }
    }
    return true;
}

bool volly_remote_stop_session(VollyRemoteClient *cli, bool submit_armed, bool is_paused) {
    if (!cli) return false;

    /* Flush any partial tail frame (< 20 ms) zero-padded to 320 samples (required for Opus) */
    float tail[VOLLY_NET_FRAME_SAMPLES];
    bool has_tail = false;
    uint32_t seq = 0;

    volly_mutex_lock(&cli->mu);
    if (!cli->session_active) {
        volly_mutex_unlock(&cli->mu);
        return false;
    }
    seq = cli->active_seq;
    if (cli->pcm_accum_len > 0) {
        memset(tail, 0, sizeof(tail));
        memcpy(tail, cli->pcm_accum, cli->pcm_accum_len * sizeof(float));
        cli->pcm_accum_len = 0;
        has_tail = true;
    }
    volly_mutex_unlock(&cli->mu);

    if (has_tail) (void)send_one_audio_frame(cli, tail, VOLLY_NET_FRAME_SAMPLES);

    volly_mutex_lock(&cli->mu);
    cli->session_active = false;
    if (cli->encoder) {
        volly_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    volly_mutex_unlock(&cli->mu);

    uint16_t flags = 0;
    if (submit_armed) flags |= VWP_FLAG_SUBMIT_ARMED;
    if (is_paused)    flags |= VWP_FLAG_PAUSED;

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_simple(&buf, VWP_MSG_STOP, flags, seq) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool volly_remote_cancel_session(VollyRemoteClient *cli) {
    if (!cli) return false;
    volly_mutex_lock(&cli->mu);
    uint32_t seq = cli->active_seq;
    cli->session_active = false;
    cli->pcm_accum_len  = 0;
    if (cli->encoder) {
        volly_audio_enc_destroy(cli->encoder);
        cli->encoder = NULL;
    }
    volly_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_simple(&buf, VWP_MSG_CANCEL, 0, seq) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool volly_remote_lang_op(VollyRemoteClient *cli, VwpLangOp op, const char *lang) {
    if (!cli) return false;
    volly_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    volly_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 64);
    bool ok = vwp_encode_lang(&buf, seq, op, lang ? lang : "") && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool volly_remote_request_history(VollyRemoteClient *cli, int64_t since_ts, uint16_t limit) {
    if (!cli) return false;
    volly_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    volly_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_hist_req(&buf, seq, since_ts, limit) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

bool volly_remote_ping(VollyRemoteClient *cli) {
    if (!cli) return false;
    volly_mutex_lock(&cli->mu);
    uint32_t seq = ++cli->next_seq;
    volly_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 32);
    bool ok = vwp_encode_ping(&buf, seq, volly_time_monotonic_us()) && remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
    return ok;
}

void volly_remote_get_status(const VollyRemoteClient *cli, VollyRemoteStatus *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!cli) return;
    VollyRemoteClient *m = (VollyRemoteClient *)cli;
    volly_mutex_lock(&m->mu);
    out->connected        = cli->connected;
    out->authenticated    = cli->authenticated;
    out->rtt_ms           = cli->rtt_ms;
    out->negotiated_codec = cli->negotiated_codec;
    volly_strlcpy(out->tls_version, cli->tls_version, sizeof(out->tls_version));
    volly_strlcpy(out->server_model, cli->hello.model, sizeof(out->server_model));
    volly_strlcpy(out->server_lang, cli->hello.active_lang, sizeof(out->server_lang));
    volly_strlcpy(out->last_error, cli->last_error, sizeof(out->last_error));
    volly_mutex_unlock(&m->mu);
}

bool volly_remote_build_pair_uri(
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
        ? snprintf(uri_out, uri_cap, "volly://%s:%d?t=%s&fp=%s", host, port, token, pin)
        : snprintf(uri_out, uri_cap, "volly://%s:%d?t=%s", host, port, token);
    return n > 0 && (size_t)n < uri_cap;
}

bool volly_remote_parse_pair_uri(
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
    if (!volly_str_starts_with(uri, "volly://")) return false;

    char clean[512];
    volly_strlcpy(clean, uri, sizeof(clean));
    size_t clen = strlen(clean);
    while (clen > 0 && (clean[clen - 1] == ' ' || clean[clen - 1] == '\t' ||
                        clean[clen - 1] == '\r' || clean[clen - 1] == '\n' ||
                        clean[clen - 1] == '"' || clean[clen - 1] == '\'')) {
        clean[--clen] = '\0';
    }

    const char *p = clean + 8;
    const char *q = strchr(p, '?');
    if (!q || q == p) return false;

    /* Extract host[:port] */
    const char *colon = NULL;
    for (const char *c = p; c < q; c++) {
        if (*c == ':') colon = c;
    }
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(q - p);
    if (hlen == 0 || hlen >= host_cap) return false;
    memcpy(host_out, p, hlen);
    host_out[hlen] = '\0';

    int port = 7878;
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

    const char *cur = q + 1;
    while (*cur) {
        const char *amp = strchr(cur, '&');
        size_t kvlen = amp ? (size_t)(amp - cur) : strlen(cur);
        if (kvlen > 2 && cur[0] == 't' && cur[1] == '=' && token_out && token_cap > 0) {
            size_t vlen = kvlen - 2;
            if (vlen >= token_cap) vlen = token_cap - 1;
            memcpy(token_out, cur + 2, vlen);
            token_out[vlen] = '\0';
        } else if (kvlen > 3 && cur[0] == 'f' && cur[1] == 'p' && cur[2] == '=' && pin_out && pin_cap > 0) {
            size_t vlen = kvlen - 3;
            if (vlen >= pin_cap) vlen = pin_cap - 1;
            memcpy(pin_out, cur + 3, vlen);
            pin_out[vlen] = '\0';
        }
        if (!amp) break;
        cur = amp + 1;
    }
    return host_out[0] != '\0' && (!token_out || token_out[0] != '\0');
}

bool volly_remote_probe(
    const VollyRemoteParams *params,
    int                      timeout_ms,
    VollyRemoteProbeResult  *out
) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!params || !params->host[0] || params->port <= 0) {
        volly_strlcpy(out->error, "Remote host not configured", sizeof(out->error));
        return false;
    }
    if (!volly_tls_available() || !volly_net_init()) {
        volly_strlcpy(out->error, "TLS 1.3 not available", sizeof(out->error));
        return false;
    }
    if (timeout_ms <= 0) timeout_ms = 2500;
    int64_t deadline = volly_time_monotonic_us() + (int64_t)timeout_ms * 1000;

    VollyTlsClientCtx *tctx = volly_tls_client_ctx_create();
    if (!tctx) {
        volly_strlcpy(out->error, "TLS context init failed", sizeof(out->error));
        return false;
    }

    VollySocket fd = volly_sock_connect(params->host, params->port, timeout_ms);
    if (fd == VOLLY_INVALID_SOCKET) {
        snprintf(out->error, sizeof(out->error), "Cannot reach %.80s:%d", params->host, params->port);
        volly_tls_client_ctx_destroy(tctx);
        return false;
    }

    VollyTlsConn *conn = volly_tls_connect_new(tctx, fd, params->host, params->cert_pin);
    if (!conn) {
        volly_strlcpy(out->error, "TLS connection alloc failed", sizeof(out->error));
        volly_tls_client_ctx_destroy(tctx);
        return false;
    }

    int rem_ms = (int)((deadline - volly_time_monotonic_us()) / 1000);
    if (rem_ms < 200) rem_ms = 200;
    int hs = volly_tls_handshake_blocking(conn, rem_ms);
    if (hs != VOLLY_TLS_OK) {
        volly_strlcpy(out->error,
                      (hs == VOLLY_TLS_PIN_FAIL) ? "Cert pin mismatch (blocked)" : "TLS 1.3 handshake failed",
                      sizeof(out->error));
        volly_tls_close(conn);
        volly_tls_client_ctx_destroy(tctx);
        return false;
    }
    volly_strlcpy(out->tls_version, volly_tls_conn_version(conn), sizeof(out->tls_version));

    VollyWsReader rx;
    volly_ws_reader_init(&rx, false);
    rem_ms = (int)((deadline - volly_time_monotonic_us()) / 1000);
    if (rem_ms < 200) rem_ms = 200;
    if (!volly_ws_client_handshake(conn, params->host, params->port, "/v1", &rx, rem_ms)) {
        volly_strlcpy(out->error, "WebSocket upgrade failed", sizeof(out->error));
        volly_ws_reader_clear(&rx);
        volly_tls_close(conn);
        volly_tls_client_ctx_destroy(tctx);
        return false;
    }

    VwpBuf frame;
    vwp_buf_init(&frame, 256);
    bool sent_auth = vwp_encode_auth(&frame, 1, params->token,
                                     params->device_name[0] ? params->device_name : "volly-probe") &&
                     volly_ws_send_frame(conn, VOLLY_WS_OP_BINARY, true, frame.data, frame.len, 1500);
    int64_t ping_t0 = volly_time_monotonic_us();
    bool sent_ping = sent_auth &&
                     vwp_encode_ping(&frame, 2, ping_t0) &&
                     volly_ws_send_frame(conn, VOLLY_WS_OP_BINARY, true, frame.data, frame.len, 1500);
    vwp_buf_clear(&frame);

    bool got_hello = false, got_pong = false;
    while (sent_ping && (!got_hello || !got_pong) && volly_time_monotonic_us() < deadline) {
        int wait_ms = (int)((deadline - volly_time_monotonic_us()) / 1000);
        if (wait_ms <= 0) break;
        if (!volly_tls_has_pending(conn) &&
            !volly_sock_wait_io(volly_tls_fd(conn), true, false, wait_ms > 50 ? 50 : wait_ms)) {
            continue;
        }
        VollyWsEvent ev = volly_ws_poll_read(conn, &rx);
        if (ev == VOLLY_WS_MSG_NONE) continue;
        if (ev == VOLLY_WS_MSG_CLOSE || ev == VOLLY_WS_MSG_ERR) break;
        if (ev != VOLLY_WS_MSG_BINARY) continue;

        VwpHeader hdr;
        if (!vwp_decode_header(rx.msg_buf, rx.msg_len, &hdr)) continue;
        const uint8_t *pl = rx.msg_buf + VWP_HDR_SIZE;
        size_t         pn = rx.msg_len - VWP_HDR_SIZE;

        if (hdr.type == VWP_MSG_HELLO) {
            VwpHelloMsg hm;
            if (vwp_decode_hello(pl, pn, &hm)) {
                if (hm.status != VWP_AUTH_OK) {
                    volly_strlcpy(out->error,
                                  (hm.status == VWP_AUTH_BAD_TOKEN) ? "Auth rejected (bad token)" : "Server rejected",
                                  sizeof(out->error));
                    break;
                }
                out->negotiated_codec = volly_codec_negotiate(params->codec_pref, params->host, hm.caps);
                volly_strlcpy(out->server_model, hm.model, sizeof(out->server_model));
                volly_strlcpy(out->server_lang, hm.active_lang, sizeof(out->server_lang));
                got_hello = true;
            }
        } else if (hdr.type == VWP_MSG_PONG) {
            VwpPingPongMsg pm;
            if (vwp_decode_pong(pl, pn, &pm)) {
                int64_t dt_us = volly_time_monotonic_us() - pm.client_us;
                if (dt_us >= 0) out->rtt_ms = (double)dt_us / 1000.0;
                got_pong = true;
            }
        }
    }

    if (got_hello) {
        out->ok = true;
    } else if (!out->error[0]) {
        volly_strlcpy(out->error, "Timed out waiting for server", sizeof(out->error));
    }

    volly_ws_reader_clear(&rx);
    volly_tls_close(conn);
    volly_tls_client_ctx_destroy(tctx);
    return out->ok;
}
