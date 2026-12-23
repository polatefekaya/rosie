/* Pure C17 Tiers 2-4 Moving-Object Tracker & Chronotope EODA Retargeter (Block 2b & 6a).
 *
 * Implements:
 *   - AEMOT (arXiv:2505.08126): Surface of Active Events dirty-tile blob clustering
 *   - DIS Optical Flow (arXiv:1603.03590): inverse-compositional patch alignment inside ROIs
 *   - OC-SORT (arXiv:2203.14360) + ByteTrack (arXiv:2110.06864):
 *       Constant-velocity Kalman filter + Observation-Centric Momentum (OCM) +
 *       Virtual Trajectory Recovery across occlusions + Tier-3 Re-ID handoff
 *   - Chronotope EODA (arXiv:2611.31522):
 *       Live pending-action retargeting (KEEP / UPDATE / REDECIDE)
 *   - Compact `RosieCuDebugFrame` telemetry snapshot for `Ctrl+Shift+D` CU Radar overlay.
 */
#ifndef ROSIE_CORE_CU_TRACKER_H
#define ROSIE_CORE_CU_TRACKER_H

#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_reid.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CU_MAX_BLOBS        64
#define ROSIE_CU_DEBUG_MAX_TILES  4096

typedef enum {
    ROSIE_TRACK_TENTATIVE = 0,
    ROSIE_TRACK_ACTIVE = 1,
    ROSIE_TRACK_OCCLUDED = 2,
    ROSIE_TRACK_LOST = 3
} RosieTrackState;

typedef enum {
    ROSIE_TIER_HASHME = 1,   /* Tier 1: O(1) exact/dHash block displacement */
    ROSIE_TIER_OCSORT = 2,   /* Tier 2: AEMOT blob + DIS flow + OC-SORT Kalman */
    ROSIE_TIER_REID   = 3    /* Tier 3: Heavy occlusion BRIEF/Edge or ONNX Re-ID */
} RosieTrackTier;

typedef struct {
    RosieCuRect rect;
    uint32_t    n_tiles;
    float       mean_energy;
    uint64_t    anchor_dhash;
    float       score;        /* detection confidence (ByteTrack high vs low tier) */
} RosieCuEventBlob;

typedef struct {
    uint32_t        track_id;
    RosieTrackState state;
    RosieTrackTier  tier;

    /* OC-SORT Kalman state: center (cx, cy), size (w, h), velocity (vx, vy) in px/s */
    float cx, cy;
    float w, h;
    float vx, vy;
    float cov_pos;
    float cov_vel;

    /* Observation-Centric anchors (OC-SORT OCM + Virtual Trajectory Recovery) */
    float    last_obs_cx, last_obs_cy;
    float    prev_obs_cx, prev_obs_cy;
    uint64_t last_obs_us;
    uint64_t prev_obs_us;
    uint64_t last_update_us;
    uint32_t hits;
    uint32_t age_frames;
    uint32_t missed_frames;
    float    confidence;
    bool     pinned;          /* true for user/agent-selected watch targets */

    /* Appearance signature for Tier-3 heavy occlusion recovery */
    uint64_t         center_dhash;
    RosieCuPatchDesc appearance;
} RosieCuTrack;

/* Chronotope EODA (Four Clocks) pending-action descriptor & retarget result. */
typedef enum {
    ROSIE_RETARGET_KEEP = 0,     /* static & intact: click original (orig_x, orig_y) */
    ROSIE_RETARGET_UPDATE = 1,   /* moving smoothly: click retargeted (out_x, out_y) */
    ROSIE_RETARGET_REDECIDE = 2  /* vanished/occluded/changed: abort & re-observe */
} RosieRetargetDecision;

typedef struct {
    uint32_t track_id;      /* 0 if untracked static coordinate */
    uint64_t t_obs_us;      /* clock 2: observation timestamp */
    float    orig_x;        /* planned click coordinate at t_obs */
    float    orig_y;
    float    rel_offset_x;  /* offset relative to tracked object center at t_obs */
    float    rel_offset_y;
    uint64_t orig_dhash;    /* tile perceptual hash at (orig_x, orig_y) at t_obs */
    RosieCuPatchDesc patch; /* optional appearance patch for verification */
} RosieCuPendingAction;

typedef struct {
    RosieRetargetDecision decision;
    float    out_x;
    float    out_y;
    float    shift_px;
    float    lead_ms;
    float    confidence;
    const char *reason;
} RosieCuRetargetResult;

/* Compact debug snapshot passed lock-free to the 144 Hz `Ctrl+Shift+D` CU Radar HUD. */
typedef struct {
    uint64_t frame_seq;
    int32_t  width, height;
    int32_t  cols, rows;
    int32_t  tile_size;
    uint8_t  tile_classes[ROSIE_CU_DEBUG_MAX_TILES]; /* RosieTileClass per tile */
    uint32_t n_tracks;
    RosieCuTrack tracks[ROSIE_CU_MAX_TRACKS];
    bool     scroll_detected;
    int32_t  scroll_dx_px, scroll_dy_px;
    uint32_t n_dirty, n_cyclic, n_media, n_semantic;
    double   gpu_us, tiles_us, track_us;
    bool     has_retarget;
    float    retarget_orig_x, retarget_orig_y;
    float    retarget_new_x, retarget_new_y;
    RosieRetargetDecision retarget_decision;
} RosieCuDebugFrame;

typedef struct {
    RosieCuTrack tracks[ROSIE_CU_MAX_TRACKS];
    uint32_t     n_tracks;
    uint32_t     next_track_id;
    uint64_t     last_step_us;

    /* Tunables */
    uint32_t     max_missed_frames;  /* keep occluded tracks alive for Tier-3 Re-ID (default 90 = 3s @ 30Hz) */
    float        high_iou_thresh;    /* ByteTrack stage-1 IoU threshold (default 0.25) */
    float        low_iou_thresh;     /* ByteTrack stage-2 IoU threshold (default 0.10) */
    float        reid_thresh;        /* Tier-3 appearance recovery threshold (default 0.68) */

    double       last_step_duration_us;
} RosieCuTracker;

/* Lifecycle. */
void rosie_cu_tracker_init(RosieCuTracker *trk);
void rosie_cu_tracker_reset(RosieCuTracker *trk);

/* Pure-C17 DIS-inspired inverse-compositional optical flow inside an ROI.
 * Computes displacement (dx, dy) of `roi` from `prev_rgba` -> `curr_rgba`. */
bool rosie_cu_dis_flow_roi(const uint8_t *prev_rgba, const uint8_t *curr_rgba,
                           int32_t width, int32_t height, int32_t stride,
                           RosieCuRect roi, float *dx_out, float *dy_out, float *conf_out);

/* Pin a specific visual target (e.g. chosen by user/agent) so it receives priority
 * OC-SORT tracking, DIS flow refinement, and Tier-3 heavy occlusion Re-ID. */
uint32_t rosie_cu_tracker_pin_target(RosieCuTracker *trk, RosieCuRect bbox,
                                     const uint8_t *rgba, int32_t width, int32_t height,
                                     int32_t stride, uint64_t now_us, uint64_t center_dhash);

/* Step the 4-tier tracker on the latest tile engine state.
 * `prev_rgba` / `curr_rgba` are optional (NULL = pure tile-grid AEMOT + OC-SORT mode;
 * non-NULL enables DIS subpixel flow + Tier-3 heavy occlusion BRIEF/ONNX Re-ID!). */
void rosie_cu_tracker_step(RosieCuTracker *trk,
                           const RosieCuTileEngine *tiles,
                           const uint8_t *prev_rgba,
                           const uint8_t *curr_rgba,
                           int32_t stride,
                           uint64_t now_us);

/* Look up a live track by ID. */
const RosieCuTrack *rosie_cu_tracker_find(const RosieCuTracker *trk, uint32_t track_id);

/* Chronotope EODA live pending-action retargeter (KEEP / UPDATE / REDECIDE). */
RosieCuRetargetResult rosie_cu_retarget_action(const RosieCuTracker *trk,
                                               const RosieCuTileEngine *tiles,
                                               const RosieCuPendingAction *pending,
                                               uint64_t t_act_us,
                                               float inject_lead_ms);

/* Fill a lock-free-copyable telemetry snapshot for the `Ctrl+Shift+D` CU Radar HUD. */
void rosie_cu_debug_snapshot(const RosieCuTileEngine *tiles,
                             const RosieCuTracker *trk,
                             const RosieCuFrameMeta *meta,
                             const RosieCuPendingAction *pending,
                             const RosieCuRetargetResult *retarget,
                             RosieCuDebugFrame *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_TRACKER_H */
