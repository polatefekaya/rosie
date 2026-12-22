/* Pure C17 Persistent TLS 1.3 Binary WebSocket Thin Client (Linux & Windows).
 *
 * Powers Volly's symmetrical "Remote Server" mode (0 MB local VRAM!):
 *  - Maintains one warm, cert-pinned TLS 1.3 WebSocket connection with automatic reconnect.
 *  - Streams live 20 ms PCM16 or Opus binary frames with TCP_NODELAY = 1.
 *  - Delivers live expressive PREVIEW, STAGE, streaming DELTA, FINAL (with instant "send it"!),
 *    remote Language Toggle/Sync, and remote History Delta Sync identically to local inference.
 */
#ifndef VOLLY_CORE_REMOTE_H
#define VOLLY_CORE_REMOTE_H

#include "volly_config.h"
#include "volly_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VollyRemoteClient VollyRemoteClient;

typedef struct {
    char          host[128];
    int           port;
    char          token[128];
    char          cert_pin[65];   /* 64-char SHA-256 hex cert pin (fails closed on mismatch!) */
    char          device_name[64];
    VollyNetCodec codec_pref;     /* AUTO | PCM16 | OPUS */
} VollyRemoteParams;

typedef struct {
    void (*on_state)(bool connected, const VwpHelloMsg *hello, double rtt_ms,
                     const char *err_msg, void *userdata);
    void (*on_preview)(const VwpPreviewMsg *preview, void *userdata);
    void (*on_stage)(const VwpStageMsg *stage, void *userdata);
    void (*on_delta)(const char *partial_text, void *userdata);
    void (*on_final)(const VwpFinalMsg *final_msg, void *userdata);
    void (*on_lang_sync)(const char *lang, void *userdata);
    void (*on_history)(const VwpHistDataMsg *hist, void *userdata);
    void (*on_error)(uint16_t code, const char *message, void *userdata);
    void *userdata;
} VollyRemoteCallbacks;

typedef struct {
    VollyCleanupMode cleanup_mode;
    bool             preview_enabled;
    bool             commands_enabled;
    bool             trailing_space;
    bool             trailing_send;
    bool             submit_armed;
    const char      *lang;
    const char      *app_profile;
    const char      *edit_selection; /* non-NULL activates Remote Voice Edit */
} VollyRemoteSessionOpts;

typedef struct {
    bool       connected;
    bool       authenticated;
    double     rtt_ms;
    VwpCodecId negotiated_codec;
    char       tls_version[32];
    char       server_model[64];
    char       server_lang[16];
    char       last_error[128];
} VollyRemoteStatus;

/* Create and start background persistent connection manager. */
VollyRemoteClient *volly_remote_create(
    const VollyRemoteParams    *params,
    const VollyRemoteCallbacks *callbacks
);

/* Cleanly disconnect, stop thread, and free client. */
void volly_remote_destroy(VollyRemoteClient *cli);

/* Block up to `timeout_ms` until authenticated (handy for tests & startup checks). */
bool volly_remote_wait_ready(VollyRemoteClient *cli, int timeout_ms);

/* Start a remote dictation or Voice Edit session. Returns session seq (>0), or 0 if offline. */
uint32_t volly_remote_start_session(VollyRemoteClient *cli, const VollyRemoteSessionOpts *opts);

/* Feed 16 kHz mono float PCM from mic (chunked internally into exact 20 ms = 320-sample frames). */
bool volly_remote_feed_pcm(VollyRemoteClient *cli, const float *pcm_16k, size_t n_samples);

/* Flush trailing audio & end session (triggers server transcription + cleanup + FINAL). */
bool volly_remote_stop_session(VollyRemoteClient *cli, bool submit_armed, bool is_paused);

/* Abort active session immediately. */
bool volly_remote_cancel_session(VollyRemoteClient *cli);

/* Toggle or set language on the remote server (receives VWP_MSG_LANG SYNC back). */
bool volly_remote_lang_op(VollyRemoteClient *cli, VwpLangOp op, const char *lang);

/* Request server dictation history delta (`ts > since_ts`, up to `limit`). */
bool volly_remote_request_history(VollyRemoteClient *cli, int64_t since_ts, uint16_t limit);

/* Send immediate RTT probe (result updates status.rtt_ms). */
bool volly_remote_ping(VollyRemoteClient *cli);

/* Snapshot current connection status, RTT, TLS version, and server info. */
void volly_remote_get_status(const VollyRemoteClient *cli, VollyRemoteStatus *out);

/* Format a canonical `volly://host:port?t=<token>&fp=<pin>` pairing URI. */
bool volly_remote_build_pair_uri(
    const char *host,
    int         port,
    const char *token,
    const char *pin,
    char       *uri_out,
    size_t      uri_cap
);

/* Parse a `volly://host:port?t=<token>&fp=<pin>` pairing URI into params. */
bool volly_remote_parse_pair_uri(
    const char *uri,
    char       *host_out,
    size_t      host_cap,
    int        *port_out,
    char       *token_out,
    size_t      token_cap,
    char       *pin_out,
    size_t      pin_cap
);

typedef struct {
    bool       ok;
    double     rtt_ms;
    VwpCodecId negotiated_codec;
    char       tls_version[32];
    char       server_model[64];
    char       server_lang[16];
    char       error[128];
} VollyRemoteProbeResult;

/* Fast synchronous one-shot TLS 1.3 + cert-pin + AUTH + PING probe (used by Quick Settings UI & tests). */
bool volly_remote_probe(
    const VollyRemoteParams *params,
    int                      timeout_ms,
    VollyRemoteProbeResult  *out
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_REMOTE_H */
