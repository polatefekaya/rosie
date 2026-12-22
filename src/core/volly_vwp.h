/* Pure C17 Volly Wire Protocol v1 (VWP1) — Zero-JSON Binary Framing over WebSocket.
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
 *  - Zero external dependencies (pure C17 + volly_base)
 */
#ifndef VOLLY_CORE_VWP_H
#define VOLLY_CORE_VWP_H

#include "volly_base.h"
#include "volly_config.h"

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

/* Header flags */
#define VWP_FLAG_EDIT           (1u << 0) /* START: Voice Edit mode (selection attached) */
#define VWP_FLAG_SUBMIT_ARMED   (1u << 1) /* START/STOP: auto-submit armed */
#define VWP_FLAG_TRAILING_SPACE (1u << 2) /* START: append smart trailing space */
#define VWP_FLAG_TRAILING_SEND  (1u << 3) /* START: recognize trailing "send it" */
#define VWP_FLAG_PAUSED         (1u << 4) /* STOP: double-tap pause segment */
#define VWP_FLAG_DESKTOP_MIC    (1u << 5) /* START/FINAL: type straight into desktop cursor */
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
    VWP_MSG_PING      = 0x0E,
    VWP_MSG_PONG      = 0x0F,
    VWP_MSG_ERROR     = 0x10,
} VwpMsgType;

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
    uint8_t cleanup_mode;   /* VollyCleanupMode */
    char    model[64];
    char    primary_lang[16];
    char    secondary_lang[16];
    char    active_lang[16];
} VwpHelloMsg;

typedef struct {
    uint8_t  codec;            /* VwpCodecId */
    uint8_t  cleanup_mode;     /* VollyCleanupMode */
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
    uint8_t action;            /* VollyPipelineAction */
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

/* Clear heap fields of decoded messages */
void vwp_start_clear(VwpStartMsg *m);
void vwp_preview_clear(VwpPreviewMsg *m);
void vwp_final_clear(VwpFinalMsg *m);
void vwp_hist_data_clear(VwpHistDataMsg *m);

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

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_VWP_H */
