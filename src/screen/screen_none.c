/* No-op screen capture backend (used for minimal/headless builds & unit tests). */
#include "core/volly_screen.h"

static bool none_capture_active_window(int max_dim, VollyScreenImage *out) {
    (void)max_dim; (void)out;
    return false;
}

static const VollyScreenBackend kNoneScreenBackend = {
    .name                  = "none",
    .capture_active_window = none_capture_active_window,
};

const VollyScreenBackend *volly_screen_backend(void) {
    return &kNoneScreenBackend;
}
