/* Pure C17 Zero-Bloat Local IoT Core implementation (`src/core/rosie_iot.c`).
 *
 * ZERO GLib, ZERO GTK, ZERO external library dependencies.
 * Portable across Linux/POSIX GCC and Windows MinGW (`-std=c17 -Wall -Wextra -Wpedantic`).
 */
#ifndef _WIN32
  #ifndef _POSIX_C_SOURCE
    #define _POSIX_C_SOURCE 200809L
  #endif
  #include <errno.h>
  #include <fcntl.h>
  #include <netdb.h>
  #include <poll.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <sys/types.h>
  #include <sys/wait.h>
  #include <unistd.h>
#else
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  #include <windows.h>
#endif

#include "core/rosie_iot.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Upper bound on decoded MQTT Remaining Length so oversized varints fail immediately
 * without waiting for megabytes of input. */
#define ROSIE_MQTT_MAX_REMAINING_LEN 4096u
#define ROSIE_IOT_MAX_TOKENS         16u
#define ROSIE_IOT_TOKEN_CAP          48u

/* ---------- Small Internal String & Buffer Helpers ---------- */

static char ascii_tolower_ch(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (ascii_tolower_ch(*a) != ascii_tolower_ch(*b)) return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static const char *skip_ws(const char *p) {
    while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++;
    return p;
}

/* Copy `src` trimmed of leading/trailing ASCII whitespace into `out`. */
static size_t copy_trimmed(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return 0u;
    out[0] = '\0';
    if (!src) return 0u;
    const char *s = skip_ws(src);
    size_t len = strlen(s);
    while (len > 0u &&
           (s[len - 1u] == ' ' || s[len - 1u] == '\t' ||
            s[len - 1u] == '\r' || s[len - 1u] == '\n')) {
        len--;
    }
    if (len >= cap) len = cap - 1u;
    if (len > 0u) memcpy(out, s, len);
    out[len] = '\0';
    return len;
}

/* Bounded stack-buffer JSON writer (zero heap allocations). */
typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
    bool   overflow;
} JsonBuf;

static void jbuf_init(JsonBuf *jb, char *buf, size_t cap) {
    jb->buf      = buf;
    jb->cap      = cap;
    jb->len      = 0u;
    jb->overflow = (buf == NULL || cap == 0u);
    if (!jb->overflow) jb->buf[0] = '\0';
}

static void jbuf_putc(JsonBuf *jb, char c) {
    if (jb->overflow) return;
    if (jb->len + 1u >= jb->cap) {
        jb->overflow = true;
        return;
    }
    jb->buf[jb->len++] = c;
    jb->buf[jb->len]   = '\0';
}

static void jbuf_puts(JsonBuf *jb, const char *s) {
    if (!s || jb->overflow) return;
    size_t n = strlen(s);
    if (jb->len + n >= jb->cap) {
        jb->overflow = true;
        return;
    }
    memcpy(jb->buf + jb->len, s, n);
    jb->len += n;
    jb->buf[jb->len] = '\0';
}

static void jbuf_put_u32(JsonBuf *jb, uint32_t v) {
    char tmp[16];
    int n = snprintf(tmp, sizeof(tmp), "%u", (unsigned int)v);
    if (n <= 0 || (size_t)n >= sizeof(tmp)) {
        jb->overflow = true;
        return;
    }
    jbuf_puts(jb, tmp);
}

static void jbuf_put_json_str(JsonBuf *jb, const char *raw) {
    jbuf_putc(jb, '"');
    if (raw) {
        for (const unsigned char *p = (const unsigned char *)raw; *p; p++) {
            unsigned char c = *p;
            if (c == '"')       jbuf_puts(jb, "\\\"");
            else if (c == '\\') jbuf_puts(jb, "\\\\");
            else if (c == '\n') jbuf_puts(jb, "\\n");
            else if (c == '\r') jbuf_puts(jb, "\\r");
            else if (c == '\t') jbuf_puts(jb, "\\t");
            else if (c < 0x20u) {
                char esc[8];
                snprintf(esc, sizeof(esc), "\\u%04x", (unsigned int)c);
                jbuf_puts(jb, esc);
            } else {
                jbuf_putc(jb, (char)c);
            }
        }
    }
    jbuf_putc(jb, '"');
}

/* ---------- 1. Pure-C17 MQTT 3.1.1 Packet Codec ---------- */

static uint16_t read_be16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void write_be16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFFu);
    p[1] = (uint8_t)(v & 0xFFu);
}

/* Encode MQTT 3.1.1 Remaining Length variable byte integer (1..4 bytes). */
static size_t mqtt_encode_varint(size_t val, uint8_t out[4]) {
    if (val > 268435455u) return 0u;
    size_t n = 0u;
    do {
        uint8_t b = (uint8_t)(val % 128u);
        val /= 128u;
        if (val > 0u) b |= 0x80u;
        out[n++] = b;
    } while (val > 0u);
    return n;
}

/* Validate MQTT 3.1.1 UTF-8 string (MQTT-1.5.3: valid UTF-8, no NUL, no UTF-16 surrogates). */
static bool mqtt_utf8_valid(const uint8_t *s, size_t n) {
    size_t i = 0u;
    while (i < n) {
        uint8_t c = s[i];
        if (c == 0x00u) return false; /* U+0000 forbidden in MQTT UTF-8 strings */
        if (c < 0x80u) {
            i += 1u;
        } else if ((c & 0xE0u) == 0xC0u) {
            if (i + 1u >= n) return false;
            uint8_t c1 = s[i + 1u];
            if ((c1 & 0xC0u) != 0x80u) return false;
            uint32_t cp = ((uint32_t)(c & 0x1Fu) << 6) | (uint32_t)(c1 & 0x3Fu);
            if (cp < 0x80u) return false; /* overlong */
            i += 2u;
        } else if ((c & 0xF0u) == 0xE0u) {
            if (i + 2u >= n) return false;
            uint8_t c1 = s[i + 1u], c2 = s[i + 2u];
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u) return false;
            uint32_t cp = ((uint32_t)(c & 0x0Fu) << 12) |
                          ((uint32_t)(c1 & 0x3Fu) << 6) |
                          (uint32_t)(c2 & 0x3Fu);
            if (cp < 0x800u || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
            i += 3u;
        } else if ((c & 0xF8u) == 0xF0u) {
            if (i + 3u >= n) return false;
            uint8_t c1 = s[i + 1u], c2 = s[i + 2u], c3 = s[i + 3u];
            if ((c1 & 0xC0u) != 0x80u || (c2 & 0xC0u) != 0x80u || (c3 & 0xC0u) != 0x80u) {
                return false;
            }
            uint32_t cp = ((uint32_t)(c & 0x07u) << 18) |
                          ((uint32_t)(c1 & 0x3Fu) << 12) |
                          ((uint32_t)(c2 & 0x3Fu) << 6) |
                          (uint32_t)(c3 & 0x3Fu);
            if (cp < 0x10000u || cp > 0x10FFFFu) return false;
            i += 4u;
        } else {
            return false;
        }
    }
    return true;
}

static bool mqtt_write_str(uint8_t *out, size_t cap, size_t *pos, const char *s, size_t slen) {
    if (slen > 65535u || *pos + 2u + slen > cap) return false;
    write_be16(out + *pos, (uint16_t)slen);
    *pos += 2u;
    if (slen > 0u) {
        memcpy(out + *pos, s, slen);
        *pos += slen;
    }
    return true;
}

size_t rosie_mqtt_encode_connect(const char *client_id,
                                 const char *user_opt,
                                 const char *pass_opt,
                                 uint16_t keepalive_s,
                                 uint8_t *out,
                                 size_t cap) {
    if (!client_id || !out) return 0u;
    const bool has_user = (user_opt != NULL && user_opt[0] != '\0');
    const bool has_pass = (pass_opt != NULL && pass_opt[0] != '\0');
    /* MQTT-3.1.2-22: Password flag cannot be set without User Name flag. */
    if (has_pass && !has_user) return 0u;

    const size_t cid_len  = strlen(client_id);
    const size_t user_len = has_user ? strlen(user_opt) : 0u;
    const size_t pass_len = has_pass ? strlen(pass_opt) : 0u;
    if (cid_len > 65535u || user_len > 65535u || pass_len > 65535u) return 0u;

    if (!mqtt_utf8_valid((const uint8_t *)client_id, cid_len)) return 0u;
    if (has_user && !mqtt_utf8_valid((const uint8_t *)user_opt, user_len)) return 0u;

    /* Variable header (10 bytes): [0x00, 0x04, 'M','Q','T','T', 0x04, flags, keepalive(2)] */
    size_t rem_len = 10u + 2u + cid_len;
    if (has_user) rem_len += 2u + user_len;
    if (has_pass) rem_len += 2u + pass_len;

    uint8_t varint[4];
    size_t vlen = mqtt_encode_varint(rem_len, varint);
    if (vlen == 0u) return 0u;

    size_t total = 1u + vlen + rem_len;
    if (total > cap) return 0u;

    size_t pos = 0u;
    out[pos++] = (uint8_t)((ROSIE_MQTT_CONNECT << 4) | 0x00u);
    memcpy(out + pos, varint, vlen);
    pos += vlen;

    /* Protocol Name "MQTT" + Level 4 (3.1.1) */
    out[pos++] = 0x00u;
    out[pos++] = 0x04u;
    out[pos++] = 'M';
    out[pos++] = 'Q';
    out[pos++] = 'T';
    out[pos++] = 'T';
    out[pos++] = 0x04u;

    uint8_t cflags = 0x02u; /* Clean Session */
    if (has_user) cflags |= 0x80u;
    if (has_pass) cflags |= 0x40u;
    out[pos++] = cflags;

    write_be16(out + pos, keepalive_s);
    pos += 2u;

    if (!mqtt_write_str(out, cap, &pos, client_id, cid_len)) return 0u;
    if (has_user && !mqtt_write_str(out, cap, &pos, user_opt, user_len)) return 0u;
    if (has_pass && !mqtt_write_str(out, cap, &pos, pass_opt, pass_len)) return 0u;

    return pos;
}

size_t rosie_mqtt_encode_publish(const char *topic,
                                 const uint8_t *payload,
                                 size_t payload_len,
                                 bool retain,
                                 uint8_t *out,
                                 size_t cap) {
    if (!topic || !topic[0] || !out) return 0u;
    if (payload_len > 0u && !payload) return 0u;

    const size_t tlen = strlen(topic);
    if (tlen > 65535u) return 0u;
    /* MQTT-3.3.2-2: PUBLISH topic name must not contain wildcard characters '+' or '#'. */
    if (strchr(topic, '+') != NULL || strchr(topic, '#') != NULL) return 0u;
    if (!mqtt_utf8_valid((const uint8_t *)topic, tlen)) return 0u;
    if (payload_len > 268435455u - (2u + tlen)) return 0u;

    const size_t rem_len = 2u + tlen + payload_len;
    uint8_t varint[4];
    const size_t vlen = mqtt_encode_varint(rem_len, varint);
    if (vlen == 0u) return 0u;

    const size_t total = 1u + vlen + rem_len;
    if (total > cap) return 0u;

    size_t pos = 0u;
    out[pos++] = (uint8_t)((ROSIE_MQTT_PUBLISH << 4) | (retain ? 0x01u : 0x00u));
    memcpy(out + pos, varint, vlen);
    pos += vlen;

    if (!mqtt_write_str(out, cap, &pos, topic, tlen)) return 0u;
    if (payload_len > 0u) {
        memcpy(out + pos, payload, payload_len);
        pos += payload_len;
    }
    return pos;
}

size_t rosie_mqtt_encode_subscribe(uint16_t packet_id,
                                   const char *topic_filter,
                                   uint8_t *out,
                                   size_t cap) {
    if (packet_id == 0u || !topic_filter || !topic_filter[0] || !out) return 0u;

    const size_t flen = strlen(topic_filter);
    if (flen > 65535u) return 0u;
    if (!mqtt_utf8_valid((const uint8_t *)topic_filter, flen)) return 0u;

    /* 2 (packet_id) + 2 (filter len) + flen + 1 (requested QoS 0) */
    const size_t rem_len = 2u + 2u + flen + 1u;
    uint8_t varint[4];
    const size_t vlen = mqtt_encode_varint(rem_len, varint);
    if (vlen == 0u) return 0u;

    const size_t total = 1u + vlen + rem_len;
    if (total > cap) return 0u;

    size_t pos = 0u;
    /* MQTT-3.8.1-1: SUBSCRIBE fixed header flags MUST be 0b0010 (0x02). */
    out[pos++] = (uint8_t)((ROSIE_MQTT_SUBSCRIBE << 4) | 0x02u);
    memcpy(out + pos, varint, vlen);
    pos += vlen;

    write_be16(out + pos, packet_id);
    pos += 2u;

    if (!mqtt_write_str(out, cap, &pos, topic_filter, flen)) return 0u;
    out[pos++] = 0x00u; /* Requested QoS 0 */
    return pos;
}

size_t rosie_mqtt_encode_pingreq(uint8_t *out, size_t cap) {
    if (!out || cap < 2u) return 0u;
    out[0] = (uint8_t)((ROSIE_MQTT_PINGREQ << 4) | 0x00u);
    out[1] = 0x00u;
    return 2u;
}

size_t rosie_mqtt_encode_disconnect(uint8_t *out, size_t cap) {
    if (!out || cap < 2u) return 0u;
    out[0] = (uint8_t)((ROSIE_MQTT_DISCONNECT << 4) | 0x00u);
    out[1] = 0x00u;
    return 2u;
}

/* Helper to validate and skip a length-prefixed MQTT field (UTF-8 or binary). */
static bool mqtt_consume_field(const uint8_t *body,
                               size_t body_len,
                               size_t *cursor,
                               bool check_utf8) {
    if (*cursor + 2u > body_len) return false;
    uint16_t flen = read_be16(body + *cursor);
    *cursor += 2u;
    if (*cursor + (size_t)flen > body_len) return false;
    if (check_utf8 && !mqtt_utf8_valid(body + *cursor, (size_t)flen)) return false;
    *cursor += (size_t)flen;
    return true;
}

static bool mqtt_decode_connect_body(const uint8_t *body, size_t body_len) {
    if (body_len < 10u) return false;
    if (read_be16(body) != 4u || memcmp(body + 2, "MQTT", 4u) != 0) return false;
    if (body[6] != 0x04u) return false; /* Protocol level 3.1.1 */

    uint8_t cflags = body[7];
    if ((cflags & 0x01u) != 0u) return false; /* Reserved bit MUST be 0 */
    bool will_flag = (cflags & 0x04u) != 0u;
    uint8_t will_qos = (uint8_t)((cflags >> 3) & 0x03u);
    bool will_retain = (cflags & 0x20u) != 0u;
    bool pass_flag = (cflags & 0x40u) != 0u;
    bool user_flag = (cflags & 0x80u) != 0u;

    if (!will_flag && (will_qos != 0u || will_retain)) return false;
    if (will_qos == 3u) return false;
    if (pass_flag && !user_flag) return false;

    size_t cursor = 10u;
    if (!mqtt_consume_field(body, body_len, &cursor, true)) return false; /* Client ID */
    if (will_flag) {
        if (!mqtt_consume_field(body, body_len, &cursor, true)) return false;  /* Will Topic */
        if (!mqtt_consume_field(body, body_len, &cursor, false)) return false; /* Will Msg */
    }
    if (user_flag && !mqtt_consume_field(body, body_len, &cursor, true)) return false;
    if (pass_flag && !mqtt_consume_field(body, body_len, &cursor, false)) return false;

    return cursor == body_len;
}

static bool mqtt_decode_publish_body(const uint8_t *body,
                                     size_t body_len,
                                     uint8_t flags,
                                     RosieMqttPacket *out) {
    uint8_t qos = (uint8_t)((flags >> 1) & 0x03u);
    if (qos == 3u) return false;
    if (qos == 0u && (flags & 0x08u) != 0u) return false; /* DUP must be 0 for QoS 0 */

    if (body_len < 2u) return false;
    uint16_t tlen = read_be16(body);
    if (tlen == 0u || 2u + (size_t)tlen > body_len) return false;
    if ((size_t)tlen >= sizeof(out->topic)) return false;
    if (!mqtt_utf8_valid(body + 2u, (size_t)tlen)) return false;
    /* MQTT-3.3.2-2: PUBLISH topic name MUST NOT contain wildcard characters '+' or '#'. */
    if (memchr(body + 2u, '+', (size_t)tlen) != NULL ||
        memchr(body + 2u, '#', (size_t)tlen) != NULL) {
        return false;
    }

    memcpy(out->topic, body + 2u, (size_t)tlen);
    out->topic[tlen] = '\0';

    size_t cursor = 2u + (size_t)tlen;
    if (qos > 0u) {
        if (cursor + 2u > body_len) return false;
        out->packet_id = read_be16(body + cursor);
        if (out->packet_id == 0u) return false;
        cursor += 2u;
    }

    size_t plen = body_len - cursor;
    if (plen > sizeof(out->payload)) return false;
    if (plen > 0u) memcpy(out->payload, body + cursor, plen);
    out->payload_len = plen;
    return true;
}

static bool mqtt_decode_subscribe_body(const uint8_t *body,
                                       size_t body_len,
                                       bool has_qos,
                                       RosieMqttPacket *out) {
    if (body_len < (has_qos ? 6u : 5u)) return false;
    out->packet_id = read_be16(body);
    if (out->packet_id == 0u) return false;

    size_t cursor = 2u;
    bool first = true;
    while (cursor < body_len) {
        if (cursor + 2u > body_len) return false;
        uint16_t flen = read_be16(body + cursor);
        cursor += 2u;
        size_t need = (size_t)flen + (has_qos ? 1u : 0u);
        if (flen == 0u || cursor + need > body_len) return false;
        if (!mqtt_utf8_valid(body + cursor, (size_t)flen)) return false;

        if (first) {
            if ((size_t)flen >= sizeof(out->topic)) return false;
            memcpy(out->topic, body + cursor, (size_t)flen);
            out->topic[flen] = '\0';
            first = false;
        }
        cursor += (size_t)flen;

        if (has_qos) {
            if (body[cursor] > 2u) return false; /* Reserved QoS bits set */
            cursor += 1u;
        }
    }
    return !first;
}

int rosie_mqtt_decode(const uint8_t *buf, size_t len, RosieMqttPacket *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    if (!buf) return -1;
    if (len == 0u) return 0;

    const uint8_t ptype = (uint8_t)(buf[0] >> 4);
    const uint8_t flags = (uint8_t)(buf[0] & 0x0Fu);
    if (ptype == 0u || ptype == 15u) return -1;

    /* Validate fixed-header flags early before reading body bytes. */
    switch (ptype) {
    case ROSIE_MQTT_CONNECT:
    case ROSIE_MQTT_CONNACK:
    case ROSIE_MQTT_PUBACK:
    case ROSIE_MQTT_PUBREC:
    case ROSIE_MQTT_PUBCOMP:
    case ROSIE_MQTT_SUBACK:
    case ROSIE_MQTT_UNSUBACK:
    case ROSIE_MQTT_PINGREQ:
    case ROSIE_MQTT_PINGRESP:
    case ROSIE_MQTT_DISCONNECT:
        if (flags != 0x00u) return -1;
        break;
    case ROSIE_MQTT_PUBREL:
    case ROSIE_MQTT_SUBSCRIBE:
    case ROSIE_MQTT_UNSUBSCRIBE:
        if (flags != 0x02u) return -1;
        break;
    case ROSIE_MQTT_PUBLISH:
        if (((flags >> 1) & 0x03u) == 3u) return -1;
        break;
    default:
        return -1;
    }

    /* Decode Remaining Length varint (1..4 bytes). */
    size_t pos        = 1u;
    size_t rem_len    = 0u;
    size_t multiplier = 1u;
    size_t vbytes     = 0u;

    for (;;) {
        if (pos >= len) return 0; /* Need more header bytes */
        uint8_t encoded = buf[pos++];
        vbytes++;

        /* Reject >4-byte varint or non-canonical trailing 0x00 byte. */
        if (vbytes == 4u && (encoded & 0x80u) != 0u) return -1;
        if (vbytes > 1u && encoded == 0x00u) return -1;

        rem_len += (size_t)(encoded & 0x7Fu) * multiplier;
        if (rem_len > ROSIE_MQTT_MAX_REMAINING_LEN) return -1;

        if ((encoded & 0x80u) == 0u) break;
        multiplier *= 128u;
    }

    /* Validate fixed-size packet remaining lengths before waiting for body bytes. */
    if ((ptype == ROSIE_MQTT_PINGREQ || ptype == ROSIE_MQTT_PINGRESP ||
         ptype == ROSIE_MQTT_DISCONNECT) && rem_len != 0u) {
        return -1;
    }
    if ((ptype == ROSIE_MQTT_CONNACK || ptype == ROSIE_MQTT_PUBACK ||
         ptype == ROSIE_MQTT_PUBREC || ptype == ROSIE_MQTT_PUBREL ||
         ptype == ROSIE_MQTT_PUBCOMP || ptype == ROSIE_MQTT_UNSUBACK) && rem_len != 2u) {
        return -1;
    }

    const size_t total = pos + rem_len;
    if (len < total) return 0; /* Need more body bytes */

    const uint8_t *body = buf + pos;
    bool ok = false;

    switch (ptype) {
    case ROSIE_MQTT_CONNECT:
        ok = mqtt_decode_connect_body(body, rem_len);
        break;
    case ROSIE_MQTT_CONNACK:
        ok = ((body[0] & 0xFEu) == 0x00u);
        if (ok) out->connack_rc = body[1];
        break;
    case ROSIE_MQTT_PUBLISH:
        ok = mqtt_decode_publish_body(body, rem_len, flags, out);
        break;
    case ROSIE_MQTT_PUBACK:
    case ROSIE_MQTT_PUBREC:
    case ROSIE_MQTT_PUBREL:
    case ROSIE_MQTT_PUBCOMP:
    case ROSIE_MQTT_UNSUBACK:
        out->packet_id = read_be16(body);
        ok = (out->packet_id != 0u);
        break;
    case ROSIE_MQTT_SUBSCRIBE:
        ok = mqtt_decode_subscribe_body(body, rem_len, true, out);
        break;
    case ROSIE_MQTT_UNSUBSCRIBE:
        ok = mqtt_decode_subscribe_body(body, rem_len, false, out);
        break;
    case ROSIE_MQTT_SUBACK:
        if (rem_len >= 3u && (rem_len - 2u) <= sizeof(out->payload)) {
            out->packet_id = read_be16(body);
            ok = (out->packet_id != 0u);
            for (size_t i = 2u; ok && i < rem_len; i++) {
                uint8_t rc = body[i];
                if (rc != 0x00u && rc != 0x01u && rc != 0x02u && rc != 0x80u) ok = false;
            }
            if (ok) {
                out->payload_len = rem_len - 2u;
                memcpy(out->payload, body + 2u, out->payload_len);
            }
        }
        break;
    case ROSIE_MQTT_PINGREQ:
    case ROSIE_MQTT_PINGRESP:
    case ROSIE_MQTT_DISCONNECT:
        ok = true;
        break;
    default:
        ok = false;
        break;
    }

    if (!ok) {
        memset(out, 0, sizeof(*out));
        return -1;
    }

    out->packet_type    = ptype;
    out->flags          = flags;
    out->bytes_consumed = total;
    return 1;
}

/* ---------- 2. Device Registry & Room-Aware Resolution ---------- */

void rosie_iot_init(RosieIotHub *hub,
                    const RosieIotTransport *transport_opt,
                    void *transport_ctx) {
    if (!hub) return;
    memset(hub, 0, sizeof(*hub));
    hub->transport     = transport_opt;
    hub->transport_ctx = transport_ctx ? transport_ctx : (transport_opt ? transport_opt->ctx : NULL);
    /* Dormant invariant: stay disabled unless a transport is explicitly configured. */
    hub->enabled       = (transport_opt != NULL);
}

bool rosie_iot_register_device(RosieIotHub *hub, const RosieIotDevice *dev) {
    if (!hub || !dev || dev->id[0] == '\0') return false;

    /* Upsert if a device with the same ID already exists. */
    RosieIotDevice *slot = NULL;
    for (size_t i = 0u; i < hub->count; i++) {
        if (ascii_ieq(hub->devices[i].id, dev->id)) {
            slot = &hub->devices[i];
            break;
        }
    }
    if (!slot) {
        if (hub->count >= ROSIE_ARRAY_LEN(hub->devices)) return false;
        slot = &hub->devices[hub->count++];
    }

    memset(slot, 0, sizeof(*slot));
    rosie_strlcpy(slot->id, dev->id, sizeof(slot->id));
    rosie_strlcpy(slot->name, dev->name, sizeof(slot->name));
    rosie_strlcpy(slot->room, dev->room, sizeof(slot->room));
    rosie_strlcpy(slot->mqtt_cmd_topic, dev->mqtt_cmd_topic, sizeof(slot->mqtt_cmd_topic));
    rosie_strlcpy(slot->ha_entity_id, dev->ha_entity_id, sizeof(slot->ha_entity_id));
    slot->kind     = dev->kind;
    slot->state_on = dev->state_on;
    rosie_strlcpy(slot->state_str, dev->state_str, sizeof(slot->state_str));
    return true;
}

typedef struct {
    char   words[ROSIE_IOT_MAX_TOKENS][ROSIE_IOT_TOKEN_CAP];
    size_t count;
} TokenList;

static bool is_token_sep(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' ||
           c == '_' || c == '-' || c == '.' || c == '/' || c == ',';
}

static bool is_filler_word(const char *w) {
    static const char *const k_fillers[] = {
        "the", "my", "in", "at", "on", "of", "to", "a", "an", "all", "please"
    };
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_fillers); i++) {
        if (strcmp(w, k_fillers[i]) == 0) return true;
    }
    return false;
}

/* Fold simple English plurals (`lights` -> `light`, `switches` -> `switch`). */
static void normalize_token_singular(char *tok) {
    size_t n = strlen(tok);
    if (n >= 5u && strcmp(tok + n - 2u, "es") == 0) {
        if (tok[n - 3u] == 'h' || tok[n - 3u] == 'x' || tok[n - 3u] == 's') {
            tok[n - 2u] = '\0';
            return;
        }
    }
    if (n >= 4u && tok[n - 1u] == 's' && tok[n - 2u] != 's') {
        tok[n - 1u] = '\0';
    }
}

static void tokenize_text(const char *s, TokenList *out, bool drop_fillers) {
    out->count = 0u;
    if (!s) return;

    const char *p = s;
    while (*p && out->count < ROSIE_IOT_MAX_TOKENS) {
        while (*p && is_token_sep(*p)) p++;
        if (!*p) break;

        char tok[ROSIE_IOT_TOKEN_CAP];
        size_t len = 0u;
        while (*p && !is_token_sep(*p)) {
            if (len + 1u < sizeof(tok)) {
                tok[len++] = ascii_tolower_ch(*p);
            }
            p++;
        }
        tok[len] = '\0';
        if (len == 0u) continue;
        if (drop_fillers && is_filler_word(tok)) continue;

        normalize_token_singular(tok);
        rosie_strlcpy(out->words[out->count++], tok, ROSIE_IOT_TOKEN_CAP);
    }
}

static bool token_list_has(const TokenList *tl, const char *word) {
    for (size_t i = 0u; i < tl->count; i++) {
        if (strcmp(tl->words[i], word) == 0) return true;
    }
    return false;
}

static bool token_list_has_substr(const TokenList *tl, const char *word) {
    if (strlen(word) < 3u) return false;
    for (size_t i = 0u; i < tl->count; i++) {
        if (strstr(tl->words[i], word) != NULL) return true;
    }
    return false;
}

static bool token_matches_kind(const char *tok, RosieIotDevKind kind) {
    switch (kind) {
    case ROSIE_IOT_DEV_LIGHT:
        return strcmp(tok, "light") == 0 || strcmp(tok, "lamp") == 0 ||
               strcmp(tok, "bulb") == 0  || strcmp(tok, "led") == 0;
    case ROSIE_IOT_DEV_SWITCH:
        return strcmp(tok, "switch") == 0 || strcmp(tok, "plug") == 0 ||
               strcmp(tok, "outlet") == 0 || strcmp(tok, "socket") == 0 ||
               strcmp(tok, "fan") == 0;
    case ROSIE_IOT_DEV_CLIMATE:
        return strcmp(tok, "climate") == 0 || strcmp(tok, "thermostat") == 0 ||
               strcmp(tok, "ac") == 0      || strcmp(tok, "heater") == 0 ||
               strcmp(tok, "hvac") == 0    || strcmp(tok, "temp") == 0 ||
               strcmp(tok, "temperature") == 0;
    case ROSIE_IOT_DEV_MEDIA:
        return strcmp(tok, "media") == 0   || strcmp(tok, "tv") == 0 ||
               strcmp(tok, "speaker") == 0 || strcmp(tok, "music") == 0 ||
               strcmp(tok, "stereo") == 0  || strcmp(tok, "player") == 0;
    case ROSIE_IOT_DEV_LOCK:
        return strcmp(tok, "lock") == 0 || strcmp(tok, "door") == 0 ||
               strcmp(tok, "deadbolt") == 0;
    case ROSIE_IOT_DEV_ALARM:
        return strcmp(tok, "alarm") == 0 || strcmp(tok, "security") == 0 ||
               strcmp(tok, "siren") == 0;
    case ROSIE_IOT_DEV_SENSOR:
        return strcmp(tok, "sensor") == 0 || strcmp(tok, "thermometer") == 0 ||
               strcmp(tok, "humidity") == 0 || strcmp(tok, "motion") == 0;
    default:
        return false;
    }
}

static bool device_matches_room(const RosieIotDevice *dev, const char *room_opt) {
    if (!dev || !room_opt || !room_opt[0]) return false;
    if (dev->room[0] && ascii_ieq(dev->room, room_opt)) return true;

    TokenList room_q = {0};
    TokenList dev_r  = {0};
    TokenList dev_n  = {0};
    tokenize_text(room_opt, &room_q, true);
    if (room_q.count == 0u) return false;
    tokenize_text(dev->room, &dev_r, true);
    tokenize_text(dev->name, &dev_n, true);

    bool all_in_room = (dev_r.count > 0u);
    bool all_in_name = (dev_n.count > 0u);
    for (size_t i = 0u; i < room_q.count; i++) {
        if (!token_list_has(&dev_r, room_q.words[i])) all_in_room = false;
        if (!token_list_has(&dev_n, room_q.words[i])) all_in_name = false;
    }
    return all_in_room || all_in_name;
}

static int score_device(const RosieIotDevice *dev,
                        const char *trimmed_query,
                        const TokenList *qtoks,
                        const char *current_room_opt) {
    const bool in_current_room = device_matches_room(dev, current_room_opt);

    /* Highest priority: exact ID, HA entity_id, or Name match. */
    if (ascii_ieq(trimmed_query, dev->id)) return 10000;
    if (dev->ha_entity_id[0] && ascii_ieq(trimmed_query, dev->ha_entity_id)) return 9500;
    if (dev->name[0] && ascii_ieq(trimmed_query, dev->name)) {
        return 9000 + (in_current_room ? 200 : 0);
    }

    if (qtoks->count == 0u) return 0;

    TokenList name_t = {0};
    TokenList id_t   = {0};
    TokenList room_t = {0};
    tokenize_text(dev->name, &name_t, true);
    tokenize_text(dev->id, &id_t, true);
    tokenize_text(dev->room, &room_t, true);

    int    score            = 0;
    size_t matched_tokens   = 0u;
    bool   matched_non_room = false;

    for (size_t i = 0u; i < qtoks->count; i++) {
        const char *tok = qtoks->words[i];
        bool hit_tok = false;
        const bool is_room_tok = token_list_has(&room_t, tok);

        if (token_list_has(&name_t, tok)) {
            score += 400;
            hit_tok = true;
            if (!is_room_tok) matched_non_room = true;
        } else if (token_list_has_substr(&name_t, tok)) {
            score += 150;
            hit_tok = true;
            if (!is_room_tok) matched_non_room = true;
        }

        if (token_list_has(&id_t, tok)) {
            score += 350;
            hit_tok = true;
            if (!is_room_tok) matched_non_room = true;
        }

        if (is_room_tok) {
            score += 500;
            hit_tok = true;
        }

        if (token_matches_kind(tok, dev->kind)) {
            score += 300;
            hit_tok = true;
            matched_non_room = true;
        }

        if (hit_tok) matched_tokens++;
    }

    if (matched_tokens == 0u) return 0;

    /* Prevent false matches like "kitchen toaster" matching "Kitchen Light" solely on room. */
    if (!matched_non_room && matched_tokens < qtoks->count) return 0;

    if (matched_tokens == qtoks->count) {
        score += 300;
    } else {
        score -= (int)((qtoks->count - matched_tokens) * 150u);
    }

    /* Room-aware tie-breaker / boost for devices in the user's active room. */
    if (score > 0 && in_current_room) {
        score += 250;
    }

    return score > 0 ? score : 0;
}

static int resolve_device_index(const RosieIotHub *hub,
                                const char *query,
                                const char *current_room_opt) {
    if (!hub || hub->count == 0u || !query || !query[0]) return -1;

    char trimmed[160];
    if (copy_trimmed(query, trimmed, sizeof(trimmed)) == 0u) return -1;

    TokenList qtoks = {0};
    tokenize_text(trimmed, &qtoks, true);

    int best_idx   = -1;
    int best_score = 0;

    for (size_t i = 0u; i < hub->count; i++) {
        int sc = score_device(&hub->devices[i], trimmed, &qtoks, current_room_opt);
        if (sc > best_score) {
            best_score = sc;
            best_idx   = (int)i;
        }
    }
    return best_idx;
}

const RosieIotDevice *rosie_iot_resolve(const RosieIotHub *hub,
                                        const char *query,
                                        const char *current_room_opt) {
    int idx = resolve_device_index(hub, query, current_room_opt);
    return (idx >= 0) ? &hub->devices[idx] : NULL;
}

/* ---------- 3. M63 Security Gate & Action Dispatch ---------- */

static const char *ha_domain_for_kind(RosieIotDevKind kind) {
    switch (kind) {
    case ROSIE_IOT_DEV_LIGHT:   return "light";
    case ROSIE_IOT_DEV_SWITCH:  return "switch";
    case ROSIE_IOT_DEV_CLIMATE: return "climate";
    case ROSIE_IOT_DEV_MEDIA:   return "media_player";
    case ROSIE_IOT_DEV_LOCK:    return "lock";
    case ROSIE_IOT_DEV_ALARM:   return "alarm_control_panel";
    case ROSIE_IOT_DEV_SENSOR:  return "sensor";
    default:                    return "homeassistant";
    }
}

static bool is_security_sensitive_action(RosieIotDevKind kind, const char *act) {
    if (kind == ROSIE_IOT_DEV_LOCK) {
        return ascii_ieq(act, "unlock") || ascii_ieq(act, "open") || ascii_ieq(act, "toggle");
    }
    if (kind == ROSIE_IOT_DEV_ALARM) {
        return ascii_ieq(act, "disarm") || ascii_ieq(act, "alarm_disarm") ||
               ascii_ieq(act, "off")    || ascii_ieq(act, "turn_off") ||
               ascii_ieq(act, "disable");
    }
    return false;
}

static bool is_numeric_string(const char *s) {
    if (!s || !*s) return false;
    const char *p = s;
    if (*p == '-' || *p == '+') p++;
    bool has_digit = false;
    bool has_dot   = false;
    while (*p) {
        if (*p >= '0' && *p <= '9') {
            has_digit = true;
        } else if (*p == '.' && !has_dot) {
            has_dot = true;
        } else {
            return false;
        }
        p++;
    }
    return has_digit;
}

static void format_single_kv_json(const char *key,
                                  const char *val,
                                  bool quote_val,
                                  char *out,
                                  size_t cap) {
    JsonBuf jb;
    jbuf_init(&jb, out, cap);
    jbuf_putc(&jb, '{');
    jbuf_put_json_str(&jb, key);
    jbuf_putc(&jb, ':');
    if (quote_val) jbuf_put_json_str(&jb, val);
    else           jbuf_puts(&jb, val);
    jbuf_putc(&jb, '}');
    if (jb.overflow && cap > 0u) out[0] = '\0';
}

/* Strict RFC 8259 single JSON object validator (prevents top-level key breakout & injection). */
static bool is_hex_digit_ch(char c) {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

static bool json_val_ws(const char **p, const char *end) {
    while (*p < end && (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n')) (*p)++;
    return true;
}

static bool json_val_string(const char **p, const char *end) {
    if (*p >= end || **p != '"') return false;
    (*p)++;
    while (*p < end) {
        unsigned char c = (unsigned char)**p;
        if (c == '"') {
            (*p)++;
            return true;
        }
        if (c < 0x20u) return false; /* Unescaped control character forbidden */
        if (c == '\\') {
            (*p)++;
            if (*p >= end) return false;
            char e = **p;
            if (e == '"' || e == '\\' || e == '/' || e == 'b' ||
                e == 'f' || e == 'n' || e == 'r' || e == 't') {
                (*p)++;
            } else if (e == 'u') {
                (*p)++;
                if (end - *p < 4) return false;
                for (int i = 0; i < 4; i++) {
                    if (!is_hex_digit_ch((*p)[i])) return false;
                }
                *p += 4;
            } else {
                return false;
            }
        } else {
            (*p)++;
        }
    }
    return false;
}

static bool json_val_number(const char **p, const char *end) {
    if (*p < end && **p == '-') (*p)++;
    if (*p >= end) return false;
    if (**p == '0') {
        (*p)++;
    } else if (**p >= '1' && **p <= '9') {
        while (*p < end && **p >= '0' && **p <= '9') (*p)++;
    } else {
        return false;
    }
    if (*p < end && **p == '.') {
        (*p)++;
        if (*p >= end || **p < '0' || **p > '9') return false;
        while (*p < end && **p >= '0' && **p <= '9') (*p)++;
    }
    if (*p < end && (**p == 'e' || **p == 'E')) {
        (*p)++;
        if (*p < end && (**p == '+' || **p == '-')) (*p)++;
        if (*p >= end || **p < '0' || **p > '9') return false;
        while (*p < end && **p >= '0' && **p <= '9') (*p)++;
    }
    return true;
}

static bool json_val_value(const char **p, const char *end, int depth);

static bool json_val_object_inner(const char **p, const char *end, int depth) {
    if (depth > 16 || *p >= end || **p != '{') return false;
    (*p)++;
    json_val_ws(p, end);
    if (*p < end && **p == '}') {
        (*p)++;
        return true;
    }
    for (;;) {
        json_val_ws(p, end);
        if (!json_val_string(p, end)) return false;
        json_val_ws(p, end);
        if (*p >= end || **p != ':') return false;
        (*p)++;
        json_val_ws(p, end);
        if (!json_val_value(p, end, depth + 1)) return false;
        json_val_ws(p, end);
        if (*p >= end) return false;
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == '}') {
            (*p)++;
            return true;
        }
        return false;
    }
}

static bool json_val_array_inner(const char **p, const char *end, int depth) {
    if (depth > 16 || *p >= end || **p != '[') return false;
    (*p)++;
    json_val_ws(p, end);
    if (*p < end && **p == ']') {
        (*p)++;
        return true;
    }
    for (;;) {
        json_val_ws(p, end);
        if (!json_val_value(p, end, depth + 1)) return false;
        json_val_ws(p, end);
        if (*p >= end) return false;
        if (**p == ',') {
            (*p)++;
            continue;
        }
        if (**p == ']') {
            (*p)++;
            return true;
        }
        return false;
    }
}

static bool json_val_value(const char **p, const char *end, int depth) {
    if (depth > 16 || *p >= end) return false;
    char c = **p;
    if (c == '{') return json_val_object_inner(p, end, depth);
    if (c == '[') return json_val_array_inner(p, end, depth);
    if (c == '"') return json_val_string(p, end);
    if (c == '-' || (c >= '0' && c <= '9')) return json_val_number(p, end);
    if (end - *p >= 4 && memcmp(*p, "true", 4u) == 0) { *p += 4; return true; }
    if (end - *p >= 5 && memcmp(*p, "false", 5u) == 0) { *p += 5; return true; }
    if (end - *p >= 4 && memcmp(*p, "null", 4u) == 0) { *p += 4; return true; }
    return false;
}

static bool is_valid_single_json_object(const char *s, size_t len) {
    if (!s || len < 2u || s[0] != '{' || s[len - 1u] != '}') return false;
    const char *p   = s;
    const char *end = s + len;
    if (!json_val_object_inner(&p, end, 0)) return false;
    /* Must close at exact `len - 1` with zero trailing tokens or sibling objects. */
    return p == end;
}

static void map_action_payloads(RosieIotDevKind kind,
                                const char *act,
                                const char *val_opt,
                                char *service_out,
                                size_t service_cap,
                                char *ha_data_out,
                                size_t ha_data_cap,
                                char *mqtt_out,
                                size_t mqtt_cap) {
    service_out[0] = '\0';
    ha_data_out[0] = '\0';
    mqtt_out[0]    = '\0';

    char val_clean[128] = {0};
    if (val_opt && val_opt[0]) {
        copy_trimmed(val_opt, val_clean, sizeof(val_clean));
    }
    const bool has_val = (val_clean[0] != '\0');
    const bool val_is_json = has_val && is_valid_single_json_object(val_clean, strlen(val_clean));

    if (kind == ROSIE_IOT_DEV_LOCK) {
        if (ascii_ieq(act, "unlock") || ascii_ieq(act, "open")) {
            rosie_strlcpy(service_out, "unlock", service_cap);
            rosie_strlcpy(mqtt_out, "UNLOCK", mqtt_cap);
        } else {
            rosie_strlcpy(service_out, "lock", service_cap);
            rosie_strlcpy(mqtt_out, "LOCK", mqtt_cap);
        }
        if (has_val) {
            if (val_is_json) rosie_strlcpy(ha_data_out, val_clean, ha_data_cap);
            else             format_single_kv_json("code", val_clean, true, ha_data_out, ha_data_cap);
        }
        return;
    }

    if (kind == ROSIE_IOT_DEV_ALARM) {
        if (ascii_ieq(act, "disarm") || ascii_ieq(act, "alarm_disarm") ||
            ascii_ieq(act, "off") || ascii_ieq(act, "turn_off") || ascii_ieq(act, "disable")) {
            rosie_strlcpy(service_out, "alarm_disarm", service_cap);
            rosie_strlcpy(mqtt_out, "DISARM", mqtt_cap);
        } else if (ascii_ieq(act, "arm_home") || ascii_ieq(act, "alarm_arm_home")) {
            rosie_strlcpy(service_out, "alarm_arm_home", service_cap);
            rosie_strlcpy(mqtt_out, "ARM_HOME", mqtt_cap);
        } else if (ascii_ieq(act, "arm_night") || ascii_ieq(act, "alarm_arm_night")) {
            rosie_strlcpy(service_out, "alarm_arm_night", service_cap);
            rosie_strlcpy(mqtt_out, "ARM_NIGHT", mqtt_cap);
        } else {
            rosie_strlcpy(service_out, "alarm_arm_away", service_cap);
            rosie_strlcpy(mqtt_out, "ARM_AWAY", mqtt_cap);
        }
        if (has_val) {
            if (val_is_json) rosie_strlcpy(ha_data_out, val_clean, ha_data_cap);
            else             format_single_kv_json("code", val_clean, true, ha_data_out, ha_data_cap);
        }
        return;
    }

    if (kind == ROSIE_IOT_DEV_CLIMATE) {
        if (ascii_ieq(act, "off") || ascii_ieq(act, "turn_off")) {
            rosie_strlcpy(service_out, "turn_off", service_cap);
            rosie_strlcpy(mqtt_out, "OFF", mqtt_cap);
        } else if (ascii_ieq(act, "on") || ascii_ieq(act, "turn_on")) {
            rosie_strlcpy(service_out, "turn_on", service_cap);
            rosie_strlcpy(mqtt_out, "ON", mqtt_cap);
        } else if (ascii_ieq(act, "set") || ascii_ieq(act, "set_temperature") ||
                   ascii_ieq(act, "temp") || ascii_ieq(act, "temperature")) {
            rosie_strlcpy(service_out, "set_temperature", service_cap);
            if (has_val) {
                rosie_strlcpy(mqtt_out, val_clean, mqtt_cap);
                if (val_is_json) {
                    rosie_strlcpy(ha_data_out, val_clean, ha_data_cap);
                } else if (is_numeric_string(val_clean)) {
                    format_single_kv_json("temperature", val_clean, false, ha_data_out, ha_data_cap);
                }
            } else {
                rosie_strlcpy(mqtt_out, "SET", mqtt_cap);
            }
        } else if (ascii_ieq(act, "mode") || ascii_ieq(act, "set_hvac_mode")) {
            rosie_strlcpy(service_out, "set_hvac_mode", service_cap);
            rosie_strlcpy(mqtt_out, has_val ? val_clean : "auto", mqtt_cap);
            if (has_val) {
                format_single_kv_json("hvac_mode", val_clean, true, ha_data_out, ha_data_cap);
            }
        } else {
            rosie_strlcpy(service_out, act, service_cap);
            rosie_strlcpy(mqtt_out, has_val ? val_clean : act, mqtt_cap);
        }
        return;
    }

    if (kind == ROSIE_IOT_DEV_MEDIA) {
        if (ascii_ieq(act, "play")) {
            rosie_strlcpy(service_out, "media_play", service_cap);
            rosie_strlcpy(mqtt_out, "PLAY", mqtt_cap);
        } else if (ascii_ieq(act, "pause")) {
            rosie_strlcpy(service_out, "media_pause", service_cap);
            rosie_strlcpy(mqtt_out, "PAUSE", mqtt_cap);
        } else if (ascii_ieq(act, "stop")) {
            rosie_strlcpy(service_out, "media_stop", service_cap);
            rosie_strlcpy(mqtt_out, "STOP", mqtt_cap);
        } else if (ascii_ieq(act, "toggle") || ascii_ieq(act, "play_pause")) {
            rosie_strlcpy(service_out, "media_play_pause", service_cap);
            rosie_strlcpy(mqtt_out, "PLAY_PAUSE", mqtt_cap);
        } else if (ascii_ieq(act, "volume") || ascii_ieq(act, "set_volume")) {
            rosie_strlcpy(service_out, "volume_set", service_cap);
            rosie_strlcpy(mqtt_out, has_val ? val_clean : "0.5", mqtt_cap);
            if (has_val && is_numeric_string(val_clean)) {
                format_single_kv_json("volume_level", val_clean, false, ha_data_out, ha_data_cap);
            }
        } else if (ascii_ieq(act, "off") || ascii_ieq(act, "turn_off")) {
            rosie_strlcpy(service_out, "turn_off", service_cap);
            rosie_strlcpy(mqtt_out, "OFF", mqtt_cap);
        } else {
            rosie_strlcpy(service_out, "turn_on", service_cap);
            rosie_strlcpy(mqtt_out, "ON", mqtt_cap);
        }
        return;
    }

    /* Default: LIGHT, SWITCH, SENSOR */
    if (ascii_ieq(act, "on") || ascii_ieq(act, "turn_on")) {
        rosie_strlcpy(service_out, "turn_on", service_cap);
        rosie_strlcpy(mqtt_out, has_val ? val_clean : "ON", mqtt_cap);
    } else if (ascii_ieq(act, "off") || ascii_ieq(act, "turn_off")) {
        rosie_strlcpy(service_out, "turn_off", service_cap);
        rosie_strlcpy(mqtt_out, "OFF", mqtt_cap);
    } else if (ascii_ieq(act, "toggle")) {
        rosie_strlcpy(service_out, "toggle", service_cap);
        rosie_strlcpy(mqtt_out, "TOGGLE", mqtt_cap);
    } else if (kind == ROSIE_IOT_DEV_LIGHT &&
               (ascii_ieq(act, "dim") || ascii_ieq(act, "brightness") || ascii_ieq(act, "set"))) {
        rosie_strlcpy(service_out, "turn_on", service_cap);
        rosie_strlcpy(mqtt_out, has_val ? val_clean : "50", mqtt_cap);
    } else {
        rosie_strlcpy(service_out, act, service_cap);
        rosie_strlcpy(mqtt_out, has_val ? val_clean : act, mqtt_cap);
    }

    if (has_val) {
        if (val_is_json) {
            rosie_strlcpy(ha_data_out, val_clean, ha_data_cap);
        } else if (kind == ROSIE_IOT_DEV_LIGHT) {
            char num[32];
            rosie_strlcpy(num, val_clean, sizeof(num));
            size_t nlen = strlen(num);
            if (nlen > 0u && num[nlen - 1u] == '%') num[nlen - 1u] = '\0';
            if (is_numeric_string(num)) {
                format_single_kv_json("brightness_pct", num, false, ha_data_out, ha_data_cap);
            }
        }
    }
}

static bool state_string_is_on(const char *s) {
    if (!s || !*s) return false;
    return ascii_ieq(s, "on")          || ascii_ieq(s, "true") ||
           ascii_ieq(s, "1")           || ascii_ieq(s, "playing") ||
           ascii_ieq(s, "locked")      || ascii_ieq(s, "active") ||
           ascii_ieq(s, "heat")        || ascii_ieq(s, "cool") ||
           ascii_ieq(s, "heat_cool")   || ascii_ieq(s, "auto") ||
           ascii_ieq(s, "dry")         || ascii_ieq(s, "fan_only") ||
           ascii_ieq(s, "armed")       || ascii_ieq(s, "armed_away") ||
           ascii_ieq(s, "armed_home")  || ascii_ieq(s, "armed_night") ||
           ascii_ieq(s, "armed_vacation") || ascii_ieq(s, "armed_custom_bypass");
}

static void update_device_local_state(RosieIotDevice *dev,
                                      const char *service,
                                      const char *val_opt) {
    if (strcmp(service, "toggle") == 0 || strcmp(service, "media_play_pause") == 0) {
        dev->state_on = !dev->state_on;
        rosie_strlcpy(dev->state_str, dev->state_on ? "on" : "off", sizeof(dev->state_str));
    } else if (strcmp(service, "turn_on") == 0 || strcmp(service, "media_play") == 0) {
        dev->state_on = true;
        rosie_strlcpy(dev->state_str, "on", sizeof(dev->state_str));
    } else if (strcmp(service, "turn_off") == 0 || strcmp(service, "media_stop") == 0 ||
               strcmp(service, "media_pause") == 0) {
        dev->state_on = false;
        rosie_strlcpy(dev->state_str, "off", sizeof(dev->state_str));
    } else if (strcmp(service, "lock") == 0) {
        dev->state_on = true;
        rosie_strlcpy(dev->state_str, "locked", sizeof(dev->state_str));
    } else if (strcmp(service, "unlock") == 0) {
        dev->state_on = false;
        rosie_strlcpy(dev->state_str, "unlocked", sizeof(dev->state_str));
    } else if (strcmp(service, "alarm_disarm") == 0) {
        dev->state_on = false;
        rosie_strlcpy(dev->state_str, "disarmed", sizeof(dev->state_str));
    } else if (strncmp(service, "alarm_arm", 9u) == 0) {
        dev->state_on = true;
        rosie_strlcpy(dev->state_str, service + 6u, sizeof(dev->state_str));
    } else if (val_opt && val_opt[0]) {
        rosie_strlcpy(dev->state_str, val_opt, sizeof(dev->state_str));
        dev->state_on = true;
    }
}

bool rosie_iot_execute(RosieIotHub *hub,
                       const RosieAuthzCtx *authz,
                       const char *target_query,
                       const char *current_room_opt,
                       const char *action,
                       const char *value_opt,
                       RosieIotResult *res) {
    if (res) {
        memset(res, 0, sizeof(*res));
        res->ok    = false;
        res->authz = ROSIE_AUTHZ_DENY;
    }

    if (!hub || !target_query || !target_query[0] || !action || !action[0]) {
        if (res) rosie_strlcpy(res->detail, "invalid iot execute arguments", sizeof(res->detail));
        return false;
    }
    if (!authz) {
        if (res) rosie_strlcpy(res->detail, "missing authz context", sizeof(res->detail));
        return false;
    }

    /* Hard deny CONTACT and SANDBOX before resolving devices (prevents device probing). */
    if (authz->role == ROSIE_ROLE_CONTACT || authz->role == ROSIE_ROLE_SANDBOX) {
        if (res) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->detail, "iot access denied for contact/sandbox role",
                          sizeof(res->detail));
        }
        return false;
    }

    /* Enforce ROSIE_CAP_IOT (+ taint check) BEFORE resolve_device_index() to block ID enumeration. */
    {
        char pre_reason[192] = {0};
        RosieAuthzDecision pre_dec = rosie_authz_check_cap(authz, ROSIE_CAP_IOT, false,
                                                           pre_reason, sizeof(pre_reason));
        if (pre_dec != ROSIE_AUTHZ_ALLOW) {
            if (res) {
                res->authz = pre_dec;
                rosie_strlcpy(res->detail, pre_reason, sizeof(res->detail));
            }
            return false;
        }
    }

    char act_clean[64];
    if (copy_trimmed(action, act_clean, sizeof(act_clean)) == 0u) {
        if (res) rosie_strlcpy(res->detail, "empty iot action", sizeof(res->detail));
        return false;
    }

    int dev_idx = resolve_device_index(hub, target_query, current_room_opt);
    if (dev_idx < 0) {
        if (res) {
            res->authz = ROSIE_AUTHZ_ALLOW;
            rosie_strlcpy(res->detail, "target device not found", sizeof(res->detail));
        }
        return false;
    }

    RosieIotDevice *dev = &hub->devices[dev_idx];
    if (res) rosie_strlcpy(res->target_id, dev->id, sizeof(res->target_id));

    const bool is_security_action = is_security_sensitive_action(dev->kind, act_clean);

    /* Security invariant: LOCK unlock/open and ALARM disarm strictly require OWNER role. */
    if (is_security_action && authz->role != ROSIE_ROLE_OWNER) {
        if (res) {
            res->authz = ROSIE_AUTHZ_DENY;
            rosie_strlcpy(res->detail, "lock/alarm security action requires owner role",
                          sizeof(res->detail));
        }
        return false;
    }

    /* M63 capability + Rule-of-Two taint + Tier-2 destructive gate. */
    char reason[192] = {0};
    RosieAuthzDecision dec = rosie_authz_check_cap(authz,
                                                   ROSIE_CAP_IOT,
                                                   is_security_action,
                                                   reason,
                                                   sizeof(reason));
    if (res) res->authz = dec;
    if (dec != ROSIE_AUTHZ_ALLOW) {
        if (res) rosie_strlcpy(res->detail, reason, sizeof(res->detail));
        return false;
    }

    if (!hub->enabled) {
        if (res) rosie_strlcpy(res->detail, "iot hub disabled (dormant)", sizeof(res->detail));
        return false;
    }
    if (!hub->transport) {
        if (res) rosie_strlcpy(res->detail, "no iot transport configured", sizeof(res->detail));
        return false;
    }

    const char *domain = ha_domain_for_kind(dev->kind);
    char service[64];
    char ha_data[192];
    char mqtt_payload[192];
    map_action_payloads(dev->kind, act_clean, value_opt,
                        service, sizeof(service),
                        ha_data, sizeof(ha_data),
                        mqtt_payload, sizeof(mqtt_payload));

    void *tctx = hub->transport_ctx ? hub->transport_ctx : hub->transport->ctx;
    const bool can_ha   = (hub->transport->ha_call_service != NULL && dev->ha_entity_id[0] != '\0');
    const bool can_mqtt = (hub->transport->mqtt_publish != NULL && dev->mqtt_cmd_topic[0] != '\0');

    if (!can_ha && !can_mqtt) {
        if (res) {
            rosie_strlcpy(res->detail, "device has no matching transport route",
                          sizeof(res->detail));
        }
        return false;
    }

    bool ok = true;
    if (can_ha) {
        const char *data_arg = (ha_data[0] != '\0') ? ha_data : NULL;
        if (!hub->transport->ha_call_service(tctx, domain, service, dev->ha_entity_id, data_arg)) {
            ok = false;
        }
    }
    if (ok && can_mqtt) {
        /* Never set retain=true on command topics so commands never replay on reconnect. */
        if (!hub->transport->mqtt_publish(tctx, dev->mqtt_cmd_topic, mqtt_payload, false)) {
            ok = false;
        }
    }

    if (!ok) {
        if (res) rosie_strlcpy(res->detail, "iot transport dispatch failed", sizeof(res->detail));
        return false;
    }

    update_device_local_state(dev, service, value_opt);

    if (res) {
        res->ok = true;
        snprintf(res->detail, sizeof(res->detail), "dispatched %s.%s -> %s",
                 domain, service, dev->id);
    }
    return true;
}

/* ---------- 4. Home Assistant WebSocket JSON Helpers ---------- */

size_t rosie_iot_format_ha_ws_call(uint32_t msg_id,
                                   const char *domain,
                                   const char *service,
                                   const char *entity_id,
                                   const char *data_json_opt,
                                   char *out,
                                   size_t out_cap) {
    if (!domain || !domain[0] || !service || !service[0] || !out || out_cap == 0u) {
        if (out && out_cap > 0u) out[0] = '\0';
        return 0u;
    }

    JsonBuf jb;
    jbuf_init(&jb, out, out_cap);

    jbuf_puts(&jb, "{\"id\":");
    jbuf_put_u32(&jb, msg_id);
    jbuf_puts(&jb, ",\"type\":\"call_service\",\"domain\":");
    jbuf_put_json_str(&jb, domain);
    jbuf_puts(&jb, ",\"service\":");
    jbuf_put_json_str(&jb, service);

    if (data_json_opt && data_json_opt[0]) {
        const char *ds = skip_ws(data_json_opt);
        size_t dlen = strlen(ds);
        while (dlen > 0u &&
               (ds[dlen - 1u] == ' ' || ds[dlen - 1u] == '\t' ||
                ds[dlen - 1u] == '\r' || ds[dlen - 1u] == '\n')) {
            dlen--;
        }
        if (dlen > 0u) {
            /* Strictly validate single balanced JSON object to block top-level key injection. */
            if (!is_valid_single_json_object(ds, dlen)) {
                out[0] = '\0';
                return 0u;
            }
            jbuf_puts(&jb, ",\"service_data\":");
            for (size_t i = 0u; i < dlen; i++) {
                jbuf_putc(&jb, ds[i]);
            }
        }
    }

    if (entity_id && entity_id[0]) {
        jbuf_puts(&jb, ",\"target\":{\"entity_id\":");
        jbuf_put_json_str(&jb, entity_id);
        jbuf_putc(&jb, '}');
    }

    jbuf_putc(&jb, '}');

    if (jb.overflow) {
        out[0] = '\0';
        return 0u;
    }
    return jb.len;
}

bool rosie_iot_ingest_ha_state_json(RosieIotHub *hub, const char *json) {
    if (!hub || !json || !json[0]) return false;

    const char *root = strchr(json, '{');
    if (!root) return false;

    const char *scope = root;

    /* Unwrap HA WebSocket envelope: {"type":"event","event":{"event_type":"state_changed","data":{...}}} */
    const char *ev = rosie_json_find_key_shallow(scope, "event");
    if (ev && *ev == '{') {
        char ev_type[64] = {0};
        if (rosie_json_get_str(ev, "event_type", ev_type, sizeof(ev_type))) {
            if (!ascii_ieq(ev_type, "state_changed")) return false;
        }
        scope = ev;
    }

    const char *data = rosie_json_find_key_shallow(scope, "data");
    if (data && *data == '{') {
        scope = data;
    }

    char entity_id[96] = {0};
    char state_val[64] = {0};

    const char *new_state = rosie_json_find_key_shallow(scope, "new_state");
    if (new_state) {
        if (*new_state != '{') return false; /* e.g. "new_state": null */
        if (!rosie_json_get_str(new_state, "state", state_val, sizeof(state_val))) {
            return false;
        }
        if (!rosie_json_get_str(scope, "entity_id", entity_id, sizeof(entity_id))) {
            if (!rosie_json_get_str(new_state, "entity_id", entity_id, sizeof(entity_id))) {
                return false;
            }
        }
    } else {
        /* Flat HA state object: {"entity_id":"light.office","state":"on"} */
        if (!rosie_json_get_str(scope, "entity_id", entity_id, sizeof(entity_id))) return false;
        if (!rosie_json_get_str(scope, "state", state_val, sizeof(state_val))) return false;
    }

    if (entity_id[0] == '\0' || state_val[0] == '\0') return false;

    RosieIotDevice *target = NULL;
    for (size_t i = 0u; i < hub->count; i++) {
        if (hub->devices[i].ha_entity_id[0] &&
            ascii_ieq(hub->devices[i].ha_entity_id, entity_id)) {
            target = &hub->devices[i];
            break;
        }
    }
    if (!target) {
        for (size_t i = 0u; i < hub->count; i++) {
            if (ascii_ieq(hub->devices[i].id, entity_id)) {
                target = &hub->devices[i];
                break;
            }
        }
    }
    if (!target) return false;

    rosie_strlcpy(target->state_str, state_val, sizeof(target->state_str));
    target->state_on = state_string_is_on(state_val);
    return true;
}

/* ---------- 5. Portable IoT Config Persistence (`~/.config/rosie/iot.json`) ---------- */

const char *rosie_iot_backend_name(RosieIotBackend backend) {
    switch (backend) {
    case ROSIE_IOT_BACKEND_MQTT: return "mqtt";
    case ROSIE_IOT_BACKEND_HA:   return "ha";
    case ROSIE_IOT_BACKEND_BOTH: return "both";
    case ROSIE_IOT_BACKEND_OFF:
    default:                     return "off";
    }
}

bool rosie_iot_backend_parse(const char *name, RosieIotBackend *out) {
    if (!name || !out) return false;
    if (ascii_ieq(name, "off") || ascii_ieq(name, "none") || ascii_ieq(name, "disabled")) {
        *out = ROSIE_IOT_BACKEND_OFF;
        return true;
    }
    if (ascii_ieq(name, "mqtt")) {
        *out = ROSIE_IOT_BACKEND_MQTT;
        return true;
    }
    if (ascii_ieq(name, "ha") || ascii_ieq(name, "homeassistant") || ascii_ieq(name, "home_assistant")) {
        *out = ROSIE_IOT_BACKEND_HA;
        return true;
    }
    if (ascii_ieq(name, "both") || ascii_ieq(name, "all") || ascii_ieq(name, "mqtt+ha")) {
        *out = ROSIE_IOT_BACKEND_BOTH;
        return true;
    }
    return false;
}

void rosie_iot_config_sync_flags(RosieIotConfig *cfg) {
    if (!cfg) return;
    if (cfg->mqtt_enabled && cfg->ha_enabled) {
        cfg->backend = ROSIE_IOT_BACKEND_BOTH;
        cfg->enabled = true;
    } else if (cfg->mqtt_enabled) {
        cfg->backend = ROSIE_IOT_BACKEND_MQTT;
        cfg->enabled = true;
    } else if (cfg->ha_enabled) {
        cfg->backend = ROSIE_IOT_BACKEND_HA;
        cfg->enabled = true;
    } else {
        cfg->backend = ROSIE_IOT_BACKEND_OFF;
        cfg->enabled = false;
    }
}

bool rosie_iot_config_upsert_device(RosieIotConfig *cfg, const RosieIotDevice *dev) {
    if (!cfg || !dev || (!dev->id[0] && !dev->name[0])) return false;
    RosieIotDevice norm = *dev;
    if (!norm.id[0])   rosie_strlcpy(norm.id, norm.name, sizeof(norm.id));
    if (!norm.name[0]) rosie_strlcpy(norm.name, norm.id, sizeof(norm.name));

    for (size_t i = 0u; i < cfg->device_count; i++) {
        RosieIotDevice *cur = &cfg->devices[i];
        bool match = ascii_ieq(cur->id, norm.id) ||
                     (norm.ha_entity_id[0] && cur->ha_entity_id[0] &&
                      ascii_ieq(cur->ha_entity_id, norm.ha_entity_id)) ||
                     (norm.mqtt_cmd_topic[0] && cur->mqtt_cmd_topic[0] &&
                      strcmp(cur->mqtt_cmd_topic, norm.mqtt_cmd_topic) == 0);
        if (match) {
            if (norm.name[0])           rosie_strlcpy(cur->name, norm.name, sizeof(cur->name));
            if (norm.room[0])           rosie_strlcpy(cur->room, norm.room, sizeof(cur->room));
            if (norm.mqtt_cmd_topic[0]) rosie_strlcpy(cur->mqtt_cmd_topic, norm.mqtt_cmd_topic, sizeof(cur->mqtt_cmd_topic));
            if (norm.ha_entity_id[0])   rosie_strlcpy(cur->ha_entity_id, norm.ha_entity_id, sizeof(cur->ha_entity_id));
            cur->kind     = norm.kind;
            cur->state_on = norm.state_on;
            if (norm.state_str[0])      rosie_strlcpy(cur->state_str, norm.state_str, sizeof(cur->state_str));
            return true;
        }
    }
    if (cfg->device_count >= ROSIE_IOT_MAX_DEVICES) return false;
    cfg->devices[cfg->device_count++] = norm;
    return true;
}

const char *rosie_iot_dev_kind_name(RosieIotDevKind kind) {
    switch (kind) {
    case ROSIE_IOT_DEV_LIGHT:   return "light";
    case ROSIE_IOT_DEV_SWITCH:  return "switch";
    case ROSIE_IOT_DEV_CLIMATE: return "climate";
    case ROSIE_IOT_DEV_MEDIA:   return "media";
    case ROSIE_IOT_DEV_LOCK:    return "lock";
    case ROSIE_IOT_DEV_ALARM:   return "alarm";
    case ROSIE_IOT_DEV_SENSOR:  return "sensor";
    default:                    return "switch";
    }
}

RosieIotDevKind rosie_iot_dev_kind_parse(const char *name) {
    if (!name || !*name) return ROSIE_IOT_DEV_SWITCH;
    if (ascii_ieq(name, "light"))                                    return ROSIE_IOT_DEV_LIGHT;
    if (ascii_ieq(name, "climate") || ascii_ieq(name, "thermostat")) return ROSIE_IOT_DEV_CLIMATE;
    if (ascii_ieq(name, "media") || ascii_ieq(name, "media_player")) return ROSIE_IOT_DEV_MEDIA;
    if (ascii_ieq(name, "lock"))                                     return ROSIE_IOT_DEV_LOCK;
    if (ascii_ieq(name, "alarm") || ascii_ieq(name, "alarm_control_panel")) {
        return ROSIE_IOT_DEV_ALARM;
    }
    if (ascii_ieq(name, "sensor"))                                   return ROSIE_IOT_DEV_SENSOR;
    return ROSIE_IOT_DEV_SWITCH;
}

void rosie_iot_config_init(RosieIotConfig *cfg) {
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->enabled   = false;
    cfg->backend   = ROSIE_IOT_BACKEND_OFF;
    cfg->mqtt_port = 1883;
}

void rosie_iot_config_clear(RosieIotConfig *cfg) {
    if (!cfg) return;
    rosie_secure_zero(cfg->mqtt_pass, sizeof(cfg->mqtt_pass));
    rosie_secure_zero(cfg->ha_token, sizeof(cfg->ha_token));
    rosie_iot_config_init(cfg);
}

char *rosie_iot_config_default_path(void) {
    const char *env = rosie_env("ROSIE_IOT_CONFIG");
    if (env && *env) return rosie_strdup(env);
    char *cfg_dir = rosie_user_config_dir();
    if (!cfg_dir) return NULL;
    char *path = rosie_fs_join3(cfg_dir, "rosie", "iot.json");
    free(cfg_dir);
    return path;
}

/* Locate the matching closing brace/bracket for `open_ch` starting at `*p == open_ch`.
 * Respects JSON string literals and backslash escapes. Returns pointer to `close_ch` or NULL. */
static const char *find_json_matching(const char *p, char open_ch, char close_ch) {
    if (!p || *p != open_ch) return NULL;
    int depth = 0;
    bool in_str = false;
    for (; *p; p++) {
        if (in_str) {
            if (*p == '\\' && p[1]) {
                p++;
            } else if (*p == '"') {
                in_str = false;
            }
            continue;
        }
        if (*p == '"') {
            in_str = true;
        } else if (*p == open_ch) {
            depth++;
        } else if (*p == close_ch) {
            depth--;
            if (depth == 0) return p;
        }
    }
    return NULL;
}

static void iot_append_json_kv_str(RosieStr *out, const char *key, const char *val, bool comma) {
    rosie_str_append(out, "  \"");
    rosie_json_append_escaped(out, key);
    rosie_str_append(out, "\": \"");
    rosie_json_append_escaped(out, val ? val : "");
    rosie_str_append(out, comma ? "\",\n" : "\"\n");
}

static void iot_append_dev_kv_str(RosieStr *out, const char *key, const char *val, bool comma) {
    rosie_str_append(out, "      \"");
    rosie_json_append_escaped(out, key);
    rosie_str_append(out, "\": \"");
    rosie_json_append_escaped(out, val ? val : "");
    rosie_str_append(out, comma ? "\",\n" : "\"\n");
}

bool rosie_iot_config_load(const char *path, RosieIotConfig *out) {
    if (!out) return false;
    rosie_iot_config_init(out);

    char *owned_path = NULL;
    const char *use_path = path;
    if (!use_path || !*use_path) {
        owned_path = rosie_iot_config_default_path();
        use_path = owned_path;
    }
    if (!use_path || !*use_path) {
        free(owned_path);
        return false;
    }

    size_t raw_len = 0u;
    char *raw = rosie_fs_read_file(use_path, &raw_len);
    free(owned_path);
    if (!raw || raw_len == 0u) {
        free(raw);
        return false;
    }

    const char *start = skip_ws(raw);
    size_t trim_len = strlen(start);
    while (trim_len > 0u &&
           (start[trim_len - 1u] == ' ' || start[trim_len - 1u] == '\t' ||
            start[trim_len - 1u] == '\r' || start[trim_len - 1u] == '\n')) {
        trim_len--;
    }

    if (!is_valid_single_json_object(start, trim_len)) {
        rosie_secure_zero(raw, raw_len);
        free(raw);
        return false;
    }

    /* Compatibility with legacy `iot.json` + independent dual `mqtt_enabled` / `ha_enabled`. */
    bool has_enabled      = rosie_json_get_bool(start, "enabled", &out->enabled);
    bool has_mqtt_enabled = rosie_json_get_bool(start, "mqtt_enabled", &out->mqtt_enabled);
    bool has_ha_enabled   = rosie_json_get_bool(start, "ha_enabled", &out->ha_enabled);
    if (!has_enabled) out->enabled = true;

    char backend_str[32] = {0};
    bool has_backend = false;
    if (rosie_json_get_str(start, "backend", backend_str, sizeof(backend_str))) {
        has_backend = rosie_iot_backend_parse(backend_str, &out->backend);
    }

    (void)rosie_json_get_str(start, "mqtt_host", out->mqtt_host, sizeof(out->mqtt_host));
    int64_t port_i64 = 1883;
    if (rosie_json_get_int(start, "mqtt_port", &port_i64)) {
        out->mqtt_port = (port_i64 >= 1 && port_i64 <= 65535) ? (int)port_i64 : 1883;
    }
    (void)rosie_json_get_str(start, "mqtt_user", out->mqtt_user, sizeof(out->mqtt_user));
    (void)rosie_json_get_str(start, "mqtt_pass", out->mqtt_pass, sizeof(out->mqtt_pass));
    (void)rosie_json_get_str(start, "ha_url", out->ha_url, sizeof(out->ha_url));
    (void)rosie_json_get_str(start, "ha_token", out->ha_token, sizeof(out->ha_token));
    (void)rosie_json_get_str(start, "default_room", out->default_room, sizeof(out->default_room));

    if (has_mqtt_enabled || has_ha_enabled) {
        if (!has_mqtt_enabled) out->mqtt_enabled = (out->mqtt_host[0] != '\0' && out->enabled);
        if (!has_ha_enabled)   out->ha_enabled   = (out->ha_url[0] != '\0' && out->enabled);
        if (has_enabled && !out->enabled) {
            out->mqtt_enabled = false;
            out->ha_enabled   = false;
        }
        rosie_iot_config_sync_flags(out);
    } else if (!has_backend) {
        if (!out->enabled) {
            out->mqtt_enabled = false;
            out->ha_enabled   = false;
        } else {
            out->mqtt_enabled = (out->mqtt_host[0] != '\0');
            out->ha_enabled   = (out->ha_url[0] != '\0');
        }
        rosie_iot_config_sync_flags(out);
    } else {
        if (!has_enabled && out->backend == ROSIE_IOT_BACKEND_OFF) out->enabled = false;
        out->mqtt_enabled = out->enabled && (out->backend == ROSIE_IOT_BACKEND_MQTT || out->backend == ROSIE_IOT_BACKEND_BOTH);
        out->ha_enabled   = out->enabled && (out->backend == ROSIE_IOT_BACKEND_HA   || out->backend == ROSIE_IOT_BACKEND_BOTH);
        if (!out->enabled) out->backend = ROSIE_IOT_BACKEND_OFF;
    }

    const char *devs = rosie_json_find_key_shallow(start, "devices");
    if (devs && *devs == '[') {
        const char *arr_end = find_json_matching(devs, '[', ']');
        const char *p = devs + 1;
        while (arr_end && p < arr_end && out->device_count < ROSIE_IOT_MAX_DEVICES) {
            p = skip_ws(p);
            if (p >= arr_end || *p == ']') break;
            if (*p == ',') {
                p++;
                continue;
            }
            if (*p != '{') break;
            const char *obj_end = find_json_matching(p, '{', '}');
            if (!obj_end || obj_end >= arr_end) break;

            char *obj_slice = rosie_strndup(p, (size_t)(obj_end - p + 1));
            if (obj_slice) {
                RosieIotDevice dev;
                memset(&dev, 0, sizeof(dev));
                (void)rosie_json_get_str(obj_slice, "id", dev.id, sizeof(dev.id));
                (void)rosie_json_get_str(obj_slice, "name", dev.name, sizeof(dev.name));
                (void)rosie_json_get_str(obj_slice, "room", dev.room, sizeof(dev.room));
                (void)rosie_json_get_str(obj_slice, "mqtt_cmd_topic",
                                         dev.mqtt_cmd_topic, sizeof(dev.mqtt_cmd_topic));
                (void)rosie_json_get_str(obj_slice, "ha_entity_id",
                                         dev.ha_entity_id, sizeof(dev.ha_entity_id));
                char kind_str[32] = {0};
                if (rosie_json_get_str(obj_slice, "kind", kind_str, sizeof(kind_str))) {
                    dev.kind = rosie_iot_dev_kind_parse(kind_str);
                } else {
                    dev.kind = ROSIE_IOT_DEV_SWITCH;
                }
                if (dev.id[0] || dev.name[0]) {
                    if (!dev.id[0])   rosie_strlcpy(dev.id, dev.name, sizeof(dev.id));
                    if (!dev.name[0]) rosie_strlcpy(dev.name, dev.id, sizeof(dev.name));
                    out->devices[out->device_count++] = dev;
                }
                free(obj_slice);
            }
            p = obj_end + 1;
        }
    }

    rosie_secure_zero(raw, raw_len);
    free(raw);
    return true;
}

bool rosie_iot_config_save(const char *path, const RosieIotConfig *cfg) {
    if (!cfg) return false;

    char *owned_path = NULL;
    const char *use_path = path;
    if (!use_path || !*use_path) {
        owned_path = rosie_iot_config_default_path();
        use_path = owned_path;
    }
    if (!use_path || !*use_path) {
        free(owned_path);
        return false;
    }

    char *dir = rosie_fs_dirname(use_path);
    if (dir && *dir && !rosie_str_eq(dir, ".")) {
        (void)rosie_fs_mkdir_p(dir);
    }
    free(dir);

    int port = (cfg->mqtt_port >= 1 && cfg->mqtt_port <= 65535) ? cfg->mqtt_port : 1883;
    bool mqtt_on = cfg->mqtt_enabled || (cfg->enabled && (cfg->backend == ROSIE_IOT_BACKEND_MQTT || cfg->backend == ROSIE_IOT_BACKEND_BOTH));
    bool ha_on   = cfg->ha_enabled   || (cfg->enabled && (cfg->backend == ROSIE_IOT_BACKEND_HA   || cfg->backend == ROSIE_IOT_BACKEND_BOTH));
    RosieIotBackend eff_be = (mqtt_on && ha_on) ? ROSIE_IOT_BACKEND_BOTH
                           : mqtt_on            ? ROSIE_IOT_BACKEND_MQTT
                           : ha_on              ? ROSIE_IOT_BACKEND_HA
                                                : ROSIE_IOT_BACKEND_OFF;
    bool effective_enabled = (eff_be != ROSIE_IOT_BACKEND_OFF);

    RosieStr json;
    rosie_str_init(&json, 512u + cfg->device_count * 192u);
    rosie_str_append(&json, "{\n");
    rosie_str_append_fmt(&json, "  \"enabled\": %s,\n", effective_enabled ? "true" : "false");
    rosie_str_append_fmt(&json, "  \"mqtt_enabled\": %s,\n", mqtt_on ? "true" : "false");
    rosie_str_append_fmt(&json, "  \"ha_enabled\": %s,\n", ha_on ? "true" : "false");
    iot_append_json_kv_str(&json, "backend", rosie_iot_backend_name(eff_be), true);
    iot_append_json_kv_str(&json, "mqtt_host", cfg->mqtt_host, true);
    rosie_str_append_fmt(&json, "  \"mqtt_port\": %d,\n", port);
    iot_append_json_kv_str(&json, "mqtt_user", cfg->mqtt_user, true);
    iot_append_json_kv_str(&json, "mqtt_pass", cfg->mqtt_pass, true);
    iot_append_json_kv_str(&json, "ha_url", cfg->ha_url, true);
    iot_append_json_kv_str(&json, "ha_token", cfg->ha_token, true);
    iot_append_json_kv_str(&json, "default_room", cfg->default_room, true);
    rosie_str_append(&json, "  \"devices\": [");

    size_t n = cfg->device_count;
    if (n > ROSIE_IOT_MAX_DEVICES) n = ROSIE_IOT_MAX_DEVICES;
    if (n > 0u) rosie_str_append_char(&json, '\n');

    size_t written_devs = 0u;
    for (size_t i = 0u; i < n; i++) {
        const RosieIotDevice *d = &cfg->devices[i];
        if (!d->id[0] && !d->name[0]) continue;
        if (written_devs > 0u) rosie_str_append(&json, ",\n");
        const char *id_val   = d->id[0] ? d->id : d->name;
        const char *name_val = d->name[0] ? d->name : d->id;
        rosie_str_append(&json, "    {\n");
        iot_append_dev_kv_str(&json, "id", id_val, true);
        iot_append_dev_kv_str(&json, "name", name_val, true);
        iot_append_dev_kv_str(&json, "room", d->room, true);
        iot_append_dev_kv_str(&json, "kind", rosie_iot_dev_kind_name(d->kind), true);
        iot_append_dev_kv_str(&json, "mqtt_cmd_topic", d->mqtt_cmd_topic, true);
        iot_append_dev_kv_str(&json, "ha_entity_id", d->ha_entity_id, false);
        rosie_str_append(&json, "    }");
        written_devs++;
    }
    if (written_devs > 0u) {
        rosie_str_append(&json, "\n  ]\n}\n");
    } else {
        rosie_str_append(&json, "]\n}\n");
    }

    bool ok = false;
    if (json.data) {
        ok = rosie_fs_write_atomic_mode(use_path, json.data, json.len, 0600u);
        rosie_secure_zero(json.data, json.cap);
    }
    rosie_str_clear(&json);
    free(owned_path);
    return ok;
}

bool rosie_iot_hub_apply_config(RosieIotHub *hub, const RosieIotConfig *cfg) {
    if (!hub || !cfg) return false;
    hub->count = 0u;
    memset(hub->devices, 0, sizeof(hub->devices));

    size_t n = cfg->device_count;
    if (n > ROSIE_IOT_MAX_DEVICES) n = ROSIE_IOT_MAX_DEVICES;
    for (size_t i = 0u; i < n; i++) {
        const RosieIotDevice *d = &cfg->devices[i];
        if (!d->id[0] && !d->name[0]) continue;
        RosieIotDevice norm = *d;
        if (!norm.id[0])   rosie_strlcpy(norm.id, norm.name, sizeof(norm.id));
        if (!norm.name[0]) rosie_strlcpy(norm.name, norm.id, sizeof(norm.name));
        (void)rosie_iot_register_device(hub, &norm);
    }

    /* Dormant invariant: never mark hub enabled without an attached transport. */
    bool any_on = cfg->mqtt_enabled || cfg->ha_enabled ||
                  (cfg->enabled && cfg->backend != ROSIE_IOT_BACKEND_OFF);
    hub->enabled = any_on && (hub->transport != NULL);
    return true;
}

/* ---------- 6. SmartThings-Grade Live Auto-Discovery (Home Assistant + MQTT) ---------- */

static bool iot_infer_room_from_name(const char *name, char *room_out, size_t cap) {
    if (!name || !*name || !room_out || cap == 0u) return false;
    static const char *const k_rooms[] = {
        "living room", "bedroom", "office", "kitchen", "bathroom",
        "hallway", "garage", "dining room", "balcony", "study",
        "salon", "yatak odası", "mutfak", "banyo", "çalışma odası", "balkon"
    };
    char low[128];
    size_t n = strlen(name);
    if (n >= sizeof(low)) n = sizeof(low) - 1u;
    for (size_t i = 0u; i < n; i++) low[i] = ascii_tolower_ch(name[i]);
    low[n] = '\0';
    for (size_t i = 0u; i < ROSIE_ARRAY_LEN(k_rooms); i++) {
        if (strstr(low, k_rooms[i]) != NULL) {
            rosie_strlcpy(room_out, k_rooms[i], cap);
            return true;
        }
    }
    return false;
}

static bool iot_ha_domain_to_kind(const char *domain, RosieIotDevKind *out) {
    if (!domain || !out) return false;
    if (ascii_ieq(domain, "light"))               { *out = ROSIE_IOT_DEV_LIGHT;   return true; }
    if (ascii_ieq(domain, "switch") || ascii_ieq(domain, "fan") ||
        ascii_ieq(domain, "cover")  || ascii_ieq(domain, "scene") ||
        ascii_ieq(domain, "script") || ascii_ieq(domain, "input_boolean")) {
        *out = ROSIE_IOT_DEV_SWITCH;
        return true;
    }
    if (ascii_ieq(domain, "climate"))             { *out = ROSIE_IOT_DEV_CLIMATE; return true; }
    if (ascii_ieq(domain, "media_player"))        { *out = ROSIE_IOT_DEV_MEDIA;   return true; }
    if (ascii_ieq(domain, "lock"))                { *out = ROSIE_IOT_DEV_LOCK;    return true; }
    if (ascii_ieq(domain, "alarm_control_panel")) { *out = ROSIE_IOT_DEV_ALARM;   return true; }
    return false;
}

size_t rosie_iot_discover_ha_states_json(RosieIotConfig *cfg, const char *states_json) {
    if (!cfg || !states_json) return 0u;
    const char *p = skip_ws(states_json);
    if (*p != '[') return 0u;
    const char *arr_end = find_json_matching(p, '[', ']');
    if (!arr_end) return 0u;

    size_t added = 0u;
    p++;
    while (p < arr_end && cfg->device_count < ROSIE_IOT_MAX_DEVICES) {
        p = skip_ws(p);
        if (p >= arr_end || *p == ']') break;
        if (*p == ',') { p++; continue; }
        if (*p != '{') break;
        const char *obj_end = find_json_matching(p, '{', '}');
        if (!obj_end || obj_end >= arr_end) break;

        char *obj = rosie_strndup(p, (size_t)(obj_end - p + 1));
        if (obj) {
            char entity_id[96] = {0};
            char state_val[64] = {0};
            if (rosie_json_get_str(obj, "entity_id", entity_id, sizeof(entity_id)) &&
                entity_id[0]) {
                const char *dot = strchr(entity_id, '.');
                if (dot && dot > entity_id && dot[1]) {
                    char domain[32] = {0};
                    size_t dlen = (size_t)(dot - entity_id);
                    if (dlen < sizeof(domain)) {
                        memcpy(domain, entity_id, dlen);
                        domain[dlen] = '\0';
                    }
                    RosieIotDevKind kind = ROSIE_IOT_DEV_SWITCH;
                    bool keep = iot_ha_domain_to_kind(domain, &kind);

                    /* Also import temperature/humidity sensors cleanly. */
                    char dev_class[32] = {0};
                    char friendly[64]  = {0};
                    char area[48]      = {0};
                    const char *attrs = rosie_json_find_key_shallow(obj, "attributes");
                    if (attrs && *attrs == '{') {
                        const char *aend = find_json_matching(attrs, '{', '}');
                        if (aend) {
                            char *aslice = rosie_strndup(attrs, (size_t)(aend - attrs + 1));
                            if (aslice) {
                                (void)rosie_json_get_str(aslice, "friendly_name", friendly, sizeof(friendly));
                                (void)rosie_json_get_str(aslice, "device_class", dev_class, sizeof(dev_class));
                                (void)rosie_json_get_str(aslice, "area", area, sizeof(area));
                                free(aslice);
                            }
                        }
                    }
                    if (!keep && ascii_ieq(domain, "sensor") &&
                        (ascii_ieq(dev_class, "temperature") || ascii_ieq(dev_class, "humidity"))) {
                        kind = ROSIE_IOT_DEV_SENSOR;
                        keep = true;
                    }

                    if (keep) {
                        (void)rosie_json_get_str(obj, "state", state_val, sizeof(state_val));
                        RosieIotDevice dev;
                        memset(&dev, 0, sizeof(dev));
                        rosie_strlcpy(dev.id, dot + 1, sizeof(dev.id));
                        rosie_strlcpy(dev.name, friendly[0] ? friendly : (dot + 1), sizeof(dev.name));
                        if (area[0]) {
                            rosie_strlcpy(dev.room, area, sizeof(dev.room));
                        } else if (!iot_infer_room_from_name(dev.name, dev.room, sizeof(dev.room)) &&
                                   cfg->default_room[0]) {
                            rosie_strlcpy(dev.room, cfg->default_room, sizeof(dev.room));
                        }
                        rosie_strlcpy(dev.ha_entity_id, entity_id, sizeof(dev.ha_entity_id));
                        dev.kind = kind;
                        rosie_strlcpy(dev.state_str, state_val, sizeof(dev.state_str));
                        dev.state_on = state_string_is_on(state_val);
                        if (rosie_iot_config_upsert_device(cfg, &dev)) added++;
                    }
                }
            }
            free(obj);
        }
        p = obj_end + 1;
    }
    return added;
}

size_t rosie_iot_discover_mqtt_payload(RosieIotConfig *cfg,
                                       const char *topic,
                                       const char *payload) {
    if (!cfg || !topic || !*topic || !payload || !*payload) return 0u;
    const char *p = skip_ws(payload);

    /* Case A: Zigbee2MQTT bridge devices JSON array (`zigbee2mqtt/bridge/devices`) */
    if (strstr(topic, "bridge/devices") != NULL && *p == '[') {
        const char *arr_end = find_json_matching(p, '[', ']');
        if (!arr_end) return 0u;
        size_t added = 0u;
        p++;
        while (p < arr_end && cfg->device_count < ROSIE_IOT_MAX_DEVICES) {
            p = skip_ws(p);
            if (p >= arr_end || *p == ']') break;
            if (*p == ',') { p++; continue; }
            if (*p != '{') break;
            const char *obj_end = find_json_matching(p, '{', '}');
            if (!obj_end || obj_end >= arr_end) break;
            char *obj = rosie_strndup(p, (size_t)(obj_end - p + 1));
            if (obj) {
                char fname[64] = {0}, dtype[32] = {0};
                (void)rosie_json_get_str(obj, "friendly_name", fname, sizeof(fname));
                (void)rosie_json_get_str(obj, "type", dtype, sizeof(dtype));
                if (fname[0] && !ascii_ieq(dtype, "Coordinator")) {
                    RosieIotDevice dev;
                    memset(&dev, 0, sizeof(dev));
                    rosie_strlcpy(dev.id, fname, sizeof(dev.id));
                    rosie_strlcpy(dev.name, fname, sizeof(dev.name));
                    if (!iot_infer_room_from_name(fname, dev.room, sizeof(dev.room)) &&
                        cfg->default_room[0]) {
                        rosie_strlcpy(dev.room, cfg->default_room, sizeof(dev.room));
                    }
                    snprintf(dev.mqtt_cmd_topic, sizeof(dev.mqtt_cmd_topic),
                             "zigbee2mqtt/%s/set", fname);
                    dev.kind = (strstr(obj, "\"brightness\"") != NULL || strstr(obj, "\"light\"") != NULL)
                               ? ROSIE_IOT_DEV_LIGHT : ROSIE_IOT_DEV_SWITCH;
                    if (rosie_iot_config_upsert_device(cfg, &dev)) added++;
                }
                free(obj);
            }
            p = obj_end + 1;
        }
        return added;
    }

    /* Case B: Home Assistant MQTT Auto-Discovery (`homeassistant/<component>/.../config`) */
    if (*p != '{') return 0u;
    char cmd_topic[160] = {0};
    if (!rosie_json_get_str(p, "command_topic", cmd_topic, sizeof(cmd_topic))) {
        (void)rosie_json_get_str(p, "cmd_t", cmd_topic, sizeof(cmd_topic));
    }
    if (!cmd_topic[0]) return 0u;

    char name[64] = {0}, uid[64] = {0}, area[48] = {0};
    (void)rosie_json_get_str(p, "name", name, sizeof(name));
    if (!rosie_json_get_str(p, "unique_id", uid, sizeof(uid))) {
        (void)rosie_json_get_str(p, "uniq_id", uid, sizeof(uid));
    }
    (void)rosie_json_get_str(p, "suggested_area", area, sizeof(area));
    if (!area[0]) {
        const char *dobj = rosie_json_find_key_shallow(p, "device");
        if (!dobj) dobj = rosie_json_find_key_shallow(p, "dev");
        if (dobj && *dobj == '{') {
            const char *dend = find_json_matching(dobj, '{', '}');
            if (dend) {
                char *ds = rosie_strndup(dobj, (size_t)(dend - dobj + 1));
                if (ds) {
                    (void)rosie_json_get_str(ds, "suggested_area", area, sizeof(area));
                    if (!area[0]) (void)rosie_json_get_str(ds, "sa", area, sizeof(area));
                    if (!name[0]) (void)rosie_json_get_str(ds, "name", name, sizeof(name));
                    free(ds);
                }
            }
        }
    }

    /* Extract component from `homeassistant/<component>/...` */
    RosieIotDevKind kind = ROSIE_IOT_DEV_SWITCH;
    const char *s1 = strchr(topic, '/');
    if (s1 && s1[1]) {
        const char *s2 = strchr(s1 + 1, '/');
        char comp[32] = {0};
        size_t clen = s2 ? (size_t)(s2 - (s1 + 1)) : strlen(s1 + 1);
        if (clen < sizeof(comp)) {
            memcpy(comp, s1 + 1, clen);
            comp[clen] = '\0';
            (void)iot_ha_domain_to_kind(comp, &kind);
        }
    }

    RosieIotDevice dev;
    memset(&dev, 0, sizeof(dev));
    rosie_strlcpy(dev.id, uid[0] ? uid : (name[0] ? name : cmd_topic), sizeof(dev.id));
    rosie_strlcpy(dev.name, name[0] ? name : dev.id, sizeof(dev.name));
    if (area[0]) {
        rosie_strlcpy(dev.room, area, sizeof(dev.room));
    } else if (!iot_infer_room_from_name(dev.name, dev.room, sizeof(dev.room)) &&
               cfg->default_room[0]) {
        rosie_strlcpy(dev.room, cfg->default_room, sizeof(dev.room));
    }
    rosie_strlcpy(dev.mqtt_cmd_topic, cmd_topic, sizeof(dev.mqtt_cmd_topic));
    dev.kind = kind;
    return rosie_iot_config_upsert_device(cfg, &dev) ? 1u : 0u;
}

static bool iot_sock_send_all(int fd, const uint8_t *buf, size_t len) {
    size_t off = 0u;
    while (off < len) {
#ifdef _WIN32
        int nw = send((SOCKET)fd, (const char *)(buf + off), (int)(len - off), 0);
        if (nw > 0) off += (size_t)nw;
        else return false;
#else
        ssize_t nw = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (nw > 0) off += (size_t)nw;
        else if (nw < 0 && errno == EINTR) continue;
        else return false;
#endif
    }
    return true;
}

static int iot_discover_mqtt_live(RosieIotConfig *cfg) {
    if (!cfg || !cfg->mqtt_enabled || !cfg->mqtt_host[0]) return -1;
    int port = (cfg->mqtt_port >= 1 && cfg->mqtt_port <= 65535) ? cfg->mqtt_port : 1883;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return -1;
#endif
    char port_s[16];
    snprintf(port_s, sizeof(port_s), "%d", port);
    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family   = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    if (getaddrinfo(cfg->mqtt_host, port_s, &hints, &res) != 0 || !res) {
#ifdef _WIN32
        WSACleanup();
#endif
        return -1;
    }

    int fd = -1;
    for (struct addrinfo *ai = res; ai; ai = ai->ai_next) {
#ifdef _WIN32
        SOCKET s = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (s == INVALID_SOCKET) continue;
        DWORD tv_ms = 2000u;
        setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&tv_ms, sizeof(tv_ms));
        setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&tv_ms, sizeof(tv_ms));
        if (connect(s, ai->ai_addr, (int)ai->ai_addrlen) == 0) { fd = (int)s; break; }
        closesocket(s);
#else
        int s = socket(ai->ai_family, ai->ai_socktype | SOCK_CLOEXEC, ai->ai_protocol);
        if (s < 0) continue;
        struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
        (void)setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
        (void)setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
        if (connect(s, ai->ai_addr, ai->ai_addrlen) == 0) { fd = s; break; }
        close(s);
#endif
    }
    freeaddrinfo(res);
    if (fd < 0) {
#ifdef _WIN32
        WSACleanup();
#endif
        return -1;
    }

    int found = -1;
    uint8_t pkt[1024];
    size_t clen = rosie_mqtt_encode_connect("rosie-discover",
                                            cfg->mqtt_user[0] ? cfg->mqtt_user : NULL,
                                            cfg->mqtt_pass[0] ? cfg->mqtt_pass : NULL,
                                            15u, pkt, sizeof(pkt));
    if (clen > 0u && iot_sock_send_all(fd, pkt, clen)) {
        uint8_t rx[8192];
        size_t rx_len = 0u;
        bool connacked = false;
        int64_t deadline = rosie_time_monotonic_us() + 1200000LL; /* 1.2s bounded drain */
        while (rosie_time_monotonic_us() < deadline && rx_len < sizeof(rx)) {
#ifdef _WIN32
            fd_set rfds;
            FD_ZERO(&rfds);
            FD_SET((SOCKET)fd, &rfds);
            struct timeval pt = { .tv_sec = 0, .tv_usec = 200000 };
            if (select(0, &rfds, NULL, NULL, &pt) <= 0) {
                if (connacked) break;
                continue;
            }
            int nr = recv((SOCKET)fd, (char *)(rx + rx_len), (int)(sizeof(rx) - rx_len), 0);
#else
            struct pollfd pfd = { .fd = fd, .events = POLLIN };
            int pr = poll(&pfd, 1, 200);
            if (pr <= 0) {
                if (connacked) break;
                continue;
            }
            ssize_t nr = recv(fd, rx + rx_len, sizeof(rx) - rx_len, 0);
#endif
            if (nr <= 0) break;
            rx_len += (size_t)nr;

            size_t off = 0u;
            while (off < rx_len) {
                RosieMqttPacket mp;
                int dc = rosie_mqtt_decode(rx + off, rx_len - off, &mp);
                if (dc == 0) break;
                if (dc < 0) { off = rx_len; break; }
                off += mp.bytes_consumed;
                if (mp.packet_type == ROSIE_MQTT_CONNACK && mp.connack_rc == 0u && !connacked) {
                    connacked = true;
                    found = 0;
                    size_t s1 = rosie_mqtt_encode_subscribe(1u, "homeassistant/+/+/config", pkt, sizeof(pkt));
                    if (s1 > 0u) (void)iot_sock_send_all(fd, pkt, s1);
                    size_t s2 = rosie_mqtt_encode_subscribe(2u, "homeassistant/+/+/+/config", pkt, sizeof(pkt));
                    if (s2 > 0u) (void)iot_sock_send_all(fd, pkt, s2);
                    size_t s3 = rosie_mqtt_encode_subscribe(3u, "zigbee2mqtt/bridge/devices", pkt, sizeof(pkt));
                    if (s3 > 0u) (void)iot_sock_send_all(fd, pkt, s3);
                } else if (mp.packet_type == ROSIE_MQTT_PUBLISH && mp.topic[0] && mp.payload_len > 0u) {
                    char pbuf[513];
                    size_t pl = mp.payload_len < 512u ? mp.payload_len : 512u;
                    memcpy(pbuf, mp.payload, pl);
                    pbuf[pl] = '\0';
                    found += (int)rosie_iot_discover_mqtt_payload(cfg, mp.topic, pbuf);
                }
            }
            if (off > 0u && off < rx_len) {
                memmove(rx, rx + off, rx_len - off);
                rx_len -= off;
            } else if (off >= rx_len) {
                rx_len = 0u;
            }
        }
        size_t dlen = rosie_mqtt_encode_disconnect(pkt, sizeof(pkt));
        if (dlen > 0u) (void)iot_sock_send_all(fd, pkt, dlen);
    }

#ifdef _WIN32
    closesocket((SOCKET)fd);
    WSACleanup();
#else
    close(fd);
#endif
    return found;
}

static bool iot_ha_url_valid(const char *url) {
    if (!url || !*url) return false;
    if (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0) return false;
    for (const unsigned char *p = (const unsigned char *)url; *p; p++) {
        if (*p < 0x21u || *p == 0x7Fu || *p == '"' || *p == '\\') return false;
    }
    return true;
}

static int iot_discover_ha_live(RosieIotConfig *cfg) {
    if (!cfg || !cfg->ha_enabled || !iot_ha_url_valid(cfg->ha_url) || !cfg->ha_token[0]) {
        return -1;
    }
    for (const unsigned char *p = (const unsigned char *)cfg->ha_token; *p; p++) {
        if (*p == '\r' || *p == '\n' || *p == '"') return -1;
    }

    char base[256];
    rosie_strlcpy(base, cfg->ha_url, sizeof(base));
    size_t bl = strlen(base);
    while (bl > 0u && base[bl - 1u] == '/') base[--bl] = '\0';

    char url[300];
    snprintf(url, sizeof(url), "%s/api/states", base);

    char cfg_buf[640];
    snprintf(cfg_buf, sizeof(cfg_buf),
             "header = \"Authorization: Bearer %s\"\n"
             "header = \"Accept: application/json\"\n"
             "url = \"%s\"\n",
             cfg->ha_token, url);

    RosieStr body;
    rosie_str_init(&body, 4096u);
    int exit_rc = -1;

#ifndef _WIN32
    int in_p[2] = { -1, -1 }, out_p[2] = { -1, -1 };
    if (pipe(in_p) == 0 && pipe(out_p) == 0) {
        (void)fcntl(in_p[0], F_SETFD, FD_CLOEXEC);
        (void)fcntl(in_p[1], F_SETFD, FD_CLOEXEC);
        (void)fcntl(out_p[0], F_SETFD, FD_CLOEXEC);
        (void)fcntl(out_p[1], F_SETFD, FD_CLOEXEC);
        pid_t pid = fork();
        if (pid == 0) {
            (void)dup2(in_p[0], STDIN_FILENO);
            (void)dup2(out_p[1], STDOUT_FILENO);
            int dn = open("/dev/null", O_WRONLY);
            if (dn >= 0) { (void)dup2(dn, STDERR_FILENO); close(dn); }
            close(in_p[0]); close(in_p[1]);
            close(out_p[0]); close(out_p[1]);
            const char *argv[] = { "curl", "-fsS", "--max-time", "3", "-K", "-", NULL };
            execvp("curl", (char *const *)argv);
            _exit(127);
        }
        close(in_p[0]);
        close(out_p[1]);
        if (pid > 0) {
            size_t cl = strlen(cfg_buf), off = 0u;
            while (off < cl) {
                ssize_t nw = write(in_p[1], cfg_buf + off, cl - off);
                if (nw > 0) off += (size_t)nw;
                else if (nw < 0 && errno == EINTR) continue;
                else break;
            }
            close(in_p[1]);
            char tmp[2048];
            for (;;) {
                ssize_t nr = read(out_p[0], tmp, sizeof(tmp));
                if (nr > 0 && body.len < 262144u) rosie_str_append_len(&body, tmp, (size_t)nr);
                else if (nr < 0 && errno == EINTR) continue;
                else break;
            }
            close(out_p[0]);
            int st = 0;
            while (waitpid(pid, &st, 0) < 0 && errno == EINTR) {}
            if (WIFEXITED(st)) exit_rc = WEXITSTATUS(st);
        } else {
            close(in_p[1]);
            close(out_p[0]);
        }
    } else {
        if (in_p[0] >= 0) { close(in_p[0]); close(in_p[1]); }
        if (out_p[0] >= 0) { close(out_p[0]); close(out_p[1]); }
    }
#else
    SECURITY_ATTRIBUTES sa = { sizeof(sa), NULL, TRUE };
    HANDLE in_r = NULL, in_w = NULL, out_r = NULL, out_w = NULL;
    if (CreatePipe(&in_r, &in_w, &sa, 0) && CreatePipe(&out_r, &out_w, &sa, 0)) {
        SetHandleInformation(in_w, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        STARTUPINFOW si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        si.hStdInput  = in_r;
        si.hStdOutput = out_w;
        si.hStdError  = out_w;
        wchar_t cmd[128] = L"curl.exe -fsS --max-time 3 -K -";
        if (CreateProcessW(NULL, cmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            CloseHandle(in_r); in_r = NULL;
            CloseHandle(out_w); out_w = NULL;
            DWORD nw = 0;
            WriteFile(in_w, cfg_buf, (DWORD)strlen(cfg_buf), &nw, NULL);
            CloseHandle(in_w); in_w = NULL;
            char tmp[2048];
            DWORD nr = 0;
            while (ReadFile(out_r, tmp, sizeof(tmp), &nr, NULL) && nr > 0 && body.len < 262144u) {
                rosie_str_append_len(&body, tmp, (size_t)nr);
            }
            WaitForSingleObject(pi.hProcess, 3500u);
            DWORD ec = 1;
            if (GetExitCodeProcess(pi.hProcess, &ec)) exit_rc = (int)ec;
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
    }
    if (in_r)  CloseHandle(in_r);
    if (in_w)  CloseHandle(in_w);
    if (out_r) CloseHandle(out_r);
    if (out_w) CloseHandle(out_w);
#endif
    rosie_secure_zero(cfg_buf, sizeof(cfg_buf));

    int found = -1;
    if (exit_rc == 0 && body.data && body.len > 0u) {
        found = (int)rosie_iot_discover_ha_states_json(cfg, body.data);
    }
    rosie_str_clear(&body);
    return found;
}

int rosie_iot_discover_live(RosieIotConfig *cfg, char *summary_out, size_t summary_cap) {
    if (summary_out && summary_cap > 0u) summary_out[0] = '\0';
    if (!cfg) return -1;
    rosie_iot_config_sync_flags(cfg);
    if (!cfg->mqtt_enabled && !cfg->ha_enabled) {
        if (summary_out && summary_cap > 0u) {
            rosie_strlcpy(summary_out, "Enable MQTT or Home Assistant first", summary_cap);
        }
        return -1;
    }

    int ha_n   = cfg->ha_enabled   ? iot_discover_ha_live(cfg)   : -2;
    int mqtt_n = cfg->mqtt_enabled ? iot_discover_mqtt_live(cfg) : -2;
    bool any_ok = (ha_n >= 0 || mqtt_n >= 0);
    int total = (ha_n > 0 ? ha_n : 0) + (mqtt_n > 0 ? mqtt_n : 0);

    if (summary_out && summary_cap > 0u) {
        if (!any_ok) {
            rosie_strlcpy(summary_out, "Could not reach configured broker / HA URL", summary_cap);
        } else if (ha_n >= 0 && mqtt_n >= 0) {
            snprintf(summary_out, summary_cap, "Synced %d devices (HA: %d · MQTT: %d)", total, ha_n, mqtt_n);
        } else if (ha_n >= 0) {
            snprintf(summary_out, summary_cap, "Synced %d Home Assistant devices", ha_n);
        } else {
            snprintf(summary_out, summary_cap, "Synced %d MQTT devices", mqtt_n);
        }
    }
    return any_ok ? total : -1;
}
