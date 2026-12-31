/* Native Windows WASAPI Virtual PC Microphone Backend (`src/win32/win_vmic.cpp`).
 *
 * Auto-discovers any installed virtual audio cable render endpoint (VB-Cable "CABLE Input",
 * Virtual Audio Cable, VoiceMeeter Input) via WASAPI `IMMDeviceEnumerator` with ZERO external DLLs,
 * and streams 48 kHz mono/stereo F32 PCM directly into it so Discord, Zoom, OBS, and games immediately
 * receive crystal-clear audio from the paired tablet/phone!
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>
#include <propsys.h>

#include "core/rosie_mic_bridge.h"

#include <cstring>
#include <cwctype>

static const CLSID k_CLSID_MMDeviceEnumerator_VM =
    { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID k_IID_IMMDeviceEnumerator_VM =
    { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID k_IID_IAudioClient_VM =
    { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const IID k_IID_IAudioRenderClient_VM =
    { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const PROPERTYKEY k_PKEY_Device_FriendlyName_VM = {
    { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14
};

struct WinVmicCtx {
    IMMDevice          *dev;
    IAudioClient       *cli;
    IAudioRenderClient *ren;
    WAVEFORMATEX       *wfx;
    UINT32              buf_frames;
    bool                com_inited;
};

static WinVmicCtx g_win_vmic = {};

static bool wcs_contains_ci(const wchar_t *hay, const wchar_t *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = wcslen(needle);
    for (const wchar_t *p = hay; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] && towlower(p[i]) == towlower(needle[i])) i++;
        if (i == nlen) return true;
    }
    return false;
}

static bool win_vmic_is_virtual_cable_name(const wchar_t *name) {
    return wcs_contains_ci(name, L"cable input") ||
           wcs_contains_ci(name, L"vb-audio") ||
           wcs_contains_ci(name, L"virtual audio cable") ||
           wcs_contains_ci(name, L"voicemeeter input") ||
           wcs_contains_ci(name, L"rosie mic");
}

static void win_vmic_close(void *ctx) {
    WinVmicCtx *c = static_cast<WinVmicCtx *>(ctx);
    if (!c) return;
    if (c->cli) { c->cli->Stop(); }
    if (c->ren) { c->ren->Release(); c->ren = nullptr; }
    if (c->cli) { c->cli->Release(); c->cli = nullptr; }
    if (c->wfx) { CoTaskMemFree(c->wfx); c->wfx = nullptr; }
    if (c->dev) { c->dev->Release(); c->dev = nullptr; }
    c->buf_frames = 0u;
}

static bool win_vmic_open(void *ctx, int sample_rate, int channels, const char *device_label) {
    (void)sample_rate; (void)channels; (void)device_label;
    WinVmicCtx *c = static_cast<WinVmicCtx *>(ctx);
    if (!c) return false;
    if (c->ren) return true;

    if (!c->com_inited) {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE) c->com_inited = true;
    }

    IMMDeviceEnumerator *enm = nullptr;
    IMMDeviceCollection *col = nullptr;
    if (FAILED(CoCreateInstance(k_CLSID_MMDeviceEnumerator_VM, nullptr, CLSCTX_ALL,
                                k_IID_IMMDeviceEnumerator_VM, reinterpret_cast<void **>(&enm))) || !enm) {
        return false;
    }
    if (FAILED(enm->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &col)) || !col) {
        enm->Release();
        return false;
    }
    UINT count = 0u;
    (void)col->GetCount(&count);
    for (UINT i = 0u; i < count; i++) {
        IMMDevice *cand = nullptr;
        if (FAILED(col->Item(i, &cand)) || !cand) continue;
        IPropertyStore *ps = nullptr;
        bool matched = false;
        if (SUCCEEDED(cand->OpenPropertyStore(STGM_READ, &ps)) && ps) {
            PROPVARIANT pv;
            PropVariantInit(&pv);
            if (SUCCEEDED(ps->GetValue(k_PKEY_Device_FriendlyName_VM, &pv)) &&
                pv.vt == VT_LPWSTR && pv.pwszVal) {
                matched = win_vmic_is_virtual_cable_name(pv.pwszVal);
            }
            PropVariantClear(&pv);
            ps->Release();
        }
        if (matched) {
            c->dev = cand;
            break;
        }
        cand->Release();
    }
    col->Release();
    enm->Release();
    if (!c->dev) return false;

    if (FAILED(c->dev->Activate(k_IID_IAudioClient_VM, CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&c->cli))) ||
        !c->cli || FAILED(c->cli->GetMixFormat(&c->wfx)) || !c->wfx) {
        win_vmic_close(c);
        return false;
    }
    REFERENCE_TIME hns_dur = 400000; /* 40 ms shared-mode buffer */
    if (FAILED(c->cli->Initialize(AUDCLNT_SHAREMODE_SHARED, 0, hns_dur, 0, c->wfx, nullptr)) ||
        FAILED(c->cli->GetBufferSize(&c->buf_frames)) ||
        FAILED(c->cli->GetService(k_IID_IAudioRenderClient_VM, reinterpret_cast<void **>(&c->ren))) ||
        FAILED(c->cli->Start())) {
        win_vmic_close(c);
        return false;
    }
    return true;
}

static bool win_vmic_write(void *ctx, const float *samples, size_t n_frames) {
    WinVmicCtx *c = static_cast<WinVmicCtx *>(ctx);
    if (!c || !c->cli || !c->ren || !c->wfx || !samples || n_frames == 0u) return false;
    UINT32 pad = 0u;
    if (FAILED(c->cli->GetCurrentPadding(&pad)) || pad >= c->buf_frames) return false;
    UINT32 avail = c->buf_frames - pad;
    UINT32 want = static_cast<UINT32>(n_frames);
    if (want > avail) want = avail;
    if (want == 0u) return false;

    BYTE *dst = nullptr;
    if (FAILED(c->ren->GetBuffer(want, &dst)) || !dst) return false;

    const int ch = c->wfx->nChannels > 0 ? static_cast<int>(c->wfx->nChannels) : 2;
    const bool is_f32 = (c->wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                        (c->wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && c->wfx->wBitsPerSample == 32);
    if (is_f32) {
        float *fp = reinterpret_cast<float *>(dst);
        for (UINT32 i = 0u; i < want; i++) {
            for (int k = 0; k < ch; k++) fp[i * static_cast<UINT32>(ch) + static_cast<UINT32>(k)] = samples[i];
        }
    } else if (c->wfx->wBitsPerSample == 16) {
        int16_t *sp = reinterpret_cast<int16_t *>(dst);
        for (UINT32 i = 0u; i < want; i++) {
            float v = samples[i];
            if (v > 1.0f) v = 1.0f;
            if (v < -1.0f) v = -1.0f;
            int16_t s16 = static_cast<int16_t>(v * 32767.0f);
            for (int k = 0; k < ch; k++) sp[i * static_cast<UINT32>(ch) + static_cast<UINT32>(k)] = s16;
        }
    }
    (void)c->ren->ReleaseBuffer(want, 0);
    return true;
}

static const RosieVirtualMicBackend k_win_vmic_backend = {
    "win-wasapi-virtual-mic",
    win_vmic_open,
    win_vmic_write,
    win_vmic_close,
    &g_win_vmic,
};

extern "C" const RosieVirtualMicBackend *rosie_virtual_mic_backend(void) {
    return &k_win_vmic_backend;
}
