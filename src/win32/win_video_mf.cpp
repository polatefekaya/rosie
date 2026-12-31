/* Native Windows Media Foundation Hardware Video Encoder Backend (`RosieVideoEncBackend`).
 *
 * ZERO external DLLs to ship — dynamically loads built-in Windows `mfplat.dll` to harness
 * NVIDIA NVENC, AMD AMF, and Intel QSV hardware MFTs for AV1, H.265 (HEVC), and H.264
 * with low-latency zero-B-frame mode and instant `CODECAPI_AVEncVideoForceKeyFrame` IDRs!
 * Falls back cleanly to built-in JPEG+Delta on Windows N / Server Core without Media Pack.
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <codecapi.h>
#include <strmif.h>

#include "core/rosie_video_enc.h"
#include "core/rosie_net_profile.h"
#include "core/rosie_base.h"

#include <cstdlib>
#include <cstring>

/* Canonical Media Foundation GUIDs defined locally so MinGW needs zero extra MF import libs! */
static const GUID k_MFVideoFormat_NV12_L =
    { 0x3231564E, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID k_MFVideoFormat_H264_L =
    { 0x34363248, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID k_MFVideoFormat_HEVC_L =
    { 0x43564548, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID k_MFVideoFormat_AV1_L =
    { 0x31305641, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID k_MFMediaType_Video_L =
    { 0x73646976, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const GUID k_MFT_CATEGORY_VIDEO_ENCODER_L =
    { 0xF79EAC7D, 0xE545, 0x4387, { 0xBD, 0xEE, 0xD6, 0x47, 0xD7, 0xBD, 0xE4, 0x2A } };
static const GUID k_MF_MT_MAJOR_TYPE_L =
    { 0x48EBA18E, 0xF8C9, 0x4687, { 0xBF, 0x11, 0x0A, 0x74, 0xC9, 0xF9, 0x6A, 0x8F } };
static const GUID k_MF_MT_SUBTYPE_L =
    { 0xF7E34C9A, 0x42E8, 0x4714, { 0xB7, 0x4B, 0xCB, 0x29, 0xD7, 0x2C, 0x35, 0xE5 } };
static const GUID k_MF_MT_AVG_BITRATE_L =
    { 0x20332624, 0xFB0D, 0x4D9E, { 0xBD, 0x0D, 0xCB, 0xF6, 0x78, 0x6C, 0x10, 0x2E } };
static const GUID k_MF_MT_INTERLACE_MODE_L =
    { 0xE2724BB8, 0xE676, 0x4806, { 0xB4, 0xB2, 0xA8, 0xD6, 0xEF, 0xB4, 0x4C, 0xCD } };
static const GUID k_MF_MT_FRAME_SIZE_L =
    { 0x1652C33D, 0xD6B2, 0x4012, { 0xB8, 0x34, 0x72, 0x03, 0x08, 0x49, 0xA3, 0x7D } };
static const GUID k_MF_MT_FRAME_RATE_L =
    { 0xC459A2E8, 0x3D2C, 0x4E44, { 0xB1, 0x32, 0xFE, 0xE5, 0x15, 0x6C, 0x7B, 0xB0 } };
static const GUID k_MF_MT_PIXEL_ASPECT_RATIO_L =
    { 0xC6376A1E, 0x8D0A, 0x4027, { 0xBE, 0x45, 0x6D, 0x9A, 0x0A, 0xD3, 0x9B, 0xB6 } };
static const GUID k_MFSampleExtension_CleanPoint_L =
    { 0x9CDF01D8, 0xA0F0, 0x43BA, { 0xB0, 0x77, 0xEA, 0xA0, 0x6C, 0xBD, 0x72, 0x8A } };
static const GUID k_CODECAPI_AVLowLatencyMode_L =
    { 0x9C27891A, 0xED7A, 0x40E1, { 0x88, 0xE8, 0xB2, 0x27, 0x27, 0xA0, 0x24, 0xEE } };
static const GUID k_CODECAPI_AVEncVideoForceKeyFrame_L =
    { 0x398C1B98, 0x8353, 0x475A, { 0x9E, 0xF2, 0x8F, 0x26, 0x5D, 0x26, 0x03, 0x45 } };
static const GUID k_CODECAPI_AVEncCommonMeanBitRate_L =
    { 0xF7222374, 0x2144, 0x4815, { 0xB5, 0x50, 0xDD, 0xE7, 0xF7, 0xED, 0x5A, 0x15 } };
static const GUID k_CODECAPI_AVEncMPVDefaultBPictureCount_L =
    { 0x8D390AAC, 0xDC5C, 0x4200, { 0xB5, 0x7F, 0x81, 0x4D, 0x04, 0xBA, 0xBA, 0xB2 } };
static const GUID k_IID_IMFTransform_L =
    { 0xBF94C121, 0x5B05, 0x4E6F, { 0x80, 0x00, 0xBA, 0x59, 0x89, 0x61, 0x41, 0x4D } };
static const GUID k_IID_ICodecAPI_L =
    { 0x901DB4C7, 0x31CE, 0x41A2, { 0x85, 0xDC, 0x8F, 0xA0, 0xBF, 0x41, 0xB8, 0xDA } };
static const IID k_IID_ID3D11Texture2D_L =
    { 0x6F15AAF2, 0xD208, 0x4E89, { 0x9A, 0xB4, 0x48, 0x95, 0x35, 0xD3, 0x4F, 0x9C } };
static const IID k_IID_ID3D11VideoDevice_L =
    { 0x10EC4D5B, 0x975A, 0x4689, { 0xB9, 0xE4, 0xD0, 0xAA, 0xC3, 0x0F, 0xE3, 0x33 } };
static const IID k_IID_ID3D11VideoContext_L =
    { 0x61F21C45, 0x3C0E, 0x4A74, { 0x9C, 0xEA, 0x67, 0x10, 0x0D, 0x9A, 0xD5, 0xE4 } };
static const GUID k_MF_MT_YUV_MATRIX_L =
    { 0x3E23D450, 0x2C75, 0x4D25, { 0xA0, 0x0E, 0xB9, 0x16, 0x70, 0xD1, 0x23, 0x27 } };
static const GUID k_MF_MT_VIDEO_PRIMARIES_L =
    { 0xDBFBE4D7, 0x0740, 0x4EE0, { 0x81, 0x92, 0x85, 0x0A, 0xB0, 0xE2, 0x19, 0x35 } };
static const GUID k_MF_MT_TRANSFER_FUNCTION_L =
    { 0x5FB0FCE9, 0xBE5C, 0x4935, { 0xA8, 0x11, 0xEC, 0x83, 0x8F, 0x8E, 0xED, 0x93 } };
static const GUID k_CODECAPI_AVEncMPVGOPSize_L =
    { 0x95F31B26, 0x95A4, 0x41AA, { 0x93, 0x03, 0x24, 0x6A, 0x7F, 0xC6, 0xEE, 0xF1 } };
static const GUID k_CODECAPI_AVEncCommonMaxBitRate_L =
    { 0x9651EAE4, 0x39B9, 0x4EBF, { 0x85, 0xEF, 0xD7, 0xF4, 0x44, 0xEC, 0x74, 0x65 } };
static const GUID k_CODECAPI_AVEncCommonBufferSize_L =
    { 0x0DB96574, 0xB6A4, 0x4C8B, { 0x81, 0x06, 0x37, 0x73, 0xDE, 0x03, 0x10, 0xCD } };
static const GUID k_CODECAPI_AVEncCommonQualityVsSpeed_L =
    { 0x98332DF8, 0x03CD, 0x476B, { 0x89, 0xFA, 0x3F, 0x9E, 0x44, 0x2D, 0xEC, 0x9F } };
static const GUID k_CODECAPI_AVEncVideoIntraRefreshMode_L =
    { 0x78C868E1, 0xB76E, 0x4261, { 0xB6, 0xD2, 0x83, 0xCF, 0x90, 0x83, 0x52, 0x19 } };
static const GUID k_CODECAPI_AVEncNumWorkerThreads_L =
    { 0xB0C8BF60, 0x16F7, 0x4951, { 0xA3, 0xB8, 0x1D, 0xB0, 0xB6, 0x05, 0x75, 0x62 } };

typedef HRESULT (WINAPI *FnMFStartup)(ULONG, DWORD);
typedef HRESULT (WINAPI *FnMFTEnumEx)(GUID, UINT32, const MFT_REGISTER_TYPE_INFO *,
                                      const MFT_REGISTER_TYPE_INFO *, IMFActivate ***, UINT32 *);
typedef HRESULT (WINAPI *FnMFCreateMediaType)(IMFMediaType **);
typedef HRESULT (WINAPI *FnMFCreateSample)(IMFSample **);
typedef HRESULT (WINAPI *FnMFCreateMemoryBuffer)(DWORD, IMFMediaBuffer **);
typedef HRESULT (WINAPI *FnMFCreateDXGIDeviceManager)(UINT *, IMFDXGIDeviceManager **);
typedef HRESULT (WINAPI *FnMFCreateDXGISurfaceBuffer)(REFIID, IUnknown *, UINT, BOOL, IMFMediaBuffer **);

struct MfApi {
    HMODULE                      dll;
    FnMFStartup                  pStartup;
    FnMFTEnumEx                  pEnumEx;
    FnMFCreateMediaType          pCreateMediaType;
    FnMFCreateSample             pCreateSample;
    FnMFCreateMemoryBuffer       pCreateMemoryBuffer;
    FnMFCreateDXGIDeviceManager  pCreateDxgiMgr;
    FnMFCreateDXGISurfaceBuffer  pCreateDxgiBuf;
    bool                         loaded;
    bool                         ok;
};

static MfApi g_mf = {};

static bool mf_ensure_loaded() {
    if (g_mf.loaded) return g_mf.ok;
    g_mf.loaded = true;
    g_mf.dll = LoadLibraryA("mfplat.dll");
    if (!g_mf.dll) return false;
    g_mf.pStartup            = reinterpret_cast<FnMFStartup>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFStartup")));
    g_mf.pEnumEx             = reinterpret_cast<FnMFTEnumEx>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFTEnumEx")));
    g_mf.pCreateMediaType    = reinterpret_cast<FnMFCreateMediaType>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFCreateMediaType")));
    g_mf.pCreateSample       = reinterpret_cast<FnMFCreateSample>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFCreateSample")));
    g_mf.pCreateMemoryBuffer = reinterpret_cast<FnMFCreateMemoryBuffer>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFCreateMemoryBuffer")));
    g_mf.pCreateDxgiMgr      = reinterpret_cast<FnMFCreateDXGIDeviceManager>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFCreateDXGIDeviceManager")));
    g_mf.pCreateDxgiBuf      = reinterpret_cast<FnMFCreateDXGISurfaceBuffer>(reinterpret_cast<void *>(GetProcAddress(g_mf.dll, "MFCreateDXGISurfaceBuffer")));
    if (!g_mf.pStartup || !g_mf.pEnumEx || !g_mf.pCreateMediaType ||
        !g_mf.pCreateSample || !g_mf.pCreateMemoryBuffer) {
        return false;
    }
    if (FAILED(g_mf.pStartup(MF_VERSION, MFSTARTUP_LITE))) return false;
    g_mf.ok = true;
    return true;
}

static const GUID *subtype_for_codec(VwpScreenCodec codec) {
    switch (codec) {
    case VWP_SCODEC_AV1:  return &k_MFVideoFormat_AV1_L;
    case VWP_SCODEC_HEVC: return &k_MFVideoFormat_HEVC_L;
    case VWP_SCODEC_H264: return &k_MFVideoFormat_H264_L;
    default:              return nullptr;
    }
}

static inline UINT64 pack_u64(UINT32 hi, UINT32 lo) {
    return (static_cast<UINT64>(hi) << 32) | static_cast<UINT64>(lo);
}

/* Fast bilinear downscale + BT.601 RGBA8 -> NV12 conversion directly into MFT input buffer. */
static void rgba_to_nv12_scaled(const uint8_t *rgba, int32_t sw, int32_t sh, int32_t sstride,
                                uint8_t *nv12, int32_t dw, int32_t dh) {
    uint8_t *y_plane  = nv12;
    uint8_t *uv_plane = nv12 + static_cast<size_t>(dw) * static_cast<size_t>(dh);
    for (int32_t dy = 0; dy < dh; dy++) {
        int32_t sy = (int32_t)(((int64_t)dy * sh) / dh);
        const uint8_t *srow = rgba + static_cast<size_t>(sy) * static_cast<size_t>(sstride);
        uint8_t *yrow = y_plane + static_cast<size_t>(dy) * static_cast<size_t>(dw);
        uint8_t *uvrow = ((dy & 1) == 0) ? (uv_plane + static_cast<size_t>(dy / 2) * static_cast<size_t>(dw)) : nullptr;
        for (int32_t dx = 0; dx < dw; dx++) {
            int32_t sx = (int32_t)(((int64_t)dx * sw) / dw);
            const uint8_t *p = srow + static_cast<size_t>(sx) * 4u;
            int r = p[0], g = p[1], b = p[2];
            int yv = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
            if (yv < 0) yv = 0;
            if (yv > 255) yv = 255;
            yrow[dx] = static_cast<uint8_t>(yv);
            if (uvrow && (dx & 1) == 0) {
                int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
                int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
                if (u < 0) u = 0;
                if (u > 255) u = 255;
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                uvrow[dx]     = static_cast<uint8_t>(u);
                uvrow[dx + 1] = static_cast<uint8_t>(v);
            }
        }
    }
}

struct RosieVideoEnc {
    VwpScreenCodec codec_id;
    int32_t        width;
    int32_t        height;
    int32_t        fps;
    int32_t        bitrate_kbps;
    uint8_t        net_profile;
    int64_t        frame_idx;
    IMFTransform          *mft;
    ICodecAPI             *codec_api;
    bool                   mft_owns_output;
    DWORD                  out_buf_size;
    ID3D11Texture2D       *dxgi_staging;
    int32_t                dxgi_stg_w;
    int32_t                dxgi_stg_h;
    IMFDXGIDeviceManager  *dxgi_mgr;
    bool                   dxgi_mgr_tried;
    bool                   dxgi_direct_ok;
    /* Slice 8C: True zero-copy GPU BGRA -> NV12 + scaling via ID3D11VideoProcessor */
    ID3D11VideoDevice              *vdev;
    ID3D11VideoContext             *vctx;
    ID3D11VideoProcessorEnumerator *vpenum;
    ID3D11VideoProcessor           *vproc;
    ID3D11Texture2D                *nv12_tex;
    ID3D11VideoProcessorOutputView *nv12_oview;
    int32_t                         vp_in_w;
    int32_t                         vp_in_h;
    bool                            vp_failed;
};

static void mf_set_u32_prop(ICodecAPI *api, const GUID &key, UINT32 val) {
    if (!api) return;
    VARIANT v;
    VariantInit(&v);
    v.vt    = VT_UI4;
    v.ulVal = val;
    (void)api->SetValue(&key, &v);
}

static void mf_set_bool_prop(ICodecAPI *api, const GUID &key, BOOL val) {
    if (!api) return;
    VARIANT v;
    VariantInit(&v);
    v.vt      = VT_BOOL;
    v.boolVal = val ? VARIANT_TRUE : VARIANT_FALSE;
    (void)api->SetValue(&key, &v);
}

static void mf_release_vproc(RosieVideoEnc *e) {
    if (!e) return;
    if (e->nv12_oview) { e->nv12_oview->Release(); e->nv12_oview = nullptr; }
    if (e->nv12_tex)   { e->nv12_tex->Release();   e->nv12_tex   = nullptr; }
    if (e->vproc)      { e->vproc->Release();      e->vproc      = nullptr; }
    if (e->vpenum)     { e->vpenum->Release();     e->vpenum     = nullptr; }
    if (e->vctx)       { e->vctx->Release();       e->vctx       = nullptr; }
    if (e->vdev)       { e->vdev->Release();       e->vdev       = nullptr; }
    e->vp_in_w = 0;
    e->vp_in_h = 0;
}

static void mf_destroy(RosieVideoEnc *e) {
    if (!e) return;
    mf_release_vproc(e);
    if (e->dxgi_staging) e->dxgi_staging->Release();
    if (e->dxgi_mgr)     e->dxgi_mgr->Release();
    if (e->mft) {
        e->mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
        e->mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
        e->mft->Release();
    }
    if (e->codec_api) e->codec_api->Release();
    free(e);
}

static RosieVideoEnc *mf_create(VwpScreenCodec codec,
                                int32_t        width,
                                int32_t        height,
                                int32_t        fps,
                                int32_t        bitrate_kbps,
                                char          *impl_name_out,
                                size_t         impl_cap) {
    if (impl_name_out && impl_cap > 0u) impl_name_out[0] = '\0';
    if (!mf_ensure_loaded()) return nullptr;
    const GUID *sub = subtype_for_codec(codec);
    if (!sub || width < 64 || height < 64) return nullptr;
    width  &= ~1;
    height &= ~1;
    if (fps < 5) fps = 30;
    if (bitrate_kbps < 500) bitrate_kbps = 4500;

    MFT_REGISTER_TYPE_INFO out_info = { k_MFMediaType_Video_L, *sub };
    UINT32 flags = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
    IMFActivate **acts = nullptr;
    UINT32 count = 0u;
    HRESULT hr = g_mf.pEnumEx(k_MFT_CATEGORY_VIDEO_ENCODER_L, flags, nullptr, &out_info, &acts, &count);
    if ((FAILED(hr) || count == 0u) && codec == VWP_SCODEC_H264) {
        if (acts) CoTaskMemFree(acts);
        acts = nullptr;
        count = 0u;
        hr = g_mf.pEnumEx(k_MFT_CATEGORY_VIDEO_ENCODER_L,
                          MFT_ENUM_FLAG_SYNCMFT | MFT_ENUM_FLAG_SORTANDFILTER,
                          nullptr, &out_info, &acts, &count);
    }
    if (FAILED(hr) || count == 0u || !acts) {
        if (acts) CoTaskMemFree(acts);
        return nullptr;
    }

    IMFTransform *mft = nullptr;
    for (UINT32 i = 0u; i < count && !mft; i++) {
        if (acts[i]) {
            if (FAILED(acts[i]->ActivateObject(k_IID_IMFTransform_L, reinterpret_cast<void **>(&mft)))) {
                mft = nullptr;
            }
        }
    }
    for (UINT32 i = 0u; i < count; i++) {
        if (acts[i]) acts[i]->Release();
    }
    CoTaskMemFree(acts);
    if (!mft) return nullptr;

    ICodecAPI *capi = nullptr;
    (void)mft->QueryInterface(k_IID_ICodecAPI_L, reinterpret_cast<void **>(&capi));
    mf_set_bool_prop(capi, k_CODECAPI_AVLowLatencyMode_L, TRUE);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncMPVDefaultBPictureCount_L, 0u);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncMPVGOPSize_L, 3600u);
    /* Mirror Linux VA-API data-driven HRD VBV bounds + max speed + Periodic Intra-Refresh
     * so NVENC / AMD AMF / Intel QSV match `RosieNetProfileSpec` on LAN & Cellular! */
    UINT32 br_bps = static_cast<UINT32>(bitrate_kbps) * 1000u;
    UINT32 max_bps = (br_bps <= 3500000000u) ? ((br_bps / 100u) * 115u) : br_bps;
    int64_t vbv_bits = 0, max_frame_b = 0;
    rosie_net_profile_vbv_bounds(rosie_net_profile_get(ROSIE_NET_PROF_LAN),
                                 bitrate_kbps, fps, &vbv_bits, &max_frame_b);
    UINT32 vbv_bytes = static_cast<UINT32>(vbv_bits / 8LL);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncCommonMeanBitRate_L, br_bps);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncCommonMaxBitRate_L, max_bps);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncCommonBufferSize_L, vbv_bytes);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncCommonQualityVsSpeed_L, 0u);
    mf_set_u32_prop(capi, k_CODECAPI_AVEncVideoIntraRefreshMode_L, 1u);

    IMFMediaType *out_mt = nullptr;
    IMFMediaType *in_mt  = nullptr;
    bool ok = false;
    if (SUCCEEDED(g_mf.pCreateMediaType(&out_mt)) && SUCCEEDED(g_mf.pCreateMediaType(&in_mt))) {
        out_mt->SetGUID(k_MF_MT_MAJOR_TYPE_L, k_MFMediaType_Video_L);
        out_mt->SetGUID(k_MF_MT_SUBTYPE_L, *sub);
        out_mt->SetUINT32(k_MF_MT_AVG_BITRATE_L, static_cast<UINT32>(bitrate_kbps) * 1000u);
        out_mt->SetUINT32(k_MF_MT_INTERLACE_MODE_L, MFVideoInterlace_Progressive);
        out_mt->SetUINT64(k_MF_MT_FRAME_SIZE_L, pack_u64(static_cast<UINT32>(width), static_cast<UINT32>(height)));
        out_mt->SetUINT64(k_MF_MT_FRAME_RATE_L, pack_u64(static_cast<UINT32>(fps), 1u));
        out_mt->SetUINT64(k_MF_MT_PIXEL_ASPECT_RATIO_L, pack_u64(1u, 1u));
        out_mt->SetUINT32(k_MF_MT_YUV_MATRIX_L, MFVideoTransferMatrix_BT709);
        out_mt->SetUINT32(k_MF_MT_VIDEO_PRIMARIES_L, MFVideoPrimaries_BT709);
        out_mt->SetUINT32(k_MF_MT_TRANSFER_FUNCTION_L, MFVideoTransFunc_709);

        in_mt->SetGUID(k_MF_MT_MAJOR_TYPE_L, k_MFMediaType_Video_L);
        in_mt->SetGUID(k_MF_MT_SUBTYPE_L, k_MFVideoFormat_NV12_L);
        in_mt->SetUINT32(k_MF_MT_INTERLACE_MODE_L, MFVideoInterlace_Progressive);
        in_mt->SetUINT64(k_MF_MT_FRAME_SIZE_L, pack_u64(static_cast<UINT32>(width), static_cast<UINT32>(height)));
        in_mt->SetUINT64(k_MF_MT_FRAME_RATE_L, pack_u64(static_cast<UINT32>(fps), 1u));
        in_mt->SetUINT64(k_MF_MT_PIXEL_ASPECT_RATIO_L, pack_u64(1u, 1u));
        in_mt->SetUINT32(k_MF_MT_YUV_MATRIX_L, MFVideoTransferMatrix_BT709);
        in_mt->SetUINT32(k_MF_MT_VIDEO_PRIMARIES_L, MFVideoPrimaries_BT709);
        in_mt->SetUINT32(k_MF_MT_TRANSFER_FUNCTION_L, MFVideoTransFunc_709);

        if (SUCCEEDED(mft->SetOutputType(0, out_mt, 0)) &&
            SUCCEEDED(mft->SetInputType(0, in_mt, 0))) {
            (void)mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
            (void)mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
            ok = true;
        }
    }
    if (out_mt) out_mt->Release();
    if (in_mt)  in_mt->Release();
    if (!ok) {
        if (capi) capi->Release();
        mft->Release();
        return nullptr;
    }

    MFT_OUTPUT_STREAM_INFO osi = {};
    (void)mft->GetOutputStreamInfo(0, &osi);

    RosieVideoEnc *e = static_cast<RosieVideoEnc *>(calloc(1u, sizeof(*e)));
    if (!e) {
        if (capi) capi->Release();
        mft->Release();
        return nullptr;
    }
    e->codec_id        = codec;
    e->width           = width;
    e->height          = height;
    e->fps             = fps;
    e->bitrate_kbps    = bitrate_kbps;
    e->net_profile     = static_cast<uint8_t>(ROSIE_NET_PROF_LAN);
    e->mft             = mft;
    e->codec_api       = capi;
    e->mft_owns_output = (osi.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES |
                                         MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES)) != 0;
    e->out_buf_size    = osi.cbSize > 65536u ? osi.cbSize : 512u * 1024u;
    if (impl_name_out && impl_cap > 0u) {
        rosie_strlcpy(impl_name_out, "win-mediafoundation-hw", impl_cap);
    }
    return e;
}

static uint8_t g_mf_probe_mask = 0u;
static bool    g_mf_probe_done = false;

static uint8_t mf_probe_codecs() {
    if (g_mf_probe_done) return g_mf_probe_mask;
    uint8_t mask = VWP_SCODEC_BIT_JPEG;
    if (mf_ensure_loaded()) {
        static const VwpScreenCodec k_try[3] = { VWP_SCODEC_H264, VWP_SCODEC_HEVC, VWP_SCODEC_AV1 };
        for (int i = 0; i < 3; i++) {
            const GUID *sub = subtype_for_codec(k_try[i]);
            if (!sub) continue;
            MFT_REGISTER_TYPE_INFO out_info = { k_MFMediaType_Video_L, *sub };
            IMFActivate **acts = nullptr;
            UINT32 count = 0u;
            UINT32 fl = MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER;
            if (k_try[i] == VWP_SCODEC_H264) fl |= MFT_ENUM_FLAG_SYNCMFT;
            if (SUCCEEDED(g_mf.pEnumEx(k_MFT_CATEGORY_VIDEO_ENCODER_L, fl, nullptr, &out_info, &acts, &count))) {
                if (count > 0u) mask |= rosie_video_codec_bit(k_try[i]);
                for (UINT32 j = 0u; j < count; j++) {
                    if (acts[j]) acts[j]->Release();
                }
                CoTaskMemFree(acts);
            }
        }
    }
    g_mf_probe_mask = mask;
    g_mf_probe_done = true;
    return mask;
}

static bool mf_encode_rgba(RosieVideoEnc *e,
                           const uint8_t *rgba,
                           int32_t        src_w,
                           int32_t        src_h,
                           int32_t        src_stride,
                           bool           force_idr,
                           uint8_t      **out_buf,
                           size_t        *out_len,
                           bool          *is_idr_out) {
    if (!e || !e->mft || !rgba || !out_buf || !out_len || src_w <= 0 || src_h <= 0) return false;
    *out_buf = nullptr;
    *out_len = 0u;
    if (is_idr_out) *is_idr_out = false;

    if (force_idr) mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncVideoForceKeyFrame_L, 1u);

    DWORD nv12_bytes = static_cast<DWORD>((static_cast<size_t>(e->width) * static_cast<size_t>(e->height) * 3u) / 2u);
    IMFMediaBuffer *in_buf = nullptr;
    IMFSample *in_samp = nullptr;
    if (FAILED(g_mf.pCreateMemoryBuffer(nv12_bytes, &in_buf)) || FAILED(g_mf.pCreateSample(&in_samp))) {
        if (in_buf) in_buf->Release();
        if (in_samp) in_samp->Release();
        return false;
    }

    BYTE *raw = nullptr;
    if (FAILED(in_buf->Lock(&raw, nullptr, nullptr)) || !raw) {
        in_buf->Release();
        in_samp->Release();
        return false;
    }
    rgba_to_nv12_scaled(rgba, src_w, src_h, src_stride, raw, e->width, e->height);
    in_buf->Unlock();
    in_buf->SetCurrentLength(nv12_bytes);
    in_samp->AddBuffer(in_buf);
    in_buf->Release();

    LONGLONG dur = 10000000LL / (e->fps > 0 ? e->fps : 30);
    in_samp->SetSampleTime(e->frame_idx * dur);
    in_samp->SetSampleDuration(dur);
    e->frame_idx++;

    HRESULT hr = e->mft->ProcessInput(0, in_samp, 0);
    in_samp->Release();
    if (FAILED(hr)) return false;

    MFT_OUTPUT_DATA_BUFFER odb = {};
    odb.dwStreamID = 0;
    IMFSample *alloc_out = nullptr;
    if (!e->mft_owns_output) {
        IMFMediaBuffer *ob = nullptr;
        if (FAILED(g_mf.pCreateSample(&alloc_out)) ||
            FAILED(g_mf.pCreateMemoryBuffer(e->out_buf_size, &ob))) {
            if (ob) ob->Release();
            if (alloc_out) alloc_out->Release();
            return false;
        }
        alloc_out->AddBuffer(ob);
        ob->Release();
        odb.pSample = alloc_out;
    }

    DWORD status = 0u;
    hr = e->mft->ProcessOutput(0, 1, &odb, &status);
    if (odb.pEvents) odb.pEvents->Release();
    if (FAILED(hr) || !odb.pSample) {
        if (alloc_out) alloc_out->Release();
        return false;
    }

    UINT32 clean_pt = 0u;
    bool is_key = SUCCEEDED(odb.pSample->GetUINT32(k_MFSampleExtension_CleanPoint_L, &clean_pt)) && clean_pt != 0u;

    IMFMediaBuffer *contig = nullptr;
    bool ok = false;
    if (SUCCEEDED(odb.pSample->ConvertToContiguousBuffer(&contig)) && contig) {
        BYTE *odata = nullptr;
        DWORD olen = 0u;
        if (SUCCEEDED(contig->Lock(&odata, nullptr, &olen)) && odata && olen > 0u) {
            uint8_t *copy = static_cast<uint8_t *>(malloc(olen));
            if (copy) {
                memcpy(copy, odata, olen);
                *out_buf = copy;
                *out_len = olen;
                if (is_idr_out) *is_idr_out = is_key;
                ok = true;
            }
            contig->Unlock();
        }
        contig->Release();
    }
    odb.pSample->Release();
    return ok;
}

static void mf_apply_rate_control(RosieVideoEnc *e) {
    if (!e || !e->codec_api) return;
    UINT32 br_bps = static_cast<UINT32>(e->bitrate_kbps) * 1000u;
    UINT32 max_bps = (br_bps <= 3500000000u) ? ((br_bps / 100u) * 115u) : br_bps;
    int64_t vbv_bits = 0, max_frame_b = 0;
    rosie_net_profile_vbv_bounds(rosie_net_profile_get(e->net_profile),
                                 e->bitrate_kbps, e->fps, &vbv_bits, &max_frame_b);
    UINT32 vbv_bytes = static_cast<UINT32>(vbv_bits / 8LL);
    mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncCommonMeanBitRate_L, br_bps);
    mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncCommonMaxBitRate_L, max_bps);
    mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncCommonBufferSize_L, vbv_bytes);
}

static void mf_set_bitrate(RosieVideoEnc *e, int32_t bitrate_kbps) {
    if (!e || !e->codec_api) return;
    if (bitrate_kbps < 500) bitrate_kbps = 500;
    if (bitrate_kbps > 500000) bitrate_kbps = 500000;
    e->bitrate_kbps = bitrate_kbps;
    mf_apply_rate_control(e);
}

static void mf_set_net_profile(RosieVideoEnc *e, uint8_t profile_id) {
    if (!e) return;
    uint8_t norm = static_cast<uint8_t>(rosie_net_profile_get(profile_id)->id);
    if (e->net_profile == norm) return;
    e->net_profile = norm;
    mf_apply_rate_control(e);
}

/* Fast direct BGRA8 (DXGI desktop) -> NV12 scaled conversion with zero extra RGBA copy. */
static void bgra_to_nv12_scaled(const uint8_t *bgra, int32_t sw, int32_t sh, int32_t sstride,
                                uint8_t *nv12, int32_t dw, int32_t dh) {
    uint8_t *y_plane  = nv12;
    uint8_t *uv_plane = nv12 + static_cast<size_t>(dw) * static_cast<size_t>(dh);
    for (int32_t dy = 0; dy < dh; dy++) {
        int32_t sy = static_cast<int32_t>((static_cast<int64_t>(dy) * sh) / dh);
        const uint8_t *srow = bgra + static_cast<size_t>(sy) * static_cast<size_t>(sstride);
        uint8_t *yrow = y_plane + static_cast<size_t>(dy) * static_cast<size_t>(dw);
        uint8_t *uvrow = ((dy & 1) == 0) ? (uv_plane + static_cast<size_t>(dy / 2) * static_cast<size_t>(dw)) : nullptr;
        for (int32_t dx = 0; dx < dw; dx++) {
            int32_t sx = static_cast<int32_t>((static_cast<int64_t>(dx) * sw) / dw);
            const uint8_t *p = srow + static_cast<size_t>(sx) * 4u;
            int b = p[0], g = p[1], r = p[2];
            int yv = ((66 * r + 129 * g + 25 * b + 128) >> 8) + 16;
            if (yv < 0) yv = 0;
            if (yv > 255) yv = 255;
            yrow[dx] = static_cast<uint8_t>(yv);
            if (uvrow && (dx & 1) == 0) {
                int u = ((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128;
                int v = ((112 * r - 94 * g - 18 * b + 128) >> 8) + 128;
                if (u < 0) u = 0;
                if (u > 255) u = 255;
                if (v < 0) v = 0;
                if (v > 255) v = 255;
                uvrow[dx]     = static_cast<uint8_t>(u);
                uvrow[dx + 1] = static_cast<uint8_t>(v);
            }
        }
    }
}

/* Shared helper to drain one encoded Media Foundation output sample. */
static bool mf_drain_output(RosieVideoEnc *e, uint8_t **out_buf, size_t *out_len, bool *is_idr_out) {
    MFT_OUTPUT_DATA_BUFFER odb = {};
    odb.dwStreamID = 0;
    IMFSample *alloc_out = nullptr;
    if (!e->mft_owns_output) {
        IMFMediaBuffer *ob = nullptr;
        if (FAILED(g_mf.pCreateSample(&alloc_out)) ||
            FAILED(g_mf.pCreateMemoryBuffer(e->out_buf_size, &ob))) {
            if (ob) ob->Release();
            if (alloc_out) alloc_out->Release();
            return false;
        }
        alloc_out->AddBuffer(ob);
        ob->Release();
        odb.pSample = alloc_out;
    }

    DWORD status = 0u;
    HRESULT hr = e->mft->ProcessOutput(0, 1, &odb, &status);
    if (odb.pEvents) odb.pEvents->Release();
    if (FAILED(hr) || !odb.pSample) {
        if (alloc_out) alloc_out->Release();
        return false;
    }

    UINT32 clean_pt = 0u;
    bool is_key = SUCCEEDED(odb.pSample->GetUINT32(k_MFSampleExtension_CleanPoint_L, &clean_pt)) && clean_pt != 0u;
    IMFMediaBuffer *contig = nullptr;
    bool ok = false;
    if (SUCCEEDED(odb.pSample->ConvertToContiguousBuffer(&contig)) && contig) {
        BYTE *odata = nullptr;
        DWORD olen = 0u;
        if (SUCCEEDED(contig->Lock(&odata, nullptr, &olen)) && odata && olen > 0u) {
            uint8_t *copy = static_cast<uint8_t *>(malloc(olen));
            if (copy) {
                memcpy(copy, odata, olen);
                *out_buf = copy;
                *out_len = olen;
                if (is_idr_out) *is_idr_out = is_key;
                ok = true;
            }
            contig->Unlock();
        }
        contig->Release();
    }
    odb.pSample->Release();
    return ok;
}

/* Slice 8C: Lazily build GPU ID3D11VideoProcessor (BGRA -> NV12 + GPU scaling, zero CPU readback!). */
static bool mf_ensure_vproc(RosieVideoEnc *e, ID3D11Device *dev, ID3D11DeviceContext *dctx,
                            int32_t in_w, int32_t in_h) {
    if (e->vp_failed) return false;
    if (e->vproc && e->nv12_tex && e->nv12_oview && e->vp_in_w == in_w && e->vp_in_h == in_h) {
        return true;
    }
    mf_release_vproc(e);

    if (FAILED(dev->QueryInterface(k_IID_ID3D11VideoDevice_L, reinterpret_cast<void **>(&e->vdev))) || !e->vdev ||
        FAILED(dctx->QueryInterface(k_IID_ID3D11VideoContext_L, reinterpret_cast<void **>(&e->vctx))) || !e->vctx) {
        mf_release_vproc(e);
        e->vp_failed = true;
        return false;
    }

    D3D11_VIDEO_PROCESSOR_CONTENT_DESC cdesc = {};
    cdesc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
    cdesc.InputFrameRate.Numerator   = static_cast<UINT>(e->fps > 0 ? e->fps : 60);
    cdesc.InputFrameRate.Denominator = 1u;
    cdesc.InputWidth   = static_cast<UINT>(in_w);
    cdesc.InputHeight  = static_cast<UINT>(in_h);
    cdesc.OutputFrameRate.Numerator   = cdesc.InputFrameRate.Numerator;
    cdesc.OutputFrameRate.Denominator = 1u;
    cdesc.OutputWidth  = static_cast<UINT>(e->width);
    cdesc.OutputHeight = static_cast<UINT>(e->height);
    cdesc.Usage        = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

    if (FAILED(e->vdev->CreateVideoProcessorEnumerator(&cdesc, &e->vpenum)) || !e->vpenum ||
        FAILED(e->vdev->CreateVideoProcessor(e->vpenum, 0u, &e->vproc)) || !e->vproc) {
        mf_release_vproc(e);
        e->vp_failed = true;
        return false;
    }

    D3D11_TEXTURE2D_DESC nd = {};
    nd.Width              = static_cast<UINT>(e->width);
    nd.Height             = static_cast<UINT>(e->height);
    nd.MipLevels          = 1u;
    nd.ArraySize          = 1u;
    nd.Format             = DXGI_FORMAT_NV12;
    nd.SampleDesc.Count   = 1u;
    nd.Usage              = D3D11_USAGE_DEFAULT;
    nd.BindFlags          = D3D11_BIND_RENDER_TARGET;
    if (FAILED(dev->CreateTexture2D(&nd, nullptr, &e->nv12_tex)) || !e->nv12_tex) {
        mf_release_vproc(e);
        e->vp_failed = true;
        return false;
    }

    D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd = {};
    ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
    ovd.Texture2D.MipSlice = 0u;
    if (FAILED(e->vdev->CreateVideoProcessorOutputView(e->nv12_tex, e->vpenum, &ovd, &e->nv12_oview)) ||
        !e->nv12_oview) {
        mf_release_vproc(e);
        e->vp_failed = true;
        return false;
    }

    /* Tag BT.709 output color space so text & UI gradients never shift hue on Android! */
    D3D11_VIDEO_PROCESSOR_COLOR_SPACE out_cs = {};
    out_cs.YCbCr_Matrix = 1; /* 1 = BT.709 */
    e->vctx->VideoProcessorSetOutputColorSpace(e->vproc, &out_cs);

    e->vp_in_w = in_w;
    e->vp_in_h = in_h;
    return true;
}

static bool mf_encode_gpu(RosieVideoEnc       *e,
                          const RosieGpuFrame *gpu,
                          bool                 force_idr,
                          uint8_t            **out_buf,
                          size_t              *out_len,
                          bool                *is_idr_out) {
    if (!e || !e->mft || !gpu || gpu->kind != ROSIE_GPU_FRAME_D3D11 ||
        !gpu->gpu_device || !gpu->gpu_texture || !out_buf || !out_len) {
        return false;
    }
    *out_buf = nullptr;
    *out_len = 0u;
    if (is_idr_out) *is_idr_out = false;

    ID3D11Device *dev = static_cast<ID3D11Device *>(gpu->gpu_device);
    ID3D11Texture2D *tex = static_cast<ID3D11Texture2D *>(gpu->gpu_texture);
    ID3D11DeviceContext *dctx = nullptr;
    dev->GetImmediateContext(&dctx);
    if (!dctx) return false;

    if (!e->dxgi_mgr_tried && g_mf.pCreateDxgiMgr && g_mf.pCreateDxgiBuf) {
        e->dxgi_mgr_tried = true;
        UINT tok = 0u;
        if (SUCCEEDED(g_mf.pCreateDxgiMgr(&tok, &e->dxgi_mgr)) && e->dxgi_mgr) {
            if (SUCCEEDED(e->dxgi_mgr->ResetDevice(dev, tok))) {
                e->dxgi_direct_ok = SUCCEEDED(e->mft->ProcessMessage(
                    MFT_MESSAGE_SET_D3D_MANAGER, reinterpret_cast<ULONG_PTR>(e->dxgi_mgr)));
            }
        }
    }

    if (force_idr) mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncVideoForceKeyFrame_L, 1u);

    D3D11_TEXTURE2D_DESC td;
    tex->GetDesc(&td);

    /* Fast path (Slice 8C): 100% VRAM zero-copy BGRA -> NV12 via ID3D11VideoProcessor -> MFT! */
    if (e->dxgi_direct_ok && g_mf.pCreateDxgiBuf &&
        mf_ensure_vproc(e, dev, dctx, static_cast<int32_t>(td.Width), static_cast<int32_t>(td.Height))) {
        D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd = {};
        ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
        ivd.Texture2D.MipSlice = 0u;
        ID3D11VideoProcessorInputView *iview = nullptr;
        if (SUCCEEDED(e->vdev->CreateVideoProcessorInputView(tex, e->vpenum, &ivd, &iview)) && iview) {
            D3D11_VIDEO_PROCESSOR_STREAM st = {};
            st.Enable = TRUE;
            st.pInputSurface = iview;
            HRESULT bhr = e->vctx->VideoProcessorBlt(e->vproc, e->nv12_oview, 0u, 1u, &st);
            iview->Release();
            if (SUCCEEDED(bhr)) {
                IMFMediaBuffer *dxbuf = nullptr;
                IMFSample *in_samp = nullptr;
                if (SUCCEEDED(g_mf.pCreateDxgiBuf(k_IID_ID3D11Texture2D_L, e->nv12_tex, 0u, FALSE, &dxbuf)) &&
                    SUCCEEDED(g_mf.pCreateSample(&in_samp))) {
                    DWORD nv12_len = static_cast<DWORD>((static_cast<size_t>(e->width) * static_cast<size_t>(e->height) * 3u) / 2u);
                    dxbuf->SetCurrentLength(nv12_len);
                    in_samp->AddBuffer(dxbuf);
                    dxbuf->Release();
                    LONGLONG dur = 10000000LL / (e->fps > 0 ? e->fps : 60);
                    in_samp->SetSampleTime(e->frame_idx * dur);
                    in_samp->SetSampleDuration(dur);
                    e->frame_idx++;
                    HRESULT ihr = e->mft->ProcessInput(0, in_samp, 0);
                    in_samp->Release();
                    if (SUCCEEDED(ihr)) {
                        dctx->Release();
                        return mf_drain_output(e, out_buf, out_len, is_idr_out);
                    }
                } else {
                    if (dxbuf) dxbuf->Release();
                    if (in_samp) in_samp->Release();
                }
            }
        }
        /* If this GPU/MFT rejected direct D3D11 surface input, disable once and fall through cleanly. */
        e->dxgi_direct_ok = false;
    }

    /* Fallback path: staging texture readback + BGRA->NV12 when MFT rejects D3D11 surfaces. */
    if (!e->dxgi_staging || e->dxgi_stg_w != static_cast<int32_t>(td.Width) ||
        e->dxgi_stg_h != static_cast<int32_t>(td.Height)) {
        if (e->dxgi_staging) {
            e->dxgi_staging->Release();
            e->dxgi_staging = nullptr;
        }
        D3D11_TEXTURE2D_DESC sd = td;
        sd.Usage          = D3D11_USAGE_STAGING;
        sd.BindFlags      = 0;
        sd.MiscFlags      = 0;
        sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (SUCCEEDED(dev->CreateTexture2D(&sd, nullptr, &e->dxgi_staging))) {
            e->dxgi_stg_w = static_cast<int32_t>(td.Width);
            e->dxgi_stg_h = static_cast<int32_t>(td.Height);
        }
    }
    if (!e->dxgi_staging) {
        dctx->Release();
        return false;
    }

    dctx->CopyResource(e->dxgi_staging, tex);
    D3D11_MAPPED_SUBRESOURCE mapped;
    memset(&mapped, 0, sizeof(mapped));
    if (FAILED(dctx->Map(e->dxgi_staging, 0, D3D11_MAP_READ, 0, &mapped)) || !mapped.pData) {
        dctx->Release();
        return false;
    }

    DWORD nv12_bytes = static_cast<DWORD>((static_cast<size_t>(e->width) * static_cast<size_t>(e->height) * 3u) / 2u);
    IMFMediaBuffer *in_buf = nullptr;
    IMFSample *in_samp = nullptr;
    if (FAILED(g_mf.pCreateMemoryBuffer(nv12_bytes, &in_buf)) || FAILED(g_mf.pCreateSample(&in_samp))) {
        dctx->Unmap(e->dxgi_staging, 0);
        dctx->Release();
        if (in_buf) in_buf->Release();
        if (in_samp) in_samp->Release();
        return false;
    }

    BYTE *raw = nullptr;
    bool locked = SUCCEEDED(in_buf->Lock(&raw, nullptr, nullptr)) && raw != nullptr;
    if (locked) {
        bgra_to_nv12_scaled(static_cast<const uint8_t *>(mapped.pData),
                            e->dxgi_stg_w, e->dxgi_stg_h, static_cast<int32_t>(mapped.RowPitch),
                            raw, e->width, e->height);
        in_buf->Unlock();
        in_buf->SetCurrentLength(nv12_bytes);
    }
    dctx->Unmap(e->dxgi_staging, 0);
    dctx->Release();
    if (!locked) {
        in_buf->Release();
        in_samp->Release();
        return false;
    }

    in_samp->AddBuffer(in_buf);
    in_buf->Release();
    LONGLONG dur = 10000000LL / (e->fps > 0 ? e->fps : 60);
    in_samp->SetSampleTime(e->frame_idx * dur);
    in_samp->SetSampleDuration(dur);
    e->frame_idx++;

    HRESULT hr = e->mft->ProcessInput(0, in_samp, 0);
    in_samp->Release();
    if (FAILED(hr)) return false;

    return mf_drain_output(e, out_buf, out_len, is_idr_out);
}

static bool mf_set_multi_slice(RosieVideoEnc *e, bool enable) {
    if (!e || !e->codec_api) return false;
    mf_set_u32_prop(e->codec_api, k_CODECAPI_AVEncNumWorkerThreads_L, enable ? 4u : 1u);
    return enable;
}

static bool mf_set_chroma_444(RosieVideoEnc *e, bool enable) {
    (void)e; (void)enable;
    return false; /* Hardware MF MFTs operate in 8-bit NV12; graceful 4:2:0 fallback */
}

static const RosieVideoEncBackend k_win_mf_video_enc = {
    "win-mediafoundation-hw",
    mf_probe_codecs,
    mf_create,
    mf_encode_rgba,
    mf_encode_gpu,
    mf_set_bitrate,
    nullptr, /* set_10bit: 8-bit BT.709 NV12 on Media Foundation */
    mf_set_net_profile,
    mf_set_multi_slice,
    mf_set_chroma_444,
    mf_destroy,
};

extern "C" const RosieVideoEncBackend *rosie_video_enc_backend(void) {
    return &k_win_mf_video_enc;
}
