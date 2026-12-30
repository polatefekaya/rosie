/* Native Windows Virtual / Indirect Display Adapter implementation. */
#include "win_vdisplay.h"
#include "core/rosie_base.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct RosieWinVDisplay {
    CRITICAL_SECTION           cs;
    char                       active_dev[64];
    DEVMODEA                   saved_mode;
    bool                       has_saved_mode;
    bool                       active;
    int32_t                    cur_pos_dir;
    int32_t                    last_phys_w;
    RosieVirtualDisplayBackend vtable;
};

static bool find_virtual_device_locked(char *dev_name_out, size_t cap) {
    if (!dev_name_out || cap == 0u) return false;
    dev_name_out[0] = '\0';
    DISPLAY_DEVICEA dd;
    for (DWORD i = 0; i < 32; i++) {
        memset(&dd, 0, sizeof(dd));
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        if (dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;
        if (rosie_vdisplay_is_win_virtual_adapter(dd.DeviceString)) {
            rosie_strlcpy(dev_name_out, dd.DeviceName, cap);
            return true;
        }
    }
    return false;
}

static RosieDisplayState wvd_probe_state(void *ctx, int32_t *phys_w_out, int32_t *phys_h_out) {
    RosieWinVDisplay *vd = (RosieWinVDisplay *)ctx;
    if (phys_w_out) *phys_w_out = 0;
    if (phys_h_out) *phys_h_out = 0;
    if (!vd) return ROSIE_DISPLAY_AWAKE;

    EnterCriticalSection(&vd->cs);
    bool has_phys_attached = false;
    bool has_virt_attached = false;
    int32_t pw = 0, ph = 0;

    DISPLAY_DEVICEA dd;
    for (DWORD i = 0; i < 32; i++) {
        memset(&dd, 0, sizeof(dd));
        dd.cb = sizeof(dd);
        if (!EnumDisplayDevicesA(NULL, i, &dd, 0)) break;
        if (dd.StateFlags & DISPLAY_DEVICE_MIRRORING_DRIVER) continue;
        bool attached = (dd.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0;
        bool is_virt  = rosie_vdisplay_is_win_virtual_adapter(dd.DeviceString);
        if (!attached) continue;

        DEVMODEA dm;
        memset(&dm, 0, sizeof(dm));
        dm.dmSize = sizeof(dm);
        if (!is_virt) {
            has_phys_attached = true;
            if (pw == 0 && EnumDisplaySettingsA(dd.DeviceName, ENUM_CURRENT_SETTINGS, &dm)) {
                pw = (int32_t)dm.dmPelsWidth;
                ph = (int32_t)dm.dmPelsHeight;
            }
        } else {
            has_virt_attached = true;
        }
    }
    bool owned_active = vd->active;
    if (pw > 0) vd->last_phys_w = pw;
    LeaveCriticalSection(&vd->cs);

    if (phys_w_out) *phys_w_out = pw;
    if (phys_h_out) *phys_h_out = ph;
    if (has_phys_attached) return ROSIE_DISPLAY_AWAKE;
    if (owned_active && has_virt_attached) return ROSIE_DISPLAY_VIRTUAL;
    return ROSIE_DISPLAY_HEADLESS;
}

static bool apply_win_mode_locked(RosieWinVDisplay        *vd,
                                  const char              *dev_name,
                                  int32_t                  width,
                                  int32_t                  height,
                                  int32_t                  refresh_hz,
                                  int32_t                  pos_dir,
                                  RosieVirtualDisplayInfo *out) {
    if (!dev_name || !*dev_name) return false;

    if (!vd->has_saved_mode) {
        memset(&vd->saved_mode, 0, sizeof(vd->saved_mode));
        vd->saved_mode.dmSize = sizeof(vd->saved_mode);
        if (EnumDisplaySettingsA(dev_name, ENUM_CURRENT_SETTINGS, &vd->saved_mode)) {
            vd->has_saved_mode = true;
        }
    }

    DEVMODEA dm;
    memset(&dm, 0, sizeof(dm));
    dm.dmSize             = sizeof(dm);
    dm.dmFields           = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
    dm.dmPelsWidth        = (DWORD)width;
    dm.dmPelsHeight       = (DWORD)height;
    dm.dmDisplayFrequency = (DWORD)refresh_hz;
    dm.dmBitsPerPel       = 32;
    int32_t ox = 0;
    if (pos_dir != 0) {
        ox = (pos_dir > 0) ? (vd->last_phys_w > 0 ? vd->last_phys_w : 1920) : -width;
        dm.dmFields     |= DM_POSITION;
        dm.dmPosition.x  = ox;
        dm.dmPosition.y  = 0;
    }

    LONG rc = ChangeDisplaySettingsExA(dev_name, &dm, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL);
    if (rc != DISP_CHANGE_SUCCESSFUL) {
        /* Retry without explicit refresh frequency if IDD exposes fixed refresh */
        dm.dmFields &= ~(DWORD)DM_DISPLAYFREQUENCY;
        rc = ChangeDisplaySettingsExA(dev_name, &dm, NULL, CDS_UPDATEREGISTRY | CDS_NORESET, NULL);
    }
    if (rc != DISP_CHANGE_SUCCESSFUL) return false;
    if (ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL) != DISP_CHANGE_SUCCESSFUL) return false;

    rosie_strlcpy(vd->active_dev, dev_name, sizeof(vd->active_dev));
    vd->active      = true;
    vd->cur_pos_dir = pos_dir;
    if (out) {
        memset(out, 0, sizeof(*out));
        rosie_strlcpy(out->output_name, dev_name, sizeof(out->output_name));
        out->width      = width;
        out->height     = height;
        out->refresh_hz = refresh_hz;
        out->origin_x   = ox;
        out->origin_y   = 0;
        out->is_virtual = true;
    }
    return true;
}

static bool wvd_ensure_virtual_at(void                    *ctx,
                                  int32_t                  width,
                                  int32_t                  height,
                                  int32_t                  refresh_hz,
                                  int32_t                  pos_dir,
                                  RosieVirtualDisplayInfo *out) {
    RosieWinVDisplay *vd = (RosieWinVDisplay *)ctx;
    if (out) memset(out, 0, sizeof(*out));
    if (!vd) return false;

    EnterCriticalSection(&vd->cs);
    char dev[64] = "";
    if (vd->active_dev[0]) {
        rosie_strlcpy(dev, vd->active_dev, sizeof(dev));
    } else if (!find_virtual_device_locked(dev, sizeof(dev))) {
        LeaveCriticalSection(&vd->cs);
        return false;
    }
    bool ok = apply_win_mode_locked(vd, dev, width, height, refresh_hz, pos_dir, out);
    LeaveCriticalSection(&vd->cs);
    return ok;
}

static bool wvd_ensure_virtual(void                    *ctx,
                               int32_t                  width,
                               int32_t                  height,
                               int32_t                  refresh_hz,
                               RosieVirtualDisplayInfo *out) {
    return wvd_ensure_virtual_at(ctx, width, height, refresh_hz, 0, out);
}

static bool wvd_set_mode(void                    *ctx,
                         int32_t                  width,
                         int32_t                  height,
                         int32_t                  refresh_hz,
                         RosieVirtualDisplayInfo *out) {
    RosieWinVDisplay *vd = (RosieWinVDisplay *)ctx;
    if (out) memset(out, 0, sizeof(*out));
    if (!vd) return false;

    EnterCriticalSection(&vd->cs);
    if (!vd->active_dev[0]) {
        LeaveCriticalSection(&vd->cs);
        return false;
    }
    bool ok = apply_win_mode_locked(vd, vd->active_dev, width, height, refresh_hz, vd->cur_pos_dir, out);
    LeaveCriticalSection(&vd->cs);
    return ok;
}

static void wvd_release_virtual(void *ctx) {
    RosieWinVDisplay *vd = (RosieWinVDisplay *)ctx;
    if (!vd) return;
    EnterCriticalSection(&vd->cs);
    if (vd->active && vd->active_dev[0] && vd->has_saved_mode) {
        (void)ChangeDisplaySettingsExA(vd->active_dev, &vd->saved_mode, NULL,
                                       CDS_UPDATEREGISTRY | CDS_NORESET, NULL);
        (void)ChangeDisplaySettingsExA(NULL, NULL, NULL, 0, NULL);
    }
    vd->active         = false;
    vd->has_saved_mode = false;
    vd->cur_pos_dir    = 0;
    vd->active_dev[0]  = '\0';
    LeaveCriticalSection(&vd->cs);
}

RosieWinVDisplay *rosie_win_vdisplay_new(void) {
    RosieWinVDisplay *vd = (RosieWinVDisplay *)calloc(1u, sizeof(*vd));
    if (!vd) return NULL;
    InitializeCriticalSection(&vd->cs);
    vd->vtable.name              = "win32-idd-vdisplay";
    vd->vtable.probe_state       = wvd_probe_state;
    vd->vtable.ensure_virtual    = wvd_ensure_virtual;
    vd->vtable.ensure_virtual_at = wvd_ensure_virtual_at;
    vd->vtable.set_mode          = wvd_set_mode;
    vd->vtable.release_virtual   = wvd_release_virtual;
    vd->vtable.ctx             = vd;
    return vd;
}

void rosie_win_vdisplay_free(RosieWinVDisplay *vd) {
    if (!vd) return;
    wvd_release_virtual(vd);
    DeleteCriticalSection(&vd->cs);
    free(vd);
}

const RosieVirtualDisplayBackend *rosie_win_vdisplay_backend(RosieWinVDisplay *vd) {
    return vd ? &vd->vtable : NULL;
}
