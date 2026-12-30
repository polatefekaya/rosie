/* Native Windows Gaming Input Backend implementation (`src/win32/win_game_input.c`). */
#define WIN32_LEAN_AND_MEAN
#include "win_game_input.h"

#include <stdlib.h>
#include <string.h>
#include <windows.h>

/* Canonical ViGEmClient C ABI structs & function pointers (loaded dynamically at runtime so
 * rosie.exe has ZERO hard dependency on ViGEmClient.dll and works cleanly out of the box!). */
typedef void *PVIGEM_CLIENT;
typedef void *PVIGEM_TARGET;
typedef uint32_t VIGEM_ERROR;
#define VIGEM_ERROR_NONE 0x20000000u

typedef struct {
    uint16_t wButtons;
    uint8_t  bLeftTrigger;
    uint8_t  bRightTrigger;
    int16_t  sThumbLX;
    int16_t  sThumbLY;
    int16_t  sThumbRX;
    int16_t  sThumbRY;
} RosieXusbReport;

typedef struct {
    uint8_t  bThumbLX;
    uint8_t  bThumbLY;
    uint8_t  bThumbRX;
    uint8_t  bThumbRY;
    uint16_t wButtons;
    uint8_t  bSpecial;
    uint8_t  bTriggerL;
    uint8_t  bTriggerR;
} RosieDs4Report;

typedef void (CALLBACK *FnVigemX360Notif)(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large_motor,
                                           uint8_t small_motor, uint8_t led, void *user_data);
typedef void (CALLBACK *FnVigemDs4Notif)(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t large_motor,
                                          uint8_t small_motor, uint8_t light_r, uint8_t light_g,
                                          uint8_t light_b, void *user_data);

typedef PVIGEM_CLIENT (*FnVigemAlloc)(void);
typedef void          (*FnVigemFree)(PVIGEM_CLIENT);
typedef VIGEM_ERROR   (*FnVigemConnect)(PVIGEM_CLIENT);
typedef void          (*FnVigemDisconnect)(PVIGEM_CLIENT);
typedef PVIGEM_TARGET (*FnVigemTargetAlloc)(void);
typedef void          (*FnVigemTargetFree)(PVIGEM_TARGET);
typedef VIGEM_ERROR   (*FnVigemTargetAdd)(PVIGEM_CLIENT, PVIGEM_TARGET);
typedef VIGEM_ERROR   (*FnVigemTargetRemove)(PVIGEM_CLIENT, PVIGEM_TARGET);
typedef VIGEM_ERROR   (*FnVigemX360Update)(PVIGEM_CLIENT, PVIGEM_TARGET, RosieXusbReport);
typedef VIGEM_ERROR   (*FnVigemDs4Update)(PVIGEM_CLIENT, PVIGEM_TARGET, RosieDs4Report);
typedef VIGEM_ERROR   (*FnVigemX360RegNotif)(PVIGEM_CLIENT, PVIGEM_TARGET, FnVigemX360Notif, void *);
typedef VIGEM_ERROR   (*FnVigemDs4RegNotif)(PVIGEM_CLIENT, PVIGEM_TARGET, FnVigemDs4Notif, void *);

typedef struct {
    RosieWinGameInput *owner;
    uint8_t            pad_id;
    uint8_t            kind;
    PVIGEM_TARGET      target;
} WinPadSlot;

struct RosieWinGameInput {
    CRITICAL_SECTION      cs;
    HMODULE               vigem_dll;
    bool                  vigem_tried;
    PVIGEM_CLIENT         vigem;
    FnVigemAlloc          p_alloc;
    FnVigemFree           p_free;
    FnVigemConnect        p_connect;
    FnVigemDisconnect     p_disconnect;
    FnVigemTargetAlloc    p_x360_alloc;
    FnVigemTargetAlloc    p_ds4_alloc;
    FnVigemTargetFree     p_target_free;
    FnVigemTargetAdd      p_target_add;
    FnVigemTargetRemove   p_target_remove;
    FnVigemX360Update     p_x360_update;
    FnVigemDs4Update      p_ds4_update;
    FnVigemX360RegNotif   p_x360_notif;
    FnVigemDs4RegNotif    p_ds4_notif;
    WinPadSlot            pads[ROSIE_GAMEPAD_MAX_PADS];
    RosieRumbleCb         rumble_cb;
    void                 *rumble_ud;
    RosieGameInputBackend vtable;
};

static void CALLBACK on_x360_rumble(PVIGEM_CLIENT cli, PVIGEM_TARGET tgt,
                                    uint8_t large_motor, uint8_t small_motor,
                                    uint8_t led, void *user_data) {
    (void)cli; (void)tgt; (void)led;
    WinPadSlot *slot = (WinPadSlot *)user_data;
    if (!slot || !slot->owner) return;
    RosieWinGameInput *gi = slot->owner;
    RosieRumbleCb cb = NULL;
    void *ud = NULL;
    EnterCriticalSection(&gi->cs);
    cb = gi->rumble_cb;
    ud = gi->rumble_ud;
    LeaveCriticalSection(&gi->cs);
    if (cb) {
        RosieRumbleMsg msg = {
            .pad_id      = slot->pad_id,
            .flags       = 0u,
            .low_freq    = (uint16_t)((uint16_t)large_motor * 257u),
            .high_freq   = (uint16_t)((uint16_t)small_motor * 257u),
            .duration_ms = (large_motor || small_motor) ? 300u : 0u,
        };
        cb(&msg, ud);
    }
}

static void CALLBACK on_ds4_rumble(PVIGEM_CLIENT cli, PVIGEM_TARGET tgt,
                                   uint8_t large_motor, uint8_t small_motor,
                                   uint8_t r, uint8_t g, uint8_t b, void *user_data) {
    (void)r; (void)g; (void)b;
    on_x360_rumble(cli, tgt, large_motor, small_motor, 0u, user_data);
}

static bool ensure_vigem_locked(RosieWinGameInput *gi) {
    if (gi->vigem) return true;
    if (gi->vigem_tried) return false;
    gi->vigem_tried = true;

    HMODULE dll = LoadLibraryA("ViGEmClient.dll");
    if (!dll) return false;

    gi->p_alloc         = (FnVigemAlloc)(void *)GetProcAddress(dll, "vigem_alloc");
    gi->p_free          = (FnVigemFree)(void *)GetProcAddress(dll, "vigem_free");
    gi->p_connect       = (FnVigemConnect)(void *)GetProcAddress(dll, "vigem_connect");
    gi->p_disconnect    = (FnVigemDisconnect)(void *)GetProcAddress(dll, "vigem_disconnect");
    gi->p_x360_alloc    = (FnVigemTargetAlloc)(void *)GetProcAddress(dll, "vigem_target_x360_alloc");
    gi->p_ds4_alloc     = (FnVigemTargetAlloc)(void *)GetProcAddress(dll, "vigem_target_ds4_alloc");
    gi->p_target_free   = (FnVigemTargetFree)(void *)GetProcAddress(dll, "vigem_target_free");
    gi->p_target_add    = (FnVigemTargetAdd)(void *)GetProcAddress(dll, "vigem_target_add");
    gi->p_target_remove = (FnVigemTargetRemove)(void *)GetProcAddress(dll, "vigem_target_remove");
    gi->p_x360_update   = (FnVigemX360Update)(void *)GetProcAddress(dll, "vigem_target_x360_update");
    gi->p_ds4_update    = (FnVigemDs4Update)(void *)GetProcAddress(dll, "vigem_target_ds4_update");
    gi->p_x360_notif    = (FnVigemX360RegNotif)(void *)GetProcAddress(dll, "vigem_target_x360_register_notification");
    gi->p_ds4_notif     = (FnVigemDs4RegNotif)(void *)GetProcAddress(dll, "vigem_target_ds4_register_notification");

    if (!gi->p_alloc || !gi->p_free || !gi->p_connect || !gi->p_disconnect ||
        !gi->p_x360_alloc || !gi->p_target_free || !gi->p_target_add ||
        !gi->p_target_remove || !gi->p_x360_update) {
        FreeLibrary(dll);
        return false;
    }

    PVIGEM_CLIENT cli = gi->p_alloc();
    if (!cli || gi->p_connect(cli) != VIGEM_ERROR_NONE) {
        if (cli) gi->p_free(cli);
        FreeLibrary(dll);
        return false;
    }
    gi->vigem_dll = dll;
    gi->vigem     = cli;
    return true;
}

static uint8_t axis_i16_to_u8(int16_t v) {
    int32_t shifted = ((int32_t)v + 32768) >> 8;
    if (shifted < 0) shifted = 0;
    if (shifted > 255) shifted = 255;
    return (uint8_t)shifted;
}

static bool wgi_send_key(void *ctx, uint16_t hid_usage, bool pressed) {
    (void)ctx;
    bool extended = false;
    uint16_t sc = rosie_hid_to_win_scancode(hid_usage, &extended);
    if (sc == 0u) return false;

    INPUT in;
    memset(&in, 0, sizeof(in));
    in.type       = INPUT_KEYBOARD;
    in.ki.wScan   = sc;
    in.ki.dwFlags = KEYEVENTF_SCANCODE |
                    (extended ? KEYEVENTF_EXTENDEDKEY : 0u) |
                    (pressed ? 0u : KEYEVENTF_KEYUP);
    return SendInput(1u, &in, (int)sizeof(INPUT)) == 1u;
}

static bool wgi_send_rel_mouse(void *ctx, int16_t dx, int16_t dy,
                               int8_t wheel_x, int8_t wheel_y,
                               uint8_t btn_changed, uint8_t btn_mask) {
    (void)ctx;
    INPUT ins[8];
    UINT n = 0u;
    if (dx != 0 || dy != 0) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type       = INPUT_MOUSE;
        ins[n].mi.dx      = (LONG)dx;
        ins[n].mi.dy      = (LONG)dy;
        ins[n].mi.dwFlags = MOUSEEVENTF_MOVE;
        n++;
    }
    if (wheel_y != 0) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type         = INPUT_MOUSE;
        ins[n].mi.dwFlags   = MOUSEEVENTF_WHEEL;
        ins[n].mi.mouseData = (DWORD)((int32_t)wheel_y * WHEEL_DELTA);
        n++;
    }
    if (wheel_x != 0) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type         = INPUT_MOUSE;
        ins[n].mi.dwFlags   = MOUSEEVENTF_HWHEEL;
        ins[n].mi.mouseData = (DWORD)((int32_t)wheel_x * WHEEL_DELTA);
        n++;
    }
    if (btn_changed & ROSIE_MBTN_LEFT) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type       = INPUT_MOUSE;
        ins[n].mi.dwFlags = (btn_mask & ROSIE_MBTN_LEFT) ? MOUSEEVENTF_LEFTDOWN : MOUSEEVENTF_LEFTUP;
        n++;
    }
    if (btn_changed & ROSIE_MBTN_MIDDLE) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type       = INPUT_MOUSE;
        ins[n].mi.dwFlags = (btn_mask & ROSIE_MBTN_MIDDLE) ? MOUSEEVENTF_MIDDLEDOWN : MOUSEEVENTF_MIDDLEUP;
        n++;
    }
    if (btn_changed & ROSIE_MBTN_RIGHT) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type       = INPUT_MOUSE;
        ins[n].mi.dwFlags = (btn_mask & ROSIE_MBTN_RIGHT) ? MOUSEEVENTF_RIGHTDOWN : MOUSEEVENTF_RIGHTUP;
        n++;
    }
    if (btn_changed & ROSIE_MBTN_BACK) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type         = INPUT_MOUSE;
        ins[n].mi.dwFlags   = (btn_mask & ROSIE_MBTN_BACK) ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        ins[n].mi.mouseData = XBUTTON1;
        n++;
    }
    if (btn_changed & ROSIE_MBTN_FORWARD) {
        memset(&ins[n], 0, sizeof(INPUT));
        ins[n].type         = INPUT_MOUSE;
        ins[n].mi.dwFlags   = (btn_mask & ROSIE_MBTN_FORWARD) ? MOUSEEVENTF_XDOWN : MOUSEEVENTF_XUP;
        ins[n].mi.mouseData = XBUTTON2;
        n++;
    }
    return (n == 0u) || (SendInput(n, ins, (int)sizeof(INPUT)) > 0u);
}

static bool wgi_send_gamepad(void *ctx, const RosieGamepadReport *rep) {
    RosieWinGameInput *gi = (RosieWinGameInput *)ctx;
    if (!gi || !rep || rep->pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    bool ok = false;

    EnterCriticalSection(&gi->cs);
    if (ensure_vigem_locked(gi)) {
        WinPadSlot *slot = &gi->pads[rep->pad_id];
        if (!slot->target) {
            bool want_ds4 = (rep->pad_kind == (uint8_t)ROSIE_PAD_KIND_DS4 &&
                             gi->p_ds4_alloc && gi->p_ds4_update);
            PVIGEM_TARGET tgt = want_ds4 ? gi->p_ds4_alloc() : gi->p_x360_alloc();
            if (tgt && gi->p_target_add(gi->vigem, tgt) == VIGEM_ERROR_NONE) {
                slot->target = tgt;
                slot->kind   = want_ds4 ? (uint8_t)ROSIE_PAD_KIND_DS4 : (uint8_t)ROSIE_PAD_KIND_XBOX360;
                if (want_ds4 && gi->p_ds4_notif) {
                    (void)gi->p_ds4_notif(gi->vigem, tgt, on_ds4_rumble, slot);
                } else if (!want_ds4 && gi->p_x360_notif) {
                    (void)gi->p_x360_notif(gi->vigem, tgt, on_x360_rumble, slot);
                }
            } else if (tgt) {
                gi->p_target_free(tgt);
            }
        }
        if (slot->target) {
            if (slot->kind == (uint8_t)ROSIE_PAD_KIND_DS4 && gi->p_ds4_update) {
                RosieDs4Report ds;
                memset(&ds, 0, sizeof(ds));
                ds.bThumbLX  = axis_i16_to_u8(rep->lx);
                ds.bThumbLY  = axis_i16_to_u8(rep->ly);
                ds.bThumbRX  = axis_i16_to_u8(rep->rx);
                ds.bThumbRY  = axis_i16_to_u8(rep->ry);
                ds.bTriggerL = rep->lt;
                ds.bTriggerR = rep->rt;
                /* DS4 hat nibble (0=N..7=NW, 8=neutral) + face/shoulder bits */
                uint16_t b = rep->buttons;
                uint8_t hat = 8u;
                bool u = (b & ROSIE_PAD_DPAD_UP) != 0u, d = (b & ROSIE_PAD_DPAD_DOWN) != 0u;
                bool l = (b & ROSIE_PAD_DPAD_LEFT) != 0u, r = (b & ROSIE_PAD_DPAD_RIGHT) != 0u;
                if (u && r) hat = 1u; else if (r && d) hat = 3u; else if (d && l) hat = 5u; else if (l && u) hat = 7u;
                else if (u) hat = 0u; else if (r) hat = 2u; else if (d) hat = 4u; else if (l) hat = 6u;
                uint16_t dw = hat;
                if (b & ROSIE_PAD_X)     dw |= (1u << 4);  /* Square */
                if (b & ROSIE_PAD_A)     dw |= (1u << 5);  /* Cross */
                if (b & ROSIE_PAD_B)     dw |= (1u << 6);  /* Circle */
                if (b & ROSIE_PAD_Y)     dw |= (1u << 7);  /* Triangle */
                if (b & ROSIE_PAD_LB)    dw |= (1u << 8);  /* L1 */
                if (b & ROSIE_PAD_RB)    dw |= (1u << 9);  /* R1 */
                if (b & ROSIE_PAD_BACK)  dw |= (1u << 12); /* Share */
                if (b & ROSIE_PAD_START) dw |= (1u << 13); /* Options */
                if (b & ROSIE_PAD_L3)    dw |= (1u << 14);
                if (b & ROSIE_PAD_R3)    dw |= (1u << 15);
                ds.wButtons = dw;
                ds.bSpecial = (b & ROSIE_PAD_GUIDE) ? 1u : 0u;
                ok = (gi->p_ds4_update(gi->vigem, slot->target, ds) == VIGEM_ERROR_NONE);
            } else {
                RosieXusbReport xr;
                xr.wButtons      = rep->buttons;
                xr.bLeftTrigger  = rep->lt;
                xr.bRightTrigger = rep->rt;
                xr.sThumbLX      = rep->lx;
                /* XInput Y-axis is +up; standard HID/Android stick Y is +down, so invert cleanly */
                xr.sThumbLY      = (rep->ly == -32768) ? 32767 : (int16_t)(-rep->ly);
                xr.sThumbRX      = rep->rx;
                xr.sThumbRY      = (rep->ry == -32768) ? 32767 : (int16_t)(-rep->ry);
                ok = (gi->p_x360_update(gi->vigem, slot->target, xr) == VIGEM_ERROR_NONE);
            }
        }
    }
    LeaveCriticalSection(&gi->cs);
    return ok;
}

static void wgi_disconnect_gamepad(void *ctx, uint8_t pad_id) {
    RosieWinGameInput *gi = (RosieWinGameInput *)ctx;
    if (!gi || pad_id >= ROSIE_GAMEPAD_MAX_PADS) return;
    EnterCriticalSection(&gi->cs);
    if (gi->vigem && gi->pads[pad_id].target) {
        (void)gi->p_target_remove(gi->vigem, gi->pads[pad_id].target);
        gi->p_target_free(gi->pads[pad_id].target);
        gi->pads[pad_id].target = NULL;
    }
    LeaveCriticalSection(&gi->cs);
}

static void wgi_set_rumble_cb(void *ctx, RosieRumbleCb cb, void *userdata) {
    RosieWinGameInput *gi = (RosieWinGameInput *)ctx;
    if (!gi) return;
    EnterCriticalSection(&gi->cs);
    gi->rumble_cb = cb;
    gi->rumble_ud = userdata;
    LeaveCriticalSection(&gi->cs);
}

RosieWinGameInput *rosie_win_game_input_new(void) {
    RosieWinGameInput *gi = (RosieWinGameInput *)calloc(1u, sizeof(*gi));
    if (!gi) return NULL;
    InitializeCriticalSection(&gi->cs);
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
        gi->pads[i].owner  = gi;
        gi->pads[i].pad_id = (uint8_t)i;
    }
    gi->vtable = (RosieGameInputBackend){
        .name               = "win32-sendinput-vigem",
        .send_key           = wgi_send_key,
        .send_rel_mouse     = wgi_send_rel_mouse,
        .send_gamepad       = wgi_send_gamepad,
        .disconnect_gamepad = wgi_disconnect_gamepad,
        .set_rumble_cb      = wgi_set_rumble_cb,
        .ctx                = gi,
    };
    return gi;
}

void rosie_win_game_input_free(RosieWinGameInput *gi) {
    if (!gi) return;
    EnterCriticalSection(&gi->cs);
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
        if (gi->vigem && gi->pads[i].target) {
            (void)gi->p_target_remove(gi->vigem, gi->pads[i].target);
            gi->p_target_free(gi->pads[i].target);
            gi->pads[i].target = NULL;
        }
    }
    if (gi->vigem) {
        gi->p_disconnect(gi->vigem);
        gi->p_free(gi->vigem);
        gi->vigem = NULL;
    }
    if (gi->vigem_dll) {
        FreeLibrary(gi->vigem_dll);
        gi->vigem_dll = NULL;
    }
    LeaveCriticalSection(&gi->cs);
    DeleteCriticalSection(&gi->cs);
    free(gi);
}

const RosieGameInputBackend *rosie_win_game_input_backend(RosieWinGameInput *gi) {
    return gi ? &gi->vtable : NULL;
}
