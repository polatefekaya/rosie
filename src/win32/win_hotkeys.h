/* Global Windows keyboard hotkeys (RegisterHotKey + WH_KEYBOARD_LL) matching Linux Rosie ergonomics. */
#ifndef ROSIE_WIN_HOTKEYS_H
#define ROSIE_WIN_HOTKEYS_H

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Posted to the main Rosie message window (wParam = RosieWinHotkeyAction). */
#define WM_ROSIE_HOTKEY           (WM_APP + 101)
#define ROSIE_HK_CHORD_TIMER_ID   77

typedef enum {
    ROSIE_HK_TOGGLE_RECORD = 1, /* Right Ctrl + Right Alt */
    ROSIE_HK_PAUSE_TOGGLE  = 2, /* Double-tap Right Ctrl while recording */
    ROSIE_HK_SWITCH_LANG   = 3, /* Right Ctrl + Right Alt + Right Shift (when idle) */
    ROSIE_HK_SUBMIT_ENTER  = 4, /* Enter while recording -> stop + paste + Enter */
    ROSIE_HK_CANCEL        = 5, /* Esc while recording -> cancel without pasting */
    ROSIE_HK_VOICE_EDIT    = 6, /* Ctrl + Alt + E -> capture selection & Voice Edit */
    ROSIE_HK_HISTORY_PICK  = 7, /* Ctrl + Alt + H -> interactive History Picker */
    ROSIE_HK_SETTINGS      = 8, /* Ctrl + Alt + , -> Quick-Settings HUD & Custom Theme Studio */
} RosieWinHotkeyAction;

/* Install RegisterHotKey utility bindings + WH_KEYBOARD_LL chord hook. */
bool rosie_win_hotkeys_install(HWND target_hwnd, int double_tap_ms);

/* Dispatch WM_HOTKEY received by `target_hwnd` (returns true if handled). */
bool rosie_win_hotkeys_handle_wm_hotkey(WPARAM wp);

/* Dispatch WM_TIMER received by `target_hwnd` for chord disambiguation (returns true if handled). */
bool rosie_win_hotkeys_on_timer(HWND hwnd, UINT_PTR timer_id);

/* Tell the hook whether recording is active (so Enter/Esc are only intercepted during recording). */
void rosie_win_hotkeys_set_recording(bool recording);

/* Temporarily ignore injected SendInput events while pasting. */
void rosie_win_hotkeys_set_suppressed(bool suppressed);

/* Uninstall all hotkeys and hooks on shutdown. */
void rosie_win_hotkeys_uninstall(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_HOTKEYS_H */
