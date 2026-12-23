/* No-op screen capture backend (used for minimal/headless builds & unit tests). */
#include "core/rosie_screen.h"

static bool none_capture_active_window(int max_dim, RosieScreenImage *out) {
    (void)max_dim; (void)out;
    return false;
}

static const RosieScreenBackend kNoneScreenBackend = {
    .name                  = "none",
    .capture_active_window = none_capture_active_window,
};

const RosieScreenBackend *rosie_screen_backend(void) {
    return &kNoneScreenBackend;
}
