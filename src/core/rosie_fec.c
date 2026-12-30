/* Pure C17 Systematic Cauchy Reed-Solomon FEC over GF(2^8) implementation.
 *
 * Primitive polynomial: x^8 + x^4 + x^3 + x^2 + 1 (0x11D), generator alpha = 2.
 * Cauchy parity matrix: C[r][c] = inv(r ^ (32 + c)) for r in [0..7], c in [0..31].
 * Since {0..7} and {32..63} are disjoint in GF(2^8), every square submatrix of [I_k ; C]
 * is mathematically guaranteed invertible — recovering ANY `m` dropped packets per block!
 */
#include "core/rosie_fec.h"

#include <stdatomic.h>
#include <string.h>

static atomic_int g_gf_state = 0; /* 0 = uninit, 1 = initializing, 2 = ready */
static uint8_t    g_gf_exp[512];
static uint8_t    g_gf_log[256];
static uint8_t    g_gf_mul[256][256];

static void gf_ensure_init(void) {
    if (atomic_load_explicit(&g_gf_state, memory_order_acquire) == 2) return;
    int expected = 0;
    if (atomic_compare_exchange_strong(&g_gf_state, &expected, 1)) {
        uint16_t x = 1u;
        for (int i = 0; i < 255; i++) {
            g_gf_exp[i]     = (uint8_t)x;
            g_gf_exp[i + 255] = (uint8_t)x;
            g_gf_log[x]     = (uint8_t)i;
            x <<= 1;
            if (x & 0x100u) x ^= 0x11Du;
        }
        g_gf_exp[510] = g_gf_exp[0];
        g_gf_exp[511] = g_gf_exp[1];
        g_gf_log[0]   = 0u;

        for (int a = 0; a < 256; a++) {
            g_gf_mul[a][0] = 0u;
            g_gf_mul[0][a] = 0u;
        }
        for (int a = 1; a < 256; a++) {
            int la = (int)g_gf_log[a];
            for (int b = 1; b < 256; b++) {
                g_gf_mul[a][b] = g_gf_exp[la + (int)g_gf_log[b]];
            }
        }
        atomic_store_explicit(&g_gf_state, 2, memory_order_release);
    } else {
        while (atomic_load_explicit(&g_gf_state, memory_order_acquire) != 2) {
            /* brief spin during one-time 64KB table build (< 40 us) */
        }
    }
}

static inline uint8_t gf_inv(uint8_t a) {
    return a == 0u ? 0u : g_gf_exp[255 - (int)g_gf_log[a]];
}

static inline void gf_mul_add_slice(uint8_t *dst, const uint8_t *src, size_t len, uint8_t coef) {
    if (coef == 0u || len == 0u) return;
    if (coef == 1u) {
        for (size_t i = 0u; i < len; i++) dst[i] ^= src[i];
        return;
    }
    const uint8_t *tbl = g_gf_mul[coef];
    for (size_t i = 0u; i < len; i++) {
        dst[i] ^= tbl[src[i]];
    }
}

uint8_t rosie_fec_cauchy_coef(uint32_t parity_idx, uint32_t data_idx) {
    if (parity_idx >= ROSIE_FEC_MAX_PARITY || data_idx >= ROSIE_FEC_MAX_DATA) return 0u;
    gf_ensure_init();
    uint8_t denom = (uint8_t)(parity_idx ^ (32u + data_idx));
    return gf_inv(denom);
}

bool rosie_fec_encode_parity(const uint8_t *const *data,
                             const size_t         *data_lens,
                             uint32_t              k,
                             uint32_t              parity_idx,
                             uint8_t              *parity_out,
                             size_t                shard_len) {
    if (!data || !data_lens || !parity_out || shard_len == 0u ||
        k < 2u || k > ROSIE_FEC_MAX_DATA || parity_idx >= ROSIE_FEC_MAX_PARITY) {
        return false;
    }
    gf_ensure_init();
    memset(parity_out, 0, shard_len);
    for (uint32_t c = 0u; c < k; c++) {
        if (!data[c] || data_lens[c] > shard_len) return false;
        uint8_t coef = gf_inv((uint8_t)(parity_idx ^ (32u + c)));
        gf_mul_add_slice(parity_out, data[c], data_lens[c], coef);
    }
    return true;
}

bool rosie_fec_encode_block_parity(const uint8_t *blk_data,
                                   size_t         blk_bytes,
                                   uint32_t       chunk_size,
                                   uint32_t       k,
                                   uint32_t       parity_idx,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *blk_last_len_out) {
    if (!blk_data || blk_bytes == 0u || chunk_size == 0u || chunk_size > 65535u ||
        k < 2u || k > ROSIE_FEC_MAX_DATA || parity_idx >= ROSIE_FEC_MAX_PARITY ||
        !parity_out || !parity_len_out || !blk_last_len_out) {
        return false;
    }
    const uint8_t *ptrs[ROSIE_FEC_MAX_DATA];
    size_t         lens[ROSIE_FEC_MAX_DATA];
    size_t         max_len = 0u;
    size_t         last_len = 0u;
    for (uint32_t c = 0u; c < k; c++) {
        size_t off = (size_t)c * (size_t)chunk_size;
        if (off >= blk_bytes) return false;
        size_t rem = blk_bytes - off;
        size_t len = rem > (size_t)chunk_size ? (size_t)chunk_size : rem;
        ptrs[c] = blk_data + off;
        lens[c] = len;
        if (len > max_len) max_len = len;
        if (c + 1u == k) last_len = len;
    }
    if (max_len == 0u || !rosie_fec_encode_parity(ptrs, lens, k, parity_idx, parity_out, max_len)) {
        return false;
    }
    *parity_len_out   = (uint16_t)max_len;
    *blk_last_len_out = (uint16_t)last_len;
    return true;
}

bool rosie_fec_decode_missing(const uint8_t *const *shards,
                              const size_t         *shard_lens,
                              uint32_t              k,
                              uint32_t              m,
                              size_t                shard_len,
                              uint8_t             **recovered_out) {
    if (!shards || !shard_lens || !recovered_out || shard_len == 0u ||
        k < 2u || k > ROSIE_FEC_MAX_DATA || m < 1u || m > ROSIE_FEC_MAX_PARITY) {
        return false;
    }
    gf_ensure_init();

    bool need_any = false;
    for (uint32_t i = 0u; i < k; i++) {
        if (!shards[i]) {
            if (!recovered_out[i]) return false;
            need_any = true;
        }
    }
    if (!need_any) return true;

    /* Select the first `k` present shards (preferring data shards to keep A sparse). */
    uint32_t       sel_idx[ROSIE_FEC_MAX_DATA];
    const uint8_t *sel_ptr[ROSIE_FEC_MAX_DATA];
    size_t         sel_len[ROSIE_FEC_MAX_DATA];
    uint32_t       have = 0u;
    for (uint32_t i = 0u; i < k + m && have < k; i++) {
        if (shards[i] && shard_lens[i] <= shard_len) {
            sel_idx[have] = i;
            sel_ptr[have] = shards[i];
            sel_len[have] = shard_lens[i];
            have++;
        }
    }
    if (have < k) return false;

    /* Build augmented [A | I] matrix (k x 2k) and invert A via Gauss-Jordan over GF(2^8). */
    uint8_t aug[ROSIE_FEC_MAX_DATA][ROSIE_FEC_MAX_DATA * 2u];
    memset(aug, 0, sizeof(aug));
    for (uint32_t r = 0u; r < k; r++) {
        uint32_t idx = sel_idx[r];
        if (idx < k) {
            aug[r][idx] = 1u;
        } else {
            uint32_t pidx = idx - k;
            for (uint32_t c = 0u; c < k; c++) {
                aug[r][c] = gf_inv((uint8_t)(pidx ^ (32u + c)));
            }
        }
        aug[r][k + r] = 1u;
    }

    for (uint32_t col = 0u; col < k; col++) {
        uint32_t piv = col;
        while (piv < k && aug[piv][col] == 0u) piv++;
        if (piv == k) return false; /* Singular — impossible for valid Cauchy submatrix */
        if (piv != col) {
            for (uint32_t j = 0u; j < 2u * k; j++) {
                uint8_t tmp = aug[col][j];
                aug[col][j] = aug[piv][j];
                aug[piv][j] = tmp;
            }
        }
        uint8_t inv_p = gf_inv(aug[col][col]);
        if (inv_p != 1u) {
            const uint8_t *mt = g_gf_mul[inv_p];
            for (uint32_t j = 0u; j < 2u * k; j++) aug[col][j] = mt[aug[col][j]];
        }
        for (uint32_t r = 0u; r < k; r++) {
            if (r == col || aug[r][col] == 0u) continue;
            const uint8_t *mt = g_gf_mul[aug[r][col]];
            for (uint32_t j = 0u; j < 2u * k; j++) {
                aug[r][j] ^= mt[aug[col][j]];
            }
        }
    }

    /* Reconstruct only the missing data shards using rows of A^-1. */
    for (uint32_t d = 0u; d < k; d++) {
        if (shards[d]) continue;
        memset(recovered_out[d], 0, shard_len);
        for (uint32_t j = 0u; j < k; j++) {
            uint8_t coef = aug[d][k + j];
            if (coef != 0u) {
                gf_mul_add_slice(recovered_out[d], sel_ptr[j], sel_len[j], coef);
            }
        }
    }
    return true;
}
