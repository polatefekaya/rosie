/* Native Windows active-window profiler, UTF-8<->UTF-16 clipboard & SendInput text injector. */
#define WIN32_LEAN_AND_MEAN

#include "win_deliver.h"
#include "win_hotkeys.h"

#include "core/rosie_base.h"
#include "core/rosie_privacy.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static wchar_t *utf8_to_wide(const char *s) {
    if (!s) return NULL;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *w = (wchar_t *)malloc((size_t)need * sizeof(wchar_t));
    if (!w) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, s, -1, w, need);
    return w;
}

static char *wide_to_utf8(const wchar_t *w) {
    if (!w) return NULL;
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (need <= 0) return NULL;
    char *s = (char *)malloc((size_t)need);
    if (!s) return NULL;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, s, need, NULL, NULL);
    return s;
}

static bool get_foreground_exe_lower(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    HWND fg = GetForegroundWindow();
    if (!fg) return false;

    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == 0) return false;

    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return false;

    wchar_t path[MAX_PATH] = {0};
    DWORD len = MAX_PATH;
    bool ok = QueryFullProcessImageNameW(hp, 0, path, &len) != 0;
    CloseHandle(hp);
    if (!ok) return false;

    const wchar_t *base = wcsrchr(path, L'\\');
    base = base ? (base + 1) : path;
    char *u8 = wide_to_utf8(base);
    if (!u8) return false;

    size_t i = 0;
    for (; u8[i] && i + 1 < cap; i++) {
        out[i] = (char)tolower((unsigned char)u8[i]);
    }
    out[i] = '\0';
    free(u8);
    return true;
}

const char *rosie_win_active_app_profile(void) {
    char exe[128] = {0};
    if (!get_foreground_exe_lower(exe, sizeof(exe))) return "prose";

    if (strstr(exe, "windowsterminal") || strstr(exe, "wt.exe") ||
        strstr(exe, "powershell") || strstr(exe, "pwsh") ||
        strstr(exe, "cmd.exe") || strstr(exe, "alacritty") ||
        strstr(exe, "wezterm") || strstr(exe, "mintty")) {
        return "terminal";
    }
    if (strstr(exe, "code.exe") || strstr(exe, "cursor.exe") ||
        strstr(exe, "devenv.exe") || strstr(exe, "idea64") ||
        strstr(exe, "clion64") || strstr(exe, "rider64") ||
        strstr(exe, "nvim") || strstr(exe, "zed.exe")) {
        return "code";
    }
    if (strstr(exe, "discord") || strstr(exe, "slack") ||
        strstr(exe, "telegram") || strstr(exe, "whatsapp") ||
        strstr(exe, "ms-teams") || strstr(exe, "teams.exe")) {
        return "chat";
    }
    return "prose";
}

bool rosie_win_active_window_title(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    HWND fg = GetForegroundWindow();
    if (!fg) return false;
    wchar_t wtitle[256] = {0};
    int n = GetWindowTextW(fg, wtitle, 255);
    if (n <= 0) return false;
    char *u8 = wide_to_utf8(wtitle);
    if (!u8) return false;
    rosie_strlcpy(out, u8, cap);
    free(u8);
    return out[0] != '\0';
}

bool rosie_win_is_sensitive_foreground(char *reason_out, size_t reason_cap) {
    char exe[128] = {0};
    char title[256] = {0};
    (void)get_foreground_exe_lower(exe, sizeof(exe));
    (void)rosie_win_active_window_title(title, sizeof(title));
    return rosie_privacy_is_sensitive_window(exe, title, reason_out, reason_cap);
}

static wchar_t *read_clipboard_wide(void) {
    if (!OpenClipboard(NULL)) return NULL;
    wchar_t *copy = NULL;
    HANDLE h = GetClipboardData(CF_UNICODETEXT);
    if (h) {
        size_t max_chars = GlobalSize(h) / sizeof(wchar_t);
        const wchar_t *src = (const wchar_t *)GlobalLock(h);
        if (src && max_chars > 0u) {
            size_t len = wcsnlen(src, max_chars);
            if (len < 512u * 1024u) {
                copy = (wchar_t *)malloc((len + 1u) * sizeof(wchar_t));
                if (copy) {
                    memcpy(copy, src, len * sizeof(wchar_t));
                    copy[len] = L'\0';
                }
            }
            GlobalUnlock(h);
        } else if (src) {
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    return copy;
}

static void set_clipboard_dword_format(UINT fmt, DWORD val) {
    if (fmt == 0u) return;
    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, sizeof(DWORD));
    if (!hm) return;
    DWORD *p = (DWORD *)GlobalLock(hm);
    if (!p) {
        GlobalFree(hm);
        return;
    }
    *p = val;
    GlobalUnlock(hm);
    if (SetClipboardData(fmt, hm) == NULL) {
        GlobalFree(hm);
    }
}

static bool write_clipboard_wide_ex(const wchar_t *wtext, bool exclude_history) {
    if (!wtext) return false;
    size_t bytes = (wcslen(wtext) + 1) * sizeof(wchar_t);
    HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!hmem) return false;

    void *dst = GlobalLock(hmem);
    if (!dst) {
        GlobalFree(hmem);
        return false;
    }
    memcpy(dst, wtext, bytes);
    GlobalUnlock(hmem);

    static UINT cf_exclude_monitor   = 0u;
    static UINT cf_can_include_hist  = 0u;
    static UINT cf_can_upload_cloud  = 0u;
    if (exclude_history && cf_exclude_monitor == 0u) {
        cf_exclude_monitor  = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
        cf_can_include_hist = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
        cf_can_upload_cloud = RegisterClipboardFormatW(L"CanUploadToCloudClipboard");
    }

    bool ok = false;
    for (int tries = 0; tries < 5; tries++) {
        if (OpenClipboard(NULL)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, hmem) != NULL) {
                ok = true;
                if (exclude_history) {
                    /* Windows 10/11 Clipboard History & Cloud Clipboard privacy exclusion hints:
                     * CanIncludeInClipboardHistory = 0,
                     * ExcludeClipboardContentFromMonitorProcessing = 0,
                     * CanUploadToCloudClipboard = 0. */
                    set_clipboard_dword_format(cf_can_include_hist, 0u);
                    set_clipboard_dword_format(cf_exclude_monitor,  0u);
                    set_clipboard_dword_format(cf_can_upload_cloud, 0u);
                }
            }
            CloseClipboard();
            break;
        }
        Sleep(10);
    }
    if (!ok) GlobalFree(hmem);
    return ok;
}

static bool write_clipboard_wide(const wchar_t *wtext) {
    return write_clipboard_wide_ex(wtext, true);
}

static void send_key_combo(WORD mod1, WORD mod2, WORD key) {
    INPUT in[6];
    memset(in, 0, sizeof(in));
    UINT n = 0;

    if (mod1) { in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = mod1; n++; }
    if (mod2) { in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = mod2; n++; }
    in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = key; n++;
    in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = key;  in[n].ki.dwFlags = KEYEVENTF_KEYUP; n++;
    if (mod2) { in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = mod2; in[n].ki.dwFlags = KEYEVENTF_KEYUP; n++; }
    if (mod1) { in[n].type = INPUT_KEYBOARD; in[n].ki.wVk = mod1; in[n].ki.dwFlags = KEYEVENTF_KEYUP; n++; }

    rosie_win_hotkeys_set_suppressed(true);
    SendInput(n, in, sizeof(INPUT));
    rosie_win_hotkeys_set_suppressed(false);
}

void rosie_win_send_return(void) {
    Sleep(120);
    send_key_combo(0, 0, VK_RETURN);
}

static DWORD WINAPI restore_clip_thread(LPVOID arg) {
    wchar_t *saved = (wchar_t *)arg;
    Sleep(220);
    if (saved) {
        write_clipboard_wide_ex(saved, true);
        free(saved);
    }
    return 0;
}

static DWORD WINAPI clear_clip_thread(LPVOID arg) {
    (void)arg;
    Sleep(220);
    write_clipboard_wide_ex(L"", true);
    return 0;
}

bool rosie_win_copy_text(const char *utf8_text) {
    if (!utf8_text || !*utf8_text) return false;
    wchar_t *wtext = utf8_to_wide(utf8_text);
    if (!wtext) return false;
    bool hushed = rosie_win_is_sensitive_foreground(NULL, 0);
    bool ok = write_clipboard_wide_ex(wtext, hushed);
    free(wtext);
    return ok;
}

bool rosie_win_paste_text_ex(const char *utf8_text, bool restore_clipboard, bool auto_submit, bool hushed) {
    if (!utf8_text || !*utf8_text) return false;

    wchar_t *saved = restore_clipboard ? read_clipboard_wide() : NULL;
    wchar_t *wtext = utf8_to_wide(utf8_text);
    if (!wtext) {
        free(saved);
        return false;
    }

    /* Always set Clipboard History / Cloud Clipboard / Monitor exclusion formats on transient paste. */
    if (!write_clipboard_wide_ex(wtext, true)) {
        free(wtext);
        free(saved);
        return false;
    }
    free(wtext);

    Sleep(20);
    const char *prof = rosie_win_active_app_profile();
    if (rosie_str_eq(prof, "terminal")) {
        send_key_combo(VK_CONTROL, VK_SHIFT, 'V');
    } else {
        send_key_combo(VK_CONTROL, 0, 'V');
    }

    if (auto_submit) {
        rosie_win_send_return();
    }

    if (saved) {
        HANDLE h = CreateThread(NULL, 0, restore_clip_thread, saved, 0, NULL);
        if (h) CloseHandle(h);
        else   free(saved);
    } else if (hushed) {
        /* When Auto-Hushed and restore_clipboard is disabled, scrub clipboard after paste completes. */
        HANDLE h = CreateThread(NULL, 0, clear_clip_thread, NULL, 0, NULL);
        if (h) CloseHandle(h);
    }
    return true;
}

bool rosie_win_paste_text(const char *utf8_text, bool restore_clipboard, bool auto_submit) {
    bool hushed = rosie_win_is_sensitive_foreground(NULL, 0);
    return rosie_win_paste_text_ex(utf8_text, restore_clipboard, auto_submit, hushed);
}

char *rosie_win_capture_selection(void) {
    wchar_t *saved = read_clipboard_wide();
    write_clipboard_wide(L"");
    Sleep(15);
    send_key_combo(VK_CONTROL, 0, 'C');
    Sleep(60);

    wchar_t *copied = read_clipboard_wide();
    if (saved) {
        write_clipboard_wide(saved);
        free(saved);
    }

    if (!copied || copied[0] == L'\0') {
        free(copied);
        return NULL;
    }
    char *u8 = wide_to_utf8(copied);
    free(copied);
    if (u8) rosie_str_trim_inplace(u8);
    if (!u8 || !*u8) {
        free(u8);
        return NULL;
    }
    return u8;
}
