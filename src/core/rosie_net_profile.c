/* Pure C17 Data-Driven Open/Closed Streaming Network Profile Table implementation.
 *
 * To add or tune a streaming network profile, edit ONLY `k_net_profiles[]` below and recompile.
 */
#include "core/rosie_net_profile.h"
#include "core/rosie_base.h"

#include <string.h>

static const RosieNetProfileSpec k_net_profiles[ROSIE_NET_PROF_COUNT] = {
    [ROSIE_NET_PROF_LAN] = {
        .id                = ROSIE_NET_PROF_LAN,
        .name              = "lan",
        .chunk_bytes       = 1360u,
        .min_wire_bps      = 120000000ULL, /* 120 Mbps baseline LAN micro-batch pacing */
        .max_wire_bps      = 180000000ULL, /* 180 Mbps when target >= 150 Mbps */
        .pacing_mult_pct   = 120u,
        .idr_max_spread_ns = 11000000ULL,  /* 11.0 ms max IDR spread */
        .p_max_spread_ns   = 4200000ULL,   /*  4.2 ms max P-frame spread */
        .base_extra_fec    = 0u,
        .enable_arq        = true,
        .grace_ms          = 24u,
        .vbv_min_bits      = 300000LL,     /*  37.5 KB */
        .vbv_max_bits      = 1600000LL,    /* 200.0 KB hard single-frame cap */
        .max_frame_floor_b = 96000LL,      /*  96 KB */
        .max_frame_ceil_b  = 180000LL,     /* 180 KB */
    },
    [ROSIE_NET_PROF_REMOTE_WIFI] = {
        .id                = ROSIE_NET_PROF_REMOTE_WIFI,
        .name              = "remote_wifi",
        .chunk_bytes       = 1160u,        /* Tailscale / WireGuard 1280-MTU safe */
        .min_wire_bps      = 8000000ULL,   /*  8 Mbps floor */
        .max_wire_bps      = 45000000ULL,  /* 45 Mbps cap (protects home ISP upload queue!) */
        .pacing_mult_pct   = 135u,         /* Smooth 1.35x target pacing -> zero ISP bufferbloat */
        .idr_max_spread_ns = 22000000ULL,  /* 22.0 ms smooth IDR spread */
        .p_max_spread_ns   = 8000000ULL,   /*  8.0 ms P-frame spread */
        .base_extra_fec    = 1u,           /* +1 RS-FEC shard per block for WAN jitter immunity */
        .enable_arq        = false,        /* RTT >= 25ms -> skip late ARQ, use 0ms RS-FEC! */
        .grace_ms          = 45u,
        .vbv_min_bits      = 160000LL,     /*  20 KB */
        .vbv_max_bits      = 900000LL,     /* 112 KB */
        .max_frame_floor_b = 48000LL,      /*  48 KB */
        .max_frame_ceil_b  = 110000LL,     /* 110 KB */
    },
    [ROSIE_NET_PROF_CELLULAR] = {
        .id                = ROSIE_NET_PROF_CELLULAR,
        .name              = "cellular",
        .chunk_bytes       = 1160u,        /* Tailscale / CGNAT / cellular MTU safe */
        .min_wire_bps      = 2000000ULL,   /*  2 Mbps floor */
        .max_wire_bps      = 18000000ULL,  /* 18 Mbps ceiling (never overflows carrier buffers!) */
        .pacing_mult_pct   = 125u,         /* Gentle 1.25x target pacing */
        .idr_max_spread_ns = 34000000ULL,  /* 34.0 ms gentle IDR spread */
        .p_max_spread_ns   = 12000000ULL,  /* 12.0 ms P-frame spread */
        .base_extra_fec    = 2u,           /* +2 RS-FEC shards (up to 6 consecutive burst drops!) */
        .enable_arq        = false,        /* Cellular RTT 70-180ms -> never waste uplink on late ARQ */
        .grace_ms          = 70u,          /* Absorbs 4G/5G HARQ clumps cleanly */
        .vbv_min_bits      = 100000LL,     /*  12.5 KB */
        .vbv_max_bits      = 500000LL,     /*  62.5 KB compact cellular IDRs */
        .max_frame_floor_b = 24000LL,      /*  24 KB -> crosses 3 Mbps cell link in ~60 ms! */
        .max_frame_ceil_b  = 64000LL,      /*  64 KB hard cellular IDR cap */
    },
};

const RosieNetProfileSpec *rosie_net_profile_get(uint8_t id) {
    if (id < (uint8_t)ROSIE_NET_PROF_COUNT) {
        return &k_net_profiles[id];
    }
    return &k_net_profiles[ROSIE_NET_PROF_LAN];
}

const RosieNetProfileSpec *rosie_net_profile_by_name(const char *name) {
    if (!name || !*name) return &k_net_profiles[ROSIE_NET_PROF_LAN];
    for (size_t i = 0u; i < (size_t)ROSIE_NET_PROF_COUNT; i++) {
        if (rosie_str_ieq(name, k_net_profiles[i].name)) {
            return &k_net_profiles[i];
        }
    }
    return &k_net_profiles[ROSIE_NET_PROF_LAN];
}

size_t rosie_net_profile_count(void) {
    return (size_t)ROSIE_NET_PROF_COUNT;
}

uint64_t rosie_net_profile_wire_bps(const RosieNetProfileSpec *p, uint32_t target_kbps) {
    if (!p) p = &k_net_profiles[ROSIE_NET_PROF_LAN];
    uint64_t br = (uint64_t)(target_kbps > 0u ? target_kbps : 4000u) * 1000ULL;
    uint64_t paced = (br * (uint64_t)p->pacing_mult_pct) / 100ULL;
    if (paced < p->min_wire_bps) paced = p->min_wire_bps;
    if (paced > p->max_wire_bps) paced = p->max_wire_bps;
    return paced;
}

void rosie_net_profile_vbv_bounds(const RosieNetProfileSpec *p,
                                  int32_t                    bitrate_kbps,
                                  int32_t                    fps,
                                  int64_t                   *vbv_bits_out,
                                  int64_t                   *max_frame_b_out) {
    if (!p) p = &k_net_profiles[ROSIE_NET_PROF_LAN];
    int64_t br_bps     = (int64_t)(bitrate_kbps > 500 ? bitrate_kbps : 500) * 1000LL;
    int64_t frame_bits = br_bps / (int64_t)(fps > 0 ? fps : 60);
    int64_t vbv_bits   = (frame_bits * 3LL) / 2LL;
    if (vbv_bits < p->vbv_min_bits) vbv_bits = p->vbv_min_bits;
    if (vbv_bits > p->vbv_max_bits) vbv_bits = p->vbv_max_bits;

    int64_t max_frame_b = (frame_bits / 8LL) * 3LL;
    if (max_frame_b < p->max_frame_floor_b) max_frame_b = p->max_frame_floor_b;
    if (max_frame_b > p->max_frame_ceil_b)  max_frame_b = p->max_frame_ceil_b;

    if (vbv_bits_out)    *vbv_bits_out    = vbv_bits;
    if (max_frame_b_out) *max_frame_b_out = max_frame_b;
}
