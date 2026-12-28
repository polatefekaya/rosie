/* Pure C17 Persistent TLS 1.3 Binary WebSocket Thin Client. */
#include "rosie_remote.h"
#include "rosie_base.h"
#include "rosie_codec.h"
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
#include <poll.h>
#include <pthread.h>
#endif

struct RosieRemoteClient {
    RosieRemoteParams    params;
    RosieRemoteCallbacks cbs;

    RosieTlsClientCtx   *tls_ctx;
    RosieTlsConn        *conn;
    RosieWsReader        ws_rx;

    RosieMutex           mu;       /* protects status, conn pointer, encoder, pcm_accum */
    RosieMutex           send_mu;  /* serializes outgoing WS frames */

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

    /* Milestone 16: Synchronous RPC slots (LLM + TTS) matched by req_id */
    uint32_t             next_rpc_id;
    uint32_t             llm_wait_id;
    bool                 llm_done;
    bool                 llm_ok;
    char                *llm_text;

    uint32_t             tts_wait_id;
    bool                 tts_done;
    bool                 tts_ok;
    uint32_t             tts_sr;
    uint8_t             *tts_bytes;
    uint32_t             tts_len;

    uint32_t             chat_wait_id;
    bool                 chat_done;
    bool                 chat_ok;
    RosieChatReply       chat_reply;

    atomic_bool          stop_flag;
#ifdef _WIN32
    HANDLE               thread;
#else
    pthread_t            thread;
#endif
    bool                 thread_started;
};

static bool remote_send_vwp(RosieRemoteClient *cli, const VwpBuf *buf) {
    if (!cli || !buf || buf->len == 0) return false;
    rosie_mutex_lock(&cli->send_mu);
    rosie_mutex_lock(&cli->mu);
    RosieTlsConn *c = cli->conn;
    rosie_mutex_unlock(&cli->mu);
    bool ok = c && rosie_ws_send_frame(c, ROSIE_WS_OP_BINARY, true, buf->data, buf->len, 3000);
    rosie_mutex_unlock(&cli->send_mu);
    return ok;
}

static void drop_connection(RosieRemoteClient *cli, const char *reason) {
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
    if (cli->llm_wait_id)  { cli->llm_ok  = false; cli->llm_done  = true; }
    if (cli->tts_wait_id)  { cli->tts_ok  = false; cli->tts_done  = true; }
    if (cli->chat_wait_id) { cli->chat_ok = false; cli->chat_done = true; }
    if (reason && *reason) rosie_strlcpy(cli->last_error, reason, sizeof(cli->last_error));
    rosie_mutex_unlock(&cli->mu);
    rosie_mutex_unlock(&cli->send_mu);

    if (c) rosie_tls_close(c);
    rosie_ws_reader_clear(&cli->ws_rx);
    rosie_ws_reader_init(&cli->ws_rx, false);

    if (was_connected && cli->cbs.on_state) {
        cli->cbs.on_state(false, NULL, 0.0, reason ? reason : "Disconnected", cli->cbs.userdata);
    }
}

static void dispatch_server_msg(RosieRemoteClient *cli, const uint8_t *msg, size_t len) {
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
                rosie_mutex_lock(&cli->mu);
                if (cli->llm_wait_id != 0u && lr.req_id == cli->llm_wait_id) {
                    free(cli->llm_text);
                    cli->llm_text = lr.text;
                    lr.text       = NULL;
                    cli->llm_ok   = lr.ok;
                    cli->llm_done = true;
                }
                rosie_mutex_unlock(&cli->mu);
                vwp_llm_resp_clear(&lr);
            }
            break;
        }

        case VWP_MSG_TTS_AUDIO: {
            VwpTtsAudioMsg ta;
            if (vwp_decode_tts_audio(payload, plen, &ta)) {
                rosie_mutex_lock(&cli->mu);
                if (cli->tts_wait_id != 0u && ta.req_id == cli->tts_wait_id) {
                    free(cli->tts_bytes);
                    cli->tts_bytes = ta.audio_bytes;
                    cli->tts_len   = ta.audio_len;
                    cli->tts_sr    = ta.sample_rate;
                    ta.audio_bytes = NULL;
                    ta.audio_len   = 0;
                    cli->tts_ok    = ta.ok;
                    cli->tts_done  = true;
                }
                rosie_mutex_unlock(&cli->mu);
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
                rosie_mutex_lock(&cli->mu);
                if (cli->chat_wait_id != 0u && cr.req_id == cli->chat_wait_id) {
                    memset(&cli->chat_reply, 0, sizeof(cli->chat_reply));
                    if (cr.say) rosie_strlcpy(cli->chat_reply.say, cr.say, sizeof(cli->chat_reply.say));
                    rosie_strlcpy(cli->chat_reply.task, cr.task, sizeof(cli->chat_reply.task));
                    rosie_strlcpy(cli->chat_reply.steer, cr.steer, sizeof(cli->chat_reply.steer));
                    cli->chat_reply.end_chat    = cr.end_chat;
                    cli->chat_reply.look_cursor = cr.look_cursor;
                    cli->chat_ok   = cr.ok;
                    cli->chat_done = true;
                }
                rosie_mutex_unlock(&cli->mu);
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

static bool connect_once(RosieRemoteClient *cli) {
    if (!cli || !cli->params.host[0] || cli->params.port <= 0) {
        if (cli) {
            rosie_mutex_lock(&cli->mu);
            rosie_strlcpy(cli->last_error, "Remote host not configured", sizeof(cli->last_error));
            rosie_mutex_unlock(&cli->mu);
        }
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

    rosie_ws_reader_clear(&cli->ws_rx);
    rosie_ws_reader_init(&cli->ws_rx, false);
    if (!rosie_ws_client_handshake(conn, cli->params.host, cli->params.port, "/v1", &cli->ws_rx, 4000)) {
        rosie_mutex_lock(&cli->mu);
        rosie_strlcpy(cli->last_error, "WebSocket upgrade failed", sizeof(cli->last_error));
        rosie_mutex_unlock(&cli->mu);
        rosie_tls_close(conn);
        return false;
    }

    rosie_mutex_lock(&cli->mu);
    cli->conn      = conn;
    cli->connected = true;
    rosie_strlcpy(cli->tls_version, rosie_tls_conn_version(conn), sizeof(cli->tls_version));
    uint32_t auth_seq = ++cli->next_seq;
    rosie_mutex_unlock(&cli->mu);

    VwpBuf auth_frame;
    vwp_buf_init(&auth_frame, 256);
    bool sent = vwp_encode_auth(&auth_frame, auth_seq, cli->params.token,
                                cli->params.device_name[0] ? cli->params.device_name : "rosie-client") &&
                remote_send_vwp(cli, &auth_frame);
    vwp_buf_clear(&auth_frame);
    if (!sent) {
        drop_connection(cli, "Failed to send AUTH");
        return false;
    }

    /* Send immediate PING right behind AUTH so RTT is populated within milliseconds */
    (void)rosie_remote_ping(cli);
    return true;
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

        RosieTlsConn *c = cli->conn;
        if (!c) continue;

        bool ready = rosie_tls_has_pending(c) || rosie_sock_wait_io(rosie_tls_fd(c), true, false, 40);
        if (!ready) continue;

        for (int iter = 0; iter < 32; iter++) {
            if (!cli->conn) break;
            RosieWsEvent ev = rosie_ws_poll_read(cli->conn, &cli->ws_rx);
            if (ev == ROSIE_WS_MSG_NONE) break;
            if (ev == ROSIE_WS_MSG_PING) {
                rosie_mutex_lock(&cli->send_mu);
                if (cli->conn) {
                    (void)rosie_ws_send_frame(cli->conn, ROSIE_WS_OP_PONG, true,
                                              cli->ws_rx.ctrl_buf, cli->ws_rx.ctrl_len, 1000);
                }
                rosie_mutex_unlock(&cli->send_mu);
                continue;
            }
            if (ev == ROSIE_WS_MSG_PONG) continue;
            if (ev == ROSIE_WS_MSG_CLOSE || ev == ROSIE_WS_MSG_ERR) {
                drop_connection(cli, "Connection closed");
                break;
            }
            if (ev == ROSIE_WS_MSG_BINARY) {
                dispatch_server_msg(cli, cli->ws_rx.msg_buf, cli->ws_rx.msg_len);
            }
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
    cli->params  = *params;
    if (callbacks) cli->cbs = *callbacks;
    cli->tls_ctx = tctx;
    cli->negotiated_codec = VWP_CODEC_PCM16;
    rosie_mutex_init(&cli->mu);
    rosie_mutex_init(&cli->send_mu);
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

void rosie_remote_destroy(RosieRemoteClient *cli) {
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
    free(cli->llm_text);
    free(cli->tts_bytes);
    rosie_ws_reader_clear(&cli->ws_rx);
    rosie_tls_client_ctx_destroy(cli->tls_ctx);
    rosie_mutex_destroy(&cli->send_mu);
    rosie_mutex_destroy(&cli->mu);
    rosie_secure_zero(cli->params.token, sizeof(cli->params.token));
    free(cli);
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
    if (timeout_ms <= 0) timeout_ms = 30000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq    = ++cli->next_seq;
    uint32_t req_id = ++cli->next_rpc_id;
    if (req_id == 0u) req_id = ++cli->next_rpc_id;
    free(cli->llm_text);
    cli->llm_text    = NULL;
    cli->llm_wait_id = req_id;
    cli->llm_done    = false;
    cli->llm_ok      = false;
    rosie_mutex_unlock(&cli->mu);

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
        rosie_mutex_lock(&cli->mu);
        cli->llm_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    bool got = false, ok = false;
    while (rosie_time_monotonic_us() < deadline && !atomic_load(&cli->stop_flag)) {
        rosie_mutex_lock(&cli->mu);
        if (cli->llm_done) {
            got = true;
            ok  = cli->llm_ok;
            if (ok && cli->llm_text) rosie_strlcpy(out, cli->llm_text, out_cap);
            free(cli->llm_text);
            cli->llm_text    = NULL;
            cli->llm_wait_id = 0u;
            rosie_mutex_unlock(&cli->mu);
            break;
        }
        rosie_mutex_unlock(&cli->mu);
        rosie_sleep_ms(5);
    }
    if (!got) {
        rosie_mutex_lock(&cli->mu);
        cli->llm_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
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
    if (timeout_ms <= 0) timeout_ms = 25000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn || !(cli->hello.caps & VWP_CAP_TTS)) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq    = ++cli->next_seq;
    uint32_t req_id = ++cli->next_rpc_id;
    if (req_id == 0u) req_id = ++cli->next_rpc_id;
    free(cli->tts_bytes);
    cli->tts_bytes   = NULL;
    cli->tts_len     = 0;
    cli->tts_wait_id = req_id;
    cli->tts_done    = false;
    cli->tts_ok      = false;
    rosie_mutex_unlock(&cli->mu);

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
        rosie_mutex_lock(&cli->mu);
        cli->tts_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    uint8_t *raw_bytes = NULL;
    uint32_t raw_len   = 0;
    uint32_t src_sr    = 24000u;
    bool got = false, ok = false;
    while (rosie_time_monotonic_us() < deadline && !atomic_load(&cli->stop_flag)) {
        rosie_mutex_lock(&cli->mu);
        if (cli->tts_done) {
            got       = true;
            ok        = cli->tts_ok;
            raw_bytes = cli->tts_bytes;
            raw_len   = cli->tts_len;
            src_sr    = cli->tts_sr ? cli->tts_sr : 24000u;
            cli->tts_bytes   = NULL;
            cli->tts_len     = 0;
            cli->tts_wait_id = 0u;
            rosie_mutex_unlock(&cli->mu);
            break;
        }
        rosie_mutex_unlock(&cli->mu);
        rosie_sleep_ms(5);
    }
    if (!got) {
        rosie_mutex_lock(&cli->mu);
        cli->tts_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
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
    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq    = ++cli->next_seq;
    uint32_t req_id = ++cli->next_rpc_id;
    rosie_mutex_unlock(&cli->mu);

    VwpBuf buf;
    vwp_buf_init(&buf, 256);
    bool ok = vwp_encode_agent_cmd(&buf, seq, req_id, cmd, arg ? arg : "") &&
              remote_send_vwp(cli, &buf);
    vwp_buf_clear(&buf);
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
    if (timeout_ms <= 0) timeout_ms = 30000;

    rosie_mutex_lock(&cli->mu);
    if (!cli->authenticated || !cli->conn || !(cli->hello.caps & VWP_CAP_CHAT)) {
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
    uint32_t seq    = ++cli->next_seq;
    uint32_t req_id = ++cli->next_rpc_id;
    if (req_id == 0u) req_id = ++cli->next_rpc_id;
    cli->chat_wait_id = req_id;
    cli->chat_done    = false;
    cli->chat_ok      = false;
    memset(&cli->chat_reply, 0, sizeof(cli->chat_reply));
    rosie_mutex_unlock(&cli->mu);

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
        rosie_mutex_lock(&cli->mu);
        cli->chat_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }

    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    bool got = false, ok = false;
    while (rosie_time_monotonic_us() < deadline && !atomic_load(&cli->stop_flag)) {
        rosie_mutex_lock(&cli->mu);
        if (cli->chat_done) {
            got = true;
            ok  = cli->chat_ok;
            if (reply_out) *reply_out = cli->chat_reply;
            cli->chat_wait_id = 0u;
            rosie_mutex_unlock(&cli->mu);
            break;
        }
        rosie_mutex_unlock(&cli->mu);
        rosie_sleep_ms(5);
    }
    if (!got) {
        rosie_mutex_lock(&cli->mu);
        cli->chat_wait_id = 0u;
        rosie_mutex_unlock(&cli->mu);
        return false;
    }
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

    /* Extract host[:port] */
    const char *colon = NULL;
    for (const char *c = p; c < q; c++) {
        if (*c == ':') colon = c;
    }
    size_t hlen = colon ? (size_t)(colon - p) : (size_t)(q - p);
    if (hlen == 0 || hlen >= host_cap) return false;
    memcpy(host_out, p, hlen);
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

    VwpBuf frame;
    vwp_buf_init(&frame, 256);
    bool sent_auth = vwp_encode_auth(&frame, 1, params->token,
                                     params->device_name[0] ? params->device_name : "rosie-probe") &&
                     rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, frame.data, frame.len, 1500);
    int64_t ping_t0 = rosie_time_monotonic_us();
    bool sent_ping = sent_auth &&
                     vwp_encode_ping(&frame, 2, ping_t0) &&
                     rosie_ws_send_frame(conn, ROSIE_WS_OP_BINARY, true, frame.data, frame.len, 1500);
    vwp_buf_clear(&frame);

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

        VwpHeader hdr;
        if (!vwp_decode_header(rx.msg_buf, rx.msg_len, &hdr)) continue;
        const uint8_t *pl = rx.msg_buf + VWP_HDR_SIZE;
        size_t         pn = rx.msg_len - VWP_HDR_SIZE;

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

    rosie_ws_reader_clear(&rx);
    rosie_tls_close(conn);
    rosie_tls_client_ctx_destroy(tctx);
    return out->ok;
}
