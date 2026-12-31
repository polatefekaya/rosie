/* Pure C17 Multi-Client TLS 1.3 Binary WebSocket Server (ZERO GLib, ZERO GTK, ZERO Win32 UI).
 *
 * Architecture:
 *  - 1 ultra-lean poll()/WSAPoll() I/O thread handling up to ROSIE_SERVER_MAX_CLIENTS persistent
 *    wss:// clients (< 4 KB idle RAM per client, 0.00% idle CPU, TCP_NODELAY = 1).
 *  - Per-session dynamic audio ring buffer (allocated only during active dictation, freed on STOP).
 *  - Decoupled inference job queue (currently 1 serialized worker thread matching single-GPU
 *    rosie_gemma_ctx, cleanly extensible to N parallel workers / batched multi-device scheduling).
 *  - Full native Linux feature parity: live expressive PREVIEW, STAGE, DELTA streaming, FINAL
 *    with instant "send it" submit flag, Voice Edit, Language Toggle/Sync, and History Delta Sync.
 *  - Config authority: clients override per-session (lang, cleanup_mode, app_profile, preview,
 *    commands) while sharing the server's [vocabulary], [snippets], and [history].
 */
#ifndef ROSIE_CORE_SERVER_H
#define ROSIE_CORE_SERVER_H

#include "rosie_chat.h"
#include "rosie_config.h"
#include "rosie_game_input.h"
#include "rosie_mic_bridge.h"
#include "rosie_pipeline.h"
#include "rosie_screen_stream.h"
#include "rosie_vdisplay.h"
#include "rosie_vwp.h"

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SERVER_MAX_CLIENTS 16

typedef struct RosieServer RosieServer;

/* Injectable host hooks (makes the server 100% platform-agnostic & trivially unit-testable!). */
typedef struct {
    /* Copy current host RosieConfig snapshot (vocabulary, snippets, languages, server settings).
     * Server calls rosie_config_clear() on `out_cfg` when done.
     */
    void (*get_config)(RosieConfig *out_cfg, void *userdata);

    /* Optional custom audio transcription hook; if NULL, uses rosie_pipeline_transcribe_audio(). */
    char *(*transcribe_audio)(
        const RosieConfig    *cfg,
        const float          *pcm_16k,
        size_t                n_samples,
        const char           *lang,
        const char           *app_profile,
        bool                  is_voice_edit,
        int                   max_tokens,
        const atomic_bool    *cancel,
        RosiePipelineStreamCb on_partial,
        void                 *partial_ud,
        void                 *userdata
    );

    /* Optional LLM cleanup/edit ops; if NULL, uses rosie_pipeline_gemma_llm_ops(). */
    const RosiePipelineLlmOps *llm_ops;

    /* Optional: returns true while host Game Mode is active (pauses remote jobs if configured). */
    bool (*is_game_mode_active)(void *userdata);

    /* Optional: provide RAM & disk history file paths for shared remote history sync/append. */
    void (*get_history_paths)(
        char   *ram_path_out,
        size_t  ram_cap,
        char   *disk_path_out,
        size_t  disk_cap,
        void   *userdata
    );

    /* Optional: read/update host active language so desktop & phone stay in lockstep. */
    void (*get_active_lang)(char *lang_out, size_t cap, void *userdata);
    void (*set_active_lang)(const char *lang, void *userdata);

    /* Optional: deliver remote "Desktop Mic" dictation straight into the desktop's active window! */
    void (*deliver_to_desktop)(const char *text, bool auto_submit, void *userdata);

    /* Optional: biometric speaker identification on incoming remote voice PCM before it is freed.
     * Runs synchronously in JOB_FINAL prior to sending VWP_MSG_FINAL so any immediate follow-up
     * VWP_CHAT_OP_TURN sees the verified speaker without races. */
    void (*on_remote_voice_audio)(
        const float *pcm_16k,
        size_t       n_samples,
        bool         is_owner_conn,
        bool         device_trusted_owner,
        bool         is_chat_session,
        const char  *device_name,
        void        *userdata
    );

    /* Optional: enroll a companion device's mic into a voice profile (`app_profile="@enroll:<name>"`).
     * Strictly gated on `cli->is_owner && !cli->is_satellite`. Returns enrolled prototype count. */
    size_t (*enroll_speaker_pcm)(
        const char  *profile_name,
        const float *pcm_16k,
        size_t       n_samples,
        char        *detail_out,
        size_t       detail_cap,
        void        *userdata
    );

    /* Optional (Milestone 16): remote GPU LLM/Vision offloading (`VWP_MSG_LLM_REQ`). */
    bool (*llm_generate)(
        const char    *sys_prompt,
        const char    *user_prompt,
        const uint8_t *image_opt,
        uint32_t       image_len,
        uint16_t       max_tokens,
        char          *out,
        size_t         out_cap,
        void          *userdata
    );

    /* Optional (Milestone 16): remote neural TTS synthesis (`VWP_MSG_TTS_REQ`).
     * Caller frees `*pcm16_out` via free().
     */
    bool (*tts_synthesize)(
        const char *text,
        const char *lang,
        const char *voice,
        double      speed,
        int16_t   **pcm16_out,
        size_t     *n_samples_out,
        uint32_t   *sample_rate_out,
        void       *userdata
    );

    /* Optional (Milestone 16): remote desktop agent control (`VWP_MSG_AGENT_CMD`).
     * M70: only invoked for privileged (owner, PQ-E2EE, non-satellite) clients; "approve"/"deny"
     * are only forwarded from a `VWP_MSG_APPROVAL_RESP` matching a pending request issued via
     * `rosie_server_send_approval_req()` (arg = decimal req_id). */
    bool (*agent_cmd)(const char *cmd, const char *arg, void *userdata);

    /* Optional (Milestone 16.5): first-class remote continuous chat (`VWP_MSG_CHAT_REQ`). */
    bool (*chat_op)(
        VwpChatOp       op,
        const char     *lang,
        const char     *text,
        RosieChatReply *reply_out,
        void           *userdata
    );

    /* Optional (Milestone 82): streaming remote continuous chat (`VWP_MSG_DELTA` while generating).
     * When set, preferred over `chat_op`; emits incremental cleaned text via `on_delta`. */
    bool (*chat_op_stream)(
        VwpChatOp       op,
        const char     *lang,
        const char     *text,
        RosieChatReply *reply_out,
        void          (*on_delta)(const char *partial_text, void *delta_ud),
        void           *delta_ud,
        void           *userdata
    );

    /* Optional (Milestone 82): owner-authenticated Drop-Vault search & Companion State RPC
     * (`VWP_MSG_VAULT_QUERY` -> `VWP_MSG_VAULT_RESP`). Gated on `cli->is_owner && !cli->is_satellite`. */
    bool (*vault_query)(
        const char *query,
        char       *results_out,
        size_t      results_cap,
        void       *userdata
    );

    /* Optional (Slice 1): owner-authenticated binary chunked Drop-Vault upload/download RPC
     * (`VWP_MSG_VAULT_BLOB_REQ` -> `VWP_MSG_VAULT_BLOB_RESP`). Gated on `cli->is_owner && !cli->is_satellite`. */
    bool (*vault_blob)(
        const VwpVaultBlobReqMsg *req,
        VwpVaultBlobRespMsg      *resp_out,
        void                     *userdata
    );

    /* Optional (Slice 4): live low-latency screen capture backend (`VWP_MSG_SCREEN_CTRL/FRAME/ACK/WINDOWS`).
     * Runs strictly on-demand (0% CPU when no companion is subscribed) and gated on `cli->is_owner && !cli->is_satellite`. */
    const RosieScreenCaptureBackend *screen_capture;

    /* Optional (v2.17): headless virtual display backend (creates high-res virtual output when
     * physical monitors are asleep/headless without waking them, and tears down cleanly on stop). */
    const RosieVirtualDisplayBackend *virtual_display;
    /* Optional (v2.24): bidirectional audio virtual PC microphone backend (Linux PipeWire / Win32 WASAPI). */
    const RosieVirtualMicBackend     *virtual_mic;
    void (*on_target_output_changed)(const char *output_name, void *userdata);

    /* Optional (v2.19): universal low-latency gaming input backend (raw HID key hold, relative
     * FPS mouse deltas, multi-controller Xbox360/DS4 gamepad + bidirectional haptic rumble). */
    const RosieGameInputBackend *game_input;

    /* Optional (Slice 4): direct low-latency remote pointer/keyboard control (`VWP_MSG_REMOTE_INPUT`).
     * Dispatched on a dedicated fast-path thread bypassing slow LLM/ASR jobs; strictly owner-only. */
    bool (*remote_input)(
        const VwpRemoteInputMsg *in,
        int32_t                  src_x,
        int32_t                  src_y,
        int32_t                  src_w,
        int32_t                  src_h,
        void                    *userdata
    );

    /* Optional (Slice 5): bidirectional clipboard sync (`VWP_MSG_CLIPBOARD`, owner-only). */
    bool (*clipboard_set)(const char *utf8_text, void *userdata);
    bool (*clipboard_get)(char *out_buf, size_t out_cap, void *userdata);

    /* Optional (Slice 5): on-demand desktop system audio capture toggle (called ONLY on 0<->1 viewer
     * transition so idle CPU is strictly 0%!). When active, platform pushes 16 kHz mono F32 audio via
     * `rosie_server_push_desktop_audio()`. */
    void (*desktop_audio_toggle)(bool enable, void *userdata);

    /* Optional override for server cert directory (NULL -> default ~/.local/share/rosie/server). */
    const char *cert_dir_override;

    void *userdata;

    /* Optional (M70): dedicated PQ-E2EE pairing PIN (copied at start). NULL/"" -> the auth token
     * doubles as the PQ PIN. The PIN is Argon2id-stretched and bound to the server cert identity. */
    const char *pq_pairing_pin;

    /* Optional (M70): reject plaintext (non-PQ-E2EE) AUTH and application frames entirely.
     * When false, legacy plaintext-over-TLS clients remain accepted, but a session that has
     * activated PQ-E2EE can NEVER be downgraded back to plaintext. */
    bool require_pq;
} RosieServerHooks;

typedef struct {
    bool     running;
    int      port;
    char     bind_addr[64];
    char     local_ip[64];
    char     cert_fingerprint[65];
    int      connected_clients;
    int      active_sessions;
    uint64_t total_requests;
    char     last_error[128];
} RosieServerStatus;

/* Start the TLS 1.3 binary WebSocket server on `bind_addr:port` (pass port=0 for ephemeral test port).
 * Returns NULL if TLS cert/socket setup fails.
 */
RosieServer *rosie_server_start(
    const char             *bind_addr,
    int                     port,
    const char             *auth_token,
    const RosieServerHooks *hooks
);

/* Hot-update the auth token without restarting the server (for instant token rotation). */
void rosie_server_set_token(RosieServer *srv, const char *new_token);

/* Hot-update the dedicated PQ-E2EE pairing PIN (NULL/"" -> fall back to the auth token). */
void rosie_server_set_pq_pin(RosieServer *srv, const char *pin);

/* Issue a remote approval prompt: records a pending {req_id, tier2_code} (single-use, 120 s TTL)
 * and sends `VWP_MSG_APPROVAL_REQ` to privileged clients. Only a matching `VWP_MSG_APPROVAL_RESP`
 * (same req_id + constant-time code match) is forwarded to `hooks.agent_cmd`. */
bool rosie_server_send_approval_req(RosieServer *srv, const VwpApprovalReqMsg *req);

/* Broadcast live host agent snapshot to all authenticated remote clients (Milestone 16). */
void rosie_server_broadcast_agent_snap(RosieServer *srv, const VwpAgentSnapMsg *snap);

/* Push captured desktop system audio (16 kHz mono F32) to viewers with desktop audio enabled.
 * Fast-path no-op (single atomic load) when nobody is listening! */
void rosie_server_push_desktop_audio(RosieServer *srv, const float *pcm, size_t n_samples, int sample_rate);

/* Push captured Hi-Fi desktop audio (interleaved F32, e.g. 48 kHz stereo -> 10 ms Opus). */
void rosie_server_push_desktop_audio_ex(RosieServer *srv, const float *interleaved_pcm,
                                        size_t n_frames, int sample_rate, int channels);

/* Broadcast live host chat snapshot to all authenticated remote clients (Milestone 16.5). */
void rosie_server_broadcast_chat_snap(RosieServer *srv, const VwpChatSnapMsg *snap);

/* Broadcast live verified speaker & privacy halo context to all authenticated remote clients. */
void rosie_server_broadcast_speaker_ctx(RosieServer *srv, const VwpSpeakerCtxMsg *ctx);

/* Snapshot live server status (thread-safe, lock-minimal). */
void rosie_server_get_status(const RosieServer *srv, RosieServerStatus *out);

/* Cleanly stop server threads, close all client connections, and free all resources. */
void rosie_server_stop(RosieServer *srv);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SERVER_H */
