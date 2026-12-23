/* Pure C17 Platform-Agnostic Active-Window Screen Capture Vtable (Dependency Inversion).
 *
 * Used for opt-in 0-VRAM Screen-Aware Spelling (Gemma 4 E4B's already-loaded libmtmd vision
 * encoder reads variable names, filenames, and contacts from a small downscaled window frame).
 * Each platform provides its own thin backend:
 *   - Linux Wayland : src/screen/screen_wayland.c (compositor bbox + grim + downscale)
 *   - Minimal / None: src/screen/screen_none.c
 *   - Windows       : future src/win32/win_screen.c (PrintWindow / DXGI)
 */
#ifndef VOLLY_CORE_SCREEN_H
#define VOLLY_CORE_SCREEN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t *rgb;    /* Caller owns; free with volly_screen_image_clear(). Packed 24-bit RGB. */
    int      width;
    int      height;
} VollyScreenImage;

typedef struct {
    const char *name;
    /* Capture a compact downscaled RGB snapshot of the active window (long edge <= max_dim px). */
    bool (*capture_active_window)(int max_dim, VollyScreenImage *out);
} VollyScreenBackend;

/* Provided by whichever screen backend is linked in for the target platform. */
const VollyScreenBackend *volly_screen_backend(void);

static inline void volly_screen_image_clear(VollyScreenImage *img) {
    if (!img) return;
    if (img->rgb) {
        /* Caller-allocated via standard malloc/calloc */
        extern void free(void *);
        free(img->rgb);
        img->rgb = NULL;
    }
    img->width  = 0;
    img->height = 0;
}

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_SCREEN_H */
