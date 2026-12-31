/* Pure C17 Dynamic Path MTU Discovery (PMTUD) State Machine (`src/core/rosie_pmtud.{h,c}`).
 *
 * ZERO OS / socket headers — compiles identically across Linux, Windows, macOS, and ASan/UBSan tests.
 * Probes padded DF-bit UDP video chunk rungs `[1160, 1280, 1360, 1400]` bytes (wire sizes
 * `1232, 1352, 1432, 1472` bytes including 16B AEAD hdr + 16B GCM tag + 40B RS hdr) so:
 *   - 1500-MTU Ethernet / Wi-Fi / USB-NCM locks at 1400 B (minimal syscalls & GCM ops)
 *   - 1492-MTU Turkish PPPoE / DSL locks at 1360 B (ZERO IP fragmentation!)
 *   - 1280-MTU Tailscale / WireGuard / IPv6 locks at 1160 B (ZERO silent black-hole drops!)
 *   - Automatically re-probes on transport path switch (`TS-UDP <-> LAN-UDP <-> USB-UDP`).
 */
#ifndef ROSIE_CORE_PMTUD_H
#define ROSIE_CORE_PMTUD_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_PMTUD_MIN_CHUNK      1160u
#define ROSIE_PMTUD_MAX_CHUNK      1400u
#define ROSIE_PMTUD_STEP_COUNT     4u
#define ROSIE_PMTUD_RETRY_US       350000LL /* 350 ms probe timeout per attempt */
#define ROSIE_PMTUD_MAX_ATTEMPTS   2u       /* 2 attempts per rung before declaring ceiling */
#define ROSIE_PMTUD_REPROBE_US     30000000LL /* Periodic 30 s upward probe if path upgraded */

typedef struct {
    uint32_t best_chunk;         /* Highest ACK-verified safe video chunk size (1160..1400) */
    uint32_t probe_step_idx;     /* Next rung index in [0..ROSIE_PMTUD_STEP_COUNT-1] */
    uint32_t attempts_on_step;   /* Attempts sent for current rung */
    uint32_t inflight_token;     /* Monotonic probe correlation token */
    uint32_t inflight_chunk;     /* Chunk size of active probe (0 if none) */
    int64_t  last_probe_us;      /* Timestamp of last sent probe */
    int64_t  converged_us;       /* Timestamp when convergence completed */
    bool     converged;          /* True when ceiling found (stops probing -> 0% idle overhead) */
    uint8_t  path_tier;          /* Last known RosieUdpPathTier */
} RosiePmtud;

/* Return static ascending ladder `{1160, 1280, 1360, 1400}` of probed video chunk sizes. */
const uint32_t *rosie_pmtud_ladder(size_t *count_out);

/* Initialize PMTUD conservatively at `ROSIE_PMTUD_MIN_CHUNK` (1160 B) and arm upward probing. */
void rosie_pmtud_init(RosiePmtud *pm, uint8_t path_tier);

/* Reset & re-probe immediately when active transport tier changes (e.g., TS-UDP -> LAN/USB). */
void rosie_pmtud_on_path_change(RosiePmtud *pm, uint8_t new_path_tier);

/* Ask whether a padded MTU probe should be transmitted now.
 * If true, fills `*chunk_bytes_out` (1160..1400) and `*token_out`. */
bool rosie_pmtud_next_probe(RosiePmtud *pm,
                            int64_t     now_us,
                            uint32_t   *chunk_bytes_out,
                            uint32_t   *token_out);

/* Process a matching MTU probe echo ACK from peer. Returns true if `best_chunk` increased. */
bool rosie_pmtud_on_ack(RosiePmtud *pm,
                        uint32_t    token,
                        uint32_t    acked_chunk_bytes,
                        int64_t     now_us);

/* Check effective safe video chunk size, bounded by `profile_cap` and `[1160, 1400]`. */
uint32_t rosie_pmtud_effective_chunk(const RosiePmtud *pm, uint32_t profile_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_PMTUD_H */
