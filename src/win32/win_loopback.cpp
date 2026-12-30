/* Native Windows WASAPI System-Audio Loopback Backend (`RosieLoopbackBackend`).
 *
 * Captures the default Windows audio output device (`AUDCLNT_STREAMFLAGS_LOOPBACK`),
 * downmixes to mono and resamples linearly to 16 kHz F32 with ZERO virtual audio cables
 * and ZERO external libraries! Strictly 0% idle CPU when no listener is subscribed.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <mmreg.h>

#include "core/rosie_loopback.h"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>

static const CLSID k_CLSID_MMDeviceEnumerator_L =
    { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID k_IID_IMMDeviceEnumerator_L =
    { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID k_IID_IAudioClient_L =
    { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const IID k_IID_IAudioCaptureClient_L =
    { 0xC8ADBD64, 0xE71E, 0x48A0, { 0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17 } };

struct RosieLoopbackStream {
    RosieLoopbackSampleCb cb;
    RosieLoopbackHiFiCb   hifi_cb;
    int                   out_rate;
    int                   out_ch;
    void                 *userdata;
    std::atomic<bool>     stop_flag;
    HANDLE                thread;
};

static DWORD WINAPI wasapi_loopback_thread(LPVOID param) {
    RosieLoopbackStream *s = static_cast<RosieLoopbackStream *>(param);
    HRESULT hr_com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    IMMDeviceEnumerator *enm = nullptr;
    IMMDevice           *dev = nullptr;
    IAudioClient        *cli = nullptr;
    IAudioCaptureClient *cap = nullptr;
    WAVEFORMATEX        *wfx = nullptr;

    if (SUCCEEDED(CoCreateInstance(k_CLSID_MMDeviceEnumerator_L, nullptr, CLSCTX_ALL,
                                   k_IID_IMMDeviceEnumerator_L, reinterpret_cast<void **>(&enm))) &&
        SUCCEEDED(enm->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
        SUCCEEDED(dev->Activate(k_IID_IAudioClient_L, CLSCTX_ALL, nullptr, reinterpret_cast<void **>(&cli))) &&
        SUCCEEDED(cli->GetMixFormat(&wfx)) && wfx != nullptr) {

        REFERENCE_TIME hns_dur = 400000; /* 40 ms low-latency buffer */
        if (SUCCEEDED(cli->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK,
                                      hns_dur, 0, wfx, nullptr)) &&
            SUCCEEDED(cli->GetService(k_IID_IAudioCaptureClient_L, reinterpret_cast<void **>(&cap))) &&
            SUCCEEDED(cli->Start())) {

            const int src_rate = wfx->nSamplesPerSec > 0 ? static_cast<int>(wfx->nSamplesPerSec) : 48000;
            const int src_ch   = wfx->nChannels > 0 ? static_cast<int>(wfx->nChannels) : 2;
            const int dst_rate = s->out_rate > 0 ? s->out_rate : ROSIE_LOOPBACK_SAMPLE_RATE;
            const int dst_ch   = (s->out_ch == 2) ? 2 : 1;
            const bool is_f32  = (wfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) ||
                                 (wfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wfx->wBitsPerSample == 32);
            const double step  = static_cast<double>(src_rate) / static_cast<double>(dst_rate);
            double phase       = 0.0;
            float  out_buf[1024];

            while (!s->stop_flag.load()) {
                UINT32 pkt_len = 0u;
                if (FAILED(cap->GetNextPacketSize(&pkt_len))) break;
                if (pkt_len == 0u) {
                    Sleep(4);
                    continue;
                }
                while (pkt_len > 0u && !s->stop_flag.load()) {
                    BYTE  *data = nullptr;
                    UINT32 n_frames = 0u;
                    DWORD  flags = 0u;
                    if (FAILED(cap->GetBuffer(&data, &n_frames, &flags, nullptr, nullptr))) break;

                    bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data;
                    size_t out_n = 0u;
                    const size_t max_frames = (sizeof(out_buf) / sizeof(out_buf[0])) / static_cast<size_t>(dst_ch);
                    while (phase < static_cast<double>(n_frames)) {
                        UINT32 idx = static_cast<UINT32>(phase);
                        if (dst_ch == 2) {
                            float l = 0.0f, r = 0.0f;
                            if (!silent) {
                                if (is_f32) {
                                    const float *fp = reinterpret_cast<const float *>(data) + idx * static_cast<UINT32>(src_ch);
                                    l = fp[0];
                                    r = (src_ch >= 2) ? fp[1] : fp[0];
                                } else if (wfx->wBitsPerSample == 16) {
                                    const int16_t *sp = reinterpret_cast<const int16_t *>(data) + idx * static_cast<UINT32>(src_ch);
                                    l = static_cast<float>(sp[0]) / 32768.0f;
                                    r = (src_ch >= 2) ? (static_cast<float>(sp[1]) / 32768.0f) : l;
                                }
                            }
                            out_buf[out_n * 2u + 0u] = l;
                            out_buf[out_n * 2u + 1u] = r;
                            out_n++;
                        } else {
                            float mono = 0.0f;
                            if (!silent) {
                                if (is_f32) {
                                    const float *fp = reinterpret_cast<const float *>(data) + idx * static_cast<UINT32>(src_ch);
                                    for (int c = 0; c < src_ch; c++) mono += fp[c];
                                    mono /= static_cast<float>(src_ch);
                                } else if (wfx->wBitsPerSample == 16) {
                                    const int16_t *sp = reinterpret_cast<const int16_t *>(data) + idx * static_cast<UINT32>(src_ch);
                                    for (int c = 0; c < src_ch; c++) mono += static_cast<float>(sp[c]) / 32768.0f;
                                    mono /= static_cast<float>(src_ch);
                                }
                            }
                            out_buf[out_n++] = mono;
                        }
                        if (out_n == max_frames) {
                            if (s->hifi_cb) s->hifi_cb(out_buf, out_n, dst_rate, dst_ch, s->userdata);
                            else if (s->cb) s->cb(out_buf, out_n, s->userdata);
                            out_n = 0u;
                        }
                        phase += step;
                    }
                    phase -= static_cast<double>(n_frames);
                    if (phase < 0.0) phase = 0.0;
                    if (out_n > 0u) {
                        if (s->hifi_cb) s->hifi_cb(out_buf, out_n, dst_rate, dst_ch, s->userdata);
                        else if (s->cb) s->cb(out_buf, out_n, s->userdata);
                    }

                    (void)cap->ReleaseBuffer(n_frames);
                    if (FAILED(cap->GetNextPacketSize(&pkt_len))) break;
                }
            }
            (void)cli->Stop();
        }
    }

    if (wfx) CoTaskMemFree(wfx);
    if (cap) cap->Release();
    if (cli) cli->Release();
    if (dev) dev->Release();
    if (enm) enm->Release();
    if (SUCCEEDED(hr_com)) CoUninitialize();
    return 0;
}

static RosieLoopbackStream *win_loopback_start_ex(RosieLoopbackSampleCb cb,
                                                  RosieLoopbackHiFiCb   hifi_cb,
                                                  int                   out_rate,
                                                  int                   out_ch,
                                                  void                 *userdata) {
    if (!cb && !hifi_cb) return nullptr;
    RosieLoopbackStream *s = static_cast<RosieLoopbackStream *>(calloc(1u, sizeof(*s)));
    if (!s) return nullptr;
    s->cb       = cb;
    s->hifi_cb  = hifi_cb;
    s->out_rate = out_rate;
    s->out_ch   = out_ch;
    s->userdata = userdata;
    s->stop_flag.store(false);
    s->thread = CreateThread(nullptr, 0, wasapi_loopback_thread, s, 0, nullptr);
    if (!s->thread) {
        free(s);
        return nullptr;
    }
    return s;
}

static RosieLoopbackStream *win_loopback_start(RosieLoopbackSampleCb cb, void *userdata) {
    return win_loopback_start_ex(cb, nullptr, ROSIE_LOOPBACK_SAMPLE_RATE, 1, userdata);
}

static RosieLoopbackStream *win_loopback_start_hifi(RosieLoopbackHiFiCb cb, void *userdata) {
    return win_loopback_start_ex(nullptr, cb, ROSIE_LOOPBACK_HIFI_RATE, ROSIE_LOOPBACK_HIFI_CH, userdata);
}

static void win_loopback_stop(RosieLoopbackStream *s) {
    if (!s) return;
    s->stop_flag.store(true);
    if (s->thread) {
        WaitForSingleObject(s->thread, 2000);
        CloseHandle(s->thread);
    }
    free(s);
}

static const RosieLoopbackBackend k_win_wasapi_loopback = {
    "win-wasapi-loopback",
    win_loopback_start,
    win_loopback_stop,
    nullptr,
    win_loopback_start_hifi,
};

extern "C" const RosieLoopbackBackend *rosie_loopback_backend(void) {
    return &k_win_wasapi_loopback;
}
