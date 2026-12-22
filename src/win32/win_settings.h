/* Native Windows 144 Hz GPU Modeless Quick-Settings HUD & Real-Time Custom Theme Studio
 * (DirectComposition + Direct2D + DirectWrite + Per-Monitor DPI v2).
 */
#ifndef VOLLY_WIN_SETTINGS_H
#define VOLLY_WIN_SETTINGS_H

#include "core/volly_config.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*VollyWinSettingsChangedFn)(const VollyConfig *cfg, void *userdata);

/* Open the modeless 144 Hz GPU Quick-Settings HUD (returns immediately; toggles closed if already open). */
bool volly_win_settings_open(
    HINSTANCE                  hinst,
    VollyConfig               *cfg,
    const char                *config_path,
    const char                *active_lang,
    const char                *active_mic,
    VollyWinSettingsChangedFn  on_changed,
    void                      *userdata
);

bool volly_win_settings_is_open(void);
void volly_win_settings_request_close(void);
bool volly_win_settings_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_SETTINGS_H */
