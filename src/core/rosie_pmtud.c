/* Pure C17 Dynamic Path MTU Discovery (PMTUD) State Machine implementation. */
#include "core/rosie_pmtud.h"

#include <string.h>

static const uint32_t k_pmtud_ladder[ROSIE_PMTUD_STEP_COUNT] = {
    1160u, /* 1232 B wire — Tailscale / WireGuard / IPv6 1280 MTU safe floor */
    1280u, /* 1352 B wire — Encapsulated VPN / GRE / mobile CGNAT safe */
    1360u, /* 1432 B wire — Turkish PPPoE 1492 MTU safe */
    1400u, /* 1472 B wire — Full 1500 MTU Ethernet / Wi-Fi / USB-NCM ceiling */
};

const uint32_t *rosie_pmtud_ladder(size_t *count_out) {
    if (count_out) *count_out = ROSIE_PMTUD_STEP_COUNT;
    return k_pmtud_ladder;
}

void rosie_pmtud_init(RosiePmtud *pm, uint8_t path_tier) {
    if (!pm) return;
    memset(pm, 0, sizeof(*pm));
    pm->best_chunk     = k_pmtud_ladder[0]; /* Always start at 1160 B safe floor (zero black-hole!) */
    pm->probe_step_idx = 1u;                /* First upward probe tests 1280 B */
    pm->path_tier      = path_tier;
    pm->converged      = false;
}

void rosie_pmtud_on_path_change(RosiePmtud *pm, uint8_t new_path_tier) {
    if (!pm) return;
    if (pm->path_tier == new_path_tier && !pm->converged) return;
    uint32_t next_tok = pm->inflight_token + 1u;
    rosie_pmtud_init(pm, new_path_tier);
    pm->inflight_token = next_tok;
}

bool rosie_pmtud_next_probe(RosiePmtud *pm,
                            int64_t     now_us,
                            uint32_t   *chunk_bytes_out,
                            uint32_t   *token_out) {
    if (!pm || !chunk_bytes_out || !token_out) return false;
    *chunk_bytes_out = 0u;
    *token_out       = 0u;

    if (pm->converged) {
        /* If already at max ceiling (1400 B), zero probes forever! */
        if (pm->best_chunk >= k_pmtud_ladder[ROSIE_PMTUD_STEP_COUNT - 1u]) return false;
        /* Otherwise re-test one rung higher after 30 s in case network route improved */
        if (pm->converged_us > 0LL && now_us >= pm->converged_us &&
            (now_us - pm->converged_us) >= ROSIE_PMTUD_REPROBE_US) {
            pm->converged        = false;
            pm->attempts_on_step = 0u;
            pm->inflight_chunk   = 0u;
        } else {
            return false;
        }
    }

    if (pm->probe_step_idx >= ROSIE_PMTUD_STEP_COUNT) {
        pm->converged    = true;
        pm->converged_us = now_us;
        return false;
    }

    /* If an attempt is currently in flight, wait `ROSIE_PMTUD_RETRY_US` before timing out */
    if (pm->inflight_chunk != 0u) {
        if (now_us >= pm->last_probe_us && (now_us - pm->last_probe_us) < ROSIE_PMTUD_RETRY_US) {
            return false;
        }
        /* Current attempt timed out */
        if (pm->attempts_on_step >= ROSIE_PMTUD_MAX_ATTEMPTS) {
            /* Ceiling found at previous verified `best_chunk`! Lock and stop probing. */
            pm->inflight_chunk = 0u;
            pm->converged      = true;
            pm->converged_us   = now_us;
            return false;
        }
    }

    uint32_t cand = k_pmtud_ladder[pm->probe_step_idx];
    pm->inflight_token++;
    if (pm->inflight_token == 0u) pm->inflight_token = 1u;
    pm->inflight_chunk = cand;
    pm->attempts_on_step++;
    pm->last_probe_us  = now_us;

    *chunk_bytes_out = cand;
    *token_out       = pm->inflight_token;
    return true;
}

bool rosie_pmtud_on_ack(RosiePmtud *pm,
                        uint32_t    token,
                        uint32_t    acked_chunk_bytes,
                        int64_t     now_us) {
    if (!pm || token == 0u || pm->inflight_chunk == 0u) return false;
    if (token != pm->inflight_token) return false;
    if (acked_chunk_bytes != pm->inflight_chunk) return false;
    if (acked_chunk_bytes < ROSIE_PMTUD_MIN_CHUNK || acked_chunk_bytes > ROSIE_PMTUD_MAX_CHUNK) {
        return false;
    }

    bool improved = (acked_chunk_bytes > pm->best_chunk);
    if (improved) pm->best_chunk = acked_chunk_bytes;
    pm->inflight_chunk   = 0u;
    pm->attempts_on_step = 0u;
    pm->probe_step_idx++;
    if (pm->probe_step_idx >= ROSIE_PMTUD_STEP_COUNT) {
        pm->converged    = true;
        pm->converged_us = now_us;
    }
    return improved;
}

uint32_t rosie_pmtud_effective_chunk(const RosiePmtud *pm, uint32_t profile_cap) {
    uint32_t best = pm ? pm->best_chunk : ROSIE_PMTUD_MIN_CHUNK;
    if (best < ROSIE_PMTUD_MIN_CHUNK) best = ROSIE_PMTUD_MIN_CHUNK;
    if (best > ROSIE_PMTUD_MAX_CHUNK) best = ROSIE_PMTUD_MAX_CHUNK;
    if (profile_cap >= ROSIE_PMTUD_MIN_CHUNK && profile_cap < best) {
        best = profile_cap;
    }
    return best;
}
