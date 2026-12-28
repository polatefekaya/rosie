/* Native Windows WASAPI microphone capture & device enumeration in strict C17 (COBJMACROS, zero C++).
 *
 * Supports selecting ANY active Windows capture endpoint by friendly name (e.g. USB mic,
 * headset mic, Voicemeeter, Elgato Wave Link) or automatically using Windows' default mic,
 * with event-driven shared-mode capture and linear 16 kHz mono F32 resampling.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN

#include "win_audio.h"
#include "win_gpu.h"

#include "core/rosie_base.h"

#include <audioclient.h>
#include <ctype.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propsys.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* Explicit GUID & PROPERTYKEY definitions so MinGW-w64 & MSVC link identically with zero extra libs. */
static const CLSID kCLSID_MMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}
};
static const IID kIID_IMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}
};
static const IID kIID_IAudioClient = {
    0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}
};
static const IID kIID_IAudioCaptureClient = {
    0xC8ADBD64, 0xE71E, 0x48A0, {0xA4, 0xDE, 0x18, 0x5C, 0x39, 0x5C, 0xD3, 0x17}
};
static const GUID kKSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}
};
/* PKEY_Device_FriendlyName = {A45C254E-DF1C-4EFD-8020-67D146A850E0}, pid 14 */
static const PROPERTYKEY kPKEY_Device_FriendlyName = {
    {0xA45C254E, 0xDF1C, 0x4EFD, {0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0}},
    14
};

struct RosieWinAudio {
    char            device_name[128];
    RosieWinAudioCb cb;
    void           *userdata;
    HANDLE          thread;
    HANDLE          stop_event;
    atomic_bool     running;
};

static bool str_contains_ci(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static bool get_device_friendly_name_utf8(IMMDevice *dev, char *out, size_t cap) {
    if (!dev || !out || cap == 0) return false;
    out[0] = '\0';
    IPropertyStore *props = NULL;
    if (FAILED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) || !props) return false;

    PROPVARIANT pv;
    PropVariantInit(&pv);
    bool ok = false;
    if (SUCCEEDED(IPropertyStore_GetValue(props, &kPKEY_Device_FriendlyName, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal) {
            int n = WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, out, (int)cap, NULL, NULL);
            ok = (n > 1);
        }
        PropVariantClear(&pv);
    }
    IPropertyStore_Release(props);
    return ok;
}

size_t rosie_win_audio_list_devices(RosieWinMicInfo *out, size_t max_out) {
    if (!out || max_out == 0) return 0;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool com_inited = SUCCEEDED(hr);

    size_t count = 0;
    IMMDeviceEnumerator *enumerator = NULL;
    IMMDeviceCollection *coll       = NULL;

    if (SUCCEEDED(CoCreateInstance(&kCLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                   &kIID_IMMDeviceEnumerator, (void **)&enumerator)) && enumerator) {
        if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eCapture, DEVICE_STATE_ACTIVE, &coll)) && coll) {
            UINT n_dev = 0;
            IMMDeviceCollection_GetCount(coll, &n_dev);
            for (UINT i = 0; i < n_dev && count < max_out; i++) {
                IMMDevice *dev = NULL;
                if (SUCCEEDED(IMMDeviceCollection_Item(coll, i, &dev)) && dev) {
                    if (get_device_friendly_name_utf8(dev, out[count].name, sizeof(out[count].name))) {
                        count++;
                    }
                    IMMDevice_Release(dev);
                }
            }
            IMMDeviceCollection_Release(coll);
        }
        IMMDeviceEnumerator_Release(enumerator);
    }

    if (com_inited) CoUninitialize();
    return count;
}

static IMMDevice *open_preferred_capture_device(IMMDeviceEnumerator *enumerator, const char *want_name) {
    if (want_name && *want_name) {
        IMMDeviceCollection *coll = NULL;
        if (SUCCEEDED(IMMDeviceEnumerator_EnumAudioEndpoints(enumerator, eCapture, DEVICE_STATE_ACTIVE, &coll)) && coll) {
            UINT n_dev = 0;
            IMMDeviceCollection_GetCount(coll, &n_dev);
            IMMDevice *match = NULL;
            for (UINT i = 0; i < n_dev && !match; i++) {
                IMMDevice *dev = NULL;
                if (SUCCEEDED(IMMDeviceCollection_Item(coll, i, &dev)) && dev) {
                    char fname[128] = {0};
                    if (get_device_friendly_name_utf8(dev, fname, sizeof(fname)) &&
                        (rosie_str_ieq(fname, want_name) || str_contains_ci(fname, want_name))) {
                        match = dev; /* transfer ownership */
                    } else {
                        IMMDevice_Release(dev);
                    }
                }
            }
            IMMDeviceCollection_Release(coll);
            if (match) return match;
        }
    }

    IMMDevice *def_dev = NULL;
    if (SUCCEEDED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(enumerator, eCapture, eConsole, &def_dev))) {
        return def_dev;
    }
    return NULL;
}

static bool is_ieee_float_format(const WAVEFORMATEX *wf) {
    if (!wf) return false;
    if (wf->wFormatTag == WAVE_FORMAT_IEEE_FLOAT) return true;
    if (wf->wFormatTag == WAVE_FORMAT_EXTENSIBLE && wf->cbSize >= 22) {
        const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)wf;
        return memcmp(&ext->SubFormat, &kKSDATAFORMAT_SUBTYPE_IEEE_FLOAT, sizeof(GUID)) == 0;
    }
    return false;
}

static DWORD WINAPI wasapi_worker(LPVOID arg) {
    RosieWinAudio *a = (RosieWinAudio *)arg;
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool com_inited = SUCCEEDED(hr);

    IMMDeviceEnumerator *enumerator = NULL;
    IMMDevice           *device     = NULL;
    IAudioClient        *client     = NULL;
    IAudioCaptureClient *capture    = NULL;
    WAVEFORMATEX        *mix_fmt    = NULL;
    HANDLE               audio_evt  = NULL;

    hr = CoCreateInstance(&kCLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                          &kIID_IMMDeviceEnumerator, (void **)&enumerator);
    if (FAILED(hr) || !enumerator) goto cleanup;

    device = open_preferred_capture_device(enumerator, a->device_name);
    if (!device) goto cleanup;

    hr = IMMDevice_Activate(device, &kIID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (FAILED(hr) || !client) goto cleanup;

    hr = IAudioClient_GetMixFormat(client, &mix_fmt);
    if (FAILED(hr) || !mix_fmt) goto cleanup;

    REFERENCE_TIME hns_dur = 400000; /* 40 ms in 100-ns units */
    hr = IAudioClient_Initialize(
        client,
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_EVENTCALLBACK,
        hns_dur,
        0,
        mix_fmt,
        NULL
    );
    if (FAILED(hr)) goto cleanup;

    audio_evt = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!audio_evt) goto cleanup;
    hr = IAudioClient_SetEventHandle(client, audio_evt);
    if (FAILED(hr)) goto cleanup;

    hr = IAudioClient_GetService(client, &kIID_IAudioCaptureClient, (void **)&capture);
    if (FAILED(hr) || !capture) goto cleanup;

    hr = IAudioClient_Start(client);
    if (FAILED(hr)) goto cleanup;

    const uint32_t src_rate  = mix_fmt->nSamplesPerSec ? mix_fmt->nSamplesPerSec : 48000;
    const uint16_t n_ch      = mix_fmt->nChannels ? mix_fmt->nChannels : 1;
    const bool     use_float = is_ieee_float_format(mix_fmt);
    const uint16_t bits      = mix_fmt->wBitsPerSample;
    const double   step      = (double)src_rate / (double)ROSIE_WIN_SAMPLE_RATE;

    {
        char opened_name[128] = "Default";
        get_device_friendly_name_utf8(device, opened_name, sizeof(opened_name));
        rosie_win_log("audio: opened WASAPI '%s' (%u Hz, %u ch, %u-bit %s)",
                      opened_name, (unsigned)src_rate, (unsigned)n_ch, (unsigned)bits,
                      use_float ? "float" : "pcm");
    }

    float *mono_buf = NULL;
    size_t mono_cap = 0;
    float *out_buf  = NULL;
    size_t out_cap  = 0;
    double frac_pos = 0.0;
    float  prev_s   = 0.0f;
    /* Per-channel EMA energy so mono XLR/USB interfaces (signal only on Ch0 or Ch1) never lose -6..-12 dB! */
    float  ch_ema[8] = {0};
    /* 1-pole DC blocker (kills USB mic DC offset so waveform & VAD stay rock solid!) */
    float  dc_prev_x = 0.0f;
    float  dc_prev_y = 0.0f;

    HANDLE waits[2] = { a->stop_event, audio_evt };

    while (atomic_load(&a->running)) {
        DWORD w = WaitForMultipleObjects(2, waits, FALSE, 250);
        if (w == WAIT_OBJECT_0 || !atomic_load(&a->running)) break;

        UINT32 pkt_frames = 0;
        while (SUCCEEDED(IAudioCaptureClient_GetNextPacketSize(capture, &pkt_frames)) && pkt_frames > 0) {
            BYTE  *data   = NULL;
            UINT32 frames = 0;
            DWORD  flags  = 0;
            hr = IAudioCaptureClient_GetBuffer(capture, &data, &frames, &flags, NULL, NULL);
            if (FAILED(hr)) break;

            if (frames > mono_cap) {
                mono_cap = frames + 256;
                mono_buf = (float *)realloc(mono_buf, mono_cap * sizeof(float));
            }
            if (mono_buf && frames > 0) {
                bool silent = (flags & AUDCLNT_BUFFERFLAGS_SILENT) != 0 || !data;
                if (silent) {
                    memset(mono_buf, 0, frames * sizeof(float));
                } else {
                    /* Select hottest channel when one channel carries >= 3.5x more energy (mono XLR on stereo interface) */
                    uint16_t track_ch = (n_ch <= 8) ? n_ch : 8;
                    int solo_ch = -1;
                    if (track_ch > 1) {
                        int best_c = 0;
                        float best_e = ch_ema[0], sum_e = 0.0f;
                        for (uint16_t c = 0; c < track_ch; c++) {
                            sum_e += ch_ema[c];
                            if (ch_ema[c] > best_e) { best_e = ch_ema[c]; best_c = (int)c; }
                        }
                        float others_avg = (sum_e - best_e) / (float)(track_ch - 1);
                        if (best_e > 1e-4f && best_e >= others_avg * 3.5f) solo_ch = best_c;
                    }

                    float blk_e[8] = {0};
                    for (UINT32 i = 0; i < frames; i++) {
                        float acc = 0.0f;
                        float chosen = 0.0f;
                        for (uint16_t c = 0; c < n_ch; c++) {
                            float s = 0.0f;
                            size_t idx = (size_t)i * (size_t)n_ch + (size_t)c;
                            if (use_float && bits == 32) {
                                s = ((const float *)data)[idx];
                            } else if (bits == 16) {
                                s = (float)((const int16_t *)data)[idx] / 32768.0f;
                            } else if (bits == 24) {
                                const uint8_t *p3 = data + idx * 3U;
                                int32_t v24 = (int32_t)((uint32_t)p3[0] | ((uint32_t)p3[1] << 8) | ((uint32_t)p3[2] << 16));
                                if (v24 & 0x800000) v24 |= ~0xFFFFFF;
                                s = (float)v24 / 8388608.0f;
                            } else if (bits == 32) {
                                s = (float)((const int32_t *)data)[idx] / 2147483648.0f;
                            }
                            if (c < track_ch) {
                                float aabs = (s < 0.0f) ? -s : s;
                                if (aabs > blk_e[c]) blk_e[c] = aabs;
                            }
                            if ((int)c == solo_ch) chosen = s;
                            acc += s;
                        }
                        float raw_m = (solo_ch >= 0) ? chosen : (acc / (float)n_ch);
                        /* 1-pole DC blocker */
                        float y = raw_m - dc_prev_x + 0.995f * dc_prev_y;
                        dc_prev_x = raw_m;
                        dc_prev_y = y;
                        mono_buf[i] = y;
                    }
                    for (uint16_t c = 0; c < track_ch; c++) {
                        ch_ema[c] = ch_ema[c] * 0.85f + blk_e[c] * 0.15f;
                    }
                }

                if (src_rate == ROSIE_WIN_SAMPLE_RATE) {
                    if (a->cb) a->cb(mono_buf, frames, a->userdata);
                } else {
                    size_t max_out = (size_t)((double)frames / step) + 8;
                    if (max_out > out_cap) {
                        out_cap = max_out + 128;
                        out_buf = (float *)realloc(out_buf, out_cap * sizeof(float));
                    }
                    if (out_buf) {
                        /* Lightweight 3-tap anti-aliasing pre-filter before decimation (e.g. 48 kHz -> 16 kHz)
                         * prevents high-frequency USB mic hiss (> 8 kHz) from aliasing into ASR/wake bands.
                         */
                        if (src_rate > ROSIE_WIN_SAMPLE_RATE && frames >= 3) {
                            float p0 = prev_s;
                            for (UINT32 i = 0; i + 1 < frames; i++) {
                                float cur = mono_buf[i];
                                mono_buf[i] = 0.25f * p0 + 0.50f * cur + 0.25f * mono_buf[i + 1];
                                p0 = cur;
                            }
                            mono_buf[frames - 1] = 0.25f * p0 + 0.75f * mono_buf[frames - 1];
                        }
                        size_t n_out = 0;
                        while (frac_pos < (double)frames && n_out < out_cap) {
                            int idx = (int)frac_pos;
                            float t = (float)(frac_pos - (double)idx);
                            float s0 = (idx <= 0) ? prev_s : mono_buf[idx - 1];
                            float s1 = mono_buf[idx];
                            out_buf[n_out++] = s0 + (s1 - s0) * t;
                            frac_pos += step;
                        }
                        frac_pos -= (double)frames;
                        prev_s = mono_buf[frames - 1];
                        if (n_out > 0 && a->cb) {
                            a->cb(out_buf, n_out, a->userdata);
                        }
                    }
                }
            }

            IAudioCaptureClient_ReleaseBuffer(capture, frames);
            if (!atomic_load(&a->running)) break;
        }
    }

    free(mono_buf);
    free(out_buf);
    IAudioClient_Stop(client);

cleanup:
    if (audio_evt) CloseHandle(audio_evt);
    if (mix_fmt)   CoTaskMemFree(mix_fmt);
    if (capture)   IAudioCaptureClient_Release(capture);
    if (client)    IAudioClient_Release(client);
    if (device)    IMMDevice_Release(device);
    if (enumerator) IMMDeviceEnumerator_Release(enumerator);
    if (com_inited) CoUninitialize();
    return 0;
}

RosieWinAudio *rosie_win_audio_start(const char *device_name, RosieWinAudioCb cb, void *userdata) {
    RosieWinAudio *a = (RosieWinAudio *)calloc(1, sizeof(RosieWinAudio));
    if (!a) return NULL;
    rosie_strlcpy(a->device_name, device_name ? device_name : "", sizeof(a->device_name));
    a->cb         = cb;
    a->userdata   = userdata;
    a->stop_event = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (!a->stop_event) {
        free(a);
        return NULL;
    }
    atomic_init(&a->running, true);
    a->thread = CreateThread(NULL, 0, wasapi_worker, a, 0, NULL);
    if (!a->thread) {
        CloseHandle(a->stop_event);
        free(a);
        return NULL;
    }
    return a;
}

void rosie_win_audio_stop(RosieWinAudio *aud) {
    if (!aud) return;
    atomic_store(&aud->running, false);
    if (aud->stop_event) SetEvent(aud->stop_event);
    if (aud->thread) {
        WaitForSingleObject(aud->thread, INFINITE);
        CloseHandle(aud->thread);
    }
    if (aud->stop_event) CloseHandle(aud->stop_event);
    free(aud);
}
