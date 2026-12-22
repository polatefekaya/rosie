/* Native Windows System Tray icon & context menu in strict C17. */
#define WIN32_LEAN_AND_MEAN

#include "win_tray.h"

#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static NOTIFYICONDATAW g_nid;
static bool            g_tray_active = false;
static HICON           g_icon        = NULL;

/* Synthesize a crisp 16x16 luminous cyan-violet circular icon so zero external .ico file is needed. */
static HICON create_volly_tray_icon(void) {
    const int W = 16, H = 16;
    BITMAPV5HEADER bi;
    memset(&bi, 0, sizeof(bi));
    bi.bV5Size        = sizeof(bi);
    bi.bV5Width       = W;
    bi.bV5Height      = -H;
    bi.bV5Planes      = 1;
    bi.bV5BitCount    = 32;
    bi.bV5Compression = BI_BITFIELDS;
    bi.bV5RedMask     = 0x00FF0000;
    bi.bV5GreenMask   = 0x0000FF00;
    bi.bV5BlueMask    = 0x000000FF;
    bi.bV5AlphaMask   = 0xFF000000;

    void *bits = NULL;
    HDC hdc = GetDC(NULL);
    HBITMAP color_bmp = CreateDIBSection(hdc, (BITMAPINFO *)&bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, hdc);
    if (!color_bmp || !bits) return LoadIconW(NULL, MAKEINTRESOURCEW(32512));

    uint32_t *px = (uint32_t *)bits;
    for (int y = 0; y < H; y++) {
        for (int x = 0; x < W; x++) {
            float dx = (float)x - 7.5f;
            float dy = (float)y - 7.5f;
            float r  = (dx * dx + dy * dy);
            if (r <= 49.0f) {
                float t = (float)x / 15.0f;
                uint32_t red   = (uint32_t)(61.0f  + (20.0f  - 61.0f)  * t);
                uint32_t green = (uint32_t)(133.0f + (224.0f - 133.0f) * t);
                uint32_t blue  = (uint32_t)(255.0f + (214.0f - 255.0f) * t);
                uint32_t alpha = (r <= 36.0f) ? 255U : (uint32_t)((49.0f - r) / 13.0f * 255.0f);
                px[y * W + x] = (alpha << 24) | (red << 16) | (green << 8) | blue;
            } else {
                px[y * W + x] = 0;
            }
        }
    }

    HBITMAP mask_bmp = CreateBitmap(W, H, 1, 1, NULL);
    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon    = TRUE;
    ii.hbmMask  = mask_bmp;
    ii.hbmColor = color_bmp;
    HICON icon = CreateIconIndirect(&ii);

    DeleteObject(mask_bmp);
    DeleteObject(color_bmp);
    return icon ? icon : LoadIconW(NULL, MAKEINTRESOURCEW(32512));
}

bool volly_win_tray_create(HWND owner_hwnd) {
    volly_win_tray_destroy();
    memset(&g_nid, 0, sizeof(g_nid));
    g_icon = create_volly_tray_icon();

    g_nid.cbSize           = sizeof(g_nid);
    g_nid.hWnd             = owner_hwnd;
    g_nid.uID              = 1;
    g_nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    g_nid.uCallbackMessage = WM_VOLLY_TRAY;
    g_nid.hIcon            = g_icon;
    wcsncpy(g_nid.szTip, L"Volly — Local Voice Dictation", 127);

    g_tray_active = Shell_NotifyIconW(NIM_ADD, &g_nid) != FALSE;
    return g_tray_active;
}

void volly_win_tray_set_tooltip(const wchar_t *tooltip) {
    if (!g_tray_active || !tooltip) return;
    wcsncpy(g_nid.szTip, tooltip, 127);
    g_nid.szTip[127] = L'\0';
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

void volly_win_tray_show_menu(
    HWND                   owner_hwnd,
    bool                   recording,
    const char            *active_lang,
    bool                   game_mode,
    const char            *selected_mic,
    const VollyWinMicInfo *mics,
    size_t                 mic_count
) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    wchar_t lang_item[96];
    swprintf(lang_item, 96, L"Switch Language (Active: %hs)\tRCtrl+RAlt+RShift",
             (active_lang && *active_lang) ? active_lang : "en");

    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_TOGGLE_RECORD,
                recording ? L"Stop Dictation\tRCtrl+RAlt" : L"Start Dictation\tRCtrl+RAlt");
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_HISTORY_PICK,
                L"Dictation History...\tCtrl+Alt+H");
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_SETTINGS,
                L"Quick Settings...\tCtrl+Alt+,");
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_SWITCH_LANG, lang_item);

    /* Microphone picker submenu (System Default + every connected WASAPI capture device). */
    HMENU mic_menu = CreatePopupMenu();
    if (mic_menu) {
        bool is_def = (!selected_mic || !*selected_mic);
        AppendMenuW(mic_menu, MF_STRING | (is_def ? MF_CHECKED : 0),
                    VOLLY_TRAY_CMD_MIC_DEFAULT, L"System Default Microphone");
        if (mic_count > 0) AppendMenuW(mic_menu, MF_SEPARATOR, 0, NULL);
        for (size_t i = 0; i < mic_count && i < VOLLY_WIN_MAX_MICS; i++) {
            wchar_t wname[128] = {0};
            MultiByteToWideChar(CP_UTF8, 0, mics[i].name, -1, wname, 128);
            bool sel = (!is_def && _stricmp(selected_mic, mics[i].name) == 0);
            AppendMenuW(mic_menu, MF_STRING | (sel ? MF_CHECKED : 0),
                        (UINT_PTR)(VOLLY_TRAY_CMD_MIC_BASE + (int)i), wname);
        }
        AppendMenuW(menu, MF_POPUP, (UINT_PTR)mic_menu, L"Microphone");
    }

    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING | (game_mode ? MF_CHECKED : 0),
                VOLLY_TRAY_CMD_GAME_MODE, L"Manual Game Mode (Keep VRAM at 0 MB)");
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_FREE_VRAM, L"Unload Model Now (Free VRAM)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_OPEN_CONFIG, L"Open config.toml");
    AppendMenuW(menu, MF_STRING, VOLLY_TRAY_CMD_QUIT, L"Quit Volly");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(owner_hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, owner_hwnd, NULL);
    PostMessageW(owner_hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void volly_win_tray_destroy(void) {
    if (g_tray_active) {
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        g_tray_active = false;
    }
    if (g_icon) {
        DestroyIcon(g_icon);
        g_icon = NULL;
    }
}
