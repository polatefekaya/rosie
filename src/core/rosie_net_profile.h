/* Pure C17 Data-Driven Open/Closed Streaming Network Profile Table (`src/core/rosie_net_profile.{h,c}`).
 *
 * ZERO OS dependencies. Adding or tuning a network profile (LAN, Remote Wi-Fi, Cellular/Hotspot,
 * Satellite, etc.) requires ONLY adding one designated-initializer entry in `k_net_profiles[]`
 * and recompiling — zero `if/else` branching in UDP pacing, RS-FEC, or video encoder code!
 */
#ifndef ROSIE_CORE_NET_PROFILE_H
#define ROSIE_CORE_NET_PROFILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_NET_PROF_LAN         = 0, /* Home Wi-Fi / Ethernet: ARQ ON, 120..180 Mbps burst, sub-15 ms */
    ROSIE_NET_PROF_REMOTE_WIFI = 1, /* External Wi-Fi / Tailscale: RS-FEC, smooth ISP upload pacing */
    ROSIE_NET_PROF_CELLULAR    = 2, /* 4G/5G Hotspot / CGNAT / DERP: compact IDRs, zero bufferbloat */
    ROSIE_NET_PROF_COUNT       = 3
} RosieNetProfileId;

typedef struct {
    RosieNetProfileId id;
    const char       *name;              /* Stable identifier ("lan", "remote_wifi", "cellular") */
    uint32_t          chunk_bytes;       /* UDP fragment payload MTU (1360 LAN / 1160 WAN) */
    uint64_t          min_wire_bps;      /* Floor pacing rate (bps) */
    uint64_t          max_wire_bps;      /* Ceiling pacing rate (bps) */
    uint32_t          pacing_mult_pct;   /* Wire rate = target_kbps * pacing_mult_pct / 100 (clamped) */
    uint64_t          idr_max_spread_ns; /* Max micro-batch pacing window for IDR keyframes */
    uint64_t          p_max_spread_ns;   /* Max micro-batch pacing window for P-frames */
    uint32_t          base_extra_fec;    /* Baseline extra RS-FEC parity shards (0..2) */
    bool              enable_arq;        /* Enable sub-frame NACK/ARQ (true on low-RTT LAN) */
    uint32_t          grace_ms;          /* Recommended client reassembly out-of-order grace window */
    int64_t           vbv_min_bits;      /* Minimum encoder HRD VBV buffer (bits) */
    int64_t           vbv_max_bits;      /* Hard single-frame encoder HRD VBV cap (bits) */
    int64_t           max_frame_floor_b; /* Floor for encoder max_frame_size (bytes) */
    int64_t           max_frame_ceil_b;  /* Hard ceiling for encoder max_frame_size (bytes) */
} RosieNetProfileSpec;

/* Look up profile spec by wire ID (unknown/out-of-range IDs safely return ROSIE_NET_PROF_LAN). */
const RosieNetProfileSpec *rosie_net_profile_get(uint8_t id);

/* Look up profile spec by name ("lan", "remote_wifi", "cellular"; NULL/unknown -> LAN). */
const RosieNetProfileSpec *rosie_net_profile_by_name(const char *name);

/* Total number of registered profiles in the static table. */
size_t rosie_net_profile_count(void);

/* Compute smooth wire pacing rate (bps) from profile table & current target_kbps. */
uint64_t rosie_net_profile_wire_bps(const RosieNetProfileSpec *p, uint32_t target_kbps);

/* Compute encoder HRD VBV buffer (bits) & max_frame_size (bytes) strictly from profile table. */
void rosie_net_profile_vbv_bounds(const RosieNetProfileSpec *p,
                                  int32_t                    bitrate_kbps,
                                  int32_t                    fps,
                                  int64_t                   *vbv_bits_out,
                                  int64_t                   *max_frame_b_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_NET_PROFILE_H */
