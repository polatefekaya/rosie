/* Pure C17 VWP1.2 1-RTT Hybrid Post-Quantum E2EE Session State Machine.
 *
 * Implements X25519 + ML-KEM-768 hybrid handshake, HKDF-SHA-256 directional key derivation,
 * AES-256-GCM authenticated framing (`VWP_MSG_PQ_ENC`), 64-bit sliding replay protection,
 * 30 min / 64 MiB auto-rekey accounting, and compiler-barrier key zeroization.
 */
#include "rosie_pq_session.h"

#include <stdlib.h>
#include <string.h>

/* Guarantee wire-size alignment between VWP1.2 framing and PQC primitives at compile time. */
_Static_assert(VWP_PQ_PK_BYTES    == ROSIE_HYBRID_PK_BYTES, "VWP_PQ_PK_BYTES mismatch");
_Static_assert(VWP_PQ_CT_BYTES    == ROSIE_HYBRID_CT_BYTES, "VWP_PQ_CT_BYTES mismatch");
_Static_assert(VWP_PQ_NONCE_BYTES == ROSIE_PQ_NONCE_BYTES,  "VWP_PQ_NONCE_BYTES mismatch");
_Static_assert(VWP_PQ_TAG_BYTES   == ROSIE_GCM_TAG_BYTES,   "VWP_PQ_TAG_BYTES mismatch");
_Static_assert(ROSIE_PQ_IV_SALT_BYTES + 8u == ROSIE_GCM_NONCE_BYTES, "GCM nonce size mismatch");

static const uint8_t PQ_CTX_DOMAIN[]     = "rosie-vwp1.2-pq-ctx-v1";
static const uint8_t PQ_TRAFFIC_INFO[]   = "rosie-vwp1.2-pq-traffic-v1";

/* Derive 104 bytes of directional session material from the hybrid shared secret:
 *   [0..31]   client->server AES-256-GCM key
 *   [32..63]  server->client AES-256-GCM key
 *   [64..67]  client->server 4-byte IV salt
 *   [68..71]  server->client 4-byte IV salt
 *   [72..103] 32-byte transcript-bound session_id
 */
#define PQ_KEYBLOCK_BYTES (32u + 32u + 4u + 4u + 32u)

static void store16_le(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void store32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void store64_le(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; i++) {
        p[i] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
}

static int64_t monotonic_ms_now(void) {
    return rosie_time_monotonic_us() / 1000LL;
}

/* Compute SHA-256(domain || srv_nonce[32] || cli_nonce[32] || le32(pin_len) || pin_bytes)
 * so every handshake key is cryptographically bound to both nonces and optional device PIN. */
static bool compute_handshake_context(const uint8_t srv_nonce[ROSIE_PQ_NONCE_BYTES],
                                      const uint8_t cli_nonce[ROSIE_PQ_NONCE_BYTES],
                                      const char   *device_pin_opt,
                                      uint8_t       ctx_out[ROSIE_SHA256_BYTES]) {
    size_t dom_len = sizeof(PQ_CTX_DOMAIN) - 1u;
    size_t pin_len = device_pin_opt ? strlen(device_pin_opt) : 0u;
    if (pin_len > 65536u) return false;

    size_t total = dom_len + ROSIE_PQ_NONCE_BYTES + ROSIE_PQ_NONCE_BYTES + 4u + pin_len;
    uint8_t stack_buf[256];
    uint8_t *buf = (total <= sizeof(stack_buf)) ? stack_buf : (uint8_t *)malloc(total);
    if (!buf) return false;

    size_t off = 0u;
    memcpy(buf + off, PQ_CTX_DOMAIN, dom_len); off += dom_len;
    memcpy(buf + off, srv_nonce, ROSIE_PQ_NONCE_BYTES); off += ROSIE_PQ_NONCE_BYTES;
    memcpy(buf + off, cli_nonce, ROSIE_PQ_NONCE_BYTES); off += ROSIE_PQ_NONCE_BYTES;
    store32_le(buf + off, (uint32_t)pin_len); off += 4u;
    if (pin_len > 0u) {
        memcpy(buf + off, device_pin_opt, pin_len);
    }

    rosie_sha256(buf, total, ctx_out);
    rosie_secure_zero(buf, total);
    if (buf != stack_buf) {
        free(buf);
    }
    return true;
}

/* Derive directional keys into `s` from hybrid shared secret + handshake context hash. */
static bool derive_session_keys(RosiePqSession *s,
                                RosiePqRole     role,
                                const uint8_t   shared_secret[ROSIE_HYBRID_SS_BYTES],
                                const uint8_t   ctx_hash[ROSIE_SHA256_BYTES]) {
    uint8_t okm[PQ_KEYBLOCK_BYTES];
    bool ok = rosie_hkdf_sha256(ctx_hash, ROSIE_SHA256_BYTES,
                                shared_secret, ROSIE_HYBRID_SS_BYTES,
                                PQ_TRAFFIC_INFO, sizeof(PQ_TRAFFIC_INFO) - 1u,
                                okm, sizeof(okm));
    if (!ok) {
        rosie_secure_zero(okm, sizeof(okm));
        return false;
    }

    const uint8_t *c2s_key  = okm + 0u;
    const uint8_t *s2c_key  = okm + 32u;
    const uint8_t *c2s_salt = okm + 64u;
    const uint8_t *s2c_salt = okm + 68u;
    const uint8_t *sid      = okm + 72u;

    if (role == ROSIE_PQ_ROLE_CLIENT) {
        memcpy(s->tx_key,     c2s_key,  ROSIE_AES256_KEY_BYTES);
        memcpy(s->rx_key,     s2c_key,  ROSIE_AES256_KEY_BYTES);
        memcpy(s->tx_iv_salt, c2s_salt, ROSIE_PQ_IV_SALT_BYTES);
        memcpy(s->rx_iv_salt, s2c_salt, ROSIE_PQ_IV_SALT_BYTES);
    } else {
        memcpy(s->tx_key,     s2c_key,  ROSIE_AES256_KEY_BYTES);
        memcpy(s->rx_key,     c2s_key,  ROSIE_AES256_KEY_BYTES);
        memcpy(s->tx_iv_salt, s2c_salt, ROSIE_PQ_IV_SALT_BYTES);
        memcpy(s->rx_iv_salt, c2s_salt, ROSIE_PQ_IV_SALT_BYTES);
    }
    memcpy(s->session_id, sid, ROSIE_SHA256_BYTES);

    rosie_secure_zero(okm, sizeof(okm));

    s->role            = role;
    s->established     = true;
    s->tx_seq          = 0u;
    s->rx_high_water   = 0u;
    s->rx_replay_mask  = 0u;
    s->rx_seen_any     = false;
    s->bytes_encrypted = 0u;
    s->established_ms  = monotonic_ms_now();
    return true;
}

/* Build 12-byte GCM nonce: 4-byte directional IV salt || 8-byte little-endian counter. */
static void build_gcm_nonce(const uint8_t iv_salt[ROSIE_PQ_IV_SALT_BYTES],
                            uint64_t      counter,
                            uint8_t       nonce_out[ROSIE_GCM_NONCE_BYTES]) {
    memcpy(nonce_out, iv_salt, ROSIE_PQ_IV_SALT_BYTES);
    store64_le(nonce_out + ROSIE_PQ_IV_SALT_BYTES, counter);
}

/* Check whether `counter` is fresh against the 64-bit sliding replay window (read-only). */
static bool replay_window_allows(const RosiePqSession *s, uint64_t counter) {
    if (!s->rx_seen_any) return true;
    if (counter > s->rx_high_water) return true;
    uint64_t diff = s->rx_high_water - counter;
    if (diff >= ROSIE_PQ_REPLAY_WINDOW) return false;
    return (s->rx_replay_mask & (1ULL << diff)) == 0ULL;
}

/* Commit an authenticated `counter` into the 64-bit sliding replay window. */
static void replay_window_commit(RosiePqSession *s, uint64_t counter) {
    if (!s->rx_seen_any) {
        s->rx_seen_any    = true;
        s->rx_high_water  = counter;
        s->rx_replay_mask = 1ULL;
        return;
    }
    if (counter > s->rx_high_water) {
        uint64_t shift = counter - s->rx_high_water;
        if (shift >= ROSIE_PQ_REPLAY_WINDOW) {
            s->rx_replay_mask = 1ULL;
        } else {
            s->rx_replay_mask = (s->rx_replay_mask << shift) | 1ULL;
        }
        s->rx_high_water = counter;
        return;
    }
    uint64_t diff = s->rx_high_water - counter;
    if (diff < ROSIE_PQ_REPLAY_WINDOW) {
        s->rx_replay_mask |= (1ULL << diff);
    }
}

/* ---------- Public Handshake API ---------- */

void rosie_pq_session_clear(RosiePqSession *s) {
    if (!s) return;
    rosie_secure_zero(s, sizeof(*s));
}

bool rosie_pq_session_server_init(RosiePqSession *srv,
                                  uint8_t         pk_out[ROSIE_HYBRID_PK_BYTES],
                                  uint8_t         nonce_out[ROSIE_PQ_NONCE_BYTES]) {
    if (!srv || !pk_out || !nonce_out) return false;
    rosie_pq_session_clear(srv);

    if (!rosie_pq_hybrid_keygen(srv->server_pk, srv->server_sk)) {
        rosie_pq_session_clear(srv);
        return false;
    }
    if (!rosie_csprng(srv->server_nonce, ROSIE_PQ_NONCE_BYTES)) {
        rosie_pq_session_clear(srv);
        return false;
    }

    memcpy(pk_out, srv->server_pk, ROSIE_HYBRID_PK_BYTES);
    memcpy(nonce_out, srv->server_nonce, ROSIE_PQ_NONCE_BYTES);
    srv->role                = ROSIE_PQ_ROLE_SERVER;
    srv->server_init_pending = true;
    return true;
}

bool rosie_pq_session_client_finish(RosiePqSession *cli,
                                    const uint8_t   srv_pk[ROSIE_HYBRID_PK_BYTES],
                                    const uint8_t   srv_nonce[ROSIE_PQ_NONCE_BYTES],
                                    uint8_t         ct_out[ROSIE_HYBRID_CT_BYTES],
                                    uint8_t         cli_nonce_out[ROSIE_PQ_NONCE_BYTES],
                                    const char     *device_pin_opt) {
    if (!cli || !srv_pk || !srv_nonce || !ct_out || !cli_nonce_out) return false;
    rosie_pq_session_clear(cli);

    uint8_t ctx_hash[ROSIE_SHA256_BYTES];
    uint8_t shared_secret[ROSIE_HYBRID_SS_BYTES];
    bool ok = false;

    if (!rosie_csprng(cli_nonce_out, ROSIE_PQ_NONCE_BYTES)) {
        goto cleanup;
    }
    if (!compute_handshake_context(srv_nonce, cli_nonce_out, device_pin_opt, ctx_hash)) {
        goto cleanup;
    }
    if (!rosie_pq_hybrid_encaps(ct_out, shared_secret, srv_pk, ctx_hash, sizeof(ctx_hash))) {
        goto cleanup;
    }
    ok = derive_session_keys(cli, ROSIE_PQ_ROLE_CLIENT, shared_secret, ctx_hash);

cleanup:
    rosie_secure_zero(ctx_hash, sizeof(ctx_hash));
    rosie_secure_zero(shared_secret, sizeof(shared_secret));
    if (!ok) {
        rosie_pq_session_clear(cli);
    }
    return ok;
}

bool rosie_pq_session_server_finish(RosiePqSession *srv,
                                    const uint8_t   ct[ROSIE_HYBRID_CT_BYTES],
                                    const uint8_t   cli_nonce[ROSIE_PQ_NONCE_BYTES],
                                    const char     *device_pin_opt) {
    if (!srv || !ct || !cli_nonce) return false;
    if (srv->role != ROSIE_PQ_ROLE_SERVER || !srv->server_init_pending) return false;

    uint8_t ctx_hash[ROSIE_SHA256_BYTES];
    uint8_t shared_secret[ROSIE_HYBRID_SS_BYTES];
    bool ok = false;

    if (!compute_handshake_context(srv->server_nonce, cli_nonce, device_pin_opt, ctx_hash)) {
        goto cleanup;
    }
    if (!rosie_pq_hybrid_decaps(shared_secret, ct, srv->server_sk, ctx_hash, sizeof(ctx_hash))) {
        goto cleanup;
    }
    ok = derive_session_keys(srv, ROSIE_PQ_ROLE_SERVER, shared_secret, ctx_hash);

cleanup:
    /* Always wipe ephemeral handshake secret key immediately for forward secrecy. */
    rosie_secure_zero(srv->server_sk, sizeof(srv->server_sk));
    rosie_secure_zero(srv->server_pk, sizeof(srv->server_pk));
    rosie_secure_zero(srv->server_nonce, sizeof(srv->server_nonce));
    srv->server_init_pending = false;

    rosie_secure_zero(ctx_hash, sizeof(ctx_hash));
    rosie_secure_zero(shared_secret, sizeof(shared_secret));
    if (!ok) {
        rosie_pq_session_clear(srv);
    }
    return ok;
}

/* ---------- VWP_MSG_PQ_ENC Wrap / Unwrap ---------- */

bool rosie_pq_session_wrap_frame(RosiePqSession *s,
                                 uint32_t        outer_seq,
                                 const uint8_t  *inner_frame,
                                 size_t          inner_len,
                                 VwpBuf         *out_pq_frame) {
    if (!s || !s->established || !out_pq_frame) return false;
    if (inner_len > 0u && !inner_frame) return false;

    const size_t overhead = VWP_HDR_SIZE + 8u + VWP_PQ_TAG_BYTES;
    if (inner_len > VWP_MAX_FRAME_BYTES - overhead) return false;
    /* Hard AEAD safety ceiling: refuse encryption past safe frame/byte bounds until rekeyed. */
    if (s->tx_seq >= (1ULL << 32)) return false;
    const uint64_t hard_max_bytes = 2ULL * ROSIE_PQ_REKEY_MAX_BYTES;
    if (s->bytes_encrypted > hard_max_bytes ||
        (uint64_t)inner_len > hard_max_bytes - s->bytes_encrypted) {
        return false;
    }

    uint64_t counter = s->tx_seq;
    uint8_t nonce[ROSIE_GCM_NONCE_BYTES];
    build_gcm_nonce(s->tx_iv_salt, counter, nonce);

    /* AAD = exact 8-byte outer VWP header || 8-byte little-endian counter. */
    uint8_t aad[VWP_HDR_SIZE + 8u];
    aad[0] = VWP_VERSION;
    aad[1] = (uint8_t)VWP_MSG_PQ_ENC;
    store16_le(aad + 2u, 0u);
    store32_le(aad + 4u, outer_seq);
    store64_le(aad + VWP_HDR_SIZE, counter);

    uint8_t dummy = 0;
    uint8_t *ct = (inner_len > 0u) ? (uint8_t *)malloc(inner_len) : &dummy;
    if (!ct) return false;

    uint8_t tag[ROSIE_GCM_TAG_BYTES];
    bool ok = rosie_aes256_gcm_encrypt(s->tx_key, nonce, aad, sizeof(aad),
                                       inner_len > 0u ? inner_frame : &dummy,
                                       inner_len, ct, tag);
    if (ok) {
        ok = vwp_encode_pq_enc(out_pq_frame, outer_seq, counter,
                               inner_len > 0u ? ct : NULL, inner_len, tag);
    }

    rosie_secure_zero(nonce, sizeof(nonce));
    if (ct != &dummy) {
        free(ct);
    }
    if (!ok) {
        vwp_buf_reset(out_pq_frame);
        return false;
    }

    s->tx_seq++;
    s->bytes_encrypted += (uint64_t)inner_len;
    return true;
}

bool rosie_pq_session_unwrap_frame(RosiePqSession *s,
                                   const uint8_t  *pq_frame,
                                   size_t          pq_len,
                                   VwpBuf         *out_inner_frame) {
    if (!s || !s->established || !pq_frame || !out_inner_frame) return false;
    vwp_buf_reset(out_inner_frame);

    VwpHeader hdr = {0};
    if (!vwp_decode_header(pq_frame, pq_len, &hdr)) return false;
    if (hdr.type != (uint8_t)VWP_MSG_PQ_ENC || hdr.flags != 0u) return false;

    VwpPqEncMsg enc = {0};
    if (!vwp_decode_pq_enc(pq_frame + VWP_HDR_SIZE, pq_len - VWP_HDR_SIZE, &enc)) {
        return false;
    }

    /* Fast replay pre-check; window is only mutated AFTER GCM tag verification succeeds. */
    if (!replay_window_allows(s, enc.counter)) return false;

    uint8_t nonce[ROSIE_GCM_NONCE_BYTES];
    build_gcm_nonce(s->rx_iv_salt, enc.counter, nonce);

    uint8_t dummy = 0;
    uint8_t *pt = (enc.ciphertext_len > 0u) ? (uint8_t *)malloc(enc.ciphertext_len) : &dummy;
    if (!pt) {
        rosie_secure_zero(nonce, sizeof(nonce));
        return false;
    }

    /* AAD is literally the received 8-byte outer header + 8-byte counter bytes. */
    bool ok = rosie_aes256_gcm_decrypt(s->rx_key, nonce,
                                       pq_frame, VWP_HDR_SIZE + 8u,
                                       enc.ciphertext_len > 0u ? enc.ciphertext : &dummy,
                                       enc.ciphertext_len,
                                       enc.tag, pt);
    rosie_secure_zero(nonce, sizeof(nonce));

    if (!ok) {
        if (pt != &dummy) {
            rosie_secure_zero(pt, enc.ciphertext_len);
            free(pt);
        }
        return false;
    }

    /* Copy authenticated plaintext into caller's VwpBuf. */
    if (enc.ciphertext_len > 0u) {
        if (out_inner_frame->cap < enc.ciphertext_len) {
            uint8_t *nb = (uint8_t *)realloc(out_inner_frame->data, enc.ciphertext_len);
            if (!nb) {
                rosie_secure_zero(pt, enc.ciphertext_len);
                free(pt);
                return false;
            }
            out_inner_frame->data = nb;
            out_inner_frame->cap  = enc.ciphertext_len;
        }
        memcpy(out_inner_frame->data, pt, enc.ciphertext_len);
        out_inner_frame->len = enc.ciphertext_len;
        rosie_secure_zero(pt, enc.ciphertext_len);
        free(pt);
    } else {
        out_inner_frame->len = 0u;
    }

    replay_window_commit(s, enc.counter);
    s->bytes_encrypted += (uint64_t)enc.ciphertext_len;
    return true;
}

bool rosie_pq_session_needs_rekey(const RosiePqSession *s, int64_t now_ms) {
    if (!s || !s->established) return false;
    if (s->bytes_encrypted >= ROSIE_PQ_REKEY_MAX_BYTES) return true;
    if (s->tx_seq >= (1ULL << 32)) return true;
    int64_t t = (now_ms > 0) ? now_ms : monotonic_ms_now();
    if (t >= s->established_ms && (t - s->established_ms) >= ROSIE_PQ_REKEY_MAX_MS) {
        return true;
    }
    return false;
}

/* ---------- Open-Core OCP Vtable Validators ---------- */

bool rosie_relay_ops_valid(const RosieRelayOps *ops) {
    return ops && ops->name && ops->connect && ops->send_frame &&
           ops->recv_frame && ops->is_connected && ops->disconnect;
}

bool rosie_sync_ops_valid(const RosieSyncOps *ops) {
    return ops && ops->name && ops->push_blob && ops->pull_blob &&
           ops->head_version && ops->close;
}
