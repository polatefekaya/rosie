/* Global Windows keyboard hotkeys (RegisterHotKey + WH_KEYBOARD_LL) in strict C17.
 *
 * Mirrors Rosie's Linux Hyprland bindings reliably across US, Turkish Q/F, and European layouts:
 *  - Right Ctrl + Right Alt                -> toggle recording (65 ms chord grace + instant release)
 *  - Right Ctrl + Right Alt + Right Shift  -> switch primary / secondary language
 *  - Double-tap Right Ctrl                 -> pause / resume recording
 *  - Enter (while recording)               -> stop + paste + auto-submit Enter
 *  - Esc   (while recording)               -> cancel recording
 *  - Ctrl + Alt + E                        -> Voice Edit highlighted selection (RegisterHotKey)
 *  - Ctrl + Alt + H                        -> interactive History Picker (RegisterHotKey)
 *  - Ctrl + Alt + ,                        -> Quick-Settings HUD (RegisterHotKey, layout-aware)
 */
#define WIN32_LEAN_AND_MEAN

#include "win_hotkeys.h"
#include "win_gpu.h"

#include <stdatomic.h>
#include <stdint.h>

#ifndef MOD_NOREPEAT
#define MOD_NOREPEAT 0x4000
#endif

enum {
    HK_REG_SETTINGS_OEM   = 1001,
    HK_REG_SETTINGS_LOCAL = 1002,
    HK_REG_HISTORY        = 1003,
    HK_REG_VOICE_EDIT     = 1004,
};

#define CHORD_GRACE_MS 65

static HHOOK       g_hook            = NULL;
static HWND        g_target_hwnd     = NULL;
static int         g_double_tap_ms   = 420;
static atomic_bool g_recording       = false;
static atomic_bool g_suppressed      = false;

static bool        g_rctrl_down      = false;
static bool        g_ralt_down       = false;
static bool        g_rshift_down     = false;
static bool        g_lctrl_down      = false;
static bool        g_lalt_down       = false;
static bool        g_chord_fired     = false;
static bool        g_chord_pending   = false;
static ULONGLONG   g_last_rctrl_ms   = 0;

static bool        g_reg_settings    = false;
static bool        g_reg_settings_lc = false;
static bool        g_reg_history     = false;
static bool        g_reg_edit        = false;
static UINT        g_local_comma_vk  = 0;

static const char *action_name(RosieWinHotkeyAction act) {
    switch (act) {
        case ROSIE_HK_TOGGLE_RECORD: return "TOGGLE_RECORD";
        case ROSIE_HK_PAUSE_TOGGLE:  return "PAUSE_TOGGLE";
        case ROSIE_HK_SWITCH_LANG:   return "SWITCH_LANG";
        case ROSIE_HK_SUBMIT_ENTER:  return "SUBMIT_ENTER";
        case ROSIE_HK_CANCEL:        return "CANCEL";
        case ROSIE_HK_VOICE_EDIT:    return "VOICE_EDIT";
        case ROSIE_HK_HISTORY_PICK:  return "HISTORY_PICK";
        case ROSIE_HK_SETTINGS:      return "SETTINGS";
    }
    return "UNKNOWN";
}

static void post_action(RosieWinHotkeyAction act) {
    rosie_win_log("hotkey: firing %s", action_name(act));
    if (g_target_hwnd) {
        PostMessageW(g_target_hwnd, WM_ROSIE_HOTKEY, (WPARAM)act, 0);
    }
}

static void cancel_pending_chord(void) {
    if (g_chord_pending && g_target_hwnd) {
        KillTimer(g_target_hwnd, ROSIE_HK_CHORD_TIMER_ID);
    }
    g_chord_pending = false;
}

static bool is_modifier_vk(DWORD vk) {
    return vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_CONTROL ||
           vk == VK_LMENU    || vk == VK_RMENU    || vk == VK_MENU    ||
           vk == VK_LSHIFT   || vk == VK_RSHIFT   || vk == VK_SHIFT   ||
           vk == VK_LWIN     || vk == VK_RWIN;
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

    bool  is_down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
    bool  is_up   = (wParam == WM_KEYUP   || wParam == WM_SYSKEYUP);
    DWORD vk      = kb->vkCode;

    /* Turkish / European AltGr injects a synthetic VK_LCONTROL with scanCode 0x21D right before VK_RMENU.
     * Ignore that synthetic LControl so AltGr never masquerades as Ctrl+Alt!
     */
    if (vk == VK_LCONTROL && kb->scanCode == 0x21D) {
        return CallNextHookEx(g_hook, nCode, wParam, lParam);
    }

    if (vk == VK_LCONTROL) {
        if (is_down) g_lctrl_down = true;
        else if (is_up) g_lctrl_down = false;
    } else if (vk == VK_LMENU) {
        if (is_down) g_lalt_down = true;
        else if (is_up) g_lalt_down = false;
    } else if (vk == VK_RCONTROL) {
        if (is_down && !g_rctrl_down) {
            g_rctrl_down = true;
            if (!g_ralt_down && !g_rshift_down && atomic_load(&g_recording)) {
                ULONGLONG now = GetTickCount64();
                if (g_last_rctrl_ms > 0 && (now - g_last_rctrl_ms) <= (ULONGLONG)g_double_tap_ms) {
                    g_last_rctrl_ms = 0;
                    post_action(ROSIE_HK_PAUSE_TOGGLE);
                } else {
                    g_last_rctrl_ms = now;
                }
            }
        } else if (is_up) {
            if (g_chord_pending) {
                /* Quick tap of RCtrl+RAlt released inside the 65 ms window -> fire immediately! */
                cancel_pending_chord();
                g_chord_fired = true;
                post_action(ROSIE_HK_TOGGLE_RECORD);
            }
            g_rctrl_down = false;
            if (!g_ralt_down) g_chord_fired = false;
        }
    } else if (vk == VK_RMENU) {
        if (is_down) {
            g_ralt_down = true;
        } else if (is_up) {
            if (g_chord_pending) {
                cancel_pending_chord();
                g_chord_fired = true;
                post_action(ROSIE_HK_TOGGLE_RECORD);
            }
            g_ralt_down = false;
            if (!g_rctrl_down) g_chord_fired = false;
        }
    } else if (vk == VK_RSHIFT) {
        if (is_down) {
            g_rshift_down = true;
            if (g_chord_pending || (g_rctrl_down && g_ralt_down && !g_chord_fired)) {
                cancel_pending_chord();
                g_chord_fired   = true;
                g_last_rctrl_ms = 0;
                post_action(ROSIE_HK_SWITCH_LANG);
                return 1;
            }
        } else if (is_up) {
            g_rshift_down = false;
        }
    }

    /* If a non-modifier key arrives during the 65 ms RCtrl+RAlt grace window, cancel dictation toggle
     * so 3-key chords (e.g., RCtrl+RAlt+, or RCtrl+RAlt+H) execute cleanly without starting recording!
     */
    if (is_down && g_chord_pending && !is_modifier_vk(vk)) {
        cancel_pending_chord();
        g_chord_fired = true;
    }

    /* Evaluate Right Ctrl + Right Alt (+ optional Right Shift). */
    if (is_down && (vk == VK_RCONTROL || vk == VK_RMENU) &&
        g_rctrl_down && g_ralt_down && !g_chord_fired && !g_chord_pending) {
        g_last_rctrl_ms = 0;
        if (g_rshift_down) {
            g_chord_fired = true;
            post_action(ROSIE_HK_SWITCH_LANG);
            return 1;
        }
        /* Arm 65 ms disambiguation timer so RShift / , / H / E can upgrade the chord cleanly. */
        g_chord_pending = true;
        if (g_target_hwnd) {
            SetTimer(g_target_hwnd, ROSIE_HK_CHORD_TIMER_ID, CHORD_GRACE_MS, NULL);
        }
        return 1;
    }

    /* Fallback LL detection for Ctrl+Alt+, / H / E ONLY if RegisterHotKey did not claim them.
     * Require real Ctrl + real Alt (excluding AltGr synthetic LControl filtered above).
     */
    if (is_down && !is_modifier_vk(vk)) {
        bool real_ctrl = g_lctrl_down || g_rctrl_down;
        bool real_alt  = g_lalt_down  || g_ralt_down;
        if (real_ctrl && real_alt) {
            bool is_comma = (vk == VK_OEM_COMMA) || (g_local_comma_vk != 0 && vk == g_local_comma_vk);
            if (is_comma && !g_reg_settings && !g_reg_settings_lc) {
                cancel_pending_chord();
                g_chord_fired = true;
                post_action(ROSIE_HK_SETTINGS);
                return 1;
            }
            if (vk == 'H' && !g_reg_history) {
                cancel_pending_chord();
                g_chord_fired = true;
                post_action(ROSIE_HK_HISTORY_PICK);
                return 1;
            }
            if (vk == 'E' && !g_reg_edit) {
                cancel_pending_chord();
                g_chord_fired = true;
                post_action(ROSIE_HK_VOICE_EDIT);
                return 1;
            }
        }
    }

    /* While actively recording: Enter submits, Esc cancels. */
    if (is_down && atomic_load(&g_recording)) {
        if (vk == VK_RETURN) {
            post_action(ROSIE_HK_SUBMIT_ENTER);
            return 1;
        }
        if (vk == VK_ESCAPE) {
            post_action(ROSIE_HK_CANCEL);
            return 1;
        }
    }

    return CallNextHookEx(g_hook, nCode, wParam, lParam);
}

bool rosie_win_hotkeys_install(HWND target_hwnd, int double_tap_ms) {
    rosie_win_hotkeys_uninstall();
    g_target_hwnd   = target_hwnd;
    g_double_tap_ms = (double_tap_ms >= 150 && double_tap_ms <= 900) ? double_tap_ms : 420;
    g_rctrl_down = g_ralt_down = g_rshift_down = false;
    g_lctrl_down = g_lalt_down = false;
    g_chord_fired = g_chord_pending = false;
    g_last_rctrl_ms = 0;

    /* Register OS-level hotkeys (automatically grants SetForegroundWindow permission!). */
    UINT mods = MOD_CONTROL | MOD_ALT | MOD_NOREPEAT;
    g_reg_settings = RegisterHotKey(target_hwnd, HK_REG_SETTINGS_OEM, mods, VK_OEM_COMMA) != 0;
    g_reg_history  = RegisterHotKey(target_hwnd, HK_REG_HISTORY,      mods, 'H')          != 0;
    g_reg_edit     = RegisterHotKey(target_hwnd, HK_REG_VOICE_EDIT,   mods, 'E')          != 0;

    /* Also register the layout-specific comma key (e.g., Turkish Q `,` is distinct from US VK_OEM_COMMA). */
    SHORT comma_scan = VkKeyScanW(L',');
    g_local_comma_vk = 0;
    g_reg_settings_lc = false;
    if (comma_scan != -1 && HIBYTE(comma_scan) == 0) {
        UINT vk = (UINT)LOBYTE(comma_scan);
        if (vk != VK_OEM_COMMA) {
            g_local_comma_vk  = vk;
            g_reg_settings_lc = RegisterHotKey(target_hwnd, HK_REG_SETTINGS_LOCAL, mods, vk) != 0;
        }
    }

    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, low_level_kbd_proc, GetModuleHandleW(NULL), 0);
    rosie_win_log(
        "hotkeys: installed hook=%d reg(settings_oem=%d settings_local=0x%X:%d history=%d edit=%d)",
        g_hook != NULL, g_reg_settings, g_local_comma_vk, g_reg_settings_lc, g_reg_history, g_reg_edit
    );
    return g_hook != NULL;
}

bool rosie_win_hotkeys_handle_wm_hotkey(WPARAM wp) {
    cancel_pending_chord();
    switch ((int)wp) {
        case HK_REG_SETTINGS_OEM:
        case HK_REG_SETTINGS_LOCAL:
            post_action(ROSIE_HK_SETTINGS);
            return true;
        case HK_REG_HISTORY:
            post_action(ROSIE_HK_HISTORY_PICK);
            return true;
        case HK_REG_VOICE_EDIT:
            post_action(ROSIE_HK_VOICE_EDIT);
            return true;
        default:
            return false;
    }
}

bool rosie_win_hotkeys_on_timer(HWND hwnd, UINT_PTR timer_id) {
    if (timer_id != ROSIE_HK_CHORD_TIMER_ID) return false;
    KillTimer(hwnd, ROSIE_HK_CHORD_TIMER_ID);
    if (g_chord_pending) {
        g_chord_pending = false;
        g_chord_fired   = true;
        post_action(ROSIE_HK_TOGGLE_RECORD);
    }
    return true;
}

void rosie_win_hotkeys_set_recording(bool recording) {
    atomic_store(&g_recording, recording);
    if (!recording) g_last_rctrl_ms = 0;
}

void rosie_win_hotkeys_set_suppressed(bool suppressed) {
    atomic_store(&g_suppressed, suppressed);
}

void rosie_win_hotkeys_uninstall(void) {
    cancel_pending_chord();
    if (g_target_hwnd) {
        if (g_reg_settings)    UnregisterHotKey(g_target_hwnd, HK_REG_SETTINGS_OEM);
        if (g_reg_settings_lc) UnregisterHotKey(g_target_hwnd, HK_REG_SETTINGS_LOCAL);
        if (g_reg_history)     UnregisterHotKey(g_target_hwnd, HK_REG_HISTORY);
        if (g_reg_edit)        UnregisterHotKey(g_target_hwnd, HK_REG_VOICE_EDIT);
    }
    g_reg_settings = g_reg_settings_lc = g_reg_history = g_reg_edit = false;
    if (g_hook) {
        UnhookWindowsHookEx(g_hook);
        g_hook = NULL;
    }
    g_target_hwnd = NULL;
}
