/* Native Windows 144 Hz GPU Modeless Game-Style Hub, Quick-Settings HUD & Real-Time Theme Studio
 * (DirectComposition + Direct2D + DirectWrite + Per-Monitor DPI v2).
 */
#ifndef ROSIE_WIN_SETTINGS_H
#define ROSIE_WIN_SETTINGS_H

#include "core/rosie_config.h"
#include "core/rosie_hub_model.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RosieWinSettingsChangedFn)(const RosieConfig *cfg, void *userdata);
typedef void (*RosieWinHubActionFn)(RosieHubActionId action, void *userdata);

/* Open the modeless 144 Hz GPU Rosie Hub / Quick-Settings HUD
 * (`start_in_settings == false` opens at Hub Home; toggles closed if already open). */
bool rosie_win_settings_open_ex(
    HINSTANCE                  hinst,
    RosieConfig               *cfg,
    const char                *config_path,
    const char                *active_lang,
    const char                *active_mic,
    bool                       start_in_settings,
    RosieWinSettingsChangedFn  on_changed,
    RosieWinHubActionFn        on_hub_action,
    void                      *userdata
);

/* Backward-compatible wrapper: opens at Hub Home by default (toggles closed if already open). */
bool rosie_win_settings_open(
    HINSTANCE                  hinst,
    RosieConfig               *cfg,
    const char                *config_path,
    const char                *active_lang,
    const char                *active_mic,
    RosieWinSettingsChangedFn  on_changed,
    void                      *userdata
);

bool rosie_win_settings_is_open(void);
void rosie_win_settings_request_close(void);
void rosie_win_settings_close_sync(void);
bool rosie_win_settings_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_SETTINGS_H */
