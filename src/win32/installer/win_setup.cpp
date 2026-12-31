/* Rosie for Windows — Native C++17 Direct2D/DirectWrite Setup & Manager (`RosieSetup.exe`).
 *
 * Designed strictly to Rosie's Obsidian Silk design language:
 *  - Heroic floating monolithic Wild-Rose mascot (exact Catmull-Rom cubic Bezier port of
 *    `mascot_render.c`, ZERO circle/card/box behind it, live spring-physics reactions)
 *  - Per-Monitor V2 DPI + pixel-snapped layout + refined Light/Regular DirectWrite typography
 *    (Segoe UI Variable Text -> Segoe UI -> Inter -> Noto Sans) with ClearType antialiasing
 *  - 60-144 Hz high-precision QPC animation loop with `RosieSpring` sliding segmented pills,
 *    tactile animated toggle switches, smooth page glide transitions & spring progress bar
 *  - Granular control (Preset, AI Model, Palette, Language, Folder browser, individual toggles)
 *  - Real recursive directory creation, `miniz` ZIP extraction, UAC-isolated admin pass,
 *    TLS 1.3 cert + Secret Key + Host Key + live Pairing QR
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <mmsystem.h>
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

static constexpr float WIN_DIP_W  = 780.0f;
static constexpr float WIN_DIP_H  = 520.0f;
static constexpr float LEFT_COL_W = 248.0f;
static constexpr UINT_PTR SETUP_TIMER = 1;

#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif

enum SetupPage {
    PAGE_WELCOME = 0,
    PAGE_COMPONENTS,
    PAGE_INSTALLING,
    PAGE_DONE,
    PAGE_UNINSTALL
};

enum HitId {
    HIT_NONE = 0,
    HIT_MASCOT,
    HIT_CLOSE,
    HIT_MINIMIZE,
    HIT_NAV_SETUP,
    HIT_NAV_COMPONENTS,
    HIT_BROWSE,
    HIT_PRESET_0,
    HIT_PRESET_1,
    HIT_PRESET_2,
    HIT_MODEL_0,
    HIT_MODEL_1,
    HIT_MODEL_2,
    HIT_PAL_0,
    HIT_PAL_1,
    HIT_PAL_2,
    HIT_PAL_3,
    HIT_PAL_4,
    HIT_LANG_0,
    HIT_LANG_1,
    HIT_LANG_2,
    HIT_LANG_3,
    HIT_TOG_0, /* Wake Word */
    HIT_TOG_1, /* 2nd Monitor Driver */
    HIT_TOG_2, /* Gamepad Driver */
    HIT_TOG_3, /* PC Mic Bridge */
    HIT_TOG_4, /* Windows Firewall */
    HIT_TOG_5, /* Browser Bridge */
    HIT_TOG_6, /* Auto-Start */
    HIT_TOG_7, /* Host Server */
    HIT_NEXT_COMP,
    HIT_BACK,
    HIT_INSTALL,
    HIT_COPY_LINK,
    HIT_COPY_SECRET,
    HIT_COPY_HOSTKEY,
    HIT_LAUNCH,
    HIT_DO_UNINSTALL
};

struct PaletteChoice {
    const char *key;
    float r, g, b;
};

static constexpr PaletteChoice kPalettes[5] = {
    { "rose",     0.902f, 0.376f, 0.545f }, /* Wild Rose */
    { "ocean",    0.349f, 0.659f, 0.941f }, /* Ocean */
    { "sage",     0.365f, 0.784f, 0.616f }, /* Sage */
    { "amber",    0.941f, 0.624f, 0.278f }, /* Amber */
    { "obsidian", 0.855f, 0.875f, 0.918f }, /* Chalk */
};

static constexpr const char *kLangCodes[4]  = { "en", "tr", "de", "fr" };
static constexpr const char *kLangLabels[4] = { "EN", "TR", "DE", "FR" };

struct HitBox {
    D2D1_RECT_F rc;
    int         id;
};

struct SetupApp {
    HWND                    hwnd;
    float                   dpi_scale;
    ID2D1Factory           *d2d_fac;
    ID2D1HwndRenderTarget  *rt;
    ID2D1SolidColorBrush   *brush;
    ID2D1StrokeStyle       *round_stroke;
    IDWriteFactory         *dw_fac;
    wchar_t                 font_family[64];
    IDWriteTextFormat      *fmt_hero;
    IDWriteTextFormat      *fmt_section;
    IDWriteTextFormat      *fmt_body;
    IDWriteTextFormat      *fmt_medium;
    IDWriteTextFormat      *fmt_small;
    IDWriteTextFormat      *fmt_mono;

    SetupPage               page;
    RosieHostHardware       hw;
    RosieInstallPlan        plan;
    RosieMascotEngine       mascot;
    int                     palette_idx;
    int                     lang_idx;
    int                     hover_id;
    int                     press_id;
    float                   mouse_x_dip;
    float                   mouse_y_dip;
    HitBox                  hits[48];
    int                     hit_count;

    /* Smooth spring-physics UI animations (60-144 Hz real dt) */
    int64_t                 last_frame_us;
    RosieSpring             sp_preset;
    RosieSpring             sp_model;
    RosieSpring             sp_lang;
    RosieSpring             sp_page_alpha;
    RosieSpring             sp_page_y;
    RosieSpring             sp_progress;
    RosieSpring             sp_tog[8];
    RosieSpring             sp_accent_r;
    RosieSpring             sp_accent_g;
    RosieSpring             sp_accent_b;
    double                  mascot_pulse;
    bool                    mascot_wake_pulse;
    bool                    mascot_blink_pulse;

    /* Async install worker */
    CRITICAL_SECTION        mu;
    HANDLE                  worker;
    volatile LONG           progress_pct;
    char                    status_msg[256];
    char                    error_msg[256];
    bool                    install_ok;

    /* Live pairing state */
    RosieQr                 pair_qr;
    bool                    pair_qr_valid;
    char                    pair_uri[512];
    char                    pair_ip[64];
    char                    secret_key[128];
    char                    host_key[65];
    char                    toast_msg[128];
    ULONGLONG               toast_until_ms;

    bool                    manage_mode;
    bool                    uninstall_mode;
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

static float snap(const SetupApp *a, float dip) {
    float s = (a && a->dpi_scale > 0.5f) ? a->dpi_scale : 1.0f;
    return floorf(dip * s + 0.5f) / s;
}

static D2D1_RECT_F snap_rect(const SetupApp *a, float l, float t, float r, float b) {
    return D2D1::RectF(snap(a, l), snap(a, t), snap(a, r), snap(a, b));
}

static double clamp01(double v) {
    return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v);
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

/* ---------------- Hardware & Driver Detection ---------------- */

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
    rosie_strlcpy(hw->gpu_name, "Display Adapter", sizeof(hw->gpu_name));

    IDXGIFactory *fac = NULL;
    if (SUCCEEDED(CreateDXGIFactory(__uuidof(IDXGIFactory), (void **)&fac)) && fac) {
        IDXGIAdapter *ad = NULL;
        for (UINT i = 0; SUCCEEDED(fac->EnumAdapters(i, &ad)) && ad; i++) {
            DXGI_ADAPTER_DESC desc;
            memset(&desc, 0, sizeof(desc));
            if (SUCCEEDED(ad->GetDesc(&desc))) {
                uint32_t mb = (uint32_t)(desc.DedicatedVideoMemory / (1024ULL * 1024ULL));
                if (mb > hw->vram_mb || (hw->vram_mb == 0u && i == 0u)) {
                    hw->vram_mb = mb;
                    wide_to_utf8(desc.Description, hw->gpu_name, (int)sizeof(hw->gpu_name));
                }
            }
            ad->Release();
        }
        fac->Release();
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

/* ---------------- Clipboard, Folder Picker, Download, ZIP & Admin ---------------- */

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

static bool browse_install_dir(HWND owner, char *dir_io, size_t cap) {
    BROWSEINFOW bi;
    memset(&bi, 0, sizeof(bi));
    bi.hwndOwner = owner;
    bi.lpszTitle = L"Choose Rosie install folder";
    bi.ulFlags   = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_USENEWUI;

    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return false;
    wchar_t wpath[MAX_PATH] = L"";
    bool ok = false;
    if (SHGetPathFromIDListW(pidl, wpath)) {
        char chosen[260] = "";
        if (wide_to_utf8(wpath, chosen, (int)sizeof(chosen)) > 1) {
            size_t len = strlen(chosen);
            while (len > 3u && (chosen[len - 1] == '\\' || chosen[len - 1] == '/')) {
                chosen[--len] = '\0';
            }
            char candidate[260];
            if (!rosie_str_ends_with_ci(chosen, "\\Rosie") && !rosie_str_ends_with_ci(chosen, "/Rosie")) {
                snprintf(candidate, sizeof(candidate), "%s\\Rosie", chosen);
            } else {
                rosie_strlcpy(candidate, chosen, sizeof(candidate));
            }
            if (rosie_inst_validate_dir(candidate)) {
                rosie_strlcpy(dir_io, candidate, cap);
                ok = true;
            }
        }
    }
    CoTaskMemFree(pidl);
    return ok;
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
        for (char *p = full; *p; p++) {
            if (*p == '/') *p = '\\';
        }
        if (mz_zip_reader_is_file_a_directory(&za, i)) {
            (void)rosie_fs_mkdir_p(full);
            continue;
        }
        char *parent = rosie_fs_dirname(full);
        if (parent) {
            (void)rosie_fs_mkdir_p(parent);
            free(parent);
        }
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
            if (find_file_with_ext_recursive(child, ext, out, cap, depth + 1)) {
                found = true;
                break;
            }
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
    a->page = next;
    rosie_spring_reset(&a->sp_page_alpha, 0.0);
    rosie_spring_reset(&a->sp_page_y, 14.0);
    a->mascot_pulse = 1.0;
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
        char toml[2048];
        size_t tlen = rosie_inst_generate_config_toml(p, toml, sizeof(toml));
        if (tlen > 0u) (void)rosie_fs_write_atomic(cfg_path, toml, tlen);
    } else {
        (void)rosie_config_write_key(cfg_path, "server", "enabled",
                                     p->enable_server_on_boot ? "true" : "false");
        char qpal[40];
        snprintf(qpal, sizeof(qpal), "\"%s\"", p->palette);
        (void)rosie_config_write_key(cfg_path, "hud", "palette", qpal);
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

/* ---------------- Direct2D + DirectWrite Typography & Engine ---------------- */

static void pick_best_font_family(IDWriteFactory *dw, wchar_t out[64]) {
    /* Prefer crisp modern sans faces that have true Light/Regular weights;
     * avoid Wine's default Segoe UI -> bold Tahoma fallback when Inter/Noto exist. */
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
                                   DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align) {
    IDWriteTextFormat *f = NULL;
    if (SUCCEEDED(dw->CreateTextFormat(family, NULL, w, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, sz, L"en-us", &f)) && f) {
        f->SetTextAlignment(align);
        f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        f->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING tr = { DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
        IDWriteInlineObject *el = NULL;
        if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(f, &el)) && el) {
            f->SetTrimming(&tr, el);
            el->Release();
        }
    }
    return f;
}

static void d2d_discard_target(SetupApp *a) {
    if (a->brush) { a->brush->Release(); a->brush = NULL; }
    if (a->rt)    { a->rt->Release();    a->rt    = NULL; }
}

static bool d2d_ensure_target(SetupApp *a) {
    if (a->rt) return true;
    if (!a->d2d_fac || !a->hwnd) return false;
    RECT rc;
    GetClientRect(a->hwnd, &rc);
    D2D1_SIZE_U sz = D2D1::SizeU((UINT32)(rc.right - rc.left), (UINT32)(rc.bottom - rc.top));
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties(
        D2D1_RENDER_TARGET_TYPE_DEFAULT,
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE),
        96.0f * a->dpi_scale,
        96.0f * a->dpi_scale
    );
    HRESULT hr = a->d2d_fac->CreateHwndRenderTarget(
        rtp,
        D2D1::HwndRenderTargetProperties(a->hwnd, sz, D2D1_PRESENT_OPTIONS_IMMEDIATELY),
        &a->rt
    );
    if (FAILED(hr) || !a->rt) return false;
    a->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    /* ClearType subpixel antialiasing for razor-sharp light/regular fonts on all LCD/OLED panels */
    a->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
    hr = a->rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &a->brush);
    if (FAILED(hr)) { d2d_discard_target(a); return false; }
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
    /* Refined Light & Regular weights ONLY — never Medium/SemiBold/Bold, which snap
     * to heavy synthetic bold when a system font lacks an intermediate 500 face. */
    a->fmt_hero    = make_fmt(a->dw_fac, a->font_family, 22.0f, DWRITE_FONT_WEIGHT_LIGHT,   DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_section = make_fmt(a->dw_fac, a->font_family, 10.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_body    = make_fmt(a->dw_fac, a->font_family, 13.0f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_medium  = make_fmt(a->dw_fac, a->font_family, 13.0f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_small   = make_fmt(a->dw_fac, a->font_family, 11.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_mono    = make_fmt(a->dw_fac, L"Consolas",    11.5f, DWRITE_FONT_WEIGHT_REGULAR, DWRITE_TEXT_ALIGNMENT_LEADING);
    return a->fmt_hero && a->fmt_section && a->fmt_body && a->fmt_medium && a->fmt_small && a->fmt_mono;
}

/* ---------------- Exact Architectural Wild-Rose Mascot (1:1 `mascot_render.c` Bezier port) ---------------- */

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
        minp.blink_pulse = a->mascot_blink_pulse;
        a->mascot_wake_pulse  = false;
        a->mascot_blink_pulse = false;
    }

    RosieMascotPose pose;
    rosie_mascot_step(&a->mascot, &minp, dt, &pose);

    /* Direct continuous color blend honoring the selected palette (ZERO white flash, ZERO circle behind it!) */
    const double ar = a->sp_accent_r.value;
    const double ag = a->sp_accent_g.value;
    const double ab = a->sp_accent_b.value;
    const double pal[ROSIE_MPAL_COUNT][3] = {
        { ar,    ag,    ab    }, /* ROSE / Theme */
        { 0.94,  0.72,  0.28  }, /* GOLD */
        { 0.95,  0.96,  0.98  }, /* CHALK */
        { 0.36,  0.78,  0.62  }, /* SAGE */
        { 0.95,  0.56,  0.26  }, /* AMBER */
    };
    double base_r = 0.0, base_g = 0.0, base_b = 0.0;
    for (int c = 0; c < ROSIE_MPAL_COUNT; c++) {
        base_r += pose.color_w[c] * pal[c][0];
        base_g += pose.color_w[c] * pal[c][1];
        base_b += pose.color_w[c] * pal[c][2];
    }

    /* Subtle calm parallax toward pointer so the mascot feels genuinely alive */
    float px_off = (float)clamp01((a->mouse_x_dip / WIN_DIP_W)) * 6.0f - 3.0f;
    float py_off = (float)clamp01((a->mouse_y_dip / WIN_DIP_H)) * 6.0f - 3.0f;
    float mcx = cx + px_off;
    float mcy = cy + py_off;

    for (int i = 0; i < ROSIE_ROSE_PETALS; i++) {
        const RosieRosePetal *pt = &pose.petals[i];
        if (pt->alpha <= 0.01) continue;

        double gm   = clamp01(pt->glyph_mode);
        double lift = 0.19 * pt->emphasis * (1.0 - gm);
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
                a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x0, y0), br, br), a->brush);
            } else {
                a->rt->DrawLine(D2D1::Point2F(x0, y0), D2D1::Point2F(x1, y1),
                                a->brush, br * 2.0f, a->round_stroke);
            }
        } else {
            /* Smooth Catmull-Rom closed cubic Bezier loop — exact mathematical match to Cairo! */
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
                    int kp = (k + ROSIE_PETAL_PTS - 1) % ROSIE_PETAL_PTS;
                    int kn = (k + 1) % ROSIE_PETAL_PTS;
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
                a->rt->FillGeometry(geo, a->brush);
            }
            geo->Release();
        }
    }
}

/* ---------------- Clean Obsidian Silk Primitive Widgets ---------------- */

static void add_hit(SetupApp *a, D2D1_RECT_F rc, int id) {
    if (a->hit_count < 48) {
        a->hits[a->hit_count].rc = rc;
        a->hits[a->hit_count].id = id;
        a->hit_count++;
    }
}

static D2D1_COLOR_F hex_col(uint32_t hex, float alpha = 1.0f) {
    return D2D1::ColorF(
        ((hex >> 16) & 0xFFu) / 255.0f,
        ((hex >> 8)  & 0xFFu) / 255.0f,
        (hex         & 0xFFu) / 255.0f,
        alpha
    );
}

static D2D1_COLOR_F accent_col(const SetupApp *a, float alpha = 1.0f, float lift = 0.0f) {
    float r = (float)clamp01(a->sp_accent_r.value + (1.0 - a->sp_accent_r.value) * lift);
    float g = (float)clamp01(a->sp_accent_g.value + (1.0 - a->sp_accent_g.value) * lift);
    float b = (float)clamp01(a->sp_accent_b.value + (1.0 - a->sp_accent_b.value) * lift);
    return D2D1::ColorF(r, g, b, alpha);
}

static void fill_rrect(SetupApp *a, D2D1_RECT_F rc, float rad, D2D1_COLOR_F col) {
    a->brush->SetColor(col);
    a->rt->FillRoundedRectangle(D2D1::RoundedRect(rc, rad, rad), a->brush);
}

static void draw_text(SetupApp *a, const char *txt, D2D1_RECT_F rc, IDWriteTextFormat *fmt,
                      D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!txt || !*txt || !fmt) return;
    wchar_t wbuf[512];
    int n = utf8_to_wide(txt, wbuf, 512);
    if (n <= 1) return;
    fmt->SetTextAlignment(align);
    a->brush->SetColor(col);
    a->rt->DrawText(wbuf, (UINT32)(n - 1), fmt, rc, a->brush);
}

static void draw_button(SetupApp *a, D2D1_RECT_F rc, const char *label, int id, bool primary, float alpha) {
    add_hit(a, rc, id);
    bool hov = (a->hover_id == id);
    bool prs = (a->press_id == id);
    D2D1_RECT_F draw_rc = prs ? D2D1::RectF(rc.left + 1.0f, rc.top + 1.0f, rc.right - 1.0f, rc.bottom - 1.0f) : rc;
    D2D1_COLOR_F bg = primary
        ? accent_col(a, alpha, hov ? 0.12f : 0.0f)
        : (hov ? hex_col(0x1E2230, alpha) : hex_col(0x151822, alpha));
    D2D1_COLOR_F fg = primary ? hex_col(0x0B0C10, alpha) : hex_col(0xEAEDF5, alpha);
    float r = (draw_rc.bottom - draw_rc.top) * 0.5f;
    fill_rrect(a, draw_rc, r, bg);
    draw_text(a, label, draw_rc, a->fmt_medium, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void draw_segmented_pill(SetupApp *a, float x, float y, float w, float h,
                                const char *const *labels, int count, int selected,
                                float spring_pos, int base_hit_id, float alpha) {
    D2D1_RECT_F track = snap_rect(a, x, y, x + w, y + h);
    fill_rrect(a, track, h * 0.5f, hex_col(0x131620, alpha));

    float pad = 3.0f;
    float iw  = (w - pad * 2.0f) / (float)count;
    float sx  = x + pad + iw * spring_pos;
    D2D1_RECT_F thumb = snap_rect(a, sx, y + pad, sx + iw, y + h - pad);
    fill_rrect(a, thumb, (h - pad * 2.0f) * 0.5f, accent_col(a, alpha));

    for (int i = 0; i < count; i++) {
        D2D1_RECT_F cell = snap_rect(a, x + pad + iw * i, y + pad, x + pad + iw * (i + 1), y + h - pad);
        add_hit(a, cell, base_hit_id + i);
        bool sel = (i == selected);
        bool hov = (a->hover_id == base_hit_id + i);
        if (!sel && hov) {
            fill_rrect(a, cell, (h - pad * 2.0f) * 0.5f, hex_col(0x1E2332, alpha * 0.7f));
        }
        draw_text(a, labels[i], cell, sel ? a->fmt_medium : a->fmt_body,
                  sel ? hex_col(0x0B0C10, alpha) : hex_col(0xC6CCD9, alpha),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

static void draw_switch_row(SetupApp *a, float x, float y, float w, const char *label,
                            double anim_t, bool installed, int id, bool divider, float alpha) {
    D2D1_RECT_F row = snap_rect(a, x, y, x + w, y + 38.0f);
    add_hit(a, row, id);
    if (a->hover_id == id) {
        fill_rrect(a, row, 10.0f, hex_col(0x191D2A, alpha));
    }

    draw_text(a, label, snap_rect(a, x + 14.0f, y, x + w - 96.0f, y + 38.0f),
              a->fmt_body, hex_col(0xEAEDF5, alpha));

    if (installed) {
        /* Subtle Sage dot + quiet Installed label */
        a->brush->SetColor(hex_col(0x5DD496, alpha));
        a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x + w - 78.0f, y + 19.0f), 3.0f, 3.0f), a->brush);
        draw_text(a, "Installed", snap_rect(a, x + w - 70.0f, y, x + w - 12.0f, y + 38.0f),
                  a->fmt_small, hex_col(0x7DE2AC, alpha), DWRITE_TEXT_ALIGNMENT_TRAILING);
    } else {
        /* Real tactile Rosie pill toggle switch with spring-gliding thumb */
        float sw = 38.0f, sh = 22.0f;
        float sx = snap(a, x + w - sw - 12.0f);
        float sy = snap(a, y + (38.0f - sh) * 0.5f);
        float t  = (float)clamp01(anim_t);
        float tr = (float)(0x22 / 255.0 + (a->sp_accent_r.value - 0x22 / 255.0) * t);
        float tg = (float)(0x27 / 255.0 + (a->sp_accent_g.value - 0x27 / 255.0) * t);
        float tb = (float)(0x36 / 255.0 + (a->sp_accent_b.value - 0x36 / 255.0) * t);
        fill_rrect(a, D2D1::RectF(sx, sy, sx + sw, sy + sh), sh * 0.5f, D2D1::ColorF(tr, tg, tb, alpha));

        float kr = 8.0f;
        float kx = sx + 3.0f + kr + (sw - 6.0f - kr * 2.0f) * t;
        float ky = sy + sh * 0.5f;
        a->brush->SetColor(D2D1::ColorF(0.96f, 0.97f, 0.99f, alpha));
        a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(kx, ky), kr, kr), a->brush);
    }

    if (divider) {
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float dy  = snap(a, y + 38.0f);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.045f * alpha));
        a->rt->FillRectangle(D2D1::RectF(snap(a, x + 14.0f), dy, snap(a, x + w - 14.0f), dy + px1), a->brush);
    }
}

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
    a->mascot_pulse = 0.7;
}

static int model_to_idx(RosieInstallModelChoice m) {
    if (m == ROSIE_INST_MODEL_E4B) return 0;
    if (m == ROSIE_INST_MODEL_E2B) return 1;
    return 2;
}

static void step_springs(SetupApp *a, double dt) {
    (void)rosie_spring_step(&a->sp_preset,     (double)a->plan.preset,              dt);
    (void)rosie_spring_step(&a->sp_model,      (double)model_to_idx(a->plan.model), dt);
    (void)rosie_spring_step(&a->sp_lang,       (double)a->lang_idx,                 dt);
    (void)rosie_spring_step(&a->sp_page_alpha, 1.0,                                 dt);
    (void)rosie_spring_step(&a->sp_page_y,     0.0,                                 dt);

    int pct = (int)InterlockedCompareExchange(&a->progress_pct, 0, 0);
    (void)rosie_spring_step(&a->sp_progress, (double)pct, dt);

    for (int i = 0; i < 8; i++) {
        (void)rosie_spring_step(&a->sp_tog[i], get_toggle_state(a, i) ? 1.0 : 0.0, dt);
    }
    const PaletteChoice &pc = kPalettes[a->palette_idx];
    (void)rosie_spring_step(&a->sp_accent_r, pc.r, dt);
    (void)rosie_spring_step(&a->sp_accent_g, pc.g, dt);
    (void)rosie_spring_step(&a->sp_accent_b, pc.b, dt);

    a->mascot_pulse *= exp(-dt * 4.5);
    if (a->mascot_pulse < 0.005) a->mascot_pulse = 0.0;
}

static void render_setup(SetupApp *a) {
    if (!d2d_ensure_target(a)) return;

    int64_t now_us = rosie_time_monotonic_us();
    double dt = (a->last_frame_us > 0) ? ((double)(now_us - a->last_frame_us) / 1000000.0) : 0.016;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.050) dt = 0.050;
    a->last_frame_us = now_us;

    step_springs(a, dt);

    a->hit_count = 0;
    a->rt->BeginDraw();

    /* Deep pure Obsidian canvas — ZERO circle, card, halo, or box behind the mascot */
    a->rt->Clear(hex_col(0x0A0C12));

    /* Crisp 1-physical-pixel vertical separator */
    {
        float px1 = 1.0f / (a->dpi_scale > 0.5f ? a->dpi_scale : 1.0f);
        float vx  = snap(a, LEFT_COL_W);
        a->brush->SetColor(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.055f));
        a->rt->FillRectangle(D2D1::RectF(vx, 28.0f, vx + px1, WIN_DIP_H - 28.0f), a->brush);
    }

    /* ---------------- LEFT STAGE: Floating Heroic Wild-Rose Mascot + Quiet Nav ---------------- */
    add_hit(a, snap_rect(a, LEFT_COL_W * 0.5f - 54.0f, 96.0f, LEFT_COL_W * 0.5f + 54.0f, 206.0f), HIT_MASCOT);
    draw_mascot_hero(a, LEFT_COL_W * 0.5f, 152.0f, 48.0f, dt);

    draw_text(a, "Rosie", snap_rect(a, 24.0f, 224.0f, LEFT_COL_W - 24.0f, 256.0f),
              a->fmt_hero, hex_col(0xF2F4FA), DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(a, "v2.24", snap_rect(a, 24.0f, 256.0f, LEFT_COL_W - 24.0f, 276.0f),
              a->fmt_small, hex_col(0x6D758A), DWRITE_TEXT_ALIGNMENT_CENTER);

    if (a->page == PAGE_WELCOME || a->page == PAGE_COMPONENTS) {
        const char *steps[2] = { "Setup", "Components" };
        const int   shits[2] = { HIT_NAV_SETUP, HIT_NAV_COMPONENTS };
        const SetupPage spgs[2] = { PAGE_WELCOME, PAGE_COMPONENTS };
        for (int i = 0; i < 2; i++) {
            float sy = 312.0f + i * 38.0f;
            D2D1_RECT_F srect = snap_rect(a, 32.0f, sy, LEFT_COL_W - 32.0f, sy + 32.0f);
            add_hit(a, srect, shits[i]);
            bool act = (a->page == spgs[i]);
            bool hov = (a->hover_id == shits[i]);
            if (act) fill_rrect(a, srect, 10.0f, hex_col(0x161A26));
            else if (hov) fill_rrect(a, srect, 10.0f, hex_col(0x11141E));
            a->brush->SetColor(act ? accent_col(a) : hex_col(0x464E63));
            a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(48.0f, sy + 16.0f), act ? 3.5f : 2.5f, act ? 3.5f : 2.5f), a->brush);
            draw_text(a, steps[i], snap_rect(a, 62.0f, sy, LEFT_COL_W - 40.0f, sy + 32.0f),
                      act ? a->fmt_medium : a->fmt_body,
                      act ? hex_col(0xEFF1F8) : hex_col(0x7E879C));
        }
    }

    /* Quiet hardware + size footer on left stage */
    char foot_gpu[96], foot_sz[64];
    snprintf(foot_gpu, sizeof(foot_gpu), "%s", a->hw.gpu_name);
    uint64_t mb = rosie_inst_plan_estimate_mb(&a->plan, &a->hw);
    if (mb >= 1024ULL) snprintf(foot_sz, sizeof(foot_sz), "~%.1f GB · %u MB VRAM", (double)mb / 1024.0, (unsigned)a->hw.vram_mb);
    else               snprintf(foot_sz, sizeof(foot_sz), "~%llu MB · %u MB VRAM", (unsigned long long)mb, (unsigned)a->hw.vram_mb);
    draw_text(a, foot_gpu, snap_rect(a, 24.0f, WIN_DIP_H - 58.0f, LEFT_COL_W - 24.0f, WIN_DIP_H - 40.0f),
              a->fmt_small, hex_col(0x7E879C), DWRITE_TEXT_ALIGNMENT_CENTER);
    draw_text(a, foot_sz, snap_rect(a, 24.0f, WIN_DIP_H - 38.0f, LEFT_COL_W - 24.0f, WIN_DIP_H - 20.0f),
              a->fmt_small, hex_col(0x5B6378), DWRITE_TEXT_ALIGNMENT_CENTER);

    /* ---------------- TOP-RIGHT WINDOW CONTROLS (Minimize / Close) ---------------- */
    {
        D2D1_RECT_F min_rc = snap_rect(a, WIN_DIP_W - 76.0f, 18.0f, WIN_DIP_W - 48.0f, 46.0f);
        D2D1_RECT_F cls_rc = snap_rect(a, WIN_DIP_W - 42.0f, 18.0f, WIN_DIP_W - 14.0f, 46.0f);
        add_hit(a, min_rc, HIT_MINIMIZE);
        add_hit(a, cls_rc, HIT_CLOSE);
        if (a->hover_id == HIT_MINIMIZE) fill_rrect(a, min_rc, 14.0f, hex_col(0x1B1F2D));
        if (a->hover_id == HIT_CLOSE)    fill_rrect(a, cls_rc, 14.0f, hex_col(0x3A1E28));
        draw_text(a, "–", min_rc, a->fmt_body, hex_col(0x8D95AA), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_text(a, "×", cls_rc, a->fmt_body, a->hover_id == HIT_CLOSE ? hex_col(0xF5909C) : hex_col(0x8D95AA),
                  DWRITE_TEXT_ALIGNMENT_CENTER);
    }

    /* ---------------- RIGHT WORKSPACE (Animated Page Transition) ---------------- */
    const float rx = LEFT_COL_W + 36.0f;
    const float rw = WIN_DIP_W - rx - 36.0f;
    const float pa = (float)clamp01(a->sp_page_alpha.value);
    const float py = (float)a->sp_page_y.value;

    if (a->page == PAGE_WELCOME) {
        float y = 52.0f + py;

        /* Preset */
        draw_text(a, "PRESET", snap_rect(a, rx, y, rx + rw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        y += 24.0f;
        const char *plabels[3] = { "Full", "Stream Host", "Custom" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, plabels, 3, (int)a->plan.preset,
                            (float)a->sp_preset.value, HIT_PRESET_0, pa);
        y += 56.0f;

        /* Local AI Model */
        draw_text(a, "LOCAL AI MODEL", snap_rect(a, rx, y, rx + rw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        y += 24.0f;
        const char *mlabels[3] = { "Gemma 4 E4B", "Gemma 4 E2B", "None" };
        draw_segmented_pill(a, rx, y, rw, 36.0f, mlabels, 3, model_to_idx(a->plan.model),
                            (float)a->sp_model.value, HIT_MODEL_0, pa);
        y += 56.0f;

        /* Theme Palette & Language side-by-side */
        draw_text(a, "THEME", snap_rect(a, rx, y, rx + 210.0f, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        draw_text(a, "LANGUAGE", snap_rect(a, rx + 224.0f, y, rx + rw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        y += 24.0f;

        /* Quiet circular theme swatches */
        for (int i = 0; i < 5; i++) {
            float sx = rx + 16.0f + i * 38.0f;
            float sy = y + 18.0f;
            D2D1_RECT_F hrc = snap_rect(a, sx - 15.0f, sy - 15.0f, sx + 15.0f, sy + 15.0f);
            add_hit(a, hrc, HIT_PAL_0 + i);
            bool sel = (a->palette_idx == i);
            if (sel) {
                a->brush->SetColor(D2D1::ColorF(kPalettes[i].r, kPalettes[i].g, kPalettes[i].b, 0.28f * pa));
                a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), 14.0f, 14.0f), a->brush);
            }
            a->brush->SetColor(D2D1::ColorF(kPalettes[i].r, kPalettes[i].g, kPalettes[i].b, pa));
            float dr = sel ? 9.5f : (a->hover_id == HIT_PAL_0 + i ? 9.0f : 7.5f);
            a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(sx, sy), dr, dr), a->brush);
        }

        draw_segmented_pill(a, rx + 224.0f, y, rw - 224.0f, 36.0f, kLangLabels, 4, a->lang_idx,
                            (float)a->sp_lang.value, HIT_LANG_0, pa);
        y += 58.0f;

        /* Install Folder + Native Browse */
        draw_text(a, "INSTALL FOLDER", snap_rect(a, rx, y, rx + rw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        y += 24.0f;
        D2D1_RECT_F fbox = snap_rect(a, rx, y, rx + rw - 92.0f, y + 36.0f);
        fill_rrect(a, fbox, 10.0f, hex_col(0x131620, pa));
        draw_text(a, a->plan.install_dir, snap_rect(a, fbox.left + 12.0f, fbox.top, fbox.right - 10.0f, fbox.bottom),
                  a->fmt_mono, hex_col(0xD4D9E6, pa));
        draw_button(a, snap_rect(a, rx + rw - 82.0f, y, rx + rw, y + 36.0f), "Browse", HIT_BROWSE, false, pa);

        /* Footer */
        draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 128.0f, WIN_DIP_H - 28.0f),
                    "Components", HIT_NEXT_COMP, false, pa);
        draw_button(a, snap_rect(a, rx + rw - 134.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    a->hw.has_existing_install ? "Update" : "Install", HIT_INSTALL, true, pa);
    } else if (a->page == PAGE_COMPONENTS) {
        float y = 48.0f + py;
        draw_text(a, "COMPONENTS", snap_rect(a, rx, y, rx + rw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
        y += 24.0f;

        /* Single clean grouped Obsidian Silk container (zero outlines, subtle internal hairlines) */
        D2D1_RECT_F grp = snap_rect(a, rx, y, rx + rw, y + 38.0f * 8.0f);
        fill_rrect(a, grp, 14.0f, hex_col(0x12151F, pa));

        const char *labels[8] = {
            "Wake Word",
            "2nd Monitor Driver",
            "Gamepad Driver",
            "PC Mic Bridge",
            "Windows Firewall",
            "Browser Bridge",
            "Start with Windows",
            "Host Server",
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
            draw_switch_row(a, rx, y + i * 38.0f, rw, labels[i],
                            a->sp_tog[i].value, installed[i], HIT_TOG_0 + i, i < 7, pa);
        }

        draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 96.0f, WIN_DIP_H - 28.0f),
                    "Back", HIT_BACK, false, pa);
        draw_button(a, snap_rect(a, rx + rw - 134.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    "Install", HIT_INSTALL, true, pa);
    } else if (a->page == PAGE_INSTALLING) {
        char st[256];
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(st, a->status_msg, sizeof(st));
        LeaveCriticalSection(&a->mu);

        float pct_smooth = (float)clamp01(a->sp_progress.value / 100.0);
        float cy = 220.0f + py;

        draw_text(a, st, snap_rect(a, rx, cy, rx + rw, cy + 28.0f),
                  a->fmt_medium, hex_col(0xEEF0F6, pa));

        D2D1_RECT_F tr = snap_rect(a, rx, cy + 38.0f, rx + rw, cy + 44.0f);
        fill_rrect(a, tr, 3.0f, hex_col(0x181C28, pa));
        float fw = (tr.right - tr.left) * pct_smooth;
        if (fw > 4.0f) {
            fill_rrect(a, D2D1::RectF(tr.left, tr.top, tr.left + fw, tr.bottom), 3.0f, accent_col(a, pa));
        }

        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%d%%", (int)lrint(pct_smooth * 100.0f));
        draw_text(a, pbuf, snap_rect(a, rx, cy + 54.0f, rx + rw, cy + 74.0f),
                  a->fmt_small, hex_col(0x7E879C, pa));
    } else if (a->page == PAGE_DONE) {
        float y = 56.0f + py;
        draw_text(a, a->install_ok ? "Ready to pair" : a->error_msg,
                  snap_rect(a, rx, y, rx + rw, y + 32.0f),
                  a->fmt_hero, a->install_ok ? hex_col(0xEEF0F6, pa) : hex_col(0xF58080, pa));
        y += 50.0f;

        if (a->install_ok) {
            if (a->pair_qr_valid && a->pair_qr.size > 0) {
                float qsz = 180.0f;
                D2D1_RECT_F qcard = snap_rect(a, rx, y, rx + qsz, y + qsz);
                fill_rrect(a, qcard, 14.0f, hex_col(0xF8FAFD, pa));
                float qz = 12.0f;
                float cell = (qsz - qz * 2.0f) / (float)a->pair_qr.size;
                a->brush->SetColor(hex_col(0x0B0D12, pa));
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

            float kx = rx + 202.0f;
            float kw = rw - 202.0f;
            char i1[128], i2[128], i3[128];
            snprintf(i1, sizeof(i1), "%s:7878", a->pair_ip[0] ? a->pair_ip : "127.0.0.1");
            snprintf(i2, sizeof(i2), "%.16s…", a->secret_key[0] ? a->secret_key : "—");
            snprintf(i3, sizeof(i3), "%.16s…", a->host_key[0]   ? a->host_key   : "—");

            draw_text(a, "HOST",       snap_rect(a, kx, y + 2.0f,   kx + kw, y + 18.0f), a->fmt_section, hex_col(0x6D758A, pa));
            draw_text(a, i1,           snap_rect(a, kx, y + 20.0f,  kx + kw, y + 40.0f), a->fmt_mono,    hex_col(0xEAEDF5, pa));
            draw_text(a, "SECRET KEY", snap_rect(a, kx, y + 54.0f,  kx + kw, y + 70.0f), a->fmt_section, hex_col(0x6D758A, pa));
            draw_text(a, i2,           snap_rect(a, kx, y + 72.0f,  kx + kw, y + 92.0f), a->fmt_mono,    hex_col(0xB8C0D4, pa));
            draw_text(a, "HOST KEY",   snap_rect(a, kx, y + 106.0f, kx + kw, y + 122.0f), a->fmt_section, hex_col(0x6D758A, pa));
            draw_text(a, i3,           snap_rect(a, kx, y + 124.0f, kx + kw, y + 144.0f), a->fmt_mono,    hex_col(0xB8C0D4, pa));

            float by = y + 204.0f;
            float bw = (rw - 16.0f) / 3.0f;
            draw_button(a, snap_rect(a, rx,               by, rx + bw,           by + 34.0f), "Copy Link",       HIT_COPY_LINK,    false, pa);
            draw_button(a, snap_rect(a, rx + bw + 8.0f,   by, rx + bw * 2 + 8.0f, by + 34.0f), "Copy Secret Key", HIT_COPY_SECRET,  false, pa);
            draw_button(a, snap_rect(a, rx + (bw + 8.0f) * 2, by, rx + rw,       by + 34.0f), "Copy Host Key",   HIT_COPY_HOSTKEY, false, pa);
        }

        if (!a->install_ok) {
            draw_button(a, snap_rect(a, rx, WIN_DIP_H - 64.0f, rx + 96.0f, WIN_DIP_H - 28.0f),
                        "Back", HIT_BACK, false, pa);
        }
        draw_button(a, snap_rect(a, rx + rw - 148.0f, WIN_DIP_H - 64.0f, rx + rw, WIN_DIP_H - 28.0f),
                    a->install_ok ? "Launch Rosie" : "Close", a->install_ok ? HIT_LAUNCH : HIT_CLOSE, true, pa);
    } else if (a->page == PAGE_UNINSTALL) {
        float y = 175.0f + py;
        draw_text(a, "Remove Rosie from this PC?", snap_rect(a, rx, y, rx + rw, y + 32.0f),
                  a->fmt_hero, hex_col(0xEEF0F6, pa));
        draw_button(a, snap_rect(a, rx, y + 58.0f, rx + 128.0f, y + 94.0f), "Uninstall", HIT_DO_UNINSTALL, true, pa);
        draw_button(a, snap_rect(a, rx + 140.0f, y + 58.0f, rx + 244.0f, y + 94.0f), "Cancel", HIT_CLOSE, false, pa);
    }

    if (a->toast_msg[0] && GetTickCount64() < a->toast_until_ms) {
        draw_text(a, a->toast_msg, snap_rect(a, rx, WIN_DIP_H - 96.0f, rx + rw, WIN_DIP_H - 74.0f),
                  a->fmt_small, accent_col(a, 0.95f));
    }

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
    case WM_TIMER:
        render_setup(&g_s);
        return 0;
    case WM_APP + 1:
        transition_to_page(&g_s, PAGE_DONE);
        return 0;
    case WM_SIZE:
        if (g_s.rt) g_s.rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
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
        if (id >= HIT_PAL_0 && id <= HIT_PAL_4) {
            g_s.palette_idx = id - HIT_PAL_0;
            rosie_strlcpy(g_s.plan.palette, kPalettes[g_s.palette_idx].key, sizeof(g_s.plan.palette));
            g_s.mascot_pulse = 0.85;
            g_s.mascot_wake_pulse = true;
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
        case HIT_NAV_SETUP: transition_to_page(&g_s, PAGE_WELCOME); break;
        case HIT_NAV_COMPONENTS:
        case HIT_NEXT_COMP: transition_to_page(&g_s, PAGE_COMPONENTS); break;
        case HIT_BACK: transition_to_page(&g_s, PAGE_WELCOME); break;
        case HIT_BROWSE:
            if (browse_install_dir(hwnd, g_s.plan.install_dir, sizeof(g_s.plan.install_dir))) {
                show_toast(&g_s, "Install folder updated");
            }
            break;
        case HIT_PRESET_0:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_FULL, &g_s.hw);
            rosie_strlcpy(g_s.plan.palette, kPalettes[g_s.palette_idx].key, sizeof(g_s.plan.palette));
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            g_s.mascot_pulse = 0.9;
            break;
        case HIT_PRESET_1:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_STREAM_HOST, &g_s.hw);
            rosie_strlcpy(g_s.plan.palette, kPalettes[g_s.palette_idx].key, sizeof(g_s.plan.palette));
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            g_s.mascot_pulse = 0.9;
            break;
        case HIT_PRESET_2:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_CUSTOM, &g_s.hw);
            rosie_strlcpy(g_s.plan.palette, kPalettes[g_s.palette_idx].key, sizeof(g_s.plan.palette));
            rosie_strlcpy(g_s.plan.primary_lang, kLangCodes[g_s.lang_idx], sizeof(g_s.plan.primary_lang));
            transition_to_page(&g_s, PAGE_COMPONENTS);
            break;
        case HIT_MODEL_0: g_s.plan.model = ROSIE_INST_MODEL_E4B;  g_s.mascot_pulse = 0.6; break;
        case HIT_MODEL_1: g_s.plan.model = ROSIE_INST_MODEL_E2B;  g_s.mascot_pulse = 0.6; break;
        case HIT_MODEL_2: g_s.plan.model = ROSIE_INST_MODEL_NONE; g_s.mascot_pulse = 0.6; break;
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

    /* Initialize damped harmonic springs with tuned stiffness & damping */
    g_s.palette_idx = 0;
    g_s.lang_idx    = 0;
    rosie_spring_init(&g_s.sp_preset,     (double)g_s.plan.preset,              260.0, 28.0);
    rosie_spring_init(&g_s.sp_model,      (double)model_to_idx(g_s.plan.model), 260.0, 28.0);
    rosie_spring_init(&g_s.sp_lang,       0.0,                                  260.0, 28.0);
    rosie_spring_init(&g_s.sp_page_alpha, 0.0,                                  180.0, 24.0);
    rosie_spring_init(&g_s.sp_page_y,     12.0,                                 180.0, 24.0);
    rosie_spring_init(&g_s.sp_progress,   0.0,                                  120.0, 20.0);
    for (int i = 0; i < 8; i++) {
        rosie_spring_init(&g_s.sp_tog[i], get_toggle_state(&g_s, i) ? 1.0 : 0.0, 320.0, 30.0);
    }
    rosie_spring_init(&g_s.sp_accent_r, kPalettes[0].r, 140.0, 22.0);
    rosie_spring_init(&g_s.sp_accent_g, kPalettes[0].g, 140.0, 22.0);
    rosie_spring_init(&g_s.sp_accent_b, kPalettes[0].b, 140.0, 22.0);
    g_s.mouse_x_dip = LEFT_COL_W * 0.5f;
    g_s.mouse_y_dip = 152.0f;

    g_s.uninstall_mode = (cmd && strstr(cmd, "--uninstall") != NULL);
    g_s.manage_mode    = (cmd && strstr(cmd, "--manage") != NULL);
    g_s.page           = g_s.uninstall_mode ? PAGE_UNINSTALL : PAGE_WELCOME;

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

    /* 120 Hz / 8ms smooth animation heartbeat (1 ms resolution via timeBeginPeriod) */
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
    if (g_s.fmt_hero)     g_s.fmt_hero->Release();
    if (g_s.fmt_section)  g_s.fmt_section->Release();
    if (g_s.fmt_body)     g_s.fmt_body->Release();
    if (g_s.fmt_medium)   g_s.fmt_medium->Release();
    if (g_s.fmt_small)    g_s.fmt_small->Release();
    if (g_s.fmt_mono)     g_s.fmt_mono->Release();
    if (g_s.dw_fac)       g_s.dw_fac->Release();
    if (g_s.d2d_fac)      g_s.d2d_fac->Release();
    DeleteCriticalSection(&g_s.mu);
    CoUninitialize();
    return 0;
}
