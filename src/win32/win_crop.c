/* Native Windows Screenshot Crop-Anchor Picker Implementation (strict C17). */
#define WIN32_LEAN_AND_MEAN
#include "win_crop.h"

#include "core/rosie_base.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>
#include <windowsx.h>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif

bool rosie_win_capture_screen_rgb(uint8_t **rgb_out, int32_t *w_out, int32_t *h_out) {
    if (!rgb_out || !w_out || !h_out) return false;
    *rgb_out = NULL;
    *w_out = 0;
    *h_out = 0;

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w  = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h  = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (w <= 0 || h <= 0) {
        vx = 0; vy = 0;
        w = GetSystemMetrics(SM_CXSCREEN);
        h = GetSystemMetrics(SM_CYSCREEN);
    }
    if (w <= 0 || h <= 0) return false;

    HDC scr = GetDC(NULL);
    if (!scr) return false;
    HDC mem = CreateCompatibleDC(scr);
    if (!mem) { ReleaseDC(NULL, scr); return false; }

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = w;
    bi.bmiHeader.biHeight      = -h; /* top-down DIB */
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    uint8_t *bgra = NULL;
    HBITMAP bmp = CreateDIBSection(scr, &bi, DIB_RGB_COLORS, (void **)&bgra, NULL, 0);
    if (!bmp || !bgra) {
        if (bmp) DeleteObject(bmp);
        DeleteDC(mem);
        ReleaseDC(NULL, scr);
        return false;
    }

    HGDIOBJ old = SelectObject(mem, bmp);
    BOOL ok = BitBlt(mem, 0, 0, w, h, scr, vx, vy, SRCCOPY);
    SelectObject(mem, old);

    uint8_t *rgb = NULL;
    if (ok) {
        size_t npix = (size_t)w * (size_t)h;
        rgb = (uint8_t *)malloc(npix * 3u);
        if (rgb) {
            for (size_t i = 0u; i < npix; i++) {
                rgb[i * 3u + 0u] = bgra[i * 4u + 2u];
                rgb[i * 3u + 1u] = bgra[i * 4u + 1u];
                rgb[i * 3u + 2u] = bgra[i * 4u + 0u];
            }
        }
    }

    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(NULL, scr);

    if (!rgb) return false;
    *rgb_out = rgb;
    *w_out = (int32_t)w;
    *h_out = (int32_t)h;
    return true;
}

typedef struct {
    bool    dragging;
    bool    accepted;
    bool    done;
    POINT   p0;
    POINT   p1;
} WinCropState;

static LRESULT CALLBACK crop_wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    WinCropState *st = (WinCropState *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    switch (msg) {
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && st) {
                st->accepted = false;
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (st) {
                st->dragging = true;
                st->p0.x = GET_X_LPARAM(lp);
                st->p0.y = GET_Y_LPARAM(lp);
                st->p1 = st->p0;
                SetCapture(hwnd);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (st && st->dragging) {
                st->p1.x = GET_X_LPARAM(lp);
                st->p1.y = GET_Y_LPARAM(lp);
                InvalidateRect(hwnd, NULL, FALSE);
            }
            return 0;
        case WM_LBUTTONUP:
            if (st && st->dragging) {
                st->dragging = false;
                ReleaseCapture();
                st->p1.x = GET_X_LPARAM(lp);
                st->p1.y = GET_Y_LPARAM(lp);
                st->accepted = true;
                st->done = true;
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            HBRUSH bg = CreateSolidBrush(RGB(12, 12, 16));
            FillRect(dc, &rc, bg);
            DeleteObject(bg);
            if (st && st->dragging) {
                int x0 = st->p0.x < st->p1.x ? st->p0.x : st->p1.x;
                int y0 = st->p0.y < st->p1.y ? st->p0.y : st->p1.y;
                int x1 = st->p0.x > st->p1.x ? st->p0.x : st->p1.x;
                int y1 = st->p0.y > st->p1.y ? st->p0.y : st->p1.y;
                HPEN pen = CreatePen(PS_SOLID, 2, RGB(227, 87, 109));
                HGDIOBJ oldp = SelectObject(dc, pen);
                HGDIOBJ oldb = SelectObject(dc, GetStockObject(NULL_BRUSH));
                Rectangle(dc, x0, y0, x1, y1);
                SelectObject(dc, oldb);
                SelectObject(dc, oldp);
                DeleteObject(pen);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_DESTROY:
            if (st) st->done = true;
            return 0;
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool rosie_win_pick_native_crop(HINSTANCE hinst,
                                const char *intent,
                                RosieVisualAnchor *anchor_out) {
    if (!anchor_out) return false;
    memset(anchor_out, 0, sizeof(*anchor_out));

    /* Capture foreground app metadata, window rect & clean screen BEFORE showing crop overlay */
    char title_utf8[96] = "";
    RosieCuRect win_rect = { 0, 0, 0, 0 };
    bool has_win_rect = false;
    HWND fg = GetForegroundWindow();
    if (fg) {
        wchar_t wtitle[96];
        int n = GetWindowTextW(fg, wtitle, (int)(sizeof(wtitle) / sizeof(wtitle[0])));
        if (n > 0) {
            WideCharToMultiByte(CP_UTF8, 0, wtitle, -1, title_utf8, (int)sizeof(title_utf8), NULL, NULL);
        }
        RECT wr;
        if (GetWindowRect(fg, &wr) && wr.right > wr.left && wr.bottom > wr.top) {
            win_rect.x = (int32_t)wr.left;
            win_rect.y = (int32_t)wr.top;
            win_rect.w = (int32_t)(wr.right - wr.left);
            win_rect.h = (int32_t)(wr.bottom - wr.top);
            has_win_rect = true;
        }
    }

    uint8_t *rgb = NULL;
    int32_t W = 0, H = 0;
    if (!rosie_win_capture_screen_rgb(&rgb, &W, &H)) return false;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = crop_wnd_proc;
    wc.hInstance     = hinst;
    wc.hCursor       = LoadCursorW(NULL, MAKEINTRESOURCEW(32515)); /* IDC_CROSS */
    wc.lpszClassName = L"RosieWinCropOverlayClass";
    RegisterClassExW(&wc);

    int vx = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int vy = GetSystemMetrics(SM_YVIRTUALSCREEN);
    if (GetSystemMetrics(SM_CXVIRTUALSCREEN) <= 0 || GetSystemMetrics(SM_CYVIRTUALSCREEN) <= 0) {
        vx = 0; vy = 0;
    }

    WinCropState st;
    memset(&st, 0, sizeof(st));
    DWORD ex = WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TOOLWINDOW;
    HWND hwnd = CreateWindowExW(ex, L"RosieWinCropOverlayClass", L"Rosie Crop",
                                WS_POPUP, vx, vy, W, H, NULL, NULL, hinst, NULL);
    if (!hwnd) { free(rgb); return false; }
    SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)&st);
    SetLayeredWindowAttributes(hwnd, 0, 72, LWA_ALPHA);
    (void)SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE);
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);

    MSG msg;
    while (!st.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    bool ok = false;
    if (st.accepted) {
        int32_t x0 = st.p0.x < st.p1.x ? (int32_t)st.p0.x : (int32_t)st.p1.x;
        int32_t y0 = st.p0.y < st.p1.y ? (int32_t)st.p0.y : (int32_t)st.p1.y;
        int32_t x1 = st.p0.x > st.p1.x ? (int32_t)st.p0.x : (int32_t)st.p1.x;
        int32_t y1 = st.p0.y > st.p1.y ? (int32_t)st.p0.y : (int32_t)st.p1.y;
        RosieCuRect r = { x0, y0, x1 - x0, y1 - y0 };
        if (r.w >= 4 && r.h >= 4) {
            /* Convert win_rect from virtual desktop coords into RGB image space (origin = vx, vy). */
            RosieCuRect win_img = { win_rect.x - vx, win_rect.y - vy, win_rect.w, win_rect.h };
            int32_t rcx = r.x + r.w / 2;
            int32_t rcy = r.y + r.h / 2;
            bool in_win = has_win_rect &&
                          rcx >= win_img.x && rcx < win_img.x + win_img.w &&
                          rcy >= win_img.y && rcy < win_img.y + win_img.h;
            RosieCuRect frame = in_win ? win_img : (RosieCuRect){ 0, 0, W, H };
            ok = rosie_wf_visual_build_anchor_in_frame(rgb, W, H, frame, r, in_win,
                                                       "win32", title_utf8, NULL, intent, anchor_out);
        }
    }
    free(rgb);
    return ok;
}
