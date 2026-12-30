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
#include <sched.h>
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
    int rbuf = 4 * 1024 * 1024;
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, (const char *)&rbuf, sizeof(rbuf));
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&rbuf, sizeof(rbuf));
    int tos = 0xA0; /* DSCP CS5 -> Wi-Fi WMM AC_VI Video priority */
    setsockopt(fd, IPPROTO_IP, IP_TOS, (const char *)&tos, sizeof(tos));
#else
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return ROSIE_INVALID_SOCKET;
    int fl = fcntl(fd, F_GETFL, 0);
    if (fl >= 0) (void)fcntl(fd, F_SETFL, fl | O_NONBLOCK);
    int one = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    int rbuf = 4 * 1024 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &rbuf, sizeof(rbuf));
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &rbuf, sizeof(rbuf));
    int tos = 0xA0; /* DSCP CS5 -> Wi-Fi WMM AC_VI Video priority (cuts wireless jitter!) */
    (void)setsockopt(fd, IPPROTO_IP, IP_TOS, &tos, sizeof(tos));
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

bool rosie_udp_addr_is_lan(const RosieUdpAddr *addr) {
    if (!addr || !addr->valid || addr->len < (uint32_t)sizeof(struct sockaddr_in)) return false;
    struct sockaddr_in sa;
    memcpy(&sa, addr->raw, sizeof(sa));
    if (sa.sin_family != AF_INET) return false;
    uint32_t ip = ntohl(sa.sin_addr.s_addr);
    uint8_t a = (uint8_t)((ip >> 24) & 0xFFu);
    uint8_t b = (uint8_t)((ip >> 16) & 0xFFu);
    /* RFC 1918 LAN + loopback -> safe for 1500 B Ethernet/Wi-Fi MTU (excludes Tailscale 100.64/10) */
    if (a == 127u || a == 10u) return true;
    if (a == 192u && b == 168u) return true;
    if (a == 172u && b >= 16u && b <= 31u) return true;
    return false;
}

static uint32_t clamp_chunk_size(uint32_t chunk_size) {
    if (chunk_size == 0u || chunk_size > ROSIE_UDP_VIDEO_MAX_CHUNK) return ROSIE_UDP_VIDEO_MAX_CHUNK;
    if (chunk_size < 512u) return 512u;
    return chunk_size;
}

static uint32_t clamp_fec_group(uint32_t fec_group) {
    if (fec_group < 2u) return ROSIE_UDP_FEC_GROUP;
    if (fec_group > ROSIE_UDP_FEC_GROUP) return ROSIE_UDP_FEC_GROUP;
    return fec_group;
}

uint32_t rosie_udp_video_packet_count_ex(uint32_t data_len, uint32_t chunk_size, uint32_t fec_group) {
    if (data_len == 0u) return 0u;
    uint32_t csz = clamp_chunk_size(chunk_size);
    uint32_t grp = clamp_fec_group(fec_group);
    uint32_t nfrags = (data_len + csz - 1u) / csz;
    if (nfrags == 0u || nfrags > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;
    if (nfrags < 2u) return nfrags;
    if (nfrags <= grp) return nfrags + 1u;
    uint32_t nblocks = (nfrags + grp - 1u) / grp;
    if ((nfrags % grp) == 1u) nblocks--;
    return nfrags + nblocks;
}

uint32_t rosie_udp_video_packet_count(uint32_t data_len) {
    return rosie_udp_video_packet_count_ex(data_len, ROSIE_UDP_VIDEO_MAX_CHUNK, ROSIE_UDP_FEC_GROUP);
}

bool rosie_udp_compute_block_fec_ex(const uint8_t *data,
                                    uint32_t       data_len,
                                    uint32_t       chunk_size,
                                    uint32_t       blk_start,
                                    uint32_t       blk_len,
                                    uint8_t       *parity_out,
                                    uint16_t      *parity_len_out,
                                    uint16_t      *blk_last_len_out) {
    uint32_t csz = clamp_chunk_size(chunk_size);
    if (!data || data_len == 0u || blk_len < 2u || blk_len > ROSIE_UDP_FEC_GROUP ||
        !parity_out || !parity_len_out || !blk_last_len_out) {
        return false;
    }
    uint32_t nfrags = (data_len + csz - 1u) / csz;
    if (blk_start >= nfrags || blk_start + blk_len > nfrags) return false;

    memset(parity_out, 0, csz);
    uint16_t max_c = 0u;
    uint16_t last_c = 0u;
    for (uint32_t i = 0u; i < blk_len; i++) {
        uint32_t idx = blk_start + i;
        size_t off   = (size_t)idx * (size_t)csz;
        size_t rem   = (size_t)data_len - off;
        size_t chunk = rem > (size_t)csz ? (size_t)csz : rem;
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

bool rosie_udp_compute_block_fec(const uint8_t *data,
                                 uint32_t       data_len,
                                 uint32_t       blk_start,
                                 uint32_t       blk_len,
                                 uint8_t       *parity_out,
                                 uint16_t      *parity_len_out,
                                 uint16_t      *blk_last_len_out) {
    return rosie_udp_compute_block_fec_ex(data, data_len, ROSIE_UDP_VIDEO_MAX_CHUNK,
                                          blk_start, blk_len, parity_out, parity_len_out, blk_last_len_out);
}

static uint32_t compute_xor_fec_chunk(const uint8_t *data,
                                      uint32_t       data_len,
                                      uint32_t       chunk_size,
                                      uint8_t       *parity_out,
                                      uint16_t      *parity_len_out,
                                      uint16_t      *last_chunk_len_out) {
    uint32_t csz = clamp_chunk_size(chunk_size);
    if (!data || data_len == 0u || !parity_out || !parity_len_out || !last_chunk_len_out) return 0u;
    uint32_t nfrags = (data_len + csz - 1u) / csz;
    if (nfrags < 2u || nfrags > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;
    memset(parity_out, 0, csz);
    uint16_t last_len = 0u;
    for (uint32_t idx = 0u; idx < nfrags; idx++) {
        size_t off   = (size_t)idx * (size_t)csz;
        size_t rem   = (size_t)data_len - off;
        size_t chunk = rem > (size_t)csz ? (size_t)csz : rem;
        for (size_t b = 0u; b < chunk; b++) {
            parity_out[b] ^= data[off + b];
        }
        if (idx + 1u == nfrags) last_len = (uint16_t)chunk;
    }
    *parity_len_out     = (uint16_t)csz;
    *last_chunk_len_out = last_len;
    return nfrags;
}

uint32_t rosie_udp_compute_xor_fec(const uint8_t *data,
                                   uint32_t       data_len,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *last_chunk_len_out) {
    return compute_xor_fec_chunk(data, data_len, ROSIE_UDP_VIDEO_MAX_CHUNK,
                                 parity_out, parity_len_out, last_chunk_len_out);
}

/* Smooth micro-burst batch UDP sender:
 *  - Uses Linux `sendmmsg()` in 8-packet micro-bursts (zero TUN/Wi-Fi TX ring overflow!)
 *  - Paces multi-burst frames (> 16 packets) with a sub-100us monotonic token gap so even a
 *    200-packet 1440p IDR spreads cleanly across ~1.5 ms instead of tail-dropping 400 packets! */
#define UDP_BATCH_MAX 8u

typedef struct {
    RosieSocket         fd;
    const RosieUdpAddr *peer;
    uint32_t            count;
    uint32_t            total_sent;
    uint32_t            target_kbps;
    bool                is_lan;
    uint8_t             pkts[UDP_BATCH_MAX][ROSIE_UDP_MAX_PACKET];
    size_t              lens[UDP_BATCH_MAX];
} UdpBatchTx;

static void udp_pace_us(uint32_t us) {
    if (us == 0u) return;
#ifdef _WIN32
    (void)us;
    SwitchToThread();
#else
    struct timespec now, end;
    clock_gettime(CLOCK_MONOTONIC, &now);
    uint64_t end_ns = (uint64_t)now.tv_sec * 1000000000ULL + (uint64_t)now.tv_nsec + (uint64_t)us * 1000ULL;
    for (;;) {
        clock_gettime(CLOCK_MONOTONIC, &end);
        uint64_t cur_ns = (uint64_t)end.tv_sec * 1000000000ULL + (uint64_t)end.tv_nsec;
        if (cur_ns >= end_ns) break;
        sched_yield();
    }
#endif
}

static bool udp_batch_flush(UdpBatchTx *b) {
    if (!b || b->count == 0u) return true;
#ifdef __linux__
    struct mmsghdr msgs[UDP_BATCH_MAX];
    struct iovec   iovs[UDP_BATCH_MAX];
    memset(msgs, 0, sizeof(msgs));
    for (uint32_t i = 0u; i < b->count; i++) {
        iovs[i].iov_base            = b->pkts[i];
        iovs[i].iov_len             = b->lens[i];
        msgs[i].msg_hdr.msg_name    = (void *)b->peer->raw;
        msgs[i].msg_hdr.msg_namelen = (socklen_t)b->peer->len;
        msgs[i].msg_hdr.msg_iov     = &iovs[i];
        msgs[i].msg_hdr.msg_iovlen  = 1u;
    }
    uint32_t off = 0u;
    while (off < b->count) {
        int rc = sendmmsg(b->fd, &msgs[off], (unsigned int)(b->count - off), 0);
        if (rc > 0) {
            off += (uint32_t)rc;
            b->total_sent += (uint32_t)rc;
        } else if (errno == EAGAIN || errno == EWOULDBLOCK || errno == ENOBUFS) {
            udp_pace_us(80u);
            int rc2 = sendmmsg(b->fd, &msgs[off], (unsigned int)(b->count - off), 0);
            if (rc2 > 0) {
                off += (uint32_t)rc2;
                b->total_sent += (uint32_t)rc2;
            } else {
                b->count = 0u;
                return false;
            }
        } else {
            b->count = 0u;
            return false;
        }
    }
#else
    for (uint32_t i = 0u; i < b->count; i++) {
        if (!rosie_udp_sendto(b->fd, b->peer, b->pkts[i], b->lens[i])) {
            b->count = 0u;
            return false;
        }
        b->total_sent++;
    }
#endif
    b->count = 0u;
    /* Smooth micro-burst pacing ONLY after the first 16 packets: prevents Tailscale TUN & Wi-Fi AP
     * tail-drops on large keyframes without adding ANY delay to normal P-frames (<= 16 pkts)! */
    if (b->total_sent >= 16u) {
        uint32_t gap_us = b->is_lan ? 35u : 95u;
        if (b->target_kbps >= 150000u && b->is_lan) gap_us = 18u;
        udp_pace_us(gap_us);
    }
    return true;
}

static bool udp_batch_push(UdpBatchTx    *b,
                           const uint8_t  key[ROSIE_AES256_KEY_BYTES],
                           uint8_t        pkt_type,
                           uint32_t       session_id,
                           uint64_t       nseq,
                           const uint8_t *pt,
                           size_t         pt_len) {
    size_t plen = rosie_udp_seal(key, ROSIE_UDP_DIR_S2C, pkt_type, session_id, nseq,
                                 pt, pt_len, b->pkts[b->count], sizeof(b->pkts[0]));
    if (plen == 0u) return false;
    b->lens[b->count] = plen;
    b->count++;
    if (b->count >= UDP_BATCH_MAX) {
        return udp_batch_flush(b);
    }
    return true;
}

uint32_t rosie_udp_send_video_frame_ex(RosieSocket              fd,
                                       const RosieUdpAddr      *peer,
                                       const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                       uint32_t                 session_id,
                                       uint64_t                *tx_seq_io,
                                       const VwpScreenFrameMsg *f,
                                       uint32_t                 chunk_size,
                                       uint32_t                 fec_group,
                                       uint32_t                 target_kbps) {
    if (fd == ROSIE_INVALID_SOCKET || !peer || !peer->valid || !key || !tx_seq_io || !f ||
        !f->data || f->data_len == 0u) {
        return 0u;
    }
    uint32_t csz = clamp_chunk_size(chunk_size);
    uint32_t grp = clamp_fec_group(fec_group);
    uint32_t frag_cnt = (f->data_len + csz - 1u) / csz;
    if (frag_cnt == 0u || frag_cnt > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;

    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];
    UdpBatchTx batch;
    batch.fd          = fd;
    batch.peer        = peer;
    batch.count       = 0u;
    batch.total_sent  = 0u;
    batch.target_kbps = target_kbps;
    batch.is_lan      = rosie_udp_addr_is_lan(peer);
    bool use_block_fec = (frag_cnt > grp);

    for (uint32_t idx = 0u; idx < frag_cnt; idx++) {
        size_t off   = (size_t)idx * (size_t)csz;
        size_t rem   = (size_t)f->data_len - off;
        size_t chunk = rem > (size_t)csz ? (size_t)csz : rem;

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
        if (!udp_batch_push(&batch, key, ROSIE_UDP_PKT_VIDEO_FRAG, session_id, nseq,
                            pt, ROSIE_UDP_VIDEO_FRAG_HDR + chunk)) {
            return batch.total_sent;
        }

        /* Interleaved Block XOR FEC: emit 1 parity packet right after each `grp`-fragment block!
         * Canonical wire header: offset 4 = blk_start, offset 34 = blk_len, offset 36 = blk_last_len. */
        if (use_block_fec) {
            bool block_end = (((idx + 1u) % grp) == 0u) || (idx + 1u == frag_cnt);
            if (block_end) {
                uint32_t blk_start = (idx / grp) * grp;
                uint32_t blk_len   = idx - blk_start + 1u;
                if (blk_len >= 2u) {
                    uint16_t par_len = 0u, blk_last_len = 0u;
                    if (rosie_udp_compute_block_fec_ex(f->data, f->data_len, csz, blk_start, blk_len,
                                                       pt + ROSIE_UDP_VIDEO_FEC_BLK_HDR,
                                                       &par_len, &blk_last_len)) {
                        wr_u32(pt + 0,  f->frame_seq);
                        wr_u16(pt + 4,  (uint16_t)blk_start);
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
                        wr_u16(pt + 34, (uint16_t)blk_len);
                        wr_u16(pt + 36, blk_last_len);
                        uint64_t fseq = ++(*tx_seq_io);
                        (void)udp_batch_push(&batch, key, ROSIE_UDP_PKT_VIDEO_FEC_BLK, session_id, fseq,
                                             pt, ROSIE_UDP_VIDEO_FEC_BLK_HDR + (size_t)par_len);
                    }
                }
            }
        }
    }

    /* Small multi-fragment frames (2..grp frags): 1 global XOR parity packet (legacy PKT_VIDEO_FEC) */
    if (!use_block_fec && frag_cnt >= 2u) {
        uint16_t parity_len = 0u, last_chunk_len = 0u;
        if (compute_xor_fec_chunk(f->data, f->data_len, csz,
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
            (void)udp_batch_push(&batch, key, ROSIE_UDP_PKT_VIDEO_FEC, session_id, nseq,
                                 pt, ROSIE_UDP_VIDEO_FEC_HDR + (size_t)parity_len);
        }
    }
    (void)udp_batch_flush(&batch);
    return batch.total_sent;
}

uint32_t rosie_udp_send_video_frame(RosieSocket              fd,
                                    const RosieUdpAddr      *peer,
                                    const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                    uint32_t                 session_id,
                                    uint64_t                *tx_seq_io,
                                    const VwpScreenFrameMsg *f) {
    return rosie_udp_send_video_frame_ex(fd, peer, key, session_id, tx_seq_io, f,
                                         ROSIE_UDP_VIDEO_MAX_CHUNK, ROSIE_UDP_FEC_GROUP, 40000u);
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
