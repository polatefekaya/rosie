/* Native Windows DXGI Desktop Duplication Zero-Copy GPU Capture implementation. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>

#include "win32/win_capture_dxgi.h"

#include <cstdlib>
#include <cstring>

struct RosieWinDxgiCapture {
    ID3D11Device           *dev;
    ID3D11DeviceContext    *ctx;
    IDXGIOutputDuplication *dupl;
    ID3D11Texture2D        *latest_tex; /* Persistent GPU VRAM copy so AcquireNextFrame releases immediately */
    char                    target_dev[64];
    bool                    reinit_needed;
    int32_t                 origin_x;
    int32_t                 origin_y;
    int32_t                 width;
    int32_t                 height;
    uint64_t                frame_seq;
};

static void dxgi_release_gpu_frame(RosieGpuFrame *f) {
    if (!f) return;
    if (f->gpu_texture) {
        static_cast<ID3D11Texture2D *>(f->gpu_texture)->Release();
        f->gpu_texture = nullptr;
    }
    if (f->gpu_device) {
        static_cast<ID3D11Device *>(f->gpu_device)->Release();
        f->gpu_device = nullptr;
    }
}

static bool dxgi_init_dupl(RosieWinDxgiCapture *c) {
    if (!c || !c->dev) return false;
    if (c->dupl) {
        c->dupl->Release();
        c->dupl = nullptr;
    }
    IDXGIDevice *dxgi_dev = nullptr;
    if (FAILED(c->dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void **>(&dxgi_dev))) || !dxgi_dev) {
        return false;
    }
    IDXGIAdapter *adapter = nullptr;
    HRESULT hr = dxgi_dev->GetParent(__uuidof(IDXGIAdapter), reinterpret_cast<void **>(&adapter));
    dxgi_dev->Release();
    if (FAILED(hr) || !adapter) return false;

    IDXGIOutput *chosen = nullptr;
    if (c->target_dev[0] != '\0') {
        for (UINT idx = 0u; idx < 16u; idx++) {
            IDXGIOutput *cand = nullptr;
            if (FAILED(adapter->EnumOutputs(idx, &cand)) || !cand) break;
            DXGI_OUTPUT_DESC cd;
            memset(&cd, 0, sizeof(cd));
            if (SUCCEEDED(cand->GetDesc(&cd))) {
                char cname[64];
                int n = WideCharToMultiByte(CP_ACP, 0, cd.DeviceName, -1, cname, (int)sizeof(cname), nullptr, nullptr);
                if (n > 0 && _stricmp(cname, c->target_dev) == 0) {
                    chosen = cand;
                    break;
                }
            }
            cand->Release();
        }
    }
    if (!chosen) {
        hr = adapter->EnumOutputs(0, &chosen);
    }
    adapter->Release();
    if (!chosen) return false;
    IDXGIOutput *out0 = chosen;

    DXGI_OUTPUT_DESC odesc;
    memset(&odesc, 0, sizeof(odesc));
    if (SUCCEEDED(out0->GetDesc(&odesc))) {
        c->origin_x = static_cast<int32_t>(odesc.DesktopCoordinates.left);
        c->origin_y = static_cast<int32_t>(odesc.DesktopCoordinates.top);
        c->width    = static_cast<int32_t>(odesc.DesktopCoordinates.right - odesc.DesktopCoordinates.left);
        c->height   = static_cast<int32_t>(odesc.DesktopCoordinates.bottom - odesc.DesktopCoordinates.top);
    }

    IDXGIOutput1 *out1 = nullptr;
    hr = out0->QueryInterface(__uuidof(IDXGIOutput1), reinterpret_cast<void **>(&out1));
    out0->Release();
    if (FAILED(hr) || !out1) return false;

    hr = out1->DuplicateOutput(c->dev, &c->dupl);
    out1->Release();
    return SUCCEEDED(hr) && c->dupl != nullptr;
}

extern "C" RosieWinDxgiCapture *rosie_win_dxgi_capture_create(void) {
    RosieWinDxgiCapture *c = static_cast<RosieWinDxgiCapture *>(calloc(1u, sizeof(*c)));
    if (!c) return nullptr;

    D3D_FEATURE_LEVEL fl = D3D_FEATURE_LEVEL_11_0;
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
                                   nullptr, 0, D3D11_SDK_VERSION, &c->dev, &fl, &c->ctx);
    if (FAILED(hr) || !c->dev || !c->ctx) {
        free(c);
        return nullptr;
    }

    /* Enable D3D11 multithread protection so Media Foundation MFT can share this device safely. */
    ID3D10Multithread *mt = nullptr;
    if (SUCCEEDED(c->dev->QueryInterface(__uuidof(ID3D10Multithread), reinterpret_cast<void **>(&mt))) && mt) {
        mt->SetMultithreadProtected(TRUE);
        mt->Release();
    }

    if (!dxgi_init_dupl(c)) {
        rosie_win_dxgi_capture_destroy(c);
        return nullptr;
    }
    return c;
}

extern "C" void rosie_win_dxgi_capture_destroy(RosieWinDxgiCapture *c) {
    if (!c) return;
    if (c->latest_tex) c->latest_tex->Release();
    if (c->dupl)       c->dupl->Release();
    if (c->ctx)        c->ctx->Release();
    if (c->dev)        c->dev->Release();
    free(c);
}

extern "C" void rosie_win_dxgi_capture_set_output(RosieWinDxgiCapture *c, const char *device_name) {
    if (!c) return;
    const char *want = device_name ? device_name : "";
    if (_stricmp(c->target_dev, want) == 0) return;
    strncpy(c->target_dev, want, sizeof(c->target_dev) - 1u);
    c->target_dev[sizeof(c->target_dev) - 1u] = '\0';
    c->reinit_needed = true;
}

extern "C" bool rosie_win_dxgi_capture_grab_gpu(RosieWinDxgiCapture *c,
                                                RosieGpuFrame       *out,
                                                int32_t             *origin_x_out,
                                                int32_t             *origin_y_out) {
    if (!c || !out || !c->dev || !c->ctx) return false;
    memset(out, 0, sizeof(*out));
    out->dmabuf_fd = -1;

    if (c->reinit_needed) {
        c->reinit_needed = false;
        if (c->latest_tex) {
            c->latest_tex->Release();
            c->latest_tex = nullptr;
        }
        (void)dxgi_init_dupl(c);
    }
    if (!c->dupl && !dxgi_init_dupl(c)) return false;

    DXGI_OUTDUPL_FRAME_INFO info;
    memset(&info, 0, sizeof(info));
    IDXGIResource *res = nullptr;
    /* VBlank-synchronized wait (up to 8 ms = 120 Hz slot) eliminates busy polling & frame beat jitter! */
    HRESULT hr = c->dupl->AcquireNextFrame(8, &info, &res);

    if (hr == DXGI_ERROR_ACCESS_LOST) {
        if (!dxgi_init_dupl(c)) return false;
        hr = c->dupl->AcquireNextFrame(8, &info, &res);
    }

    if (SUCCEEDED(hr) && res) {
        ID3D11Texture2D *tex = nullptr;
        if (SUCCEEDED(res->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void **>(&tex))) && tex) {
            D3D11_TEXTURE2D_DESC td;
            tex->GetDesc(&td);
            if (!c->latest_tex || c->width != static_cast<int32_t>(td.Width) ||
                c->height != static_cast<int32_t>(td.Height)) {
                if (c->latest_tex) {
                    c->latest_tex->Release();
                    c->latest_tex = nullptr;
                }
                D3D11_TEXTURE2D_DESC cd = td;
                cd.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
                cd.MiscFlags = 0;
                cd.Usage     = D3D11_USAGE_DEFAULT;
                cd.CPUAccessFlags = 0;
                if (SUCCEEDED(c->dev->CreateTexture2D(&cd, nullptr, &c->latest_tex))) {
                    c->width  = static_cast<int32_t>(td.Width);
                    c->height = static_cast<int32_t>(td.Height);
                }
            }
            if (c->latest_tex) {
                /* GPU-to-GPU VRAM copy (~0.1 ms), zero CPU readback! */
                c->ctx->CopyResource(c->latest_tex, tex);
                c->frame_seq++;
            }
            tex->Release();
        }
        res->Release();
        c->dupl->ReleaseFrame();
    } else if (hr != DXGI_ERROR_WAIT_TIMEOUT) {
        return false;
    }

    if (!c->latest_tex || c->width <= 0 || c->height <= 0) return false;

    c->dev->AddRef();
    c->latest_tex->AddRef();
    out->kind        = ROSIE_GPU_FRAME_D3D11;
    out->width       = c->width;
    out->height      = c->height;
    out->frame_seq   = c->frame_seq;
    out->gpu_device  = c->dev;
    out->gpu_texture = c->latest_tex;
    out->release     = dxgi_release_gpu_frame;
    if (origin_x_out) *origin_x_out = c->origin_x;
    if (origin_y_out) *origin_y_out = c->origin_y;
    return true;
}
