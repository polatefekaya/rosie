/* Pure C17 Authenticated AEAD-UDP Media & Pointer Fast Lane implementation. */
#ifdef __linux__
#  ifndef _GNU_SOURCE
#    define _GNU_SOURCE
#  endif
#endif

#include "core/rosie_udp_media.h"
#include "core/rosie_fec.h"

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

size_t rosie_udp_seal_ctx(RosieAeadCtx  *aead,
                          uint32_t       dir,
                          uint8_t        pkt_type,
                          uint32_t       session_id,
                          uint64_t       nonce_seq,
                          const uint8_t *pt,
                          size_t         pt_len,
                          uint8_t       *out,
                          size_t         out_cap) {
    if (!aead || !out || session_id == 0u || nonce_seq == 0u) return 0u;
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

    if (!rosie_aead_encrypt(aead, iv, out, ROSIE_UDP_HDR_BYTES,
                            pt, pt_len, out + ROSIE_UDP_HDR_BYTES,
                            out + ROSIE_UDP_HDR_BYTES + pt_len)) {
        return 0u;
    }
    return total;
}

bool rosie_udp_open_ctx(RosieAeadCtx      *aead,
                        uint32_t           expected_dir,
                        RosieUdpReplayWin *replay_opt,
                        const uint8_t     *pkt,
                        size_t             pkt_len,
                        RosieUdpHeader    *hdr_out,
                        uint8_t           *pt_out,
                        size_t             pt_cap,
                        size_t            *pt_len_out) {
    if (!aead || !pkt || !hdr_out || !pt_len_out) return false;
    RosieUdpHeader h;
    if (!rosie_udp_peek_header(pkt, pkt_len, &h)) return false;

    size_t ct_len = pkt_len - ROSIE_UDP_HDR_BYTES - ROSIE_UDP_TAG_BYTES;
    if (ct_len > ROSIE_UDP_MAX_PAYLOAD || ct_len > pt_cap) return false;

    uint8_t iv[ROSIE_GCM_NONCE_BYTES];
    build_iv(expected_dir, h.nonce_seq, iv);

    if (!rosie_aead_decrypt(aead, iv, pkt, ROSIE_UDP_HDR_BYTES,
                            pkt + ROSIE_UDP_HDR_BYTES, ct_len,
                            pkt + ROSIE_UDP_HDR_BYTES + ct_len,
                            pt_out)) {
        return false;
    }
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
    /* Disable Windows SIO_UDP_CONNRESET so ICMP Port Unreachable on LAN hole-punch probes
     * NEVER poisons WSAPoll() with permanent POLLERR / WSAECONNRESET errors! */
    {
        BOOL b_new_behavior = FALSE;
        DWORD bytes_ret = 0u;
        const DWORD sio_udp_connreset = (DWORD)0x9800000Cu; /* IOC_IN | IOC_VENDOR | 12 */
        (void)WSAIoctl(fd, sio_udp_connreset, &b_new_behavior, sizeof(b_new_behavior),
                       NULL, 0, &bytes_ret, NULL, NULL);
    }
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

bool rosie_udp_make_addr(const char *ipv4, uint16_t port, RosieUdpAddr *out) {
    if (!ipv4 || !*ipv4 || port == 0u || !out) return false;
    memset(out, 0, sizeof(*out));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port   = htons(port);
    if (inet_pton(AF_INET, ipv4, &sa.sin_addr) != 1) return false;
    memcpy(out->raw, &sa, sizeof(sa));
    out->len   = (uint32_t)sizeof(sa);
    out->valid = true;
    return true;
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

uint32_t rosie_udp_rs_parity_count(uint32_t blk_k, bool is_idr) {
    if (blk_k < 2u) return 0u;
    if (blk_k >= 12u) return 4u; /* Full 4-packet consecutive Wi-Fi burst immunity on large P & IDR blocks! */
    if (is_idr && blk_k >= 6u) return 3u;
    return 2u; /* Even small 2..11 frag P-frames survive 2 consecutive drops in 0 ms! */
}

uint32_t rosie_udp_rs_parity_count_ex(uint32_t blk_k, bool is_idr, uint32_t extra_parity) {
    if (blk_k < 2u) return 0u;
    uint32_t m = rosie_udp_rs_parity_count(blk_k, is_idr) + extra_parity;
    if (m > 6u) m = 6u; /* Cap at 6 parity shards (<= ROSIE_FEC_MAX_PARITY = 8) */
    if (m > ROSIE_FEC_MAX_PARITY) m = ROSIE_FEC_MAX_PARITY;
    return m;
}

uint32_t rosie_udp_video_packet_count_rs_ex(uint32_t data_len,
                                            uint32_t chunk_size,
                                            uint32_t fec_group,
                                            bool     is_idr,
                                            uint32_t extra_parity) {
    if (data_len == 0u) return 0u;
    uint32_t csz = clamp_chunk_size(chunk_size);
    uint32_t grp = clamp_fec_group(fec_group);
    uint32_t nfrags = (data_len + csz - 1u) / csz;
    if (nfrags == 0u || nfrags > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;
    /* Single-packet P-frames get 2x redundant transmission so 1 dropped Wi-Fi packet NEVER
     * kills a small cursor/quiet frame or forces a 150 KB IDR! */
    if (nfrags == 1u) return 2u;
    uint32_t parity_total = 0u;
    for (uint32_t start = 0u; start < nfrags; start += grp) {
        uint32_t blk_k = nfrags - start;
        if (blk_k > grp) blk_k = grp;
        parity_total += rosie_udp_rs_parity_count_ex(blk_k, is_idr, extra_parity);
    }
    return nfrags + parity_total;
}

uint32_t rosie_udp_video_packet_count_rs(uint32_t data_len, uint32_t chunk_size, uint32_t fec_group, bool is_idr) {
    return rosie_udp_video_packet_count_rs_ex(data_len, chunk_size, fec_group, is_idr, 0u);
}

void rosie_udp_fec_adapt_init(RosieUdpFecAdapt *a) {
    if (a) memset(a, 0, sizeof(*a));
}

void rosie_udp_fec_adapt_on_loss(RosieUdpFecAdapt *a, int64_t now_us) {
    if (!a) return;
    if (a->extra_parity < 2u) a->extra_parity++;
    a->last_loss_us  = now_us;
    a->last_decay_us = now_us;
}

uint32_t rosie_udp_fec_adapt_extra(RosieUdpFecAdapt *a, int64_t now_us) {
    if (!a) return 0u;
    if (a->extra_parity > 0u &&
        (now_us - a->last_loss_us) >= 3000000LL &&
        (now_us - a->last_decay_us) >= 2500000LL) {
        a->extra_parity--;
        a->last_decay_us = now_us;
    }
    return a->extra_parity;
}

void rosie_udp_retx_cache_init(RosieUdpRetxCache *c) {
    if (c) memset(c, 0, sizeof(*c));
}

void rosie_udp_retx_cache_clear(RosieUdpRetxCache *c) {
    if (!c) return;
    for (uint32_t i = 0u; i < ROSIE_UDP_RETX_SLOTS; i++) {
        if (c->entries[i].valid) {
            vwp_screen_frame_clear(&c->entries[i].frame);
            c->entries[i].valid = false;
        }
    }
    c->cursor = 0u;
}

void rosie_udp_retx_cache_put(RosieUdpRetxCache *c,
                              uint32_t           session_id,
                              uint32_t           chunk_size,
                              VwpScreenFrameMsg *frame_take) {
    if (!c || !frame_take) return;
    if (!frame_take->data || frame_take->data_len == 0u || session_id == 0u) {
        vwp_screen_frame_clear(frame_take);
        return;
    }
    uint32_t slot = c->cursor & (ROSIE_UDP_RETX_SLOTS - 1u);
    if (c->entries[slot].valid) {
        vwp_screen_frame_clear(&c->entries[slot].frame);
    }
    c->entries[slot].valid      = true;
    c->entries[slot].session_id = session_id;
    c->entries[slot].chunk_size = clamp_chunk_size(chunk_size);
    c->entries[slot].frame      = *frame_take;
    memset(frame_take, 0, sizeof(*frame_take));
    c->cursor++;
}

bool rosie_udp_decode_video_nack(const uint8_t *pt,
                                 size_t         pt_len,
                                 uint32_t      *frame_seq_out,
                                 uint16_t      *frag_count_out,
                                 uint16_t       missing_out[ROSIE_UDP_NACK_MAX_INDICES],
                                 uint32_t      *missing_count_out) {
    if (!pt || pt_len < 10u || !frame_seq_out || !frag_count_out || !missing_out || !missing_count_out) {
        return false;
    }
    uint32_t fseq = rd_u32(pt + 0);
    uint16_t fcnt = (uint16_t)((uint16_t)pt[4] | ((uint16_t)pt[5] << 8));
    uint16_t mcnt = (uint16_t)((uint16_t)pt[6] | ((uint16_t)pt[7] << 8));
    if (fcnt == 0u || fcnt > ROSIE_UDP_VIDEO_MAX_FRAGS ||
        mcnt == 0u || mcnt > ROSIE_UDP_NACK_MAX_INDICES) {
        return false;
    }
    if (pt_len < 8u + (size_t)mcnt * 2u) return false;
    for (uint32_t i = 0u; i < (uint32_t)mcnt; i++) {
        uint16_t idx = (uint16_t)((uint16_t)pt[8u + i * 2u] | ((uint16_t)pt[9u + i * 2u] << 8));
        if (idx >= fcnt) return false;
        missing_out[i] = idx;
    }
    *frame_seq_out     = fseq;
    *frag_count_out    = fcnt;
    *missing_count_out = (uint32_t)mcnt;
    return true;
}

uint32_t rosie_udp_video_packet_count_ex(uint32_t data_len, uint32_t chunk_size, uint32_t fec_group) {
    return rosie_udp_video_packet_count_rs(data_len, chunk_size, fec_group, false);
}

uint32_t rosie_udp_video_packet_count(uint32_t data_len) {
    return rosie_udp_video_packet_count_rs(data_len, ROSIE_UDP_VIDEO_MAX_CHUNK, ROSIE_UDP_FEC_GROUP, false);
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

/* Smooth cumulative-deadline micro-burst UDP sender:
 *  - Small frames (<= 4 packets): sent instantaneously in 1 `sendmmsg()` (0 us pacing delay).
 *  - Larger frames (workspace switches, high motion, IDRs): paced in 2-packet micro-batches
 *    at Wi-Fi-friendly wire rate (~120 Mbps LAN / ~60 Mbps WAN, up to 11 ms IDR / 4.2 ms P-frame)
 *    using monotonic cumulative deadlines so home router TX rings NEVER tail-drop bursts!
 *  - Reuses a single hardware-accelerated `RosieAeadCtx` across the whole frame! */
#define UDP_BATCH_MAX 4u

typedef struct {
    RosieSocket         fd;
    const RosieUdpAddr *peer;
    RosieAeadCtx       *aead;
    uint32_t            batch_limit;
    uint32_t            count;
    uint32_t            total_sent;
    uint64_t            batch_gap_ns;
    uint64_t            next_send_ns;
    uint8_t             pkts[UDP_BATCH_MAX][ROSIE_UDP_MAX_PACKET];
    size_t              lens[UDP_BATCH_MAX];
} UdpBatchTx;

static uint64_t udp_now_ns(void) {
#ifdef _WIN32
    return (uint64_t)rosie_time_monotonic_us() * 1000ULL;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
#endif
}

static void udp_wait_until_ns(uint64_t target_ns) {
    uint64_t now = udp_now_ns();
    if (now >= target_ns) return;
#ifdef _WIN32
    while (udp_now_ns() < target_ns) SwitchToThread();
#else
    uint64_t rem = target_ns - now;
    if (rem >= 80000ULL) {
        /* Sleep cleanly without burning CPU while pacing multi-ms frames! */
        struct timespec ts;
        ts.tv_sec  = (time_t)(target_ns / 1000000000ULL);
        ts.tv_nsec = (long)(target_ns % 1000000000ULL);
        (void)clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    } else {
        while (udp_now_ns() < target_ns) sched_yield();
    }
#endif
}

static bool udp_batch_flush(UdpBatchTx *b) {
    if (!b || b->count == 0u) return true;
    if (b->batch_gap_ns > 0u && b->total_sent > 0u) {
        udp_wait_until_ns(b->next_send_ns);
    }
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
            udp_wait_until_ns(udp_now_ns() + 120000ULL);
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
    if (b->batch_gap_ns > 0u) {
        uint64_t now = udp_now_ns();
        if (b->next_send_ns == 0u || now > b->next_send_ns + b->batch_gap_ns * 4u) {
            b->next_send_ns = now + b->batch_gap_ns;
        } else {
            b->next_send_ns += b->batch_gap_ns;
        }
    }
    return true;
}

static bool udp_batch_push(UdpBatchTx    *b,
                           uint8_t        pkt_type,
                           uint32_t       session_id,
                           uint64_t       nseq,
                           const uint8_t *pt,
                           size_t         pt_len) {
    size_t plen = rosie_udp_seal_ctx(b->aead, ROSIE_UDP_DIR_S2C, pkt_type, session_id, nseq,
                                     pt, pt_len, b->pkts[b->count], sizeof(b->pkts[0]));
    if (plen == 0u) return false;
    b->lens[b->count] = plen;
    b->count++;
    if (b->count >= b->batch_limit) {
        return udp_batch_flush(b);
    }
    return true;
}

static void pack_video_base_hdr(uint8_t                 *pt,
                                const VwpScreenFrameMsg *f,
                                uint16_t                 idx_or_start,
                                uint16_t                 frag_cnt) {
    wr_u32(pt + 0,  f->frame_seq);
    wr_u16(pt + 4,  idx_or_start);
    wr_u16(pt + 6,  frag_cnt);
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
}

uint32_t rosie_udp_retx_send_missing(const RosieUdpRetxCache *c,
                                     RosieSocket              fd,
                                     const RosieUdpAddr      *peer,
                                     const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                     uint32_t                 session_id,
                                     uint64_t                *tx_seq_io,
                                     uint32_t                 frame_seq,
                                     const uint16_t          *missing_idx,
                                     uint32_t                 missing_count) {
    if (!c || fd == ROSIE_INVALID_SOCKET || !peer || !peer->valid || !key || !tx_seq_io ||
        !missing_idx || missing_count == 0u || session_id == 0u) {
        return 0u;
    }
    const RosieUdpRetxEntry *hit = NULL;
    for (uint32_t i = 0u; i < ROSIE_UDP_RETX_SLOTS; i++) {
        if (c->entries[i].valid &&
            c->entries[i].session_id == session_id &&
            c->entries[i].frame.frame_seq == frame_seq) {
            hit = &c->entries[i];
            break;
        }
    }
    if (!hit || !hit->frame.data || hit->frame.data_len == 0u) return 0u;

    const VwpScreenFrameMsg *f = &hit->frame;
    uint32_t csz      = hit->chunk_size;
    uint32_t frag_cnt = (f->data_len + csz - 1u) / csz;
    if (frag_cnt == 0u || frag_cnt > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;

    RosieAeadCtx *aead = rosie_aead_new(key);
    if (!aead) return 0u;

    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];
    UdpBatchTx batch;
    memset(&batch, 0, sizeof(batch));
    batch.fd          = fd;
    batch.peer        = peer;
    batch.aead        = aead;
    batch.batch_limit = UDP_BATCH_MAX;

    uint32_t lim = missing_count > ROSIE_UDP_NACK_MAX_INDICES ? ROSIE_UDP_NACK_MAX_INDICES : missing_count;
    for (uint32_t i = 0u; i < lim; i++) {
        uint32_t idx = missing_idx[i];
        if (idx >= frag_cnt) continue;
        size_t off   = (size_t)idx * (size_t)csz;
        size_t rem   = (size_t)f->data_len - off;
        size_t chunk = rem > (size_t)csz ? (size_t)csz : rem;
        pack_video_base_hdr(pt, f, (uint16_t)idx, (uint16_t)frag_cnt);
        memcpy(pt + ROSIE_UDP_VIDEO_FRAG_HDR, f->data + off, chunk);
        uint64_t nseq = ++(*tx_seq_io);
        if (!udp_batch_push(&batch, ROSIE_UDP_PKT_VIDEO_FRAG, session_id, nseq,
                            pt, ROSIE_UDP_VIDEO_FRAG_HDR + chunk)) {
            break;
        }
    }
    (void)udp_batch_flush(&batch);
    rosie_aead_free(aead);
    return batch.total_sent;
}

uint32_t rosie_udp_send_video_frame_profile(RosieSocket                fd,
                                            const RosieUdpAddr        *peer,
                                            const uint8_t              key[ROSIE_AES256_KEY_BYTES],
                                            uint32_t                   session_id,
                                            uint64_t                  *tx_seq_io,
                                            const VwpScreenFrameMsg   *f,
                                            uint32_t                   chunk_size,
                                            uint32_t                   fec_group,
                                            uint32_t                   target_kbps,
                                            uint32_t                   extra_parity,
                                            const RosieNetProfileSpec *profile) {
    if (fd == ROSIE_INVALID_SOCKET || !peer || !peer->valid || !key || !tx_seq_io || !f ||
        !f->data || f->data_len == 0u) {
        return 0u;
    }
    const RosieNetProfileSpec *prof = profile ? profile
        : rosie_net_profile_get(rosie_udp_addr_is_lan(peer)
                                ? (uint8_t)ROSIE_NET_PROF_LAN
                                : (uint8_t)ROSIE_NET_PROF_REMOTE_WIFI);
    uint32_t csz = clamp_chunk_size(chunk_size > 0u ? chunk_size : prof->chunk_bytes);
    uint32_t grp = clamp_fec_group(fec_group);
    uint32_t frag_cnt = (f->data_len + csz - 1u) / csz;
    if (frag_cnt == 0u || frag_cnt > ROSIE_UDP_VIDEO_MAX_FRAGS) return 0u;

    bool is_idr = (f->flags & VWP_SFRAME_FLAG_KEYFRAME) != 0u;
    uint32_t total_pkts = rosie_udp_video_packet_count_rs_ex(f->data_len, csz, grp, is_idr, extra_parity);

    RosieAeadCtx *aead = rosie_aead_new(key);
    if (!aead) return 0u;

    uint8_t pt[ROSIE_UDP_MAX_PAYLOAD];
    UdpBatchTx batch;
    memset(&batch, 0, sizeof(batch));
    batch.fd          = fd;
    batch.peer        = peer;
    batch.aead        = aead;
    batch.batch_limit = (total_pkts <= 4u) ? UDP_BATCH_MAX : 2u;

    if (frag_cnt == 1u) {
        /* Single-packet P-frame: emit 2 copies separated by 180 us so a transient Wi-Fi micro-glitch
         * cannot wipe out a tiny cursor/quiet frame and force a 150 KB IDR! */
        pack_video_base_hdr(pt, f, 0u, 1u);
        memcpy(pt + ROSIE_UDP_VIDEO_FRAG_HDR, f->data, f->data_len);
        batch.batch_limit  = 1u;
        batch.batch_gap_ns = 180000ULL;
        batch.next_send_ns = udp_now_ns();
        for (int copy = 0; copy < 2; copy++) {
            uint64_t nseq = ++(*tx_seq_io);
            if (!udp_batch_push(&batch, ROSIE_UDP_PKT_VIDEO_FRAG, session_id, nseq,
                                pt, ROSIE_UDP_VIDEO_FRAG_HDR + f->data_len)) {
                break;
            }
        }
        (void)udp_batch_flush(&batch);
        rosie_aead_free(aead);
        return batch.total_sent;
    }

    if (total_pkts > 4u) {
        /* Data-driven pacing strictly from `RosieNetProfileSpec` table (zero hardcoded magic numbers!). */
        uint32_t batches = (total_pkts + 1u) / 2u;
        uint64_t wire_bps = rosie_net_profile_wire_bps(prof, target_kbps);
        uint64_t bytes_per_batch = (uint64_t)(csz + 96u) * 2ULL;
        uint64_t gap_ns = (bytes_per_batch * 8ULL * 1000000000ULL) / wire_bps;
        uint64_t max_spread_ns = is_idr ? prof->idr_max_spread_ns : prof->p_max_spread_ns;
        if (batches > 1u && gap_ns * (uint64_t)batches > max_spread_ns) {
            gap_ns = max_spread_ns / (uint64_t)batches;
        }
        batch.batch_gap_ns = gap_ns;
        batch.next_send_ns = udp_now_ns();
    }

    for (uint32_t idx = 0u; idx < frag_cnt; idx++) {
        size_t off   = (size_t)idx * (size_t)csz;
        size_t rem   = (size_t)f->data_len - off;
        size_t chunk = rem > (size_t)csz ? (size_t)csz : rem;

        pack_video_base_hdr(pt, f, (uint16_t)idx, (uint16_t)frag_cnt);
        memcpy(pt + ROSIE_UDP_VIDEO_FRAG_HDR, f->data + off, chunk);

        uint64_t nseq = ++(*tx_seq_io);
        if (!udp_batch_push(&batch, ROSIE_UDP_PKT_VIDEO_FRAG, session_id, nseq,
                            pt, ROSIE_UDP_VIDEO_FRAG_HDR + chunk)) {
            rosie_aead_free(aead);
            return batch.total_sent;
        }

        /* Emit systematic Cauchy Reed-Solomon GF(2^8) parity shards right after each block! */
        bool block_end = (((idx + 1u) % grp) == 0u) || (idx + 1u == frag_cnt);
        if (block_end) {
            uint32_t blk_start = (idx / grp) * grp;
            uint32_t blk_k     = idx - blk_start + 1u;
            uint32_t blk_m     = rosie_udp_rs_parity_count_ex(blk_k, is_idr, extra_parity);
            if (blk_m > 0u) {
                size_t blk_off   = (size_t)blk_start * (size_t)csz;
                size_t blk_bytes = (size_t)f->data_len - blk_off;
                size_t max_blk_b = (size_t)blk_k * (size_t)csz;
                if (blk_bytes > max_blk_b) blk_bytes = max_blk_b;
                for (uint32_t pidx = 0u; pidx < blk_m; pidx++) {
                    uint16_t par_len = 0u, blk_last_len = 0u;
                    if (rosie_fec_encode_block_parity(f->data + blk_off, blk_bytes, csz,
                                                      blk_k, pidx,
                                                      pt + ROSIE_UDP_VIDEO_RS_HDR,
                                                      &par_len, &blk_last_len)) {
                        pack_video_base_hdr(pt, f, (uint16_t)blk_start, (uint16_t)frag_cnt);
                        pt[34] = (uint8_t)blk_k;
                        pt[35] = (uint8_t)blk_m;
                        pt[36] = (uint8_t)pidx;
                        pt[37] = 0u;
                        wr_u16(pt + 38, blk_last_len);
                        uint64_t fseq = ++(*tx_seq_io);
                        (void)udp_batch_push(&batch, ROSIE_UDP_PKT_VIDEO_RS, session_id, fseq,
                                             pt, ROSIE_UDP_VIDEO_RS_HDR + (size_t)par_len);
                    }
                }
            }
        }
    }

    (void)udp_batch_flush(&batch);
    rosie_aead_free(aead);
    return batch.total_sent;
}

uint32_t rosie_udp_send_video_frame_ex2(RosieSocket              fd,
                                        const RosieUdpAddr      *peer,
                                        const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                        uint32_t                 session_id,
                                        uint64_t                *tx_seq_io,
                                        const VwpScreenFrameMsg *f,
                                        uint32_t                 chunk_size,
                                        uint32_t                 fec_group,
                                        uint32_t                 target_kbps,
                                        uint32_t                 extra_parity) {
    return rosie_udp_send_video_frame_profile(fd, peer, key, session_id, tx_seq_io, f,
                                              chunk_size, fec_group, target_kbps, extra_parity,
                                              NULL);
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
    return rosie_udp_send_video_frame_ex2(fd, peer, key, session_id, tx_seq_io, f,
                                          chunk_size, fec_group, target_kbps, 0u);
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
