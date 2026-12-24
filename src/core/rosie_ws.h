/* Pure C17 RFC 6455 Binary WebSocket Framing & Handshake Engine over RosieTlsConn.
 *
 * Zero external WebSocket dependencies:
 *  - Built-in RFC 6455 SHA-1 + Base64 `Sec-WebSocket-Accept` computation
 *  - Server & Client HTTP/1.1 Upgrade handshake (non-blocking & blocking helpers)
 *  - Binary (0x02), Continuation (0x00), Close (0x08), Ping (0x09), Pong (0x0A) frames
 *  - Full RFC 6455 masking (clients mask outgoing frames; servers require & unmask client frames)
 *  - Non-blocking incremental frame reassembly buffer for multi-client poll()/WSAPoll() servers
 */
#ifndef ROSIE_CORE_WS_H
#define ROSIE_CORE_WS_H

#include "rosie_tls.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_WS_OP_CONT   0x00u
#define ROSIE_WS_OP_TEXT   0x01u
#define ROSIE_WS_OP_BINARY 0x02u
#define ROSIE_WS_OP_CLOSE  0x08u
#define ROSIE_WS_OP_PING   0x09u
#define ROSIE_WS_OP_PONG   0x0Au

typedef enum {
    ROSIE_WS_MSG_NONE   = 0, /* need more bytes (non-blocking) */
    ROSIE_WS_MSG_BINARY = 1, /* complete binary message in reader->msg */
    ROSIE_WS_MSG_PING   = 2, /* control ping payload in reader->ctrl */
    ROSIE_WS_MSG_PONG   = 3, /* control pong payload in reader->ctrl */
    ROSIE_WS_MSG_CLOSE  = 4, /* peer closed cleanly */
    ROSIE_WS_MSG_TEXT   = 5, /* complete UTF-8 text message (when reader->allow_text is true) */
    ROSIE_WS_MSG_ERR    = -1,/* protocol / I/O error */
} RosieWsEvent;

typedef struct {
    bool     expect_masked; /* true on server, false on client */
    bool     allow_text;    /* default false (strict binary VWP1); set true for JSON text WS */
    uint8_t *rx_buf;        /* raw stream ring/accumulation buffer */
    size_t   rx_len;
    size_t   rx_cap;
    uint8_t *msg_buf;       /* reassembled binary/text message payload */
    size_t   msg_len;
    size_t   msg_cap;
    bool     in_frag;
    bool     frag_is_text;
    uint8_t  ctrl_buf[128];
    size_t   ctrl_len;
} RosieWsReader;

/* Pure RFC 6455 helper: compute Base64(SHA-1(sec_ws_key + GUID)) into `out_accept` (>= 29 bytes). */
bool rosie_ws_compute_accept(const char *sec_ws_key, char *out_accept, size_t out_cap);

/* Initialize / free incremental non-blocking WebSocket frame reader. */
void rosie_ws_reader_init(RosieWsReader *r, bool expect_masked);
void rosie_ws_reader_clear(RosieWsReader *r);

/* Feed raw bytes already read from transport (also used by unit tests) and pop next complete event. */
bool         rosie_ws_reader_push(RosieWsReader *r, const uint8_t *data, size_t len);
RosieWsEvent rosie_ws_reader_next(RosieWsReader *r);

/* Non-blocking pump: reads available TLS bytes into reader and returns next complete event. */
RosieWsEvent rosie_ws_poll_read(RosieTlsConn *conn, RosieWsReader *r);

/* Encode a single RFC 6455 frame into a freshly allocated or caller-provided buffer.
 * Returns total encoded frame bytes, or 0 on error.
 */
size_t rosie_ws_encode_frame(
    uint8_t       *dst,
    size_t         dst_cap,
    uint8_t        opcode,
    bool           mask,
    const uint8_t *payload,
    size_t         payload_len
);

/* Send a binary / pong / close frame over TLS (handles masking automatically for clients). */
bool rosie_ws_send_frame(
    RosieTlsConn  *conn,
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
} RosieWsServerHandshake;

/* Step server-side WS HTTP Upgrade over established TLS connection.
 * Returns 1 when upgraded (any leftover pipelined bytes are pushed into `reader`),
 * 0 when waiting for more bytes, -1 on invalid HTTP or I/O error.
 */
int rosie_ws_server_handshake_step(
    RosieTlsConn           *conn,
    RosieWsServerHandshake *hs,
    RosieWsReader          *reader
);

/* Client-side blocking HTTP Upgrade handshake over established TLS connection. */
bool rosie_ws_client_handshake(
    RosieTlsConn  *conn,
    const char    *host,
    int            port,
    const char    *path,
    RosieWsReader *reader,
    int            timeout_ms
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WS_H */
