/* Pure C17 Tier-1 Screen-Content Tile Engine (Block 2a).
 *
 * Implements:
 *   1. Dual-Hash 32x32 Tile Grid (Exact FNV-1a + 64-bit Perceptual dHash)
 *   2. IEEE Screen Content Coding HashME / IntraBC O(1) spatial hash lookup
 *      for instant scroll, window drag, and teleport displacement estimation (dx, dy)
 *   3. 32-frame per-tile Temporal Cycle & Wave Classifier:
 *        STATIC | CYCLIC_ANIM | MEDIA_STREAM | TEXT_STREAM | SCROLL_SHIFT | SEMANTIC_EVENT
 *   4. Panoramic Virtual Canvas strip tracking cumulative scroll offsets
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_TILES_H
#define ROSIE_CORE_CU_TILES_H

#include "core/rosie_cu_retina.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_TILE_RING_LEN     32
#define ROSIE_TILE_PANO_SLOTS   128

typedef enum {
    ROSIE_TILE_STATIC = 0,         /* unchanged >= settle_ms */
    ROSIE_TILE_TRANSIENT = 1,      /* mutated recently, not yet settled or classified */
    ROSIE_TILE_CYCLIC_ANIM = 2,    /* repeating hash cycle in ring -> blinking cursor / spinner */
    ROSIE_TILE_MEDIA_STREAM = 3,   /* continuous non-repeating high-entropy changes -> video */
    ROSIE_TILE_TEXT_STREAM = 4,    /* append/line-shift burst -> terminal/log stream */
    ROSIE_TILE_SCROLL_SHIFT = 5,   /* matched via HashME/IBC global displacement (dx, dy) */
    ROSIE_TILE_SEMANTIC_EVENT = 6  /* previously static tile settled into a NEW static hash! */
} RosieTileClass;

typedef struct {
    uint64_t exact_ring[ROSIE_TILE_RING_LEN];
    uint64_t dhash_ring[ROSIE_TILE_RING_LEN];
    uint64_t time_ring_us[ROSIE_TILE_RING_LEN];
    uint32_t ring_head;
    uint32_t ring_count;

    uint64_t last_static_exact;
    uint64_t last_static_dhash;
    uint64_t last_change_us;
    uint64_t stream_start_us;
    uint32_t continuous_flips;
    uint32_t cycle_hits;
    uint32_t dominant_rgba;
    uint32_t edge_energy;
    uint32_t luma_mean;

    RosieTileClass cls;
    bool     has_settled_anchor;
    bool     dirty_this_frame;
} RosieTileCell;

/* Panoramic virtual canvas entry: remembers tile bands scrolled off-screen. */
typedef struct {
    int32_t  virt_ty;          /* virtual tile row (can be negative or >= grid_rows) */
    int32_t  tx;
    uint64_t exact_hash;
    uint64_t dhash;
    uint32_t dominant_rgba;
    uint64_t captured_us;
    bool     valid;
} RosiePanoTile;

/* Open-addressed HashME spatial lookup bucket (maps previous-frame tile hash -> tile coord). */
typedef struct {
    uint64_t key_hash;
    int16_t  tx;
    int16_t  ty;
    uint32_t stamp;            /* generation counter so clearing is O(1)! */
} RosieHashMeSlot;

typedef struct {
    int32_t  width;
    int32_t  height;
    int32_t  cols;
    int32_t  rows;
    int32_t  tile_size;
    uint64_t frame_count;

    RosieTileCell   *cells;       /* cols * rows */
    RosieHashMeSlot *hashme_tbl;  /* power-of-2 open-addressed HashME table */
    uint32_t         hashme_mask;
    uint32_t         hashme_stamp;

    /* Tunable thresholds */
    uint32_t settle_ms;           /* quiet time before TRANSIENT -> SEMANTIC_EVENT (default 280 ms) */
    uint32_t media_ms;            /* continuous non-cyclic time -> MEDIA_STREAM (default 1400 ms) */
    uint32_t dhash_near_bits;     /* perceptual Hamming tolerance (default 3 bits) */

    /* Last-frame global scroll / teleport detection (HashME consensus) */
    bool     scroll_detected;
    int32_t  scroll_dx_tiles;
    int32_t  scroll_dy_tiles;
    int32_t  scroll_dx_px;
    int32_t  scroll_dy_px;
    float    scroll_confidence;   /* fraction of dirty tiles voting for consensus shift */

    /* Cumulative Panoramic Virtual Canvas state */
    int32_t        pano_origin_tx;
    int32_t        pano_origin_ty;
    RosiePanoTile  pano_ring[ROSIE_TILE_PANO_SLOTS];
    uint32_t       pano_head;
    uint32_t       pano_count;

    /* Per-frame aggregate telemetry */
    uint32_t n_dirty;
    uint32_t n_static;
    uint32_t n_cyclic;
    uint32_t n_media;
    uint32_t n_text_stream;
    uint32_t n_scroll;
    uint32_t n_semantic;
    double   process_us;
} RosieCuTileEngine;

/* Portable 64-bit Hamming distance (0..64). */
uint32_t rosie_cu_hamming64(uint64_t a, uint64_t b);

/* Lifecycle. */
bool rosie_cu_tiles_init(RosieCuTileEngine *eng, int32_t width, int32_t height);
void rosie_cu_tiles_free(RosieCuTileEngine *eng);
void rosie_cu_tiles_reset(RosieCuTileEngine *eng);

/* Pure-C17 CPU tile hashing (matches `shaders/cu_tile_hash.comp` bit-for-bit on RGBA8).
 * Used for wl_shm fallback, software tests, and Tracking Gym benchmarks. */
void rosie_cu_tiles_hash_rgba(const uint8_t *rgba, int32_t width, int32_t height, int32_t stride,
                              const RosieCuRect *damage, uint32_t n_damage,
                              RosieCuTileHash *tiles_out, size_t max_tiles);

/* Ingest a new frame's GPU/CPU tile hashes: runs HashME scroll/teleport detection,
 * updates 32-frame temporal cycle/media/semantic classifiers, and maintains panoramic memory. */
void rosie_cu_tiles_update(RosieCuTileEngine *eng,
                           const RosieCuFrameMeta *meta,
                           const RosieCuTileHash *tiles,
                           size_t n_tiles);

/* Query helper: returns tile cell at (tx, ty) or NULL if out of bounds. */
const RosieTileCell *rosie_cu_tiles_get(const RosieCuTileEngine *eng, int32_t tx, int32_t ty);

/* Returns true if any non-muted SEMANTIC_EVENT fired on the latest frame. */
bool rosie_cu_tiles_has_semantic_event(const RosieCuTileEngine *eng);

/* Human-readable class name for debug HUD / logs. */
const char *rosie_tile_class_name(RosieTileClass cls);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_TILES_H */
