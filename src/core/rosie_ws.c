/* Pure C17 RFC 6455 Binary WebSocket Framing & Handshake Engine. */
#include "rosie_ws.h"
#include "rosie_base.h"
#include "rosie_vwp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Minimal pure-C17 SHA-1 (RFC 3174, strictly for RFC 6455 WebSocket Accept) ---------- */

typedef struct {
    uint32_t state[5];
    uint64_t count_bits;
    uint8_t  buf[64];
    size_t   buf_len;
} WsSha1;

static uint32_t rol32(uint32_t v, unsigned n) {
    return (v << n) | (v >> (32u - n));
}

static void sha1_block(WsSha1 *ctx, const uint8_t block[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) {
        w[i] = ((uint32_t)block[i * 4] << 24) |
               ((uint32_t)block[i * 4 + 1] << 16) |
               ((uint32_t)block[i * 4 + 2] << 8) |
               ((uint32_t)block[i * 4 + 3]);
    }
    for (int i = 16; i < 80; i++) {
        w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];

    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | ((~b) & d);           k = 0x5A827999u; }
        else if (i < 40) { f = b ^ c ^ d;                      k = 0x6ED9EBA1u; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d);    k = 0x8F1BBCDCu; }
        else             { f = b ^ c ^ d;                      k = 0xCA62C1D6u; }
        uint32_t tmp = rol32(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol32(b, 30);
        b = a;
        a = tmp;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
}

static void sha1_compute(const uint8_t *data, size_t len, uint8_t out[20]) {
    WsSha1 ctx;
    ctx.state[0]   = 0x67452301u;
    ctx.state[1]   = 0xEFCDAB89u;
    ctx.state[2]   = 0x98BADCFEu;
    ctx.state[3]   = 0x10325476u;
    ctx.state[4]   = 0xC3D2E1F0u;
    ctx.count_bits = (uint64_t)len * 8u;
    ctx.buf_len    = 0;

    size_t pos = 0;
    while (len - pos >= 64) {
        sha1_block(&ctx, data + pos);
        pos += 64;
    }
    size_t rem = len - pos;
    if (rem > 0) memcpy(ctx.buf, data + pos, rem);
    ctx.buf[rem++] = 0x80u;
    if (rem > 56) {
        memset(ctx.buf + rem, 0, 64 - rem);
        sha1_block(&ctx, ctx.buf);
        rem = 0;
    }
    memset(ctx.buf + rem, 0, 56 - rem);
    for (int i = 0; i < 8; i++) {
        ctx.buf[56 + i] = (uint8_t)((ctx.count_bits >> ((7 - i) * 8)) & 0xFFu);
    }
    sha1_block(&ctx, ctx.buf);

    for (int i = 0; i < 5; i++) {
        out[i * 4]     = (uint8_t)((ctx.state[i] >> 24) & 0xFFu);
        out[i * 4 + 1] = (uint8_t)((ctx.state[i] >> 16) & 0xFFu);
        out[i * 4 + 2] = (uint8_t)((ctx.state[i] >> 8) & 0xFFu);
        out[i * 4 + 3] = (uint8_t)(ctx.state[i] & 0xFFu);
    }
}

static size_t base64_encode(const uint8_t *in, size_t len, char *out, size_t out_cap) {
    static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t need = ((len + 2u) / 3u) * 4u;
    if (out_cap <= need) return 0;
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) |
                     ((i + 1 < len ? (uint32_t)in[i + 1] : 0u) << 8) |
                     (i + 2 < len ? (uint32_t)in[i + 2] : 0u);
        out[o++] = kB64[(v >> 18) & 0x3Fu];
        out[o++] = kB64[(v >> 12) & 0x3Fu];
        out[o++] = (i + 1 < len) ? kB64[(v >> 6) & 0x3Fu] : '=';
        out[o++] = (i + 2 < len) ? kB64[v & 0x3Fu] : '=';
    }
    out[o] = '\0';
    return o;
}

bool rosie_ws_compute_accept(const char *sec_ws_key, char *out_accept, size_t out_cap) {
    if (!sec_ws_key || !*sec_ws_key || !out_accept || out_cap < 29) return false;
    static const char kGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    size_t klen = strlen(sec_ws_key);
    if (klen > 128) return false;
    char combo[200];
    memcpy(combo, sec_ws_key, klen);
    memcpy(combo + klen, kGuid, sizeof(kGuid) - 1);
    uint8_t sha[20];
    sha1_compute((const uint8_t *)combo, klen + sizeof(kGuid) - 1, sha);
    return base64_encode(sha, sizeof(sha), out_accept, out_cap) == 28;
}

/* ---------- Incremental RFC 6455 Frame Reader ---------- */

void rosie_ws_reader_init(RosieWsReader *r, bool expect_masked) {
    if (!r) return;
    memset(r, 0, sizeof(*r));
    r->expect_masked = expect_masked;
}

void rosie_ws_reader_clear(RosieWsReader *r) {
    if (!r) return;
    free(r->rx_buf);
    free(r->msg_buf);
    memset(r, 0, sizeof(*r));
}

static bool ensure_cap(uint8_t **buf, size_t *cap, size_t need) {
    if (need <= *cap) return true;
    if (need > VWP_MAX_FRAME_BYTES + 64u) return false;
    size_t next = *cap ? (*cap * 2u) : 2048u;
    while (next < need) next *= 2u;
    if (next > VWP_MAX_FRAME_BYTES + 64u) next = need;
    uint8_t *nb = (uint8_t *)realloc(*buf, next);
    if (!nb) return false;
    *buf = nb;
    *cap = next;
    return true;
}

bool rosie_ws_reader_push(RosieWsReader *r, const uint8_t *data, size_t len) {
    if (!r || (!data && len > 0)) return false;
    if (len == 0) return true;
    const size_t max_rx = VWP_MAX_FRAME_BYTES + 14u;
    if (r->rx_len > max_rx || len > max_rx - r->rx_len) return false;
    if (!ensure_cap(&r->rx_buf, &r->rx_cap, r->rx_len + len)) return false;
    memcpy(r->rx_buf + r->rx_len, data, len);
    r->rx_len += len;
    return true;
}

/* Store per-message fragment count in the 2 unused tail bytes of ctrl_buf (RFC 6455 control
 * payloads are <= 125 bytes), preventing zero-length CONT DoS without changing struct ABI. */
#define ROSIE_WS_MAX_FRAGMENTS 1024u

static uint16_t ws_frag_count_get(const RosieWsReader *r) {
    return (uint16_t)((uint16_t)r->ctrl_buf[126] | ((uint16_t)r->ctrl_buf[127] << 8));
}

static void ws_frag_count_set(RosieWsReader *r, uint16_t v) {
    r->ctrl_buf[126] = (uint8_t)(v & 0xFFu);
    r->ctrl_buf[127] = (uint8_t)((v >> 8) & 0xFFu);
}

static void consume_rx(RosieWsReader *r, size_t n) {
    if (n >= r->rx_len) {
        r->rx_len = 0;
        return;
    }
    memmove(r->rx_buf, r->rx_buf + n, r->rx_len - n);
    r->rx_len -= n;
}

RosieWsEvent rosie_ws_reader_next(RosieWsReader *r) {
    if (!r) return ROSIE_WS_MSG_ERR;

    for (;;) {
        if (r->rx_len < 2) return ROSIE_WS_MSG_NONE;

        uint8_t b0     = r->rx_buf[0];
        uint8_t b1     = r->rx_buf[1];
        bool    fin    = (b0 & 0x80u) != 0;
        uint8_t opcode = b0 & 0x0Fu;
        bool    masked = (b1 & 0x80u) != 0;
        uint64_t plen  = (uint64_t)(b1 & 0x7Fu);
        size_t   hdr   = 2;

        if ((b0 & 0x70u) != 0) return ROSIE_WS_MSG_ERR; /* RSV bits unsupported */
        if (masked != r->expect_masked) return ROSIE_WS_MSG_ERR;

        if (plen == 126u) {
            if (r->rx_len < 4) return ROSIE_WS_MSG_NONE;
            plen = ((uint64_t)r->rx_buf[2] << 8) | (uint64_t)r->rx_buf[3];
            hdr  = 4;
        } else if (plen == 127u) {
            if (r->rx_len < 10) return ROSIE_WS_MSG_NONE;
            plen = 0;
            for (int i = 0; i < 8; i++) plen = (plen << 8) | (uint64_t)r->rx_buf[2 + i];
            hdr = 10;
        }
        if (plen > VWP_MAX_FRAME_BYTES) return ROSIE_WS_MSG_ERR;

        uint8_t mask_key[4] = {0, 0, 0, 0};
        if (masked) {
            if (r->rx_len < hdr + 4) return ROSIE_WS_MSG_NONE;
            memcpy(mask_key, r->rx_buf + hdr, 4);
            hdr += 4;
        }
        if (r->rx_len < hdr + (size_t)plen) return ROSIE_WS_MSG_NONE;

        const uint8_t *payload = r->rx_buf + hdr;
        size_t         p_len   = (size_t)plen;

        /* Control frames (RFC 6455 §5.5: fin must be 1, payload <= 125 bytes) */
        if ((opcode & 0x08u) != 0) {
            if (!fin || p_len > 125) return ROSIE_WS_MSG_ERR;
            for (size_t i = 0; i < p_len; i++) {
                r->ctrl_buf[i] = masked ? (uint8_t)(payload[i] ^ mask_key[i & 3u]) : payload[i];
            }
            r->ctrl_len = p_len;
            consume_rx(r, hdr + p_len);
            if (opcode == ROSIE_WS_OP_CLOSE) return ROSIE_WS_MSG_CLOSE;
            if (opcode == ROSIE_WS_OP_PING)  return ROSIE_WS_MSG_PING;
            if (opcode == ROSIE_WS_OP_PONG)  return ROSIE_WS_MSG_PONG;
            return ROSIE_WS_MSG_ERR;
        }

        /* Data frames (BINARY + optional TEXT when allow_text=true + continuations) */
        if (opcode == ROSIE_WS_OP_BINARY) {
            if (r->in_frag) return ROSIE_WS_MSG_ERR;
            r->msg_len = 0;
            r->frag_is_text = false;
            ws_frag_count_set(r, 1u);
        } else if (opcode == ROSIE_WS_OP_TEXT && r->allow_text) {
            if (r->in_frag) return ROSIE_WS_MSG_ERR;
            r->msg_len = 0;
            r->frag_is_text = true;
            ws_frag_count_set(r, 1u);
        } else if (opcode == ROSIE_WS_OP_CONT) {
            if (!r->in_frag) return ROSIE_WS_MSG_ERR;
            uint16_t fc = ws_frag_count_get(r);
            if (fc >= ROSIE_WS_MAX_FRAGMENTS) return ROSIE_WS_MSG_ERR;
            ws_frag_count_set(r, (uint16_t)(fc + 1u));
        } else {
            return ROSIE_WS_MSG_ERR; /* Disallowed opcode */
        }

        if (r->msg_len > VWP_MAX_FRAME_BYTES || p_len > VWP_MAX_FRAME_BYTES - r->msg_len) {
            return ROSIE_WS_MSG_ERR;
        }
        if (p_len > 0) {
            if (!ensure_cap(&r->msg_buf, &r->msg_cap, r->msg_len + p_len)) return ROSIE_WS_MSG_ERR;
            uint8_t *dst = r->msg_buf + r->msg_len;
            if (masked) {
                for (size_t i = 0; i < p_len; i++) dst[i] = (uint8_t)(payload[i] ^ mask_key[i & 3u]);
            } else {
                memcpy(dst, payload, p_len);
            }
            r->msg_len += p_len;
        }
        consume_rx(r, hdr + p_len);

        if (fin) {
            r->in_frag = false;
            ws_frag_count_set(r, 0u);
            return r->frag_is_text ? ROSIE_WS_MSG_TEXT : ROSIE_WS_MSG_BINARY;
        }
        r->in_frag = true;
    }
}

RosieWsEvent rosie_ws_poll_read(RosieTlsConn *conn, RosieWsReader *r) {
    if (!conn || !r) return ROSIE_WS_MSG_ERR;

    /* First drain any frame already buffered in rx_buf */
    RosieWsEvent ev = rosie_ws_reader_next(r);
    if (ev != ROSIE_WS_MSG_NONE) return ev;

    uint8_t tmp[4096];
    for (int iter = 0; iter < 16; iter++) {
        int rc = rosie_tls_read(conn, tmp, sizeof(tmp));
        if (rc > 0) {
            if (!rosie_ws_reader_push(r, tmp, (size_t)rc)) return ROSIE_WS_MSG_ERR;
            ev = rosie_ws_reader_next(r);
            if (ev != ROSIE_WS_MSG_NONE) return ev;
            continue;
        }
        if (rc == 0) return ROSIE_WS_MSG_CLOSE;
        if (rc == ROSIE_TLS_WANT_READ || rc == ROSIE_TLS_WANT_WRITE) return ROSIE_WS_MSG_NONE;
        return ROSIE_WS_MSG_ERR;
    }
    return ROSIE_WS_MSG_NONE;
}

/* ---------- Frame Encoder & Sender ---------- */

size_t rosie_ws_encode_frame(
    uint8_t       *dst,
    size_t         dst_cap,
    uint8_t        opcode,
    bool           mask,
    const uint8_t *payload,
    size_t         payload_len
) {
    if (!dst || (payload_len > 0 && !payload) || payload_len > VWP_MAX_FRAME_BYTES) return 0;

    size_t hdr = 2;
    if (payload_len >= 126 && payload_len <= 65535) hdr += 2;
    else if (payload_len > 65535)                   hdr += 8;
    if (mask) hdr += 4;

    if (dst_cap < hdr + payload_len) return 0;

    dst[0] = (uint8_t)(0x80u | (opcode & 0x0Fu));
    size_t pos = 2;
    if (payload_len < 126) {
        dst[1] = (uint8_t)((mask ? 0x80u : 0x00u) | (uint8_t)payload_len);
    } else if (payload_len <= 65535) {
        dst[1] = (uint8_t)((mask ? 0x80u : 0x00u) | 126u);
        dst[2] = (uint8_t)((payload_len >> 8) & 0xFFu);
        dst[3] = (uint8_t)(payload_len & 0xFFu);
        pos = 4;
    } else {
        dst[1] = (uint8_t)((mask ? 0x80u : 0x00u) | 127u);
        uint64_t pl = (uint64_t)payload_len;
        for (int i = 0; i < 8; i++) dst[2 + i] = (uint8_t)((pl >> ((7 - i) * 8)) & 0xFFu);
        pos = 10;
    }

    if (mask) {
        uint8_t mk[4] = {0, 0, 0, 0};
        if (!rosie_tls_random_bytes(mk, sizeof(mk))) return 0;
        memcpy(dst + pos, mk, 4);
        pos += 4;
        for (size_t i = 0; i < payload_len; i++) {
            dst[pos + i] = (uint8_t)(payload[i] ^ mk[i & 3u]);
        }
    } else if (payload_len > 0) {
        memcpy(dst + pos, payload, payload_len);
    }
    return pos + payload_len;
}

bool rosie_ws_send_frame(
    RosieTlsConn  *conn,
    uint8_t        opcode,
    bool           is_client,
    const uint8_t *payload,
    size_t         payload_len,
    int            timeout_ms
) {
    if (!conn) return false;
    size_t max_len = payload_len + 16u;
    uint8_t stack_buf[1536];
    uint8_t *buf = (max_len <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(max_len);
    if (!buf) return false;

    size_t n = rosie_ws_encode_frame(buf, max_len, opcode, is_client, payload, payload_len);
    bool ok = (n > 0) && rosie_tls_write_all(conn, buf, n, timeout_ms);
    if (buf != stack_buf) free(buf);
    return ok;
}

/* ---------- HTTP/1.1 WebSocket Upgrade Handshake ---------- */

static bool extract_http_header(const char *headers, const char *name, char *out, size_t out_cap) {
    size_t nlen = strlen(name);
    const char *p = headers;
    while (p && *p) {
        const char *eol = strstr(p, "\r\n");
        size_t llen = eol ? (size_t)(eol - p) : strlen(p);
        if (llen > nlen + 1) {
            bool match = true;
            for (size_t i = 0; i < nlen; i++) {
                if (tolower((unsigned char)p[i]) != tolower((unsigned char)name[i])) {
                    match = false;
                    break;
                }
            }
            if (match && p[nlen] == ':') {
                const char *val = p + nlen + 1;
                size_t rem = llen - (nlen + 1);
                while (rem > 0 && (*val == ' ' || *val == '\t')) { val++; rem--; }
                while (rem > 0 && (val[rem - 1] == ' ' || val[rem - 1] == '\t')) rem--;
                size_t copy = (rem < out_cap - 1) ? rem : (out_cap - 1);
                memcpy(out, val, copy);
                out[copy] = '\0';
                return true;
            }
        }
        if (!eol) break;
        p = eol + 2;
    }
    return false;
}

int rosie_ws_server_handshake_step(
    RosieTlsConn           *conn,
    RosieWsServerHandshake *hs,
    RosieWsReader          *reader
) {
    if (!conn || !hs || !reader) return -1;
    if (hs->done) return 1;

    while (hs->len < sizeof(hs->buf) - 1) {
        int rc = rosie_tls_read(conn, (uint8_t *)(hs->buf + hs->len), sizeof(hs->buf) - 1 - hs->len);
        if (rc > 0) {
            hs->len += (size_t)rc;
            hs->buf[hs->len] = '\0';
            char *end = strstr(hs->buf, "\r\n\r\n");
            if (!end) continue;

            size_t header_bytes = (size_t)(end - hs->buf) + 4u;
            *end = '\0';

            if (!rosie_str_starts_with(hs->buf, "GET ")) return -1;
            char upgrade[64] = "";
            char version[32] = "";
            if (!extract_http_header(hs->buf, "Upgrade", upgrade, sizeof(upgrade)) ||
                !rosie_str_ieq(upgrade, "websocket")) {
                return -1;
            }
            if (!extract_http_header(hs->buf, "Sec-WebSocket-Version", version, sizeof(version)) ||
                !rosie_str_eq(version, "13")) {
                return -1;
            }
            char key[128] = "";
            if (!extract_http_header(hs->buf, "Sec-WebSocket-Key", key, sizeof(key))) {
                return -1;
            }
            char accept[64] = "";
            if (!rosie_ws_compute_accept(key, accept, sizeof(accept))) return -1;

            char resp[256];
            int rlen = snprintf(
                resp, sizeof(resp),
                "HTTP/1.1 101 Switching Protocols\r\n"
                "Upgrade: websocket\r\n"
                "Connection: Upgrade\r\n"
                "Sec-WebSocket-Accept: %s\r\n\r\n",
                accept
            );
            if (rlen <= 0 || !rosie_tls_write_all(conn, (const uint8_t *)resp, (size_t)rlen, 3000)) {
                return -1;
            }

            /* Preserve any pipelined WebSocket frame bytes that arrived with the HTTP request */
            if (hs->len > header_bytes) {
                if (!rosie_ws_reader_push(reader, (const uint8_t *)(hs->buf + header_bytes),
                                          hs->len - header_bytes)) {
                    return -1;
                }
            }
            hs->done = true;
            return 1;
        }
        if (rc == ROSIE_TLS_WANT_READ || rc == ROSIE_TLS_WANT_WRITE) return 0;
        return -1;
    }
    return -1; /* HTTP header > 2 KiB */
}

static bool ws_http_token_safe(const char *s) {
    if (!s || !*s) return false;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        if (*p < 0x20u || *p == 0x7Fu || *p == ' ') return false;
    }
    return true;
}

bool rosie_ws_client_handshake(
    RosieTlsConn  *conn,
    const char    *host,
    int            port,
    const char    *path,
    RosieWsReader *reader,
    int            timeout_ms
) {
    if (!conn || !host || !reader) return false;
    if (timeout_ms <= 0) timeout_ms = 5000;
    const char *req_path = (path && *path) ? path : "/v1";
    if (!ws_http_token_safe(host) || !ws_http_token_safe(req_path)) return false;

    uint8_t nonce[16];
    if (!rosie_tls_random_bytes(nonce, sizeof(nonce))) return false;
    char ws_key[32];
    if (base64_encode(nonce, sizeof(nonce), ws_key, sizeof(ws_key)) == 0) return false;

    char expected_accept[64];
    if (!rosie_ws_compute_accept(ws_key, expected_accept, sizeof(expected_accept))) return false;

    char req[512];
    int req_len = snprintf(
        req, sizeof(req),
        "GET %s HTTP/1.1\r\n"
        "Host: %s:%d\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n",
        req_path, host, port, ws_key
    );
    if (req_len <= 0 || (size_t)req_len >= sizeof(req)) return false;
    if (!rosie_tls_write_all(conn, (const uint8_t *)req, (size_t)req_len, timeout_ms)) return false;

    char resp[2048];
    size_t rlen = 0;
    int64_t deadline = rosie_time_monotonic_us() + (int64_t)timeout_ms * 1000;
    char *end = NULL;
    while (!end && rlen < sizeof(resp) - 1) {
        int rc = rosie_tls_read(conn, (uint8_t *)(resp + rlen), sizeof(resp) - 1 - rlen);
        if (rc > 0) {
            rlen += (size_t)rc;
            resp[rlen] = '\0';
            end = strstr(resp, "\r\n\r\n");
            continue;
        }
        if (rc == ROSIE_TLS_WANT_READ || rc == ROSIE_TLS_WANT_WRITE) {
            int64_t rem_ms = (deadline - rosie_time_monotonic_us()) / 1000;
            if (rem_ms <= 0) return false;
            if (!rosie_sock_wait_io(rosie_tls_fd(conn), rc == ROSIE_TLS_WANT_READ,
                                    rc == ROSIE_TLS_WANT_WRITE, (int)rem_ms)) {
                return false;
            }
            continue;
        }
        return false;
    }
    if (!end) return false;

    size_t header_bytes = (size_t)(end - resp) + 4u;
    *end = '\0';
    if (!rosie_str_starts_with(resp, "HTTP/1.1 101 ")) return false;

    char got_accept[64] = "";
    if (!extract_http_header(resp, "Sec-WebSocket-Accept", got_accept, sizeof(got_accept))) {
        return false;
    }
    if (!rosie_str_eq(got_accept, expected_accept)) return false;

    if (rlen > header_bytes) {
        if (!rosie_ws_reader_push(reader, (const uint8_t *)(resp + header_bytes), rlen - header_bytes)) {
            return false;
        }
    }
    return true;
}
