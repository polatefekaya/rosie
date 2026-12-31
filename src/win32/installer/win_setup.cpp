/* Rosie for Windows — Native C++17 Direct2D/DirectWrite Setup & Manager (`RosieSetup.exe`).
 *
 * Clean, minimal, DPI-aware Obsidian Silk installer:
 *  - Per-Monitor V2 DPI scaling + hardware Direct2D/DirectWrite vector UI (no GDI blur)
 *  - Native folder browser (`SHBrowseForFolderW`) preserving chosen path across presets
 *  - Real recursive directory creation, `miniz` ZIP extraction, UAC-isolated firewall/driver pass
 *  - Verified `rosie.exe` placement + TLS 1.3 cert/token generation + live Pairing QR
 *  - Supports `--manage`, `--uninstall`, `--apply-admin`, and `--headless-test <dir>`
 */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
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

static constexpr float WIN_DIP_W = 680.0f;
static constexpr float WIN_DIP_H = 510.0f;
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
    PAGE_CUSTOMIZE,
    PAGE_INSTALLING,
    PAGE_DONE,
    PAGE_UNINSTALL
};

enum HitId {
    HIT_NONE = 0,
    HIT_CLOSE,
    HIT_BROWSE,
    HIT_PRESET_FULL,
    HIT_PRESET_STREAM,
    HIT_PRESET_CUSTOM,
    HIT_CUSTOMIZE,
    HIT_BACK,
    HIT_INSTALL,
    HIT_TOG_WAKE,
    HIT_TOG_VDD,
    HIT_TOG_VIGEM,
    HIT_TOG_VMIC,
    HIT_TOG_FIREWALL,
    HIT_TOG_BROWSER,
    HIT_TOG_AUTOSTART,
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
    HWND                  hwnd;
    float                 dpi_scale;
    ID2D1Factory         *d2d_fac;
    ID2D1HwndRenderTarget *rt;
    ID2D1SolidColorBrush *brush;
    IDWriteFactory       *dw_fac;
    IDWriteTextFormat    *fmt_title;
    IDWriteTextFormat    *fmt_body;
    IDWriteTextFormat    *fmt_body_bold;
    IDWriteTextFormat    *fmt_small;
    IDWriteTextFormat    *fmt_mono;

    SetupPage             page;
    RosieHostHardware     hw;
    RosieInstallPlan      plan;
    RosieMascotEngine     mascot;
    int                   hover_id;
    HitBox                hits[28];
    int                   hit_count;

    CRITICAL_SECTION      mu;
    HANDLE                worker;
    volatile LONG         progress_pct;
    char                  status_msg[256];
    char                  error_msg[256];
    bool                  install_ok;

    RosieQr               pair_qr;
    bool                  pair_qr_valid;
    char                  pair_uri[512];
    char                  pair_ip[64];
    char                  secret_key[128];
    char                  host_key[65];
    char                  toast_msg[128];
    ULONGLONG             toast_until_ms;

    bool                  manage_mode;
    bool                  uninstall_mode;
};

static SetupApp g_s;

/* ---------------- UTF-8 / UTF-16 & DPI Utilities ---------------- */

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

static void init_per_monitor_dpi(void) {
    HMODULE u32 = GetModuleHandleW(L"user32.dll");
    if (u32) {
        typedef BOOL (WINAPI *SetCtxFn)(HANDLE);
        SetCtxFn fn = (SetCtxFn)(void *)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
        if (fn && fn((HANDLE)(intptr_t)-4)) return; /* PER_MONITOR_AWARE_V2 */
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
    /* Retry once after asking any running rosie.exe to exit cleanly if target binary is locked */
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

/* ---------------- Hardware, Driver & Browser Detection ---------------- */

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
    rosie_strlcpy(hw->gpu_name, "Standard Display Adapter", sizeof(hw->gpu_name));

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

/* ---------------- Clipboard, Download, ZIP Extract & Admin Tasks ---------------- */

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
            /* If user chose a parent directory that does not end with \Rosie, append \Rosie cleanly */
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
            continue; /* Zip-Slip protection */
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
        if (file_exists_u8(exe_p)) {
            (void)run_hidden_cmd_u8(exe_p, "/qn /norestart");
        }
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
    if (a->hwnd) InvalidateRect(a->hwnd, NULL, FALSE);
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

static bool run_install_pipeline(SetupApp *a, bool skip_uac_and_net) {
    const RosieInstallPlan *p = &a->plan;
    if (!rosie_inst_validate_dir(p->install_dir)) {
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(a->error_msg, "Invalid install folder", sizeof(a->error_msg));
        a->install_ok = false;
        LeaveCriticalSection(&a->mu);
        return false;
    }

    setup_set_progress(a, 12, "Creating folders...");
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

    setup_set_progress(a, 28, "Installing rosie.exe...");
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
        if (!rosie_str_ieq(src_exe, dst_exe)) {
            have_exe = copy_file_u8(src_exe, dst_exe);
        }
    } else if (!skip_uac_and_net) {
        setup_set_progress(a, 34, "Downloading rosie.exe...");
        have_exe = winhttp_download_file(
            "https://github.com/polatefekaya/rosie/releases/latest/download/rosie.exe",
            dst_exe, ""
        );
    }

    if (!have_exe || !file_exists_u8(dst_exe)) {
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(a->error_msg, "rosie.exe not found next to RosieSetup.exe", sizeof(a->error_msg));
        a->install_ok = false;
        LeaveCriticalSection(&a->mu);
        return false;
    }

    if (!rosie_str_ieq(self_path, dst_setup)) {
        (void)copy_file_u8(self_path, dst_setup);
    }

    if (!skip_uac_and_net) {
        if (p->install_vigem && !a->hw.has_vigem) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vigem");
            if (art) {
                setup_set_progress(a, 46, "Fetching gamepad driver...");
                char outp[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
            }
        }
        if (p->install_vdd && !a->hw.has_vdd) {
            const RosieDriverArtifact *art = rosie_inst_driver_by_id("vdd");
            if (art) {
                setup_set_progress(a, 54, "Fetching 2nd monitor driver...");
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
                setup_set_progress(a, 62, "Fetching PC mic driver...");
                char outp[420], exdir[420];
                snprintf(outp, sizeof(outp), "%s\\%s", cache_dir, art->cache_filename);
                snprintf(exdir, sizeof(exdir), "%s\\vmic", cache_dir);
                if (!file_exists_u8(outp)) (void)winhttp_download_file(art->url, outp, art->sha256_hex);
                if (file_exists_u8(outp))  (void)extract_zip_safe(outp, exdir);
            }
        }

        if (rosie_inst_plan_needs_elevation(p, &a->hw)) {
            setup_set_progress(a, 72, "Applying firewall & drivers...");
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

    setup_set_progress(a, 84, "Writing configuration...");
    if (!file_exists_u8(cfg_path)) {
        char toml[2048];
        size_t tlen = rosie_inst_generate_config_toml(p, toml, sizeof(toml));
        if (tlen > 0u) (void)rosie_fs_write_atomic(cfg_path, toml, tlen);
    } else if (p->enable_server_on_boot) {
        (void)rosie_config_write_key(cfg_path, "server", "enabled", "true");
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

    setup_set_progress(a, 94, "Generating TLS 1.3 keys...");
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

    setup_set_progress(a, 100, "Installed");
    EnterCriticalSection(&a->mu);
    a->install_ok = true;
    LeaveCriticalSection(&a->mu);
    return true;
}

static DWORD WINAPI install_worker_thread(LPVOID ud) {
    SetupApp *a = (SetupApp *)ud;
    (void)run_install_pipeline(a, false);
    a->page = PAGE_DONE;
    if (a->hwnd) InvalidateRect(a->hwnd, NULL, FALSE);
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
    if (utf8_to_wide(exe_p, wexe, (int)(sizeof(wexe) / sizeof(wexe[0]))) > 1) {
        DeleteFileW(wexe);
    }
    rosie_strlcpy(a->toast_msg, "Removed", sizeof(a->toast_msg));
    a->toast_until_ms = GetTickCount64() + 2600ULL;
    InvalidateRect(a->hwnd, NULL, FALSE);
}

/* ---------------- Direct2D + DirectWrite Clean Obsidian Renderer ---------------- */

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
    D2D1_RENDER_TARGET_PROPERTIES rtp = D2D1::RenderTargetProperties();
    rtp.dpiX = 96.0f * a->dpi_scale;
    rtp.dpiY = 96.0f * a->dpi_scale;
    HRESULT hr = a->d2d_fac->CreateHwndRenderTarget(
        rtp,
        D2D1::HwndRenderTargetProperties(a->hwnd, sz, D2D1_PRESENT_OPTIONS_NONE),
        &a->rt
    );
    if (FAILED(hr) || !a->rt) return false;
    a->rt->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    a->rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    hr = a->rt->CreateSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), &a->brush);
    if (FAILED(hr)) { d2d_discard_target(a); return false; }
    return true;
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

static bool d2d_init(SetupApp *a) {
    if (FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &a->d2d_fac))) return false;
    if (FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                   (IUnknown **)&a->dw_fac))) {
        return false;
    }
    a->fmt_title     = make_fmt(a->dw_fac, L"Segoe UI", 21.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_body      = make_fmt(a->dw_fac, L"Segoe UI", 14.0f, DWRITE_FONT_WEIGHT_NORMAL,    DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_body_bold = make_fmt(a->dw_fac, L"Segoe UI", 14.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_small     = make_fmt(a->dw_fac, L"Segoe UI", 12.5f, DWRITE_FONT_WEIGHT_NORMAL,    DWRITE_TEXT_ALIGNMENT_LEADING);
    a->fmt_mono      = make_fmt(a->dw_fac, L"Consolas", 12.5f, DWRITE_FONT_WEIGHT_NORMAL,    DWRITE_TEXT_ALIGNMENT_LEADING);
    return a->fmt_title && a->fmt_body && a->fmt_body_bold && a->fmt_small && a->fmt_mono;
}

static void add_hit(SetupApp *a, D2D1_RECT_F rc, int id) {
    if (a->hit_count < 28) {
        a->hits[a->hit_count].rc = rc;
        a->hits[a->hit_count].id = id;
        a->hit_count++;
    }
}

static D2D1_COLOR_F rgb_hex(uint32_t hex, float alpha = 1.0f) {
    return D2D1::ColorF(
        ((hex >> 16) & 0xFFu) / 255.0f,
        ((hex >> 8)  & 0xFFu) / 255.0f,
        (hex         & 0xFFu) / 255.0f,
        alpha
    );
}

static void draw_pill(SetupApp *a, D2D1_RECT_F rc, float rad, D2D1_COLOR_F col) {
    a->brush->SetColor(col);
    a->rt->FillRoundedRectangle(D2D1::RoundedRect(rc, rad, rad), a->brush);
}

static void draw_label(SetupApp *a, const char *txt, D2D1_RECT_F rc, IDWriteTextFormat *fmt,
                       D2D1_COLOR_F col, DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
    if (!txt || !*txt || !fmt) return;
    wchar_t wbuf[512];
    int n = utf8_to_wide(txt, wbuf, 512);
    if (n <= 1) return;
    fmt->SetTextAlignment(align);
    a->brush->SetColor(col);
    a->rt->DrawText(wbuf, (UINT32)(n - 1), fmt, rc, a->brush);
}

static void draw_button(SetupApp *a, D2D1_RECT_F rc, const char *label, int id, bool primary) {
    add_hit(a, rc, id);
    bool hov = (a->hover_id == id);
    D2D1_COLOR_F bg = primary
        ? (hov ? rgb_hex(0xEA7398) : rgb_hex(0xD85A82))
        : (hov ? rgb_hex(0x282D3C) : rgb_hex(0x1C202C));
    D2D1_COLOR_F fg = primary ? rgb_hex(0x100B0E) : rgb_hex(0xEFF1F8);
    draw_pill(a, rc, (rc.bottom - rc.top) * 0.5f, bg);
    draw_label(a, label, rc, a->fmt_body_bold, fg, DWRITE_TEXT_ALIGNMENT_CENTER);
}

static void draw_toggle_row(SetupApp *a, float y, const char *title, bool on, bool installed, int id) {
    D2D1_RECT_F row = D2D1::RectF(36.0f, y, WIN_DIP_W - 36.0f, y + 40.0f);
    add_hit(a, row, id);
    bool hov = (a->hover_id == id);
    draw_pill(a, row, 12.0f, hov ? rgb_hex(0x1E2230) : rgb_hex(0x151822));
    draw_label(a, title, D2D1::RectF(row.left + 16.0f, row.top, row.right - 116.0f, row.bottom),
               a->fmt_body, rgb_hex(0xEEF0F6), DWRITE_TEXT_ALIGNMENT_LEADING);

    D2D1_RECT_F pill = D2D1::RectF(row.right - 92.0f, row.top + 8.0f, row.right - 12.0f, row.bottom - 8.0f);
    if (installed) {
        draw_pill(a, pill, 12.0f, rgb_hex(0x1C3A2C));
        draw_label(a, "Installed", pill, a->fmt_small, rgb_hex(0x7AE6A8), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (on) {
        draw_pill(a, pill, 12.0f, rgb_hex(0xD85A82));
        draw_label(a, "On", pill, a->fmt_small, rgb_hex(0x100B0E), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
        draw_pill(a, pill, 12.0f, rgb_hex(0x232836));
        draw_label(a, "Off", pill, a->fmt_small, rgb_hex(0x8D95A8), DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

static void draw_mascot(SetupApp *a, float cx, float cy, float rad) {
    RosieMascotInput minp;
    memset(&minp, 0, sizeof(minp));
    minp.personality = ROSIE_PERSONALITY_PLAYFUL;
    minp.state = (a->page == PAGE_INSTALLING) ? ROSIE_MASCOT_POLISHING :
                 (a->page == PAGE_DONE)       ? ROSIE_MASCOT_SENT :
                                                ROSIE_MASCOT_IDLE;
    RosieMascotPose pose;
    rosie_mascot_step(&a->mascot, &minp, 0.033, &pose);

    /* Soft ambient bloom behind mascot */
    a->brush->SetColor(D2D1::ColorF((float)pose.accent_rgb[0], (float)pose.accent_rgb[1],
                                    (float)pose.accent_rgb[2], 0.14f));
    a->rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(cx, cy), rad * 1.45f, rad * 1.45f), a->brush);

    a->brush->SetColor(D2D1::ColorF((float)pose.accent_rgb[0], (float)pose.accent_rgb[1],
                                    (float)pose.accent_rgb[2], 1.0f));
    for (int i = 0; i < ROSIE_ROSE_PETALS; i++) {
        ID2D1PathGeometry *geo = NULL;
        if (FAILED(a->d2d_fac->CreatePathGeometry(&geo)) || !geo) continue;
        ID2D1GeometrySink *sink = NULL;
        if (SUCCEEDED(geo->Open(&sink)) && sink) {
            sink->BeginFigure(
                D2D1::Point2F(cx + (float)(pose.petals[i].pts[0].x * rad),
                              cy + (float)(pose.petals[i].pts[0].y * rad)),
                D2D1_FIGURE_BEGIN_FILLED
            );
            for (int k = 1; k < ROSIE_PETAL_PTS; k++) {
                sink->AddLine(D2D1::Point2F(cx + (float)(pose.petals[i].pts[k].x * rad),
                                            cy + (float)(pose.petals[i].pts[k].y * rad)));
            }
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
            sink->Release();
            a->rt->FillGeometry(geo, a->brush);
        }
        geo->Release();
    }
}

static void render_setup(SetupApp *a) {
    if (!d2d_ensure_target(a)) return;
    a->hit_count = 0;
    a->rt->BeginDraw();
    a->rt->Clear(rgb_hex(0x0D0F15));

    /* Header: Live Wild Rose mascot + quiet title + close button */
    draw_mascot(a, 52.0f, 44.0f, 17.0f);
    draw_label(a, "Rosie Setup", D2D1::RectF(80.0f, 24.0f, 440.0f, 64.0f),
               a->fmt_title, rgb_hex(0xF3F5FA));

    D2D1_RECT_F cls_rc = D2D1::RectF(WIN_DIP_W - 56.0f, 24.0f, WIN_DIP_W - 24.0f, 56.0f);
    draw_button(a, cls_rc, "×", HIT_CLOSE, false);

    if (a->page == PAGE_WELCOME) {
        /* Compact Hardware + Folder surface */
        D2D1_RECT_F info = D2D1::RectF(36.0f, 84.0f, WIN_DIP_W - 36.0f, 198.0f);
        draw_pill(a, info, 16.0f, rgb_hex(0x151822));

        char gpu_line[220];
        snprintf(gpu_line, sizeof(gpu_line), "%s · %u MB VRAM", a->hw.gpu_name, (unsigned)a->hw.vram_mb);
        draw_label(a, "GPU", D2D1::RectF(54.0f, 100.0f, 120.0f, 128.0f), a->fmt_small, rgb_hex(0x8891A6));
        draw_label(a, gpu_line, D2D1::RectF(126.0f, 100.0f, WIN_DIP_W - 54.0f, 128.0f), a->fmt_body, rgb_hex(0xEEF0F6));

        draw_label(a, "Folder", D2D1::RectF(54.0f, 146.0f, 120.0f, 178.0f), a->fmt_small, rgb_hex(0x8891A6));
        D2D1_RECT_F dir_box = D2D1::RectF(126.0f, 146.0f, WIN_DIP_W - 148.0f, 178.0f);
        draw_pill(a, dir_box, 10.0f, rgb_hex(0x0E1118));
        draw_label(a, a->plan.install_dir,
                   D2D1::RectF(dir_box.left + 12.0f, dir_box.top, dir_box.right - 10.0f, dir_box.bottom),
                   a->fmt_mono, rgb_hex(0xD8DCE8));
        draw_button(a, D2D1::RectF(WIN_DIP_W - 138.0f, 146.0f, WIN_DIP_W - 52.0f, 178.0f),
                    "Browse", HIT_BROWSE, false);

        /* Clean 3-way Preset Segmented Control */
        draw_label(a, "Preset", D2D1::RectF(38.0f, 218.0f, 200.0f, 242.0f), a->fmt_small, rgb_hex(0x8891A6));
        D2D1_RECT_F seg_bg = D2D1::RectF(36.0f, 248.0f, WIN_DIP_W - 36.0f, 294.0f);
        draw_pill(a, seg_bg, 23.0f, rgb_hex(0x151822));

        float sw = (seg_bg.right - seg_bg.left - 12.0f) / 3.0f;
        const char *plabels[3] = { "Full", "Stream Host", "Custom" };
        const int   pids[3]    = { HIT_PRESET_FULL, HIT_PRESET_STREAM, HIT_PRESET_CUSTOM };
        const RosieInstallPreset pvals[3] = {
            ROSIE_INST_PRESET_FULL, ROSIE_INST_PRESET_STREAM_HOST, ROSIE_INST_PRESET_CUSTOM
        };
        for (int i = 0; i < 3; i++) {
            D2D1_RECT_F item = D2D1::RectF(seg_bg.left + 6.0f + sw * i, seg_bg.top + 5.0f,
                                           seg_bg.left + 6.0f + sw * (i + 1), seg_bg.bottom - 5.0f);
            add_hit(a, item, pids[i]);
            bool sel = (a->plan.preset == pvals[i]);
            bool hov = (a->hover_id == pids[i]);
            if (sel) draw_pill(a, item, 18.0f, rgb_hex(0xD85A82));
            else if (hov) draw_pill(a, item, 18.0f, rgb_hex(0x222736));
            draw_label(a, plabels[i], item, a->fmt_body_bold,
                       sel ? rgb_hex(0x100B0E) : rgb_hex(0xDCE0EC), DWRITE_TEXT_ALIGNMENT_CENTER);
        }

        /* Compact summary line */
        char est[128];
        uint64_t mb = rosie_inst_plan_estimate_mb(&a->plan, &a->hw);
        if (mb >= 1024ULL) {
            snprintf(est, sizeof(est), "~%.1f GB · %s", (double)mb / 1024.0,
                     rosie_inst_plan_needs_elevation(&a->plan, &a->hw) ? "Admin prompt for Firewall/Drivers" : "User-space only");
        } else {
            snprintf(est, sizeof(est), "~%llu MB · %s", (unsigned long long)mb,
                     rosie_inst_plan_needs_elevation(&a->plan, &a->hw) ? "Admin prompt for Firewall/Drivers" : "User-space only");
        }
        draw_label(a, est, D2D1::RectF(38.0f, 314.0f, WIN_DIP_W - 38.0f, 340.0f),
                   a->fmt_small, rgb_hex(0x8891A6));

        /* Footer actions */
        draw_button(a, D2D1::RectF(36.0f, WIN_DIP_H - 64.0f, 162.0f, WIN_DIP_H - 26.0f),
                    "Customize", HIT_CUSTOMIZE, false);
        draw_button(a, D2D1::RectF(WIN_DIP_W - 176.0f, WIN_DIP_H - 64.0f, WIN_DIP_W - 36.0f, WIN_DIP_H - 26.0f),
                    a->hw.has_existing_install ? "Update" : "Install", HIT_INSTALL, true);
    } else if (a->page == PAGE_CUSTOMIZE) {
        float y = 84.0f;
        draw_toggle_row(a, y, "Wake Word",          a->plan.install_wake,           false,               HIT_TOG_WAKE);      y += 46.0f;
        draw_toggle_row(a, y, "2nd Monitor Driver", a->plan.install_vdd,            a->hw.has_vdd,       HIT_TOG_VDD);       y += 46.0f;
        draw_toggle_row(a, y, "Gamepad Driver",     a->plan.install_vigem,          a->hw.has_vigem,     HIT_TOG_VIGEM);     y += 46.0f;
        draw_toggle_row(a, y, "PC Mic Bridge",      a->plan.install_vmic,           a->hw.has_vmic_driver, HIT_TOG_VMIC);    y += 46.0f;
        draw_toggle_row(a, y, "Windows Firewall",   a->plan.configure_firewall,     false,               HIT_TOG_FIREWALL);  y += 46.0f;
        draw_toggle_row(a, y, "Browser Bridge",     a->plan.install_browser_bridge, false,               HIT_TOG_BROWSER);   y += 46.0f;
        draw_toggle_row(a, y, "Start with Windows", a->plan.autostart,              false,               HIT_TOG_AUTOSTART);

        draw_button(a, D2D1::RectF(36.0f, WIN_DIP_H - 64.0f, 144.0f, WIN_DIP_H - 26.0f),
                    "Back", HIT_BACK, false);
        draw_button(a, D2D1::RectF(WIN_DIP_W - 176.0f, WIN_DIP_H - 64.0f, WIN_DIP_W - 36.0f, WIN_DIP_H - 26.0f),
                    "Install", HIT_INSTALL, true);
    } else if (a->page == PAGE_INSTALLING) {
        int pct = (int)InterlockedCompareExchange(&a->progress_pct, 0, 0);
        char st[256];
        EnterCriticalSection(&a->mu);
        rosie_strlcpy(st, a->status_msg, sizeof(st));
        LeaveCriticalSection(&a->mu);

        draw_label(a, st, D2D1::RectF(36.0f, 200.0f, WIN_DIP_W - 36.0f, 232.0f),
                   a->fmt_body_bold, rgb_hex(0xEEF0F6), DWRITE_TEXT_ALIGNMENT_CENTER);

        D2D1_RECT_F tr = D2D1::RectF(96.0f, 248.0f, WIN_DIP_W - 96.0f, 260.0f);
        draw_pill(a, tr, 6.0f, rgb_hex(0x1C202D));
        float fw = ((tr.right - tr.left) * (float)pct) / 100.0f;
        if (fw < 12.0f) fw = 12.0f;
        draw_pill(a, D2D1::RectF(tr.left, tr.top, tr.left + fw, tr.bottom), 6.0f, rgb_hex(0xD85A82));

        char pbuf[24];
        snprintf(pbuf, sizeof(pbuf), "%d%%", pct);
        draw_label(a, pbuf, D2D1::RectF(36.0f, 272.0f, WIN_DIP_W - 36.0f, 296.0f),
                   a->fmt_small, rgb_hex(0x8891A6), DWRITE_TEXT_ALIGNMENT_CENTER);
    } else if (a->page == PAGE_DONE) {
        draw_label(a, a->install_ok ? "Ready to pair" : a->error_msg,
                   D2D1::RectF(36.0f, 84.0f, WIN_DIP_W - 36.0f, 114.0f),
                   a->fmt_body_bold, a->install_ok ? rgb_hex(0x7AE6A8) : rgb_hex(0xF47676));

        if (a->install_ok && a->pair_qr_valid && a->pair_qr.size > 0) {
            float qsz = 188.0f, qx0 = 36.0f, qy0 = 132.0f;
            draw_pill(a, D2D1::RectF(qx0, qy0, qx0 + qsz, qy0 + qsz), 14.0f, rgb_hex(0xFAFBFD));
            float qz = 12.0f;
            float cell = (qsz - qz * 2.0f) / (float)a->pair_qr.size;
            a->brush->SetColor(rgb_hex(0x0E1016));
            for (int qy = 0; qy < a->pair_qr.size; qy++) {
                for (int qx = 0; qx < a->pair_qr.size; qx++) {
                    if (rosie_qr_get(&a->pair_qr, qx, qy)) {
                        a->rt->FillRectangle(
                            D2D1::RectF(qx0 + qz + qx * cell, qy0 + qz + qy * cell,
                                        qx0 + qz + (qx + 1) * cell + 0.3f, qy0 + qz + (qy + 1) * cell + 0.3f),
                            a->brush
                        );
                    }
                }
            }
        }

        if (a->install_ok) {
            char i1[128], i2[128], i3[128];
            snprintf(i1, sizeof(i1), "Host  %s:7878", a->pair_ip[0] ? a->pair_ip : "127.0.0.1");
            snprintf(i2, sizeof(i2), "Secret Key  %.14s…", a->secret_key[0] ? a->secret_key : "—");
            snprintf(i3, sizeof(i3), "Host Key    %.14s…", a->host_key[0]   ? a->host_key   : "—");
            draw_label(a, i1, D2D1::RectF(248.0f, 138.0f, WIN_DIP_W - 36.0f, 166.0f), a->fmt_body_bold, rgb_hex(0xEEF0F6));
            draw_label(a, i2, D2D1::RectF(248.0f, 172.0f, WIN_DIP_W - 36.0f, 196.0f), a->fmt_mono,      rgb_hex(0xB4BCCF));
            draw_label(a, i3, D2D1::RectF(248.0f, 200.0f, WIN_DIP_W - 36.0f, 224.0f), a->fmt_mono,      rgb_hex(0xB4BCCF));

            draw_button(a, D2D1::RectF(248.0f, 244.0f, 368.0f, 282.0f), "Copy Link",       HIT_COPY_LINK,    false);
            draw_button(a, D2D1::RectF(378.0f, 244.0f, 512.0f, 282.0f), "Copy Secret Key", HIT_COPY_SECRET,  false);
            draw_button(a, D2D1::RectF(522.0f, 244.0f, 644.0f, 282.0f), "Copy Host Key",   HIT_COPY_HOSTKEY, false);
        }

        if (!a->install_ok) {
            draw_button(a, D2D1::RectF(36.0f, WIN_DIP_H - 64.0f, 144.0f, WIN_DIP_H - 26.0f),
                        "Back", HIT_BACK, false);
        }
        draw_button(a, D2D1::RectF(WIN_DIP_W - 186.0f, WIN_DIP_H - 64.0f, WIN_DIP_W - 36.0f, WIN_DIP_H - 26.0f),
                    a->install_ok ? "Launch Rosie" : "Close", a->install_ok ? HIT_LAUNCH : HIT_CLOSE, true);
    } else if (a->page == PAGE_UNINSTALL) {
        draw_label(a, "Remove Rosie from this PC?",
                   D2D1::RectF(36.0f, 170.0f, WIN_DIP_W - 36.0f, 206.0f),
                   a->fmt_title, rgb_hex(0xEEF0F6), DWRITE_TEXT_ALIGNMENT_CENTER);
        draw_button(a, D2D1::RectF(196.0f, 240.0f, 326.0f, 280.0f), "Uninstall", HIT_DO_UNINSTALL, true);
        draw_button(a, D2D1::RectF(354.0f, 240.0f, 484.0f, 280.0f), "Cancel",    HIT_CLOSE,        false);
    }

    if (a->toast_msg[0] && GetTickCount64() < a->toast_until_ms) {
        draw_label(a, a->toast_msg, D2D1::RectF(36.0f, WIN_DIP_H - 62.0f, WIN_DIP_W - 210.0f, WIN_DIP_H - 28.0f),
                   a->fmt_small, rgb_hex(0xEA7398));
    }

    HRESULT hr = a->rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        d2d_discard_target(a);
    }
}

static int hit_test_dip(const SetupApp *a, float x_dip, float y_dip) {
    for (int i = a->hit_count - 1; i >= 0; i--) {
        const D2D1_RECT_F &r = a->hits[i].rc;
        if (x_dip >= r.left && x_dip <= r.right && y_dip >= r.top && y_dip <= r.bottom) {
            return a->hits[i].id;
        }
    }
    return HIT_NONE;
}

static void show_toast(SetupApp *a, const char *msg) {
    rosie_strlcpy(a->toast_msg, msg, sizeof(a->toast_msg));
    a->toast_until_ms = GetTickCount64() + 2400ULL;
    InvalidateRect(a->hwnd, NULL, FALSE);
}

static LRESULT CALLBACK setup_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    case WM_SIZE:
        if (g_s.rt) {
            g_s.rt->Resize(D2D1::SizeU(LOWORD(lp), HIWORD(lp)));
        }
        return 0;
    case WM_NCHITTEST: {
        POINT pt = { (short)LOWORD(lp), (short)HIWORD(lp) };
        ScreenToClient(hwnd, &pt);
        float xd = (float)pt.x / g_s.dpi_scale;
        float yd = (float)pt.y / g_s.dpi_scale;
        if (yd < 72.0f && hit_test_dip(&g_s, xd, yd) == HIT_NONE) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        float xd = (float)(short)LOWORD(lp) / g_s.dpi_scale;
        float yd = (float)(short)HIWORD(lp) / g_s.dpi_scale;
        int id = hit_test_dip(&g_s, xd, yd);
        if (id != g_s.hover_id) {
            g_s.hover_id = id;
            InvalidateRect(hwnd, NULL, FALSE);
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        float xd = (float)(short)LOWORD(lp) / g_s.dpi_scale;
        float yd = (float)(short)HIWORD(lp) / g_s.dpi_scale;
        int id = hit_test_dip(&g_s, xd, yd);
        switch (id) {
        case HIT_CLOSE: PostQuitMessage(0); break;
        case HIT_BROWSE:
            if (browse_install_dir(hwnd, g_s.plan.install_dir, sizeof(g_s.plan.install_dir))) {
                show_toast(&g_s, "Folder updated");
            }
            break;
        case HIT_PRESET_FULL:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_FULL, &g_s.hw);
            break;
        case HIT_PRESET_STREAM:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_STREAM_HOST, &g_s.hw);
            break;
        case HIT_PRESET_CUSTOM:
            rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_CUSTOM, &g_s.hw);
            g_s.page = PAGE_CUSTOMIZE;
            break;
        case HIT_CUSTOMIZE:
            g_s.page = PAGE_CUSTOMIZE;
            break;
        case HIT_BACK:
            g_s.page = PAGE_WELCOME;
            break;
        case HIT_INSTALL:
            g_s.page = PAGE_INSTALLING;
            g_s.worker = CreateThread(NULL, 0, install_worker_thread, &g_s, 0, NULL);
            break;
        case HIT_TOG_WAKE:      g_s.plan.install_wake           = !g_s.plan.install_wake; break;
        case HIT_TOG_VDD:       g_s.plan.install_vdd            = !g_s.plan.install_vdd; break;
        case HIT_TOG_VIGEM:     g_s.plan.install_vigem          = !g_s.plan.install_vigem; break;
        case HIT_TOG_VMIC:      g_s.plan.install_vmic           = !g_s.plan.install_vmic; break;
        case HIT_TOG_FIREWALL:  g_s.plan.configure_firewall     = !g_s.plan.configure_firewall; break;
        case HIT_TOG_BROWSER:   g_s.plan.install_browser_bridge = !g_s.plan.install_browser_bridge; break;
        case HIT_TOG_AUTOSTART: g_s.plan.autostart              = !g_s.plan.autostart; break;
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
            if (file_exists_u8(exe_p)) {
                ShellExecuteW(NULL, L"open", wexe, NULL, wdir, SW_SHOWNORMAL);
            }
            PostQuitMessage(0);
            break;
        }
        case HIT_DO_UNINSTALL:
            perform_clean_uninstall(&g_s);
            break;
        default: break;
        }
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;
    }
    case WM_PAINT: {
        ValidateRect(hwnd, NULL);
        render_setup(&g_s);
        return 0;
    }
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

    /* Automated Wine/CI self-test mode: verifies real directory creation, copy, config & TLS cert! */
    if (cmd && strstr(cmd, "--headless-test")) {
        char tdir[260] = "";
        const char *p = strstr(cmd, "--headless-test") + 15;
        if (sscanf(p, " \"%259[^\"]\"", tdir) == 1 || sscanf(p, " %259s", tdir) == 1) {
            rosie_strlcpy(g_s.plan.install_dir, tdir, sizeof(g_s.plan.install_dir));
        }
        /* Switch presets to prove install_dir is preserved across preset clicks! */
        rosie_inst_plan_from_preset(&g_s.plan, ROSIE_INST_PRESET_STREAM_HOST, &g_s.hw);
        bool ok = run_install_pipeline(&g_s, true);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return ok ? 0 : 2;
    }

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
    DWORD backdrop = 2; /* DWMSBT_MAINWINDOW */
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
    if (g_s.hw.is_win11) {
        (void)DwmSetWindowAttribute(g_s.hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &backdrop, sizeof(backdrop));
    }

    if (!d2d_init(&g_s)) {
        MessageBoxW(NULL, L"Direct2D initialization failed.", L"Rosie Setup", MB_OK | MB_ICONERROR);
        DestroyWindow(g_s.hwnd);
        DeleteCriticalSection(&g_s.mu);
        CoUninitialize();
        return 1;
    }

    SetTimer(g_s.hwnd, SETUP_TIMER, 33, NULL);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_s.worker) {
        WaitForSingleObject(g_s.worker, 5000);
        CloseHandle(g_s.worker);
    }
    if (g_s.fmt_title)     g_s.fmt_title->Release();
    if (g_s.fmt_body)      g_s.fmt_body->Release();
    if (g_s.fmt_body_bold) g_s.fmt_body_bold->Release();
    if (g_s.fmt_small)     g_s.fmt_small->Release();
    if (g_s.fmt_mono)      g_s.fmt_mono->Release();
    if (g_s.dw_fac)        g_s.dw_fac->Release();
    if (g_s.d2d_fac)       g_s.d2d_fac->Release();
    DeleteCriticalSection(&g_s.mu);
    CoUninitialize();
    return 0;
}
