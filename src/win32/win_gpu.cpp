/* Shared 144 Hz GPU DirectComposition + Direct2D + DirectWrite Rendering Engine
 * for Volly on Windows 10/11 (Per-Monitor DPI v2, zero-STL, zero-exceptions COM adapter
 * exporting a pure C17 ABI via `win_gpu.h`).
 */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00

#include "win_gpu.h"
#include "core/volly_base.h"

#include <d2d1_1.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define GPU_FMT_CACHE_CAP    64
#define GPU_LAYOUT_CACHE_CAP 128
#define GPU_BLUR_BUF_W       960
#define GPU_BLUR_BUF_H       144
#define GPU_SHADOW_PAD_X     46.0f
#define GPU_SHADOW_PAD_Y     40.0f

static const GUID kIID_DCompDevice = {
    0xc37ea93a, 0xe7aa, 0x450d, { 0xb1, 0x6f, 0x97, 0x46, 0xcb, 0x04, 0x07, 0xf3 }
};
static const GUID kIID_D2D1Factory1 = {
    0xbb12d362, 0xdaee, 0x4b9a, { 0xaa, 0x1d, 0x14, 0xba, 0x40, 0x1c, 0xfa, 0x1f }
};
static const GUID kIID_DWriteFactory = {
    0xb859ee5a, 0xd838, 0x4b5b, { 0xa2, 0xe8, 0x1a, 0xdc, 0x7d, 0x93, 0xdb, 0x48 }
};
static const GUID kIID_DXGIDevice = {
    0x54ec77fa, 0x1377, 0x44e6, { 0x8c, 0x32, 0x88, 0xfd, 0x5f, 0x44, 0xc8, 0x4c }
};
static const GUID kIID_DXGIFactory2 = {
    0x50c83a1c, 0xe072, 0x4c48, { 0x87, 0xb0, 0x36, 0x30, 0xfa, 0x36, 0xa6, 0xd0 }
};
static const GUID kIID_DXGISurface = {
    0xcafcb56c, 0x6ac3, 0x4889, { 0xbf, 0x47, 0x9e, 0x23, 0xbb, 0xd2, 0x60, 0xec }
};
static const GUID kCLSID_GaussianBlur = {
    0x1feb6d69, 0x2fe6, 0x4ac9, { 0x8c, 0x58, 0x1d, 0x7f, 0x93, 0xe7, 0xa6, 0xa5 }
};

typedef HRESULT (WINAPI *PFN_DCompositionCreateDevice)(IDXGIDevice *, REFIID, void **);
typedef BOOL    (WINAPI *PFN_SetProcessDpiAwarenessContext)(HANDLE);
typedef UINT    (WINAPI *PFN_GetDpiForWindow)(HWND);
typedef UINT    (WINAPI *PFN_GetDpiForSystem)(void);
typedef HRESULT (WINAPI *PFN_D2D1CreateFactory)(D2D1_FACTORY_TYPE, REFIID, const D2D1_FACTORY_OPTIONS *, void **);
typedef HRESULT (WINAPI *PFN_DWriteCreateFactory)(DWRITE_FACTORY_TYPE, REFIID, IUnknown **);
typedef HRESULT (WINAPI *PFN_DwmFlush)(void);

extern "C" void volly_win_dwm_flush(void) {
    static int s_init = 0;
    static PFN_DwmFlush s_flush = nullptr;
    if (!s_init) {
        s_init = 1;
        HMODULE mod = LoadLibraryW(L"dwmapi.dll");
        if (mod) {
            FARPROC fp = GetProcAddress(mod, "DwmFlush");
            if (fp) memcpy(&s_flush, &fp, sizeof(s_flush));
        }
    }
    if (s_flush && SUCCEEDED(s_flush())) return;
    Sleep(7);
}

/* ---------- Global DPI v2 & Diagnostic Log ---------- */

extern "C" void volly_win_init_dpi(void) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        PFN_SetProcessDpiAwarenessContext pfn = nullptr;
        FARPROC fp = GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fp) {
            memcpy(&pfn, &fp, sizeof(pfn));
            /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4 */
            if (pfn((HANDLE)(intptr_t)-4)) return;
        }
    }
    SetProcessDPIAware();
}

extern "C" float volly_win_get_dpi_scale(HWND hwnd) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        if (hwnd) {
            PFN_GetDpiForWindow pfn = nullptr;
            FARPROC fp = GetProcAddress(u32, "GetDpiForWindow");
            if (fp) {
                memcpy(&pfn, &fp, sizeof(pfn));
                UINT dpi = pfn(hwnd);
                if (dpi >= 72 && dpi <= 480) return (float)dpi / 96.0f;
            }
        }
        PFN_GetDpiForSystem pfn_sys = nullptr;
        FARPROC fp_sys = GetProcAddress(u32, "GetDpiForSystem");
        if (fp_sys) {
            memcpy(&pfn_sys, &fp_sys, sizeof(pfn_sys));
            UINT dpi = pfn_sys();
            if (dpi >= 72 && dpi <= 480) return (float)dpi / 96.0f;
        }
    }
    HDC hdc = GetDC(nullptr);
    int dpi = hdc ? GetDeviceCaps(hdc, LOGPIXELSX) : 96;
    if (hdc) ReleaseDC(nullptr, hdc);
    return (dpi >= 72 && dpi <= 480) ? ((float)dpi / 96.0f) : 1.0f;
}

extern "C" void volly_win_get_monitor_work_area(HWND ref_hwnd, RECT *out_work_phys, float *out_dpi_scale) {
    POINT pt = { 0, 0 };
    GetCursorPos(&pt);
    HMONITOR mon = ref_hwnd
        ? MonitorFromWindow(ref_hwnd, MONITOR_DEFAULTTONEAREST)
        : MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    memset(&mi, 0, sizeof(mi));
    mi.cbSize = sizeof(mi);
    if (mon && GetMonitorInfoW(mon, &mi)) {
        if (out_work_phys) *out_work_phys = mi.rcWork;
    } else if (out_work_phys) {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, out_work_phys, 0);
    }
    if (out_dpi_scale) *out_dpi_scale = volly_win_get_dpi_scale(ref_hwnd);
}

extern "C" void volly_win_log(const char *fmt, ...) {
    static char s_log_path[320] = "";
    if (!s_log_path[0]) {
        char *dd  = volly_user_data_dir();
        char *dir = volly_fs_join(dd, "Volly");
        volly_fs_mkdir_p(dir);
        char *lp  = volly_fs_join(dir, "volly.log");
        if (lp) volly_strlcpy(s_log_path, lp, sizeof(s_log_path));
        free(lp);
        free(dir);
        free(dd);
    }
    if (!s_log_path[0]) return;
    FILE *f = fopen(s_log_path, "ab");
    if (!f) return;
    SYSTEMTIME st;
    GetLocalTime(&st);
    fprintf(f, "[%02u:%02u:%02u.%03u] ", st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

/* ---------- GPU State & Helpers ---------- */

struct GpuTextFmt {
    int                size_x10;
    int                weight;
    int                align;
    IDWriteTextFormat *fmt;
};

struct GpuLayoutEntry {
    char               text[96];
    int                size_x10;
    int                weight;
    int                align;
    bool               near_para;
    IDWriteTextLayout *ly;
    float              w;
    float              h;
    float              baseline;
    uint32_t           stamp;
};

struct VollyWinGpu {
    HWND                  hwnd;
    int                   logical_w;
    int                   logical_h;
    int                   phys_w;
    int                   phys_h;
    float                 dpi_scale;

    ID3D11Device         *d3d_dev;
    ID3D11DeviceContext  *d3d_ctx;
    IDXGISwapChain1      *swapchain;

    IDCompositionDevice  *dcomp_dev;
    IDCompositionTarget  *dcomp_tgt;
    IDCompositionVisual  *dcomp_vis;

    ID2D1Factory1        *d2d_fac;
    ID2D1Device          *d2d_dev;
    ID2D1DeviceContext   *dc;
    ID2D1Bitmap1         *back_bmp;
    ID2D1SolidColorBrush *solid;
    ID2D1LinearGradientBrush *sheen_br;

    ID2D1Bitmap1         *glow_bmp;
    int                   glow_w;
    int                   glow_h;

    /* Pre-baked 128x64 radial mist texture + cached blurred pill shadow (0 ms/frame!) */
    ID2D1Bitmap1         *mist_bmp;
    ID2D1Bitmap1         *shadow_bmp;
    float                 shadow_w;
    float                 shadow_h;

    ID2D1DeviceContext   *blur_dc;
    ID2D1SolidColorBrush *blur_solid;
    ID2D1Bitmap1         *blur_bmp;
    ID2D1Effect          *blur_fx;

    ID2D1RoundedRectangleGeometry *clip_geom;
    bool                           clip_active;

    IDWriteFactory       *dw_fac;
    GpuTextFmt            fmts[GPU_FMT_CACHE_CAP];
    int                   fmt_count;
    GpuLayoutEntry        layouts[GPU_LAYOUT_CACHE_CAP];
    uint32_t              layout_tick;

    bool                  in_frame;
};

static double dclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static D2D1_MATRIX_3X2_F mat_identity(void) {
    D2D1_MATRIX_3X2_F m;
    m._11 = 1.0f; m._12 = 0.0f;
    m._21 = 0.0f; m._22 = 1.0f;
    m._31 = 0.0f; m._32 = 0.0f;
    return m;
}

extern "C" VollyGlowRgb volly_gpu_hsl_to_rgb(double h_deg, double s, double l) {
    double h = fmod(h_deg, 360.0);
    if (h < 0.0) h += 360.0;
    s = dclamp(s, 0.0, 1.0);
    l = dclamp(l, 0.0, 1.0);
    double c = (1.0 - fabs(2.0 * l - 1.0)) * s;
    double x = c * (1.0 - fabs(fmod(h / 60.0, 2.0) - 1.0));
    double m = l - c * 0.5;
    double r = 0.0, g = 0.0, b = 0.0;
    if      (h <  60.0) { r = c; g = x; b = 0.0; }
    else if (h < 120.0) { r = x; g = c; b = 0.0; }
    else if (h < 180.0) { r = 0.0; g = c; b = x; }
    else if (h < 240.0) { r = 0.0; g = x; b = c; }
    else if (h < 300.0) { r = x; g = 0.0; b = c; }
    else                { r = c; g = 0.0; b = x; }
    VollyGlowRgb out = { dclamp(r + m, 0.0, 1.0), dclamp(g + m, 0.0, 1.0), dclamp(b + m, 0.0, 1.0) };
    return out;
}

extern "C" void volly_gpu_rgb_to_hsl(VollyGlowRgb c, double *out_h, double *out_s, double *out_l) {
    double mx = fmax(c.r, fmax(c.g, c.b));
    double mn = fmin(c.r, fmin(c.g, c.b));
    double d  = mx - mn;
    double l  = (mx + mn) * 0.5;
    double h  = 0.0, s = 0.0;
    if (d > 1e-5) {
        s = d / (1.0 - fabs(2.0 * l - 1.0));
        if      (mx == c.r) h = 60.0 * fmod((c.g - c.b) / d + 6.0, 6.0);
        else if (mx == c.g) h = 60.0 * ((c.b - c.r) / d + 2.0);
        else                h = 60.0 * ((c.r - c.g) / d + 4.0);
    }
    if (out_h) *out_h = h;
    if (out_s) *out_s = dclamp(s, 0.0, 1.0);
    if (out_l) *out_l = dclamp(l, 0.20, 0.85);
}

static VollyGlowRgb sample_cycle(const VollyGlowRgb c[3], double u) {
    double wrapped = u - floor(u);
    double pos     = wrapped * 3.0;
    int    idx     = ((int)pos) % 3;
    int    nxt     = (idx + 1) % 3;
    double frac    = pos - floor(pos);
    double t       = 0.5 - 0.5 * cos(frac * M_PI);
    VollyGlowRgb out = {
        c[idx].r + (c[nxt].r - c[idx].r) * t,
        c[idx].g + (c[nxt].g - c[idx].g) * t,
        c[idx].b + (c[nxt].b - c[idx].b) * t,
    };
    return out;
}

static bool gpu_bind_backbuffer(VollyWinGpu *g) {
    if (g->back_bmp) {
        g->dc->SetTarget(nullptr);
        g->back_bmp->Release();
        g->back_bmp = nullptr;
    }

    IDXGISurface *surf = nullptr;
    HRESULT hr = g->swapchain->GetBuffer(0, kIID_DXGISurface, (void **)&surf);
    if (FAILED(hr) || !surf) return false;

    float dpi = g->dpi_scale * 96.0f;
    D2D1_BITMAP_PROPERTIES1 bp;
    memset(&bp, 0, sizeof(bp));
    bp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
    bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
    bp.dpiX                  = dpi;
    bp.dpiY                  = dpi;
    bp.bitmapOptions         = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;

    hr = g->dc->CreateBitmapFromDxgiSurface(surf, &bp, &g->back_bmp);
    surf->Release();
    if (FAILED(hr) || !g->back_bmp) return false;

    g->dc->SetTarget(g->back_bmp);
    g->dc->SetDpi(dpi, dpi);
    g->dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    g->dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    if (g->blur_dc) g->blur_dc->SetTarget(nullptr);
    if (g->blur_bmp) {
        g->blur_bmp->Release();
        g->blur_bmp = nullptr;
    }
    if (g->shadow_bmp) {
        g->shadow_bmp->Release();
        g->shadow_bmp = nullptr;
        g->shadow_w = 0.0f;
        g->shadow_h = 0.0f;
    }
    if (g->blur_dc) {
        D2D1_BITMAP_PROPERTIES1 bbp;
        memset(&bbp, 0, sizeof(bbp));
        bbp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
        bbp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bbp.dpiX                  = dpi;
        bbp.dpiY                  = dpi;
        bbp.bitmapOptions         = D2D1_BITMAP_OPTIONS_TARGET;
        D2D1_SIZE_U bsz = {
            (UINT32)ceilf((float)GPU_BLUR_BUF_W * g->dpi_scale),
            (UINT32)ceilf((float)GPU_BLUR_BUF_H * g->dpi_scale),
        };
        if (SUCCEEDED(g->blur_dc->CreateBitmap(bsz, nullptr, 0, &bbp, &g->blur_bmp)) && g->blur_bmp) {
            g->blur_dc->SetTarget(g->blur_bmp);
            g->blur_dc->SetDpi(dpi, dpi);
            g->blur_dc->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            g->blur_dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        }
        g->blur_dc->CreateBitmap(bsz, nullptr, 0, &bbp, &g->shadow_bmp);
    }
    return true;
}

extern "C" VollyWinGpu *volly_gpu_create(HWND hwnd, int logical_w, int logical_h) {
    if (!hwnd || logical_w <= 0 || logical_h <= 0) return nullptr;
    VollyWinGpu *g = (VollyWinGpu *)calloc(1, sizeof(VollyWinGpu));
    if (!g) return nullptr;

    g->hwnd      = hwnd;
    g->logical_w = logical_w;
    g->logical_h = logical_h;
    g->dpi_scale = volly_win_get_dpi_scale(hwnd);
    g->phys_w    = (int)ceilf((float)logical_w * g->dpi_scale);
    g->phys_h    = (int)ceilf((float)logical_h * g->dpi_scale);
    if (g->phys_w < 16) g->phys_w = 16;
    if (g->phys_h < 16) g->phys_h = 16;

    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION, &g->d3d_dev, &fl, &g->d3d_ctx
    );
    if (FAILED(hr) || !g->d3d_dev) {
        hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, &g->d3d_dev, &fl, &g->d3d_ctx
        );
    }
    if (FAILED(hr) || !g->d3d_dev) {
        volly_win_log("GPU init failed: D3D11CreateDevice hr=0x%08lx", (unsigned long)hr);
        volly_gpu_destroy(g);
        return nullptr;
    }

    IDXGIDevice *dxgi_dev = nullptr;
    hr = g->d3d_dev->QueryInterface(kIID_DXGIDevice, (void **)&dxgi_dev);
    if (FAILED(hr) || !dxgi_dev) { volly_gpu_destroy(g); return nullptr; }

    IDXGIAdapter *adapter = nullptr;
    IDXGIFactory2 *dxgi_fac = nullptr;
    hr = dxgi_dev->GetAdapter(&adapter);
    if (SUCCEEDED(hr) && adapter) {
        hr = adapter->GetParent(kIID_DXGIFactory2, (void **)&dxgi_fac);
        adapter->Release();
    }
    if (FAILED(hr) || !dxgi_fac) {
        dxgi_dev->Release();
        volly_gpu_destroy(g);
        return nullptr;
    }

    DXGI_SWAP_CHAIN_DESC1 scd;
    memset(&scd, 0, sizeof(scd));
    scd.Width              = (UINT)g->phys_w;
    scd.Height             = (UINT)g->phys_h;
    scd.Format             = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count   = 1;
    scd.BufferUsage        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount        = 3;
    scd.Scaling            = DXGI_SCALING_STRETCH;
    scd.SwapEffect         = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode          = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = dxgi_fac->CreateSwapChainForComposition(g->d3d_dev, &scd, nullptr, &g->swapchain);
    dxgi_fac->Release();
    if (FAILED(hr) || !g->swapchain) {
        volly_win_log("GPU init failed: CreateSwapChainForComposition hr=0x%08lx", (unsigned long)hr);
        dxgi_dev->Release();
        volly_gpu_destroy(g);
        return nullptr;
    }

    HMODULE dcomp_mod = LoadLibraryW(L"dcomp.dll");
    PFN_DCompositionCreateDevice pfn_dcomp = nullptr;
    if (dcomp_mod) {
        FARPROC fp = GetProcAddress(dcomp_mod, "DCompositionCreateDevice");
        if (fp) memcpy(&pfn_dcomp, &fp, sizeof(pfn_dcomp));
    }
    if (!pfn_dcomp ||
        FAILED(pfn_dcomp(dxgi_dev, kIID_DCompDevice, (void **)&g->dcomp_dev)) ||
        !g->dcomp_dev ||
        FAILED(g->dcomp_dev->CreateTargetForHwnd(hwnd, TRUE, &g->dcomp_tgt)) ||
        FAILED(g->dcomp_dev->CreateVisual(&g->dcomp_vis))) {
        volly_win_log("GPU init failed: DirectComposition");
        dxgi_dev->Release();
        volly_gpu_destroy(g);
        return nullptr;
    }
    g->dcomp_vis->SetContent(g->swapchain);
    g->dcomp_tgt->SetRoot(g->dcomp_vis);
    g->dcomp_dev->Commit();

    HMODULE d2d_mod = LoadLibraryW(L"d2d1.dll");
    PFN_D2D1CreateFactory pfn_d2d = nullptr;
    if (d2d_mod) {
        FARPROC fp = GetProcAddress(d2d_mod, "D2D1CreateFactory");
        if (fp) memcpy(&pfn_d2d, &fp, sizeof(pfn_d2d));
    }
    D2D1_FACTORY_OPTIONS fopts = { D2D1_DEBUG_LEVEL_NONE };
    if (!pfn_d2d ||
        FAILED(pfn_d2d(D2D1_FACTORY_TYPE_SINGLE_THREADED, kIID_D2D1Factory1, &fopts, (void **)&g->d2d_fac)) ||
        FAILED(g->d2d_fac->CreateDevice(dxgi_dev, &g->d2d_dev)) ||
        FAILED(g->d2d_dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g->dc))) {
        volly_win_log("GPU init failed: Direct2D 1.1 context");
        dxgi_dev->Release();
        volly_gpu_destroy(g);
        return nullptr;
    }
    dxgi_dev->Release();

    D2D1_COLOR_F white = { 1.0f, 1.0f, 1.0f, 1.0f };
    if (FAILED(g->dc->CreateSolidColorBrush(white, &g->solid))) {
        volly_gpu_destroy(g);
        return nullptr;
    }

    /* Pre-bake pill specular sheen brush ONCE (zero per-frame gradient collection allocations!). */
    {
        D2D1_GRADIENT_STOP sheen_stops[3] = {
            { 0.00f, { 1.0f, 1.0f, 1.0f, 0.055f } },
            { 0.42f, { 1.0f, 1.0f, 1.0f, 0.010f } },
            { 1.00f, { 0.0f, 0.0f, 0.0f, 0.160f } },
        };
        ID2D1GradientStopCollection *gsc = nullptr;
        if (SUCCEEDED(g->dc->CreateGradientStopCollection(sheen_stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) && gsc) {
            D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = { { 0.0f, 0.0f }, { 0.0f, 46.0f } };
            g->dc->CreateLinearGradientBrush(lgp, gsc, &g->sheen_br);
            gsc->Release();
        }
    }

    /* Pre-bake 128x64 radial mist texture ONCE (zero radial gradient brush allocations per frame!). */
    {
        const int mw = 128, mh = 64;
        uint8_t *mbuf = (uint8_t *)calloc((size_t)mw * (size_t)mh * 4U, 1);
        if (mbuf) {
            for (int y = 0; y < mh; y++) {
                double ny = ((double)y + 0.5) / ((double)mh * 0.5) - 1.0;
                for (int x = 0; x < mw; x++) {
                    double nx = ((double)x + 0.5) / ((double)mw * 0.5) - 1.0;
                    double r  = sqrt(nx * nx + ny * ny);
                    double a  = 0.0;
                    if (r < 1.0) {
                        if      (r < 0.44) a = 0.66 - (0.66 - 0.50) * (r / 0.44);
                        else if (r < 0.76) a = 0.50 - (0.50 - 0.18) * ((r - 0.44) / 0.32);
                        else               a = 0.18 * (1.0 - (r - 0.76) / 0.24);
                    }
                    uint8_t *px = mbuf + ((size_t)y * (size_t)mw + (size_t)x) * 4U;
                    px[0] = (uint8_t)lrint(0.030 * a * 255.0);
                    px[1] = (uint8_t)lrint(0.018 * a * 255.0);
                    px[2] = (uint8_t)lrint(0.014 * a * 255.0);
                    px[3] = (uint8_t)lrint(a * 255.0);
                }
            }
            D2D1_BITMAP_PROPERTIES1 mbp;
            memset(&mbp, 0, sizeof(mbp));
            mbp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
            mbp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
            mbp.dpiX = 96.0f;
            mbp.dpiY = 96.0f;
            D2D1_SIZE_U msz = { (UINT32)mw, (UINT32)mh };
            g->dc->CreateBitmap(msz, mbuf, (UINT32)(mw * 4), &mbp, &g->mist_bmp);
            free(mbuf);
        }
    }

    /* Dedicated offscreen DeviceContext on the same ID2D1Device so Gaussian blur passes
     * NEVER call SetTarget() inside g->dc's BeginDraw()/EndDraw()!
     */
    if (SUCCEEDED(g->d2d_dev->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g->blur_dc)) && g->blur_dc) {
        if (FAILED(g->blur_dc->CreateSolidColorBrush(white, &g->blur_solid))) {
            g->blur_dc->Release();
            g->blur_dc = nullptr;
        }
    }

    if (SUCCEEDED(g->dc->CreateEffect(kCLSID_GaussianBlur, &g->blur_fx)) && g->blur_fx) {
        UINT32 bmode = 0; /* D2D1_BORDER_MODE_SOFT */
        UINT32 optm  = 0; /* D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED */
        g->blur_fx->SetValue((UINT32)D2D1_GAUSSIANBLUR_PROP_BORDER_MODE,  D2D1_PROPERTY_TYPE_ENUM, (const BYTE *)&bmode, sizeof(bmode));
        g->blur_fx->SetValue((UINT32)D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_PROPERTY_TYPE_ENUM, (const BYTE *)&optm,  sizeof(optm));
    }

    HMODULE dw_mod = LoadLibraryW(L"dwrite.dll");
    PFN_DWriteCreateFactory pfn_dw = nullptr;
    if (dw_mod) {
        FARPROC fp = GetProcAddress(dw_mod, "DWriteCreateFactory");
        if (fp) memcpy(&pfn_dw, &fp, sizeof(pfn_dw));
    }
    if (!pfn_dw || FAILED(pfn_dw(DWRITE_FACTORY_TYPE_SHARED, kIID_DWriteFactory, (IUnknown **)&g->dw_fac))) {
        volly_win_log("GPU init failed: DirectWrite");
        volly_gpu_destroy(g);
        return nullptr;
    }

    if (!gpu_bind_backbuffer(g)) {
        volly_gpu_destroy(g);
        return nullptr;
    }

    volly_win_log("GPU ready: %dx%d DIP (%dx%d px, dpi=%.2fx, DComp+D2D+DWrite)",
                  g->logical_w, g->logical_h, g->phys_w, g->phys_h, g->dpi_scale);
    return g;
}

extern "C" bool volly_gpu_resize(VollyWinGpu *g, int logical_w, int logical_h) {
    if (!g || logical_w <= 0 || logical_h <= 0) return false;
    float dpi = volly_win_get_dpi_scale(g->hwnd);
    int pw = (int)ceilf((float)logical_w * dpi);
    int ph = (int)ceilf((float)logical_h * dpi);
    if (pw == g->phys_w && ph == g->phys_h && fabsf(dpi - g->dpi_scale) < 0.01f) return true;

    g->logical_w = logical_w;
    g->logical_h = logical_h;
    g->dpi_scale = dpi;
    g->phys_w    = pw;
    g->phys_h    = ph;

    if (g->back_bmp) {
        g->dc->SetTarget(nullptr);
        g->back_bmp->Release();
        g->back_bmp = nullptr;
    }
    if (FAILED(g->swapchain->ResizeBuffers(0, (UINT)pw, (UINT)ph, DXGI_FORMAT_UNKNOWN, 0))) {
        return false;
    }
    return gpu_bind_backbuffer(g);
}

extern "C" float volly_gpu_dpi_scale(const VollyWinGpu *g) {
    return g ? g->dpi_scale : 1.0f;
}

extern "C" void volly_gpu_destroy(VollyWinGpu *g) {
    if (!g) return;
    for (int i = 0; i < GPU_LAYOUT_CACHE_CAP; i++) {
        if (g->layouts[i].ly) g->layouts[i].ly->Release();
    }
    for (int i = 0; i < g->fmt_count; i++) {
        if (g->fmts[i].fmt) g->fmts[i].fmt->Release();
    }
    if (g->clip_geom)  g->clip_geom->Release();
    if (g->blur_fx)    g->blur_fx->Release();
    if (g->blur_dc)    g->blur_dc->SetTarget(nullptr);
    if (g->shadow_bmp) g->shadow_bmp->Release();
    if (g->mist_bmp)   g->mist_bmp->Release();
    if (g->sheen_br)   g->sheen_br->Release();
    if (g->blur_bmp)   g->blur_bmp->Release();
    if (g->blur_solid) g->blur_solid->Release();
    if (g->blur_dc)    g->blur_dc->Release();
    if (g->glow_bmp)   g->glow_bmp->Release();
    if (g->solid)     g->solid->Release();
    if (g->back_bmp)  g->back_bmp->Release();
    if (g->dc)        g->dc->Release();
    if (g->d2d_dev)   g->d2d_dev->Release();
    if (g->d2d_fac)   g->d2d_fac->Release();
    if (g->dw_fac)    g->dw_fac->Release();
    if (g->dcomp_vis) g->dcomp_vis->Release();
    if (g->dcomp_tgt) g->dcomp_tgt->Release();
    if (g->dcomp_dev) g->dcomp_dev->Release();
    if (g->swapchain) g->swapchain->Release();
    if (g->d3d_ctx)   g->d3d_ctx->Release();
    if (g->d3d_dev)   g->d3d_dev->Release();
    free(g);
}

/* ---------- Frame Lifecycle ---------- */

extern "C" bool volly_gpu_begin_frame(VollyWinGpu *g) {
    if (!g || !g->dc || !g->back_bmp) return false;
    g->dc->SetTarget(g->back_bmp);
    g->dc->BeginDraw();
    g->dc->SetTransform(mat_identity());
    D2D1_COLOR_F clear = { 0.0f, 0.0f, 0.0f, 0.0f };
    g->dc->Clear(clear);
    g->in_frame = true;
    return true;
}

extern "C" void volly_gpu_end_frame(VollyWinGpu *g, bool vsync) {
    if (!g || !g->in_frame) return;
    g->in_frame = false;
    HRESULT hr = g->dc->EndDraw();
    if (SUCCEEDED(hr) && g->swapchain) {
        g->swapchain->Present(vsync ? 1 : 0, 0);
    }
}

/* ---------- GPU Ambient Glow, Mist, Aura & Frosted Pill ---------- */

extern "C" void volly_gpu_draw_glow_bgra(
    VollyWinGpu *g, const uint8_t *bgra, int tex_w, int tex_h, float dst_w, float dst_h
) {
    if (!g || !bgra || tex_w <= 0 || tex_h <= 0) return;
    if (!g->glow_bmp || g->glow_w != tex_w || g->glow_h != tex_h) {
        if (g->glow_bmp) { g->glow_bmp->Release(); g->glow_bmp = nullptr; }
        D2D1_BITMAP_PROPERTIES1 bp;
        memset(&bp, 0, sizeof(bp));
        bp.pixelFormat.format    = DXGI_FORMAT_B8G8R8A8_UNORM;
        bp.pixelFormat.alphaMode = D2D1_ALPHA_MODE_PREMULTIPLIED;
        bp.dpiX = 96.0f;
        bp.dpiY = 96.0f;
        D2D1_SIZE_U sz = { (UINT32)tex_w, (UINT32)tex_h };
        if (FAILED(g->dc->CreateBitmap(sz, bgra, (UINT32)(tex_w * 4), &bp, &g->glow_bmp))) return;
        g->glow_w = tex_w;
        g->glow_h = tex_h;
    } else {
        g->glow_bmp->CopyFromMemory(nullptr, bgra, (UINT32)(tex_w * 4));
    }

    D2D1_RECT_F dst = { 0.0f, 0.0f, dst_w, dst_h };
    D2D1_RECT_F src = { 0.0f, 0.0f, (float)tex_w, (float)tex_h };
    g->dc->DrawBitmap(g->glow_bmp, &dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, &src, nullptr);
}

extern "C" void volly_gpu_draw_mist(VollyWinGpu *g, float cx, float cy, float rx, float ry, float alpha) {
    if (!g || alpha <= 0.008f || rx <= 1.0f || ry <= 1.0f) return;
    if (g->mist_bmp) {
        D2D1_RECT_F dst = { cx - rx, cy - ry, cx + rx, cy + ry };
        D2D1_RECT_F src = { 0.0f, 0.0f, 128.0f, 64.0f };
        g->dc->DrawBitmap(g->mist_bmp, &dst, alpha, D2D1_INTERPOLATION_MODE_LINEAR, &src, nullptr);
        return;
    }
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.00f, { 0.014f, 0.018f, 0.030f, 0.66f * alpha } },
        { 0.44f, { 0.014f, 0.018f, 0.030f, 0.50f * alpha } },
        { 0.76f, { 0.014f, 0.018f, 0.030f, 0.18f * alpha } },
        { 1.00f, { 0.014f, 0.018f, 0.030f, 0.00f } },
    };
    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(g->dc->CreateGradientStopCollection(stops, 4, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) || !gsc) {
        return;
    }
    D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rgp = { { cx, cy }, { 0.0f, 0.0f }, rx, ry };
    ID2D1RadialGradientBrush *br = nullptr;
    if (SUCCEEDED(g->dc->CreateRadialGradientBrush(rgp, gsc, &br)) && br) {
        D2D1_ELLIPSE ell = { { cx, cy }, rx, ry };
        g->dc->FillEllipse(ell, br);
        br->Release();
    }
    gsc->Release();
}

extern "C" void volly_gpu_draw_aura(VollyWinGpu *g, float cx, float cy, float rx, float ry, VollyGlowRgb col, float alpha) {
    if (!g || alpha <= 0.008f || rx <= 1.0f || ry <= 1.0f) return;
    float cr = (float)col.r, cg = (float)col.g, cb = (float)col.b;
    D2D1_GRADIENT_STOP stops[4] = {
        { 0.00f, { cr, cg, cb, 0.36f * alpha } },
        { 0.45f, { cr, cg, cb, 0.16f * alpha } },
        { 0.80f, { cr, cg, cb, 0.03f * alpha } },
        { 1.00f, { cr, cg, cb, 0.00f } },
    };
    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(g->dc->CreateGradientStopCollection(stops, 4, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) || !gsc) {
        return;
    }
    D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rgp = { { cx, cy }, { 0.0f, 0.0f }, rx, ry };
    ID2D1RadialGradientBrush *br = nullptr;
    if (SUCCEEDED(g->dc->CreateRadialGradientBrush(rgp, gsc, &br)) && br) {
        D2D1_ELLIPSE ell = { { cx, cy }, rx, ry };
        g->dc->FillEllipse(ell, br);
        br->Release();
    }
    gsc->Release();
}

extern "C" void volly_gpu_draw_frosted_pill(VollyWinGpu *g, float x, float y, float w, float h, float alpha) {
    if (!g || alpha <= 0.008f || w <= 2.0f || h <= 2.0f) return;
    float r = h * 0.5f;

    /* 1. Cached GPU Gaussian-blurred drop shadow (re-bakes ONLY when pill size changes -> 0.01 ms/frame!) */
    if (g->blur_dc && g->blur_solid && g->blur_bmp && g->shadow_bmp && g->blur_fx &&
        w + GPU_SHADOW_PAD_X * 2.0f + 8.0f <= (float)GPU_BLUR_BUF_W &&
        h + GPU_SHADOW_PAD_Y * 2.0f + 8.0f <= (float)GPU_BLUR_BUF_H) {
        float pad_x = GPU_SHADOW_PAD_X, pad_y = GPU_SHADOW_PAD_Y;
        float sw = w + pad_x * 2.0f;
        float sh = h + pad_y * 2.0f;
        if (fabsf(w - g->shadow_w) > 1.5f || fabsf(h - g->shadow_h) > 1.5f) {
            /* Step A: draw unblurred shadow pill into blur_bmp */
            g->blur_dc->SetTarget(g->blur_bmp);
            g->blur_dc->BeginDraw();
            g->blur_dc->SetTransform(mat_identity());
            D2D1_COLOR_F zero = { 0.0f, 0.0f, 0.0f, 0.0f };
            g->blur_dc->Clear(zero);
            D2D1_COLOR_F shc = { 0.0f, 0.0f, 0.0f, 0.44f };
            g->blur_solid->SetColor(shc);
            D2D1_ROUNDED_RECT sr = { { pad_x, pad_y, pad_x + w, pad_y + h }, r, r };
            g->blur_dc->FillRoundedRectangle(sr, g->blur_solid);
            g->blur_dc->EndDraw();

            /* Step B: bake Gaussian blur into cached shadow_bmp ONCE! */
            float sigma = 11.5f;
            g->blur_fx->SetInput(0, g->blur_bmp, TRUE);
            g->blur_fx->SetValue((UINT32)D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,
                                 D2D1_PROPERTY_TYPE_FLOAT, (const BYTE *)&sigma, sizeof(sigma));
            ID2D1Image *out_img = nullptr;
            g->blur_fx->GetOutput(&out_img);
            if (out_img) {
                g->blur_dc->SetTarget(g->shadow_bmp);
                g->blur_dc->BeginDraw();
                g->blur_dc->SetTransform(mat_identity());
                g->blur_dc->Clear(zero);
                D2D1_POINT_2F origin = { 0.0f, 0.0f };
                D2D1_RECT_F src_rc   = { 0.0f, 0.0f, sw, sh };
                g->blur_dc->DrawImage(out_img, &origin, &src_rc, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
                g->blur_dc->EndDraw();
                out_img->Release();
            }
            g->blur_dc->SetTarget(g->blur_bmp);
            g->shadow_w = w;
            g->shadow_h = h;
        }
        float csw = g->shadow_w + pad_x * 2.0f;
        float csh = g->shadow_h + pad_y * 2.0f;
        D2D1_RECT_F dst_rc = { x - pad_x, y + 9.0f - pad_y, x + w + pad_x, y + 9.0f + h + pad_y };
        D2D1_RECT_F src_rc = { 0.0f, 0.0f, csw, csh };
        g->dc->DrawBitmap(g->shadow_bmp, &dst_rc, alpha, D2D1_INTERPOLATION_MODE_LINEAR, &src_rc, nullptr);
    }

    /* 2. Smoked-obsidian glass pill body + cached top specular glass sheen (0 per-frame allocations!) */
    D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, r, r };
    D2D1_COLOR_F base_c  = { 10.0f / 255.0f, 12.0f / 255.0f, 15.0f / 255.0f, 0.88f * alpha };
    g->solid->SetColor(base_c);
    g->dc->FillRoundedRectangle(rr, g->solid);

    if (g->sheen_br) {
        g->sheen_br->SetStartPoint({ x, y });
        g->sheen_br->SetEndPoint({ x, y + h });
        g->sheen_br->SetOpacity(alpha);
        g->dc->FillRoundedRectangle(rr, g->sheen_br);
    }
}

extern "C" void volly_gpu_push_pill_clip(VollyWinGpu *g, float x, float y, float w, float h) {
    if (!g || g->clip_active) return;
    if (g->clip_geom) { g->clip_geom->Release(); g->clip_geom = nullptr; }
    D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, h * 0.5f, h * 0.5f };
    if (FAILED(g->d2d_fac->CreateRoundedRectangleGeometry(rr, &g->clip_geom)) || !g->clip_geom) return;

    D2D1_LAYER_PARAMETERS1 lp;
    memset(&lp, 0, sizeof(lp));
    lp.contentBounds     = { x, y, x + w, y + h };
    lp.geometricMask     = g->clip_geom;
    lp.maskAntialiasMode = D2D1_ANTIALIAS_MODE_PER_PRIMITIVE;
    lp.maskTransform     = mat_identity();
    lp.opacity           = 1.0f;
    lp.layerOptions      = D2D1_LAYER_OPTIONS1_NONE;
    g->dc->PushLayer(lp, nullptr);
    g->clip_active = true;
}

extern "C" void volly_gpu_pop_pill_clip(VollyWinGpu *g) {
    if (!g || !g->clip_active) return;
    g->dc->PopLayer();
    g->clip_active = false;
    if (g->clip_geom) { g->clip_geom->Release(); g->clip_geom = nullptr; }
}

/* ---------- Crisp GPU Vector Shapes ---------- */

extern "C" void volly_gpu_fill_rrect(VollyWinGpu *g, float x, float y, float w, float h, float r, float cr, float cg, float cb, float ca) {
    if (!g || ca <= 0.004f || w <= 0.1f || h <= 0.1f) return;
    float mr = fminf(r, fminf(w, h) * 0.5f);
    D2D1_COLOR_F c = { cr, cg, cb, ca };
    g->solid->SetColor(c);
    D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, mr, mr };
    g->dc->FillRoundedRectangle(rr, g->solid);
}

extern "C" void volly_gpu_stroke_rrect(VollyWinGpu *g, float x, float y, float w, float h, float r, float lw, float cr, float cg, float cb, float ca) {
    if (!g || ca <= 0.004f || w <= 0.1f || h <= 0.1f) return;
    float mr = fminf(r, fminf(w, h) * 0.5f);
    D2D1_COLOR_F c = { cr, cg, cb, ca };
    g->solid->SetColor(c);
    D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, mr, mr };
    g->dc->DrawRoundedRectangle(rr, g->solid, lw, nullptr);
}

extern "C" void volly_gpu_fill_circle(VollyWinGpu *g, float cx, float cy, float r, float cr, float cg, float cb, float ca) {
    if (!g || ca <= 0.004f || r <= 0.1f) return;
    D2D1_COLOR_F c = { cr, cg, cb, ca };
    g->solid->SetColor(c);
    D2D1_ELLIPSE ell = { { cx, cy }, r, r };
    g->dc->FillEllipse(ell, g->solid);
}

extern "C" void volly_gpu_stroke_circle(VollyWinGpu *g, float cx, float cy, float r, float lw, float cr, float cg, float cb, float ca) {
    if (!g || ca <= 0.004f || r <= 0.1f) return;
    D2D1_COLOR_F c = { cr, cg, cb, ca };
    g->solid->SetColor(c);
    D2D1_ELLIPSE ell = { { cx, cy }, r, r };
    g->dc->DrawEllipse(ell, g->solid, lw, nullptr);
}

extern "C" void volly_gpu_fill_rrect_3color_grad(
    VollyWinGpu *g, float x, float y, float full_w, float clip_w, float h, float r,
    const VollyGlowRgb cols[3], float alpha
) {
    if (!g || alpha <= 0.004f || clip_w <= 0.1f || h <= 0.1f) return;
    D2D1_GRADIENT_STOP stops[3] = {
        { 0.0f, { (float)cols[0].r, (float)cols[0].g, (float)cols[0].b, 0.92f * alpha } },
        { 0.5f, { (float)cols[1].r, (float)cols[1].g, (float)cols[1].b, 0.96f * alpha } },
        { 1.0f, { (float)cols[2].r, (float)cols[2].g, (float)cols[2].b, 1.00f * alpha } },
    };
    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(g->dc->CreateGradientStopCollection(stops, 3, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) || !gsc) {
        return;
    }
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = { { x, y }, { x + full_w, y } };
    ID2D1LinearGradientBrush *lbr = nullptr;
    if (SUCCEEDED(g->dc->CreateLinearGradientBrush(lgp, gsc, &lbr)) && lbr) {
        float mr = fminf(r, fminf(clip_w, h) * 0.5f);
        D2D1_ROUNDED_RECT rr = { { x, y, x + clip_w, y + h }, mr, mr };
        g->dc->FillRoundedRectangle(rr, lbr);
        lbr->Release();
    }
    gsc->Release();
}

extern "C" void volly_gpu_fill_rrect_hsl_bar(
    VollyWinGpu *g, float x, float y, float w, float h, float r,
    int ch, double cur_h, double cur_s, double cur_l, float alpha
) {
    if (!g || alpha <= 0.004f || w <= 1.0f || h <= 0.5f) return;
    D2D1_GRADIENT_STOP stops[13];
    UINT32 n_stops = 2;

    if (ch == 0) {
        n_stops = 13;
        for (int k = 0; k <= 12; k++) {
            double t = (double)k / 12.0;
            VollyGlowRgb rc = volly_gpu_hsl_to_rgb(t * 360.0, fmax(0.55, cur_s), dclamp(cur_l, 0.38, 0.65));
            stops[k].position = (float)t;
            stops[k].color    = { (float)rc.r, (float)rc.g, (float)rc.b, 0.96f * alpha };
        }
    } else if (ch == 1) {
        n_stops = 2;
        VollyGlowRgb c0 = volly_gpu_hsl_to_rgb(cur_h, 0.0, cur_l);
        VollyGlowRgb c1 = volly_gpu_hsl_to_rgb(cur_h, 1.0, cur_l);
        stops[0] = { 0.0f, { (float)c0.r, (float)c0.g, (float)c0.b, 0.92f * alpha } };
        stops[1] = { 1.0f, { (float)c1.r, (float)c1.g, (float)c1.b, 0.98f * alpha } };
    } else {
        n_stops = 3;
        VollyGlowRgb c0 = volly_gpu_hsl_to_rgb(cur_h, cur_s, 0.20);
        VollyGlowRgb c1 = volly_gpu_hsl_to_rgb(cur_h, cur_s, 0.52);
        VollyGlowRgb c2 = volly_gpu_hsl_to_rgb(cur_h, cur_s, 0.85);
        stops[0] = { 0.0f, { (float)c0.r, (float)c0.g, (float)c0.b, 0.94f * alpha } };
        stops[1] = { 0.5f, { (float)c1.r, (float)c1.g, (float)c1.b, 0.98f * alpha } };
        stops[2] = { 1.0f, { (float)c2.r, (float)c2.g, (float)c2.b, 0.98f * alpha } };
    }

    ID2D1GradientStopCollection *gsc = nullptr;
    if (FAILED(g->dc->CreateGradientStopCollection(stops, n_stops, D2D1_GAMMA_2_2, D2D1_EXTEND_MODE_CLAMP, &gsc)) || !gsc) {
        return;
    }
    D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = { { x, y }, { x + w, y } };
    ID2D1LinearGradientBrush *lbr = nullptr;
    if (SUCCEEDED(g->dc->CreateLinearGradientBrush(lgp, gsc, &lbr)) && lbr) {
        float mr = fminf(r, fminf(w, h) * 0.5f);
        D2D1_ROUNDED_RECT rr = { { x, y, x + w, y + h }, mr, mr };
        g->dc->FillRoundedRectangle(rr, lbr);
        lbr->Release();
    }
    gsc->Release();
}

extern "C" void volly_gpu_draw_waveform(
    VollyWinGpu *g, float cx, float cy, float w, float h,
    const double *bars, int n, const VollyGlowRgb cols[3], double anim_time, float alpha
) {
    if (!g || !bars || n <= 0 || alpha <= 0.008f) return;
    float x0    = cx - w * 0.5f;
    float step  = w / (float)n;
    float bar_w = fmaxf(3.4f, step * 0.48f);

    for (int i = 0; i < n; i++) {
        float val = (float)dclamp(bars[i], 0.0, 1.0);
        float bh  = fmaxf(bar_w, val * (h - 2.0f));
        float bx  = x0 + ((float)i + 0.5f) * step - bar_w * 0.5f;
        float by  = cy - bh * 0.5f;
        double u  = ((double)i / (double)n) - anim_time * 0.22;
        VollyGlowRgb c = sample_cycle(cols, u);
        volly_gpu_fill_rrect(g, bx, by, bar_w, bh, bar_w * 0.5f,
                             (float)c.r, (float)c.g, (float)c.b, (0.72f + 0.28f * val) * alpha);
    }
}

extern "C" void volly_gpu_draw_sine_ribbon(
    VollyWinGpu *g, float x, float y, float w, float h,
    const VollyGlowRgb cols[3], double anim_time, float alpha
) {
    if (!g || w <= 8.0f || alpha <= 0.008f) return;
    const int segs = 48;
    float cy  = y + h * 0.5f;
    float amp = h * 0.28f;

    for (int i = 0; i < segs; i++) {
        float t0  = (float)i / (float)segs;
        float t1  = (float)(i + 1) / (float)segs;
        float tm  = (t0 + t1) * 0.5f;
        float env = powf(sinf(tm * (float)M_PI), 0.75f);
        float px0 = x + t0 * w;
        float px1 = x + t1 * w;
        float py0 = cy + amp * sinf(t0 * (float)(M_PI * 4.0) - (float)(anim_time * 5.2)) * sinf(t0 * (float)M_PI);
        float py1 = cy + amp * sinf(t1 * (float)(M_PI * 4.0) - (float)(anim_time * 5.2)) * sinf(t1 * (float)M_PI);
        VollyGlowRgb c = sample_cycle(cols, (double)tm - anim_time * 0.35);

        D2D1_COLOR_F halo = { (float)c.r, (float)c.g, (float)c.b, 0.28f * env * alpha };
        g->solid->SetColor(halo);
        g->dc->DrawLine({ px0, py0 }, { px1, py1 }, g->solid, 6.5f, nullptr);

        D2D1_COLOR_F core = {
            (float)(c.r * 0.75 + 0.25), (float)(c.g * 0.75 + 0.25), (float)(c.b * 0.75 + 0.25),
            0.96f * env * alpha
        };
        g->solid->SetColor(core);
        g->dc->DrawLine({ px0, py0 }, { px1, py1 }, g->solid, 2.4f, nullptr);
    }
}

/* ---------- DirectWrite Vector Typography + Continuous GPU Gaussian DoF Blur ---------- */

static IDWriteTextFormat *gpu_get_text_format(VollyWinGpu *g, float size_dip, int weight, int align) {
    int sx10 = (int)lrintf(size_dip * 10.0f);
    if (sx10 < 80) sx10 = 80;
    for (int i = 0; i < g->fmt_count; i++) {
        if (g->fmts[i].size_x10 == sx10 && g->fmts[i].weight == weight && g->fmts[i].align == align) {
            return g->fmts[i].fmt;
        }
    }
    if (g->fmt_count >= GPU_FMT_CACHE_CAP) {
        for (int i = 0; i < g->fmt_count; i++) {
            if (g->fmts[i].fmt) g->fmts[i].fmt->Release();
        }
        g->fmt_count = 0;
    }

    IDWriteTextFormat *fmt = nullptr;
    if (FAILED(g->dw_fac->CreateTextFormat(
            L"Segoe UI", nullptr, (DWRITE_FONT_WEIGHT)weight,
            DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
            (float)sx10 / 10.0f, L"en-us", &fmt)) || !fmt) {
        return nullptr;
    }

    DWRITE_TEXT_ALIGNMENT ta = (align == 0) ? DWRITE_TEXT_ALIGNMENT_CENTER
                             : ((align > 0) ? DWRITE_TEXT_ALIGNMENT_TRAILING : DWRITE_TEXT_ALIGNMENT_LEADING);
    fmt->SetTextAlignment(ta);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);

    g->fmts[g->fmt_count++] = { sx10, weight, align, fmt };
    return fmt;
}

static IDWriteTextLayout *gpu_make_layout(
    VollyWinGpu *g, const char *utf8, float size_dip, int weight, int align, float max_w, float max_h, bool wrap
) {
    if (!g || !g->dw_fac || !utf8 || !*utf8) return nullptr;
    IDWriteTextFormat *fmt = gpu_get_text_format(g, size_dip, weight, align);
    if (!fmt) return nullptr;

    wchar_t wbuf[512];
    int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, 512);
    if (wlen <= 1) return nullptr;

    IDWriteTextLayout *ly = nullptr;
    if (FAILED(g->dw_fac->CreateTextLayout(wbuf, (UINT32)(wlen - 1), fmt, max_w, max_h, &ly))) {
        return nullptr;
    }
    if (wrap) ly->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    return ly;
}

static GpuLayoutEntry *gpu_get_cached_layout(
    VollyWinGpu *g, const char *utf8, float size_dip, int weight, int align, bool near_para
) {
    if (!g || !g->dw_fac || !utf8 || !*utf8) return nullptr;
    size_t ulen = strlen(utf8);
    if (ulen >= sizeof(g->layouts[0].text)) return nullptr;

    int sx10 = (int)lrintf(size_dip * 10.0f);
    if (sx10 < 80) sx10 = 80;
    g->layout_tick++;

    int empty_idx = -1, oldest_idx = 0;
    uint32_t oldest_st = 0xFFFFFFFFU;
    for (int i = 0; i < GPU_LAYOUT_CACHE_CAP; i++) {
        GpuLayoutEntry *e = &g->layouts[i];
        if (!e->ly) {
            if (empty_idx < 0) empty_idx = i;
            continue;
        }
        if (e->size_x10 == sx10 && e->weight == weight && e->align == align &&
            e->near_para == near_para && strcmp(e->text, utf8) == 0) {
            e->stamp = g->layout_tick;
            return e;
        }
        if (e->stamp < oldest_st) {
            oldest_st  = e->stamp;
            oldest_idx = i;
        }
    }

    IDWriteTextLayout *ly = gpu_make_layout(g, utf8, size_dip, weight, align, 1400.0f, 128.0f, false);
    if (!ly) return nullptr;
    if (near_para) ly->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);

    DWRITE_TEXT_METRICS tm;
    memset(&tm, 0, sizeof(tm));
    ly->GetMetrics(&tm);
    DWRITE_LINE_METRICS lm;
    UINT32 cnt = 0;
    float base = size_dip * 0.80f;
    if (SUCCEEDED(ly->GetLineMetrics(&lm, 1, &cnt)) && cnt >= 1) base = lm.baseline;

    int slot = (empty_idx >= 0) ? empty_idx : oldest_idx;
    if (g->layouts[slot].ly) g->layouts[slot].ly->Release();
    GpuLayoutEntry *e = &g->layouts[slot];
    memcpy(e->text, utf8, ulen + 1);
    e->size_x10  = sx10;
    e->weight    = weight;
    e->align     = align;
    e->near_para = near_para;
    e->ly        = ly;
    e->w         = tm.widthIncludingTrailingWhitespace;
    e->h         = tm.height;
    e->baseline  = base;
    e->stamp     = g->layout_tick;
    return e;
}

extern "C" void volly_gpu_measure_text(
    VollyWinGpu *g, const char *utf8, float size_dip, int weight,
    float *out_w, float *out_h, float *out_baseline
) {
    if (out_w) *out_w = 0.0f;
    if (out_h) *out_h = size_dip;
    if (out_baseline) *out_baseline = size_dip * 0.80f;

    GpuLayoutEntry *ce = gpu_get_cached_layout(g, utf8, size_dip, weight, -1, false);
    if (ce) {
        if (out_w) *out_w = ce->w;
        if (out_h) *out_h = ce->h;
        if (out_baseline) *out_baseline = ce->baseline;
        return;
    }

    IDWriteTextLayout *ly = gpu_make_layout(g, utf8, size_dip, weight, -1, 4096.0f, 256.0f, false);
    if (!ly) return;

    DWRITE_TEXT_METRICS tm;
    memset(&tm, 0, sizeof(tm));
    if (SUCCEEDED(ly->GetMetrics(&tm))) {
        if (out_w) *out_w = tm.widthIncludingTrailingWhitespace;
        if (out_h) *out_h = tm.height;
    }
    DWRITE_LINE_METRICS lm;
    UINT32 cnt = 0;
    if (SUCCEEDED(ly->GetLineMetrics(&lm, 1, &cnt)) && cnt >= 1) {
        if (out_baseline) *out_baseline = lm.baseline;
    }
    ly->Release();
}

static void draw_layout_pass(
    ID2D1DeviceContext *dc, ID2D1SolidColorBrush *br, IDWriteTextLayout *ly, float ox, float oy,
    float r, float gg, float b, float a, bool shadow
) {
    if (shadow) {
        D2D1_COLOR_F sh = { 0.0f, 0.0f, 0.0f, 0.72f * a };
        br->SetColor(sh);
        dc->DrawTextLayout({ ox, oy + 1.8f }, ly, br, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
    }
    D2D1_COLOR_F fg = { r, gg, b, a };
    br->SetColor(fg);
    dc->DrawTextLayout({ ox, oy }, ly, br, D2D1_DRAW_TEXT_OPTIONS_NO_SNAP);
}

extern "C" void volly_gpu_draw_text(
    VollyWinGpu *g, const char *utf8,
    float x, float cy, int align,
    float size_dip, int weight, float scale, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
) {
    if (!g || !utf8 || !*utf8 || a <= 0.008f || scale <= 0.05f) return;

    GpuLayoutEntry *ce = gpu_get_cached_layout(g, utf8, size_dip, weight, -1, false);
    IDWriteTextLayout *owned_ly = nullptr;
    IDWriteTextLayout *ly = nullptr;
    float tw = 0.0f, th = size_dip;
    if (ce) {
        ly = ce->ly;
        tw = ce->w;
        th = ce->h;
    } else {
        owned_ly = gpu_make_layout(g, utf8, size_dip, weight, -1, 1400.0f, 128.0f, false);
        if (!owned_ly) return;
        ly = owned_ly;
        DWRITE_TEXT_METRICS tm;
        memset(&tm, 0, sizeof(tm));
        ly->GetMetrics(&tm);
        tw = tm.widthIncludingTrailingWhitespace;
        th = tm.height;
    }

    /* Paragraph alignment is CENTER inside 128px box -> center is at y = 64.0f! */
    float ax = (align == 0) ? (-tw * 0.5f) : ((align > 0) ? (-tw) : 0.0f);
    float ay = -64.0f;

    if (blur_sigma <= 0.05f || !g->blur_dc || !g->blur_solid || !g->blur_bmp || !g->blur_fx) {
        D2D1_MATRIX_3X2_F xf;
        xf._11 = scale; xf._12 = 0.0f;
        xf._21 = 0.0f;  xf._22 = scale;
        xf._31 = x + ax * scale;
        xf._32 = cy + ay * scale;
        g->dc->SetTransform(xf);
        draw_layout_pass(g->dc, g->solid, ly, 0.0f, 0.0f, r, gg, b, a, shadow);
        g->dc->SetTransform(mat_identity());
        if (owned_ly) owned_ly->Release();
        return;
    }

    /* TRUE continuous floating-point GPU CLSID_D2D1GaussianBlur (zero stepped/binary blur!) */
    float pad = ceilf(blur_sigma * 3.0f) + 6.0f;
    float bw  = fminf(tw * scale + pad * 2.0f, (float)GPU_BLUR_BUF_W);
    float bh  = fminf(th * scale + pad * 2.0f, (float)GPU_BLUR_BUF_H);

    g->blur_dc->BeginDraw();
    g->blur_dc->SetTransform(mat_identity());
    D2D1_COLOR_F zero = { 0.0f, 0.0f, 0.0f, 0.0f };
    g->blur_dc->Clear(zero);

    D2D1_MATRIX_3X2_F sxf;
    sxf._11 = scale; sxf._12 = 0.0f;
    sxf._21 = 0.0f;  sxf._22 = scale;
    sxf._31 = pad;
    sxf._32 = pad + (th * 0.5f - 64.0f) * scale;
    g->blur_dc->SetTransform(sxf);
    draw_layout_pass(g->blur_dc, g->blur_solid, ly, 0.0f, 0.0f, r, gg, b, a, shadow && blur_sigma < 1.4f);
    g->blur_dc->SetTransform(mat_identity());
    g->blur_dc->EndDraw();

    g->blur_fx->SetInput(0, g->blur_bmp, TRUE);
    g->blur_fx->SetValue((UINT32)D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,
                         D2D1_PROPERTY_TYPE_FLOAT, (const BYTE *)&blur_sigma, sizeof(blur_sigma));
    ID2D1Image *out_img = nullptr;
    g->blur_fx->GetOutput(&out_img);
    if (out_img) {
        D2D1_POINT_2F dst_pt = { x + ax * scale - pad, cy - th * 0.5f * scale - pad };
        D2D1_RECT_F src_rc   = { 0.0f, 0.0f, bw, bh };
        g->dc->DrawImage(out_img, &dst_pt, &src_rc, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        out_img->Release();
    }

    if (owned_ly) owned_ly->Release();
}

extern "C" void volly_gpu_draw_text_box(
    VollyWinGpu *g, const char *utf8,
    float x, float y, float w, float h, int align,
    float size_dip, int weight, float blur_sigma,
    float r, float gg, float b, float a, bool shadow
) {
    if (!g || !utf8 || !*utf8 || a <= 0.008f || w <= 2.0f || h <= 2.0f) return;
    IDWriteTextLayout *ly = gpu_make_layout(g, utf8, size_dip, weight, align, w, h, true);
    if (!ly) return;

    if (blur_sigma <= 0.05f || !g->blur_dc || !g->blur_solid || !g->blur_bmp || !g->blur_fx) {
        draw_layout_pass(g->dc, g->solid, ly, x, y, r, gg, b, a, shadow);
        ly->Release();
        return;
    }

    float pad = ceilf(blur_sigma * 3.0f) + 6.0f;
    float bw  = fminf(w + pad * 2.0f, (float)GPU_BLUR_BUF_W);
    float bh  = fminf(h + pad * 2.0f, (float)GPU_BLUR_BUF_H);

    g->blur_dc->BeginDraw();
    g->blur_dc->SetTransform(mat_identity());
    D2D1_COLOR_F zero = { 0.0f, 0.0f, 0.0f, 0.0f };
    g->blur_dc->Clear(zero);
    draw_layout_pass(g->blur_dc, g->blur_solid, ly, pad, pad, r, gg, b, a, shadow && blur_sigma < 1.4f);
    g->blur_dc->EndDraw();

    g->blur_fx->SetInput(0, g->blur_bmp, TRUE);
    g->blur_fx->SetValue((UINT32)D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION,
                         D2D1_PROPERTY_TYPE_FLOAT, (const BYTE *)&blur_sigma, sizeof(blur_sigma));
    ID2D1Image *out_img = nullptr;
    g->blur_fx->GetOutput(&out_img);
    if (out_img) {
        D2D1_POINT_2F dst_pt = { x - pad, y - pad };
        D2D1_RECT_F src_rc   = { 0.0f, 0.0f, bw, bh };
        g->dc->DrawImage(out_img, &dst_pt, &src_rc, D2D1_INTERPOLATION_MODE_LINEAR, D2D1_COMPOSITE_MODE_SOURCE_OVER);
        out_img->Release();
    }

    ly->Release();
}

extern "C" void volly_gpu_draw_text_baseline(
    VollyWinGpu *g, const char *utf8,
    float x, float base_y, float size_dip, int weight, float scale,
    float r, float gg, float b, float a, bool shadow
) {
    if (!g || !utf8 || !*utf8 || a <= 0.008f || scale <= 0.05f) return;
    GpuLayoutEntry *ce = gpu_get_cached_layout(g, utf8, size_dip, weight, -1, true);
    IDWriteTextLayout *owned_ly = nullptr;
    IDWriteTextLayout *ly = nullptr;
    float base = size_dip * 0.80f;
    if (ce) {
        ly   = ce->ly;
        base = ce->baseline;
    } else {
        IDWriteTextFormat *fmt = gpu_get_text_format(g, size_dip, weight, -1);
        if (!fmt) return;
        wchar_t wbuf[256];
        int wlen = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, wbuf, 256);
        if (wlen <= 1) return;
        if (FAILED(g->dw_fac->CreateTextLayout(wbuf, (UINT32)(wlen - 1), fmt, 1400.0f, 128.0f, &owned_ly)) || !owned_ly) {
            return;
        }
        owned_ly->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        DWRITE_LINE_METRICS lm;
        UINT32 cnt = 0;
        if (SUCCEEDED(owned_ly->GetLineMetrics(&lm, 1, &cnt)) && cnt >= 1) base = lm.baseline;
        ly = owned_ly;
    }

    D2D1_MATRIX_3X2_F xf;
    xf._11 = scale; xf._12 = 0.0f;
    xf._21 = 0.0f;  xf._22 = scale;
    xf._31 = x;
    xf._32 = base_y - base * scale;
    g->dc->SetTransform(xf);
    draw_layout_pass(g->dc, g->solid, ly, 0.0f, 0.0f, r, gg, b, a, shadow);
    g->dc->SetTransform(mat_identity());
    if (owned_ly) owned_ly->Release();
}
