/* Rosie for Windows — Native C++17 Direct2D/DirectWrite Setup & Manager (`RosieSetup.exe`).
 *
 * Authentic Rosie Design Language (1:1 parity with `rosie-website` & desktop `ui_pill.c` / `win_gpu.cpp`):
 *  - Restrained Smoked Rose-Charcoal palette (`#171314` canvas, `#201A1C` smoked pills, `#F4EEEE` ink,
 *    `#E55E73` Wild Rose, `#F491A0` Blush, `#6CC9A2` Sage, `#E8BA62` Gold) — ZERO solid bright pink boxes!
 *  - Authentic `.rosie-btn-primary` under-glow pills: dark smoked glass + clipped bottom radial
 *    Wild-Rose under-glow + razor-thin fading bottom shimmer rim + top specular glass sheen
 *  - Analytical Signed-Distance-Field (SDF) anti-aliased cached BGRA bitmap surfaces + 3x3 localized
 *    SSAA Wild-Rose mascot = ZERO countable pixels & ZERO Wine D2D gradient bugs at locked 60-144 FPS
 *  - Full `TravelingMascot.tsx` opening physics choreography (3D tilted water-slide bowl -> Newtonian
 *    ballistic parabola launch -> splashdown with 2D momentum, 3D pitch-nod bounce & petal bloom)
 *  - Center-stage Install choreography: Rosie launches to canvas center during install with live
 *    multi-step progress tracking, then celebrates (`SENT`) and glides home for live TLS 1.3 QR pairing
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

static constexpr float WIN_DIP_W     = 840.0f;
static constexpr float WIN_DIP_H     = 560.0f;
static constexpr float LEFT_COL_W    = 254.0f;
static constexpr float MASCOT_BOX    = 216.0f;
static constexpr int   MASCOT_TEX_SZ = 240;
static constexpr int   SDF_CACHE_CAP = 40;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

/* Pure Native Rosie Desktop Neutral Obsidian palette (crisp, zero brownish tint; Wild Rose accent pops cleanly) */
static constexpr uint32_t COL_BG         = 0x0B0C0Fu;
static constexpr uint32_t COL_SURFACE    = 0x12141Au;
static constexpr uint32_t COL_PILL       = 0x151820u;
static constexpr uint32_t COL_PILL_HOV   = 0x1E222Du;
static constexpr uint32_t COL_PRIMARY_BG = 0x181B24u;
static constexpr uint32_t COL_PRIMARY_HV = 0x222633u;
static constexpr uint32_t COL_TRACK      = 0x101218u;
static constexpr uint32_t COL_INK_STRONG = 0xF3F5F9u;
static constexpr uint32_t COL_INK        = 0xE2E6EEu;
static constexpr uint32_t COL_MUTED      = 0x9199A8u;
static constexpr uint32_t COL_SUBTLE     = 0x676F7Fu;
static constexpr uint32_t COL_ROSE       = 0xE3576Eu;
static constexpr uint32_t COL_BLUSH      = 0xF58094u;
static constexpr uint32_t COL_SAGE       = 0x64CFA2u;
static constexpr uint32_t COL_GOLD       = 0xEBB85Du;

static constexpr const char *kLangCodes[4]  = { "en", "tr", "de", "fr" };
static constexpr const char *kLangLabels[4] = { "EN", "TR", "DE", "FR" };

enum SetupPage {
    PAGE_OVERVIEW = 0,
    PAGE_SPEECH,
    PAGE_MODELS,
    PAGE_SYSTEM,
    PAGE_INSTALLING,
    PAGE_DONE,
    PAGE_UNINSTALL
};

enum MascotFlightMode {
    FLIGHT_SLIDE = 0,   /* Opening 3D tilted water-slide bowl sweep */
    FLIGHT_LAUNCH,      /* Opening Newtonian ballistic parabola into home */
    FLIGHT_DONE,        /* Settled / spring-tracking home or center stage */
    FLIGHT_TO_CENTER,   /* Brisk parabolic leap to center stage on Install */
    FLIGHT_TO_HOME      /* Celebratory parabolic leap back home on Install complete */
};

enum SdfStyle {
    SDF_GLASS = 0,         /* Smoked obsidian pill + soft top sheen */
    SDF_GLASS_HOV,         /* Hovered smoked obsidian pill */
    SDF_PRIMARY,           /* Primary pill: smoked obsidian + clipped rose bottom under-glow + shimmer rim */
    SDF_PRIMARY_HOV,       /* Hovered primary pill with stronger rose under-glow */
    SDF_NAV_ACTIVE,        /* Left sidebar active step: subtle left-middle glow + vertical fading left rim */
    SDF_TRACK,             /* Recessed smoked track for segmented controls & bars */
    SDF_GROUP,             /* Quiet smoked surface container for System switches */
    SDF_ROSE_BAR,          /* Smooth Wild-Rose luminous fill for VRAM / progress bar */
    SDF_AMBER_BAR,         /* Warm Gold/Amber bar for tight/over VRAM */
    SDF_CIRCLE_KNOB,       /* Crisp white toggle switch knob */
    SDF_CIRCLE_ROSE,       /* Crisp rose status/accent circle */
    SDF_CIRCLE_SAGE        /* Crisp sage installed dot */
};

struct SdfCacheEntry {
    int          w_px;
    int          h_px;
    int          rad_px;
    int          style;
    uint32_t     stamp;
    ID2D1Bitmap *bmp;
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
    HIT_REPLAY_DEMO,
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
    ID2D1Bitmap              *mascot_bmp;   /* Persistent GPU texture fed by 0.15ms analytical AA rasterizer (144 FPS!) */
    uint8_t                   mascot_bgra[MASCOT_TEX_SZ * MASCOT_TEX_SZ * 4];
    ID2D1SolidColorBrush     *brush;
    ID2D1Bitmap              *bg_glow_bmp;  /* Pre-baked subtle obsidian atmosphere (baked ONCE!) */
    IDWriteFactory           *dw_fac;
    wchar_t                   font_family[64];
    IDWriteTextFormat        *fmt_brand;
    IDWriteTextFormat        *fmt_title;
    IDWriteTextFormat        *fmt_label;
    IDWriteTextFormat        *fmt_body;
    IDWriteTextFormat        *fmt_small;
    IDWriteTextFormat        *fmt_nav_active;
    IDWriteTextFormat        *fmt_caption;
    IDWriteTextFormat        *fmt_mono;

    SdfCacheEntry             sdf_cache[SDF_CACHE_CAP];
    uint32_t                  sdf_tick;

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

    /* `TravelingMascot.tsx` 3D Physics Director state */
    MascotFlightMode          flight_mode;
    double                    slide_theta;
    double                    slide_speed;
    double                    slide_max_speed;
    double                    air_x, air_y, air_vx, air_vy, air_g;
    double                    air_age, air_dur, launch_start_scale;
    double                    air_target_x, air_target_y, air_target_scale;
    double                    impact_settle_age;
    RosieSpring               m_pos_x;
    RosieSpring               m_pos_y;
    RosieSpring               m_scale;
    RosieSpring               m_rot_x;
    RosieSpring               m_rot_y;
    RosieSpring               m_vel_stretch;  /* Dynamic spring for flight stretch + landing impact squash! */
    double                    m_spin_rad;     /* Speed-driven joyful spin angle during flight */
    double                    m_vel_angle;    /* Tracked velocity vector angle (rad) for directional squash */
    double                    m_impact_angle;
    double                    m_landing_age;
    bool                      m_landing_active;
    bool                      m_landing_blinked;
    double                    flight_vx;
    double                    flight_vy;
    double                    flight_stretch;
    bool                      intro_finished;

    /* Critically-damped UI springs */
    int64_t                   last_frame_us;
    double                    anim_time;
    RosieSpring               sp_ui_reveal;
    RosieSpring               sp_ui_y;
    RosieSpring               sp_install_fade; /* 0 = setup columns, 1 = centered install stage */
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
    bool                      mascot_blink_pulse;

    /* Async install worker & live step index (0..4) */
    CRITICAL_SECTION          mu;
    HANDLE                    worker;
    volatile LONG             progress_pct;
    volatile LONG             install_step;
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
    bool                      demo_mode;      /* --demo / --dry-run: simulates full install UX without writing disk/reg */
    bool                      acrylic_active; /* True on native Windows 10/11 when DWM Acrylic blur is enabled */
    bool                      running;
};

static SetupApp g_s;

/* ---------------- UTF-8 / UTF-16, Clamping, DPI & VSync Pacing ---------------- */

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

static double dclamp(double v, double lo, double hi) {
    return v < lo ? lo : (v > hi ? hi : v);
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

/* ---------------- Dynamic Zero-Link Vulkan GPU Probe ---------------- */

namespace vk_min {
    typedef void *VkInstance;
    typedef void *VkPhysicalDevice;
    typedef int32_t VkResult;

    struct VkApplicationInfo {
        uint32_t    sType;
        const void *pNext;
        const char *pApplicationName;
        uint32_t    applicationVersion;
        const char *pEngineName;
        uint32_t    engineVersion;
        uint32_t    apiVersion;
    };
    struct VkInstanceCreateInfo {
        uint32_t                 sType;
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
        uint32_t deviceType;
        char     deviceName[256];
        uint8_t  pipelineCacheUUID[16];
        uint8_t  rest[1024];
    };
    struct VkMemoryType { uint32_t propertyFlags; uint32_t heapIndex; };
    struct VkMemoryHeap { uint64_t size; uint32_t flags; };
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

    auto pCreate  = (vk_min::PFN_vkCreateInstance)(void *)GetProcAddress(mod, "vkCreateInstance");
    auto pDestroy = (vk_min::PFN_vkDestroyInstance)(void *)GetProcAddress(mod, "vkDestroyInstance");
    auto pEnum    = (vk_min::PFN_vkEnumeratePhysicalDevices)(void *)GetProcAddress(mod, "vkEnumeratePhysicalDevices");
    auto pProps   = (vk_min::PFN_vkGetPhysicalDeviceProperties)(void *)GetProcAddress(mod, "vkGetPhysicalDeviceProperties");
    auto pMem     = (vk_min::PFN_vkGetPhysicalDeviceMemoryProperties)(void *)GetProcAddress(mod, "vkGetPhysicalDeviceMemoryProperties");
    if (!pCreate || !pDestroy || !pEnum || !pProps || !pMem) {
        FreeLibrary(mod);
        return false;
    }

    vk_min::VkApplicationInfo app;
    memset(&app, 0, sizeof(app));
    app.pApplicationName = "RosieSetup";
    app.apiVersion = (1u << 22);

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
                if (props.deviceType == 4u) continue;

                uint64_t vram_bytes = 0;
                for (uint32_t h = 0; h < mem.memoryHeapCount && h < 16u; h++) {
                    if ((mem.memoryHeaps[h].flags & 1u) != 0u && mem.memoryHeaps[h].size > vram_bytes) {
                        vram_bytes = mem.memoryHeaps[h].size;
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

static void setup_set_progress(SetupApp *a, int step_idx, int pct, const char *msg) {
    EnterCriticalSection(&a->mu);
    InterlockedExchange(&a->install_step, step_idx);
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

static void launch_mascot_parabola_to(SetupApp *a, double tx, double ty, double tscale,
                                      double dur_sec, MascotFlightMode mode) {
    a->flight_mode        = mode;
    a->air_x              = a->m_pos_x.value;
    a->air_y              = a->m_pos_y.value;
    a->air_age            = 0.0;
    a->air_dur            = dur_sec;
    a->launch_start_scale = a->m_scale.value;
    a->air_target_x       = tx;
    a->air_target_y       = ty;
    a->air_target_scale   = tscale;
    a->m_landing_active   = false;

    double apex_y = dclamp(fmin(a->air_y, ty) - 108.0, 46.0, fmin(a->air_y, ty) - 52.0);
    double rise   = fmax(54.0, a->air_y - apex_y);
    double fall   = fmax(54.0, ty - apex_y);
    double rs     = sqrt(rise), fs = sqrt(fall);
    double t_up   = a->air_dur * (rs / (rs + fs));
    a->air_g      = (2.0 * rise) / (t_up * t_up);
    a->air_vx     = (tx - a->air_x) / a->air_dur;
    a->air_vy     = (ty - a->air_y - 0.5 * a->air_g * a->air_dur * a->air_dur) / a->air_dur;
    a->mascot_wake_pulse = true;
}

static void transition_to_page(SetupApp *a, SetupPage next) {
    if (a->page == next) return;
    double dir = ((int)next > (int)a->page) ? 10.0 : -10.0;
    a->page = next;
    rosie_spring_reset(&a->sp_page_alpha, 0.0);
    rosie_spring_reset(&a->sp_page_x, dir);
    a->mascot_pulse = 0.7;
    if (next == PAGE_INSTALLING) {
        launch_mascot_parabola_to(a, WIN_DIP_W * 0.5, 168.0, 1.32, 0.36, FLIGHT_TO_CENTER);
    } else if (next == PAGE_DONE) {
        launch_mascot_parabola_to(a, LEFT_COL_W * 0.5, 118.0, 1.0, 0.38, FLIGHT_TO_HOME);
    }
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

    setup_set_progress(a, 0, 14, "Preparing install folders");
    if (!skip_uac_and_net) Sleep(260);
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

    setup_set_progress(a, 1, 32, "Installing Rosie");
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
        setup_set_progress(a, 1, 38, "Downloading Rosie");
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

    setup_set_progress(a, 2, 54, "Checking drivers and firewall");
    if (!skip_uac_and_net) {
        if (p->install_vigem && !a->hw.has_vigem) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vigem");
            if (art) {
                setup_set_progress(a, 2, 56, "Fetching gamepad driver");
                char outp[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
            }
        }
        if (p->install_vdd && !a->hw.has_vdd) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vdd");
            if (art) {
                setup_set_progress(a, 2, 62, "Fetching 2nd monitor driver");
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
                setup_set_progress(a, 2, 68, "Fetching PC mic driver");
                char outp[420], exdir[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                snprintf(exdir, sizeof(exdir), "%s\\vmic", cache_dir);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
                if (file_exists_u8(outp))  (void)extract_zip_safe(outp, exdir);
            }
        }

        if (rosie_inst_plan_needs_elevation(p, &a->hw)) {
            setup_set_progress(a, 2, 74, "Applying firewall and driver rules");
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

    setup_set_progress(a, 3, 86, "Writing configuration");
    if (!skip_uac_and_net) Sleep(220);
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

    setup_set_progress(a, 4, 95, "Generating TLS 1.3 keys");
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

    setup_set_progress(a, 5, 100, "Installed");
    if (!skip_uac_and_net) Sleep(350);
    EnterCriticalSection(&a->mu);
    a->install_ok = true;
    LeaveCriticalSection(&a->mu);
    return true;
}

static bool is_running_under_wine(void) {
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    return nt && (GetProcAddress(nt, "wine_get_version") != NULL);
}

/* Enable native Windows 10/11 heavy Acrylic blur behind our ~89% opaque obsidian canvas.
 * Automatically skipped under Wine (which lacks DWM backdrop compositing) so Wine stays crisp & opaque. */
static bool try_enable_acrylic_backdrop(HWND hwnd, bool is_win11) {
    if (!hwnd || is_running_under_wine()) return false;
    MARGINS m = { -1, -1, -1, -1 };
    if (FAILED(DwmExtendFrameIntoClientArea(hwnd, &m))) return false;

    if (is_win11) {
        DWORD backdrop = 3; /* DWMSBT_TRANSIENTWINDOW = heavy Acrylic frosted blur */
        if (SUCCEEDED(DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop)))) {
            return true;
        }
    }

    /* Windows 10 fallback: SetWindowCompositionAttribute(ACCENT_ENABLE_ACRYLICBLURBEHIND) */
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        struct AccentPolicy { int state; int flags; uint32_t gradient_color; int anim_id; };
        struct WinCompAttr  { DWORD attr; PVOID data; SIZE_T size; };
        typedef BOOL (WINAPI *PFN_SetWCA)(HWND, WinCompAttr *);
        auto pSetWCA = (PFN_SetWCA)(void *)GetProcAddress(u32, "SetWindowCompositionAttribute");
        if (pSetWCA) {
            AccentPolicy ap = { 4 /* ACCENT_ENABLE_ACRYLICBLURBEHIND */, 2, 0xE30F0C0Bu, 0 };
            WinCompAttr  wc = { 19 /* WCA_ACCENT_POLICY */, &ap, sizeof(ap) };
            if (pSetWCA(hwnd, &wc)) return true;
        }
    }
    return false;
}

static bool run_demo_install_pipeline(SetupApp *a) {
    setup_set_progress(a, 0, 12, "Preparing install folders");
    Sleep(700);
    setup_set_progress(a, 1, 34, "Installing Rosie");
    Sleep(850);
    setup_set_progress(a, 2, 58, "Checking drivers and firewall");
    Sleep(850);
    setup_set_progress(a, 3, 82, "Writing configuration");
    Sleep(750);
    setup_set_progress(a, 4, 96, "Generating TLS 1.3 keys");
    Sleep(650);

    rosie_strlcpy(a->pair_ip,    "192.168.1.42", sizeof(a->pair_ip));
    rosie_strlcpy(a->secret_key, "demo7a9f3c1e8b4029d5e6a1c8f0b234", sizeof(a->secret_key));
    rosie_strlcpy(a->host_key,   "9f86d081884c7d659a2feaa0c55ad015", sizeof(a->host_key));
    if (rosie_remote_build_pair_uri(a->pair_ip, 7878, a->secret_key, a->host_key,
                                    a->pair_uri, sizeof(a->pair_uri))) {
        a->pair_qr_valid = rosie_qr_encode_str(a->pair_uri, &a->pair_qr);
    }

    setup_set_progress(a, 5, 100, "Installed (preview)");
    Sleep(450);
    EnterCriticalSection(&a->mu);
    a->install_ok = true;
    LeaveCriticalSection(&a->mu);
    return true;
}

static DWORD WINAPI install_worker_thread(LPVOID ud) {
    SetupApp *a = (SetupApp *)ud;
    if (a->demo_mode) (void)run_demo_install_pipeline(a);
    else              (void)run_install_pipeline(a, false);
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

/* ---------------- Analytical SDF Anti-Aliased Surface Cache (Zero Countable Pixels!) ---------------- */

static inline void rgb_from_hex(uint32_t hex, float *r, float *g, float *b) {
    *r = ((hex >> 16) & 0xFFu) / 255.0f;
    *g = ((hex >> 8)  & 0xFFu) / 255.0f;
    *b = (hex         & 0xFFu) / 255.0f;
}

static void sdf_cache_clear(SetupApp *a) {
    for (int i = 0; i < SDF_CACHE_CAP; i++) {
        if (a->sdf_cache[i].bmp) {
            a->sdf_cache[i].bmp->Release();
            a->sdf_cache[i].bmp = NULL;
        }
    }
}

/* Bake an analytically anti-aliased premultiplied BGRA bitmap for a rounded rect / circle.
 * Evaluates exact subpixel coverage + top glass sheen + authentic `.rosie-btn-primary` clipped
 * bottom Wild-Rose radial under-glow & fading bottom shimmer rim (`rosie-website/src/index.css`)!
 * Cached across frames -> 0.01 ms draw time, 100% identical on Windows 10/11 AND Wine! */
static ID2D1Bitmap *sdf_get_bitmap(SetupApp *a, int w_px, int h_px, int rad_px, SdfStyle style) {
    if (!a->rt || w_px < 2 || h_px < 2) return NULL;
    if (rad_px > h_px / 2) rad_px = h_px / 2;
    if (rad_px > w_px / 2) rad_px = w_px / 2;

    a->sdf_tick++;
    int empty = -1, oldest = 0;
    uint32_t old_st = 0xFFFFFFFFu;
    for (int i = 0; i < SDF_CACHE_CAP; i++) {
        SdfCacheEntry &e = a->sdf_cache[i];
        if (!e.bmp) {
            if (empty < 0) empty = i;
            continue;
        }
        if (e.w_px == w_px && e.h_px == h_px && e.rad_px == rad_px && e.style == (int)style) {
            e.stamp = a->sdf_tick;
            return e.bmp;
        }
        if (e.stamp < old_st) { old_st = e.stamp; oldest = i; }
    }

    uint8_t *buf = (uint8_t *)malloc((size_t)w_px * (size_t)h_px * 4u);
    if (!buf) return NULL;

    float hw = (float)w_px * 0.5f;
    float hh = (float)h_px * 0.5f;
    float rad = (float)rad_px;
    float bx = fmaxf(0.0f, hw - rad - 0.5f);
    float by = fmaxf(0.0f, hh - rad - 0.5f);

    float br = 0.0f, bg = 0.0f, bb = 0.0f;
    bool has_sheen = false, has_underglow = false, is_nav_glow_only = false, strong_glow = false, is_bar_grad = false;

    switch (style) {
    case SDF_GLASS:       rgb_from_hex(COL_PILL, &br, &bg, &bb);       has_sheen = true; break;
    case SDF_GLASS_HOV:   rgb_from_hex(COL_PILL_HOV, &br, &bg, &bb);   has_sheen = true; break;
    case SDF_PRIMARY:     rgb_from_hex(COL_PRIMARY_BG, &br, &bg, &bb); has_sheen = true; has_underglow = true; break;
    case SDF_PRIMARY_HOV: rgb_from_hex(COL_PRIMARY_HV, &br, &bg, &bb); has_sheen = true; has_underglow = true; strong_glow = true; break;
    case SDF_NAV_ACTIVE:  is_nav_glow_only = true; break;
    case SDF_TRACK:       rgb_from_hex(COL_TRACK, &br, &bg, &bb);      has_sheen = true; break;
    case SDF_GROUP:       rgb_from_hex(COL_SURFACE, &br, &bg, &bb);    has_sheen = true; break;
    case SDF_ROSE_BAR:    rgb_from_hex(COL_ROSE, &br, &bg, &bb);       is_bar_grad = true; break;
    case SDF_AMBER_BAR:   rgb_from_hex(COL_GOLD, &br, &bg, &bb);       break;
    case SDF_CIRCLE_KNOB: rgb_from_hex(0xF4F6FAu, &br, &bg, &bb);      break;
    case SDF_CIRCLE_ROSE: rgb_from_hex(COL_ROSE, &br, &bg, &bb);       break;
    case SDF_CIRCLE_SAGE: rgb_from_hex(COL_SAGE, &br, &bg, &bb);       break;
    }

    float r_rose, g_rose, b_rose, r_blush, g_blush, b_blush;
    rgb_from_hex(COL_ROSE,  &r_rose,  &g_rose,  &b_rose);
    rgb_from_hex(COL_BLUSH, &r_blush, &g_blush, &b_blush);

    for (int y = 0; y < h_px; y++) {
        float py = ((float)y + 0.5f) - hh;
        float v  = ((float)y + 0.5f) / (float)h_px;
        for (int x = 0; x < w_px; x++) {
            float px = ((float)x + 0.5f) - hw;
            float u  = ((float)x + 0.5f) / (float)w_px;

            if (is_nav_glow_only) {
                /* Boxless pure left-middle Wild-Rose ambient glow + delicate 2px vertical accent (ZERO card/box!) */
                float gx = (u - 0.04f) / 0.42f;
                float gy = (v - 0.50f) / 0.50f;
                float gd = sqrtf(gx * gx + gy * gy);
                float a_g = (gd < 1.0f) ? (0.19f * (1.0f - gd) * (1.0f - gd)) : 0.0f;

                /* Soft vertical 2px left-middle accent bar fading smoothly top & bottom */
                float a_bar = 0.0f;
                if (x <= 2 && v > 0.20f && v < 0.80f) {
                    float rv = 1.0f - fabsf((v - 0.50f) / 0.30f);
                    float rx_cov = (x < 2) ? 1.0f : 0.35f;
                    a_bar = 0.88f * rv * rv * rx_cov;
                }

                float a_tot = fminf(1.0f, a_g + a_bar);
                float cr = r_rose + (r_blush - r_rose) * (a_bar / (a_tot + 1e-4f));
                float cg = g_rose + (g_blush - g_rose) * (a_bar / (a_tot + 1e-4f));
                float cb = b_rose + (b_blush - b_rose) * (a_bar / (a_tot + 1e-4f));
                uint8_t *dst = buf + ((size_t)y * (size_t)w_px + (size_t)x) * 4u;
                dst[0] = (uint8_t)lrint(clamp01(cb * a_tot) * 255.0);
                dst[1] = (uint8_t)lrint(clamp01(cg * a_tot) * 255.0);
                dst[2] = (uint8_t)lrint(clamp01(cr * a_tot) * 255.0);
                dst[3] = (uint8_t)lrint(clamp01(a_tot) * 255.0);
                continue;
            }

            /* Exact rounded-box SDF (smooth 1px analytical anti-aliasing on EVERY edge & corner!) */
            float qx = fabsf(px) - bx;
            float qy = fabsf(py) - by;
            float ox = qx > 0.0f ? qx : 0.0f;
            float oy = qy > 0.0f ? qy : 0.0f;
            float in_d = fminf(fmaxf(qx, qy), 0.0f);
            float dist = sqrtf(ox * ox + oy * oy) + in_d - rad;
            float cov  = (float)clamp01(0.5 - (double)dist);

            float cr = br, cg = bg, cb = bb;
            if (is_bar_grad) {
                cr = r_rose + (r_blush - r_rose) * u;
                cg = g_rose + (g_blush - g_rose) * u;
                cb = b_rose + (b_blush - b_rose) * u;
            }
            if (has_sheen) {
                /* Crisp neutral specular glass sheen (pure white over neutral obsidian) */
                float sh = (v < 0.50f) ? (0.062f * (1.0f - v / 0.50f)) : 0.0f;
                if (dist > -1.35f && py < 0.0f && fabsf(px) < hw - rad * 0.45f) {
                    sh += 0.060f;
                }
                cr += (1.0f - cr) * sh;
                cg += (1.0f - cg) * sh;
                cb += (1.0f - cb) * sh;
            }
            if (has_underglow) {
                /* Exact `.rosie-btn-primary::before`: clipped bottom radial rose glow at (50%, 112%) */
                float gx = (u - 0.5f) / 0.42f;
                float gy = (v - 1.10f) / 0.72f;
                float gd = sqrtf(gx * gx + gy * gy);
                if (gd < 1.0f) {
                    float fall = 1.0f - gd;
                    float ga = (strong_glow ? 0.58f : 0.44f) * fall * fall;
                    cr = cr + (r_rose - cr) * ga;
                    cg = cg + (g_rose - cg) * ga;
                    cb = cb + (b_rose - cb) * ga;
                }
                /* Exact `.rosie-btn-primary::after`: razor-thin bottom shimmer fading to 0% left & right */
                if (y >= h_px - 2 && u > 0.10f && u < 0.90f) {
                    float rim_u = 1.0f - fabsf((u - 0.5f) / 0.40f);
                    float ra = (strong_glow ? 0.75f : 0.55f) * rim_u * rim_u;
                    cr = cr + (r_blush - cr) * ra;
                    cg = cg + (g_blush - cg) * ra;
                    cb = cb + (b_blush - cb) * ra;
                }
            }

            uint8_t *dst = buf + ((size_t)y * (size_t)w_px + (size_t)x) * 4u;
            dst[0] = (uint8_t)lrint(clamp01(cb * cov) * 255.0);
            dst[1] = (uint8_t)lrint(clamp01(cg * cov) * 255.0);
            dst[2] = (uint8_t)lrint(clamp01(cr * cov) * 255.0);
            dst[3] = (uint8_t)lrint(clamp01(cov) * 255.0);
        }
    }

    ID2D1Bitmap *bmp = NULL;
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f * a->dpi_scale, 96.0f * a->dpi_scale
    );
    (void)a->rt->CreateBitmap(D2D1::SizeU((UINT32)w_px, (UINT32)h_px), buf, (UINT32)(w_px * 4), bp, &bmp);
    free(buf);
    if (!bmp) return NULL;

    int slot = (empty >= 0) ? empty : oldest;
    if (a->sdf_cache[slot].bmp) a->sdf_cache[slot].bmp->Release();
    a->sdf_cache[slot] = { w_px, h_px, rad_px, (int)style, a->sdf_tick, bmp };
    return bmp;
}

static void draw_sdf_rrect(SetupApp *a, D2D1_RECT_F rc, float rad, SdfStyle style, float alpha = 1.0f) {
    if (alpha <= 0.01f) return;
    float w_dip = rc.right - rc.left;
    float h_dip = rc.bottom - rc.top;
    if (w_dip < 1.5f || h_dip < 1.5f) return;
    int w_px = (int)lrint(w_dip * a->dpi_scale);
    int h_px = (int)lrint(h_dip * a->dpi_scale);
    int r_px = (int)lrint(rad * a->dpi_scale);
    ID2D1Bitmap *bmp = sdf_get_bitmap(a, w_px, h_px, r_px, style);
    if (bmp) {
        a->rt->DrawBitmap(bmp, rc, alpha, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
    }
}

static void draw_sdf_circle(SetupApp *a, float cx, float cy, float rad, SdfStyle style, float alpha = 1.0f) {
    D2D1_RECT_F rc = D2D1::RectF(cx - rad, cy - rad, cx + rad, cy + rad);
    draw_sdf_rrect(a, rc, rad, style, alpha);
}

/* ---------------- Direct2D + DirectWrite Setup ---------------- */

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
    sdf_cache_clear(a);
    if (a->bg_glow_bmp) { a->bg_glow_bmp->Release(); a->bg_glow_bmp = NULL; }
    if (a->mascot_bmp)  { a->mascot_bmp->Release();  a->mascot_bmp  = NULL; }
    if (a->brush)       { a->brush->Release();       a->brush       = NULL; }
    if (a->rt)          { a->rt->Release();          a->rt          = NULL; }
}

static void bake_bg_atmosphere(SetupApp *a) {
    /* Subtle cool-obsidian native studio vignette (~89% opaque over Windows Acrylic blur, 100% on Wine) */
    const int w = 160, h = 100;
    uint8_t *buf = (uint8_t *)malloc((size_t)w * (size_t)h * 4u);
    if (!buf) return;
    float br, bg, bb;
    rgb_from_hex(COL_BG, &br, &bg, &bb);
    float alpha = a->acrylic_active ? 0.89f : 1.0f;
    for (int y = 0; y < h; y++) {
        float ny = (float)y / (float)(h - 1);
        for (int x = 0; x < w; x++) {
            float nx = ((float)x / (float)(w - 1) - 0.5f) / 0.65f;
            float d  = sqrtf(nx * nx + ny * ny * 1.35f);
            float g  = (d < 1.0f) ? (0.042f * (1.0f - d) * (1.0f - d)) : 0.0f;
            float r  = (br + (0.48f - br) * g) * alpha;
            float gr = (bg + (0.54f - bg) * g) * alpha;
            float b  = (bb + (0.68f - bb) * g) * alpha;
            uint8_t *p = buf + ((size_t)y * (size_t)w + (size_t)x) * 4u;
            p[0] = (uint8_t)lrint(clamp01(b) * 255.0);
            p[1] = (uint8_t)lrint(clamp01(gr) * 255.0);
            p[2] = (uint8_t)lrint(clamp01(r) * 255.0);
            p[3] = (uint8_t)lrint(clamp01(alpha) * 255.0);
        }
    }
    D2D1_BITMAP_PROPERTIES bp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          a->acrylic_active ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
        96.0f, 96.0f
    );
    (void)a->rt->CreateBitmap(D2D1::SizeU((UINT32)w, (UINT32)h), buf, (UINT32)(w * 4), bp, &a->bg_glow_bmp);
    free(buf);
}

static bool d2d_ensure_target(SetupApp *a) {
    if (a->rt && a->brush && a->mascot_bmp) return true;
    if (!a->d2d_fac || !a->hwnd) return false;
    RECT rc;
    GetClientRect(a->hwnd, &rc);
    UINT32 pw = (UINT32)((rc.right - rc.left) > 16 ? (rc.right - rc.left) : 16);
    UINT32 ph = (UINT32)((rc.bottom - rc.top) > 16 ? (rc.bottom - rc.top) : 16);

    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                          a->acrylic_active ? D2D1_ALPHA_MODE_PREMULTIPLIED : D2D1_ALPHA_MODE_IGNORE),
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

    hr = a->rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &a->brush);
    if (FAILED(hr) || !a->brush) {
        d2d_discard_target(a);
        return false;
    }

    bake_bg_atmosphere(a);

    /* Persistent premultiplied BGRA texture for our 0.15ms analytical 16x AA mascot rasterizer!
     * Eliminates Wine's slow CreateCompatibleRenderTarget GPU readback completely -> true 144 FPS! */
    D2D1_BITMAP_PROPERTIES mbp = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
        96.0f, 96.0f
    );
    hr = a->rt->CreateBitmap(D2D1::SizeU(MASCOT_TEX_SZ, MASCOT_TEX_SZ), NULL, 0, mbp, &a->mascot_bmp);
    if (FAILED(hr) || !a->mascot_bmp) {
        d2d_discard_target(a);
        return false;
    }
    return true;
}

static bool d2d_init(SetupApp *a) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &a->d2d_fac))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   (IUnknown **)&a->dw_fac))) {
        return false;
    }

    pick_best_font_family(a->dw_fac, a->font_family);
    a->fmt_brand      = make_fmt(a->dw_fac, a->font_family, 22.0f, DWRITE_FONT_WEIGHT_LIGHT,     DWRITE_TEXT_ALIGNMENT_CENTER,  false);
    /* Page title: balanced Medium weight (noticeably firmer than body, never heavy/chunky!) */
    a->fmt_title      = make_fmt(a->dw_fac, a->font_family, 21.0f, DWRITE_FONT_WEIGHT_MEDIUM,    DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_label      = make_fmt(a->dw_fac, a->font_family, 13.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_body       = make_fmt(a->dw_fac, a->font_family, 12.5f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, true);
    a->fmt_small      = make_fmt(a->dw_fac, a->font_family, 12.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_nav_active = make_fmt(a->dw_fac, a->font_family, 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_caption    = make_fmt(a->dw_fac, a->font_family, 11.0f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, false);
    a->fmt_mono       = make_fmt(a->dw_fac, L"Consolas",    11.5f, DWRITE_FONT_WEIGHT_REGULAR,   DWRITE_TEXT_ALIGNMENT_LEADING, false);
    return a->fmt_brand && a->fmt_title && a->fmt_label && a->fmt_body && a->fmt_small && a->fmt_nav_active && a->fmt_caption && a->fmt_mono;
}

static D2D1_COLOR_F hex_col(uint32_t hex, float alpha = 1.0f) {
    return D2D1::ColorF(
        ((hex >> 16) & 0xFFu) / 255.0f,
        ((hex >> 8)  & 0xFFu) / 255.0f,
        (hex         & 0xFFu) / 255.0f,
        alpha
    );
}

/* ---------------- `TravelingMascot.tsx` 3D Physics Director & 3D-Projected Wild-Rose Renderer ---------------- */

static void spring_step_stable(RosieSpring *s, double target, double dt) {
    double rem = dt;
    while (rem > 1e-6) {
        double h = (rem > 0.004) ? 0.004 : rem;
        (void)rosie_spring_step(s, target, h);
        rem -= h;
    }
    if (fabs(s->value - target) < 0.0004 && fabs(s->velocity) < 0.002) {
        s->value = target;
        s->velocity = 0.0;
    }
}

static void init_opening_flight(SetupApp *a) {
    const double top_y = 58.0;
    const double bot_y = WIN_DIP_H * 1.02;
    const double ecy   = (top_y + bot_y) * 0.5;
    const double ry    = (bot_y - top_y) * 0.5;
    const double rx    = WIN_DIP_W * 0.42;
    const double ecx   = WIN_DIP_W * 0.5;

    /* High gravity-to-top-speed ratio: airy buoyant hang across the far top ->
     * roaring gravity plunge down left wall & huge close-up bottom swoop -> whip up right lip! */
    const double g_slide = fmax(9200.0, ry * 36.0);
    const double v_top   = 760.0;
    a->slide_speed       = sqrt(v_top * v_top + 2.0 * g_slide * ry);
    a->slide_max_speed   = sqrt(v_top * v_top + 4.0 * g_slide * ry);
    a->slide_theta       = 0.0;
    a->flight_mode       = FLIGHT_SLIDE;
    a->impact_settle_age = 99.0;
    a->m_spin_rad        = 0.0;
    a->m_vel_angle       = -M_PI * 0.5;
    a->m_landing_active  = false;
    a->m_landing_blinked = false;
    a->intro_finished    = false;

    rosie_spring_init(&a->m_pos_x,       ecx + rx, 220.0, 26.0);
    rosie_spring_init(&a->m_pos_y,       ecy,      220.0, 26.0);
    rosie_spring_init(&a->m_scale,       0.26,     210.0, 24.0);
    rosie_spring_init(&a->m_rot_x,       0.0,      240.0, 17.0);
    rosie_spring_init(&a->m_rot_y,       -44.0,    240.0, 17.0);
    rosie_spring_init(&a->m_vel_stretch, 0.0,      290.0, 17.0);
}

static void step_mascot_director(SetupApp *a, double dt) {
    const double home_x = LEFT_COL_W * 0.5;
    const double home_y = 118.0;
    const double tgt_x  = (a->page == PAGE_INSTALLING) ? (WIN_DIP_W * 0.5) : home_x;
    const double tgt_y  = (a->page == PAGE_INSTALLING) ? 168.0 : home_y;
    const double tgt_s  = (a->page == PAGE_INSTALLING) ? 1.32 : 1.0;

    double tgt_stretch = 0.0;
    bool in_flight = (a->flight_mode != FLIGHT_DONE);

    if (a->flight_mode == FLIGHT_SLIDE) {
        const double LAUNCH_THETA = 2.0 * M_PI + 0.44;
        const double top_y = 58.0;
        const double bot_y = WIN_DIP_H * 1.02;
        const double ecy   = (top_y + bot_y) * 0.5;
        const double ry    = (bot_y - top_y) * 0.5;
        const double rx    = WIN_DIP_W * 0.42;
        const double ecx   = WIN_DIP_W * 0.5;
        const double g_slide = fmax(9200.0, ry * 36.0);

        double cur_tx = 0.0, cur_ty = -1.0;
        const int sub = 6;
        const double h = dt / (double)sub;
        for (int k = 0; k < sub; k++) {
            double dxdt = -rx * sin(a->slide_theta);
            double dydt = -ry * cos(a->slide_theta);
            double met  = hypot(dxdt, dydt);
            cur_tx = dxdt / met;
            cur_ty = dydt / met;
            double a_tan = g_slide * cur_ty;
            a->slide_speed = fmax(560.0, a->slide_speed + a_tan * h);
            a->slide_theta += (a->slide_speed / met) * h;
        }

        double ox = ecx + rx * cos(a->slide_theta);
        double oy = ecy - ry * sin(a->slide_theta);
        double lap = clamp01(a->slide_theta / LAUNCH_THETA);
        double depth = -sin(a->slide_theta); /* -1 far away at top, +1 super close at bottom */
        double persp = 640.0 / (640.0 - depth * 330.0); /* 0.66x distant -> 2.06x dramatic close-up! */
        double base_g = 0.28 + (0.64 - 0.28) * pow(lap, 0.70);
        double os = dclamp(base_g * persp, 0.24, 1.62);

        rosie_spring_reset(&a->m_pos_x, ox);
        rosie_spring_reset(&a->m_pos_y, oy);
        rosie_spring_reset(&a->m_scale, os);

        /* Bold 3D bowl tilt: pitches strongly OUTWARD toward viewer at bottom (+58 deg) & banks on curved walls! */
        double rxt = (depth > 0.0) ? depth * 58.0 : depth * 28.0;
        double ryt = -cos(a->slide_theta) * 48.0;
        spring_step_stable(&a->m_rot_x, rxt, dt);
        spring_step_stable(&a->m_rot_y, ryt, dt);

        double sr = dclamp(a->slide_speed / a->slide_max_speed, 0.22, 1.25);
        a->flight_vx = cur_tx * sr;
        a->flight_vy = cur_ty * sr;
        tgt_stretch  = 0.08 + 0.34 * sr * sr;
        a->m_spin_rad += dt * (2.6 + 9.2 * sr);

        if (a->slide_theta >= LAUNCH_THETA) {
            launch_mascot_parabola_to(a, home_x, home_y, 1.0, 0.38, FLIGHT_LAUNCH);
        }
    } else if (a->flight_mode == FLIGHT_LAUNCH ||
               a->flight_mode == FLIGHT_TO_CENTER ||
               a->flight_mode == FLIGHT_TO_HOME) {
        a->air_age += dt;
        a->air_vy  += a->air_g * dt;
        a->air_x   += a->air_vx * dt;
        a->air_y   += a->air_vy * dt;

        double u = clamp01(a->air_age / a->air_dur);
        double sc = a->launch_start_scale + (a->air_target_scale - a->launch_start_scale) * (1.0 - pow(1.0 - u, 1.9));
        rosie_spring_reset(&a->m_pos_x, a->air_x);
        rosie_spring_reset(&a->m_pos_y, a->air_y);
        rosie_spring_reset(&a->m_scale, sc);

        /* Expressive mid-air 3D pitch & yaw bank following horizontal direction */
        double dir_sign = (a->air_vx >= 0.0) ? 1.0 : -1.0;
        spring_step_stable(&a->m_rot_x, -18.0 * sin(u * M_PI), dt);
        spring_step_stable(&a->m_rot_y, dir_sign * 28.0 * sin(u * M_PI), dt);

        double spd = hypot(a->air_vx, a->air_vy);
        double ref = fmax(1150.0, a->slide_max_speed * 0.72);
        double sn  = dclamp(spd / ref, 0.0, 1.25);
        a->flight_vx = a->air_vx / ref;
        a->flight_vy = a->air_vy / ref;
        tgt_stretch  = 0.05 + 0.30 * sn * sn;
        a->m_spin_rad += dt * (3.2 + 8.0 * sn) * dir_sign;

        if (a->air_age >= a->air_dur) {
            bool was_opening = (a->flight_mode == FLIGHT_LAUNCH);
            a->flight_mode = FLIGHT_DONE;
            a->impact_settle_age = 0.0;

            /* Authentic `TravelingMascot.tsx` splashdown: real 2D momentum handoff + perpendicular squash + 3D pitch-nod! */
            a->m_pos_x.stiffness = 280.0; a->m_pos_x.damping = 17.0;
            a->m_pos_x.value = a->air_target_x;
            a->m_pos_x.velocity = dclamp(a->air_vx * 0.34, -520.0, 520.0);

            a->m_pos_y.stiffness = 300.0; a->m_pos_y.damping = 16.5;
            a->m_pos_y.value = a->air_target_y;
            a->m_pos_y.velocity = dclamp(a->air_vy * 0.42, -520.0, 660.0);

            a->m_scale.value = a->air_target_scale;
            a->m_scale.velocity = 2.4;
            a->m_rot_x.velocity += 290.0;
            a->m_rot_y.velocity -= dir_sign * 150.0;

            /* Directional impact squash perpendicular to entry vector! */
            a->m_impact_angle    = atan2(a->air_vy, a->air_vx);
            a->m_vel_angle       = a->m_impact_angle;
            a->m_vel_stretch.velocity -= 5.2;
            a->m_landing_active  = true;
            a->m_landing_age     = 0.0;
            a->m_landing_blinked = false;

            a->mascot_wake_pulse  = true;
            a->mascot_blink_pulse = true;
            if (was_opening) {
                a->intro_finished = true;
                rosie_spring_reset(&a->sp_ui_reveal, 0.0);
                rosie_spring_reset(&a->sp_ui_y, 10.0);
            }
        }
    } else {
        if (a->impact_settle_age < 0.55) {
            a->impact_settle_age += dt;
            double b = clamp01(a->impact_settle_age / 0.55);
            a->m_pos_x.stiffness = 280.0 + (210.0 - 280.0) * b;
            a->m_pos_x.damping   = 17.0  + (27.0  - 17.0)  * b;
            a->m_pos_y.stiffness = 300.0 + (210.0 - 300.0) * b;
            a->m_pos_y.damping   = 16.5  + (27.0  - 16.5)  * b;
        }
        if (a->m_landing_active) {
            a->m_landing_age += dt;
            if (a->m_landing_age >= 0.42 && !a->m_landing_blinked) {
                a->m_landing_blinked = true;
                a->mascot_blink_pulse = true;
            }
            if (a->m_landing_age >= 0.95) a->m_landing_active = false;
        }

        /* Smoothly unwind flight spin back to nearest multiple of 2*pi/5 (72 deg symmetry!) */
        const double sym = (2.0 * M_PI) / 5.0;
        double nearest = round(a->m_spin_rad / sym) * sym;
        a->m_spin_rad += (nearest - a->m_spin_rad) * (1.0 - exp(-dt * 12.0));

        /* Subtle curiosity tilt toward cursor once settled */
        double dx = (double)a->mouse_x_dip - a->m_pos_x.value;
        double dy = (double)a->mouse_y_dip - a->m_pos_y.value;
        double dist = hypot(dx, dy);
        double infl = (dist < 380.0) ? (1.0 - dist / 380.0) : 0.0;
        double gaze_x = dclamp(dx / 240.0, -1.0, 1.0) * infl;
        double gaze_y = dclamp(dy / 240.0, -1.0, 1.0) * infl;

        spring_step_stable(&a->m_pos_x, tgt_x + gaze_x * 4.5, dt);
        spring_step_stable(&a->m_pos_y, tgt_y + gaze_y * 4.5, dt);
        spring_step_stable(&a->m_scale, tgt_s, dt);
        spring_step_stable(&a->m_rot_x, -gaze_y * 12.0, dt);
        spring_step_stable(&a->m_rot_y,  gaze_x * 14.0, dt);
    }

    /* Track shortest-arc velocity angle during flight & step dynamic stretch/squash spring */
    if (in_flight && hypot(a->flight_vx, a->flight_vy) > 0.05) {
        double want = atan2(a->flight_vy, a->flight_vx);
        double diff = want - a->m_vel_angle;
        while (diff >  M_PI) diff -= 2.0 * M_PI;
        while (diff < -M_PI) diff += 2.0 * M_PI;
        a->m_vel_angle += diff * (1.0 - exp(-dt * 24.0));
    }
    spring_step_stable(&a->m_vel_stretch, tgt_stretch, dt);
    a->flight_stretch = dclamp(a->m_vel_stretch.value, -0.32, 0.42);
}

/* Project a 2D petal point through spin -> velocity-axis stretch/squash -> bold 3D perspective (`focal = 280`)! */
static void project_mascot_pt(double x, double y, double radius,
                              double spin_rad, double rot_x_deg, double rot_y_deg,
                              double vel_angle, double fstretch,
                              float cx, float cy, float *out_x, float *out_y) {
    /* 1. Speed-driven joyful spin */
    double cs = cos(spin_rad), sn = sin(spin_rad);
    double px = (x * cs - y * sn) * radius;
    double py = (x * sn + y * cs) * radius;

    /* 2. Area-preserving directional stretch (flight > 0) OR impact splashdown squash (< 0) */
    if (fabs(fstretch) > 0.002) {
        double ux = cos(vel_angle), uy = sin(vel_angle);
        double par = px * ux + py * uy;
        double prp = -px * uy + py * ux;
        double s_par = fmax(0.62, 1.0 + fstretch);
        double s_prp = 1.0 / sqrt(s_par);
        px = ux * (par * s_par) - uy * (prp * s_prp);
        py = uy * (par * s_par) + ux * (prp * s_prp);
    }

    /* 3. True 3D rotation around Y then X + bold perspective foreshortening (`focal = 280`) */
    double ry = rot_y_deg * (M_PI / 180.0);
    double rx = rot_x_deg * (M_PI / 180.0);
    double x1 =  px * cos(ry);
    double z1 = -px * sin(ry);
    double y2 =  py * cos(rx) - z1 * sin(rx);
    double z2 =  py * sin(rx) + z1 * cos(rx);
    double p  = 280.0 / fmax(90.0, 280.0 - z2);

    *out_x = cx + (float)(x1 * p);
    *out_y = cy + (float)(y2 * p);
}

/* Blend premultiplied pixel over BGRA8 buffer */
static inline void blend_premul_px(uint8_t *dst, float sr, float sg, float sb, float sa) {
    if (sa <= 0.002f) return;
    float inv = 1.0f - sa;
    float dr = dst[2] / 255.0f;
    float dg = dst[1] / 255.0f;
    float db = dst[0] / 255.0f;
    float da = dst[3] / 255.0f;
    dst[2] = (uint8_t)lrint(clamp01(sr * sa + dr * inv) * 255.0);
    dst[1] = (uint8_t)lrint(clamp01(sg * sa + dg * inv) * 255.0);
    dst[0] = (uint8_t)lrint(clamp01(sb * sa + db * inv) * 255.0);
    dst[3] = (uint8_t)lrint(clamp01(sa      + da * inv) * 255.0);
}

/* Ultra-fast pure-C++17 analytical scanline polygon rasterizer (4x vertical x exact horizontal AA).
 * Zero COM calls, zero GPU sync stalls, ~0.15ms total for all 5 Bezier petals -> true 144 FPS! */
static void raster_poly_aa(uint8_t *bgra, int sz, const float *vx, const float *vy, int n,
                           float pr, float pg, float pb, float pa) {
    if (n < 3 || pa <= 0.005f) return;
    float min_y = vy[0], max_y = vy[0];
    for (int i = 1; i < n; i++) {
        if (vy[i] < min_y) min_y = vy[i];
        if (vy[i] > max_y) max_y = vy[i];
    }
    int y0 = (int)floorf(min_y) - 1;
    int y1 = (int)ceilf(max_y) + 1;
    if (y0 < 0) y0 = 0;
    if (y1 >= sz) y1 = sz - 1;

    float cov[MASCOT_TEX_SZ];
    float xs[32];
    static constexpr float kSubY[4] = { 0.125f, 0.375f, 0.625f, 0.875f };

    for (int y = y0; y <= y1; y++) {
        int row_x0 = sz, row_x1 = -1;
        memset(cov, 0, sizeof(cov));
        for (int s = 0; s < 4; s++) {
            float sy = (float)y + kSubY[s];
            int nx = 0;
            for (int i = 0; i < n; i++) {
                int j = (i + 1 == n) ? 0 : (i + 1);
                float ay = vy[i], by = vy[j];
                if ((ay <= sy && by > sy) || (by <= sy && ay > sy)) {
                    float t = (sy - ay) / (by - ay);
                    float ix = vx[i] + (vx[j] - vx[i]) * t;
                    if (nx < 32) xs[nx++] = ix;
                }
            }
            /* Insertion sort intersections (typically 2..4 values) */
            for (int a_i = 1; a_i < nx; a_i++) {
                float key = xs[a_i];
                int b_i = a_i - 1;
                while (b_i >= 0 && xs[b_i] > key) { xs[b_i + 1] = xs[b_i]; b_i--; }
                xs[b_i + 1] = key;
            }
            for (int p = 0; p + 1 < nx; p += 2) {
                float lx = xs[p], rx = xs[p + 1];
                if (rx <= 0.0f || lx >= (float)sz) continue;
                int ix0 = (int)floorf(lx);
                int ix1 = (int)floorf(rx);
                if (ix0 < 0) ix0 = 0;
                if (ix1 >= sz) ix1 = sz - 1;
                if (ix0 < row_x0) row_x0 = ix0;
                if (ix1 > row_x1) row_x1 = ix1;
                for (int x = ix0; x <= ix1; x++) {
                    float lo = fmaxf(lx, (float)x);
                    float hi = fminf(rx, (float)(x + 1));
                    if (hi > lo) cov[x] += (hi - lo) * 0.25f;
                }
            }
        }
        if (row_x0 <= row_x1) {
            uint8_t *row = bgra + (size_t)y * (size_t)sz * 4u;
            for (int x = row_x0; x <= row_x1; x++) {
                if (cov[x] > 0.002f) blend_premul_px(row + (size_t)x * 4u, pr, pg, pb, pa * cov[x]);
            }
        }
    }
}

/* Analytical SDF rounded-cap capsule rasterizer for `SENT` checkmark & crisp dots */
static void raster_capsule_aa(uint8_t *bgra, int sz, float x0, float y0, float x1, float y1, float rad,
                              float pr, float pg, float pb, float pa) {
    int bx0 = (int)floorf(fminf(x0, x1) - rad - 2.0f);
    int bx1 = (int)ceilf(fmaxf(x0, x1) + rad + 2.0f);
    int by0 = (int)floorf(fminf(y0, y1) - rad - 2.0f);
    int by1 = (int)ceilf(fmaxf(y0, y1) + rad + 2.0f);
    if (bx0 < 0) bx0 = 0;
    if (bx1 >= sz) bx1 = sz - 1;
    if (by0 < 0) by0 = 0;
    if (by1 >= sz) by1 = sz - 1;

    float dx = x1 - x0, dy = y1 - y0;
    float len2 = dx * dx + dy * dy;
    for (int y = by0; y <= by1; y++) {
        uint8_t *row = bgra + (size_t)y * (size_t)sz * 4u;
        float py = (float)y + 0.5f;
        for (int x = bx0; x <= bx1; x++) {
            float px = (float)x + 0.5f;
            float t = (len2 > 1e-4f) ? (float)clamp01(((px - x0) * dx + (py - y0) * dy) / len2) : 0.0f;
            float cx = x0 + dx * t;
            float cy = y0 + dy * t;
            float d  = hypotf(px - cx, py - cy) - rad;
            float cov = (float)clamp01(0.5 - (double)d);
            if (cov > 0.002f) blend_premul_px(row + (size_t)x * 4u, pr, pg, pb, pa * cov);
        }
    }
}

static void draw_living_mascot(SetupApp *a, double dt) {
    if (!a->mascot_bmp) return;

    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = ROSIE_PERSONALITY_PLAYFUL;
    if (a->flight_mode != FLIGHT_DONE) {
        minp.state = ROSIE_MASCOT_IDLE;
        minp.voice_level = 0.28;
    } else if (a->page == PAGE_INSTALLING) {
        minp.state = ROSIE_MASCOT_POLISHING;
    } else if (a->page == PAGE_DONE) {
        minp.state = a->install_ok ? ROSIE_MASCOT_SENT : ROSIE_MASCOT_ALERT;
    } else {
        minp.state = ROSIE_MASCOT_IDLE;
        minp.voice_level = a->mascot_pulse * 0.42;
        minp.wake_pulse  = a->mascot_wake_pulse;
        minp.blink_pulse = a->mascot_blink_pulse;
        a->mascot_wake_pulse  = false;
        a->mascot_blink_pulse = false;
    }

    RosieMascotPose pose;
    rosie_mascot_step(&a->mascot, &minp, dt, &pose);

    const double pal[ROSIE_MPAL_COUNT][3] = {
        { 0.890, 0.341, 0.431 }, /* #E3576E Wild Rose Crimson */
        { 0.922, 0.722, 0.365 }, /* #EBB85D Gold */
        { 0.953, 0.961, 0.976 }, /* #F3F5F9 Chalk */
        { 0.392, 0.812, 0.635 }, /* #64CFA2 Sage */
        { 0.950, 0.560, 0.260 }, /* Amber */
    };
    double base_r = 0.0, base_g = 0.0, base_b = 0.0;
    for (int c = 0; c < ROSIE_MPAL_COUNT; c++) {
        base_r += pose.color_w[c] * pal[c][0];
        base_g += pose.color_w[c] * pal[c][1];
        base_b += pose.color_w[c] * pal[c][2];
    }

    const float tex_scale = (float)MASCOT_TEX_SZ / MASCOT_BOX;
    const double radius   = 46.0 * dclamp(a->m_scale.value, 0.18, 2.0) * (double)tex_scale;
    const float mcx       = (float)MASCOT_TEX_SZ * 0.5f;
    const float mcy       = (float)MASCOT_TEX_SZ * 0.5f;

    memset(a->mascot_bgra, 0, sizeof(a->mascot_bgra));

    for (int i = 0; i < ROSIE_ROSE_PETALS; i++) {
        const RosieRosePetal *pt = &pose.petals[i];
        if (pt->alpha <= 0.01) continue;

        double gm   = clamp01(pt->glyph_mode);
        double lift = 0.19 * pt->emphasis * (1.0 - gm);
        float pr = (float)clamp01(base_r + (1.0 - base_r) * lift);
        float pg = (float)clamp01(base_g + (1.0 - base_g) * lift);
        float pb = (float)clamp01(base_b + (1.0 - base_b) * lift);
        float pa = (float)pt->alpha;

        if (gm > 0.86) {
            float x0, y0, x1, y1;
            project_mascot_pt(pt->bar_p0.x, pt->bar_p0.y, radius, a->m_spin_rad, a->m_rot_x.value, a->m_rot_y.value,
                              a->m_vel_angle, a->flight_stretch, mcx, mcy, &x0, &y0);
            project_mascot_pt(pt->bar_p1.x, pt->bar_p1.y, radius, a->m_spin_rad, a->m_rot_x.value, a->m_rot_y.value,
                              a->m_vel_angle, a->flight_stretch, mcx, mcy, &x1, &y1);
            float br = (float)fmax(1.2, pt->bar_radius * radius);
            raster_capsule_aa(a->mascot_bgra, MASCOT_TEX_SZ, x0, y0, x1, y1, br, pr, pg, pb, pa);
        } else {
            float px[ROSIE_PETAL_PTS], py[ROSIE_PETAL_PTS];
            for (int k = 0; k < ROSIE_PETAL_PTS; k++) {
                project_mascot_pt(pt->pts[k].x, pt->pts[k].y, radius, a->m_spin_rad, a->m_rot_x.value, a->m_rot_y.value,
                                  a->m_vel_angle, a->flight_stretch, mcx, mcy, &px[k], &py[k]);
            }
            float tension = (float)(0.20 - 0.06 * gm);
            static constexpr int kSub = 10;
            float vx[ROSIE_PETAL_PTS * kSub], vy[ROSIE_PETAL_PTS * kSub];
            int vn = 0;
            for (int k = 0; k < ROSIE_PETAL_PTS; k++) {
                int kp  = (k + ROSIE_PETAL_PTS - 1) % ROSIE_PETAL_PTS;
                int kn  = (k + 1) % ROSIE_PETAL_PTS;
                int knn = (k + 2) % ROSIE_PETAL_PTS;
                float p0x = px[k], p0y = py[k];
                float c1x = p0x + (px[kn]  - px[kp]) * tension;
                float c1y = p0y + (py[kn]  - py[kp]) * tension;
                float c2x = px[kn] - (px[knn] - p0x) * tension;
                float c2y = py[kn] - (py[knn] - p0y) * tension;
                float p3x = px[kn], p3y = py[kn];
                for (int s = 0; s < kSub; s++) {
                    float t = (float)s / (float)kSub;
                    float it = 1.0f - t;
                    float b0 = it * it * it;
                    float b1 = 3.0f * it * it * t;
                    float b2 = 3.0f * it * t * t;
                    float b3 = t * t * t;
                    vx[vn] = b0 * p0x + b1 * c1x + b2 * c2x + b3 * p3x;
                    vy[vn] = b0 * p0y + b1 * c1y + b2 * c2y + b3 * p3y;
                    vn++;
                }
            }
            raster_poly_aa(a->mascot_bgra, MASCOT_TEX_SZ, vx, vy, vn, pr, pg, pb, pa);
        }
    }

    a->mascot_bmp->CopyFromMemory(NULL, a->mascot_bgra, (UINT32)(MASCOT_TEX_SZ * 4));
    float x0 = (float)a->m_pos_x.value - MASCOT_BOX * 0.5f;
    float y0 = (float)a->m_pos_y.value - MASCOT_BOX * 0.5f;
    a->rt->DrawBitmap(a->mascot_bmp, D2D1::RectF(x0, y0, x0 + MASCOT_BOX, y0 + MASCOT_BOX),
                      1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
}

/* ---------------- Authentic Rosie Under-Glow & Smoked-Glass Controls ---------------- */

static void add_hit(SetupApp *a, D2D1_RECT_F rc, int id) {
    if (a->hit_count < 56) {
        a->hits[a->hit_count].rc = rc;
        a->hits[a->hit_count].id = id;
        a->hit_count++;
    }
}

static void draw_text(SetupApp *a, const char *txt, D2D1_RECT_F rc, IDWriteTextFormat *fmt,
                      D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!txt || !*txt || !fmt || col.a <= 0.01f) return;
    wchar_t wbuf[512];
    int n = utf8_to_wide(txt, wbuf, 512);
    if (n <= 1) return;
    fmt->SetTextAlignment(align);
    a->brush->SetColor(col);
    a->rt->DrawText(wbuf, (UINT32)(n - 1), fmt, rc, a->brush);
}

static void draw_button(SetupApp *a, D2D1_RECT_F rc, const char *label, int id, bool primary, float alpha) {
    if (alpha > 0.4f) add_hit(a, rc, id);
    bool hov = (a->hover_id == id);
    bool prs = (a->press_id == id);
    D2D1_RECT_F d = prs ? D2D1::RectF(rc.left + 1.0f, rc.top + 1.0f, rc.right - 1.0f, rc.bottom - 1.0f) : rc;
    float rad = (d.bottom - d.top) * 0.5f;
    SdfStyle st = primary ? (hov ? SDF_PRIMARY_HOV : SDF_PRIMARY) : (hov ? SDF_GLASS_HOV : SDF_GLASS);
    draw_sdf_rrect(a, d, rad, st, alpha);
    draw_text(a, label, d, a->fmt_label, hex_col(COL_INK_STRONG, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void draw_segmented_pill(SetupApp *a, float x, float y, float w, float h,
                                const char *const *labels, int count, int selected,
                                float spring_pos, int base_hit_id, float alpha) {
    D2D1_RECT_F track = snap_rect(a, x, y, x + w, y + h);
    draw_sdf_rrect(a, track, h * 0.5f, SDF_TRACK, alpha);

    float pad = 3.0f;
    float iw  = (w - pad * 2.0f) / (float)count;
    float sx  = x + pad + iw * spring_pos;
    D2D1_RECT_F thumb = snap_rect(a, sx, y + pad, sx + iw, y + h - pad);
    draw_sdf_rrect(a, thumb, (h - pad * 2.0f) * 0.5f, SDF_PRIMARY, alpha);

    for (int i = 0; i < count; i++) {
        D2D1_RECT_F cell = snap_rect(a, x + pad + iw * i, y + pad, x + pad + iw * (i + 1), y + h - pad);
        if (alpha > 0.4f) add_hit(a, cell, base_hit_id + i);
        bool sel = (i == selected);
        bool hov = (a->hover_id == base_hit_id + i);
        if (!sel && hov) {
            draw_sdf_rrect(a, cell, (h - pad * 2.0f) * 0.5f, SDF_GLASS_HOV, alpha * 0.55f);
        }
        draw_text(a, labels[i], cell, a->fmt_small,
                  sel ? hex_col(COL_INK_STRONG, alpha) : hex_col(COL_MUTED, alpha),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

static void draw_model_source_bar(SetupApp *a, float x, float y, float w, const char *custom_path,
                                  const char *default_hint, const char *btn_label, int browse_id, float alpha) {
    bool has_file = (custom_path && custom_path[0] != '\0');
    D2D1_RECT_F info = snap_rect(a, x, y, x + w - 104.0f, y + 30.0f);
    draw_sdf_rrect(a, info, 10.0f, SDF_TRACK, alpha);

    char disp[280];
    if (has_file) snprintf(disp, sizeof(disp), "Local: %s", basename_of(custom_path));
    else          snprintf(disp, sizeof(disp), "%s", default_hint);

    if (has_file) draw_sdf_circle(a, info.left + 12.0f, y + 15.0f, 3.0f, SDF_CIRCLE_SAGE, alpha);
    draw_text(a, disp, snap_rect(a, info.left + (has_file ? 22.0f : 11.0f), y, info.right - 8.0f, y + 30.0f),
              has_file ? a->fmt_mono : a->fmt_caption,
              has_file ? hex_col(COL_SAGE, alpha) : hex_col(COL_SUBTLE, alpha));

    D2D1_RECT_F btn = snap_rect(a, x + w - 96.0f, y, x + w, y + 30.0f);
    if (alpha > 0.4f) add_hit(a, btn, browse_id);
    bool hov = (a->hover_id == browse_id);
    draw_sdf_rrect(a, btn, 15.0f, hov ? SDF_GLASS_HOV : SDF_GLASS, alpha);
    draw_text(a, btn_label, btn, a->fmt_caption, hex_col(COL_INK, alpha), DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void draw_switch_row(SetupApp *a, float x, float y, float w, const char *label,
                            double anim_t, bool installed, int id, bool divider, float alpha) {
    D2D1_RECT_F row = snap_rect(a, x, y, x + w, y + 39.0f);
    if (alpha > 0.4f) add_hit(a, row, id);
    if (a->hover_id == id) {
        draw_sdf_rrect(a, row, 10.0f, SDF_GLASS_HOV, alpha * 0.42f);
    }

    draw_text(a, label, snap_rect(a, x + 14.0f, y, x + w - 96.0f, y + 39.0f),
              a->fmt_label, hex_col(COL_INK, alpha));

    if (installed) {
        draw_sdf_circle(a, x + w - 74.0f, y + 19.5f, 3.0f, SDF_CIRCLE_SAGE, alpha);
        draw_text(a, "Installed", snap_rect(a, x + w - 66.0f, y, x + w - 14.0f, y + 39.0f),
                  a->fmt_caption, hex_col(COL_SAGE, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else {
        float sw = 38.0f, sh = 22.0f;
        float sx = snap(a, x + w - sw - 14.0f);
        float sy = snap(a, y + (39.0f - sh) * 0.5f);
        float t  = (float)clamp01(anim_t);
        D2D1_RECT_F swr = D2D1::RectF(sx, sy, sx + sw, sy + sh);
        draw_sdf_rrect(a, swr, sh * 0.5f, SDF_TRACK, alpha);
        if (t > 0.02f) draw_sdf_rrect(a, swr, sh * 0.5f, SDF_ROSE_BAR, alpha * t);

        float kr = 7.5f;
        float kx = sx + 3.5f + kr + (sw - 7.0f - kr * 2.0f) * t;
        float ky = sy + sh * 0.5f;
        draw_sdf_circle(a, kx, ky, kr, SDF_CIRCLE_KNOB, alpha);
    }

    if (divider) {
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float dy  = snap(a, y + 39.0f);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f * alpha));
        a->rt->FillRectangle(D2D1::RectF(snap(a, x + 14.0f), dy, snap(a, x + w - 14.0f), dy + px1), a->brush);
    }
}

/* ---------------- State Mapping & Springs ---------------- */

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
    a->mascot_pulse = 0.6;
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

static void step_all_springs(SetupApp *a, double dt) {
    a->anim_time += dt;
    step_mascot_director(a, dt);

    spring_step_stable(&a->sp_ui_reveal,    a->intro_finished ? 1.0 : 0.0, dt);
    spring_step_stable(&a->sp_ui_y,         a->intro_finished ? 0.0 : 12.0, dt);
    spring_step_stable(&a->sp_install_fade, (a->page == PAGE_INSTALLING) ? 1.0 : 0.0, dt);

    int nav_i = (a->page <= PAGE_SYSTEM) ? (int)a->page : 3;
    spring_step_stable(&a->sp_nav,        (double)nav_i,                      dt);
    spring_step_stable(&a->sp_preset,     (double)a->plan.preset,             dt);
    spring_step_stable(&a->sp_lang,       (double)a->lang_idx,                dt);
    spring_step_stable(&a->sp_dict,       (double)dict_to_idx(a->plan.model), dt);
    spring_step_stable(&a->sp_tts,        (double)a->plan.tts,                dt);
    spring_step_stable(&a->sp_chat,       (double)a->plan.chat_model,         dt);
    spring_step_stable(&a->sp_vis,        (double)a->plan.vision_model,       dt);
    spring_step_stable(&a->sp_page_alpha, 1.0,                                dt);
    spring_step_stable(&a->sp_page_x,     0.0,                                dt);
    spring_step_stable(&a->sp_vram_ratio, target_vram_ratio(a),               dt);

    int pct = (int)InterlockedCompareExchange(&a->progress_pct, 0, 0);
    spring_step_stable(&a->sp_progress, (double)pct, dt);

    for (int i = 0; i < 8; i++) {
        spring_step_stable(&a->sp_tog[i], get_toggle_state(a, i) ? 1.0 : 0.0, dt);
    }

    a->mascot_pulse *= exp(-dt * 4.5);
    if (a->mascot_pulse < 0.005) a->mascot_pulse = 0.0;
}

/* ---------------- Main High-FPS Frame Render ---------------- */

static void render_setup(SetupApp *a) {
    if (!d2d_ensure_target(a)) return;

    int64_t now_us = rosie_time_monotonic_us();
    double dt = (a->last_frame_us > 0) ? ((double)(now_us - a->last_frame_us) / 1000000.0) : 0.008;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.033) dt = 0.033;
    a->last_frame_us = now_us;

    step_all_springs(a, dt);
    a->hit_count = 0;

    a->rt->BeginDraw();
    if (a->acrylic_active) {
        /* 89% opaque obsidian over heavy native DWM Acrylic frosted blur (~11% subtle glass translucency) */
        a->rt->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        if (a->bg_glow_bmp) {
            a->rt->DrawBitmap(a->bg_glow_bmp, D2D1::RectF(0.0f, 0.0f, WIN_DIP_W, WIN_DIP_H),
                              1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    } else {
        a->rt->Clear(hex_col(COL_BG));
        if (a->bg_glow_bmp) {
            a->rt->DrawBitmap(a->bg_glow_bmp, D2D1::RectF(0.0f, 0.0f, WIN_DIP_W, WIN_DIP_H * 0.65f),
                              1.0f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
    }

    if (a->demo_mode) {
        D2D1_RECT_F rep_rc = snap_rect(a, 16.0f, 14.0f, 152.0f, 34.0f);
        if (a->page != PAGE_INSTALLING) add_hit(a, rep_rc, HIT_REPLAY_DEMO);
        draw_text(a, a->hover_id == HIT_REPLAY_DEMO ? "Preview · Replay" : "Preview mode",
                  rep_rc, a->fmt_caption,
                  hex_col(a->hover_id == HIT_REPLAY_DEMO ? COL_BLUSH : COL_SUBTLE, 0.88f));
    }

    const float ui_rev   = (float)clamp01(a->sp_ui_reveal.value);
    const float ui_y     = (float)a->sp_ui_y.value;
    const float inst_f   = (float)clamp01(a->sp_install_fade.value);
    const float setup_a  = ui_rev * (1.0f - inst_f);

    /* ---------------- TOP-RIGHT WINDOW CONTROLS (always crisp & accessible) ---------------- */
    {
        D2D1_RECT_F min_rc = snap_rect(a, WIN_DIP_W - 76.0f, 18.0f, WIN_DIP_W - 48.0f, 46.0f);
        D2D1_RECT_F cls_rc = snap_rect(a, WIN_DIP_W - 42.0f, 18.0f, WIN_DIP_W - 14.0f, 46.0f);
        add_hit(a, min_rc, HIT_MINIMIZE);
        add_hit(a, cls_rc, HIT_CLOSE);
        if (a->hover_id == HIT_MINIMIZE) draw_sdf_rrect(a, min_rc, 14.0f, SDF_GLASS_HOV, 0.85f);
        if (a->hover_id == HIT_CLOSE)    draw_sdf_rrect(a, cls_rc, 14.0f, SDF_PRIMARY_HOV, 0.90f);
        draw_text(a, "–", min_rc, a->fmt_label, hex_col(COL_MUTED), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(a, "×", cls_rc, a->fmt_label, a->hover_id == HIT_CLOSE ? hex_col(COL_BLUSH) : hex_col(COL_MUTED),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    /* ---------------- SETUP UI COLUMNS (fades smoothly in after intro & out during center-stage install) ---------------- */
    if (setup_a > 0.01f) {
        /* Subtle neutral hairline column divider */
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float vx  = snap(a, LEFT_COL_W);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.065f * setup_a));
        a->rt->FillRectangle(D2D1::RectF(vx, 32.0f, vx + px1, WIN_DIP_H - 32.0f), a->brush);

        /* Left column: Brand + clean dotless steps + clean non-redundant hardware telemetry */
        draw_text(a, "Rosie", snap_rect(a, 24.0f, 184.0f + ui_y, LEFT_COL_W - 24.0f, 214.0f + ui_y),
                  a->fmt_brand, hex_col(COL_INK_STRONG, setup_a), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(a, "v2.24", snap_rect(a, 24.0f, 213.0f + ui_y, LEFT_COL_W - 24.0f, 230.0f + ui_y),
                  a->fmt_caption, hex_col(COL_SUBTLE, setup_a), DWRITE_TEXT_ALIGNMENT_CENTER);

        if (a->page <= PAGE_SYSTEM) {
            static const char *const kSteps[4] = { "Overview", "Speech", "Models", "System" };
            float nav_y0   = 254.0f + ui_y;
            float nav_step = 36.0f;

            /* Boxless gliding left-middle glow + active highlight typography (ZERO card/box around steps!) */
            float ay = nav_y0 + (float)a->sp_nav.value * nav_step;
            draw_sdf_rrect(a, snap_rect(a, 28.0f, ay, LEFT_COL_W - 28.0f, ay + 32.0f), 0.0f, SDF_NAV_ACTIVE, setup_a);

            for (int i = 0; i < 4; i++) {
                float sy = nav_y0 + i * nav_step;
                D2D1_RECT_F srect = snap_rect(a, 28.0f, sy, LEFT_COL_W - 28.0f, sy + 32.0f);
                if (setup_a > 0.4f) add_hit(a, srect, HIT_NAV_0 + i);
                bool act = ((int)a->page == i);
                bool hov = (a->hover_id == HIT_NAV_0 + i);
                draw_text(a, kSteps[i], snap_rect(a, 44.0f, sy, LEFT_COL_W - 28.0f, sy + 32.0f),
                          act ? a->fmt_nav_active : a->fmt_small,
                          act ? hex_col(COL_INK_STRONG, setup_a)
                              : (hov ? hex_col(COL_INK, setup_a) : hex_col(COL_SUBTLE, setup_a)));
            }
        }

        /* Clean, airy hardware readout — NO duplicate VRAM, NO cramped card box! */
        {
            float hx = 28.0f, hw = LEFT_COL_W - 56.0f, hy = WIN_DIP_H - 102.0f + ui_y;

            draw_text(a, a->hw.gpu_name, snap_rect(a, hx, hy, hx + hw, hy + 18.0f),
                      a->fmt_small, hex_col(COL_INK, setup_a));

            if (a->hw.ram_total_mb >= 1024ULL) {
                char ram_line[48];
                snprintf(ram_line, sizeof(ram_line), "%.0f GB RAM", (double)a->hw.ram_total_mb / 1024.0);
                draw_text(a, ram_line, snap_rect(a, hx, hy + 20.0f, hx + hw, hy + 36.0f),
                          a->fmt_caption, hex_col(COL_SUBTLE, setup_a));
            }

            uint64_t est_vram = rosie_inst_plan_estimate_vram_mb(&a->plan);
            uint64_t cap_vram = (a->hw.vram_mb > 0u) ? (uint64_t)a->hw.vram_mb : 8192ULL;
            bool tight = (est_vram > (cap_vram * 85ULL) / 100ULL);
            bool over  = (est_vram > cap_vram);

            /* Sleek SDF anti-aliased read-only animated VRAM bar */
            D2D1_RECT_F bar_tr = snap_rect(a, hx, hy + 46.0f, hx + hw, hy + 52.0f);
            draw_sdf_rrect(a, bar_tr, 3.0f, SDF_TRACK, setup_a);
            float fill_w = (bar_tr.right - bar_tr.left) * (float)clamp01(a->sp_vram_ratio.value);
            if (fill_w >= 4.0f) {
                D2D1_RECT_F bar_fl = D2D1::RectF(bar_tr.left, bar_tr.top, bar_tr.left + fill_w, bar_tr.bottom);
                draw_sdf_rrect(a, bar_fl, 3.0f, (over || tight) ? SDF_AMBER_BAR : SDF_ROSE_BAR, setup_a);
            }

            uint64_t disk_mb = rosie_inst_plan_estimate_mb(&a->plan, &a->hw);
            char est_lbl[80];
            if (disk_mb >= 1024ULL) {
                snprintf(est_lbl, sizeof(est_lbl), "%.1f / %.0f GB VRAM · ~%.1f GB disk",
                         (double)est_vram / 1024.0, (double)cap_vram / 1024.0, (double)disk_mb / 1024.0);
            } else {
                snprintf(est_lbl, sizeof(est_lbl), "%.1f / %.0f GB VRAM · ~%llu MB",
                         (double)est_vram / 1024.0, (double)cap_vram / 1024.0, (unsigned long long)disk_mb);
            }
            draw_text(a, est_lbl, snap_rect(a, hx, hy + 59.0f, hx + hw, hy + 75.0f),
                      a->fmt_caption, over ? hex_col(COL_GOLD, setup_a) : hex_col(COL_MUTED, setup_a));
        }

        /* ---------------- RIGHT WORKSPACE ---------------- */
        const float pa = setup_a * (float)clamp01(a->sp_page_alpha.value);
        const float rx = LEFT_COL_W + 38.0f + (float)a->sp_page_x.value;
        const float rw = WIN_DIP_W - (LEFT_COL_W + 38.0f) - 38.0f;

        if (a->page == PAGE_OVERVIEW) {
            float y = 48.0f + ui_y;
            draw_text(a, "Overview", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(COL_INK_STRONG, pa));
            y += 38.0f;
            draw_text(a, "Choose a starting setup profile. Full Suite includes local voice and AI; Stream Host installs only the lightweight streaming server.",
                      snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(COL_MUTED, pa));
            y += 54.0f;

            draw_text(a, "Setup mode", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            static const char *const kPresets[3] = { "Full Suite", "Stream Host", "Custom" };
            draw_segmented_pill(a, rx, y, rw, 38.0f, kPresets, 3, (int)a->plan.preset,
                                (float)a->sp_preset.value, HIT_PRESET_0, pa);
            y += 62.0f;

            draw_text(a, "Spoken language", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            draw_segmented_pill(a, rx, y, 260.0f, 36.0f, kLangLabels, 4, a->lang_idx,
                                (float)a->sp_lang.value, HIT_LANG_0, pa);
            y += 60.0f;

            draw_text(a, "Install folder", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            D2D1_RECT_F fbox = snap_rect(a, rx, y, rx + rw - 98.0f, y + 36.0f);
            draw_sdf_rrect(a, fbox, 10.0f, SDF_TRACK, pa);
            draw_text(a, a->plan.install_dir, snap_rect(a, fbox.left + 12.0f, fbox.top, fbox.right - 10.0f, fbox.bottom),
                      a->fmt_mono, hex_col(COL_INK, pa));
            draw_button(a, snap_rect(a, rx + rw - 88.0f, y, rx + rw, y + 36.0f), "Browse", HIT_BROWSE_DIR, false, pa);
            y += 52.0f;

            draw_text(a, "Everything here can be changed anytime later in Settings.",
                      snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));

            draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                        "Next", HIT_NEXT, true, pa);
        } else if (a->page == PAGE_SPEECH) {
            float y = 48.0f + ui_y;
            draw_text(a, "Speech", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(COL_INK_STRONG, pa));
            y += 38.0f;
            draw_text(a, "Dictation transcribes your voice locally. Voice replies let Rosie speak back aloud. Pick existing local files or let Rosie fetch them later.",
                      snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(COL_MUTED, pa));
            y += 56.0f;

            draw_text(a, "Dictation model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            static const char *const kDicts[3] = { "Gemma 4 E4B", "Gemma 4 E2B", "None" };
            draw_segmented_pill(a, rx, y, rw, 36.0f, kDicts, 3, dict_to_idx(a->plan.model),
                                (float)a->sp_dict.value, HIT_DICT_0, pa);
            y += 44.0f;
            draw_model_source_bar(a, rx, y, rw, a->plan.dictation_path,
                                  a->plan.model == ROSIE_INST_MODEL_NONE ? "No local dictation model" : "Download automatically on first launch",
                                  "Browse .gguf", HIT_BROWSE_DICT, pa);
            y += 56.0f;

            draw_text(a, "Voice replies (TTS)", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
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

            draw_text(a, "All speech models can be changed anytime in Settings.",
                      snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));

            draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
            draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f), "Next", HIT_NEXT, true, pa);
        } else if (a->page == PAGE_MODELS) {
            float y = 48.0f + ui_y;
            draw_text(a, "Models", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(COL_INK_STRONG, pa));
            y += 38.0f;
            draw_text(a, "Select optional local models for assistant chat and screen reading. Specialist slots load on demand and share VRAM cleanly.",
                      snap_rect(a, rx, y, rx + rw, y + 40.0f), a->fmt_body, hex_col(COL_MUTED, pa));
            y += 56.0f;

            draw_text(a, "Chat model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            static const char *const kChats[4] = { "Shared", "Qwen 3.5 9B", "Gemma 4 E4B", "API / None" };
            draw_segmented_pill(a, rx, y, rw, 36.0f, kChats, 4, (int)a->plan.chat_model,
                                (float)a->sp_chat.value, HIT_CHAT_0, pa);
            y += 44.0f;
            draw_model_source_bar(a, rx, y, rw, a->plan.chat_path,
                                  a->plan.chat_model == ROSIE_INST_CHAT_SHARED ? "Reuses dictation model (0 extra VRAM)" :
                                  (a->plan.chat_model == ROSIE_INST_CHAT_NONE ? "Configure cloud API provider in Settings" : "Select local GGUF or fetch in Settings"),
                                  "Browse .gguf", HIT_BROWSE_CHAT, pa);
            y += 56.0f;

            draw_text(a, "Vision model", snap_rect(a, rx, y, rx + rw, y + 20.0f), a->fmt_label, hex_col(COL_INK, pa));
            y += 26.0f;
            static const char *const kVis[4] = { "Auto", "Qwen 3 VL 8B", "Gemma 4", "Off" };
            draw_segmented_pill(a, rx, y, rw, 36.0f, kVis, 4, (int)a->plan.vision_model,
                                (float)a->sp_vis.value, HIT_VIS_0, pa);
            y += 44.0f;
            draw_model_source_bar(a, rx, y, rw, a->plan.vision_path,
                                  a->plan.vision_model == ROSIE_INST_VISION_OFF ? "Screen reading disabled" : "On-demand screen grounding model",
                                  "Browse .gguf", HIT_BROWSE_VISION, pa);
            y += 48.0f;

            draw_text(a, "You can add API providers or switch local GGUF files anytime in Settings.",
                      snap_rect(a, rx, y, rx + rw, y + 22.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));

            draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
            draw_button(a, snap_rect(a, rx + rw - 118.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f), "Next", HIT_NEXT, true, pa);
        } else if (a->page == PAGE_SYSTEM) {
            float y = 42.0f + ui_y;
            draw_text(a, "System", snap_rect(a, rx, y, rx + rw, y + 30.0f), a->fmt_title, hex_col(COL_INK_STRONG, pa));
            y += 36.0f;
            draw_text(a, "Optional drivers for virtual 2nd monitors, gamepads, and local network pairing. Drivers already present on this PC are skipped.",
                      snap_rect(a, rx, y, rx + rw, y + 36.0f), a->fmt_body, hex_col(COL_MUTED, pa));
            y += 46.0f;

            D2D1_RECT_F grp = snap_rect(a, rx, y, rx + rw, y + 39.0f * 8.0f);
            draw_sdf_rrect(a, grp, 14.0f, SDF_GROUP, pa);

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
        } else if (a->page == PAGE_DONE) {
            float y = 52.0f + ui_y;
            draw_text(a, a->install_ok ? "Ready to pair" : a->error_msg,
                      snap_rect(a, rx, y, rx + rw, y + 32.0f),
                      a->fmt_title, a->install_ok ? hex_col(COL_INK_STRONG, pa) : hex_col(COL_BLUSH, pa));
            y += 48.0f;

            if (a->install_ok) {
                if (a->pair_qr_valid && a->pair_qr.size > 0) {
                    float qsz = 186.0f;
                    D2D1_RECT_F qcard = snap_rect(a, rx, y, rx + qsz, y + qsz);
                    a->brush->SetColor(hex_col(0xF8F4F4u, pa));
                    a->rt->FillRoundedRectangle(D2D1::RoundedRect(qcard, 14.0f, 14.0f), a->brush);
                    float qz = 12.0f;
                    float cell = (qsz - qz * 2.0f) / (float)a->pair_qr.size;
                    a->brush->SetColor(hex_col(0x141011u, pa));
                    for (int qy = 0; qy < a->pair_qr.size; qy++) {
                        for (int qx = 0; qx < a->pair_qr.size; qx++) {
                            if (rosie_qr_get(&a->pair_qr, qx, qy)) {
                                a->rt->FillRectangle(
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

                draw_text(a, "Host",       snap_rect(a, kx, y + 6.0f,   kx + kw, y + 22.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));
                draw_text(a, i1,           snap_rect(a, kx, y + 24.0f,  kx + kw, y + 44.0f), a->fmt_mono,    hex_col(COL_INK_STRONG, pa));
                draw_text(a, "Secret Key", snap_rect(a, kx, y + 58.0f,  kx + kw, y + 74.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));
                draw_text(a, i2,           snap_rect(a, kx, y + 76.0f,  kx + kw, y + 96.0f), a->fmt_mono,    hex_col(COL_MUTED, pa));
                draw_text(a, "Host Key",   snap_rect(a, kx, y + 110.0f, kx + kw, y + 126.0f), a->fmt_caption, hex_col(COL_SUBTLE, pa));
                draw_text(a, i3,           snap_rect(a, kx, y + 128.0f, kx + kw, y + 148.0f), a->fmt_mono,    hex_col(COL_MUTED, pa));

                float by = y + 210.0f;
                float bw = (rw - 16.0f) / 3.0f;
                draw_button(a, snap_rect(a, rx,                   by, rx + bw,           by + 34.0f), "Copy Link",       HIT_COPY_LINK,    false, pa);
                draw_button(a, snap_rect(a, rx + bw + 8.0f,       by, rx + bw * 2 + 8.0f, by + 34.0f), "Copy Secret Key", HIT_COPY_SECRET,  false, pa);
                draw_button(a, snap_rect(a, rx + (bw + 8.0f) * 2, by, rx + rw,           by + 34.0f), "Copy Host Key",   HIT_COPY_HOSTKEY, false, pa);
            }

            if (!a->install_ok) {
                draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 106.0f, WIN_DIP_H - 28.0f), "Previous", HIT_PREV, false, pa);
            } else if (a->demo_mode) {
                draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 132.0f, WIN_DIP_H - 28.0f), "Replay demo", HIT_REPLAY_DEMO, false, pa);
            }
            draw_button(a, snap_rect(a, rx + rw - 148.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                        a->demo_mode ? "Close" : (a->install_ok ? "Launch Rosie" : "Close"),
                        a->demo_mode ? HIT_CLOSE : (a->install_ok ? HIT_LAUNCH : HIT_CLOSE), true, pa);
        } else if (a->page == PAGE_UNINSTALL) {
            float y = 185.0f + ui_y;
            draw_text(a, "Remove Rosie from this PC?", snap_rect(a, rx, y, rx + rw, y + 32.0f),
                      a->fmt_title, hex_col(COL_INK_STRONG, pa));
            draw_button(a, snap_rect(a, rx, y + 56.0f, rx + 128.0f, y + 92.0f), "Uninstall", HIT_DO_UNINSTALL, true, pa);
            draw_button(a, snap_rect(a, rx + 140.0f, y + 56.0f, rx + 244.0f, y + 92.0f), "Cancel", HIT_CLOSE, false, pa);
        }

        if (a->toast_msg[0] && GetTickCount64() < a->toast_until_ms) {
            draw_text(a, a->toast_msg, snap_rect(a, rx, WIN_DIP_H - 96.0f, rx + rw, WIN_DIP_H - 74.0f),
                      a->fmt_caption, hex_col(COL_BLUSH, setup_a));
        }
    }

    /* ---------------- CENTER-STAGE INSTALL PROGRESS (Rosie centered above live step tracker!) ---------------- */
    if (inst_f > 0.01f) {
        char st[256];
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(st, a->status_msg, sizeof(st));
        LeaveCriticalSection(&a->mu);
        int cur_step = (int)InterlockedCompareExchange(&a->install_step, 0, 0);
        float pct_smooth = (float)clamp01(a->sp_progress.value / 100.0);

        float cx = WIN_DIP_W * 0.5f;
        float bar_w = 420.0f;
        float bx0 = cx - bar_w * 0.5f;

        draw_text(a, st[0] ? st : "Installing Rosie",
                  snap_rect(a, bx0, 268.0f, bx0 + bar_w, 298.0f),
                  a->fmt_title, hex_col(COL_INK_STRONG, inst_f), DWRITE_TEXT_ALIGNMENT_CENTER);

        D2D1_RECT_F tr = snap_rect(a, bx0, 314.0f, bx0 + bar_w, 322.0f);
        draw_sdf_rrect(a, tr, 4.0f, SDF_TRACK, inst_f);
        float fw = (tr.right - tr.left) * pct_smooth;
        if (fw >= 5.0f) {
            draw_sdf_rrect(a, D2D1::RectF(tr.left, tr.top, tr.left + fw, tr.bottom), 4.0f, SDF_ROSE_BAR, inst_f);
        }

        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%d%%", (int)lrint(pct_smooth * 100.0f));
        draw_text(a, pbuf, snap_rect(a, bx0, 330.0f, bx0 + bar_w, 348.0f),
                  a->fmt_caption, hex_col(COL_MUTED, inst_f), DWRITE_TEXT_ALIGNMENT_CENTER);

        /* Clean 5-step centered progress tracker */
        static const char *const kInstSteps[5] = {
            "Folders",
            "Rosie binary",
            "Drivers and firewall",
            "Configuration",
            "TLS 1.3 pairing keys"
        };
        float sy0 = 370.0f;
        for (int i = 0; i < 5; i++) {
            float sy = sy0 + i * 28.0f;
            bool done = (cur_step > i);
            bool active = (cur_step == i);
            if (done) {
                draw_sdf_circle(a, cx - 92.0f, sy + 11.0f, 3.5f, SDF_CIRCLE_SAGE, inst_f);
            } else if (active) {
                draw_sdf_circle(a, cx - 92.0f, sy + 11.0f, 3.8f, SDF_CIRCLE_ROSE, inst_f);
            } else {
                draw_sdf_circle(a, cx - 92.0f, sy + 11.0f, 2.6f, SDF_TRACK, inst_f);
            }
            draw_text(a, kInstSteps[i], snap_rect(a, cx - 78.0f, sy, cx + 140.0f, sy + 22.0f),
                      a->fmt_small,
                      done ? hex_col(COL_SAGE, inst_f) : (active ? hex_col(COL_INK_STRONG, inst_f) : hex_col(COL_SUBTLE, inst_f)));
        }
    }

    /* ---------------- LIVING WILD-ROSE MASCOT (Always drawn on top in full 3D physics flight!) ---------------- */
    if (a->flight_mode == FLIGHT_DONE) {
        float mr = (float)(46.0 * a->m_scale.value + 10.0);
        add_hit(a, snap_rect(a, (float)a->m_pos_x.value - mr, (float)a->m_pos_y.value - mr,
                             (float)a->m_pos_x.value + mr, (float)a->m_pos_y.value + mr), HIT_MASCOT);
    }
    draw_living_mascot(a, dt);

    HRESULT hr = a->rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) d2d_discard_target(a);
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
            g_s.mascot_blink_pulse = true;
            break;
        case HIT_CLOSE: g_s.running = false; PostQuitMessage(0); break;
        case HIT_MINIMIZE: ShowWindow(hwnd, SW_MINIMIZE); break;
        case HIT_PREV:
            if (g_s.page == PAGE_DONE) transition_to_page(&g_s, PAGE_SYSTEM);
            else if (g_s.page > PAGE_OVERVIEW && g_s.page <= PAGE_SYSTEM) {
                transition_to_page(&g_s, (SetupPage)((int)g_s.page - 1));
            }
            break;
        case HIT_NEXT:
            if (g_s.page < PAGE_SYSTEM) {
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
            if (browse_gguf_file(hwnd, L"Select chat GGUF model",
                                 g_s.plan.chat_path, sizeof(g_s.plan.chat_path))) {
                if (g_s.plan.chat_model == ROSIE_INST_CHAT_NONE || g_s.plan.chat_model == ROSIE_INST_CHAT_SHARED) {
                    g_s.plan.chat_model = ROSIE_INST_CHAT_QWEN35_9B;
                }
                show_toast(&g_s, "Chat model selected");
            }
            break;
        case HIT_BROWSE_VISION:
            if (browse_gguf_file(hwnd, L"Select vision GGUF model",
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
            transition_to_page(&g_s, PAGE_SPEECH);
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
            InterlockedExchange(&g_s.install_step, 0);
            transition_to_page(&g_s, PAGE_INSTALLING);
            g_s.worker = CreateThread(NULL, 0, install_worker_thread, &g_s, 0, NULL);
            break;
        case HIT_REPLAY_DEMO:
            if (g_s.demo_mode && g_s.page != PAGE_INSTALLING) {
                if (g_s.worker) {
                    WaitForSingleObject(g_s.worker, 2000);
                    CloseHandle(g_s.worker);
                    g_s.worker = NULL;
                }
                g_s.page = PAGE_OVERVIEW;
                g_s.install_ok = false;
                InterlockedExchange(&g_s.progress_pct, 0);
                InterlockedExchange(&g_s.install_step, 0);
                rosie_spring_reset(&g_s.sp_ui_reveal, 0.0);
                rosie_spring_reset(&g_s.sp_ui_y, 10.0);
                rosie_spring_reset(&g_s.sp_install_fade, 0.0);
                rosie_spring_reset(&g_s.sp_nav, 0.0);
                rosie_spring_reset(&g_s.sp_page_alpha, 1.0);
                rosie_spring_reset(&g_s.sp_page_x, 0.0);
                rosie_spring_reset(&g_s.sp_progress, 0.0);
                init_opening_flight(&g_s);
            }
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
            if (!g_s.demo_mode) {
                char exe_p[380];
                snprintf(exe_p, sizeof(exe_p), "%s\\rosie.exe", g_s.plan.install_dir);
                wchar_t wexe[MAX_PATH * 2], wdir[MAX_PATH * 2];
                utf8_to_wide(exe_p, wexe, (int)(sizeof(wexe) / sizeof(wexe[0])));
                utf8_to_wide(g_s.plan.install_dir, wdir, (int)(sizeof(wdir) / sizeof(wdir[0])));
                if (file_exists_u8(exe_p)) ShellExecuteW(NULL, L"open", wexe, NULL, wdir, SW_SHOWNORMAL);
            }
            g_s.running = false;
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
            g_s.running = false;
            PostQuitMessage(0);
            return 0;
        }
        break;
    case WM_PAINT:
        ValidateRect(hwnd, NULL);
        return 0;
    case WM_DESTROY:
        g_s.running = false;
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
    rosie_mascot_init(&g_s.mascot, 0x6d2b79f5u);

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

    /* Snappy, critically-damped UI springs (~135-185ms crisp feel; Rosie mascot physics unchanged!) */
    g_s.lang_idx = 0;
    rosie_spring_init(&g_s.sp_ui_reveal,    0.0,                                 420.0, 41.0);
    rosie_spring_init(&g_s.sp_ui_y,         10.0,                                420.0, 41.0);
    rosie_spring_init(&g_s.sp_install_fade, 0.0,                                 420.0, 41.0);
    rosie_spring_init(&g_s.sp_nav,          0.0,                                 620.0, 50.0);
    rosie_spring_init(&g_s.sp_preset,       (double)g_s.plan.preset,             620.0, 50.0);
    rosie_spring_init(&g_s.sp_lang,         0.0,                                 620.0, 50.0);
    rosie_spring_init(&g_s.sp_dict,         (double)dict_to_idx(g_s.plan.model), 620.0, 50.0);
    rosie_spring_init(&g_s.sp_tts,          (double)g_s.plan.tts,                620.0, 50.0);
    rosie_spring_init(&g_s.sp_chat,         (double)g_s.plan.chat_model,         620.0, 50.0);
    rosie_spring_init(&g_s.sp_vis,          (double)g_s.plan.vision_model,       620.0, 50.0);
    rosie_spring_init(&g_s.sp_page_alpha,   1.0,                                 560.0, 47.5);
    rosie_spring_init(&g_s.sp_page_x,       0.0,                                 560.0, 47.5);
    rosie_spring_init(&g_s.sp_vram_ratio,   target_vram_ratio(&g_s),             380.0, 39.0);
    rosie_spring_init(&g_s.sp_progress,     0.0,                                 340.0, 37.0);
    for (int i = 0; i < 8; i++) {
        rosie_spring_init(&g_s.sp_tog[i], get_toggle_state(&g_s, i) ? 1.0 : 0.0, 680.0, 52.0);
    }
    init_opening_flight(&g_s);
    g_s.mouse_x_dip = LEFT_COL_W * 0.5f;
    g_s.mouse_y_dip = 118.0f;

    g_s.uninstall_mode = (cmd && strstr(cmd, "--uninstall") != NULL);
    g_s.manage_mode    = (cmd && strstr(cmd, "--manage") != NULL);
    g_s.demo_mode      = (cmd && (strstr(cmd, "--demo") != NULL ||
                                  strstr(cmd, "--dry-run") != NULL ||
                                  strstr(cmd, "--test-ui") != NULL));
    g_s.page           = g_s.uninstall_mode ? PAGE_UNINSTALL : PAGE_OVERVIEW;
    if (g_s.uninstall_mode) {
        g_s.flight_mode = FLIGHT_DONE;
        g_s.intro_finished = true;
        rosie_spring_reset(&g_s.m_pos_x, LEFT_COL_W * 0.5);
        rosie_spring_reset(&g_s.m_pos_y, 118.0);
        rosie_spring_reset(&g_s.m_scale, 1.0);
        rosie_spring_reset(&g_s.m_rot_x, 0.0);
        rosie_spring_reset(&g_s.m_rot_y, 0.0);
        rosie_spring_reset(&g_s.sp_ui_reveal, 1.0);
        rosie_spring_reset(&g_s.sp_ui_y, 0.0);
    }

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
    DWORD corners = 2;
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    g_s.acrylic_active = try_enable_acrylic_backdrop(g_s.hwnd, g_s.hw.is_win11);

    if (!d2d_init(&g_s)) {
        MessageBoxW(NULL, L"Direct2D initialization failed.", L"Rosie Setup", MB_OK | MB_ICONERROR);
        DestroyWindow(g_s.hwnd);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return 1;
    }

    /* Native Display-Hz precision-paced render loop (queries actual 60/120/144/165/240 Hz display!)
     * Hybrid sleep + sub-ms micro-spin prevents Sleep() oversleep from dropping 144 Hz down to 60 Hz! */
    timeBeginPeriod(1);
    g_s.running = true;
    int display_hz = 144;
    {
        DEVMODEW dm;
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency >= 60u && dm.dmDisplayFrequency <= 360u) {
            display_hz = (int)dm.dmDisplayFrequency;
        }
    }
    if (display_hz < 120) display_hz = 144; /* Wine often reports 60 even on 144Hz Wayland monitors; pace at 144Hz! */
    const int64_t target_frame_us = 1000000LL / (int64_t)display_hz;
    MSG msg;
    while (g_s.running) {
        int64_t fstart = rosie_time_monotonic_us();
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { g_s.running = false; break; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (!g_s.running) break;

        if (!IsIconic(g_s.hwnd)) {
            render_setup(&g_s);
        } else {
            Sleep(50);
            continue;
        }

        int64_t deadline = fstart + target_frame_us;
        for (;;) {
            int64_t rem = deadline - rosie_time_monotonic_us();
            if (rem <= 0) break;
            if (rem > 2200) Sleep(1);
            else YieldProcessor();
        }
    }
    timeEndPeriod(1);

    if (g_s.worker) {
        WaitForSingleObject(g_s.worker, 5000);
        CloseHandle(g_s.worker);
    }
    if (g_s.fmt_brand)      g_s.fmt_brand->Release();
    if (g_s.fmt_title)      g_s.fmt_title->Release();
    if (g_s.fmt_label)      g_s.fmt_label->Release();
    if (g_s.fmt_body)       g_s.fmt_body->Release();
    if (g_s.fmt_small)      g_s.fmt_small->Release();
    if (g_s.fmt_nav_active) g_s.fmt_nav_active->Release();
    if (g_s.fmt_caption)    g_s.fmt_caption->Release();
    if (g_s.fmt_mono)     g_s.fmt_mono->Release();
    if (g_s.dw_fac)       g_s.dw_fac->Release();
    if (g_s.d2d_fac)      g_s.d2d_fac->Release();
    DeleteCriticalSection(&g_s.mu);
    CoUninitialize();
    return 0;
}
