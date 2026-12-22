/* Native Windows 144 Hz GPU Modeless Interactive History Picker (DirectComposition + Direct2D + DirectWrite). */
#ifndef VOLLY_WIN_PICKER_H
#define VOLLY_WIN_PICKER_H

#include "core/volly_config.h"
#include "core/volly_history.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*VollyWinPickerDoneFn)(const char *selected_text, bool copy_only, void *userdata);

/* Open the modeless 144 Hz GPU History Picker (returns immediately; invokes `on_done` when confirmed/closed). */
bool volly_win_picker_open(
    HINSTANCE             hinst,
    const VollyConfig    *cfg,
    const char           *active_lang,
    const VollyVec       *entries,
    VollyWinPickerDoneFn  on_done,
    void                 *userdata
);

bool volly_win_picker_is_open(void);
void volly_win_picker_close(void);
bool volly_win_picker_tick(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_PICKER_H */
