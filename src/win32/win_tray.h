/* Native Windows System Tray icon & context menu (Shell_NotifyIconW). */
#ifndef VOLLY_WIN_TRAY_H
#define VOLLY_WIN_TRAY_H

#include "win_audio.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WM_VOLLY_TRAY (WM_APP + 102)

typedef enum {
    VOLLY_TRAY_CMD_TOGGLE_RECORD = 4001,
    VOLLY_TRAY_CMD_SWITCH_LANG   = 4002,
    VOLLY_TRAY_CMD_HISTORY_PICK  = 4007,
    VOLLY_TRAY_CMD_SETTINGS      = 4008,
    VOLLY_TRAY_CMD_GAME_MODE     = 4003,
    VOLLY_TRAY_CMD_FREE_VRAM     = 4004,
    VOLLY_TRAY_CMD_OPEN_CONFIG   = 4005,
    VOLLY_TRAY_CMD_QUIT          = 4006,
    VOLLY_TRAY_CMD_MIC_DEFAULT   = 4100,
    VOLLY_TRAY_CMD_MIC_BASE      = 4101, /* 4101 .. 4101 + VOLLY_WIN_MAX_MICS - 1 */
} VollyWinTrayCmd;

bool volly_win_tray_create(HWND owner_hwnd);
void volly_win_tray_set_tooltip(const wchar_t *tooltip);
void volly_win_tray_show_menu(
    HWND                   owner_hwnd,
    bool                   recording,
    const char            *active_lang,
    bool                   game_mode,
    const char            *selected_mic,
    const VollyWinMicInfo *mics,
    size_t                 mic_count
);
void volly_win_tray_destroy(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_TRAY_H */
