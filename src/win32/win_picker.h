/* Native Windows 144 Hz GPU Modeless Interactive History Picker (DirectComposition + Direct2D + DirectWrite). */
#ifndef ROSIE_WIN_PICKER_H
#define ROSIE_WIN_PICKER_H

#include "core/rosie_config.h"
#include "core/rosie_history.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RosieWinPickerDoneFn)(const char *selected_text, bool copy_only, void *userdata);

/* Open the modeless 144 Hz GPU History Picker (returns immediately; invokes `on_done` when confirmed/closed). */
bool rosie_win_picker_open(
    HINSTANCE             hinst,
    const RosieConfig    *cfg,
    const char           *active_lang,
    const RosieVec       *entries,
    RosieWinPickerDoneFn  on_done,
    void                 *userdata
);

bool rosie_win_picker_is_open(void);
void rosie_win_picker_close(void);
bool rosie_win_picker_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_PICKER_H */
