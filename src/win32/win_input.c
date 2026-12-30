/* Native Windows 10/11 Virtual Input Backend Implementation (strict C17). */
#define WIN32_LEAN_AND_MEAN
#include "win_input.h"

#include "core/rosie_base.h"
#include "core/rosie_platform_parse.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

static void win_move_abs(int32_t x, int32_t y) {
    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int vw = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int vh = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (vw <= 1) vw = GetSystemMetrics(SM_CXSCREEN);
    if (vh <= 1) vh = GetSystemMetrics(SM_CYSCREEN);
    if (vw <= 1) vw = 1920;
    if (vh <= 1) vh = 1080;

    long long nx = ((long long)(x - vx) * 65535LL) / (long long)(vw - 1);
    long long ny = ((long long)(y - vy) * 65535LL) / (long long)(vh - 1);
    if (nx < 0) nx = 0;
    if (ny < 0) ny = 0;
    if (nx > 65535) nx = 65535;
    if (ny > 65535) ny = 65535;

    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type           = INPUT_MOUSE;
    in.mi.dx          = (LONG)nx;
    in.mi.dy          = (LONG)ny;
    in.mi.dwFlags     = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1u, &in, (int)sizeof(INPUT));
}

static void win_mouse_flag(DWORD flags, DWORD mouse_data) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type         = INPUT_MOUSE;
    in.mi.dwFlags   = flags;
    in.mi.mouseData = mouse_data;
    SendInput(1u, &in, (int)sizeof(INPUT));
}

static void win_vk_event(WORD vk, bool key_up) {
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type       = INPUT_KEYBOARD;
    in.ki.wVk     = vk;
    in.ki.dwFlags = key_up ? KEYEVENTF_KEYUP : 0u;
    SendInput(1u, &in, (int)sizeof(INPUT));
}

static void button_flags(int button, DWORD *down_out, DWORD *up_out) {
    if (button == 2)      { *down_out = MOUSEEVENTF_MIDDLEDOWN; *up_out = MOUSEEVENTF_MIDDLEUP; }
    else if (button == 3) { *down_out = MOUSEEVENTF_RIGHTDOWN;  *up_out = MOUSEEVENTF_RIGHTUP;  }
    else                  { *down_out = MOUSEEVENTF_LEFTDOWN;   *up_out = MOUSEEVENTF_LEFTUP;   }
}

static bool win_click(int32_t x, int32_t y, int button, bool double_click) {
    win_move_abs(x, y);
    if (button == 0) return true; /* hover-only */

    DWORD down_f = 0u, up_f = 0u;
    button_flags(button, &down_f, &up_f);
    Sleep(12);
    int clicks = double_click ? 2 : 1;
    for (int i = 0; i < clicks; i++) {
        win_mouse_flag(down_f, 0u);
        Sleep(16);
        win_mouse_flag(up_f, 0u);
        if (i + 1 < clicks) Sleep(45);
    }
    return true;
}

static bool win_drag_ex(int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                        int button, const char *modifier, uint32_t duration_ms) {
    DWORD down_f = 0u, up_f = 0u;
    button_flags(button, &down_f, &up_f);

    WORD mod_vk = 0u;
    if (modifier && *modifier) {
        if (rosie_str_ieq(modifier, "shift")) mod_vk = VK_SHIFT;
        else if (rosie_str_ieq(modifier, "ctrl") || rosie_str_ieq(modifier, "control")) mod_vk = VK_CONTROL;
        else if (rosie_str_ieq(modifier, "alt")) mod_vk = VK_MENU;
    }

    win_move_abs(x1, y1);
    Sleep(16);
    if (mod_vk) { win_vk_event(mod_vk, false); Sleep(12); }
    win_mouse_flag(down_f, 0u);
    Sleep(20);

    if (duration_ms < 80u) duration_ms = 220u;
    if (duration_ms > 2000u) duration_ms = 2000u;
    const int steps = 16;
    DWORD step_ms = (DWORD)(duration_ms / (uint32_t)steps);
    if (step_ms < 5u) step_ms = 5u;

    for (int i = 1; i <= steps; i++) {
        double t = (double)i / (double)steps;
        int32_t cx = x1 + (int32_t)((double)(x2 - x1) * t + 0.5);
        int32_t cy = y1 + (int32_t)((double)(y2 - y1) * t + 0.5);
        win_move_abs(cx, cy);
        Sleep(step_ms);
    }

    Sleep(16);
    win_mouse_flag(up_f, 0u);
    if (mod_vk) { Sleep(10); win_vk_event(mod_vk, true); }
    return true;
}

static bool win_drag(int32_t x1, int32_t y1, int32_t x2, int32_t y2, uint32_t duration_ms) {
    return win_drag_ex(x1, y1, x2, y2, 1, NULL, duration_ms);
}

static bool win_scroll(int32_t x, int32_t y, int32_t dx, int32_t dy) {
    win_move_abs(x, y);
    Sleep(10);
    if (dy != 0) {
        /* Win32 WHEEL_DELTA (+120 = scroll up, -120 = scroll down; our API uses +dy = down) */
        int steps = dy > 0 ? dy : -dy;
        if (steps > 12) steps = 12;
        DWORD delta = (DWORD)(dy > 0 ? -WHEEL_DELTA : WHEEL_DELTA);
        for (int i = 0; i < steps; i++) {
            win_mouse_flag(MOUSEEVENTF_WHEEL, delta);
            Sleep(12);
        }
    }
    if (dx != 0) {
        int steps = dx > 0 ? dx : -dx;
        if (steps > 12) steps = 12;
        DWORD delta = (DWORD)(dx > 0 ? WHEEL_DELTA : -WHEEL_DELTA);
        for (int i = 0; i < steps; i++) {
            win_mouse_flag(MOUSEEVENTF_HWHEEL, delta);
            Sleep(12);
        }
    }
    return true;
}

static bool win_type_utf8(const char *text) {
    if (!text || !*text) return true;
    int wlen = MultiByteToWideChar(CP_UTF8, 0, text, -1, NULL, 0);
    if (wlen <= 1) return false;
    wchar_t *wbuf = (wchar_t *)malloc((size_t)wlen * sizeof(wchar_t));
    if (!wbuf) return false;
    MultiByteToWideChar(CP_UTF8, 0, text, -1, wbuf, wlen);

    for (int i = 0; i < wlen - 1; i++) {
        wchar_t wc = wbuf[i];
        if (wc == L'\r') continue;
        if (wc == L'\n') {
            win_vk_event(VK_RETURN, false);
            win_vk_event(VK_RETURN, true);
            continue;
        }
        INPUT pair[2];
        memset(pair, 0, sizeof(pair));
        pair[0].type       = INPUT_KEYBOARD;
        pair[0].ki.wScan   = (WORD)wc;
        pair[0].ki.dwFlags = KEYEVENTF_UNICODE;
        pair[1].type       = INPUT_KEYBOARD;
        pair[1].ki.wScan   = (WORD)wc;
        pair[1].ki.dwFlags = KEYEVENTF_UNICODE | KEYEVENTF_KEYUP;
        SendInput(2u, pair, (int)sizeof(INPUT));
    }
    free(wbuf);
    return true;
}

static bool win_key_combo(const char *combo) {
    RosiePlatformKeyCombo kc;
    if (!rosie_platform_parse_key_combo(combo, &kc)) return false;

    WORD mods[4];
    int n_mods = 0;
    if (kc.ctrl)      mods[n_mods++] = VK_CONTROL;
    if (kc.alt)       mods[n_mods++] = VK_MENU;
    if (kc.shift)     mods[n_mods++] = VK_SHIFT;
    if (kc.super_key) mods[n_mods++] = VK_LWIN;

    WORD key_vk = kc.key[0] ? rosie_platform_key_to_vk(kc.key) : 0u;
    if (key_vk == 0u && n_mods == 0) return false;

    for (int i = 0; i < n_mods; i++) win_vk_event(mods[i], false);
    if (key_vk) {
        win_vk_event(key_vk, false);
        Sleep(12);
        win_vk_event(key_vk, true);
    }
    for (int i = n_mods - 1; i >= 0; i--) win_vk_event(mods[i], true);
    return true;
}

static bool win_move_norm(uint16_t x_norm, uint16_t y_norm) {
    long long nx = ((long long)(x_norm <= 10000u ? x_norm : 10000u) * 65535LL) / 10000LL;
    long long ny = ((long long)(y_norm <= 10000u ? y_norm : 10000u) * 65535LL) / 10000LL;
    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type       = INPUT_MOUSE;
    in.mi.dx      = (LONG)nx;
    in.mi.dy      = (LONG)ny;
    in.mi.dwFlags = MOUSEEVENTF_MOVE | MOUSEEVENTF_ABSOLUTE | MOUSEEVENTF_VIRTUALDESK;
    SendInput(1u, &in, (int)sizeof(INPUT));
    return true;
}

static bool win_pointer_btn(int32_t x, int32_t y, int button, bool pressed) {
    win_move_abs(x, y);
    DWORD down_f = 0u, up_f = 0u;
    button_flags(button, &down_f, &up_f);
    win_mouse_flag(pressed ? down_f : up_f, 0u);
    return true;
}

static void win_release_all(void) {
    win_mouse_flag(MOUSEEVENTF_LEFTUP, 0u);
    win_mouse_flag(MOUSEEVENTF_RIGHTUP, 0u);
    win_mouse_flag(MOUSEEVENTF_MIDDLEUP, 0u);
    win_vk_event(VK_CONTROL, true);
    win_vk_event(VK_MENU, true);
    win_vk_event(VK_SHIFT, true);
    win_vk_event(VK_LWIN, true);
}

static const RosieCuInputBackend k_win_input_backend = {
    .name        = "win32-sendinput",
    .click       = win_click,
    .drag        = win_drag,
    .drag_ex     = win_drag_ex,
    .scroll      = win_scroll,
    .type_utf8   = win_type_utf8,
    .key_combo   = win_key_combo,
    .release_all = win_release_all,
    .pointer_btn = win_pointer_btn,
    .move_norm   = win_move_norm,
};

const RosieCuInputBackend *rosie_win_input_backend(void) {
    return &k_win_input_backend;
}
