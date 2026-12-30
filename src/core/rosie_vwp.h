/* Pure C17 Rosie Wire Protocol v1 (VWP1) — Zero-JSON Binary Framing over WebSocket.
 *
 * Every VWP1 message rides inside a single RFC 6455 WebSocket binary frame (opcode 0x02):
 *
 *   Offset  Size  Field
 *   0       1     version   (VWP_VERSION = 1)
 *   1       1     type      (VwpMsgType)
 *   2       2     flags     (little-endian bitmask)
 *   4       4     seq       (little-endian monotonic session / frame sequence)
 *   8       N     payload   (packed little-endian message-specific binary payload)
 *
 * Design guarantees:
 *  - ZERO JSON parsing/serialization overhead (nanosecond encode/decode)
 *  - ZERO unaligned pointer casts (portable endian-safe byte shifts)
 *  - Strict bounds checking on every decoded field (safe against untrusted/truncated frames)
 *  - Zero external dependencies (pure C17 + rosie_base)
 */
#ifndef ROSIE_CORE_VWP_H
#define ROSIE_CORE_VWP_H

#include "rosie_base.h"
#include "rosie_config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VWP_VERSION          1u
#define VWP_HDR_SIZE         8u
#define VWP_MAX_FRAME_BYTES  (4u * 1024u * 1024u) /* 4 MiB hard safety cap */

/* Wire audio codec identifiers */
typedef enum {
    VWP_CODEC_PCM16 = 1, /* 16 kHz mono signed 16-bit LE PCM */
    VWP_CODEC_OPUS  = 2, /* 16 kHz mono Opus VOIP 20 ms frames */
} VwpCodecId;

/* Capability bitmask in HELLO */
#define VWP_CAP_PCM16 (1u << 0)
#define VWP_CAP_OPUS  (1u << 1)
#define VWP_CAP_EDIT  (1u << 2)
#define VWP_CAP_HIST  (1u << 3)
#define VWP_CAP_LLM   (1u << 4)
#define VWP_CAP_TTS   (1u << 5)
#define VWP_CAP_AGENT (1u << 6)
#define VWP_CAP_CHAT  (1u << 7)

/* Milestone 66: VWP1.2 Hybrid PQ-E2EE wire sizes (matches rosie_pqc.h) */
#define VWP_PQ_PK_BYTES      1216u /* X25519 (32) + ML-KEM-768 ek (1184) */
#define VWP_PQ_CT_BYTES      1120u /* X25519 (32) + ML-KEM-768 ct (1088) */
#define VWP_PQ_NONCE_BYTES   32u
#define VWP_PQ_TAG_BYTES     16u

/* Satellite hardware capability bitmask in VWP_MSG_SAT_HELLO */
#define VWP_SAT_CAP_MIC      (1u << 0)
#define VWP_SAT_CAP_SPEAKER  (1u << 1)
#define VWP_SAT_CAP_DISPLAY  (1u << 2)
#define VWP_SAT_CAP_WAKE     (1u << 3)

/* Header flags */
#define VWP_FLAG_EDIT           (1u << 0) /* START: Voice Edit mode (selection attached) */
#define VWP_FLAG_SUBMIT_ARMED   (1u << 1) /* START/STOP: auto-submit armed */
#define VWP_FLAG_TRAILING_SPACE (1u << 2) /* START: append smart trailing space */
#define VWP_FLAG_TRAILING_SEND  (1u << 3) /* START: recognize trailing "send it" */
#define VWP_FLAG_PAUSED         (1u << 4) /* STOP: double-tap pause segment */
#define VWP_FLAG_DESKTOP_MIC    (1u << 5) /* START/FINAL: type straight into desktop cursor */
#define VWP_FLAG_INCOGNITO      (1u << 6) /* START: Auto-Hush / incognito (skip history & redact logs) */
#define VWP_FLAG_SUBMIT         (1u << 0) /* FINAL: trigger instant submit (Enter) */

typedef enum {
    VWP_MSG_AUTH      = 0x01,
    VWP_MSG_HELLO     = 0x02,
    VWP_MSG_START     = 0x03,
    VWP_MSG_AUDIO     = 0x04,
    VWP_MSG_STOP      = 0x05,
    VWP_MSG_CANCEL    = 0x06,
    VWP_MSG_PREVIEW   = 0x07,
    VWP_MSG_STAGE     = 0x08,
    VWP_MSG_DELTA     = 0x09,
    VWP_MSG_FINAL     = 0x0A,
    VWP_MSG_LANG      = 0x0B,
    VWP_MSG_HIST_REQ  = 0x0C,
    VWP_MSG_HIST_DATA = 0x0D,
    VWP_MSG_PING       = 0x0E,
    VWP_MSG_PONG       = 0x0F,
    VWP_MSG_ERROR      = 0x10,
    /* Milestone 16: Full Remote LLM / Vision / TTS / Agent Offloading */
    VWP_MSG_LLM_REQ    = 0x11,
    VWP_MSG_LLM_RESP   = 0x12,
    VWP_MSG_TTS_REQ    = 0x13,
    VWP_MSG_TTS_AUDIO  = 0x14,
    VWP_MSG_AGENT_CMD  = 0x15,
    VWP_MSG_AGENT_SNAP = 0x16,
    /* Milestone 16.5: First-Class Remote Continuous Chat & Multi-Device Sync */
    VWP_MSG_CHAT_REQ      = 0x17,
    VWP_MSG_CHAT_RESP     = 0x18,
    VWP_MSG_CHAT_SNAP     = 0x19,
    /* Milestone 66: VWP1.2 Hybrid PQ-E2EE Session & Mobile/Satellite Frames */
    VWP_MSG_PQ_INIT       = 0x1A,
    VWP_MSG_PQ_ENC        = 0x1B,
    VWP_MSG_SAT_HELLO     = 0x1C,
    VWP_MSG_SPEAKER_CTX   = 0x1D,
    VWP_MSG_ORB_STATE     = 0x1E,
    VWP_MSG_APPROVAL_REQ  = 0x1F,
    VWP_MSG_APPROVAL_RESP = 0x20,
    VWP_MSG_VAULT_QUERY   = 0x21,
    VWP_MSG_VAULT_RESP    = 0x22,
    /* Slice 1: Server-Centric Drop-Vault Binary Chunked Transfer (0 base64 overhead!) */
    VWP_MSG_VAULT_BLOB_REQ  = 0x23,
    VWP_MSG_VAULT_BLOB_RESP = 0x24,
} VwpMsgType;

typedef enum {
    VWP_VBLOB_PUT_INIT   = 1,
    VWP_VBLOB_PUT_CHUNK  = 2,
    VWP_VBLOB_PUT_STATUS = 3,
    VWP_VBLOB_PUT_COMMIT = 4,
    VWP_VBLOB_PUT_ABORT  = 5,
    VWP_VBLOB_GET_CHUNK  = 6,
} VwpVaultBlobOp;

typedef enum {
    VWP_PQ_INIT_SERVER = 0, /* Server -> Client: pk[1216] + server_nonce[32] */
    VWP_PQ_INIT_CLIENT = 1, /* Client -> Server: ct[1120] + client_nonce[32] */
} VwpPqInitKind;

typedef enum {
    VWP_CHAT_OP_START = 1,
    VWP_CHAT_OP_TURN  = 2,
    VWP_CHAT_OP_END   = 3,
    VWP_CHAT_OP_SYNC  = 4,
} VwpChatOp;

#define VWP_CHAT_RESP_END_CHAT    (1u << 0)
#define VWP_CHAT_RESP_LOOK_CURSOR (1u << 1)

typedef enum {
    VWP_AUTH_OK          = 0,
    VWP_AUTH_BAD_TOKEN   = 1,
    VWP_AUTH_BUSY        = 2,
    VWP_AUTH_GAME_PAUSED = 3,
} VwpAuthStatus;

typedef enum {
    VWP_STAGE_IDLE         = 0,
    VWP_STAGE_LISTENING    = 1,
    VWP_STAGE_TRANSCRIBING = 2,
    VWP_STAGE_POLISHING    = 3,
    VWP_STAGE_DONE         = 4,
    VWP_STAGE_PAUSED       = 5,
    VWP_STAGE_ERROR        = 6,
} VwpStageId;

typedef enum {
    VWP_LANG_TOGGLE = 0,
    VWP_LANG_SET    = 1,
    VWP_LANG_SYNC   = 2,
} VwpLangOp;

typedef struct {
    uint8_t  version;
    uint8_t  type;
    uint16_t flags;
    uint32_t seq;
} VwpHeader;

/* Growable binary frame buffer */
typedef struct {
    uint8_t *data;
    size_t   len;
    size_t   cap;
} VwpBuf;

void vwp_buf_init(VwpBuf *b, size_t initial_cap);
void vwp_buf_reset(VwpBuf *b);
void vwp_buf_clear(VwpBuf *b);

/* Low-level header decode */
bool vwp_decode_header(const uint8_t *frame, size_t len, VwpHeader *hdr_out);

/* ---------- Decoded message structs (zero-copy views or owned buffers) ---------- */

typedef struct {
    char token[128];
    char device_name[64];
} VwpAuthMsg;

typedef struct {
    uint8_t status;         /* VwpAuthStatus */
    uint8_t caps;           /* VWP_CAP_* */
    uint8_t cleanup_mode;   /* RosieCleanupMode */
    char    model[64];
    char    primary_lang[16];
    char    secondary_lang[16];
    char    active_lang[16];
} VwpHelloMsg;

typedef struct {
    uint8_t  codec;            /* VwpCodecId */
    uint8_t  cleanup_mode;     /* RosieCleanupMode */
    uint8_t  preview_enabled;
    uint8_t  commands_enabled;
    uint16_t sample_rate;      /* 16000 */
    char     lang[16];
    char     app_profile[32];
    char    *edit_selection;   /* heap-allocated if non-empty (caller frees with vwp_start_clear) */
    char     cursor_context[192]; /* optional text before cursor for seamless capitalization & spacing */
} VwpStartMsg;

typedef struct {
    uint8_t loudness;          /* 0..255 mapped to [0.0..1.0] */
    char   *text;              /* heap-allocated UTF-8 word */
} VwpPreviewWord;

typedef struct {
    uint16_t        committed_words;
    uint16_t        word_count;
    VwpPreviewWord *words;     /* heap array of word_count items */
} VwpPreviewMsg;

typedef struct {
    uint8_t stage;             /* VwpStageId */
    uint8_t level_u8;          /* 0..255 audio meter */
    char    detail[128];
} VwpStageMsg;

typedef struct {
    uint8_t action;            /* RosiePipelineAction */
    bool    auto_submit;       /* decoded from header flags & VWP_FLAG_SUBMIT */
    bool    desktop_delivered; /* decoded from header flags & VWP_FLAG_DESKTOP_MIC */
    char    history_tag[32];
    char    next_lang[16];
    char   *final_text;        /* heap-allocated (freed by vwp_final_clear) */
    char   *paste_text;        /* heap-allocated (freed by vwp_final_clear) */
} VwpFinalMsg;

typedef struct {
    uint8_t op;                /* VwpLangOp */
    char    lang[16];
} VwpLangMsg;

typedef struct {
    int64_t  since_ts;
    uint16_t limit;
} VwpHistReqMsg;

typedef struct {
    int64_t ts;
    char    profile[32];
    char   *text;              /* heap-allocated */
} VwpHistItem;

typedef struct {
    uint16_t     count;
    VwpHistItem *items;
} VwpHistDataMsg;

typedef struct {
    int64_t client_us;
    int64_t server_wall_ms;
} VwpPingPongMsg;

typedef struct {
    uint16_t code;
    char     message[192];
} VwpErrorMsg;

typedef struct {
    uint32_t req_id;
    uint16_t max_tokens;
    char    *sys_prompt;   /* heap-allocated (freed by vwp_llm_req_clear) */
    char    *user_prompt;  /* heap-allocated (freed by vwp_llm_req_clear) */
    uint8_t *image_bytes;  /* optional JPEG/PNG/RGB blob for remote vision */
    uint32_t image_len;
} VwpLlmReqMsg;

typedef struct {
    uint32_t req_id;
    bool     ok;
    char    *text;         /* heap-allocated (freed by vwp_llm_resp_clear) */
} VwpLlmRespMsg;

typedef struct {
    uint32_t req_id;
    uint16_t speed_x100;   /* e.g. 100 = 1.00x */
    char     lang[16];
    char     voice[64];
    char    *text;         /* heap-allocated (freed by vwp_tts_req_clear) */
} VwpTtsReqMsg;

typedef struct {
    uint32_t req_id;
    bool     ok;
    uint8_t  codec;        /* VWP_CODEC_PCM16 */
    uint32_t sample_rate;  /* e.g. 24000 or 44100 */
    uint8_t *audio_bytes;  /* heap-allocated (freed by vwp_tts_audio_clear) */
    uint32_t audio_len;
} VwpTtsAudioMsg;

typedef struct {
    uint32_t req_id;
    char     cmd[32];      /* "run", "chat", "steer", "reply", "approve", "deny", "stop", ... */
    char    *arg;          /* heap-allocated (freed by vwp_agent_cmd_clear) */
} VwpAgentCmdMsg;

typedef struct {
    uint8_t  state;
    uint8_t  phase;
    uint16_t step;
    uint16_t max_steps;
    char     channel[16];
    char     status_line[220];
    char     prompt_text[220];
    char     last_notice[200];
} VwpAgentSnapMsg;

typedef struct {
    uint32_t req_id;
    uint8_t  op;           /* VwpChatOp */
    char     lang[16];
    char    *text;         /* heap-allocated (freed by vwp_chat_req_clear) */
} VwpChatReqMsg;

typedef struct {
    uint32_t req_id;
    bool     ok;
    bool     end_chat;
    bool     look_cursor;
    char    *say;          /* heap-allocated (freed by vwp_chat_resp_clear) */
    char     task[384];
    char     steer[256];
} VwpChatRespMsg;

typedef struct {
    bool     active;
    uint8_t  phase;        /* RosieChatPhase */
    bool     task_running;
    uint32_t seq;
    uint16_t turn_count;
    char     last_user[220];
    char     last_rosie[320];
    char     active_task[180];
} VwpChatSnapMsg;

/* ---------- Milestone 66 (VWP1.2): PQ-E2EE & Satellite/Mobile messages ---------- */

typedef struct {
    uint8_t  kind;                       /* VwpPqInitKind */
    uint8_t  nonce[VWP_PQ_NONCE_BYTES];  /* server_nonce or client_nonce (32 B) */
    uint16_t data_len;                   /* 1216 (server pk) or 1120 (client ct) */
    uint8_t  data[VWP_PQ_PK_BYTES];      /* pk[1216] or ct[1120] */
} VwpPqInitMsg;

typedef struct {
    uint64_t       counter;              /* monotonic 64-bit per-direction frame counter */
    const uint8_t *ciphertext;           /* borrowed view into decoded payload buffer */
    size_t         ciphertext_len;
    uint8_t        tag[VWP_PQ_TAG_BYTES];/* 16-byte AES-256-GCM authentication tag */
} VwpPqEncMsg;

typedef struct {
    char     room[48];
    char     hw_class[32];
    uint32_t sat_caps;                   /* VWP_SAT_CAP_* bitmask */
    uint16_t display_w;
    uint16_t display_h;
} VwpSatHelloMsg;

typedef struct {
    char    speaker_name[64];
    uint8_t role;                        /* RosieRole */
    uint8_t halo;                        /* RosiePrivacyHalo */
    bool    is_co_speaker;
    char    lang[16];
} VwpSpeakerCtxMsg;

typedef struct {
    uint8_t phase;                       /* orb / chat / glow phase */
    uint8_t halo;                        /* RosiePrivacyHalo */
    uint8_t rms_lo_u8;                   /* 0..255 low-band / mic audio level */
    uint8_t rms_hi_u8;                   /* 0..255 high-band / TTS audio level */
    char    caption[128];
} VwpOrbStateMsg;

typedef struct {
    uint32_t req_id;
    char     action[64];
    char     target[160];
    char     detail[160];
    char     tier2_code[8];
} VwpApprovalReqMsg;

typedef struct {
    uint32_t req_id;
    bool     approved;
    char     code[8];
} VwpApprovalRespMsg;

typedef struct {
    uint32_t req_id;
    char     query[1024];
} VwpVaultQueryMsg;

typedef struct {
    uint32_t req_id;
    bool     ok;
    char    *results;                    /* heap-allocated (freed by vwp_vault_resp_clear) */
} VwpVaultRespMsg;

typedef struct {
    uint32_t req_id;
    uint8_t  op;                         /* VwpVaultBlobOp */
    uint64_t offset;                     /* byte offset for PUT_CHUNK / GET_CHUNK */
    uint64_t total_size;                 /* expected_size (PUT_INIT) or requested cap (GET_CHUNK) */
    char     meta_json[1024];            /* compact JSON args: upload_id/file_id/scope/rel_path/sha256/... */
    uint8_t *data;                       /* heap-allocated binary chunk (freed by vwp_vault_blob_req_clear) */
    uint32_t data_len;
} VwpVaultBlobReqMsg;

typedef struct {
    uint32_t req_id;
    uint8_t  op;                         /* echoed VwpVaultBlobOp */
    bool     ok;
    uint64_t offset;                     /* bytes_received (PUT) or next_offset (GET) */
    uint64_t total_size;                 /* total file bytes (GET) */
    char     meta_json[1024];            /* compact JSON result: file_id/state/error/sha256 */
    uint8_t *data;                       /* heap-allocated binary chunk (freed by vwp_vault_blob_resp_clear) */
    uint32_t data_len;
} VwpVaultBlobRespMsg;

/* Clear heap fields of decoded messages */
void vwp_start_clear(VwpStartMsg *m);
void vwp_preview_clear(VwpPreviewMsg *m);
void vwp_final_clear(VwpFinalMsg *m);
void vwp_hist_data_clear(VwpHistDataMsg *m);
void vwp_llm_req_clear(VwpLlmReqMsg *m);
void vwp_llm_resp_clear(VwpLlmRespMsg *m);
void vwp_tts_req_clear(VwpTtsReqMsg *m);
void vwp_tts_audio_clear(VwpTtsAudioMsg *m);
void vwp_agent_cmd_clear(VwpAgentCmdMsg *m);
void vwp_chat_req_clear(VwpChatReqMsg *m);
void vwp_chat_resp_clear(VwpChatRespMsg *m);
void vwp_vault_resp_clear(VwpVaultRespMsg *m);
void vwp_vault_blob_req_clear(VwpVaultBlobReqMsg *m);
void vwp_vault_blob_resp_clear(VwpVaultBlobRespMsg *m);

/* ---------- Encoders (each resets `out` and writes a complete VWP1 frame) ---------- */
bool vwp_encode_auth(VwpBuf *out, uint32_t seq, const char *token, const char *device_name);
bool vwp_encode_hello(VwpBuf *out, uint32_t seq, const VwpHelloMsg *m);
bool vwp_encode_start(VwpBuf *out, uint32_t seq, uint16_t flags, const VwpStartMsg *m);
bool vwp_encode_audio(VwpBuf *out, uint32_t seq, const uint8_t *payload, size_t payload_len);
bool vwp_encode_simple(VwpBuf *out, VwpMsgType type, uint16_t flags, uint32_t seq);
bool vwp_encode_preview(VwpBuf *out, uint32_t seq, uint16_t committed_words,
                        const VwpPreviewWord *words, uint16_t word_count);
bool vwp_encode_stage(VwpBuf *out, uint32_t seq, VwpStageId stage, uint8_t level_u8, const char *detail);
bool vwp_encode_delta(VwpBuf *out, uint32_t seq, const char *text, size_t text_len);
bool vwp_encode_final(VwpBuf *out, uint32_t seq, const VwpFinalMsg *m);
bool vwp_encode_lang(VwpBuf *out, uint32_t seq, VwpLangOp op, const char *lang);
bool vwp_encode_hist_req(VwpBuf *out, uint32_t seq, int64_t since_ts, uint16_t limit);
bool vwp_encode_hist_data(VwpBuf *out, uint32_t seq, const VwpHistItem *items, uint16_t count);
bool vwp_encode_ping(VwpBuf *out, uint32_t seq, int64_t client_us);
bool vwp_encode_pong(VwpBuf *out, uint32_t seq, int64_t client_us, int64_t server_wall_ms);
bool vwp_encode_error(VwpBuf *out, uint32_t seq, uint16_t code, const char *msg);
bool vwp_encode_llm_req(VwpBuf *out, uint32_t seq, const VwpLlmReqMsg *m);
bool vwp_encode_llm_resp(VwpBuf *out, uint32_t seq, uint32_t req_id, bool ok, const char *text);
bool vwp_encode_tts_req(VwpBuf *out, uint32_t seq, const VwpTtsReqMsg *m);
bool vwp_encode_tts_audio(VwpBuf *out, uint32_t seq, const VwpTtsAudioMsg *m);
bool vwp_encode_agent_cmd(VwpBuf *out, uint32_t seq, uint32_t req_id, const char *cmd, const char *arg);
bool vwp_encode_agent_snap(VwpBuf *out, uint32_t seq, const VwpAgentSnapMsg *m);
bool vwp_encode_chat_req(VwpBuf *out, uint32_t seq, const VwpChatReqMsg *m);
bool vwp_encode_chat_resp(VwpBuf *out, uint32_t seq, const VwpChatRespMsg *m);
bool vwp_encode_chat_snap(VwpBuf *out, uint32_t seq, const VwpChatSnapMsg *m);
bool vwp_encode_pq_init(VwpBuf *out, uint32_t seq, const VwpPqInitMsg *m);
bool vwp_encode_pq_init_server(VwpBuf *out, uint32_t seq,
                               const uint8_t pk[VWP_PQ_PK_BYTES],
                               const uint8_t server_nonce[VWP_PQ_NONCE_BYTES]);
bool vwp_encode_pq_init_client(VwpBuf *out, uint32_t seq,
                               const uint8_t ct[VWP_PQ_CT_BYTES],
                               const uint8_t client_nonce[VWP_PQ_NONCE_BYTES]);
bool vwp_encode_pq_enc(VwpBuf *out, uint32_t seq, uint64_t counter,
                       const uint8_t *ciphertext, size_t ciphertext_len,
                       const uint8_t tag[VWP_PQ_TAG_BYTES]);
bool vwp_encode_sat_hello(VwpBuf *out, uint32_t seq, const VwpSatHelloMsg *m);
bool vwp_encode_speaker_ctx(VwpBuf *out, uint32_t seq, const VwpSpeakerCtxMsg *m);
bool vwp_encode_orb_state(VwpBuf *out, uint32_t seq, const VwpOrbStateMsg *m);
bool vwp_encode_approval_req(VwpBuf *out, uint32_t seq, const VwpApprovalReqMsg *m);
bool vwp_encode_approval_resp(VwpBuf *out, uint32_t seq, const VwpApprovalRespMsg *m);
bool vwp_encode_vault_query(VwpBuf *out, uint32_t seq, const VwpVaultQueryMsg *m);
bool vwp_encode_vault_resp(VwpBuf *out, uint32_t seq, const VwpVaultRespMsg *m);
bool vwp_encode_vault_blob_req(VwpBuf *out, uint32_t seq, const VwpVaultBlobReqMsg *m);
bool vwp_encode_vault_blob_resp(VwpBuf *out, uint32_t seq, const VwpVaultBlobRespMsg *m);

/* ---------- Decoders (accept payload after 8-byte header, or full frame for FINAL) ---------- */
bool vwp_decode_auth(const uint8_t *payload, size_t len, VwpAuthMsg *out);
bool vwp_decode_hello(const uint8_t *payload, size_t len, VwpHelloMsg *out);
bool vwp_decode_start(const uint8_t *payload, size_t len, VwpStartMsg *out);
bool vwp_decode_preview(const uint8_t *payload, size_t len, VwpPreviewMsg *out);
bool vwp_decode_stage(const uint8_t *payload, size_t len, VwpStageMsg *out);
bool vwp_decode_final(uint16_t flags, const uint8_t *payload, size_t len, VwpFinalMsg *out);
bool vwp_decode_lang(const uint8_t *payload, size_t len, VwpLangMsg *out);
bool vwp_decode_hist_req(const uint8_t *payload, size_t len, VwpHistReqMsg *out);
bool vwp_decode_hist_data(const uint8_t *payload, size_t len, VwpHistDataMsg *out);
bool vwp_decode_ping(const uint8_t *payload, size_t len, int64_t *client_us_out);
bool vwp_decode_pong(const uint8_t *payload, size_t len, VwpPingPongMsg *out);
bool vwp_decode_error(const uint8_t *payload, size_t len, VwpErrorMsg *out);
bool vwp_decode_llm_req(const uint8_t *payload, size_t len, VwpLlmReqMsg *out);
bool vwp_decode_llm_resp(const uint8_t *payload, size_t len, VwpLlmRespMsg *out);
bool vwp_decode_tts_req(const uint8_t *payload, size_t len, VwpTtsReqMsg *out);
bool vwp_decode_tts_audio(const uint8_t *payload, size_t len, VwpTtsAudioMsg *out);
bool vwp_decode_agent_cmd(const uint8_t *payload, size_t len, VwpAgentCmdMsg *out);
bool vwp_decode_agent_snap(const uint8_t *payload, size_t len, VwpAgentSnapMsg *out);
bool vwp_decode_chat_req(const uint8_t *payload, size_t len, VwpChatReqMsg *out);
bool vwp_decode_chat_resp(const uint8_t *payload, size_t len, VwpChatRespMsg *out);
bool vwp_decode_chat_snap(const uint8_t *payload, size_t len, VwpChatSnapMsg *out);
bool vwp_decode_pq_init(const uint8_t *payload, size_t len, VwpPqInitMsg *out);
bool vwp_decode_pq_enc(const uint8_t *payload, size_t len, VwpPqEncMsg *out);
bool vwp_decode_sat_hello(const uint8_t *payload, size_t len, VwpSatHelloMsg *out);
bool vwp_decode_speaker_ctx(const uint8_t *payload, size_t len, VwpSpeakerCtxMsg *out);
bool vwp_decode_orb_state(const uint8_t *payload, size_t len, VwpOrbStateMsg *out);
bool vwp_decode_approval_req(const uint8_t *payload, size_t len, VwpApprovalReqMsg *out);
bool vwp_decode_approval_resp(const uint8_t *payload, size_t len, VwpApprovalRespMsg *out);
bool vwp_decode_vault_query(const uint8_t *payload, size_t len, VwpVaultQueryMsg *out);
bool vwp_decode_vault_resp(const uint8_t *payload, size_t len, VwpVaultRespMsg *out);
bool vwp_decode_vault_blob_req(const uint8_t *payload, size_t len, VwpVaultBlobReqMsg *out);
bool vwp_decode_vault_blob_resp(const uint8_t *payload, size_t len, VwpVaultBlobRespMsg *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VWP_H */
