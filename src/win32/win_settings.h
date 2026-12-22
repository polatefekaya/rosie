/* Native Windows 1:1 Pixel-Identical Twin of Volly's Linux Quick-Settings HUD
 * & Real-Time Custom Theme Studio (strict C17).
 *
 * Parity with Linux `src/settings.c`:
 *  - Single frosted smoked-obsidian DWM Acrylic pill with proportional edge-to-edge
 *    category spacing, silky macOS Dock magnification wave, elastic pill stretch,
 *    and miniature clipped bottom-edge glow blooming in place.
 *  - Horizontal option wheel with 2-pass separable box-blur Depth-of-Field, smooth
 *    vertical focus spring, and directional category cross-glide.
 *  - Morphing pill Edit Mode: luminous sliders, live WASAPI mic dB meter, spatial
 *    non-wrapping 2D Position arrows + 7-dot mini-monitor, bezel margin ruler,
 *    kinetic captions preview, and Real-Time HSL Custom Theme Studio with 3 glowing
 *    color orbs + live WASAPI voice-reactive 22-bar waveform & ambient glow!
 */
#ifndef VOLLY_WIN_SETTINGS_H
#define VOLLY_WIN_SETTINGS_H

#include "core/volly_config.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOLLY_WIN_SET_SNAP_BROWSE = 0,
    VOLLY_WIN_SET_SNAP_POSITION,
    VOLLY_WIN_SET_SNAP_THEME,
    VOLLY_WIN_SET_SNAP_CUSTOM_STUDIO,
    VOLLY_WIN_SET_SNAP_CAPTIONS,
    VOLLY_WIN_SET_SNAP_SLIDER_MARGIN,
    VOLLY_WIN_SET_SNAP_TOP_RIGHT,
} VollyWinSettingsSnapMode;

/* Callback invoked live whenever a setting is saved so the parent daemon/HUD updates immediately. */
typedef void (*VollyWinSettingsChangedFn)(const VollyConfig *cfg, void *userdata);

/* Launch the interactive Quick-Settings HUD (modal message loop; smooth spring enter & exit).
 * Writes changes directly to `config_path` (locale-independent TOML floats) and updates `cfg` in-place.
 * Returns true if any setting was modified.
 */
bool volly_win_settings_run(
    HINSTANCE                  hinst,
    VollyConfig               *cfg,
    const char                *config_path,
    const char                *active_lang,
    const char                *active_mic,
    VollyWinSettingsChangedFn  on_changed,
    void                      *userdata
);

/* Toggle-close if Quick Settings is currently open (matches single-instance Ctrl+Alt+, toggle!). */
bool volly_win_settings_is_open(void);
void volly_win_settings_request_close(void);

/* Deterministic offscreen snapshot renderer for pixel-by-pixel Linux parity verification! */
bool volly_win_settings_render_snapshot_bmp(
    HINSTANCE                 hinst,
    const VollyConfig        *cfg,
    const char               *active_lang,
    VollyWinSettingsSnapMode  snap_mode,
    const char               *bmp_path
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_SETTINGS_H */
