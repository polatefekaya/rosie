/* Minimal No-Op Retina Backend (for headless/minimal modular builds). */
#include "core/rosie_cu_retina.h"

static RosieCuRetina *none_create(void) { return NULL; }
static void none_destroy(RosieCuRetina *r) { (void)r; }
static size_t none_list_windows(RosieCuRetina *r, RosieCuWindowInfo *out, size_t max_out) {
    (void)r; (void)out; (void)max_out; return 0u;
}
static bool none_bind(RosieCuRetina *r, uint64_t win_id) { (void)r; (void)win_id; return false; }
static bool none_acquire(RosieCuRetina *r, uint32_t timeout_ms, RosieCuFrameMeta *meta,
                         RosieCuTileHash *tiles, size_t max_tiles) {
    (void)r; (void)timeout_ms; (void)meta; (void)tiles; (void)max_tiles; return false;
}
static bool none_roi(RosieCuRetina *r, RosieCuRect rect, RosieCuRoiImage *out) {
    (void)r; (void)rect; (void)out; return false;
}

static const RosieCuRetinaBackend k_none_backend = {
    .name = "none",
    .create = none_create,
    .destroy = none_destroy,
    .list_windows = none_list_windows,
    .bind_target = none_bind,
    .acquire_tiles = none_acquire,
    .read_roi_rgba = none_roi,
};

const RosieCuRetinaBackend *rosie_cu_retina_backend(void) {
    return &k_none_backend;
}
