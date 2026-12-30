/* Pure C17 Zero-Copy Retina Contract & GPU/CPU Shared Tile Types (Block 1).
 *
 * ZERO GLib, ZERO GTK, ZERO Wayland, ZERO Win32 headers.
 * The `RosieCuTileHash` struct is std430-aligned (32 bytes) so our Vulkan Compute
 * shader (`shaders/cu_tile_hash.comp`) writes directly into a coherent readback
 * SSBO that pure-C17 `rosie_cu_tiles.c` consumes with zero marshaling overhead.
 */
#ifndef ROSIE_CORE_CU_RETINA_H
#define ROSIE_CORE_CU_RETINA_H

#include "core/rosie_video_enc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CU_TILE_SIZE       32
#define ROSIE_CU_MAX_DAMAGE_RECTS 64
#define ROSIE_CU_MAX_WINDOWS      64
#define ROSIE_CU_MAX_TRACKS       64

typedef struct {
    int32_t x;
    int32_t y;
    int32_t w;
    int32_t h;
} RosieCuRect;

typedef struct {
    uint64_t    win_id;
    char        app_id[96];
    char        title[192];
    RosieCuRect bounds;
    bool        focused;
    bool        visible;
} RosieCuWindowInfo;

/* 32-byte std430-aligned tile summary produced by GPU shader or CPU fallback.
 * Layout matches `struct TileHash` in `shaders/cu_tile_hash.comp` verbatim:
 *   offset  0: exact_hash (uint64 / uvec2)
 *   offset  8: dhash      (uint64 / uvec2)
 *   offset 16: edge_energy (uint32)
 *   offset 20: luma_mean   (uint32, 0..255)
 *   offset 24: dominant_rgba (uint32, packed R|G<<8|B<<16|flags<<24)
 *   offset 28: dirty_flag  (uint32, 1 if computed/changed on this pass)
 */
typedef struct {
    uint64_t exact_hash;
    uint64_t dhash;
    uint32_t edge_energy;
    uint32_t luma_mean;
    uint32_t dominant_rgba;
    uint32_t dirty_flag;
} RosieCuTileHash;

/* Static size check ensuring exact match with Vulkan std430 SSBO stride. */
#ifdef __cplusplus
static_assert(sizeof(RosieCuTileHash) == 32, "RosieCuTileHash must be 32 bytes for Vulkan std430");
#else
_Static_assert(sizeof(RosieCuTileHash) == 32, "RosieCuTileHash must be 32 bytes for Vulkan std430");
#endif

typedef struct {
    uint64_t    frame_seq;
    uint64_t    timestamp_us;
    uint64_t    win_id;       /* 0 = full output monitor, >0 = specific toplevel window */
    int32_t     width;
    int32_t     height;
    int32_t     grid_cols;
    int32_t     grid_rows;
    uint32_t    n_damage;
    RosieCuRect damage[ROSIE_CU_MAX_DAMAGE_RECTS];
    bool        has_hw_move;  /* true on DXGI GetFrameMoveRects */
    int32_t     hw_move_dx;
    int32_t     hw_move_dy;
    bool        zero_copy_gpu;
    double      gpu_hash_us;  /* shader + readback time in microseconds */
} RosieCuFrameMeta;

/* Tightly cropped RGBA8 pixel patch downloaded on-demand from GPU/SHM. */
typedef struct {
    uint8_t *rgba;            /* Caller owns; free via rosie_cu_roi_clear(). */
    int32_t  width;
    int32_t  height;
    int32_t  stride;          /* bytes per row (>= width * 4) */
    RosieCuRect source_rect;  /* rectangle in source window coordinates */
} RosieCuRoiImage;

static inline void rosie_cu_roi_clear(RosieCuRoiImage *img) {
    if (!img) return;
    if (img->rgba) {
        extern void free(void *);
        free(img->rgba);
        img->rgba = NULL;
    }
    img->width = 0;
    img->height = 0;
    img->stride = 0;
}

/* Platform-agnostic Zero-Copy Retina vtable.
 * Implemented by:
 *   - Linux   : src/cu/retina_wayland.c + src/cu/retina_vk.c (ext-image-copy-capture + DMA-BUF + Vulkan)
 *   - Windows : future src/cu/retina_dxgi.c (DXGI Desktop Duplication + WGC)
 */
typedef struct RosieCuRetina RosieCuRetina;

typedef struct {
    const char *name;

    RosieCuRetina *(*create)(void);
    void (*destroy)(RosieCuRetina *r);

    /* List capturable toplevel windows (zero polling). */
    size_t (*list_windows)(RosieCuRetina *r, RosieCuWindowInfo *out, size_t max_out);

    /* Bind capture stream to a specific toplevel (win_id > 0) or primary output (win_id == 0). */
    bool (*bind_target)(RosieCuRetina *r, uint64_t win_id);

    /* Acquire next damaged frame and populate `tiles_out` (size >= cols * rows).
     * Returns false on timeout (no compositor damage -> 0 CPU/GPU work!). */
    bool (*acquire_tiles)(RosieCuRetina *r, uint32_t timeout_ms,
                          RosieCuFrameMeta *meta_out,
                          RosieCuTileHash *tiles_out, size_t max_tiles);

    /* On-demand ROI pixel download (for Dirty-Tile Micro-OCR, DIS flow, Re-ID, or VLM crop). */
    bool (*read_roi_rgba)(RosieCuRetina *r, RosieCuRect rect, RosieCuRoiImage *out);

    /* Optional fast-path live video streaming capture (Slice 5A):
     * Skips Vulkan/CPU tile hashing, updates only compositor damage rects into internal cache,
     * and returns a borrowed RGBA pointer (valid until next acquire call).
     * Sets `*changed_out = false` on timeout (static desktop) while still returning cached pixels. */
    bool (*acquire_rgba_fast)(RosieCuRetina *r, uint32_t timeout_ms,
                              const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                              int32_t *stride_out, bool *changed_out);

    /* Optional zero-copy GPU DMA-BUF capture via `ext-image-copy-capture-v1` + `zwp_linux_dmabuf_v1`.
     * Zero XDG Portal popups, zero CPU copies; caller releases `*frame_out` via rosie_gpu_frame_release(). */
    bool (*acquire_gpu_frame)(RosieCuRetina *r, uint32_t timeout_ms,
                              RosieGpuFrame *frame_out,
                              int32_t *origin_x_out, int32_t *origin_y_out);

    /* Optional output selection & cursor painting controls for headless virtual display streaming. */
    void (*set_preferred_output)(RosieCuRetina *r, const char *output_name);
    void (*set_paint_cursors)(RosieCuRetina *r, bool paint);
} RosieCuRetinaBackend;

const RosieCuRetinaBackend *rosie_cu_retina_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_RETINA_H */
