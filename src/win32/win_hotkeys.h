/* Global Windows keyboard hotkeys (RegisterHotKey + WH_KEYBOARD_LL) matching Linux Volly ergonomics. */
#ifndef VOLLY_WIN_HOTKEYS_H
#define VOLLY_WIN_HOTKEYS_H

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Posted to the main Volly message window (wParam = VollyWinHotkeyAction). */
#define WM_VOLLY_HOTKEY           (WM_APP + 101)
#define VOLLY_HK_CHORD_TIMER_ID   77

typedef enum {
    VOLLY_HK_TOGGLE_RECORD = 1, /* Right Ctrl + Right Alt */
    VOLLY_HK_PAUSE_TOGGLE  = 2, /* Double-tap Right Ctrl while recording */
    VOLLY_HK_SWITCH_LANG   = 3, /* Right Ctrl + Right Alt + Right Shift (when idle) */
    VOLLY_HK_SUBMIT_ENTER  = 4, /* Enter while recording -> stop + paste + Enter */
    VOLLY_HK_CANCEL        = 5, /* Esc while recording -> cancel without pasting */
    VOLLY_HK_VOICE_EDIT    = 6, /* Ctrl + Alt + E -> capture selection & Voice Edit */
    VOLLY_HK_HISTORY_PICK  = 7, /* Ctrl + Alt + H -> interactive History Picker */
    VOLLY_HK_SETTINGS      = 8, /* Ctrl + Alt + , -> Quick-Settings HUD & Custom Theme Studio */
} VollyWinHotkeyAction;

/* Install RegisterHotKey utility bindings + WH_KEYBOARD_LL chord hook. */
bool volly_win_hotkeys_install(HWND target_hwnd, int double_tap_ms);

/* Dispatch WM_HOTKEY received by `target_hwnd` (returns true if handled). */
bool volly_win_hotkeys_handle_wm_hotkey(WPARAM wp);

/* Dispatch WM_TIMER received by `target_hwnd` for chord disambiguation (returns true if handled). */
bool volly_win_hotkeys_on_timer(HWND hwnd, UINT_PTR timer_id);

/* Tell the hook whether recording is active (so Enter/Esc are only intercepted during recording). */
void volly_win_hotkeys_set_recording(bool recording);

/* Temporarily ignore injected SendInput events while pasting. */
void volly_win_hotkeys_set_suppressed(bool suppressed);

/* Uninstall all hotkeys and hooks on shutdown. */
void volly_win_hotkeys_uninstall(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_HOTKEYS_H */
