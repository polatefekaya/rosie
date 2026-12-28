/* Pure C17 Persistent TLS 1.3 Binary WebSocket Thin Client (Linux & Windows).
 *
 * Powers Rosie's symmetrical "Remote Server" mode (0 MB local VRAM!):
 *  - Maintains one warm, cert-pinned TLS 1.3 WebSocket connection with automatic reconnect.
 *  - Streams live 20 ms PCM16 or Opus binary frames with TCP_NODELAY = 1.
 *  - Delivers live expressive PREVIEW, STAGE, streaming DELTA, FINAL (with instant "send it"!),
 *    remote Language Toggle/Sync, and remote History Delta Sync identically to local inference.
 */
#ifndef ROSIE_CORE_REMOTE_H
#define ROSIE_CORE_REMOTE_H

#include "rosie_chat.h"
#include "rosie_config.h"
#include "rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieRemoteClient RosieRemoteClient;

typedef struct {
    char          host[128];
    int           port;
    char          token[128];
    char          cert_pin[65];   /* 64-char SHA-256 hex cert pin (fails closed on mismatch!) */
    char          device_name[64];
    RosieNetCodec codec_pref;     /* AUTO | PCM16 | OPUS */
    char          pq_pin[128];    /* optional dedicated PQ pairing PIN (empty -> falls back to token) */
} RosieRemoteParams;

typedef struct {
    void (*on_state)(bool connected, const VwpHelloMsg *hello, double rtt_ms,
                     const char *err_msg, void *userdata);
    void (*on_preview)(const VwpPreviewMsg *preview, void *userdata);
    void (*on_stage)(const VwpStageMsg *stage, void *userdata);
    void (*on_delta)(const char *partial_text, void *userdata);
    void (*on_final)(const VwpFinalMsg *final_msg, void *userdata);
    void (*on_lang_sync)(const char *lang, void *userdata);
    void (*on_history)(const VwpHistDataMsg *hist, void *userdata);
    void (*on_agent_snap)(const VwpAgentSnapMsg *snap, void *userdata);
    void (*on_chat_snap)(const VwpChatSnapMsg *snap, void *userdata);
    void (*on_error)(uint16_t code, const char *message, void *userdata);
    void *userdata;
} RosieRemoteCallbacks;

typedef struct {
    RosieCleanupMode cleanup_mode;
    bool             preview_enabled;
    bool             commands_enabled;
    bool             trailing_space;
    bool             trailing_send;
    bool             submit_armed;
    const char      *lang;
    const char      *app_profile;
    const char      *edit_selection; /* non-NULL activates Remote Voice Edit */
    bool             incognito;      /* M70: set VWP_FLAG_INCOGNITO (skip server history & logs) */
} RosieRemoteSessionOpts;

typedef struct {
    bool       connected;
    bool       authenticated;
    double     rtt_ms;
    VwpCodecId negotiated_codec;
    char       tls_version[32];
    char       server_model[64];
    char       server_lang[16];
    char       last_error[128];
} RosieRemoteStatus;

/* Create and start background persistent connection manager (returns with refcount == 1). */
RosieRemoteClient *rosie_remote_create(
    const RosieRemoteParams    *params,
    const RosieRemoteCallbacks *callbacks
);

/* Atomic reference counting for safe concurrent RPC use across config hot-reloads. */
RosieRemoteClient *rosie_remote_ref(RosieRemoteClient *c);
void               rosie_remote_unref(RosieRemoteClient *c);

/* Signal disconnect, abort in-flight RPC waiters, and drop the caller's reference (calls unref). */
void rosie_remote_destroy(RosieRemoteClient *cli);

/* Block up to `timeout_ms` until authenticated (handy for tests & startup checks). */
bool rosie_remote_wait_ready(RosieRemoteClient *cli, int timeout_ms);

/* Start a remote dictation or Voice Edit session. Returns session seq (>0), or 0 if offline. */
uint32_t rosie_remote_start_session(RosieRemoteClient *cli, const RosieRemoteSessionOpts *opts);

/* Feed 16 kHz mono float PCM from mic (chunked internally into exact 20 ms = 320-sample frames). */
bool rosie_remote_feed_pcm(RosieRemoteClient *cli, const float *pcm_16k, size_t n_samples);

/* Flush trailing audio & end session (triggers server transcription + cleanup + FINAL). */
bool rosie_remote_stop_session(RosieRemoteClient *cli, bool submit_armed, bool is_paused);

/* Abort active session immediately. */
bool rosie_remote_cancel_session(RosieRemoteClient *cli);

/* Toggle or set language on the remote server (receives VWP_MSG_LANG SYNC back). */
bool rosie_remote_lang_op(RosieRemoteClient *cli, VwpLangOp op, const char *lang);

/* Request server dictation history delta (`ts > since_ts`, up to `limit`). */
bool rosie_remote_request_history(RosieRemoteClient *cli, int64_t since_ts, uint16_t limit);

/* Send immediate RTT probe (result updates status.rtt_ms). */
bool rosie_remote_ping(RosieRemoteClient *cli);

/* Negotiated server capabilities bitmask (VWP_CAP_*). */
uint8_t rosie_remote_get_caps(const RosieRemoteClient *cli);

/* Milestone 16: Remote GPU LLM/Vision inference over warm TLS 1.3 VWP1 link (0 MB local VRAM!). */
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
);

/* Milestone 16: Remote neural TTS synthesis over TLS 1.3 VWP1 -> returns 44.1 kHz float mono PCM.
 * Caller frees `*pcm44_out` via free(). Matches `RosieTtsRemoteFn` cleanly!
 */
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
);

/* Milestone 16: Send a remote desktop agent control command ("run", "chat", "steer", "stop", ...). */
bool rosie_remote_agent_cmd(RosieRemoteClient *cli, const char *cmd, const char *arg);

/* Milestone 16.5: First-Class Remote Continuous Chat over warm TLS 1.3 VWP1 link. */
bool rosie_remote_chat_start(RosieRemoteClient *cli, const char *lang, int timeout_ms);
bool rosie_remote_chat_turn(
    RosieRemoteClient *cli,
    const char        *lang,
    const char        *text,
    RosieChatReply    *reply_out,
    int                timeout_ms
);
bool rosie_remote_chat_end(RosieRemoteClient *cli, int timeout_ms);
bool rosie_remote_chat_sync(RosieRemoteClient *cli, int timeout_ms);

/* Snapshot current connection status, RTT, TLS version, and server info. */
void rosie_remote_get_status(const RosieRemoteClient *cli, RosieRemoteStatus *out);

/* Format a canonical `rosie://host:port?t=<token>&fp=<pin>` pairing URI. */
bool rosie_remote_build_pair_uri(
    const char *host,
    int         port,
    const char *token,
    const char *pin,
    char       *uri_out,
    size_t      uri_cap
);

/* Parse a `rosie://host:port?t=<token>&fp=<pin>` pairing URI into params. */
bool rosie_remote_parse_pair_uri(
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
} RosieRemoteProbeResult;

/* Fast synchronous one-shot TLS 1.3 + cert-pin + AUTH + PING probe (used by Quick Settings UI & tests). */
bool rosie_remote_probe(
    const RosieRemoteParams *params,
    int                      timeout_ms,
    RosieRemoteProbeResult  *out
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_REMOTE_H */
