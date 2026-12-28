/* Pure C17 VWP1.2 1-RTT Hybrid Post-Quantum E2EE Session Layer & Open-Core OCP Vtables.
 *
 * ZERO GLib / ZERO GTK / ZERO OS-only headers — compiles identically across Linux, Windows
 * (MinGW), macOS, and ARM/embedded satellites.
 *
 * Cryptography & Protocol guarantees:
 *  - 1-RTT Hybrid Key Exchange: X25519 (RFC 7748) || ML-KEM-768 (NIST FIPS 203)
 *  - Transcript binding: SHA-256 over domain tag, server_nonce[32], client_nonce[32],
 *    Argon2id-stretched device PIN key, and optional server identity binding (e.g. the pinned
 *    TLS certificate SHA-256 fingerprint), with server_pk[1216] || client_ct[1120] bound into
 *    the hybrid KEM salt. A MITM substituting keys or terminating TLS with a different server
 *    identity derives divergent traffic keys and fails AEAD key confirmation.
 *  - PIN stretching: Argon2id (RFC 9106, t=2, m=19 MiB, p=1) salted with the identity binding
 *    so offline PIN brute force costs a full memory-hard evaluation per guess
 *  - Directional traffic keys (c2s / s2c) + 4-byte implicit IV salts via HKDF-SHA-256
 *  - Per-frame AES-256-GCM AEAD (`VWP_MSG_PQ_ENC`) with AAD = outer 8B header || 8B counter
 *  - 64-bit sliding replay-window bitmask (blocks duplicate/replayed/expired frames;
 *    updated ONLY after AEAD tag verification succeeds)
 *  - Auto-rekey threshold: 30 minutes OR 64 MiB per direction (independent TX / RX counters,
 *    each with a hard 128 MiB AEAD ceiling so heavy inbound traffic never locks out TX)
 *  - Forward secrecy & secure wipe: ephemeral handshake secrets wiped immediately on finish,
 *    and `rosie_pq_session_clear()` zeroes every key with `rosie_secure_zero()`
 *
 * Open-Core Extension Points (OCP Vtables):
 *  - `RosieRelayOps`: transport abstraction (direct LAN vs future zero-knowledge E2EE relay)
 *  - `RosieSyncOps` : state sync abstraction (local encrypted backup vs future E2EE cloud sync)
 */
#ifndef ROSIE_CORE_PQ_SESSION_H
#define ROSIE_CORE_PQ_SESSION_H

#include "rosie_base.h"
#include "rosie_pqc.h"
#include "rosie_vwp.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_PQ_NONCE_BYTES     32u
#define ROSIE_PQ_IV_SALT_BYTES   4u
#define ROSIE_PQ_REPLAY_WINDOW   64u
#define ROSIE_PQ_REKEY_MAX_MS    (30LL * 60LL * 1000LL)      /* 30 minutes */
#define ROSIE_PQ_REKEY_MAX_BYTES (64ULL * 1024ULL * 1024ULL) /* 64 MiB (per direction) */
#define ROSIE_PQ_HARD_MAX_BYTES  (2ULL * ROSIE_PQ_REKEY_MAX_BYTES) /* hard AEAD ceiling per direction */
#define ROSIE_PQ_HARD_MAX_FRAMES (1ULL << 32)

/* Argon2id PIN-stretching parameters (OWASP 2023 minimum profile; Pi Zero 2 W friendly). */
#define ROSIE_PQ_PIN_KEY_BYTES      32u
#define ROSIE_PQ_PIN_ARGON2_T       2u
#define ROSIE_PQ_PIN_ARGON2_M_KIB   19456u
#define ROSIE_PQ_PIN_ARGON2_LANES   1u
#define ROSIE_PQ_MAX_BINDING_BYTES  256u

typedef enum {
    ROSIE_PQ_ROLE_NONE   = 0,
    ROSIE_PQ_ROLE_SERVER = 1,
    ROSIE_PQ_ROLE_CLIENT = 2,
} RosiePqRole;

typedef struct {
    RosiePqRole role;
    bool        established;

    /* Ephemeral server handshake material (wiped immediately upon server_finish or clear) */
    bool    server_init_pending;
    uint8_t server_sk[ROSIE_HYBRID_SK_BYTES];
    uint8_t server_pk[ROSIE_HYBRID_PK_BYTES];
    uint8_t server_nonce[ROSIE_PQ_NONCE_BYTES];

    /* Directional AES-256-GCM traffic keys & 4-byte nonce prefixes */
    uint8_t tx_key[ROSIE_AES256_KEY_BYTES];
    uint8_t rx_key[ROSIE_AES256_KEY_BYTES];
    uint8_t tx_iv_salt[ROSIE_PQ_IV_SALT_BYTES];
    uint8_t rx_iv_salt[ROSIE_PQ_IV_SALT_BYTES];

    /* Transcript-bound 32-byte session identifier (identical on client & server) */
    uint8_t session_id[ROSIE_SHA256_BYTES];

    /* Monotonic TX counter & 64-bit sliding RX replay window */
    uint64_t tx_seq;
    uint64_t rx_high_water;
    uint64_t rx_replay_mask; /* bit 0 = rx_high_water; bit k = rx_high_water - k */
    bool     rx_seen_any;

    /* Auto-rekey accounting (independent per-direction counters) */
    union {
        uint64_t bytes_tx;        /* plaintext bytes sealed by wrap_frame (TX direction) */
        uint64_t bytes_encrypted; /* DEPRECATED alias of bytes_tx (kept for source compatibility) */
    };
    uint64_t bytes_rx;            /* plaintext bytes opened by unwrap_frame (RX direction) */
    int64_t  established_ms;
} RosiePqSession;

/* ---------- 1-RTT Hybrid X25519 + ML-KEM-768 Handshake ---------- */

/* Server Step 1: generate ephemeral hybrid keypair + 32B server_nonce.
 * Outputs `pk_out[1216]` and `nonce_out[32]` to send inside `VWP_MSG_PQ_INIT` (server). */
bool rosie_pq_session_server_init(RosiePqSession *srv,
                                  uint8_t         pk_out[ROSIE_HYBRID_PK_BYTES],
                                  uint8_t         nonce_out[ROSIE_PQ_NONCE_BYTES]);

/* Client Step 2: encapsulate against `srv_pk`, bind `srv_nonce` + fresh `cli_nonce_out`
 * + optional `device_pin_opt`, and derive directional traffic keys.
 * Outputs `ct_out[1120]` and `cli_nonce_out[32]` to send inside `VWP_MSG_PQ_INIT` (client). */
bool rosie_pq_session_client_finish(RosiePqSession *cli,
                                    const uint8_t   srv_pk[ROSIE_HYBRID_PK_BYTES],
                                    const uint8_t   srv_nonce[ROSIE_PQ_NONCE_BYTES],
                                    uint8_t         ct_out[ROSIE_HYBRID_CT_BYTES],
                                    uint8_t         cli_nonce_out[ROSIE_PQ_NONCE_BYTES],
                                    const char     *device_pin_opt);

/* Server Step 3: decapsulate `ct`, bind `cli_nonce` + optional `device_pin_opt`, derive
 * directional traffic keys, and immediately wipe ephemeral `server_sk` for forward secrecy. */
bool rosie_pq_session_server_finish(RosiePqSession *srv,
                                    const uint8_t   ct[ROSIE_HYBRID_CT_BYTES],
                                    const uint8_t   cli_nonce[ROSIE_PQ_NONCE_BYTES],
                                    const char     *device_pin_opt);

/* Identity-bound variants: `binding` (<= ROSIE_PQ_MAX_BINDING_BYTES, may be NULL/0) is mixed into
 * the transcript context and the Argon2id PIN salt. Pass the server's long-term identity on both
 * sides (e.g. the server's 64-char TLS certificate SHA-256 fingerprint: the server uses its own,
 * the client uses the pinned/observed peer fingerprint) so a MITM cannot substitute keys. */
bool rosie_pq_session_client_finish_ex(RosiePqSession *cli,
                                       const uint8_t   srv_pk[ROSIE_HYBRID_PK_BYTES],
                                       const uint8_t   srv_nonce[ROSIE_PQ_NONCE_BYTES],
                                       uint8_t         ct_out[ROSIE_HYBRID_CT_BYTES],
                                       uint8_t         cli_nonce_out[ROSIE_PQ_NONCE_BYTES],
                                       const char     *device_pin_opt,
                                       const uint8_t  *binding,
                                       size_t          binding_len);

bool rosie_pq_session_server_finish_ex(RosiePqSession *srv,
                                       const uint8_t   ct[ROSIE_HYBRID_CT_BYTES],
                                       const uint8_t   cli_nonce[ROSIE_PQ_NONCE_BYTES],
                                       const char     *device_pin_opt,
                                       const uint8_t  *binding,
                                       size_t          binding_len);

/* Derive the 32-byte Argon2id-stretched PIN key for `pin` salted by `binding` (memoized in a small
 * process-wide cache so reconnects/rekeys do not repeat the memory-hard computation). */
bool rosie_pq_pin_stretch(const char    *pin,
                          const uint8_t *binding,
                          size_t         binding_len,
                          uint8_t        out_key[ROSIE_PQ_PIN_KEY_BYTES]);

/* ---------- VWP_MSG_PQ_ENC Frame Wrap & Unwrap ---------- */

/* Encrypt an inner VWP frame into an authenticated `VWP_MSG_PQ_ENC` outer frame in `out_pq_frame`.
 * AAD binds the 8-byte outer VWP header and 8-byte little-endian monotonic counter. */
bool rosie_pq_session_wrap_frame(RosiePqSession *s,
                                 uint32_t        outer_seq,
                                 const uint8_t  *inner_frame,
                                 size_t          inner_len,
                                 VwpBuf         *out_pq_frame);

/* Verify and decrypt a `VWP_MSG_PQ_ENC` frame into `out_inner_frame`.
 * Rejects malformed frames, invalid GCM tags, bit-flips, MITM wrong keys, and replays. */
bool rosie_pq_session_unwrap_frame(RosiePqSession *s,
                                   const uint8_t  *pq_frame,
                                   size_t          pq_len,
                                   VwpBuf         *out_inner_frame);

/* Return true if session has reached the 30-minute or 64 MiB (either direction) rekey threshold.
 * Pass `now_ms <= 0` to sample the monotonic clock automatically. */
bool rosie_pq_session_needs_rekey(const RosiePqSession *s, int64_t now_ms);

/* Securely wipe all key material and reset session state (safe no-op on NULL). */
void rosie_pq_session_clear(RosiePqSession *s);

/* ========================================================================= *
 *  Open-Core OCP Vtables: Relay Transport & Zero-Knowledge Multi-Device Sync *
 * ========================================================================= */

/* Open-Core vtable for opaque PQ-E2EE frame transport:
 *   - Core / OSS default: direct LAN / Tailscale TLS+WS connection
 *   - Future Pro / self-hosted relay: zero-knowledge blind relay (never sees plaintext)
 */
typedef struct RosieRelayOps {
    const char *name; /* e.g. "direct-lan", "e2ee-relay" */
    void       *ctx;  /* implementation-owned opaque state */

    /* Establish link to `endpoint` for `room_or_device_id` using 32-byte auth token. */
    bool (*connect)(void          *ctx,
                    const char    *endpoint,
                    const char    *room_or_device_id,
                    const uint8_t  auth_token[32],
                    int            timeout_ms);

    /* Transmit one opaque VWP1.2 frame (typically `VWP_MSG_PQ_INIT` or `VWP_MSG_PQ_ENC`). */
    bool (*send_frame)(void          *ctx,
                       const uint8_t *frame,
                       size_t         len,
                       int            timeout_ms);

    /* Receive one opaque VWP1.2 frame.
     * Returns: 1 = frame received (`*len_out` set), 0 = timeout/no data, -1 = transport error. */
    int (*recv_frame)(void    *ctx,
                      uint8_t *buf_out,
                      size_t   buf_cap,
                      size_t  *len_out,
                      int      timeout_ms);

    /* Return true if transport link is currently active. */
    bool (*is_connected)(void *ctx);

    /* Gracefully tear down connection (idempotent). */
    void (*disconnect)(void *ctx);
} RosieRelayOps;

/* Open-Core vtable for zero-knowledge `RSE1`-sealed state sync:
 *   - Core / OSS default: local encrypted directory/archive backup
 *   - Future Pro / self-hosted sync: zero-knowledge multi-device vault/memory sync
 */
typedef struct RosieSyncOps {
    const char *name; /* e.g. "local-backup", "e2ee-sync" */
    void       *ctx;  /* implementation-owned opaque state */

    /* Upload one client-sealed `RSE1` blob for `namespace_id` at monotonic `version`. */
    bool (*push_blob)(void          *ctx,
                      const char    *namespace_id,
                      uint64_t       version,
                      const uint8_t *sealed_rse1,
                      size_t         len);

    /* Fetch latest `RSE1` blob newer than `since_version`.
     * Caller owns `*out_sealed_rse1` and frees it with `free()`.
     * Returns true on success (sets `*out_sealed_rse1 = NULL, *out_len = 0` if already up to date). */
    bool (*pull_blob)(void       *ctx,
                      const char *namespace_id,
                      uint64_t    since_version,
                      uint64_t   *out_version,
                      uint8_t   **out_sealed_rse1,
                      size_t     *out_len);

    /* Query highest stored version for `namespace_id` (0 if none). */
    bool (*head_version)(void       *ctx,
                         const char *namespace_id,
                         uint64_t   *out_version);

    /* Release resources held by `ctx` (idempotent). */
    void (*close)(void *ctx);
} RosieSyncOps;

/* Return true when all required function pointers of a `RosieRelayOps` vtable are wired. */
bool rosie_relay_ops_valid(const RosieRelayOps *ops);

/* Return true when all required function pointers of a `RosieSyncOps` vtable are wired. */
bool rosie_sync_ops_valid(const RosieSyncOps *ops);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PQ_SESSION_H */
