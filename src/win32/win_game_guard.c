/* 3-layer anti-cheat-safe Windows Game Guard in strict C17 (COBJMACROS, zero C++). */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN

#include "win_game_guard.h"

#include "core/rosie_base.h"

#include <ctype.h>
#include <dxgi1_4.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tlhelp32.h>
#include <windows.h>

static const IID kIID_IDXGIFactory1 = {
    0x770aae78, 0xf26f, 0x4dba, {0xa8, 0x29, 0x25, 0x3c, 0x83, 0xd1, 0xb3, 0x87}
};
static const IID kIID_IDXGIAdapter3 = {
    0x645967a4, 0x1392, 0x4310, {0xa7, 0x98, 0x80, 0x53, 0xce, 0x3e, 0x93, 0xfd}
};

typedef HRESULT (WINAPI *PFN_CreateDXGIFactory1)(REFIID riid, void **ppFactory);

static void wide_to_lower_ascii(const wchar_t *src, char *dst, size_t cap) {
    size_t i = 0;
    for (; src && src[i] && i + 1 < cap; i++) {
        wchar_t wc = src[i];
        dst[i] = (wc < 128) ? (char)tolower((unsigned char)wc) : '?';
    }
    dst[i] = '\0';
}

/* Layer 1: Fullscreen DirectX / Vulkan exclusive presentation check. */
static bool check_fullscreen_d3d(char *reason, size_t cap) {
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    if (SUCCEEDED(SHQueryUserNotificationState(&state))) {
        if (state == QUNS_RUNNING_D3D_FULL_SCREEN) {
            snprintf(reason, cap, "Fullscreen 3D game detected");
            return true;
        }
    }
    return false;
}

/* Layer 2: Running process path check (catches windowed & half-screen games cleanly). */
static bool check_game_processes(const RosieConfig *cfg, char *reason, size_t cap) {
    static const char *const kLibraryPaths[] = {
        "\\steamapps\\common\\",
        "\\epic games\\",
        "\\riot games\\",
        "\\xboxgames\\",
        "\\gog galaxy\\games\\",
        "\\ubisoft game launcher\\games\\",
        "\\ea games\\",
        "\\origin games\\",
    };
    /* Ignore launchers/helpers inside game folders so idle Steam/Riot clients don't trigger unload. */
    static const char *const kIgnoreHelpers[] = {
        "steam.exe", "steamwebhelper.exe", "epicgameslauncher.exe",
        "riotclientservices.exe", "riotclientux.exe", "riotclientuxrender.exe",
        "eadesktop.exe", "eabackgroundservice.exe", "upc.exe", "galaxyclient.exe",
        "crashhandler", "crashreporter", "redist", "vcredist", "easyanticheat_eos_setup",
    };

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);
    bool found = false;

    if (Process32FirstW(snap, &pe)) {
        do {
            char exe_low[128];
            wide_to_lower_ascii(pe.szExeFile, exe_low, sizeof(exe_low));

            /* Check explicit user-configured [game_mode] processes first (fast, zero OpenProcess). */
            if (cfg) {
                for (size_t i = 0; i < cfg->game_mode_processes.len; i++) {
                    const char *want = (const char *)cfg->game_mode_processes.items[i];
                    if (want && rosie_str_ieq(exe_low, want)) {
                        snprintf(reason, cap, "Game process: %.80s", exe_low);
                        found = true;
                        break;
                    }
                }
                if (found) break;
            }

            /* Skip known launchers/helpers before inspecting full path. */
            bool skip = false;
            for (size_t i = 0; i < ROSIE_ARRAY_LEN(kIgnoreHelpers); i++) {
                if (strstr(exe_low, kIgnoreHelpers[i])) { skip = true; break; }
            }
            if (skip) continue;

            HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!hp) continue;

            wchar_t wpath[MAX_PATH] = {0};
            DWORD plen = MAX_PATH;
            bool ok = QueryFullProcessImageNameW(hp, 0, wpath, &plen) != 0;
            CloseHandle(hp);
            if (!ok) continue;

            char path_low[MAX_PATH];
            wide_to_lower_ascii(wpath, path_low, sizeof(path_low));
            for (size_t i = 0; i < ROSIE_ARRAY_LEN(kLibraryPaths); i++) {
                if (strstr(path_low, kLibraryPaths[i])) {
                    snprintf(reason, cap, "Windowed/game library app: %.80s", exe_low);
                    found = true;
                    break;
                }
            }
        } while (!found && Process32NextW(snap, &pe));
    }

    CloseHandle(snap);
    return found;
}

/* Layer 3: Live DXGI local VRAM pressure check (catches indie games, Blender, Unreal, etc.). */
static bool check_dxgi_vram_pressure(const RosieConfig *cfg, char *reason, size_t cap) {
    static HMODULE                s_dxgi   = NULL;
    static PFN_CreateDXGIFactory1 s_create = NULL;
    if (!s_dxgi) {
        s_dxgi = LoadLibraryW(L"dxgi.dll");
        if (s_dxgi) {
            /* ISO C17-safe function pointer load via memcpy avoids pedantic cast warnings. */
            FARPROC fp = GetProcAddress(s_dxgi, "CreateDXGIFactory1");
            memcpy(&s_create, &fp, sizeof(s_create));
        }
    }
    if (!s_create) return false;

    IDXGIFactory1 *factory = NULL;
    if (FAILED(s_create(&kIID_IDXGIFactory1, (void **)&factory)) || !factory) return false;

    int threshold_pct = (cfg && cfg->game_mode_vram_pressure_pct >= 40)
        ? cfg->game_mode_vram_pressure_pct : 75;

    bool pressured = false;
    IDXGIAdapter1 *adp1 = NULL;
    for (UINT idx = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(factory, idx, &adp1)); idx++) {
        DXGI_ADAPTER_DESC1 desc;
        if (SUCCEEDED(IDXGIAdapter1_GetDesc1(adp1, &desc)) &&
            (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) == 0) {
            IDXGIAdapter3 *adp3 = NULL;
            if (SUCCEEDED(IDXGIAdapter1_QueryInterface(adp1, &kIID_IDXGIAdapter3, (void **)&adp3)) && adp3) {
                DXGI_QUERY_VIDEO_MEMORY_INFO info;
                memset(&info, 0, sizeof(info));
                if (SUCCEEDED(IDXGIAdapter3_QueryVideoMemoryInfo(adp3, 0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info)) &&
                    info.Budget > 0) {
                    /* Note: info.CurrentUsage is this process's usage; check AvailableForReservation /
                     * Budget drop (< 45% of DedicatedVideoMemory means other apps claimed heavy VRAM!).
                     */
                    UINT64 total_vram = (UINT64)desc.DedicatedVideoMemory;
                    if (total_vram > 0 && info.Budget < total_vram) {
                        UINT64 external_used = total_vram - info.Budget;
                        int ext_pct = (int)((external_used * 100ULL) / total_vram);
                        if (ext_pct >= threshold_pct) {
                            snprintf(reason, cap, "High external GPU VRAM usage (%d%%)", ext_pct);
                            pressured = true;
                        }
                    }
                }
                IDXGIAdapter3_Release(adp3);
            }
        }
        IDXGIAdapter1_Release(adp1);
        if (pressured) break;
    }

    IDXGIFactory1_Release(factory);
    return pressured;
}

RosieGameGuardStatus rosie_win_game_guard_check(const RosieConfig *cfg) {
    RosieGameGuardStatus st;
    memset(&st, 0, sizeof(st));
    if (cfg && !cfg->game_mode_enabled) return st;

    if (check_fullscreen_d3d(st.reason, sizeof(st.reason))) {
        st.active = true;
        return st;
    }
    if (check_game_processes(cfg, st.reason, sizeof(st.reason))) {
        st.active = true;
        return st;
    }
    if (check_dxgi_vram_pressure(cfg, st.reason, sizeof(st.reason))) {
        st.active = true;
        return st;
    }
    return st;
}
