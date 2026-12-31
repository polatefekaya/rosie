/* Rosie for Windows — Native C++17 Direct2D/DirectWrite Setup & Manager (`RosieSetup.exe`).
 *
 * Authentic Rosie Desktop Visual Language:
 *  - Signature Wild Rose 3-color flowing palette (#E3576E Crimson -> #C23870 Berry -> #F58094 Blush)
 *    over deep smoked-obsidian glass (#080A0F) with top specular glass sheen gradients
 *  - True 2x2 Supersampled Anti-Aliasing (SSAA) offscreen D2D render target + grayscale DirectWrite
 *    for razor-smooth curves, pills, switches, and Light/Regular typography on Windows 10/11 & Wine
 *  - Heroic floating monolithic Wild-Rose mascot (exact Catmull-Rom cubic Bezier port of
 *    `mascot_render.c`, ZERO circle/card/box behind it, live cursor parallax & click bloom)
 *  - True GPU/VRAM/RAM detection via dynamic Vulkan (`vulkan-1.dll`) + DXGI 1.1 + GlobalMemoryStatusEx
 *    with a live spring-animated read-only VRAM preset meter
 *  - Clean 4-step wizard (Overview -> Voice & Speech -> Chat & Vision -> Drivers & System) with
 *    directional horizontal glide transitions, model auto-detection, native `.gguf`/folder Browse,
 *    recursive folder creation, `miniz` ZIP extraction, least-privilege UAC, and live TLS 1.3 QR pairing
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <d2d1.h>
#include <dwrite.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>

extern "C" {
#include "core/rosie_base.h"
#include "core/rosie_config.h"
#include "core/rosie_installer_plan.h"
#include "core/rosie_mascot.h"
#include "core/rosie_physics.h"
#include "core/rosie_qr.h"
#include "core/rosie_remote.h"
#include "core/rosie_tls.h"
#include "core/rosie_vdisplay.h"
#include "miniz.h"
}

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static constexpr float WIN_DIP_W  = 840.0f;
static constexpr float WIN_DIP_H  = 560.0f;
static constexpr float LEFT_COL_W = 264.0f;
static constexpr UINT_PTR SETUP_TIMER = 1;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif

/* Signature Wild Rose 3-color flowing palette (exact match to `src/render.c` & `win_gpu.cpp`) */
struct RgbF { float r, g, b; };
static constexpr RgbF kWildRose[3] = {
    { 0.890f, 0.341f, 0.431f }, /* #E3576E Wild Rose Crimson */
    { 0.761f, 0.220f, 0.439f }, /* #C23870 Velvet Berry-Rose */
    { 0.961f, 0.502f, 0.580f }, /* #F58094 Sunlit Petal Blush */
};

static constexpr const char *kLangCodes[4]  = { "en", "tr", "de", "fr" };
static constexpr const char *kLangLabels[4] = { "EN", "TR", "DE", "FR" };

enum SetupPage {
    PAGE_OVERVIEW = 0,
    PAGE_VOICE,
    PAGE_CHAT_VISION,
    PAGE_DRIVERS,
    PAGE_INSTALLING,
    PAGE_DONE,
    PAGE_UNINSTALL
};

enum HitId {
    HIT_NONE = 0,
    HIT_MASCOT,
    HIT_CLOSE,
    HIT_MINIMIZE,
    HIT_NAV_0,
    HIT_NAV_1,
    HIT_NAV_2,
    HIT_NAV_3,
    HIT_BROWSE_DIR,
    HIT_BROWSE_DICT,
    HIT_BROWSE_TTS,
    HIT_BROWSE_CHAT,
    HIT_BROWSE_VISION,
    HIT_PRESET_0,
    HIT_PRESET_1,
    HIT_PRESET_2,
    HIT_LANG_0,
    HIT_LANG_1,
    HIT_LANG_2,
    HIT_LANG_3,
    HIT_DICT_0,
    HIT_DICT_1,
    HIT_DICT_2,
    HIT_TTS_0,
    HIT_TTS_1,
    HIT_TTS_2,
    HIT_TTS_3,
    HIT_CHAT_0,
    HIT_CHAT_1,
    HIT_CHAT_2,
    HIT_CHAT_3,
    HIT_VIS_0,
    HIT_VIS_1,
    HIT_VIS_2,
    HIT_VIS_3,
    HIT_TOG_0,
    HIT_TOG_1,
    HIT_TOG_2,
    HIT_TOG_3,
    HIT_TOG_4,
    HIT_TOG_5,
    HIT_TOG_6,
    HIT_TOG_7,
    HIT_PREV,
    HIT_NEXT,
    HIT_INSTALL,
    HIT_COPY_LINK,
    HIT_COPY_SECRET,
    HIT_COPY_HOSTKEY,
    HIT_LAUNCH,
    HIT_DO_UNINSTALL
};

struct HitBox {
    D2D1_RECT_F rc;
    int         id;
};

struct SetupApp {
    HWND                      hwnd;
    float                     dpi_scale;
    ID2D1Factory             *d2d_fac;
    ID2D1HwndRenderTarget    *rt;
    ID2D1BitmapRenderTarget  *ssaa_rt;   /* True 2x2 supersampled offscreen target (zero jagged pixels!) */
    ID2D1SolidColorBrush     *brush;
    ID2D1LinearGradientBrush *sheen_br;  /* Top specular glass sheen matching desktop `win_gpu.cpp` */
    ID2D1StrokeStyle         *round_stroke;
    IDWriteFactory           *dw_fac;
    wchar_t                   font_family[64];
    IDWriteTextFormat        *fmt_brand;
    IDWriteTextFormat        *fmt_title;
    IDWriteTextFormat        *fmt_label;
    IDWriteTextFormat        *fmt_body;
    IDWriteTextFormat        *fmt_small;
    IDWriteTextFormat        *fmt_caption;
    IDWriteTextFormat        *fmt_mono;

    SetupPage                 page;
    RosieHostHardware         hw;
    RosieInstallPlan          plan;
    RosieMascotEngine         mascot;
    int                       lang_idx;
    int                       hover_id;
    int                       press_id;
    float                     mouse_x_dip;
    float                     mouse_y_dip;
    HitBox                    hits[56];
    int                       hit_count;

    /* High-precision spring physics & animation time */
    int64_t                   last_frame_us;
    double                    anim_time;
    RosieSpring               sp_nav;
    RosieSpring               sp_preset;
    RosieSpring               sp_lang;
    RosieSpring               sp_dict;
    RosieSpring               sp_tts;
    RosieSpring               sp_chat;
    RosieSpring               sp_vis;
    RosieSpring               sp_page_alpha;
    RosieSpring               sp_page_x;
    RosieSpring               sp_vram_ratio;
    RosieSpring               sp_progress;
    RosieSpring               sp_tog[8];
    double                    mascot_pulse;
    bool                      mascot_wake_pulse;

    /* Async install worker */
    CRITICAL_SECTION          mu;
    HANDLE                    worker;
    volatile LONG             progress_pct;
    char                      status_msg[256];
    char                      error_msg[256];
    bool                      install_ok;

    /* Live pairing state */
    RosieQr                   pair_qr;
    bool                      pair_qr_valid;
    char                      pair_uri[512];
    char                      pair_ip[64];
    char                      secret_key[128];
    char                      host_key[65];
    char                      toast_msg[128];
    ULONGLONG                 toast_until_ms;

    bool                      manage_mode;
    bool                      uninstall_mode;
};

static SetupApp g_s;

/* ---------------- UTF-8 / UTF-16, Pixel Snapping & DPI ---------------- */

static int utf8_to_wide(const char *u8, wchar_t *out, int cap) {
    if (!u8 || !out || cap <= 0) return 0;
    out[0] = L'\0';
    return MultiByteToWideChar(CP_UTF8, 0, u8, -1, out, cap);
}

static int wide_to_utf8(const wchar_t *ws, char *out, int cap) {
    if (!ws || !out || cap <= 0) return 0;
    out[0] = '\0';
    return WideCharToMultiByte(CP_UTF8, 0, ws, -1, out, cap, NULL, NULL);
}

static double clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
}

static float snap(const SetupApp *a, float dip) {
    float s = (a && a->dpi_scale > 0.5f) ? a->dpi_scale : 1.0f;
    return floorf(dip * s + 0.5f) / s;
}

static D2D1_RECT_F snap_rect(const SetupApp *a, float l, float t, float r, float b) {
    return D2D1::RectF(snap(a, l), snap(a, t), snap(a, r), snap(a, b));
}

static void init_per_monitor_dpi(void) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
        SetCtxFn fn = (SetCtxFn)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn && fn((HANDLE)(intptr_t)-4)) return;
    }
    SetProcessDPIAware();
}

static float query_dpi_scale(HWND hwnd) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32 && hwnd) {
        typedef UINT (WINAPI *GetDpiFn)(HWND);
        GetDpiFn fn = (GetDpiFn)(void *)GetProcAddress(u32, "GetDpiForWindow");
        if (fn) {
            UINT d = fn(hwnd);
            if (d >= 72u && d <= 480u) return (float)d / 96.0f;
        }
    }
    HDC hdc = GetDC(NULL);
    float s = hdc ? ((float)GetDeviceCaps(hdc, LOGPIXELSX) / 96.0f) : 1.0f;
    if (hdc) ReleaseDC(NULL, hdc);
    return (s >= 0.75f && s <= 4.0f) ? s : 1.0f;
}

static bool file_exists_u8(const char *path) {
    if (!path || !*path) return false;
    wchar_t wp[MAX_PATH * 2];
    if (utf8_to_wide(path, wp, (int)(sizeof(wp) / sizeof(wp[0]))) <= 1) return false;
    DWORD a = GetFileAttributesW(wp);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) == 0u);
}

static bool dir_exists_u8(const char *path) {
    if (!path || !*path) return false;
    wchar_t wp[MAX_PATH * 2];
    if (utf8_to_wide(path, wp, (int)(sizeof(wp) / sizeof(wp[0]))) <= 1) return false;
    DWORD a = GetFileAttributesW(wp);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) != 0u);
}

static bool copy_file_u8(const char *src, const char *dst) {
    wchar_t ws[MAX_PATH * 2], wd[MAX_PATH * 2];
    if (utf8_to_wide(src, ws, (int)(sizeof(ws) / sizeof(ws[0]))) <= 1) return false;
    if (utf8_to_wide(dst, wd, (int)(sizeof(wd) / sizeof(wd[0]))) <= 1) return false;
    if (CopyFileW(ws, wd, FALSE)) return true;
    Sleep(150);
    return CopyFileW(ws, wd, FALSE) != 0;
}

static void resolve_default_install_dir(char *out, size_t cap) {
    wchar_t *known = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, NULL, &known)) && known) {
        char base[MAX_PATH] = "";
        if (wide_to_utf8(known, base, (int)sizeof(base)) > 1) {
            snprintf(out, cap, "%s\\Rosie", base);
            CoTaskMemFree(known);
            return;
        }
        CoTaskMemFree(known);
    }
    char env[MAX_PATH] = "";
    if (GetEnvironmentVariableA("LOCALAPPDATA", env, (DWORD)sizeof(env)) > 0u) {
        snprintf(out, cap, "%s\\Rosie", env);
        return;
    }
    rosie_strlcpy(out, "C:\\Rosie", cap);
}

static void resolve_appdata_dir(char *out, size_t cap) {
    wchar_t *known = NULL;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, NULL, &known)) && known) {
        if (wide_to_utf8(known, out, (int)cap) > 1) {
            CoTaskMemFree(known);
            return;
        }
        CoTaskMemFree(known);
    }
    if (GetEnvironmentVariableA("APPDATA", out, (DWORD)cap) == 0u) {
        rosie_strlcpy(out, "C:\\Rosie", cap);
    }
}

/* ---------------- Dynamic Zero-Link Vulkan GPU Probe (Accurate on Windows 10/11 AND Wine!) ---------------- */

namespace vk_min {
    typedef void *VkInstance;
    typedef void *VkPhysicalDevice;
    typedef int32_t VkResult;

    struct VkApplicationInfo {
        uint32_t    sType; /* 0 */
        const void *pNext;
        const char *pApplicationName;
        uint32_t    applicationVersion;
        const char *pEngineName;
        uint32_t    engineVersion;
        uint32_t    apiVersion;
    };
    struct VkInstanceCreateInfo {
        uint32_t                 sType; /* 1 */
        const void              *pNext;
        uint32_t                 flags;
        const VkApplicationInfo *pApplicationInfo;
        uint32_t                 enabledLayerCount;
        const char *const       *ppEnabledLayerNames;
        uint32_t                 enabledExtensionCount;
        const char *const       *ppEnabledExtensionNames;
    };
    struct VkPhysicalDeviceProperties {
        uint32_t apiVersion;
        uint32_t driverVersion;
        uint32_t vendorID;
        uint32_t deviceID;
        uint32_t deviceType; /* 2 = DISCRETE_GPU, 1 = INTEGRATED_GPU */
        char     deviceName[256];
        uint8_t  pipelineCacheUUID[16];
        uint8_t  rest[1024]; /* Limits + sparseProperties padding */
    };
    struct VkMemoryType {
        uint32_t propertyFlags;
        uint32_t heapIndex;
    };
    struct VkMemoryHeap {
        uint64_t size;
        uint32_t flags; /* bit 0 = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT */
    };
    struct VkPhysicalDeviceMemoryProperties {
        uint32_t     memoryTypeCount;
        VkMemoryType memoryTypes[32];
        uint32_t     memoryHeapCount;
        VkMemoryHeap memoryHeaps[16];
    };
    typedef VkResult (WINAPI *PFN_vkCreateInstance)(const VkInstanceCreateInfo *, const void *, VkInstance *);
    typedef void     (WINAPI *PFN_vkDestroyInstance)(VkInstance, const void *);
    typedef VkResult (WINAPI *PFN_vkEnumeratePhysicalDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
    typedef void     (WINAPI *PFN_vkGetPhysicalDeviceProperties)(VkPhysicalDevice, VkPhysicalDeviceProperties *);
    typedef void     (WINAPI *PFN_vkGetPhysicalDeviceMemoryProperties)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *);
}

static void clean_gpu_display_name(char *name) {
    if (!name || !*name) return;
    /* Strip verbose Mesa/RADV/LLVM suffixes like " (RADV GFX1201)" while keeping clean hardware name */
    char *p = strstr(name, " (RADV");
    if (!p) p = strstr(name, " (LLVM");
    if (!p) p = strstr(name, " (ANV");
    if (p) *p = '\0';
    size_t n = strlen(name);
    while (n > 0u && (name[n - 1] == ' ' || name[n - 1] == '\t')) name[--n] = '\0';
}

static bool probe_vulkan_gpu(char *name_out, size_t name_cap, uint32_t *vram_mb_out) {
    HMODULE mod = LoadLibraryW(L"vulkan-1.dll");
    if (!mod) return false;

    auto pCreate = (vk_min::PFN_vkCreateInstance)(void *)GetProcAddress(mod, "vkCreateInstance");
    auto pDestroy = (vk_min::PFN_vkDestroyInstance)(void *)GetProcAddress(mod, "vkDestroyInstance");
    auto pEnum = (vk_min::PFN_vkEnumeratePhysicalDevices)(void *)GetProcAddress(mod, "vkEnumeratePhysicalDevices");
    auto pProps = (vk_min::PFN_vkGetPhysicalDeviceProperties)(void *)GetProcAddress(mod, "vkGetPhysicalDeviceProperties");
    auto pMem = (vk_min::PFN_vkGetPhysicalDeviceMemoryProperties)(void *)GetProcAddress(mod, "vkGetPhysicalDeviceMemoryProperties");
    if (!pCreate || !pDestroy || !pEnum || !pProps || !pMem) {
        FreeLibrary(mod);
        return false;
    }

    vk_min::VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.sType = 0;
    app.pApplicationName = "RosieSetup";
    app.apiVersion = (1u << 22); /* VK_API_VERSION_1_0 */

    vk_min::VkInstanceCreateInfo ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = 1;
    ci.pApplicationInfo = &app;

    vk_min::VkInstance inst = NULL;
    if (pCreate(&ci, NULL, &inst) != 0 || !inst) {
        FreeLibrary(mod);
        return false;
    }

    bool found = false;
    uint32_t count = 0;
    if (pEnum(inst, &count, NULL) == 0 && count > 0) {
        if (count > 8) count = 8;
        vk_min::VkPhysicalDevice devs[8];
        if (pEnum(inst, &count, devs) == 0) {
            uint64_t best_score = 0;
            for (uint32_t i = 0; i < count; i++) {
                vk_min::VkPhysicalDeviceProperties props;
                vk_min::VkPhysicalDeviceMemoryProperties mem;
                memset(&props, 0, sizeof(props));
                memset(&mem, 0, sizeof(mem));
                pProps(devs[i], &props);
                pMem(devs[i], &mem);

                /* Skip pure software rasterizers (llvmpipe / SwiftShader: deviceType == 4) */
                if (props.deviceType == 4u) continue;

                uint64_t vram_bytes = 0;
                for (uint32_t h = 0; h < mem.memoryHeapCount && h < 16u; h++) {
                    if ((mem.memoryHeaps[h].flags & 1u) != 0u) {
                        if (mem.memoryHeaps[h].size > vram_bytes) {
                            vram_bytes = mem.memoryHeaps[h].size;
                        }
                    }
                }
                uint32_t mb = (uint32_t)(vram_bytes / (1024ULL * 1024ULL));
                uint64_t score = (uint64_t)mb + ((props.deviceType == 2u) ? (1ULL << 32) : 0ULL);
                if (score > best_score && props.deviceName[0]) {
                    best_score = score;
                    rosie_strlcpy(name_out, props.deviceName, name_cap);
                    clean_gpu_display_name(name_out);
                    if (vram_mb_out) *vram_mb_out = mb;
                    found = true;
                }
            }
        }
    }
    pDestroy(inst, NULL);
    FreeLibrary(mod);
    return found;
}

/* ---------------- Hardware, Drivers & Existing Model Auto-Detection ---------------- */

static bool reg_key_exists(HKEY root, const char *subkey) {
    HKEY hk = NULL;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        RegCloseKey(hk);
        return true;
    }
    return false;
}

static void detect_host_hardware(RosieHostHardware *hw) {
    memset(hw, 0, sizeof(*hw));
    rosie_strlcpy(hw->gpu_name, "Graphics Adapter", sizeof(hw->gpu_name));

    MEMORYSTATUSEX ms;
    memset(&ms, 0, sizeof(ms));
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms)) {
        hw->ram_total_mb = (uint64_t)(ms.ullTotalPhys / (1024ULL * 1024ULL));
    }

    /* 1. Try DXGI 1.1 (real Windows primary) */
    char dxgi_name[128] = "";
    uint32_t dxgi_vram = 0;
    IDXGIFactory1 *fac1 = NULL;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void **)&fac1)) && fac1) {
        IDXGIAdapter1 *ad = NULL;
        for (UINT i = 0; SUCCEEDED(fac1->EnumAdapters1(i, &ad)) && ad; i++) {
            DXGI_ADAPTER_DESC1 desc;
            memset(&desc, 0, sizeof(desc));
            if (SUCCEEDED(ad->GetDesc1(&desc)) && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0u) {
                uint32_t mb = (uint32_t)(desc.DedicatedVideoMemory / (1024ULL * 1024ULL));
                if (mb > dxgi_vram || (dxgi_vram == 0u && i == 0u)) {
                    dxgi_vram = mb;
                    wide_to_utf8(desc.Description, dxgi_name, (int)sizeof(dxgi_name));
                }
            }
            ad->Release();
        }
        fac1->Release();
    }

    /* 2. Probe Vulkan (`vulkan-1.dll`): returns exact physical GPU & DEVICE_LOCAL VRAM on BOTH
     *    native Windows (AMD/NVIDIA/Intel) AND Wine (where wined3d DXGI fakes old HD 5600 names!) */
    char vk_name[128] = "";
    uint32_t vk_vram = 0;
    bool has_vk = probe_vulkan_gpu(vk_name, sizeof(vk_name), &vk_vram);

    if (has_vk && vk_name[0] && (vk_vram >= dxgi_vram || strstr(dxgi_name, "5600") != NULL)) {
        rosie_strlcpy(hw->gpu_name, vk_name, sizeof(hw->gpu_name));
        hw->vram_mb = vk_vram;
    } else if (dxgi_name[0]) {
        rosie_strlcpy(hw->gpu_name, dxgi_name, sizeof(hw->gpu_name));
        hw->vram_mb = dxgi_vram;
    } else if (has_vk && vk_name[0]) {
        rosie_strlcpy(hw->gpu_name, vk_name, sizeof(hw->gpu_name));
        hw->vram_mb = vk_vram;
    }

    DISPLAY_DEVICEA dd;
    for (DWORD i = 0; i < 32; i++) {
        memset(&dd, 0, sizeof(dd));
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        if (rosie_vdisplay_is_win_virtual_adapter(dd.DeviceString)) {
            hw->has_vdd = true;
            break;
        }
    }

    hw->has_vigem = reg_key_exists(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\ViGEmBus");
    hw->has_vmic_driver =
        reg_key_exists(HKEY_LOCAL_MACHINE, "SYSTEM\\CurrentControlSet\\Services\\VBAudioVACWDM") ||
        reg_key_exists(HKEY_LOCAL_MACHINE, "SOFTWARE\\VB-Audio\\Cable");

    if (reg_key_exists(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\chrome.exe") ||
        reg_key_exists(HKEY_CURRENT_USER,  "SOFTWARE\\Google\\Chrome")) {
        hw->browsers_mask |= ROSIE_BROWSER_CHROME;
    }
    if (reg_key_exists(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe")) {
        hw->browsers_mask |= ROSIE_BROWSER_EDGE;
    }
    if (reg_key_exists(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\brave.exe") ||
        reg_key_exists(HKEY_CURRENT_USER,  "SOFTWARE\\BraveSoftware\\Brave-Browser")) {
        hw->browsers_mask |= ROSIE_BROWSER_BRAVE;
    }
    if (reg_key_exists(HKEY_LOCAL_MACHINE, "SOFTWARE\\Mozilla\\Mozilla Firefox") ||
        reg_key_exists(HKEY_CURRENT_USER,  "SOFTWARE\\Mozilla\\Mozilla Firefox")) {
        hw->browsers_mask |= ROSIE_BROWSER_FIREFOX;
    }

    char def_dir[260] = "";
    resolve_default_install_dir(def_dir, sizeof(def_dir));
    char existing[320];
    snprintf(existing, sizeof(existing), "%s\\rosie.exe", def_dir);
    hw->has_existing_install = file_exists_u8(existing);

    HKEY cv = NULL;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", 0, KEY_READ, &cv) == ERROR_SUCCESS) {
        char bstr[32] = "";
        DWORD sz = sizeof(bstr);
        if (RegQueryValueExA(cv, "CurrentBuildNumber", NULL, NULL, (LPBYTE)bstr, &sz) == ERROR_SUCCESS) {
            hw->is_win11 = (atoi(bstr) >= 22000);
        }
        RegCloseKey(cv);
    }
}

static bool str_icontains_local(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nl = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0;
        while (i < nl && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == nl) return true;
    }
    return false;
}

static void auto_detect_existing_models(RosieInstallPlan *plan) {
    if (!plan || !plan->install_dir[0]) return;
    char mdir[340];
    snprintf(mdir, sizeof(mdir), "%s\\models", plan->install_dir);

    /* Scan %LOCALAPPDATA%\Rosie\models\*.gguf for dictation / chat / vision models */
    char pat[380];
    snprintf(pat, sizeof(pat), "%s\\*.gguf", mdir);
    wchar_t wpat[400];
    if (utf8_to_wide(pat, wpat, 400) > 1) {
        WIN32_FIND_DATAW fd;
        HANDLE h = FindFirstFileW(wpat, &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
                char fn[260] = "";
                wide_to_utf8(fd.cFileName, fn, (int)sizeof(fn));
                if (str_icontains_local(fn, "mmproj")) continue;
                char full[380];
                snprintf(full, sizeof(full), "%s\\%s", mdir, fn);
                if (!plan->dictation_path[0] && str_icontains_local(fn, "gemma") &&
                    (str_icontains_local(fn, "e4b") || str_icontains_local(fn, "e2b"))) {
                    rosie_strlcpy(plan->dictation_path, full, sizeof(plan->dictation_path));
                    plan->model = str_icontains_local(fn, "e4b") ? ROSIE_INST_MODEL_E4B : ROSIE_INST_MODEL_E2B;
                } else if (!plan->vision_path[0] && str_icontains_local(fn, "vl")) {
                    rosie_strlcpy(plan->vision_path, full, sizeof(plan->vision_path));
                    plan->vision_model = ROSIE_INST_VISION_QWEN3_VL_8B;
                } else if (!plan->chat_path[0] && str_icontains_local(fn, "qwen")) {
                    rosie_strlcpy(plan->chat_path, full, sizeof(plan->chat_path));
                    plan->chat_model = ROSIE_INST_CHAT_QWEN35_9B;
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    /* Check TTS engine folders */
    static const struct { const char *sub; RosieInstallTtsChoice ch; } kTtsDirs[] = {
        { "supertonic3", ROSIE_INST_TTS_SUPERTONIC3 },
        { "chatterbox",  ROSIE_INST_TTS_CHATTERBOX  },
        { "qwen3-tts",   ROSIE_INST_TTS_QWEN3_TTS   },
    };
    for (size_t i = 0; i < sizeof(kTtsDirs) / sizeof(kTtsDirs[0]); i++) {
        char tdir[380];
        snprintf(tdir, sizeof(tdir), "%s\\tts\\%s", mdir, kTtsDirs[i].sub);
        if (dir_exists_u8(tdir)) {
            rosie_strlcpy(plan->tts_path, tdir, sizeof(plan->tts_path));
            plan->tts = kTtsDirs[i].ch;
            break;
        }
    }
}

/* ---------------- Clipboard, File/Folder Pickers, Download, ZIP & Admin ---------------- */

static bool setup_copy_utf8(HWND owner, const char *utf8) {
    if (!utf8 || !*utf8) return false;
    int need = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, NULL, 0);
    if (need <= 1) return false;
    HGLOBAL hm = GlobalAlloc(GMEM_MOVEABLE, (size_t)need * sizeof(wchar_t));
    if (!hm) return false;
    wchar_t *dst = (wchar_t *)GlobalLock(hm);
    if (!dst) { GlobalFree(hm); return false; }
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, dst, need);
    GlobalUnlock(hm);

    bool ok = false;
    for (int tries = 0; tries < 8; tries++) {
        if (OpenClipboard(tries < 4 ? owner : NULL)) {
            EmptyClipboard();
            if (SetClipboardData(CF_UNICODETEXT, hm) != NULL) ok = true;
            CloseClipboard();
            break;
        }
        Sleep(12);
    }
    if (!ok) GlobalFree(hm);
    return ok;
}

static bool browse_folder_dialog(HWND owner, const wchar_t *title, bool append_rosie, char *dir_io, size_t cap) {
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = owner;
    bi.lpszTitle = title;
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t wpath[MAX_PATH] = L"";
    bool ok = false;
    if (SHGetPathFromIDListW(pidl, wpath)) {
        char chosen[260] = "";
        if (wide_to_utf8(wpath, chosen, (int)sizeof(chosen)) > 1) {
            size_t len = strlen(chosen);
            while (len > 3u && (chosen[len - 1] == '\\' || chosen[len - 1] == '/')) chosen[--len] = '\0';
            char cand[260];
            if (append_rosie && !rosie_str_ends_with_ci(chosen, "\\Rosie") && !rosie_str_ends_with_ci(chosen, "/Rosie")) {
                snprintf(cand, sizeof(cand), "%s\\Rosie", chosen);
            } else {
                rosie_strlcpy(cand, chosen, sizeof(cand));
            }
            if (rosie_inst_validate_dir(cand)) {
                rosie_strlcpy(dir_io, cand, cap);
                ok = true;
            }
        }
    }
    CoTaskMemFree(pidl);
    return ok;
}

static bool browse_gguf_file(HWND owner, const wchar_t *title, char *path_out, size_t cap) {
    wchar_t wfile[MAX_PATH] = L"";
    OPENFILENAMEW ofn;
    memset(&ofn, 0, sizeof(ofn));
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner   = owner;
    ofn.lpstrFilter = L"GGUF Models (*.gguf)\0*.gguf\0All Files (*.*)\0*.*\0";
    ofn.lpstrFile   = wfile;
    ofn.nMaxFile    = MAX_PATH;
    ofn.lpstrTitle  = title;
    ofn.Flags       = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return false;
    return wide_to_utf8(wfile, path_out, (int)cap) > 1;
}

static const char *basename_of(const char *path) {
    if (!path || !*path) return "";
    const char *s1 = strrchr(path, '\\');
    const char *s2 = strrchr(path, '/');
    const char *s  = (s1 && s2) ? (s1 > s2 ? s1 : s2) : (s1 ? s1 : s2);
    return s ? s + 1 : path;
}

static bool run_hidden_cmd_u8(const char *exe, const char *args) {
    wchar_t wexe[MAX_PATH * 2], wargs[1024];
    if (utf8_to_wide(exe, wexe, (int)(sizeof(wexe) / sizeof(wexe[0]))) <= 1) return false;
    utf8_to_wide(args ? args : "", wargs, (int)(sizeof(wargs) / sizeof(wargs[0])));
    SHELLEXECUTEINFOW sei;
    memset(&sei, 0, sizeof(sei));
    sei.cbSize       = sizeof(sei);
    sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
    sei.lpFile       = wexe;
    sei.lpParameters = wargs;
    sei.nShow        = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;
    WaitForSingleObject(sei.hProcess, 120000);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);
    return code == 0;
}

static bool winhttp_download_file(const char *url, const char *dest_path, const char *expected_sha256) {
    if (!url || !*url || !dest_path || !*dest_path) return false;
    wchar_t wurl[512];
    if (utf8_to_wide(url, wurl, 512) <= 1) return false;

    URL_COMPONENTSW uc;
    memset(&uc, 0, sizeof(uc));
    wchar_t host[256] = L"", path[512] = L"";
    uc.dwStructSize     = sizeof(uc);
    uc.lpszHostName     = host;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath      = path;
    uc.dwUrlPathLength  = 512;
    if (!WinHttpCrackUrl(wurl, 0, 0, &uc)) return false;

    HINTERNET hSess = WinHttpOpen(L"RosieSetup/2.24", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) return false;
    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
    WinHttpSetOption(hSess, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));
    WinHttpSetTimeouts(hSess, 8000, 10000, 15000, 30000);

    HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
    if (!hConn) { WinHttpCloseHandle(hSess); return false; }

    DWORD fl = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, NULL, WINHTTP_NO_REFERER,
                                        WINHTTP_DEFAULT_ACCEPT_TYPES, fl);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess); return false; }

    bool ok = false;
    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(hReq, NULL)) {
        DWORD status = 0, ssz = sizeof(status);
        if (WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                NULL, &status, &ssz, NULL) && status >= 200 && status < 300) {
            char tmp[400];
            snprintf(tmp, sizeof(tmp), "%s.tmp", dest_path);
            FILE *fp = fopen(tmp, "wb");
            if (fp) {
                uint8_t buf[32768];
                DWORD got = 0;
                ok = true;
                while (WinHttpReadData(hReq, buf, sizeof(buf), &got) && got > 0) {
                    if (fwrite(buf, 1u, got, fp) != got) { ok = false; break; }
                }
                fclose(fp);
                if (ok && expected_sha256 && expected_sha256[0] != '\0') {
                    FILE *rfp = fopen(tmp, "rb");
                    if (rfp) {
                        fseek(rfp, 0, SEEK_END);
                        long fsz = ftell(rfp);
                        fseek(rfp, 0, SEEK_SET);
                        if (fsz > 0 && fsz < 64L * 1024L * 1024L) {
                            uint8_t *all = (uint8_t *)malloc((size_t)fsz);
                            if (all && fread(all, 1u, (size_t)fsz, rfp) == (size_t)fsz) {
                                ok = rosie_inst_verify_sha256_hex(all, (size_t)fsz, expected_sha256);
                            } else {
                                ok = false;
                            }
                            free(all);
                        }
                        fclose(rfp);
                    }
                }
                if (ok) {
                    wchar_t wtmp[MAX_PATH * 2], wdst[MAX_PATH * 2];
                    utf8_to_wide(tmp, wtmp, (int)(sizeof(wtmp) / sizeof(wtmp[0])));
                    utf8_to_wide(dest_path, wdst, (int)(sizeof(wdst) / sizeof(wdst[0])));
                    ok = MoveFileExW(wtmp, wdst, MOVEFILE_REPLACE_EXISTING) != 0;
                }
                if (!ok) remove(tmp);
            }
        }
    }
    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return ok;
}

static bool extract_zip_safe(const char *zip_path, const char *dest_dir) {
    if (!zip_path || !dest_dir || !rosie_fs_mkdir_p(dest_dir)) return false;
    mz_zip_archive za;
    memset(&za, 0, sizeof(za));
    if (!mz_zip_reader_init_file(&za, zip_path, 0)) return false;

    mz_uint count = mz_zip_reader_get_num_files(&za);
    for (mz_uint i = 0; i < count; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&za, i, &st)) continue;
        if (strstr(st.m_filename, "..") != NULL || st.m_filename[0] == '/' || st.m_filename[0] == '\\') {
            continue;
        }
        char full[512];
        snprintf(full, sizeof(full), "%s\\%s", dest_dir, st.m_filename);
        for (char *p = full; *p; p++) { if (*p == '/') *p = '\\'; }
        if (mz_zip_reader_is_file_a_directory(&za, i)) {
            (void)rosie_fs_mkdir_p(full);
            continue;
        }
        char *parent = rosie_fs_dirname(full);
        if (parent) { (void)rosie_fs_mkdir_p(parent); free(parent); }
        (void)mz_zip_reader_extract_to_file(&za, i, full, 0);
    }
    mz_zip_reader_end(&za);
    return true;
}

static bool find_file_with_ext_recursive(const char *dir, const char *ext, char *out, size_t cap, int depth) {
    if (!dir || !ext || !out || cap == 0u || depth > 4) return false;
    char pat[512];
    snprintf(pat, sizeof(pat), "%s\\*", dir);
    wchar_t wpat[512];
    if (utf8_to_wide(pat, wpat, 512) <= 1) return false;

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool found = false;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        char name[260] = "";
        wide_to_utf8(fd.cFileName, name, (int)sizeof(name));
        char child[512];
        snprintf(child, sizeof(child), "%s\\%s", dir, name);
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (find_file_with_ext_recursive(child, ext, out, cap, depth + 1)) { found = true; break; }
        } else if (rosie_str_ends_with_ci(name, ext)) {
            rosie_strlcpy(out, child, cap);
            found = true;
            break;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return found;
}

static void apply_admin_tasks(bool do_fw, bool do_vigem, bool do_vdd, bool do_vmic, const char *cache_dir) {
    if (do_fw) {
        (void)run_hidden_cmd_u8("netsh.exe",
            "advfirewall firewall delete rule name=\"Rosie Companion\"");
        (void)run_hidden_cmd_u8("netsh.exe",
            "advfirewall firewall add rule name=\"Rosie Companion\" dir=in action=allow "
            "protocol=TCP localport=7878 profile=private,domain");
        (void)run_hidden_cmd_u8("netsh.exe",
            "advfirewall firewall add rule name=\"Rosie Companion\" dir=in action=allow "
            "protocol=UDP localport=7878 profile=private,domain");
    }
    if (do_vigem && cache_dir && *cache_dir) {
        char exe_p[400];
        snprintf(exe_p, sizeof(exe_p), "%s\\ViGEmBus_1.22.0_setup.exe", cache_dir);
        if (file_exists_u8(exe_p)) (void)run_hidden_cmd_u8(exe_p, "/qn /norestart");
    }
    if (do_vdd && cache_dir && *cache_dir) {
        char vdd_dir[400], inf_p[512] = "";
        snprintf(vdd_dir, sizeof(vdd_dir), "%s\\vdd", cache_dir);
        if (find_file_with_ext_recursive(vdd_dir, ".inf", inf_p, sizeof(inf_p), 0)) {
            char args[600];
            snprintf(args, sizeof(args), "/add-driver \"%s\" /install", inf_p);
            (void)run_hidden_cmd_u8("pnputil.exe", args);
        }
    }
    if (do_vmic && cache_dir && *cache_dir) {
        char vmic_dir[400], setup_p[512] = "";
        snprintf(vmic_dir, sizeof(vmic_dir), "%s\\vmic", cache_dir);
        if (find_file_with_ext_recursive(vmic_dir, "x64.exe", setup_p, sizeof(setup_p), 0)) {
            (void)run_hidden_cmd_u8(setup_p, "-i -h");
        }
    }
}

static void write_registry_str_u8(HKEY root, const char *subkey, const char *name, const char *val) {
    HKEY hk = NULL;
    wchar_t wsub[256], wname[128], wval[512];
    utf8_to_wide(subkey, wsub, 256);
    utf8_to_wide(name, wname, 128);
    utf8_to_wide(val, wval, 512);
    if (RegCreateKeyExW(root, wsub, 0, NULL, 0, KEY_WRITE, NULL, &hk, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(hk, wname, 0, REG_SZ, (const BYTE *)wval,
                       (DWORD)((wcslen(wval) + 1u) * sizeof(wchar_t)));
        RegCloseKey(hk);
    }
}

static void setup_set_progress(SetupApp *a, int pct, const char *msg) {
    EnterCriticalSection(&a->mu);
    InterlockedExchange(&a->progress_pct, pct);
    rosie_strlcpy(a->status_msg, msg, sizeof(a->status_msg));
    LeaveCriticalSection(&a->mu);
}

static bool locate_source_rosie_exe(const char *self_dir, const char *install_dir, char *out, size_t cap) {
    char cand[420];
    snprintf(cand, sizeof(cand), "%s\\rosie.exe", self_dir);
    if (file_exists_u8(cand)) { rosie_strlcpy(out, cand, cap); return true; }
    snprintf(cand, sizeof(cand), "%s\\build\\win32\\rosie.exe", self_dir);
    if (file_exists_u8(cand)) { rosie_strlcpy(out, cand, cap); return true; }
    snprintf(cand, sizeof(cand), "%s\\rosie.exe", install_dir);
    if (file_exists_u8(cand)) { rosie_strlcpy(out, cand, cap); return true; }
    return false;
}

static void transition_to_page(SetupApp *a, SetupPage next) {
    if (a->page == next) return;
    double dir = ((int)next > (int)a->page) ? 24.0 : -24.0;
    a->page = next;
    rosie_spring_reset(&a->sp_page_alpha, 0.0);
    rosie_spring_reset(&a->sp_page_x, dir);
    a->mascot_pulse = 0.85;
}

static bool run_install_pipeline(SetupApp *a, bool skip_uac_and_net) {
    const RosieInstallPlan *p = &a->plan;
    if (!rosie_inst_validate_dir(p->install_dir)) {
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(a->error_msg, "Invalid install folder", sizeof(a->error_msg));
        a->install_ok = false;
        LeaveCriticalSection(&a->mu);
        return false;
    }

    setup_set_progress(a, 14, "Creating folders");
    char cache_dir[340], appdata[260], cfg_dir[340], cfg_path[380];
    snprintf(cache_dir, sizeof(cache_dir), "%s\\cache", p->install_dir);
    resolve_appdata_dir(appdata, sizeof(appdata));
    snprintf(cfg_dir, sizeof(cfg_dir), "%s\\rosie", appdata);
    snprintf(cfg_path, sizeof(cfg_path), "%s\\config.toml", cfg_dir);

    if (!rosie_fs_mkdir_p(p->install_dir) || !rosie_fs_mkdir_p(cache_dir) || !rosie_fs_mkdir_p(cfg_dir)) {
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(a->error_msg, "Could not create install folder", sizeof(a->error_msg));
        a->install_ok = false;
        LeaveCriticalSection(&a->mu);
        return false;
    }

    setup_set_progress(a, 30, "Installing Rosie");
    wchar_t wself[MAX_PATH] = L"";
    GetModuleFileNameW(NULL, wself, MAX_PATH);
    char self_path[340] = "", self_dir[340] = "";
    wide_to_utf8(wself, self_path, (int)sizeof(self_path));
    rosie_strlcpy(self_dir, self_path, sizeof(self_dir));
    char *slash = strrchr(self_dir, '\\');
    if (slash) *slash = '\0';

    char src_exe[420] = "", dst_exe[380], dst_setup[380];
    snprintf(dst_exe,   sizeof(dst_exe),   "%s\\rosie.exe", p->install_dir);
    snprintf(dst_setup, sizeof(dst_setup), "%s\\RosieSetup.exe", p->install_dir);

    bool have_exe = locate_source_rosie_exe(self_dir, p->install_dir, src_exe, sizeof(src_exe));
    if (have_exe) {
        if (!rosie_str_ieq(src_exe, dst_exe)) have_exe = copy_file_u8(src_exe, dst_exe);
    } else if (!skip_uac_and_net) {
        setup_set_progress(a, 36, "Downloading Rosie");
        have_exe = winhttp_download_file(
            "https://github.com/polatefekaya/rosie/releases/latest/download/rosie.exe",
            dst_exe, ""
        );
    }

    if (!have_exe || !file_exists_u8(dst_exe)) {
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(a->error_msg, "Place rosie.exe next to RosieSetup.exe", sizeof(a->error_msg));
        a->install_ok = false;
        LeaveCriticalSection(&a->mu);
        return false;
    }

    if (!rosie_str_ieq(self_path, dst_setup)) (void)copy_file_u8(self_path, dst_setup);

    if (!skip_uac_and_net) {
        if (p->install_vigem && !a->hw.has_vigem) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vigem");
            if (art) {
                setup_set_progress(a, 48, "Fetching gamepad driver");
                char outp[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
            }
        }
        if (p->install_vdd && !a->hw.has_vdd) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vdd");
            if (art) {
                setup_set_progress(a, 56, "Fetching 2nd monitor driver");
                char outp[420], exdir[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                snprintf(exdir, sizeof(exdir), "%s\\vdd", cache_dir);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
                if (file_exists_u8(outp))  (void)extract_zip_safe(outp, exdir);
            }
        }
        if (p->install_vmic && !a->hw.has_vmic_driver) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vmic");
            if (art) {
                setup_set_progress(a, 64, "Fetching PC mic driver");
                char outp[420], exdir[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                snprintf(exdir, sizeof(exdir), "%s\\vmic", cache_dir);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
                if (file_exists_u8(outp))  (void)extract_zip_safe(outp, exdir);
            }
        }

        if (rosie_inst_plan_needs_elevation(p, &a->hw)) {
            setup_set_progress(a, 74, "Configuring firewall & drivers");
            char args[560];
            snprintf(args, sizeof(args), "--apply-admin %d %d %d %d \"%s\"",
                     p->configure_firewall ? 1 : 0,
                     (p->install_vigem && !a->hw.has_vigem) ? 1 : 0,
                     (p->install_vdd   && !a->hw.has_vdd)   ? 1 : 0,
                     (p->install_vmic  && !a->hw.has_vmic_driver) ? 1 : 0,
                     cache_dir);
            wchar_t wexe[MAX_PATH * 2], wargs[640];
            utf8_to_wide(dst_setup, wexe, (int)(sizeof(wexe) / sizeof(wexe[0])));
            utf8_to_wide(args, wargs, (int)(sizeof(wargs) / sizeof(wargs[0])));
            SHELLEXECUTEINFOW sei;
            memset(&sei, 0, sizeof(sei));
            sei.cbSize       = sizeof(sei);
            sei.fMask        = SEE_MASK_NOCLOSEPROCESS;
            sei.lpVerb       = L"runas";
            sei.lpFile       = wexe;
            sei.lpParameters = wargs;
            sei.nShow        = SW_HIDE;
            if (ShellExecuteExW(&sei) && sei.hProcess) {
                WaitForSingleObject(sei.hProcess, 120000);
                CloseHandle(sei.hProcess);
            }
        }
    }

    setup_set_progress(a, 86, "Saving configuration");
    if (!file_exists_u8(cfg_path)) {
        char toml[2560];
        size_t tlen = rosie_inst_generate_config_toml(p, toml, sizeof(toml));
        if (tlen > 0u) (void)rosie_fs_write_atomic(cfg_path, toml, tlen);
    } else {
        (void)rosie_config_write_key(cfg_path, "server", "enabled",
                                     p->enable_server_on_boot ? "true" : "false");
        if (p->dictation_path[0]) (void)rosie_config_write_string(cfg_path, "llm", "gguf_path", p->dictation_path);
        if (p->tts_path[0])       (void)rosie_config_write_string(cfg_path, "tts", "model_dir", p->tts_path);
        if (p->chat_path[0])      (void)rosie_config_write_string(cfg_path, "agent", "brain_model", p->chat_path);
        if (p->vision_path[0])    (void)rosie_config_write_string(cfg_path, "agent", "vision_model", p->vision_path);
    }

    const char *ukey = "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Rosie";
    char unin_cmd[420], mod_cmd[420];
    snprintf(unin_cmd, sizeof(unin_cmd), "\"%s\" --uninstall", dst_setup);
    snprintf(mod_cmd,  sizeof(mod_cmd),  "\"%s\" --manage",    dst_setup);
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "DisplayName",     "Rosie");
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "DisplayVersion",  "2.24.0");
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "Publisher",       "Rosie");
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "InstallLocation", p->install_dir);
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "UninstallString", unin_cmd);
    write_registry_str_u8(HKEY_CURRENT_USER, ukey, "ModifyPath",      mod_cmd);

    if (p->autostart) {
        char run_val[420];
        snprintf(run_val, sizeof(run_val), "\"%s\"", dst_exe);
        write_registry_str_u8(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                              "Rosie", run_val);
    }

    setup_set_progress(a, 95, "Preparing TLS 1.3 keys");
    char *cert_dir = rosie_tls_default_cert_dir();
    char cp[512] = "", kp[512] = "";
    if (cert_dir && rosie_tls_ensure_server_cert(cert_dir, cp, sizeof(cp), kp, sizeof(kp), a->host_key)) {
        RosieConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        rosie_config_load(&cfg, cfg_path, NULL, NULL);
        if (!cfg.server_token || !*cfg.server_token) {
            char tok[65] = "";
            if (rosie_tls_generate_token(tok)) {
                char qtok[80];
                snprintf(qtok, sizeof(qtok), "\"%s\"", tok);
                (void)rosie_config_write_key(cfg_path, "server", "token", qtok);
                rosie_strlcpy(a->secret_key, tok, sizeof(a->secret_key));
            }
        } else {
            rosie_strlcpy(a->secret_key, cfg.server_token, sizeof(a->secret_key));
        }
        int port = cfg.server_port > 0 ? cfg.server_port : 7878;
        rosie_net_best_pair_host(cfg.server_public_host, true, a->pair_ip, sizeof(a->pair_ip));
        if (rosie_remote_build_pair_uri(a->pair_ip, port, a->secret_key, a->host_key,
                                        a->pair_uri, sizeof(a->pair_uri))) {
            a->pair_qr_valid = rosie_qr_encode_str(a->pair_uri, &a->pair_qr);
        }
        rosie_config_clear(&cfg);
    }
    free(cert_dir);

    setup_set_progress(a, 100, "Ready");
    EnterCriticalSection(&a->mu);
    a->install_ok = true;
    LeaveCriticalSection(&a->mu);
    return true;
}

static DWORD WINAPI install_worker_thread(LPVOID ud) {
    SetupApp *a = (SetupApp *)ud;
    (void)run_install_pipeline(a, false);
    if (a->hwnd) PostMessageW(a->hwnd, WM_APP + 1, 0, 0);
    return 0;
}

static void perform_clean_uninstall(SetupApp *a) {
    RegDeleteKeyA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Rosie");
    HKEY rk = NULL;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, "Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &rk) == ERROR_SUCCESS) {
        RegDeleteValueA(rk, "Rosie");
        RegCloseKey(rk);
    }
    char exe_p[380];
    snprintf(exe_p, sizeof(exe_p), "%s\\rosie.exe", a->plan.install_dir);
    wchar_t wexe[MAX_PATH * 2];
    if (utf8_to_wide(exe_p, wexe, (int)(sizeof(wexe) / sizeof(wexe[0]))) > 1) DeleteFileW(wexe);
    rosie_strlcpy(a->toast_msg, "Removed", sizeof(a->toast_msg));
    a->toast_until_ms = GetTickCount64() + 2400ULL;
}

/* ---------------- 2x2 SSAA Direct2D + DirectWrite Typography Engine ---------------- */

static void pick_best_font_family(IDWriteFactory *dw, wchar_t out[64]) {
    static const wchar_t *kCandidates[] = {
        L"Segoe UI Variable Text",
        L"Segoe UI Variable",
        L"Inter",
        L"Noto Sans",
        L"Segoe UI",
        L"Liberation Sans",
        L"Arial"
    };
    IDWriteFontCollection *fc = NULL;
    if (SUCCEEDED(dw->GetSystemFontCollection(&fc, FALSE)) && fc) {
        for (size_t i = 0; i < sizeof(kCandidates) / sizeof(kCandidates[0]); i++) {
            UINT32 idx = 0;
            BOOL exists = FALSE;
            if (SUCCEEDED(fc->FindFamilyName(kCandidates[i], &idx, &exists)) && exists) {
                wcsncpy(out, kCandidates[i], 63);
                out[63] = L'\0';
                fc->Release();
                return;
            }
        }
        fc->Release();
    }
    wcscpy(out, L"Segoe UI");
}

static IDWriteTextFormat *make_fmt(IDWriteFactory *dw, const wchar_t *family, float sz,
                                   DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align, bool wrap) {
    IDWriteTextFormat *f = NULL;
    if (SUCCEEDED(dw->CreateTextFormat(family, NULL, w, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, sz, L"en-us", &f)) && f) {
        f->SetTextAlignment(align);
        f->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        if (!wrap) {
            DWRITE_TRIMMING tr = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            IDWriteInlineObject *el = NULL;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, &el)) && el) {
                f->SetTrimming(&tr, el);
                el->Release();
            }
        }
    }
    return f;
}

static void d2d_discard_target(SetupApp *a) {
    if (a->sheen_br) { a->sheen_br->Release(); a->sheen_br = NULL; }
    if (a->brush)    { a->brush->Release();    a->brush    = NULL; }
    if (a->ssaa_rt)  { a->ssaa_rt->Release();  a->ssaa_rt  = NULL; }
    if (a->rt)       { a->rt->Release();       a->rt       = NULL; }
}

static bool d2d_ensure_target(SetupApp *a) {
    if (a->rt && a->ssaa_rt && a->brush) return true;
    if (!a->d2d_fac || !a->hwnd) return false;
    RECT rc;
    GetClientRect(a->hwnd, &rc);
    UINT32 pw = (UINT32)((rc.right - rc.left) > 16 ? (rc.right - rc.left) : 16);
    UINT32 ph = (UINT32)((rc.bottom - rc.top) > 16 ? (rc.bottom - rc.top) : 16);

    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f * a->dpi_scale,
        96.0f * a->dpi_scale
    );
    HRESULT hr = a->d2d_fac->CreateHwndRenderTarget(
        rtp,
        D2D1::HwndRenderTargetProperties(a->hwnd, D2D1::SizeU(pw, ph), D2D1_PRESENT_OPTIONS_IMMEDIATELY),
        &a->rt
    );
    if (FAILED(hr) || !a->rt) return false;
    a->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    a->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    /* True 2x2 Supersampled offscreen render target (4x pixel density, linear downsampled to window).
     * Eliminates ALL jagged edges on curves, pills, switches, and fonts across both Windows & Wine! */
    D2D1_SIZE_F dip_sz  = D2D1::SizeF((float)pw / a->dpi_scale, (float)ph / a->dpi_scale);
    D2D1_SIZE_U ssaa_px = D2D1::SizeU(pw * 2u, ph * 2u);
    hr = a->rt->CreateCompatibleRenderTarget(&dip_sz, &ssaa_px, NULL, D2D1_COMPATIBLE_RENDER_TARGET_OPTIONS_NONE, &a->ssaa_rt);
    if (FAILED(hr) || !a->ssaa_rt) {
        d2d_discard_target(a);
        return false;
    }
    a->ssaa_rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    a->ssaa_rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    hr = a->ssaa_rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &a->brush);
    if (FAILED(hr) || !a->brush) {
        d2d_discard_target(a);
        return false;
    }

    /* Exact desktop specular glass sheen gradient (`win_gpu.cpp:557-568`) */
    D2D1_GRADIENT_STOP sheen_stops[3] = {
        { 0.00f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.075f) },
        { 0.42f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.012f) },
        { 1.00f, D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.180f) },
    };
    ID2D1GradientStopCollection *gsc = NULL;
    if (SUCCEEDED(a->ssaa_rt->CreateGradientStopCollection(sheen_stops, 3, &gsc)) && gsc) {
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = { { 0.0f, 0.0f }, { 0.0f, 40.0f } };
        (void)a->ssaa_rt->CreateLinearGradientBrush(lgp, gsc, &a->sheen_br);
        gsc->Release();
    }
    return true;
}

static bool d2d_init(SetupApp *a) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &a->d2d_fac))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   (IUnknown **)&a->dw_fac))) {
        return false;
    }
    D2D1_STROKE_STYLE_PROPERTIES sp;
    memset(&sp, 0, sizeof(sp));
    sp.startCap = D2D1_CAP_STYLE_ROUND;
    sp.endCap   = D2D1_CAP_STYLE_ROUND;
    sp.lineJoin = D2D1_LINE_JOIN_ROUND;
    (void)a->d2d_fac->CreateStrokeStyle(sp, NULL, 0, &a->round_stroke);

    pick_best_font_family(a->dw_fac, a->font_family);
    /* Strictly Light & Regular weights — zero heavy bolds, zero uppercase shouting! */
    a->fmt_brand   = make_fmt(a->dw_fac, a->font_family, 22.0f, DWRITE_FONT_WEIGHT_LIGHT,   DWRITE_TEXT_ALIGNMENT_CENTER,  false);
    a->fmt_title   = make_fmt(a->dw_fac, a->font_family, 20.0f, DWRITE_FONT_WEIGHT_LIGHT,   DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_label   = make_fmt(a->dw_fac, a->font_family, 13.0f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_body    = make_fmt(a->dw_fac, a->font_family, 12.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, true);
    a->fmt_small   = make_fmt(a->dw_fac, a->font_family, 12.0f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_caption = make_fmt(a->dw_fac, a->font_family, 11.0f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_mono    = make_fmt(a->dw_fac, L"Consolas",    11.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    return a->fmt_brand && a->fmt_title && a->fmt_label && a->fmt_body && a->fmt_small && a->fmt_caption && a->fmt_mono;
}

/* ---------------- Signature Wild-Rose Color Helpers & Flowing Gradients ---------------- */

static D2D1_COLOR_F hex_col(uint32_t hex, float alpha = 1.0f) {
    return D2D1::ColorF(
        ((hex >> 16) & 0xFFu) / 255.0f,
        ((hex >> 8)  & 0xFFu) / 255.0f,
        (hex         & 0xFFu) / 255.0f,
        alpha
    );
}

static RgbF sample_wild_rose(double u) {
    double wrapped = u - floor(u);
    double pos = wrapped * 3.0;
    int idx = ((int)pos) % 3;
    int nxt = (idx + 1) % 3;
    double t = 0.5 - 0.5 * cos((pos - floor(pos)) * M_PI);
    return {
        (float)(kWildRose[idx].r + (kWildRose[nxt].r - kWildRose[idx].r) * t),
        (float)(kWildRose[idx].g + (kWildRose[nxt].g - kWildRose[idx].g) * t),
        (float)(kWildRose[idx].b + (kWildRose[nxt].b - kWildRose[idx].b) * t),
    };
}

static void fill_rrect(SetupApp *a, D2D1_RECT_F rc, float rad, D2D1_COLOR_F col) {
    a->brush->SetColor(col);
    a->ssaa_rt->FillRoundedRectangle(D2D1::RoundedRect(rc, rad, rad), a->brush);
}

/* Smoked-obsidian desktop glass surface with top specular glass sheen (`win_gpu.cpp` parity) */
static void fill_glass_rrect(SetupApp *a, D2D1_RECT_F rc, float rad, uint32_t base_hex, float alpha) {
    D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, rad, rad);
    a->brush->SetColor(hex_col(base_hex, alpha));
    a->ssaa_rt->FillRoundedRectangle(rr, a->brush);
    if (a->sheen_br) {
        a->sheen_br->SetStartPoint(D2D1::Point2F(rc.left, rc.top));
        a->sheen_br->SetEndPoint(D2D1::Point2F(rc.left, rc.bottom));
        a->sheen_br->SetOpacity(alpha);
        a->ssaa_rt->FillRoundedRectangle(rr, a->sheen_br);
    }
}

/* Luminous flowing Wild Rose gradient fill (Crimson -> Berry -> Blush) + specular glass sheen */
static void fill_rose_gradient_rrect(SetupApp *a, D2D1_RECT_F rc, float rad, float alpha, float lift = 0.0f) {
    double phase = a->anim_time * 0.14;
    RgbF c0 = sample_wild_rose(phase + 0.00);
    RgbF c1 = sample_wild_rose(phase + 0.36);
    auto lift_c = [lift, alpha](RgbF c) {
        return D2D1::ColorF(
            (float)clamp01(c.r + (1.0f - c.r) * lift),
            (float)clamp01(c.g + (1.0f - c.g) * lift),
            (float)clamp01(c.b + (1.0f - c.b) * lift),
            alpha
        );
    };
    D2D1_GRADIENT_STOP stops[2] = {
        { 0.0f, lift_c(c0) },
        { 1.0f, lift_c(c1) },
    };
    ID2D1GradientStopCollection *gsc = NULL;
    if (SUCCEEDED(a->ssaa_rt->CreateGradientStopCollection(stops, 2, &gsc)) && gsc) {
        ID2D1LinearGradientBrush *lbr = NULL;
        D2D1_LINEAR_GRADIENT_BRUSH_PROPERTIES lgp = {
            D2D1::Point2F(rc.left, rc.top),
            D2D1::Point2F(rc.right, rc.bottom)
        };
        if (SUCCEEDED(a->ssaa_rt->CreateLinearGradientBrush(lgp, gsc, &lbr)) && lbr) {
            D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(rc, rad, rad);
            a->ssaa_rt->FillRoundedRectangle(rr, lbr);
            lbr->Release();
            if (a->sheen_br) {
                a->sheen_br->SetStartPoint(D2D1::Point2F(rc.left, rc.top));
                a->sheen_br->SetEndPoint(D2D1::Point2F(rc.left, rc.bottom));
                a->sheen_br->SetOpacity(alpha * 0.85f);
                a->ssaa_rt->FillRoundedRectangle(rr, a->sheen_br);
            }
        }
        gsc->Release();
    }
}

/* Flowing bottom-edge ambient Wild Rose glow (matches desktop HUD horizon wash; ZERO circle behind mascot!) */
static void draw_horizon_glow(SetupApp *a) {
    double phase = a->anim_time * 0.10;
    RgbF c0 = sample_wild_rose(phase);
    RgbF c1 = sample_wild_rose(phase + 0.42);
    float cx0 = WIN_DIP_W * 0.34f + (float)sin(a->anim_time * 0.35) * 48.0f;
    float cx1 = WIN_DIP_W * 0.72f + (float)cos(a->anim_time * 0.28) * 52.0f;

    auto paint_wash = [a](float cx, float cy, float rx, float ry, RgbF c, float peak) {
        D2D1_GRADIENT_STOP st[3] = {
            { 0.00f, D2D1::ColorF(c.r, c.g, c.b, peak) },
            { 0.50f, D2D1::ColorF(c.r, c.g, c.b, peak * 0.34f) },
            { 1.00f, D2D1::ColorF(c.r, c.g, c.b, 0.00f) },
        };
        ID2D1GradientStopCollection *gsc = NULL;
        if (SUCCEEDED(a->ssaa_rt->CreateGradientStopCollection(st, 3, &gsc)) && gsc) {
            ID2D1RadialGradientBrush *rb = NULL;
            D2D1_RADIAL_GRADIENT_BRUSH_PROPERTIES rp = D2D1::RadialGradientBrushProperties(
                D2D1::Point2F(cx, cy), D2D1::Point2F(0.0f, 0.0f), rx, ry
            );
            if (SUCCEEDED(a->ssaa_rt->CreateRadialGradientBrush(rp, gsc, &rb)) && rb) {
                a->ssaa_rt->FillRectangle(D2D1::RectF(0.0f, WIN_DIP_H - ry, WIN_DIP_W, WIN_DIP_H), rb);
                rb->Release();
            }
            gsc->Release();
        }
    };
    paint_wash(cx0, WIN_DIP_H + 18.0f, 360.0f, 150.0f, c0, 0.13f);
    paint_wash(cx1, WIN_DIP_H + 22.0f, 340.0f, 140.0f, c1, 0.11f);
}

/* ---------------- Heroic Floating Wild-Rose Mascot (1:1 Catmull-Rom Bezier port) ---------------- */

static void draw_mascot_hero(SetupApp *a, float cx, float cy, float radius, double dt) {
    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = ROSIE_PERSONALITY_PLAYFUL;
    if (a->page == PAGE_INSTALLING) {
        minp.state = ROSIE_MASCOT_POLISHING;
    } else if (a->page == PAGE_DONE) {
        minp.state = a->install_ok ? ROSIE_MASCOT_SENT : ROSIE_MASCOT_ALERT;
    } else {
        minp.state = ROSIE_MASCOT_IDLE;
        minp.voice_level = a->mascot_pulse * 0.45;
        minp.wake_pulse  = a->mascot_wake_pulse;
        a->mascot_wake_pulse = false;
    }

    RosieMascotPose pose;
    rosie_mascot_step(&a->mascot, &minp, dt, &pose);

    /* Signature Wild Rose Crimson (#E3576E) primary palette — exact match to `src/render.c` */
    const double pal[ROSIE_MPAL_COUNT][3] = {
        { 0.890, 0.341, 0.431 }, /* Wild Rose Crimson */
        { 0.960, 0.720, 0.280 }, /* Warm Gold */
        { 0.950, 0.960, 0.980 }, /* Chalk */
        { 0.340, 0.800, 0.620 }, /* Sage */
        { 0.960, 0.560, 0.260 }, /* Amber */
    };
    double base_r = 0.0, base_g = 0.0, base_b = 0.0;
    for (int c = 0; c < ROSIE_MPAL_COUNT; c++) {
        base_r += pose.color_w[c] * pal[c][0];
        base_g += pose.color_w[c] * pal[c][1];
        base_b += pose.color_w[c] * pal[c][2];
    }

    float px_off = (float)clamp01(a->mouse_x_dip / WIN_DIP_W) * 6.0f - 3.0f;
    float py_off = (float)clamp01(a->mouse_y_dip / WIN_DIP_H) * 6.0f - 3.0f;
    float mcx = cx + px_off;
    float mcy = cy + py_off;

    for (int i = 0; i < ROSIE_ROSE_PETALS; i++) {
        const RosieRosePetal *pt = &pose.petals[i];
        if (pt->alpha <= 0.01) continue;

        double gm   = clamp01(pt->glyph_mode);
        double lift = 0.20 * pt->emphasis * (1.0 - gm);
        float pr = (float)clamp01(base_r + (1.0 - base_r) * lift);
        float pg = (float)clamp01(base_g + (1.0 - base_g) * lift);
        float pb = (float)clamp01(base_b + (1.0 - base_b) * lift);
        a->brush->SetColor(D2D1::ColorF(pr, pg, pb, (float)pt->alpha));

        if (gm > 0.86) {
            float x0 = mcx + (float)(pt->bar_p0.x * radius);
            float y0 = mcy + (float)(pt->bar_p0.y * radius);
            float x1 = mcx + (float)(pt->bar_p1.x * radius);
            float y1 = mcy + (float)(pt->bar_p1.y * radius);
            float br = (float)fmax(1.2, pt->bar_radius * radius);
            if (hypot((double)(x1 - x0), (double)(y1 - y0)) < 0.8) {
                a->ssaa_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x0, y0), br, br), a->brush);
            } else {
                a->ssaa_rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1),
                                     a->brush, br * 2.0f, a->round_stroke);
            }
        } else {
            float px[ROSIE_PETAL_PTS], py[ROSIE_PETAL_PTS];
            for (int k = 0; k < ROSIE_PETAL_PTS; k++) {
                px[k] = mcx + (float)(pt->pts[k].x * radius);
                py[k] = mcy + (float)(pt->pts[k].y * radius);
            }
            float tension = (float)(0.20 - 0.06 * gm);
            ID2D1PathGeometry *geo = NULL;
            if (FAILED(a->d2d_fac->CreatePathGeometry(&geo)) || !geo) continue;
            ID2D1GeometrySink *sink = NULL;
            if (SUCCEEDED(geo->Open(&sink)) && sink) {
                sink->BeginFigure(D2D1::Point2F(px[0], py[0]), D2D1_FIGURE_BEGIN_FILLED);
                for (int k = 0; k < ROSIE_PETAL_PTS; k++) {
                    int kp  = (k + ROSIE_PETAL_PTS - 1) % ROSIE_PETAL_PTS;
                    int kn  = (k + 1) % ROSIE_PETAL_PTS;
                    int knn = (k + 2) % ROSIE_PETAL_PTS;
                    D2D1_BEZIER_SEGMENT seg;
                    seg.point1 = D2D1::Point2F(px[k]  + (px[kn]  - px[kp]) * tension,
                                               py[k]  + (py[kn]  - py[kp]) * tension);
                    seg.point2 = D2D1::Point2F(px[kn] - (px[knn] - px[k])  * tension,
                                               py[kn] - (py[knn] - py[k])  * tension);
                    seg.point3 = D2D1::Point2F(px[kn], py[kn]);
                    sink->AddBezier(seg);
                }
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                sink->Close();
                sink->Release();
                a->ssaa_rt->FillGeometry(geo, a->brush);
            }
            geo->Release();
        }
    }
}

/* ---------------- Desktop Smoked-Glass Interactive Widgets ---------------- */

static void add_hit(SetupApp *a, D2D1_RECT_F rc, int id) {
    if (a->hit_count < 56) {
        a->hits[a->hit_count].rc = rc;
        a->hits[a->hit_count].id = id;
        a->hit_count++;
    }
}

static void draw_text(SetupApp *a, const char *txt, D2D1_RECT_F rc, IDWriteTextFormat *fmt,
                      D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!txt || !*txt || !fmt) return;
    wchar_t wbuf[512];
    int n = utf8_to_wide(txt, wbuf, 512);
    if (n <= 1) return;
    fmt->SetTextAlignment(align);
    a->brush->SetColor(col);
    a->ssaa_rt->DrawText(wbuf, (UINT32)(n - 1), fmt, rc, a->brush);
}

static void draw_button(SetupApp *a, D2D1_RECT_F rc, const char *label, int id, bool primary, float alpha) {
    add_hit(a, rc, id);
    bool hov = (a->hover_id == id);
    bool prs = (a->press_id == id);
    D2D1_RECT_F d = prs ? D2D1::RectF(rc.left + 1.0f, rc.top + 1.0f, rc.right - 1.0f, rc.bottom - 1.0f) : rc;
    float rad = (d.bottom - d.top) * 0.5f;
    if (primary) {
        fill_rose_gradient_rrect(a, d, rad, alpha, hov ? 0.14f : 0.0f);
        draw_text(a, label, d, a->fmt_label, hex_col(0xF8FAFD, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        fill_glass_rrect(a, d, rad, hov ? 0x1E2332u : 0x141824u, alpha * 0.94f);
        draw_text(a, label, d, a->fmt_label, hex_col(0xE8ECF6, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

static void draw_segmented_pill(SetupApp *a, float x, float y, float w, float h,
                                const char *const *labels, int count, int selected,
                                float spring_pos, int base_hit_id, float alpha) {
    D2D1_RECT_F track = snap_rect(a, x, y, x + w, y + h);
    fill_glass_rrect(a, track, h * 0.5f, 0x10131Du, alpha * 0.96f);

    float pad = 3.0f;
    float iw  = (w - pad * 2.0f) / (float)count;
    float sx  = x + pad + iw * spring_pos;
    D2D1_RECT_F thumb = snap_rect(a, sx, y + pad, sx + iw, y + h - pad);
    fill_rose_gradient_rrect(a, thumb, (h - pad * 2.0f) * 0.5f, alpha, 0.02f);

    for (int i = 0; i < count; i++) {
        D2D1_RECT_F cell = snap_rect(a, x + pad + iw * i, y + pad, x + pad + iw * (i + 1), y + h - pad);
        add_hit(a, cell, base_hit_id + i);
        bool sel = (i == selected);
        bool hov = (a->hover_id == base_hit_id + i);
        if (!sel && hov) {
            fill_rrect(a, cell, (h - pad * 2.0f) * 0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.05f * alpha));
        }
        draw_text(a, labels[i], cell, a->fmt_small,
                  sel ? hex_col(0xF9FBFF, alpha) : hex_col(0xB8C0D2, alpha),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

static void draw_model_source_bar(SetupApp *a, float x, float y, float w, const char *custom_path,
                                  const char *default_hint, const char *btn_label, int browse_id, float alpha) {
    bool has_file = (custom_path && custom_path[0] != '\0');
    D2D1_RECT_F info = snap_rect(a, x, y, x + w - 102.0f, y + 30.0f);
    fill_glass_rrect(a, info, 9.0f, 0x0E111Au, alpha * 0.92f);

    char disp[280];
    if (has_file) snprintf(disp, sizeof(disp), "Local: %s", basename_of(custom_path));
    else          snprintf(disp, sizeof(disp), "%s", default_hint);

    if (has_file) {
        a->brush->SetColor(hex_col(0x5DD496, alpha));
        a->ssaa_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(info.left + 12.0f, y + 15.0f), 3.0f, 3.0f), a->brush);
    }
    draw_text(a, disp, snap_rect(a, info.left + (has_file ? 22.0f : 11.0f), y, info.right - 8.0f, y + 30.0f),
              has_file ? a->fmt_mono : a->fmt_caption,
              has_file ? hex_col(0x8BE6B8, alpha) : hex_col(0x7E879D, alpha));

    D2D1_RECT_F btn = snap_rect(a, x + w - 94.0f, y, x + w, y + 30.0f);
    add_hit(a, btn, browse_id);
    bool hov = (a->hover_id == browse_id);
    fill_glass_rrect(a, btn, 15.0f, hov ? 0x1F2433u : 0x141824u, alpha * 0.94f);
    draw_text(a, btn_label, btn, a->fmt_caption, hex_col(0xE2E7F2, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void draw_switch_row(SetupApp *a, float x, float y, float w, const char *label,
                            double anim_t, bool installed, int id, bool divider, float alpha) {
    D2D1_RECT_F row = snap_rect(a, x, y, x + w, y + 39.0f);
    add_hit(a, row, id);
    if (a->hover_id == id) {
        fill_rrect(a, row, 10.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.035f * alpha));
    }

    draw_text(a, label, snap_rect(a, x + 14.0f, y, x + w - 96.0f, y + 39.0f),
              a->fmt_label, hex_col(0xEAEDF6, alpha));

    if (installed) {
        a->brush->SetColor(hex_col(0x5DD496, alpha));
        a->ssaa_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + w - 76.0f, y + 19.5f), 3.0f, 3.0f), a->brush);
        draw_text(a, "Installed", snap_rect(a, x + w - 68.0f, y, x + w - 12.0f, y + 39.0f),
                  a->fmt_caption, hex_col(0x7FE4B0, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else {
        float sw = 38.0f, sh = 22.0f;
        float sx = snap(a, x + w - sw - 12.0f);
        float sy = snap(a, y + (39.0f - sh) * 0.5f);
        float t  = (float)clamp01(anim_t);
        D2D1_RECT_F swr = D2D1::RectF(sx, sy, sx + sw, sy + sh);
        if (t > 0.02f) {
            fill_glass_rrect(a, swr, sh * 0.5f, 0x1D2230u, alpha);
            fill_rose_gradient_rrect(a, swr, sh * 0.5f, alpha * t);
        } else {
            fill_glass_rrect(a, swr, sh * 0.5f, 0x1D2230u, alpha);
        }
        float kr = 8.0f;
        float kx = sx + 3.0f + kr + (sw - 6.0f - kr * 2.0f) * t;
        float ky = sy + sh * 0.5f;
        a->brush->SetColor(D2D1::ColorF(0.97f, 0.98f, 1.0f, alpha));
        a->ssaa_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, ky), kr, kr), a->brush);
    }

    if (divider) {
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float dy  = snap(a, y + 39.0f);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f * alpha));
        a->ssaa_rt->FillRectangle(D2D1::RectF(snap(a, x + 14.0f), dy, snap(a, x + w - 14.0f), dy + px1), a->brush);
    }
}

/* ---------------- State Mapping & Spring Update ---------------- */

static bool get_toggle_state(const SetupApp *a, int idx) {
    switch (idx) {
    case 0: return a->plan.install_wake;
    case 1: return a->plan.install_vdd;
    case 2: return a->plan.install_vigem;
    case 3: return a->plan.install_vmic;
    case 4: return a->plan.configure_firewall;
    case 5: return a->plan.install_browser_bridge;
    case 6: return a->plan.autostart;
    case 7: return a->plan.enable_server_on_boot;
    default: return false;
    }
}

static void toggle_index(SetupApp *a, int idx) {
    switch (idx) {
    case 0: a->plan.install_wake           = !a->plan.install_wake; break;
    case 1: a->plan.install_vdd            = !a->plan.install_vdd; break;
    case 2: a->plan.install_vigem          = !a->plan.install_vigem; break;
    case 3: a->plan.install_vmic           = !a->plan.install_vmic; break;
    case 4: a->plan.configure_firewall     = !a->plan.configure_firewall; break;
    case 5: a->plan.install_browser_bridge = !a->plan.install_browser_bridge; break;
    case 6: a->plan.autostart              = !a->plan.autostart; break;
    case 7: a->plan.enable_server_on_boot  = !a->plan.enable_server_on_boot; break;
    default: break;
    }
    a->mascot_pulse = 0.65;
}

static int dict_to_idx(RosieInstallModelChoice m) {
    if (m == ROSIE_INST_MODEL_E4B) return 0;
    if (m == ROSIE_INST_MODEL_E2B) return 1;
    return 2;
}

static double target_vram_ratio(const SetupApp *a) {
    uint64_t est = rosie_inst_plan_estimate_vram_mb(&a->plan);
    uint64_t cap = (a->hw.vram_mb > 0u) ? (uint64_t)a->hw.vram_mb : 8192ULL;
    return clamp01((double)est / (double)cap);
}

static void step_springs(SetupApp *a, double dt) {
    a->anim_time += dt;
    int nav_i = (a->page <= PAGE_DRIVERS) ? (int)a->page : 3;
    (void)rosie_spring_step(&a->sp_nav,        (double)nav_i,                  260.0 > 0 ? dt : dt);
    (void)rosie_spring_step(&a->sp_preset,     (double)a->plan.preset,         dt);
    (void)rosie_spring_step(&a->sp_lang,       (double)a->lang_idx,            dt);
    (void)rosie_spring_step(&a->sp_dict,       (double)dict_to_idx(a->plan.model), dt);
    (void)rosie_spring_step(&a->sp_tts,        (double)a->plan.tts,            dt);
    (void)rosie_spring_step(&a->sp_chat,       (double)a->plan.chat_model,     dt);
    (void)rosie_spring_step(&a->sp_vis,        (double)a->plan.vision_model,   dt);
    (void)rosie_spring_step(&a->sp_page_alpha, 1.0,                            dt);
    (void)rosie_spring_step(&a->sp_page_x,     0.0,                            dt);
    (void)rosie_spring_step(&a->sp_vram_ratio, target_vram_ratio(a),           dt);

    int pct = (int)InterlockedCompareExchange(&a->progress_pct, 0, 0);
    (void)rosie_spring_step(&a->sp_progress, (double)pct, dt);

    for (int i = 0; i < 8; i++) {
        (void)rosie_spring_step(&a->sp_tog[i], get_toggle_state(a, i) ? 1.0 : 0.0, dt);
    }

    a->mascot_pulse *= exp(-dt * 4.5);
    if (a->mascot_pulse < 0.005) a->mascot_pulse = 0.0;
}

/* ---------------- Main 2x2 SSAA Frame Render ---------------- */

static void render_setup(SetupApp *a) {
    if (!d2d_ensure_target(a)) return;

    int64_t now_us = rosie_time_monotonic_us();
    double dt = (a->last_frame_us > 0) ? ((double)(now_us - a->last_frame_us) / 1000000.0) : 0.016;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.050) dt = 0.050;
    a->last_frame_us = now_us;

    step_springs(a, dt);
    a->hit_count = 0;

    /* Pass 1: Draw entire UI onto the 2x2 supersampled offscreen render target */
    a->ssaa_rt->BeginDraw();
    a->ssaa_rt->Clear(hex_col(0x080A0F));
    draw_horizon_glow(a);

    /* Crisp 1-pixel vertical separator */
    {
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float vx  = snap(a, LEFT_COL_W);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f));
        a->ssaa_rt->FillRectangle(D2D1::RectF(vx, 28.0f, vx + px1, WIN_DIP_H - 28.0f), a->brush);
    }

    /* ---------------- LEFT STAGE: Floating Mascot + Wizard Steps + Hardware & VRAM Meter ---------------- */
    add_hit(a, snap_rect(a, LEFT_COL_W * 0.5f - 54.0f, 64.0f, LEFT_COL_W * 0.5f + 54.0f, 174.0f), HIT_MASCOT);
    draw_mascot_hero(a, LEFT_COL_W * 0.5f, 120.0f, 46.0f, dt);

    draw_text(a, "Rosie", snap_rect(a, 24.0f, 186.0f, LEFT_COL_W - 24.0f, 218.0f),
              a->fmt_brand, hex_col(0xF4F6FB), DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(a, "v2.24", snap_rect(a, 24.0f, 216.0f, LEFT_COL_W - 24.0f, 234.0f),
              a->fmt_caption, hex_col(0x737C92), DWRITE_TEXT_ALIGNMENT_CENTER);

    if (a->page <= PAGE_DRIVERS) {
        static const char *const kSteps[4] = { "Overview", "Voice & Speech", "Chat & Vision", "Drivers & System" };
        float nav_y0 = 252.0f;
        float nav_step = 34.0f;

        /* Smooth spring-gliding smoked-glass active step highlight */
        float ay = nav_y0 + (float)a->sp_nav.value * nav_step;
        fill_glass_rrect(a, snap_rect(a, 24.0f, ay, LEFT_COL_W - 24.0f, ay + 30.0f), 10.0f, 0x161B28u, 0.96f);

        for (int i = 0; i < 4; i++) {
            float sy = nav_y0 + i * nav_step;
            D2D1_RECT_F srect = snap_rect(a, 24.0f, sy, LEFT_COL_W - 24.0f, sy + 30.0f);
            add_hit(a, srect, HIT_NAV_0 + i);
            bool act = ((int)a->page == i);
            bool hov = (a->hover_id == HIT_NAV_0 + i);
            if (!act && hov) {
                fill_rrect(a, srect, 10.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.035f));
            }
            a->brush->SetColor(act ? D2D1::ColorF(kWildRose[0].r, kWildRose[0].g, kWildRose[0].b, 1.0f)
                                   : hex_col(0x454D62));
            a->ssaa_rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(40.0f, sy + 15.0f), act ? 3.5f : 2.3f, act ? 3.5f : 2.3f), a->brush);
            draw_text(a, kSteps[i], snap_rect(a, 54.0f, sy, LEFT_COL_W - 30.0f, sy + 30.0f),
                      a->fmt_small, act ? hex_col(0xF3F5FA) : hex_col(0x8891A8));
        }
    }

    /* Hardware & Read-Only Preset VRAM Telemetry Card (smoked glass + top specular sheen) */
    {
        float hx = 22.0f, hy = WIN_DIP_H - 134.0f, hw = LEFT_COL_W - 44.0f, hh = 112.0f;
        fill_glass_rrect(a, snap_rect(a, hx, hy, hx + hw, hy + hh), 14.0f, 0x10141Eu, 0.94f);

        draw_text(a, a->hw.gpu_name, snap_rect(a, hx + 12.0f, hy + 10.0f, hx + hw - 12.0f, hy + 28.0f),
                  a->fmt_small, hex_col(0xEDF0F8));

        char ram_line[80];
        if (a->hw.ram_total_mb >= 1024ULL) {
            snprintf(ram_line, sizeof(ram_line), "%.0f GB RAM · %.0f GB VRAM",
                     (double)a->hw.ram_total_mb / 1024.0,
                     (double)(a->hw.vram_mb > 0u ? a->hw.vram_mb : 0u) / 1024.0);
        } else {
            snprintf(ram_line, sizeof(ram_line), "%.0f GB VRAM",
                     (double)(a->hw.vram_mb > 0u ? a->hw.vram_mb : 0u) / 1024.0);
        }
        draw_text(a, ram_line, snap_rect(a, hx + 12.0f, hy + 28.0f, hx + hw - 12.0f, hy + 44.0f),
                  a->fmt_caption, hex_col(0x7D869C));

        /* Read-only animated Preset VRAM gauge */
        uint64_t est_vram = rosie_inst_plan_estimate_vram_mb(&a->plan);
        uint64_t cap_vram = (a->hw.vram_mb > 0u) ? (uint64_t)a->hw.vram_mb : 8192ULL;
        bool tight = (est_vram > (cap_vram * 85ULL) / 100ULL);
        bool over  = (est_vram > cap_vram);

        char vram_lbl[64];
        snprintf(vram_lbl, sizeof(vram_lbl), "Estimated VRAM · %.1f / %.0f GB",
                 (double)est_vram / 1024.0, (double)cap_vram / 1024.0);
        draw_text(a, vram_lbl, snap_rect(a, hx + 12.0f, hy + 52.0f, hx + hw - 12.0f, hy + 68.0f),
                  a->fmt_caption, over ? hex_col(0xF59D56) : hex_col(0xB8C1D4));

        D2D1_RECT_F bar_tr = snap_rect(a, hx + 12.0f, hy + 72.0f, hx + hw - 12.0f, hy + 80.0f);
        fill_rrect(a, bar_tr, 4.0f, hex_col(0x1B2030));
        float fill_w = (bar_tr.right - bar_tr.left) * (float)clamp01(a->sp_vram_ratio.value);
        if (fill_w > 3.0f) {
            D2D1_RECT_F bar_fl = D2D1::RectF(bar_tr.left, bar_tr.top, bar_tr.left + fill_w, bar_tr.bottom);
            if (over)       fill_rrect(a, bar_fl, 4.0f, hex_col(0xEE8B48));
            else if (tight) fill_rrect(a, bar_fl, 4.0f, hex_col(0xE8AE4C));
            else            fill_rose_gradient_rrect(a, bar_fl, 4.0f, 1.0f);
        }

        uint64_t disk_mb = rosie_inst_plan_estimate_mb(&a->plan, &a->hw);
        char disk_lbl[64];
        if (disk_mb >= 1024ULL) snprintf(disk_lbl, sizeof(disk_lbl), "Install size ~%.1f GB", (double)disk_mb / 1024.0);
        else                    snprintf(disk_lbl, sizeof(disk_lbl), "Install size ~%llu MB", (unsigned long long)disk_mb);
        draw_text(a, disk_lbl, snap_rect(a, hx + 12.0f, hy + 88.0f, hx + hw - 12.0f, hy + 104.0f),
                  a->fmt_caption, hex_col(0x6D768C));
    }

    /* ---------------- TOP-RIGHT WINDOW CONTROLS (Minimize / Close) ---------------- */
    {
        D2D1_RECT_F min_rc = snap_rect(a, WIN_DIP_W - 76.0f, 18.0f, WIN_DIP_W - 48.0f, 46.0f);
        D2D1_RECT_F cls_rc = snap_rect(a, WIN_DIP_W - 42.0f, 18.0f, WIN_DIP_W - 14.0f, 46.0f);
        add_hit(a, min_rc, HIT_MINIMIZE);
        add_hit(a, cls_rc, HIT_CLOSE);
        if (a->hover_id == HIT_MINIMIZE) fill_rrect(a, min_rc, 14.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.06f));
        if (a->hover_id == HIT_CLOSE)    fill_rrect(a, cls_rc, 14.0f, D2D1::ColorF(0.89f, 0.34f, 0.43f, 0.24f));
        draw_text(a, "–", min_rc, a->fmt_label, hex_col(0x8D95AA), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(a, "×", cls_rc, a->fmt_label, a->hover_id == HIT_CLOSE ? hex_col(0xF898A8) : hex_col(0x8D95AA),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    /* ---------------- RIGHT WORKSPACE (Animated Multi-Step Wizard) ---------------- */
    const float pa = (float)clamp01(a->sp_page_alpha.value);
    const float rx = LEFT_COL_W + 38.0f + (float)a->sp_page_x.value;
    const float rw = WIN_DIP_W - (LEFT_COL_W + 38.0f) - 38.0f;

    if (a->page == PAGE_OVERVIEW) {
        float y = 50.0f;
        draw_text(a, "Overview", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(0xF4F6FB, pa));
        y += 32.0f;
        draw_text(a, "Choose a starting setup profile. Full Suite enables local voice and AI; Stream Host installs only the lightweight desktop streaming server.",
                  snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(0x8E97AD, pa));
        y += 54.0f;

        draw_text(a, "Setup mode", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        static const char *const kPresets[3] = { "Full Suite", "Stream Host", "Custom" };
        draw_segmented_pill(a, rx, y, rw, 38.0f, kPresets, 3, (int)a->plan.preset,
                            (float)a->sp_preset.value, HIT_PRESET_0, pa);
        y += 62.0f;

        draw_text(a, "Spoken language", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        draw_segmented_pill(a, rx, y, 260.0f, 36.0f, kLangLabels, 4, a->lang_idx,
                            (float)a->sp_lang.value, HIT_LANG_0, pa);
        y += 60.0f;

        draw_text(a, "Install folder", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        D2D1_RECT_F fbox = snap_rect(a, rx, y, rx + rw - 98.0f, y + 36.0f);
        fill_glass_rrect(a, fbox, 10.0f, 0x10131Du, pa * 0.96f);
        draw_text(a, a->plan.install_dir, snap_rect(a, fbox.left + 12.0f, fbox.top, fbox.right - 10.0f, fbox.bottom),
                  a->fmt_mono, hex_col(0xD4D9E6, pa));
        draw_button(a, snap_rect(a, rx + rw - 88.0f, y, rx + rw, y + 36.0f), "Browse", HIT_BROWSE_DIR, false, pa);
        y += 52.0f;

        draw_text(a, "Everything here can be changed anytime later in Settings.",
                  snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(0x737C92, pa));

        /* Footer */
        draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    "Next", HIT_NEXT, true, pa);
    } else if (a->page == PAGE_VOICE) {
        float y = 50.0f;
        draw_text(a, "Voice & Speech", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(0xF4F6FB, pa));
        y += 32.0f;
        draw_text(a, "Dictation transcribes your voice locally. Text-to-speech lets Rosie speak replies aloud. Point to existing files or let Rosie download them later.",
                  snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(0x8E97AD, pa));
        y += 58.0f;

        draw_text(a, "Dictation model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        static const char *const kDicts[3] = { "Gemma 4 E4B", "Gemma 4 E2B", "None" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, kDicts, 3, dict_to_idx(a->plan.model),
                            (float)a->sp_dict.value, HIT_DICT_0, pa);
        y += 44.0f;
        draw_model_source_bar(a, rx, y, rw, a->plan.dictation_path,
                              a->plan.model == ROSIE_INST_MODEL_NONE ? "No local dictation model" : "Download automatically on first launch",
                              "Browse .gguf", HIT_BROWSE_DICT, pa);
        y += 56.0f;

        draw_text(a, "Text-to-speech (TTS)", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        static const char *const kTts[4] = { "Supertonic 3", "Chatterbox", "Qwen3-TTS", "Off" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, kTts, 4, (int)a->plan.tts,
                            (float)a->sp_tts.value, HIT_TTS_0, pa);
        y += 44.0f;
        draw_model_source_bar(a, rx, y, rw, a->plan.tts_path,
                              a->plan.tts == ROSIE_INST_TTS_SUPERTONIC3 ? "CPU ONNX · 0 MB VRAM" :
                              (a->plan.tts == ROSIE_INST_TTS_OFF ? "Voice replies disabled" : "GPU neural TTS folder"),
                              "Browse folder", HIT_BROWSE_TTS, pa);
        y += 48.0f;

        draw_text(a, "All model choices can be swapped anytime in Settings.",
                  snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(0x737C92, pa));

        draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
        draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f), "Next", HIT_NEXT, true, pa);
    } else if (a->page == PAGE_CHAT_VISION) {
        float y = 50.0f;
        draw_text(a, "Chat & Vision", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(0xF4F6FB, pa));
        y += 32.0f;
        draw_text(a, "Choose local models for voice chat, desktop actions, and screen reading. Specialist slots load on demand and share VRAM cleanly.",
                  snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(0x8E97AD, pa));
        y += 58.0f;

        draw_text(a, "Chat & agent model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        static const char *const kChats[4] = { "Shared", "Qwen 3.5 9B", "Gemma 4 E4B", "API / None" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, kChats, 4, (int)a->plan.chat_model,
                            (float)a->sp_chat.value, HIT_CHAT_0, pa);
        y += 44.0f;
        draw_model_source_bar(a, rx, y, rw, a->plan.chat_path,
                              a->plan.chat_model == ROSIE_INST_CHAT_SHARED ? "Reuses dictation model (0 extra VRAM)" :
                              (a->plan.chat_model == ROSIE_INST_CHAT_NONE ? "Configure cloud/API provider in Settings" : "Select local GGUF or fetch in Settings"),
                              "Browse .gguf", HIT_BROWSE_CHAT, pa);
        y += 56.0f;

        draw_text(a, "Vision model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(0xDCE1EE, pa));
        y += 26.0f;
        static const char *const kVis[4] = { "Auto", "Qwen 3 VL 8B", "Gemma 4", "Off" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, kVis, 4, (int)a->plan.vision_model,
                            (float)a->sp_vis.value, HIT_VIS_0, pa);
        y += 44.0f;
        draw_model_source_bar(a, rx, y, rw, a->plan.vision_path,
                              a->plan.vision_model == ROSIE_INST_VISION_OFF ? "Screen reading disabled" : "On-demand screen grounding model",
                              "Browse .gguf", HIT_BROWSE_VISION, pa);
        y += 48.0f;

        draw_text(a, "You can add cloud APIs or switch local GGUF files anytime in Settings.",
                  snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(0x737C92, pa));

        draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
        draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f), "Next", HIT_NEXT, true, pa);
    } else if (a->page == PAGE_DRIVERS) {
        float y = 46.0f;
        draw_text(a, "Drivers & System", snap_rect(a, rx, y, rx + rw, y + 28.0f), a->fmt_title, hex_col(0xF4F6FB, pa));
        y += 30.0f;
        draw_text(a, "Optional drivers for virtual 2nd monitors, gamepads, and local network pairing. Already-installed drivers are skipped automatically.",
                  snap_rect(a, rx, y, rx + rw, y + 36.0f), a->fmt_body, hex_col(0x8E97AD, pa));
        y += 44.0f;

        D2D1_RECT_F grp = snap_rect(a, rx, y, rx + rw, y + 39.0f * 8.0f);
        fill_glass_rrect(a, grp, 14.0f, 0x10141Eu, pa * 0.94f);

        static const char *const kLabels[8] = {
            "Hey Rosie wake word",
            "2nd monitor driver",
            "Gamepad driver",
            "PC mic bridge",
            "Windows Firewall (port 7878)",
            "Browser bridge",
            "Start with Windows",
            "Host server on boot",
        };
        const bool installed[8] = {
            false,
            a->hw.has_vdd,
            a->hw.has_vigem,
            a->hw.has_vmic_driver,
            false,
            false,
            false,
            false,
        };
        for (int i = 0; i < 8; i++) {
            draw_switch_row(a, rx, y + i * 39.0f, rw, kLabels[i],
                            a->sp_tog[i].value, installed[i], HIT_TOG_0 + i, i < 7, pa);
        }

        draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
        draw_button(a, snap_rect(a, rx + rw - 134.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    a->hw.has_existing_install ? "Update" : "Install", HIT_INSTALL, true, pa);
    } else if (a->page == PAGE_INSTALLING) {
        char st[256];
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(st, a->status_msg, sizeof(st));
        LeaveCriticalSection(&a->mu);

        float pct_smooth = (float)clamp01(a->sp_progress.value / 100.0);
        float cy = 236.0f;

        draw_text(a, st, snap_rect(a, rx, cy, rx + rw, cy + 28.0f), a->fmt_title, hex_col(0xF2F4FA, pa));

        D2D1_RECT_F tr = snap_rect(a, rx, cy + 40.0f, rx + rw, cy + 48.0f);
        fill_glass_rrect(a, tr, 4.0f, 0x151926u, pa);
        float fw = (tr.right - tr.left) * pct_smooth;
        if (fw > 4.0f) {
            fill_rose_gradient_rrect(a, D2D1::RectF(tr.left, tr.top, tr.left + fw, tr.bottom), 4.0f, pa);
        }

        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%d%%", (int)lrint(pct_smooth * 100.0f));
        draw_text(a, pbuf, snap_rect(a, rx, cy + 58.0f, rx + rw, cy + 78.0f), a->fmt_small, hex_col(0x8891A8, pa));
    } else if (a->page == PAGE_DONE) {
        float y = 52.0f;
        draw_text(a, a->install_ok ? "Ready to pair" : a->error_msg,
                  snap_rect(a, rx, y, rx + rw, y + 32.0f),
                  a->fmt_title, a->install_ok ? hex_col(0xF4F6FB, pa) : hex_col(0xF58080, pa));
        y += 48.0f;

        if (a->install_ok) {
            if (a->pair_qr_valid && a->pair_qr.size > 0) {
                float qsz = 186.0f;
                D2D1_RECT_F qcard = snap_rect(a, rx, y, rx + qsz, y + qsz);
                fill_rrect(a, qcard, 14.0f, hex_col(0xF8FAFD, pa));
                float qz = 12.0f;
                float cell = (qsz - qz * 2.0f) / (float)a->pair_qr.size;
                a->brush->SetColor(hex_col(0x0B0D12, pa));
                for (int qy = 0; qy < a->pair_qr.size; qy++) {
                    for (int qx = 0; qx < a->pair_qr.size; qx++) {
                        if (rosie_qr_get(&a->pair_qr, qx, qy)) {
                            a->ssaa_rt->FillRectangle(
                                D2D1::RectF(qcard.left + qz + qx * cell, qcard.top + qz + qy * cell,
                                            qcard.left + qz + (qx + 1) * cell + 0.25f,
                                            qcard.top  + qz + (qy + 1) * cell + 0.25f),
                                a->brush
                            );
                        }
                    }
                }
            }

            float kx = rx + 208.0f;
            float kw = rw - 208.0f;
            char i1[128], i2[128], i3[128];
            snprintf(i1, sizeof(i1), "%s:7878", a->pair_ip[0] ? a->pair_ip : "127.0.0.1");
            snprintf(i2, sizeof(i2), "%.16s…", a->secret_key[0] ? a->secret_key : "—");
            snprintf(i3, sizeof(i3), "%.16s…", a->host_key[0]   ? a->host_key   : "—");

            draw_text(a, "Host",       snap_rect(a, kx, y + 6.0f,   kx + kw, y + 22.0f), a->fmt_caption, hex_col(0x7D869C, pa));
            draw_text(a, i1,           snap_rect(a, kx, y + 24.0f,  kx + kw, y + 44.0f), a->fmt_mono,    hex_col(0xEAEDF6, pa));
            draw_text(a, "Secret Key", snap_rect(a, kx, y + 58.0f,  kx + kw, y + 74.0f), a->fmt_caption, hex_col(0x7D869C, pa));
            draw_text(a, i2,           snap_rect(a, kx, y + 76.0f,  kx + kw, y + 96.0f), a->fmt_mono,    hex_col(0xB8C0D4, pa));
            draw_text(a, "Host Key",   snap_rect(a, kx, y + 110.0f, kx + kw, y + 126.0f), a->fmt_caption, hex_col(0x7D869C, pa));
            draw_text(a, i3,           snap_rect(a, kx, y + 128.0f, kx + kw, y + 148.0f), a->fmt_mono,    hex_col(0xB8C0D4, pa));

            float by = y + 210.0f;
            float bw = (rw - 16.0f) / 3.0f;
            draw_button(a, snap_rect(a, rx,                   by, rx + bw,           by + 34.0f), "Copy Link",       HIT_COPY_LINK,    false, pa);
            draw_button(a, snap_rect(a, rx + bw + 8.0f,       by, rx + bw * 2 + 8.0f, by + 34.0f), "Copy Secret Key", HIT_COPY_SECRET,  false, pa);
            draw_button(a, snap_rect(a, rx + (bw + 8.0f) * 2, by, rx + rw,           by + 34.0f), "Copy Host Key",   HIT_COPY_HOSTKEY, false, pa);
        }

        if (!a->install_ok) {
            draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
        }
        draw_button(a, snap_rect(a, rx + rw - 148.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    a->install_ok ? "Launch Rosie" : "Close", a->install_ok ? HIT_LAUNCH : HIT_CLOSE, true, pa);
    } else if (a->page == PAGE_UNINSTALL) {
        float y = 185.0f;
        draw_text(a, "Remove Rosie from this PC?", snap_rect(a, rx, y, rx + rw, y + 32.0f),
                  a->fmt_title, hex_col(0xF4F6FB, pa));
        draw_button(a, snap_rect(a, rx, y + 56.0f, rx + 128.0f, y + 92.0f), "Uninstall", HIT_DO_UNINSTALL, true, pa);
        draw_button(a, snap_rect(a, rx + 140.0f, y + 56.0f, rx + 244.0f, y + 92.0f), "Cancel", HIT_CLOSE, false, pa);
    }

    if (a->toast_msg[0] && GetTickCount64() < a->toast_until_ms) {
        draw_text(a, a->toast_msg, snap_rect(a, rx, WIN_DIP_H - 96.0f, rx + rw, WIN_DIP_H - 74.0f),
                  a->fmt_caption, D2D1::ColorF(kWildRose[2].r, kWildRose[2].g, kWildRose[2].b, 0.95f));
    }

    HRESULT hr = a->ssaa_rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) { d2d_discard_target(a); return; }

    /* Pass 2: Downsample 2x2 SSAA bitmap onto window render target with bilinear filtering */
    ID2D1Bitmap *ssaa_bmp = NULL;
    if (SUCCEEDED(a->ssaa_rt->GetBitmap(&ssaa_bmp)) && ssaa_bmp) {
        a->rt->BeginDraw();
        D2D1_SIZE_F dst_sz = a->rt->GetSize();
        a->rt->DrawBitmap(ssaa_bmp, D2D1::RectF(0.0f, 0.0f, dst_sz.width, dst_sz.height),
                          1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        hr = a->rt->EndDraw();
        ssaa_bmp->Release();
        if (hr == D2DERR_RECREATE_TARGET) d2d_discard_target(a);
    }
}

static int hit_test_dip(const SetupApp *a, float xd, float yd) {
    for (int i = a->hit_count - 1; i >= 0; i--) {
        const D2D1_RECT_F &r = a->hits[i].rc;
        if (xd >= r.left && xd <= r.right && yd >= r.top && yd <= r.bottom) return a->hits[i].id;
    }
    return HIT_NONE;
}

static void show_toast(SetupApp *a, const char *msg) {
    rosie_strlcpy(a->toast_msg, msg, sizeof(a->toast_msg));
    a->toast_until_ms = GetTickCount64() + 2400ULL;
}

static LRESULT CALLBACK setup_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        render_setup(&g_s);
        return 0;
    case WM_APP + 1:
        transition_to_page(&g_s, PAGE_DONE);
        return 0;
    case WM_SIZE:
        d2d_discard_target(&g_s);
        return 0;
    case WM_NCHITTEST: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        float xd = (float)pt.x / g_s.dpi_scale;
        float yd = (float)pt.y / g_s.dpi_scale;
        if (hit_test_dip(&g_s, xd, yd) == HIT_NONE && (yd < 48.0f || xd < LEFT_COL_W)) {
            return HTCAPTION;
        }
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        g_s.mouse_x_dip = (float)(short)LOWORD(lp) / g_s.dpi_scale;
        g_s.mouse_y_dip = (float)(short)HIWORD(lp) / g_s.dpi_scale;
        g_s.hover_id = hit_test_dip(&g_s, g_s.mouse_x_dip, g_s.mouse_y_dip);
        return 0;
    }
    case WM_LBUTTONDOWN: {
        float xd = (float)(short)LOWORD(lp) / g_s.dpi_scale;
        float yd = (float)(short)HIWORD(lp) / g_s.dpi_scale;
        g_s.press_id = hit_test_dip(&g_s, xd, yd);
        return 0;
    }
    case WM_LBUTTONUP: {
        float xd = (float)(short)LOWORD(lp) / g_s.dpi_scale;
        float yd = (float)(short)HIWORD(lp) / g_s.dpi_scale;
        int id = hit_test_dip(&g_s, xd, yd);
        g_s.press_id = HIT_NONE;

        if (id >= HIT_NAV_0 && id <= HIT_NAV_3) {
            transition_to_page(&g_s, (SetupPage)(id - HIT_NAV_0));
            return 0;
        }
        if (id >= HIT_LANG_0 && id <= HIT_LANG_3) {
            g_s.lang_idx = id - HIT_LANG_0;
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            return 0;
        }
        if (id >= HIT_TOG_0 && id <= HIT_TOG_7) {
            toggle_index(&g_s, id - HIT_TOG_0);
            return 0;
        }
        switch (id) {
        case HIT_MASCOT:
            g_s.mascot_pulse = 1.0;
            g_s.mascot_wake_pulse = true;
            break;
        case HIT_CLOSE: PostQuitMessage(0); break;
        case HIT_MINIMIZE: ShowWindow(hwnd, SW_MINIMIZE); break;
        case HIT_PREV:
            if (g_s.page == PAGE_DONE) transition_to_page(&g_s, PAGE_DRIVERS);
            else if (g_s.page > PAGE_OVERVIEW && g_s.page <= PAGE_DRIVERS) {
                transition_to_page(&g_s, (SetupPage)((int)g_s.page - 1));
            }
            break;
        case HIT_NEXT:
            if (g_s.page < PAGE_DRIVERS) {
                transition_to_page(&g_s, (SetupPage)((int)g_s.page + 1));
            }
            break;
        case HIT_BROWSE_DIR:
            if (browse_folder_dialog(hwnd, L"Choose Rosie install folder", true,
                                     g_s.plan.install_dir, sizeof(g_s.plan.install_dir))) {
                auto_detect_existing_models(&g_s.plan);
                show_toast(&g_s, "Install folder updated");
            }
            break;
        case HIT_BROWSE_DICT:
            if (browse_gguf_file(hwnd, L"Select dictation GGUF model",
                                 g_s.plan.dictation_path, sizeof(g_s.plan.dictation_path))) {
                if (g_s.plan.model == ROSIE_INST_MODEL_NONE) g_s.plan.model = ROSIE_INST_MODEL_E4B;
                show_toast(&g_s, "Dictation model selected");
            }
            break;
        case HIT_BROWSE_TTS:
            if (browse_folder_dialog(hwnd, L"Select TTS model folder", false,
                                     g_s.plan.tts_path, sizeof(g_s.plan.tts_path))) {
                if (g_s.plan.tts == ROSIE_INST_TTS_OFF) g_s.plan.tts = ROSIE_INST_TTS_SUPERTONIC3;
                show_toast(&g_s, "TTS folder selected");
            }
            break;
        case HIT_BROWSE_CHAT:
            if (browse_gguf_file(hwnd, L"Select Chat & Agent GGUF model",
                                 g_s.plan.chat_path, sizeof(g_s.plan.chat_path))) {
                if (g_s.plan.chat_model == ROSIE_INST_CHAT_NONE || g_s.plan.chat_model == ROSIE_INST_CHAT_SHARED) {
                    g_s.plan.chat_model = ROSIE_INST_CHAT_QWEN35_9B;
                }
                show_toast(&g_s, "Chat & agent model selected");
            }
            break;
        case HIT_BROWSE_VISION:
            if (browse_gguf_file(hwnd, L"Select Vision GGUF model",
                                 g_s.plan.vision_path, sizeof(g_s.plan.vision_path))) {
                if (g_s.plan.vision_model == ROSIE_INST_VISION_OFF) {
                    g_s.plan.vision_model = ROSIE_INST_VISION_QWEN3_VL_8B;
                }
                show_toast(&g_s, "Vision model selected");
            }
            break;
        case HIT_PRESET_0:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_FULL, &g_s.hw);
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            g_s.mascot_pulse = 0.85;
            g_s.mascot_wake_pulse = true;
            break;
        case HIT_PRESET_1:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_STREAM_HOST, &g_s.hw);
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            g_s.mascot_pulse = 0.85;
            break;
        case HIT_PRESET_2:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_CUSTOM, &g_s.hw);
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            transition_to_page(&g_s, PAGE_VOICE);
            break;
        case HIT_DICT_0: g_s.plan.model = ROSIE_INST_MODEL_E4B;  g_s.mascot_pulse = 0.55; break;
        case HIT_DICT_1: g_s.plan.model = ROSIE_INST_MODEL_E2B;  g_s.mascot_pulse = 0.55; break;
        case HIT_DICT_2: g_s.plan.model = ROSIE_INST_MODEL_NONE; g_s.plan.dictation_path[0] = '\0'; break;
        case HIT_TTS_0:  g_s.plan.tts = ROSIE_INST_TTS_SUPERTONIC3; break;
        case HIT_TTS_1:  g_s.plan.tts = ROSIE_INST_TTS_CHATTERBOX;  break;
        case HIT_TTS_2:  g_s.plan.tts = ROSIE_INST_TTS_QWEN3_TTS;   break;
        case HIT_TTS_3:  g_s.plan.tts = ROSIE_INST_TTS_OFF; g_s.plan.tts_path[0] = '\0'; break;
        case HIT_CHAT_0: g_s.plan.chat_model = ROSIE_INST_CHAT_SHARED; g_s.plan.chat_path[0] = '\0'; break;
        case HIT_CHAT_1: g_s.plan.chat_model = ROSIE_INST_CHAT_QWEN35_9B;  break;
        case HIT_CHAT_2: g_s.plan.chat_model = ROSIE_INST_CHAT_GEMMA4_E4B; break;
        case HIT_CHAT_3: g_s.plan.chat_model = ROSIE_INST_CHAT_NONE; g_s.plan.chat_path[0] = '\0'; break;
        case HIT_VIS_0:  g_s.plan.vision_model = ROSIE_INST_VISION_AUTO;        break;
        case HIT_VIS_1:  g_s.plan.vision_model = ROSIE_INST_VISION_QWEN3_VL_8B; break;
        case HIT_VIS_2:  g_s.plan.vision_model = ROSIE_INST_VISION_GEMMA4;      break;
        case HIT_VIS_3:  g_s.plan.vision_model = ROSIE_INST_VISION_OFF; g_s.plan.vision_path[0] = '\0'; break;
        case HIT_INSTALL:
            rosie_spring_reset(&g_s.sp_progress, 0.0);
            InterlockedExchange(&g_s.progress_pct, 4);
            transition_to_page(&g_s, PAGE_INSTALLING);
            g_s.worker = CreateThread(NULL, 0, install_worker_thread, &g_s, 0, NULL);
            break;
        case HIT_COPY_LINK:
            show_toast(&g_s, setup_copy_utf8(hwnd, g_s.pair_uri) ? "Copied link" : "Clipboard busy");
            break;
        case HIT_COPY_SECRET:
            show_toast(&g_s, setup_copy_utf8(hwnd, g_s.secret_key) ? "Copied Secret Key" : "Clipboard busy");
            break;
        case HIT_COPY_HOSTKEY:
            show_toast(&g_s, setup_copy_utf8(hwnd, g_s.host_key) ? "Copied Host Key" : "Clipboard busy");
            break;
        case HIT_LAUNCH: {
            char exe_p[380];
            snprintf(exe_p, sizeof(exe_p), "%s\\rosie.exe", g_s.plan.install_dir);
            wchar_t wexe[MAX_PATH * 2], wdir[MAX_PATH * 2];
            utf8_to_wide(exe_p, wexe, (int)(sizeof(wexe) / sizeof(wexe[0])));
            utf8_to_wide(g_s.plan.install_dir, wdir, (int)(sizeof(wdir) / sizeof(wdir[0])));
            if (file_exists_u8(exe_p)) ShellExecuteW(NULL, L"open", wexe, NULL, wdir, SW_SHOWNORMAL);
            PostQuitMessage(0);
            break;
        }
        case HIT_DO_UNINSTALL:
            perform_clean_uninstall(&g_s);
            break;
        default: break;
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursor(NULL, g_s.hover_id != HIT_NONE ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && g_s.page != PAGE_INSTALLING) {
            PostQuitMessage(0);
            return 0;
        }
        break;
    case WM_PAINT:
        ValidateRect(hwnd, NULL);
        render_setup(&g_s);
        return 0;
    case WM_DESTROY:
        KillTimer(hwnd, SETUP_TIMER);
        d2d_discard_target(&g_s);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int nshow) {
    (void)hp; (void)nshow;
    init_per_monitor_dpi();
    (void)CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);

    memset(&g_s, 0, sizeof(g_s));
    InitializeCriticalSection(&g_s.mu);
    rosie_mascot_init(&g_s.mascot, 0x52051E01u);

    if (cmd && strstr(cmd, "--apply-admin")) {
        int fw = 0, vigem = 0, vdd = 0, vmic = 0;
        char cdir[320] = "";
        const char *p = strstr(cmd, "--apply-admin") + 13;
        (void)sscanf(p, "%d %d %d %d \"%319[^\"]\"", &fw, &vigem, &vdd, &vmic, cdir);
        apply_admin_tasks(fw != 0, vigem != 0, vdd != 0, vmic != 0, cdir);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return 0;
    }

    detect_host_hardware(&g_s.hw);
    resolve_default_install_dir(g_s.plan.install_dir, sizeof(g_s.plan.install_dir));
    rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_FULL, &g_s.hw);
    auto_detect_existing_models(&g_s.plan);

    if (cmd && strstr(cmd, "--headless-test")) {
        char tdir[260] = "";
        const char *p = strstr(cmd, "--headless-test") + 15;
        if (sscanf(p, " \"%259[^\"]\"", tdir) == 1 || sscanf(p, " %259s", tdir) == 1) {
            rosie_strlcpy(g_s.plan.install_dir, tdir, sizeof(g_s.plan.install_dir));
        }
        rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_STREAM_HOST, &g_s.hw);
        bool ok = run_install_pipeline(&g_s, true);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return ok ? 0 : 2;
    }

    g_s.lang_idx = 0;
    rosie_spring_init(&g_s.sp_nav,        0.0,                                 280.0, 29.0);
    rosie_spring_init(&g_s.sp_preset,     (double)g_s.plan.preset,             260.0, 28.0);
    rosie_spring_init(&g_s.sp_lang,       0.0,                                 260.0, 28.0);
    rosie_spring_init(&g_s.sp_dict,       (double)dict_to_idx(g_s.plan.model), 260.0, 28.0);
    rosie_spring_init(&g_s.sp_tts,        (double)g_s.plan.tts,                260.0, 28.0);
    rosie_spring_init(&g_s.sp_chat,       (double)g_s.plan.chat_model,         260.0, 28.0);
    rosie_spring_init(&g_s.sp_vis,        (double)g_s.plan.vision_model,       260.0, 28.0);
    rosie_spring_init(&g_s.sp_page_alpha, 0.0,                                 200.0, 26.0);
    rosie_spring_init(&g_s.sp_page_x,     18.0,                                200.0, 26.0);
    rosie_spring_init(&g_s.sp_vram_ratio, target_vram_ratio(&g_s),             140.0, 22.0);
    rosie_spring_init(&g_s.sp_progress,   0.0,                                 120.0, 20.0);
    for (int i = 0; i < 8; i++) {
        rosie_spring_init(&g_s.sp_tog[i], get_toggle_state(&g_s, i) ? 1.0 : 0.0, 320.0, 30.0);
    }
    g_s.mouse_x_dip = LEFT_COL_W * 0.5f;
    g_s.mouse_y_dip = 120.0f;

    g_s.uninstall_mode = (cmd && strstr(cmd, "--uninstall") != NULL);
    g_s.manage_mode    = (cmd && strstr(cmd, "--manage") != NULL);
    g_s.page           = g_s.uninstall_mode ? PAGE_UNINSTALL : PAGE_OVERVIEW;

    WNDCLASSEXW wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = setup_wndproc;
    wc.hInstance     = hi;
    wc.hCursor       = LoadCursor(NULL, IDC_ARROW);
    wc.lpszClassName = L"RosieSetupWnd";
    RegisterClassExW(&wc);

    g_s.dpi_scale = query_dpi_scale(NULL);
    int pw = (int)(WIN_DIP_W * g_s.dpi_scale + 0.5f);
    int ph = (int)(WIN_DIP_H * g_s.dpi_scale + 0.5f);
    int sx = (GetSystemMetrics(SM_CXSCREEN) - pw) / 2;
    int sy = (GetSystemMetrics(SM_CYSCREEN) - ph) / 2;

    g_s.hwnd = CreateWindowExW(0, L"RosieSetupWnd", L"Rosie Setup",
                               WS_POPUP | WS_VISIBLE | WS_MINIMIZEBOX,
                               sx, sy, pw, ph, NULL, NULL, hi, NULL);
    g_s.dpi_scale = query_dpi_scale(g_s.hwnd);

    BOOL dark = TRUE;
    DWORD corners = 2; /* DWMWCP_ROUND */
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));

    if (!d2d_init(&g_s)) {
        MessageBoxW(NULL, L"Direct2D initialization failed.", L"Rosie Setup", MB_OK | MB_ICONERROR);
        DestroyWindow(g_s.hwnd);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return 1;
    }

    timeBeginPeriod(1);
    SetTimer(g_s.hwnd, SETUP_TIMER, 8, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    timeEndPeriod(1);

    if (g_s.worker) {
        WaitForSingleObject(g_s.worker, 5000);
        CloseHandle(g_s.worker);
    }
    if (g_s.round_stroke) g_s.round_stroke->Release();
    if (g_s.fmt_brand)    g_s.fmt_brand->Release();
    if (g_s.fmt_title)    g_s.fmt_title->Release();
    if (g_s.fmt_label)    g_s.fmt_label->Release();
    if (g_s.fmt_body)     g_s.fmt_body->Release();
    if (g_s.fmt_small)    g_s.fmt_small->Release();
    if (g_s.fmt_caption)  g_s.fmt_caption->Release();
    if (g_s.fmt_mono)     g_s.fmt_mono->Release();
    if (g_s.dw_fac)       g_s.dw_fac->Release();
    if (g_s.d2d_fac)      g_s.d2d_fac->Release();
    DeleteCriticalSection(&g_s.mu);
    CoUninitialize();
    return 0;
}
