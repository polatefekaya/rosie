/* Pure C17 Authenticated AEAD-UDP Media & Pointer Fast Lane implementation. */
#ifdef __linux__
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#endif

#include "core/rosie_udp_media.h"

#include <errno.h>
#include <string.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>
#endif

static void wr_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static void wr_u64(uint8_t *p, uint64_t v) {
    wr_u32(p, (uint32_t)(v & 0xFFFFFFFFu));
    wr_u32(p + 4, (uint32_t)(v >> 32));
}
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static uint64_t rd_u64(const uint8_t *p) {
    return (uint64_t)rd_u32(p) | ((uint64_t)rd_u32(p + 4) << 32);
}

static void build_iv(uint32_t dir, uint64_t seq, uint8_t iv[ROSIE_GCM_NONCE_BYTES]) {
    wr_u32(iv, dir);
    wr_u64(iv + 4, seq);
}

void rosie_udp_replay_reset(RosieUdpReplayWin *w) {
    if (w) memset(w, 0, sizeof(*w));
}

bool rosie_udp_replay_check_and_accept(RosieUdpReplayWin *w, uint64_t seq) {
    if (!w || seq == 0u) return false;
    if (!w->initialized) {
        w->initialized = true;
        w->max_seq = seq;
        w->mask = 1ULL;
        return true;
    }
    if (seq > w->max_seq) {
        uint64_t diff = seq - w->max_seq;
        if (diff >= 64u) w->mask = 1ULL;
        else             w->mask = (w->mask << diff) | 1ULL;
        w->max_seq = seq;
        return true;
    }
    uint64_t age = w->max_seq - seq;
    if (age >= 64u) return false;
    uint64_t bit = 1ULL << age;
    if (w->mask & bit) return false;
    w->mask |= bit;
    return true;
}

bool rosie_udp_peek_header(const uint8_t *pkt, size_t pkt_len, RosieUdpHeader *hdr_out) {
    if (!pkt || !hdr_out || pkt_len < ROSIE_UDP_HDR_BYTES + ROSIE_UDP_TAG_BYTES) return false;
    if (pkt[0] != ROSIE_UDP_MAGIC0 || pkt[1] != ROSIE_UDP_MAGIC1 || pkt[2] != ROSIE_UDP_VERSION) {
        return false;
    }
    hdr_out->pkt_type   = pkt[3];
    hdr_out->session_id = rd_u32(pkt + 4);
    hdr_out->nonce_seq  = rd_u64(pkt + 8);
    return hdr_out->session_id != 0u && hdr_out->nonce_seq != 0u;
}

size_t rosie_udp_seal(const uint8_t  key[ROSIE_AES256_KEY_BYTES],
                      uint32_t       dir,
                      uint8_t        pkt_type,
                      uint32_t       session_id,
                      uint64_t       nonce_seq,
                      const uint8_t *pt,
                      size_t         pt_len,
                      uint8_t       *out,
                      size_t         out_cap) {
    if (!key || !out || session_id == 0u || nonce_seq == 0u) return 0u;
    if (pt_len > ROSIE_UDP_MAX_PAYLOAD || (pt_len > 0u && !pt)) return 0u;
    size_t total = ROSIE_UDP_HDR_BYTES + pt_len + ROSIE_UDP_TAG_BYTES;
    if (out_cap < total) return 0u;

    out[0] = ROSIE_UDP_MAGIC0;
    out[1] = ROSIE_UDP_MAGIC1;
    out[2] = ROSIE_UDP_VERSION;
    out[3] = pkt_type;
    wr_u32(out + 4, session_id);
    wr_u64(out + 8, nonce_seq);

    uint8_t iv[ROSIE_GCM_NONCE_BYTES];
    build_iv(dir, nonce_seq, iv);

    if (!rosie_aes256_gcm_encrypt(key, iv, out, ROSIE_UDP_HDR_BYTES,
                                  pt, pt_len, out + ROSIE_UDP_HDR_BYTES,
                                  out + ROSIE_UDP_HDR_BYTES + pt_len)) {
        return 0u;
    }
    return total;
}

bool rosie_udp_open(const uint8_t      key[ROSIE_AES256_KEY_BYTES],
                    uint32_t           expected_dir,
                    RosieUdpReplayWin *replay_opt,
                    const uint8_t     *pkt,
                    size_t             pkt_len,
                    RosieUdpHeader    *hdr_out,
                    uint8_t           *pt_out,
                    size_t             pt_cap,
                    size_t            *pt_len_out) {
    if (!key || !pkt || !hdr_out || !pt_len_out) return false;
    RosieUdpHeader h;
    if (!rosie_udp_peek_header(pkt, pkt_len, &h)) return false;

    size_t ct_len = pkt_len - ROSIE_UDP_HDR_BYTES - ROSIE_UDP_TAG_BYTES;
    if (ct_len > ROSIE_UDP_MAX_PAYLOAD || ct_len > pt_cap) return false;

    uint8_t iv[ROSIE_GCM_NONCE_BYTES];
    build_iv(expected_dir, h.nonce_seq, iv);

    if (!rosie_aes256_gcm_decrypt(key, iv, pkt, ROSIE_UDP_HDR_BYTES,
                                  pkt + ROSIE_UDP_HDR_BYTES, ct_len,
                                  pkt + ROSIE_UDP_HDR_BYTES + ct_len,
                                  pt_out)) {
        return false;
    }
    /* Enforce anti-replay ONLY AFTER authentic GCM verification so forged packets never poison state! */
    if (replay_opt && !rosie_udp_replay_check_and_accept(replay_opt, h.nonce_seq)) {
        return false;
    }
    *hdr_out    = h;
    *pt_len_out = ct_len;
    return true;
}

RosieSocket rosie_udp_bind(const char *bind_addr, uint16_t port_hint, uint16_t *actual_port_out) {
    if (actual_port_out) *actual_port_out = 0u;
    if (!rosie_net_init()) return ROSIE_INVALID_SOCKET;

#ifdef _WIN32
    SOCKET fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd == INVALID_SOCKET) return ROSIE_INVALID_SOCKET;
    u_long nb = 1u;
    ioctlsocket(fd, FIONBIO, &nb);
    int rbuf = 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, (const char *)&rbuf, sizeof(rbuf));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&rbuf, sizeof(rbuf));
#else
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return ROSIE_INVALID_SOCKET;
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int rbuf = 1024 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &rbuf, sizeof(rbuf));
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rbuf, sizeof(rbuf));
#endif

    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port   = htons(port_hint);
    if (!bind_addr || !*bind_addr || strcmp(bind_addr, "0.0.0.0") == 0) {
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (inet_pton(AF_INET, bind_addr, &sa.sin_addr) != 1) {
        sa.sin_addr.s_addr = htonl(INADDR_ANY);
    }

    if (bind(fd, (struct sockaddr *)&sa, (socklen_t)sizeof(sa)) != 0) {
        if (port_hint != 0u) {
            /* Fall back to ephemeral UDP port if TCP port is unavailable on UDP */
            sa.sin_port = 0u;
            if (bind(fd, (struct sockaddr *)&sa, (socklen_t)sizeof(sa)) != 0) {
                rosie_sock_close((RosieSocket)fd);
                return ROSIE_INVALID_SOCKET;
            }
        } else {
            rosie_sock_close((RosieSocket)fd);
            return ROSIE_INVALID_SOCKET;
        }
    }

    struct sockaddr_in bound;
    socklen_t blen = (socklen_t)sizeof(bound);
    if (getsockname(fd, (struct sockaddr *)&bound, &blen) == 0 && actual_port_out) {
        *actual_port_out = ntohs(bound.sin_port);
    }
    return (RosieSocket)fd;
}

bool rosie_udp_sendto(RosieSocket fd, const RosieUdpAddr *addr, const uint8_t *buf, size_t len) {
    if (fd == ROSIE_INVALID_SOCKET || !addr || !addr->valid || !buf || len == 0u) return false;
#ifdef _WIN32
    int rc = sendto((SOCKET)fd, (const char *)buf, (int)len, 0,
                    (const struct sockaddr *)addr->raw, (int)addr->len);
    return rc == (int)len;
#else
    ssize_t rc = sendto(fd, buf, len, 0, (const struct sockaddr *)addr->raw, (socklen_t)addr->len);
    return rc == (ssize_t)len;
#endif
}

int rosie_udp_recvfrom(RosieSocket fd, uint8_t *buf, size_t cap, RosieUdpAddr *from_out) {
    if (fd == ROSIE_INVALID_SOCKET || !buf || cap == 0u) return -1;
    struct sockaddr_storage ss;
    memset(&ss, 0, sizeof(ss));
    socklen_t slen = (socklen_t)sizeof(ss);
#ifdef _WIN32
    int n = recvfrom((SOCKET)fd, (char *)buf, (int)cap, 0, (struct sockaddr *)&ss, &slen);
    if (n <= 0) return (WSAGetLastError() == WSAEWOULDBLOCK) ? 0 : -1;
#else
    ssize_t n = recvfrom(fd, buf, cap, 0, (struct sockaddr *)&ss, &slen);
    if (n < 0) return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    if (n == 0) return 0;
#endif
    if (from_out && (size_t)slen <= sizeof(from_out->raw)) {
        memcpy(from_out->raw, &ss, (size_t)slen);
        from_out->len   = (uint32_t)slen;
        from_out->valid = true;
    }
    return (int)n;
}

uint32_t rosie_udp_video_packet_count(uint32_t data_len) {
    if (data_len == 0u) return 0u;
    uint32_t nfrags = (data_len + ROSIE_UDP_VIDEO_MAX_CHUNK - 1u) / ROSIE_UDP_VIDEO_MAX_CHUNK;
    if (nfrags == 0u || nfrags > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;
    if (nfrags < 2u) return nfrags;
    if (nfrags <= ROSIE_UDP_FEC_GROUP) return nfrags + 1u;
    uint32_t nblocks = (nfrags + ROSIE_UDP_FEC_GROUP - 1u) / ROSIE_UDP_FEC_GROUP;
    /* Trailing singleton block of 1 fragment doesn't need its own XOR parity */
    if ((nfrags % ROSIE_UDP_FEC_GROUP) == 1u) nblocks--;
    return nfrags + nblocks;
}

bool rosie_udp_compute_block_fec(const uint8_t *data,
                                 uint32_t       data_len,
                                 uint32_t       blk_start,
                                 uint32_t       blk_len,
                                 uint8_t       *parity_out,
                                 uint16_t      *parity_len_out,
                                 uint16_t      *blk_last_len_out) {
    if (!data || data_len == 0u || blk_len < 2u || blk_len > ROSIE_UDP_FEC_GROUP ||
        !parity_out || !parity_len_out || !blk_last_len_out) {
        return false;
    }
    uint32_t nfrags = (data_len + ROSIE_UDP_VIDEO_MAX_CHUNK - 1u) / ROSIE_UDP_VIDEO_MAX_CHUNK;
    if (blk_start >= nfrags || blk_start + blk_len > nfrags) return false;

    memset(parity_out, 0, ROSIE_UDP_VIDEO_MAX_CHUNK);
    uint16_t max_c = 0u;
    uint16_t last_c = 0u;
    for (uint32_t i = 0u; i < blk_len; i++) {
        uint32_t idx = blk_start + i;
        size_t off   = (size_t)idx * ROSIE_UDP_VIDEO_MAX_CHUNK;
        size_t rem   = (size_t)data_len - off;
        size_t chunk = rem > ROSIE_UDP_VIDEO_MAX_CHUNK ? ROSIE_UDP_VIDEO_MAX_CHUNK : rem;
        for (size_t b = 0u; b < chunk; b++) {
            parity_out[b] ^= data[off + b];
        }
        if ((uint16_t)chunk > max_c) max_c = (uint16_t)chunk;
        if (i + 1u == blk_len) last_c = (uint16_t)chunk;
    }
    *parity_len_out   = max_c;
    *blk_last_len_out = last_c;
    return max_c > 0u;
}

uint32_t rosie_udp_compute_xor_fec(const uint8_t *data,
                                   uint32_t       data_len,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *last_chunk_len_out) {
    if (!data || data_len == 0u || !parity_out || !parity_len_out || !last_chunk_len_out) return 0u;
    uint32_t nfrags = (data_len + ROSIE_UDP_VIDEO_MAX_CHUNK - 1u) / ROSIE_UDP_VIDEO_MAX_CHUNK;
    if (nfrags < 2u || nfrags > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;
    memset(parity_out, 0, ROSIE_UDP_VIDEO_MAX_CHUNK);
    uint16_t last_len = 0u;
    for (uint32_t idx = 0u; idx < nfrags; idx++) {
        size_t off   = (size_t)idx * ROSIE_UDP_VIDEO_MAX_CHUNK;
        size_t rem   = (size_t)data_len - off;
        size_t chunk = rem > ROSIE_UDP_VIDEO_MAX_CHUNK ? ROSIE_UDP_VIDEO_MAX_CHUNK : rem;
        for (size_t b = 0u; b < chunk; b++) {
            parity_out[b] ^= data[off + b];
        }
        if (idx + 1u == nfrags) last_len = (uint16_t)chunk;
    }
    *parity_len_out     = (uint16_t)ROSIE_UDP_VIDEO_MAX_CHUNK;
    *last_chunk_len_out = last_len;
    return nfrags;
}

static void udp_micro_pace(void) {
#ifdef _WIN32
    SwitchToThread();
#else
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 45000L }; /* 45 us yield prevents Wi-Fi/WireGuard burst tail-drops */
    (void)nanosleep(&ts, NULL);
#endif
}

uint32_t rosie_udp_send_video_frame(RosieSocket              fd,
                                    const RosieUdpAddr      *peer,
                                    const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                    uint32_t                 session_id,
                                    uint64_t                *tx_seq_io,
                                    const VwpScreenFrameMsg *f) {
    if (fd == ROSIE_INVALID_SOCKET || !peer || !peer->valid || !key || !tx_seq_io || !f ||
        !f->data || f->data_len == 0u) {
        return 0u;
    }
    uint32_t frag_cnt = (f->data_len + ROSIE_UDP_VIDEO_MAX_CHUNK - 1u) / ROSIE_UDP_VIDEO_MAX_CHUNK;
    if (frag_cnt == 0u || frag_cnt > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;

    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];
    uint8_t pkt[ROSIE_UDP_MAX_PACKET];
    uint32_t sent = 0u;
    bool use_block_fec = (frag_cnt > ROSIE_UDP_FEC_GROUP);

    for (uint32_t idx = 0u; idx < frag_cnt; idx++) {
        size_t off = (size_t)idx * ROSIE_UDP_VIDEO_MAX_CHUNK;
        size_t rem = (size_t)f->data_len - off;
        size_t chunk = rem > ROSIE_UDP_VIDEO_MAX_CHUNK ? ROSIE_UDP_VIDEO_MAX_CHUNK : rem;

        wr_u32(pt + 0,  f->frame_seq);
        wr_u16(pt + 4,  (uint16_t)idx);
        wr_u16(pt + 6,  (uint16_t)frag_cnt);
        pt[8] = f->flags;
        pt[9] = f->codec;
        wr_u16(pt + 10, f->src_w);
        wr_u16(pt + 12, f->src_h);
        wr_u16(pt + 14, f->stream_w);
        wr_u16(pt + 16, f->stream_h);
        wr_u16(pt + 18, f->rect_x);
        wr_u16(pt + 20, f->rect_y);
        wr_u16(pt + 22, f->rect_w);
        wr_u16(pt + 24, f->rect_h);
        wr_u16(pt + 26, f->cursor_x);
        wr_u16(pt + 28, f->cursor_y);
        wr_u32(pt + 30, f->encode_us);
        memcpy(pt + ROSIE_UDP_VIDEO_FRAG_HDR, f->data + off, chunk);

        uint64_t nseq = ++(*tx_seq_io);
        size_t plen = rosie_udp_seal(key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_VIDEO_FRAG,
                                     session_id, nseq, pt, ROSIE_UDP_VIDEO_FRAG_HDR + chunk,
                                     pkt, sizeof(pkt));
        if (plen == 0u || !rosie_udp_sendto(fd, peer, pkt, plen)) return sent;
        sent++;
        if ((sent & 7u) == 0u) udp_micro_pace();

        /* Interleaved Block XOR FEC: emit 1 parity packet right after each 16-fragment block! */
        if (use_block_fec) {
            bool block_end = (((idx + 1u) % ROSIE_UDP_FEC_GROUP) == 0u) || (idx + 1u == frag_cnt);
            if (block_end) {
                uint32_t blk_start = (idx / ROSIE_UDP_FEC_GROUP) * ROSIE_UDP_FEC_GROUP;
                uint32_t blk_len   = idx - blk_start + 1u;
                if (blk_len >= 2u) {
                    uint16_t par_len = 0u, blk_last_len = 0u;
                    if (rosie_udp_compute_block_fec(f->data, f->data_len, blk_start, blk_len,
                                                    pt + ROSIE_UDP_VIDEO_FEC_BLK_HDR,
                                                    &par_len, &blk_last_len)) {
                        wr_u32(pt + 0,  f->frame_seq);
                        wr_u16(pt + 4,  (uint16_t)blk_len);
                        wr_u16(pt + 6,  (uint16_t)frag_cnt);
                        pt[8] = f->flags;
                        pt[9] = f->codec;
                        wr_u16(pt + 10, f->src_w);
                        wr_u16(pt + 12, f->src_h);
                        wr_u16(pt + 14, f->stream_w);
                        wr_u16(pt + 16, f->stream_h);
                        wr_u16(pt + 18, f->rect_x);
                        wr_u16(pt + 20, f->rect_y);
                        wr_u16(pt + 22, f->rect_w);
                        wr_u16(pt + 24, f->rect_h);
                        wr_u16(pt + 26, f->cursor_x);
                        wr_u16(pt + 28, f->cursor_y);
                        wr_u32(pt + 30, f->encode_us);
                        wr_u16(pt + 34, (uint16_t)blk_start);
                        wr_u16(pt + 36, blk_last_len);
                        uint64_t fseq = ++(*tx_seq_io);
                        size_t flen = rosie_udp_seal(key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_VIDEO_FEC_BLK,
                                                     session_id, fseq, pt,
                                                     ROSIE_UDP_VIDEO_FEC_BLK_HDR + (size_t)par_len,
                                                     pkt, sizeof(pkt));
                        if (flen > 0u && rosie_udp_sendto(fd, peer, pkt, flen)) sent++;
                    }
                }
            }
        }
    }

    /* Small multi-fragment frames (2..16 frags): 1 global XOR parity packet (legacy PKT_VIDEO_FEC) */
    if (!use_block_fec && sent == frag_cnt && frag_cnt >= 2u) {
        uint16_t parity_len = 0u, last_chunk_len = 0u;
        if (rosie_udp_compute_xor_fec(f->data, f->data_len,
                                      pt + ROSIE_UDP_VIDEO_FEC_HDR,
                                      &parity_len, &last_chunk_len) == frag_cnt) {
            wr_u32(pt + 0,  f->frame_seq);
            wr_u16(pt + 4,  (uint16_t)frag_cnt);
            wr_u16(pt + 6,  (uint16_t)frag_cnt);
            pt[8] = f->flags;
            pt[9] = f->codec;
            wr_u16(pt + 10, f->src_w);
            wr_u16(pt + 12, f->src_h);
            wr_u16(pt + 14, f->stream_w);
            wr_u16(pt + 16, f->stream_h);
            wr_u16(pt + 18, f->rect_x);
            wr_u16(pt + 20, f->rect_y);
            wr_u16(pt + 22, f->rect_w);
            wr_u16(pt + 24, f->rect_h);
            wr_u16(pt + 26, f->cursor_x);
            wr_u16(pt + 28, f->cursor_y);
            wr_u32(pt + 30, f->encode_us);
            wr_u16(pt + 34, last_chunk_len);

            uint64_t nseq = ++(*tx_seq_io);
            size_t plen = rosie_udp_seal(key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_VIDEO_FEC,
                                         session_id, nseq, pt, ROSIE_UDP_VIDEO_FEC_HDR + parity_len,
                                         pkt, sizeof(pkt));
            if (plen > 0u && rosie_udp_sendto(fd, peer, pkt, plen)) {
                sent++;
            }
        }
    }
    return sent;
}

bool rosie_udp_send_audio(RosieSocket              fd,
                          const RosieUdpAddr      *peer,
                          const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                          uint32_t                 session_id,
                          uint64_t                *tx_seq_io,
                          const VwpScreenAudioMsg *a) {
    if (fd == ROSIE_INVALID_SOCKET || !peer || !peer->valid || !key || !tx_seq_io || !a ||
        !a->data || a->data_len == 0u || a->data_len > ROSIE_UDP_MAX_PAYLOAD - 8u) {
        return false;
    }
    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];
    uint8_t pkt[ROSIE_UDP_MAX_PACKET];
    wr_u32(pt + 0, a->audio_seq);
    wr_u16(pt + 4, a->sample_rate);
    pt[6] = a->channels;
    pt[7] = a->codec;
    memcpy(pt + 8, a->data, a->data_len);

    uint64_t nseq = ++(*tx_seq_io);
    size_t plen = rosie_udp_seal(key, ROSIE_UDP_DIR_S2C, ROSIE_UDP_PKT_AUDIO_PCM,
                                 session_id, nseq, pt, 8u + a->data_len, pkt, sizeof(pkt));
    return plen > 0u && rosie_udp_sendto(fd, peer, pkt, plen);
}
