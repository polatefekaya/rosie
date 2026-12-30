/* Pure C17 Authenticated AEAD-UDP Media & Pointer Fast Lane (`src/core/rosie_udp_media.{h,c}`).
 *
 * ZERO new dependencies — uses our existing NIST SP 800-38D AES-256-GCM (`rosie_pqc.h`)
 * with per-session 256-bit CSPRNG keys negotiated over TLS 1.3 (`VWP_MSG_MEDIA_SETUP`)!
 *
 * Wire packet layout (MTU-safe <= 1252 bytes for IPv6 & Tailscale WireGuard):
 *   Offset  Size   Field
 *   0       2      magic       ('R', 'U' = 0x52, 0x55)
 *   2       1      version     (1)
 *   3       1      pkt_type    (RosieUdpPktType)
 *   4       4      session_id  (u32 LE)
 *   8       8      nonce_seq   (u64 LE; 12B GCM IV = dir_u32_le || nonce_seq_u64_le)
 *   16      N      ciphertext  (encrypted inner payload, N <= 1220)
 *   16+N    16     gcm_tag     (AES-256-GCM auth tag over AAD = bytes[0..15] + ciphertext)
 *
 * Guarantees:
 *   - 0 Head-of-Line blocking (unreliable latest-frame-wins video + pointer motion + audio).
 *   - 64-packet sliding anti-replay window rejects replayed or spoofed UDP packets in O(1).
 *   - Portable POSIX + Winsock2 non-blocking socket helpers (integrates into existing poll()).
 */
#ifndef ROSIE_CORE_UDP_MEDIA_H
#define ROSIE_CORE_UDP_MEDIA_H

#include "core/rosie_pqc.h"
#include "core/rosie_tls.h"
#include "core/rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_UDP_MAGIC0           0x52u /* 'R' */
#define ROSIE_UDP_MAGIC1           0x55u /* 'U' */
#define ROSIE_UDP_VERSION          1u
#define ROSIE_UDP_HDR_BYTES        16u
#define ROSIE_UDP_TAG_BYTES        16u
#define ROSIE_UDP_MAX_PAYLOAD      1200u
#define ROSIE_UDP_MAX_PACKET       (ROSIE_UDP_HDR_BYTES + ROSIE_UDP_MAX_PAYLOAD + ROSIE_UDP_TAG_BYTES)
#define ROSIE_UDP_VIDEO_FRAG_HDR    34u
#define ROSIE_UDP_VIDEO_FEC_HDR     36u  /* 34B frag hdr + u16 last_chunk_len (small frames <= 16 frags) */
#define ROSIE_UDP_VIDEO_FEC_BLK_HDR 38u  /* 34B base hdr + u16 blk_start + u16 blk_last_len (block FEC) */
#define ROSIE_UDP_VIDEO_MAX_CHUNK   1024u /* 16 + 38 + 1024 + 16 = 1094 B (< 1280 WireGuard/IPv6 MTU!) */
#define ROSIE_UDP_VIDEO_MAX_FRAGS   1024u /* Up to 1 MB native 4K 10-bit keyframes over AEAD-UDP! */
#define ROSIE_UDP_FEC_GROUP         16u   /* 1 XOR parity packet per 16 data fragments (burst recovery!) */
#define ROSIE_UDP_DIR_S2C           0u
#define ROSIE_UDP_DIR_C2S           1u

typedef enum {
    ROSIE_UDP_PKT_PROBE         = 1, /* Bidirectional keepalive & NAT/Tailscale/LAN peer discovery */
    ROSIE_UDP_PKT_VIDEO_FRAG    = 2, /* Server -> Client fragmented video/JPEG frame */
    ROSIE_UDP_PKT_AUDIO_PCM     = 3, /* Server -> Client desktop audio packet (Opus 48kHz / PCM16) */
    ROSIE_UDP_PKT_INPUT_MOVE    = 4, /* Client -> Server high-rate pointer move / live drag */
    ROSIE_UDP_PKT_IDR_NACK      = 5, /* Client -> Server ACK + optional instant IDR request */
    ROSIE_UDP_PKT_VIDEO_FEC     = 6, /* Server -> Client 1-packet XOR parity (frames <= 16 frags) */
    ROSIE_UDP_PKT_VIDEO_FEC_BLK = 7, /* Server -> Client block-interleaved XOR parity (1 per 16 frags) */
} RosieUdpPktType;

/* 64-packet sliding anti-replay window (one per authenticated client session). */
typedef struct {
    uint64_t max_seq;
    uint64_t mask;
    bool     initialized;
} RosieUdpReplayWin;

/* Decoded outer header (authenticated as GCM AAD). */
typedef struct {
    uint8_t  pkt_type;
    uint32_t session_id;
    uint64_t nonce_seq;
} RosieUdpHeader;

/* Portable opaque peer address storage (fits IPv4/IPv6 sockaddr_storage). */
typedef struct {
    uint8_t  raw[128];
    uint32_t len;
    bool     valid;
} RosieUdpAddr;

void rosie_udp_replay_reset(RosieUdpReplayWin *w);
bool rosie_udp_replay_check_and_accept(RosieUdpReplayWin *w, uint64_t seq);

/* Peek unauthenticated header to look up `session_id` before decrypting. */
bool rosie_udp_peek_header(const uint8_t *pkt, size_t pkt_len, RosieUdpHeader *hdr_out);

/* Seal `plaintext` into a complete AEAD-UDP datagram (`out_cap >= pt_len + 32`). */
size_t rosie_udp_seal(const uint8_t  key[ROSIE_AES256_KEY_BYTES],
                      uint32_t       dir,
                      uint8_t        pkt_type,
                      uint32_t       session_id,
                      uint64_t       nonce_seq,
                      const uint8_t *pt,
                      size_t         pt_len,
                      uint8_t       *out,
                      size_t         out_cap);

/* Decrypt & authenticate an AEAD-UDP datagram + enforce anti-replay if `replay_opt != NULL`. */
bool rosie_udp_open(const uint8_t      key[ROSIE_AES256_KEY_BYTES],
                    uint32_t           expected_dir,
                    RosieUdpReplayWin *replay_opt,
                    const uint8_t     *pkt,
                    size_t             pkt_len,
                    RosieUdpHeader    *hdr_out,
                    uint8_t           *pt_out,
                    size_t             pt_cap,
                    size_t            *pt_len_out);

/* Bind a non-blocking UDP socket (port_hint == 0 chooses ephemeral OS port). */
RosieSocket rosie_udp_bind(const char *bind_addr, uint16_t port_hint, uint16_t *actual_port_out);

/* Non-blocking sendto/recvfrom helpers. */
bool rosie_udp_sendto(RosieSocket fd, const RosieUdpAddr *addr, const uint8_t *buf, size_t len);
int  rosie_udp_recvfrom(RosieSocket fd, uint8_t *buf, size_t cap, RosieUdpAddr *from_out);

/* Fragment and transmit a complete `VwpScreenFrameMsg` over AEAD-UDP (plus 1-packet XOR FEC
 * parity whenever `frag_cnt >= 2` so any single lost fragment recovers in 0 ms!).
 * Increments `*tx_seq_io` once per emitted datagram. Returns number of datagrams sent (0 on err). */
uint32_t rosie_udp_video_packet_count(uint32_t data_len);

uint32_t rosie_udp_send_video_frame(RosieSocket              fd,
                                    const RosieUdpAddr      *peer,
                                    const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                    uint32_t                 session_id,
                                    uint64_t                *tx_seq_io,
                                    const VwpScreenFrameMsg *frame);

/* Compute XOR parity over `data[0..data_len)` segmented into `ROSIE_UDP_VIDEO_MAX_CHUNK` blocks.
 * Writes `parity_len_out` bytes (<= `ROSIE_UDP_VIDEO_MAX_CHUNK`) into `parity_out` and sets
 * `*last_chunk_len_out`. Returns `frag_cnt` (0 on invalid input). Pure-C17 testable helper! */
uint32_t rosie_udp_compute_xor_fec(const uint8_t *data,
                                   uint32_t       data_len,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *last_chunk_len_out);

/* Compute block-interleaved XOR parity over fragments `[blk_start .. blk_start + blk_len)`.
 * Allows recovering up to 1 dropped packet per 16-fragment block simultaneously in 0 ms! */
bool rosie_udp_compute_block_fec(const uint8_t *data,
                                 uint32_t       data_len,
                                 uint32_t       blk_start,
                                 uint32_t       blk_len,
                                 uint8_t       *parity_out,
                                 uint16_t      *parity_len_out,
                                 uint16_t      *blk_last_len_out);

/* Send one desktop audio packet over AEAD-UDP. */
bool rosie_udp_send_audio(RosieSocket              fd,
                          const RosieUdpAddr      *peer,
                          const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                          uint32_t                 session_id,
                          uint64_t                *tx_seq_io,
                          const VwpScreenAudioMsg *audio);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_UDP_MEDIA_H */
