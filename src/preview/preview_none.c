/* No-op live preview backend (selected when PREVIEW_BACKEND=none in build.conf).
 * Compiles with zero libwhisper / libggml dependencies.
 */
#include "preview.h"

#include <stdio.h>

static VoxPreviewEngine *none_create(void) { return NULL; }
static void none_start(VoxPreviewEngine *e, const VoxConfig *c, const VoxPaths *p) {
    (void)e; (void)c; (void)p;
}
static void none_stop(VoxPreviewEngine *e)    { (void)e; }
static void none_destroy(VoxPreviewEngine *e) { (void)e; }

static bool none_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    (void)cfg;
    snprintf(detail_out, detail_cap, "disabled at compile time (PREVIEW_BACKEND=none)");
    return true;
}

static void none_feed(VoxPreviewEngine *e, const float *s, size_t n) {
    (void)e; (void)s; (void)n;
}

static const VoxPreviewBackend kNonePreview = {
    .name           = "none",
    .create         = none_create,
    .start          = none_start,
    .start_external = none_start,
    .feed_pcm       = none_feed,
    .stop           = none_stop,
    .destroy        = none_destroy,
    .check_health   = none_check_health,
};

const VoxPreviewBackend *vox_preview_backend(void) {
    return &kNonePreview;
}
