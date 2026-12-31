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

#include "core/rosie_net_profile.h"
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
#define ROSIE_UDP_MAX_PAYLOAD      1440u /* 16 + 1440 + 16 = 1472 B (exact 1500 Ethernet/Wi-Fi/USB MTU) */
#define ROSIE_UDP_MAX_PACKET       (ROSIE_UDP_HDR_BYTES + ROSIE_UDP_MAX_PAYLOAD + ROSIE_UDP_TAG_BYTES)
#define ROSIE_UDP_VIDEO_FRAG_HDR    34u
#define ROSIE_UDP_VIDEO_FEC_HDR     36u  /* 34B frag hdr + u16 last_chunk_len (small frames <= 16 frags) */
#define ROSIE_UDP_VIDEO_FEC_BLK_HDR 38u  /* 34B base hdr + u16 blk_len + u16 blk_last_len (legacy XOR block FEC) */
#define ROSIE_UDP_VIDEO_RS_HDR      40u  /* 34B base hdr + u8 blk_k + u8 blk_m + u8 pidx + u8 res + u16 blk_last_len */
#define ROSIE_UDP_VIDEO_MAX_CHUNK   1360u /* LAN-UDP MTU-safe (1430 B wire -> 33% fewer syscalls & GCM ops!) */
#define ROSIE_UDP_VIDEO_WAN_CHUNK   1160u /* Tailscale/WireGuard 1280-MTU safe (1230 B wire) */
#define ROSIE_UDP_VIDEO_MAX_FRAGS   2048u /* Up to ~2.78 MB frames for 500 Mbps native 4K/1440p! */
#define ROSIE_UDP_FEC_GROUP         16u   /* 1 XOR parity per 16 P-frame fragments */
#define ROSIE_UDP_FEC_GROUP_IDR     8u    /* 2x denser XOR parity on large IDRs (burst resilient!) */
#define ROSIE_UDP_DIR_S2C           0u
#define ROSIE_UDP_DIR_C2S           1u

typedef enum {
    ROSIE_UDP_PKT_PROBE         = 1, /* Bidirectional keepalive & NAT/Tailscale/LAN peer discovery */
    ROSIE_UDP_PKT_VIDEO_FRAG    = 2, /* Server -> Client fragmented video/JPEG frame */
    ROSIE_UDP_PKT_AUDIO_PCM     = 3, /* Server -> Client desktop audio packet (Opus 48kHz / PCM16) */
    ROSIE_UDP_PKT_INPUT_MOVE    = 4, /* Client -> Server high-rate pointer move / live drag */
    ROSIE_UDP_PKT_IDR_NACK      = 5, /* Client -> Server ACK + optional instant IDR request */
    ROSIE_UDP_PKT_VIDEO_FEC     = 6, /* Server -> Client 1-packet XOR parity (frames <= 16 frags) */
    ROSIE_UDP_PKT_VIDEO_FEC_BLK = 7, /* Server -> Client block-interleaved XOR parity */
    ROSIE_UDP_PKT_INPUT_REL     = 8, /* Client -> Server 2x redundant click/key/scroll with seq dedup */
    ROSIE_UDP_PKT_VIDEO_RS      = 9,  /* Server -> Client systematic Cauchy Reed-Solomon GF(2^8) parity shard */
    ROSIE_UDP_PKT_VIDEO_NACK    = 10, /* Client -> Server sub-frame missing-fragment NACK for 2ms LAN ARQ */
    ROSIE_UDP_PKT_INPUT_KEY     = 11, /* Client -> Server 2x redundant USB HID KEY_DOWN / KEY_UP */
    ROSIE_UDP_PKT_INPUT_REL_MSE = 12, /* Client -> Server raw unbuffered relative mouse (dx, dy) + buttons */
    ROSIE_UDP_PKT_GAMEPAD       = 13, /* Client -> Server multi-controller Xbox360/DS4 state (20 B) */
    ROSIE_UDP_PKT_RUMBLE        = 14, /* Server -> Client haptic force-feedback rumble (8 B) */
    ROSIE_UDP_PKT_MTU_PROBE     = 15, /* Bidirectional padded PMTUD probe + confirmed MTU chunk report */
    ROSIE_UDP_PKT_MIC_AUDIO     = 16, /* Client -> Server wireless/wired PC microphone stream (Opus/PCM16) */
} RosieUdpPktType;

#define ROSIE_UDP_NACK_MAX_INDICES 32u /* Max missing fragment indices per sub-frame NACK */
#define ROSIE_UDP_RETX_SLOTS        4u /* Last 4 sent video frames retained for sub-frame ARQ */

/* Adaptive RS-FEC parity controller (pure C17, zero-alloc):
 * Baseline extra_parity = 0; bumps +1/+2 on Wi-Fi NACK or IDR loss and decays after clean air. */
typedef struct {
    uint32_t extra_parity;
    int64_t  last_loss_us;
    int64_t  last_decay_us;
} RosieUdpFecAdapt;

/* Fixed-capacity 4-frame retransmission ring owned by UDP TX thread (zero-copy ownership transfer). */
typedef struct {
    bool              valid;
    uint32_t          session_id;
    uint32_t          chunk_size;
    VwpScreenFrameMsg frame;
} RosieUdpRetxEntry;

typedef struct {
    RosieUdpRetxEntry entries[ROSIE_UDP_RETX_SLOTS];
    uint32_t          cursor;
} RosieUdpRetxCache;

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

/* Seal / Open using a pre-initialized hardware-accelerated `RosieAeadCtx` (zero per-packet key schedule!). */
size_t rosie_udp_seal_ctx(RosieAeadCtx  *aead,
                          uint32_t       dir,
                          uint8_t        pkt_type,
                          uint32_t       session_id,
                          uint64_t       nonce_seq,
                          const uint8_t *pt,
                          size_t         pt_len,
                          uint8_t       *out,
                          size_t         out_cap);

bool rosie_udp_open_ctx(RosieAeadCtx      *aead,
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

/* Non-blocking sendto/recvfrom helpers, IPv4 endpoint builder & LAN path detection. */
bool rosie_udp_make_addr(const char *ipv4, uint16_t port, RosieUdpAddr *out);
bool rosie_udp_sendto(RosieSocket fd, const RosieUdpAddr *addr, const uint8_t *buf, size_t len);
int  rosie_udp_recvfrom(RosieSocket fd, uint8_t *buf, size_t cap, RosieUdpAddr *from_out);
bool rosie_udp_addr_is_lan(const RosieUdpAddr *addr);

/* Fragment and transmit a complete `VwpScreenFrameMsg` over AEAD-UDP with burst-resilient RS-FEC.
 * Increments `*tx_seq_io` once per emitted datagram. Returns number of datagrams sent (0 on err). */
uint32_t rosie_udp_rs_parity_count(uint32_t blk_k, bool is_idr);
uint32_t rosie_udp_rs_parity_count_ex(uint32_t blk_k, bool is_idr, uint32_t extra_parity);
uint32_t rosie_udp_video_packet_count(uint32_t data_len);
uint32_t rosie_udp_video_packet_count_ex(uint32_t data_len, uint32_t chunk_size, uint32_t fec_group);
uint32_t rosie_udp_video_packet_count_rs(uint32_t data_len, uint32_t chunk_size, uint32_t fec_group, bool is_idr);
uint32_t rosie_udp_video_packet_count_rs_ex(uint32_t data_len,
                                            uint32_t chunk_size,
                                            uint32_t fec_group,
                                            bool     is_idr,
                                            uint32_t extra_parity);

/* Adaptive RS-FEC controller lifecycle & queries. */
void     rosie_udp_fec_adapt_init(RosieUdpFecAdapt *a);
void     rosie_udp_fec_adapt_on_loss(RosieUdpFecAdapt *a, int64_t now_us);
uint32_t rosie_udp_fec_adapt_extra(RosieUdpFecAdapt *a, int64_t now_us);

/* Sub-frame ARQ retransmission cache (single-writer, takes ownership of `frame_take`). */
void     rosie_udp_retx_cache_init(RosieUdpRetxCache *c);
void     rosie_udp_retx_cache_clear(RosieUdpRetxCache *c);
void     rosie_udp_retx_cache_put(RosieUdpRetxCache *c,
                                  uint32_t           session_id,
                                  uint32_t           chunk_size,
                                  VwpScreenFrameMsg *frame_take);
bool     rosie_udp_decode_video_nack(const uint8_t *pt,
                                     size_t         pt_len,
                                     uint32_t      *frame_seq_out,
                                     uint16_t      *frag_count_out,
                                     uint16_t       missing_out[ROSIE_UDP_NACK_MAX_INDICES],
                                     uint32_t      *missing_count_out);
uint32_t rosie_udp_retx_send_missing(const RosieUdpRetxCache *c,
                                     RosieSocket              fd,
                                     const RosieUdpAddr      *peer,
                                     const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                     uint32_t                 session_id,
                                     uint64_t                *tx_seq_io,
                                     uint32_t                 frame_seq,
                                     const uint16_t          *missing_idx,
                                     uint32_t                 missing_count);

uint32_t rosie_udp_send_video_frame(RosieSocket              fd,
                                    const RosieUdpAddr      *peer,
                                    const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                    uint32_t                 session_id,
                                    uint64_t                *tx_seq_io,
                                    const VwpScreenFrameMsg *frame);

uint32_t rosie_udp_send_video_frame_ex(RosieSocket              fd,
                                       const RosieUdpAddr      *peer,
                                       const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                       uint32_t                 session_id,
                                       uint64_t                *tx_seq_io,
                                       const VwpScreenFrameMsg *frame,
                                       uint32_t                 chunk_size,
                                       uint32_t                 fec_group,
                                       uint32_t                 target_kbps);

uint32_t rosie_udp_send_video_frame_ex2(RosieSocket              fd,
                                        const RosieUdpAddr      *peer,
                                        const uint8_t            key[ROSIE_AES256_KEY_BYTES],
                                        uint32_t                 session_id,
                                        uint64_t                *tx_seq_io,
                                        const VwpScreenFrameMsg *frame,
                                        uint32_t                 chunk_size,
                                        uint32_t                 fec_group,
                                        uint32_t                 target_kbps,
                                        uint32_t                 extra_parity);

uint32_t rosie_udp_send_video_frame_profile(RosieSocket                fd,
                                            const RosieUdpAddr        *peer,
                                            const uint8_t              key[ROSIE_AES256_KEY_BYTES],
                                            uint32_t                   session_id,
                                            uint64_t                  *tx_seq_io,
                                            const VwpScreenFrameMsg   *frame,
                                            uint32_t                   chunk_size,
                                            uint32_t                   fec_group,
                                            uint32_t                   target_kbps,
                                            uint32_t                   extra_parity,
                                            const RosieNetProfileSpec *profile);

/* Compute XOR parity over `data[0..data_len)` segmented into `chunk_size` blocks. */
uint32_t rosie_udp_compute_xor_fec(const uint8_t *data,
                                   uint32_t       data_len,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *last_chunk_len_out);

/* Compute block-interleaved XOR parity over fragments `[blk_start .. blk_start + blk_len)`. */
bool rosie_udp_compute_block_fec(const uint8_t *data,
                                 uint32_t       data_len,
                                 uint32_t       blk_start,
                                 uint32_t       blk_len,
                                 uint8_t       *parity_out,
                                 uint16_t      *parity_len_out,
                                 uint16_t      *blk_last_len_out);

bool rosie_udp_compute_block_fec_ex(const uint8_t *data,
                                    uint32_t       data_len,
                                    uint32_t       chunk_size,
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
