/* Pure C17 RFC 6455 Binary WebSocket Framing & Handshake Engine over VollyTlsConn.
 *
 * Zero external WebSocket dependencies:
 *  - Built-in RFC 6455 SHA-1 + Base64 `Sec-WebSocket-Accept` computation
 *  - Server & Client HTTP/1.1 Upgrade handshake (non-blocking & blocking helpers)
 *  - Binary (0x02), Continuation (0x00), Close (0x08), Ping (0x09), Pong (0x0A) frames
 *  - Full RFC 6455 masking (clients mask outgoing frames; servers require & unmask client frames)
 *  - Non-blocking incremental frame reassembly buffer for multi-client poll()/WSAPoll() servers
 */
#ifndef VOLLY_CORE_WS_H
#define VOLLY_CORE_WS_H

#include "volly_tls.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VOLLY_WS_OP_CONT   0x00u
#define VOLLY_WS_OP_TEXT   0x01u
#define VOLLY_WS_OP_BINARY 0x02u
#define VOLLY_WS_OP_CLOSE  0x08u
#define VOLLY_WS_OP_PING   0x09u
#define VOLLY_WS_OP_PONG   0x0Au

typedef enum {
    VOLLY_WS_MSG_NONE   = 0, /* need more bytes (non-blocking) */
    VOLLY_WS_MSG_BINARY = 1, /* complete binary message in reader->msg */
    VOLLY_WS_MSG_PING   = 2, /* control ping payload in reader->ctrl */
    VOLLY_WS_MSG_PONG   = 3, /* control pong payload in reader->ctrl */
    VOLLY_WS_MSG_CLOSE  = 4, /* peer closed cleanly */
    VOLLY_WS_MSG_ERR    = -1,/* protocol / I/O error */
} VollyWsEvent;

typedef struct {
    bool     expect_masked; /* true on server, false on client */
    uint8_t *rx_buf;        /* raw stream ring/accumulation buffer */
    size_t   rx_len;
    size_t   rx_cap;
    uint8_t *msg_buf;       /* reassembled binary message payload */
    size_t   msg_len;
    size_t   msg_cap;
    bool     in_frag;
    uint8_t  ctrl_buf[128];
    size_t   ctrl_len;
} VollyWsReader;

/* Pure RFC 6455 helper: compute Base64(SHA-1(sec_ws_key + GUID)) into `out_accept` (>= 29 bytes). */
bool volly_ws_compute_accept(const char *sec_ws_key, char *out_accept, size_t out_cap);

/* Initialize / free incremental non-blocking WebSocket frame reader. */
void volly_ws_reader_init(VollyWsReader *r, bool expect_masked);
void volly_ws_reader_clear(VollyWsReader *r);

/* Feed raw bytes already read from transport (also used by unit tests) and pop next complete event. */
bool         volly_ws_reader_push(VollyWsReader *r, const uint8_t *data, size_t len);
VollyWsEvent volly_ws_reader_next(VollyWsReader *r);

/* Non-blocking pump: reads available TLS bytes into reader and returns next complete event. */
VollyWsEvent volly_ws_poll_read(VollyTlsConn *conn, VollyWsReader *r);

/* Encode a single RFC 6455 frame into a freshly allocated or caller-provided buffer.
 * Returns total encoded frame bytes, or 0 on error.
 */
size_t volly_ws_encode_frame(
    uint8_t       *dst,
    size_t         dst_cap,
    uint8_t        opcode,
    bool           mask,
    const uint8_t *payload,
    size_t         payload_len
);

/* Send a binary / pong / close frame over TLS (handles masking automatically for clients). */
bool volly_ws_send_frame(
    VollyTlsConn  *conn,
    uint8_t        opcode,
    bool           is_client,
    const uint8_t *payload,
    size_t         payload_len,
    int            timeout_ms
);

/* Server-side incremental HTTP Upgrade handshake buffer (non-blocking friendly). */
typedef struct {
    char   buf[2048];
    size_t len;
    bool   done;
} VollyWsServerHandshake;

/* Step server-side WS HTTP Upgrade over established TLS connection.
 * Returns 1 when upgraded (any leftover pipelined bytes are pushed into `reader`),
 * 0 when waiting for more bytes, -1 on invalid HTTP or I/O error.
 */
int volly_ws_server_handshake_step(
    VollyTlsConn           *conn,
    VollyWsServerHandshake *hs,
    VollyWsReader          *reader
);

/* Client-side blocking HTTP Upgrade handshake over established TLS connection. */
bool volly_ws_client_handshake(
    VollyTlsConn  *conn,
    const char    *host,
    int            port,
    const char    *path,
    VollyWsReader *reader,
    int            timeout_ms
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_WS_H */
