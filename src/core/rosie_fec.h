/* Pure C17 Systematic Cauchy Reed-Solomon FEC over GF(2^8) (`src/core/rosie_fec.{h,c}`).
 *
 * ZERO external dependencies; portable across Linux, Windows, macOS, Android/iOS.
 * Recovers ANY `m` lost packets out of `k + m` (including consecutive Wi-Fi A-MPDU burst drops!)
 * in < 50 microseconds per block using a precomputed GF(2^8) multiplication table.
 */
#ifndef ROSIE_CORE_FEC_H
#define ROSIE_CORE_FEC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_FEC_MAX_DATA   32u /* Max data shards k per RS block */
#define ROSIE_FEC_MAX_PARITY 8u  /* Max parity shards m per RS block */

/* Return the deterministic Cauchy matrix entry C[parity_idx][data_idx] in GF(2^8). */
uint8_t rosie_fec_cauchy_coef(uint32_t parity_idx, uint32_t data_idx);

/* Compute a single RS parity shard `parity_idx` (0 <= parity_idx < ROSIE_FEC_MAX_PARITY)
 * over `k` data slices `data[0..k-1]` (each of length `data_lens[c] <= shard_len`, zero-padded).
 * Writes `shard_len` bytes to `parity_out`. */
bool rosie_fec_encode_parity(const uint8_t *const *data,
                             const size_t         *data_lens,
                             uint32_t              k,
                             uint32_t              parity_idx,
                             uint8_t              *parity_out,
                             size_t                shard_len);

/* Convenience encoder for a contiguous frame slice starting at `blk_data` with `blk_bytes` total
 * bytes segmented into `k` chunks of `chunk_size` bytes (`last_len_out` receives exact tail len). */
bool rosie_fec_encode_block_parity(const uint8_t *blk_data,
                                   size_t         blk_bytes,
                                   uint32_t       chunk_size,
                                   uint32_t       k,
                                   uint32_t       parity_idx,
                                   uint8_t       *parity_out,
                                   uint16_t      *parity_len_out,
                                   uint16_t      *blk_last_len_out);

/* Reconstruct missing data shards in-place!
 *   - `shards[0..k-1]`: data shards (non-NULL if present, NULL if missing)
 *   - `shards[k..k+m-1]`: parity shards (non-NULL if present, NULL if missing)
 *   - `shard_lens[0..k+m-1]`: length of each present shard (<= shard_len; short tail zero-padded)
 *   - `recovered_out[0..k-1]`: caller-supplied buffers of size `shard_len` for every index `d < k`
 *     where `shards[d] == NULL` (ignored for already-present shards).
 * Returns true iff at least `k` shards were present and all missing data shards were recovered. */
bool rosie_fec_decode_missing(const uint8_t *const *shards,
                              const size_t         *shard_lens,
                              uint32_t              k,
                              uint32_t              m,
                              size_t                shard_len,
                              uint8_t             **recovered_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_FEC_H */
