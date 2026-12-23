/* Native Linux Live-OS Host Adapter for `RosieCuToolbelt` (`src/core/rosie_cu_tools.h`).
 *
 * Connects Rosie's pure-C17 10-tool engine directly to live Linux subsystems:
 *   - Capture : Wayland Zero-Copy Retina (`retina_wayland.c` + Vulkan)
 *   - Pointer : Wayland/Hyprland pointer & scroll (`input_wayland.c`)
 *   - OCR     : Dirty-Tile Micro-OCR (`ocr_onnx.c`)
 *   - A11y    : Scoped AT-SPI2 Accessibility (`a11y_atspi.c`)
 */
#include "core/rosie_cu_tools.h"
#include "core/rosie_base.h"

#include <stdlib.h>
#include <string.h>

extern const RosieCuRetinaBackend *rosie_cu_retina_backend(void);
extern const RosieCuA11yBackend   *rosie_cu_a11y_backend(void);
extern const RosieCuOcrBackend    *rosie_cu_ocr_backend(void);
extern const RosieCuInputBackend  *rosie_cu_input_backend(void);

typedef struct {
    const RosieCuRetinaBackend *retina_be;
    RosieCuRetina              *retina;
    const RosieCuOcrBackend    *ocr_be;
    RosieCuOcr                 *ocr;
    const RosieCuA11yBackend   *a11y_be;
    const RosieCuInputBackend  *input_be;
    RosieCuRoiImage             last_frame;
    int32_t                     win_w;
    int32_t                     win_h;
} RosieLinuxToolCtx;

static bool lx_capture_frame(void *ctx, const uint8_t **rgba_out, int32_t *w_out, int32_t *h_out,
                             int32_t *stride_out, uint64_t *ts_us_out) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc || !lc->retina_be || !lc->retina) return false;

    RosieCuFrameMeta meta;
    memset(&meta, 0, sizeof(meta));
    RosieCuTileHash dummy[4096];
    (void)lc->retina_be->acquire_tiles(lc->retina, 60u, &meta, dummy, 4096u);
    int32_t w = meta.width > 0 ? meta.width : (lc->win_w > 0 ? lc->win_w : 1920);
    int32_t h = meta.height > 0 ? meta.height : (lc->win_h > 0 ? lc->win_h : 1080);
    lc->win_w = w; lc->win_h = h;

    rosie_cu_roi_clear(&lc->last_frame);
    RosieCuRect full = { 0, 0, w, h };
    if (!lc->retina_be->read_roi_rgba(lc->retina, full, &lc->last_frame) || !lc->last_frame.rgba) {
        return false;
    }
    *rgba_out   = lc->last_frame.rgba;
    *w_out      = lc->last_frame.width;
    *h_out      = lc->last_frame.height;
    *stride_out = lc->last_frame.stride;
    *ts_us_out  = meta.timestamp_us ? meta.timestamp_us : (uint64_t)rosie_time_monotonic_us();
    return true;
}

static bool lx_move_pointer(void *ctx, int32_t x, int32_t y) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc || !lc->input_be || !lc->input_be->click) return false;
    /* Button 0 in input_wayland.c performs a pure cursor move (hover, no click!) */
    return lc->input_be->click(x, y, 0, false);
}

static bool lx_scroll_wheel(void *ctx, int32_t x, int32_t y, int32_t dy) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc || !lc->input_be || !lc->input_be->scroll) return false;
    return lc->input_be->scroll(x, y, 0, dy);
}

static uint32_t lx_ocr_roi(void *ctx, const uint8_t *rgba, int32_t fw, int32_t fh, int32_t stride,
                           RosieCuRect roi, RosieSceneGraph *scene_io) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc || !lc->ocr_be || !lc->ocr_be->extract_roi || !lc->ocr) return 0u;
    return lc->ocr_be->extract_roi(lc->ocr, rgba, fw, fh, stride, roi, scene_io);
}

static bool lx_a11y_roi(void *ctx, RosieCuRect roi, RosieSceneGraph *scene_io) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc || !lc->a11y_be || !lc->a11y_be->snapshot_focused || !scene_io) return false;
    if (!lc->a11y_be->snapshot_focused(scene_io, 64u)) return false;
    if (roi.w <= 0 || roi.h <= 0) return true;

    /* Filter to nodes intersecting requested ROI so prompt stays compact */
    uint32_t kept = 0u;
    for (uint32_t i = 0; i < scene_io->n_nodes; i++) {
        const RosieCuRect *r = &scene_io->nodes[i].rect;
        bool overlap = (r->x + r->w > roi.x && r->x < roi.x + roi.w &&
                        r->y + r->h > roi.y && r->y < roi.y + roi.h);
        if (overlap) {
            if (kept != i) scene_io->nodes[kept] = scene_io->nodes[i];
            kept++;
        }
    }
    scene_io->n_nodes = kept;
    return true;
}

static void lx_sleep_ms(void *ctx, uint32_t ms) {
    (void)ctx;
    rosie_sleep_ms((int)ms);
}

static const RosieCuToolHost k_linux_tool_host = {
    .name          = "linux-wayland-vulkan-atspi",
    .capture_frame = lx_capture_frame,
    .move_pointer  = lx_move_pointer,
    .scroll_wheel  = lx_scroll_wheel,
    .ocr_roi       = lx_ocr_roi,
    .a11y_roi      = lx_a11y_roi,
    .sleep_ms      = lx_sleep_ms,
};

const RosieCuToolHost *rosie_cu_linux_tool_host(void) {
    return &k_linux_tool_host;
}

void *rosie_cu_linux_tool_ctx_create(const char *ocr_model_dir) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)calloc(1u, sizeof(*lc));
    if (!lc) return NULL;
    lc->retina_be = rosie_cu_retina_backend();
    lc->a11y_be   = rosie_cu_a11y_backend();
    lc->ocr_be    = rosie_cu_ocr_backend();
    lc->input_be  = rosie_cu_input_backend();
    if (lc->retina_be && lc->retina_be->create) lc->retina = lc->retina_be->create();
    if (lc->ocr_be && lc->ocr_be->create) lc->ocr = lc->ocr_be->create(ocr_model_dir);
    return lc;
}

void rosie_cu_linux_tool_ctx_destroy(void *ctx) {
    RosieLinuxToolCtx *lc = (RosieLinuxToolCtx *)ctx;
    if (!lc) return;
    rosie_cu_roi_clear(&lc->last_frame);
    if (lc->ocr && lc->ocr_be && lc->ocr_be->destroy) lc->ocr_be->destroy(lc->ocr);
    if (lc->retina && lc->retina_be && lc->retina_be->destroy) lc->retina_be->destroy(lc->retina);
    free(lc);
}
