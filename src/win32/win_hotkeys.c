/* Global low-level Windows keyboard hook (WH_KEYBOARD_LL) in strict C17.
 *
 * Mirrors Volly's Linux Hyprland bindings identically:
 *  - Right Ctrl + Right Alt                -> toggle recording
 *  - Right Ctrl + Right Alt + Right Shift  -> switch primary / secondary language
 *  - Double-tap Right Ctrl                 -> pause / resume recording
 *  - Enter (while recording)               -> stop + paste + auto-submit Enter
 *  - Esc   (while recording)               -> cancel recording
 *  - Ctrl + Alt + E                        -> Voice Edit highlighted selection
 */
#define WIN32_LEAN_AND_MEAN

#include "win_hotkeys.h"

#include <stdatomic.h>
#include <stdint.h>

static HHOOK       g_hook          = NULL;
static HWND        g_target_hwnd   = NULL;
static int         g_double_tap_ms = 420;
static atomic_bool g_recording     = false;
static atomic_bool g_suppressed    = false;

static bool        g_rctrl_down    = false;
static bool        g_ralt_down     = false;
static bool        g_rshift_down   = false;
static bool        g_chord_fired   = false;
static ULONGLONG   g_last_rctrl_ms = 0;

static void post_action(VollyWinHotkeyAction act) {
    if (g_target_hwnd) {
        PostMessageW(g_target_hwnd, WM_VOLLY_HOTKEY, (WPARAM)act, 0);
    }
}

static LRESULT CALLBACK low_level_kbd_proc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode != HC_ACTION || !lParam) {
        return CallNextHookEx(g_hook, nCode, wParam, lParam);
    }

    const KBDLLHOOKSTRUCT *kb = (const KBDLLHOOKSTRUCT *)lParam;
    /* Ignore our own SendInput synthetic keystrokes. */
    if ((kb->flags & LLKHF_INJECTED) || atomic_load(&g_suppressed)) {
        return CallNextHookEx(g_hook, nCode, wParam, lParam);
    }

    bool is_down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool is_up   = (wParam == WM_KEYUP   || wParam == WM_SYSKEYUP);
    DWORD vk     = kb->vkCode;

    if (vk == VK_RCONTROL) {
        if (is_down && !g_rctrl_down) {
            g_rctrl_down = true;
            if (!g_ralt_down && !g_rshift_down && atomic_load(&g_recording)) {
                ULONGLONG now = GetTickCount64();
                if (g_last_rctrl_ms > 0 && (now - g_last_rctrl_ms) <= (ULONGLONG)g_double_tap_ms) {
                    g_last_rctrl_ms = 0;
                    post_action(VOLLY_HK_PAUSE_TOGGLE);
                } else {
                    g_last_rctrl_ms = now;
                }
            }
        } else if (is_up) {
            g_rctrl_down  = false;
            g_chord_fired = false;
        }
    } else if (vk == VK_RMENU) {
        if (is_down) g_ralt_down = true;
        else if (is_up) { g_ralt_down = false; g_chord_fired = false; }
    } else if (vk == VK_RSHIFT) {
        if (is_down) g_rshift_down = true;
        else if (is_up) { g_rshift_down = false; g_chord_fired = false; }
    }

    /* Chord evaluation: Right Ctrl + Right Alt (+ Right Shift for language switch). */
    if (is_down && g_rctrl_down && g_ralt_down && !g_chord_fired) {
        g_chord_fired   = true;
        g_last_rctrl_ms = 0;
        if (g_rshift_down) {
            post_action(VOLLY_HK_SWITCH_LANG);
        } else {
            post_action(VOLLY_HK_TOGGLE_RECORD);
        }
        return 1; /* swallow chord trigger key */
    }

    /* Ctrl + Alt + E -> Voice Edit; Ctrl + Alt + H -> History Picker; Ctrl + Alt + , -> Quick Settings. */
    if (is_down && (vk == 'E' || vk == 'H' || vk == VK_OEM_COMMA)) {
        bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
        bool alt  = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
        if (ctrl && alt) {
            if (vk == VK_OEM_COMMA) post_action(VOLLY_HK_SETTINGS);
            else                    post_action((vk == 'H') ? VOLLY_HK_HISTORY_PICK : VOLLY_HK_VOICE_EDIT);
            return 1;
        }
    }

    /* While actively recording: Enter submits, Esc cancels. */
    if (is_down && atomic_load(&g_recording)) {
        if (vk == VK_RETURN) {
            post_action(VOLLY_HK_SUBMIT_ENTER);
            return 1;
        }
        if (vk == VK_ESCAPE) {
            post_action(VOLLY_HK_CANCEL);
            return 1;
        }
    }

    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

bool volly_win_hotkeys_install(HWND target_hwnd, int double_tap_ms) {
    volly_win_hotkeys_uninstall();
    g_target_hwnd   = target_hwnd;
    g_double_tap_ms = (double_tap_ms >= 150 && double_tap_ms <= 900) ? double_tap_ms : 420;
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, low_level_kbd_proc, GetModuleHandleW(NULL), 0);
    return g_hook != NULL;
}

void volly_win_hotkeys_set_recording(bool recording) {
    atomic_store(&g_recording, recording);
    if (!recording) g_last_rctrl_ms = 0;
}

void volly_win_hotkeys_set_suppressed(bool suppressed) {
    atomic_store(&g_suppressed, suppressed);
}

void volly_win_hotkeys_uninstall(void) {
    if (g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = NULL;
    }
    g_target_hwnd = NULL;
}
