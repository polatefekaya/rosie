/* Universal Linux `/dev/uinput` Gaming Input Backend implementation (`src/cu/game_input_linux.c`). */
#ifndef _GNU_SOURCE
#  define _GNU_SOURCE
#endif

#include "cu/game_input_linux.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/uinput.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define UINPUT_MAX_FF_EFFECTS 8

typedef struct {
    int       fd;
    uint8_t   kind;
    uint16_t  ff_low[UINPUT_MAX_FF_EFFECTS];
    uint16_t  ff_high[UINPUT_MAX_FF_EFFECTS];
    uint16_t  ff_dur[UINPUT_MAX_FF_EFFECTS];
} LinuxPadSlot;

struct RosieLinuxGameInput {
    pthread_mutex_t       mu;
    int                   kbm_fd;
    bool                  uinput_warned;
    LinuxPadSlot          pads[ROSIE_GAMEPAD_MAX_PADS];
    RosieRumbleCb         rumble_cb;
    void                 *rumble_ud;
    pthread_t             ff_thread;
    bool                  ff_thread_started;
    atomic_bool           ff_stop;
    int                   ff_wake[2];
    RosieGameInputBackend vtable;
};

static void uinput_emit(int fd, uint16_t type, uint16_t code, int32_t val) {
    struct input_event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type  = type;
    ev.code  = code;
    ev.value = val;
    ssize_t wr = write(fd, &ev, sizeof(ev));
    (void)wr;
}

static void uinput_sync(int fd) {
    uinput_emit(fd, EV_SYN, SYN_REPORT, 0);
}

static int open_uinput_node(RosieLinuxGameInput *gi) {
    int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) fd = open("/dev/input/uinput", O_RDWR | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 && gi && !gi->uinput_warned) {
        gi->uinput_warned = true;
        fprintf(stderr, "rosie-game: /dev/uinput unavailable (%s) — add user to 'input' group for gaming input\n",
                strerror(errno));
    }
    return fd;
}

static bool ensure_kbm_locked(RosieLinuxGameInput *gi) {
    if (gi->kbm_fd >= 0) return true;
    int fd = open_uinput_node(gi);
    if (fd < 0) return false;

    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_REL) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0) {
        close(fd);
        return false;
    }
    for (int k = 1; k <= 248; k++) (void)ioctl(fd, UI_SET_KEYBIT, k);
    (void)ioctl(fd, UI_SET_KEYBIT, BTN_LEFT);
    (void)ioctl(fd, UI_SET_KEYBIT, BTN_RIGHT);
    (void)ioctl(fd, UI_SET_KEYBIT, BTN_MIDDLE);
    (void)ioctl(fd, UI_SET_KEYBIT, BTN_SIDE);
    (void)ioctl(fd, UI_SET_KEYBIT, BTN_EXTRA);
    (void)ioctl(fd, UI_SET_RELBIT, REL_X);
    (void)ioctl(fd, UI_SET_RELBIT, REL_Y);
    (void)ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
    (void)ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);

    struct uinput_setup us;
    memset(&us, 0, sizeof(us));
    us.id.bustype = BUS_USB;
    us.id.vendor  = 0x1209;
    us.id.product = 0x524F;
    us.id.version = 1;
    snprintf(us.name, sizeof(us.name), "Rosie Virtual Keyboard & Mouse");

    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return false;
    }
    gi->kbm_fd = fd;
    return true;
}

static void setup_abs_axis(int fd, uint16_t code, int32_t min_v, int32_t max_v, int32_t fuzz, int32_t flat) {
    (void)ioctl(fd, UI_SET_ABSBIT, code);
    struct uinput_abs_setup abs;
    memset(&abs, 0, sizeof(abs));
    abs.code               = code;
    abs.absinfo.minimum    = min_v;
    abs.absinfo.maximum    = max_v;
    abs.absinfo.fuzz       = fuzz;
    abs.absinfo.flat       = flat;
    (void)ioctl(fd, UI_ABS_SETUP, &abs);
}

static void wake_ff_thread(RosieLinuxGameInput *gi) {
    if (gi->ff_wake[1] >= 0) {
        uint8_t b = 1u;
        ssize_t wr = write(gi->ff_wake[1], &b, 1u);
        (void)wr;
    }
}

static void handle_pad_ff_event(RosieLinuxGameInput *gi, uint8_t pad_id, int fd) {
    struct input_event ev;
    while (read(fd, &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
        if (ev.type == EV_UINPUT) {
            if (ev.code == UI_FF_UPLOAD) {
                struct uinput_ff_upload up;
                memset(&up, 0, sizeof(up));
                up.request_id = (uint32_t)ev.value;
                if (ioctl(fd, UI_BEGIN_FF_UPLOAD, &up) == 0) {
                    int eid = up.effect.id;
                    if (eid >= 0 && eid < UINPUT_MAX_FF_EFFECTS && up.effect.type == FF_RUMBLE) {
                        pthread_mutex_lock(&gi->mu);
                        gi->pads[pad_id].ff_low[eid]  = up.effect.u.rumble.strong_magnitude;
                        gi->pads[pad_id].ff_high[eid] = up.effect.u.rumble.weak_magnitude;
                        gi->pads[pad_id].ff_dur[eid]  = up.effect.replay.length;
                        pthread_mutex_unlock(&gi->mu);
                    }
                    up.retval = 0;
                    (void)ioctl(fd, UI_END_FF_UPLOAD, &up);
                }
            } else if (ev.code == UI_FF_ERASE) {
                struct uinput_ff_erase er;
                memset(&er, 0, sizeof(er));
                er.request_id = (uint32_t)ev.value;
                if (ioctl(fd, UI_BEGIN_FF_ERASE, &er) == 0) {
                    er.retval = 0;
                    (void)ioctl(fd, UI_END_FF_ERASE, &er);
                }
            }
        } else if (ev.type == EV_FF) {
            int eid = (int)ev.code;
            RosieRumbleCb cb = NULL;
            void *ud = NULL;
            RosieRumbleMsg rmb;
            memset(&rmb, 0, sizeof(rmb));
            rmb.pad_id = pad_id;
            pthread_mutex_lock(&gi->mu);
            cb = gi->rumble_cb;
            ud = gi->rumble_ud;
            if (ev.value > 0 && eid >= 0 && eid < UINPUT_MAX_FF_EFFECTS) {
                rmb.low_freq    = gi->pads[pad_id].ff_low[eid];
                rmb.high_freq   = gi->pads[pad_id].ff_high[eid];
                rmb.duration_ms = gi->pads[pad_id].ff_dur[eid] ? gi->pads[pad_id].ff_dur[eid] : 250u;
            }
            pthread_mutex_unlock(&gi->mu);
            if (cb) cb(&rmb, ud);
        }
    }
}

static void *ff_rumble_main(void *arg) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)arg;
    while (!atomic_load(&gi->ff_stop)) {
        struct pollfd pfds[ROSIE_GAMEPAD_MAX_PADS + 1u];
        int pad_map[ROSIE_GAMEPAD_MAX_PADS + 1u];
        nfds_t nfds = 0u;

        pfds[nfds].fd      = gi->ff_wake[0];
        pfds[nfds].events  = POLLIN;
        pfds[nfds].revents = 0;
        pad_map[nfds]      = -1;
        nfds++;

        pthread_mutex_lock(&gi->mu);
        for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
            if (gi->pads[i].fd >= 0) {
                pfds[nfds].fd      = gi->pads[i].fd;
                pfds[nfds].events  = POLLIN;
                pfds[nfds].revents = 0;
                pad_map[nfds]      = (int)i;
                nfds++;
            }
        }
        pthread_mutex_unlock(&gi->mu);

        int rc = poll(pfds, nfds, -1); /* 0.00% idle CPU! */
        if (rc <= 0) continue;

        if (pfds[0].revents & POLLIN) {
            uint8_t drain[32];
            while (read(gi->ff_wake[0], drain, sizeof(drain)) > 0) {}
        }
        for (nfds_t k = 1u; k < nfds; k++) {
            if ((pfds[k].revents & POLLIN) && pad_map[k] >= 0) {
                handle_pad_ff_event(gi, (uint8_t)pad_map[k], pfds[k].fd);
            }
        }
    }
    return NULL;
}

static bool ensure_pad_locked(RosieLinuxGameInput *gi, uint8_t pad_id, uint8_t pad_kind) {
    if (pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    if (gi->pads[pad_id].fd >= 0) return true;

    int fd = open_uinput_node(gi);
    if (fd < 0) return false;

    if (ioctl(fd, UI_SET_EVBIT, EV_KEY) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_ABS) < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_FF)  < 0 ||
        ioctl(fd, UI_SET_EVBIT, EV_SYN) < 0) {
        close(fd);
        return false;
    }
    static const uint16_t k_btns[] = {
        BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST,
        BTN_TL, BTN_TR, BTN_SELECT, BTN_START, BTN_MODE,
        BTN_THUMBL, BTN_THUMBR
    };
    for (size_t i = 0u; i < sizeof(k_btns) / sizeof(k_btns[0]); i++) {
        (void)ioctl(fd, UI_SET_KEYBIT, k_btns[i]);
    }
    (void)ioctl(fd, UI_SET_FFBIT, FF_RUMBLE);

    setup_abs_axis(fd, ABS_X,     -32768, 32767, 16, 128);
    setup_abs_axis(fd, ABS_Y,     -32768, 32767, 16, 128);
    setup_abs_axis(fd, ABS_RX,    -32768, 32767, 16, 128);
    setup_abs_axis(fd, ABS_RY,    -32768, 32767, 16, 128);
    setup_abs_axis(fd, ABS_Z,      0,     255,   0,  0);
    setup_abs_axis(fd, ABS_RZ,     0,     255,   0,  0);
    setup_abs_axis(fd, ABS_HAT0X, -1,     1,     0,  0);
    setup_abs_axis(fd, ABS_HAT0Y, -1,     1,     0,  0);

    struct uinput_setup us;
    memset(&us, 0, sizeof(us));
    us.id.bustype    = BUS_USB;
    us.ff_effects_max = UINPUT_MAX_FF_EFFECTS;
    if (pad_kind == (uint8_t)ROSIE_PAD_KIND_DS4) {
        us.id.vendor  = 0x054C; /* Sony DualShock 4 */
        us.id.product = 0x09CC;
        us.id.version = 0x0111;
        snprintf(us.name, sizeof(us.name), "Rosie Wireless Controller (DS4 #%u)", (unsigned)pad_id + 1u);
    } else {
        us.id.vendor  = 0x045E; /* Microsoft Xbox 360 */
        us.id.product = 0x028E;
        us.id.version = 0x0110;
        snprintf(us.name, sizeof(us.name), "Rosie Xbox 360 Controller (#%u)", (unsigned)pad_id + 1u);
    }

    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        close(fd);
        return false;
    }

    memset(&gi->pads[pad_id], 0, sizeof(gi->pads[pad_id]));
    gi->pads[pad_id].fd   = fd;
    gi->pads[pad_id].kind = pad_kind;

    if (!gi->ff_thread_started && gi->ff_wake[0] >= 0) {
        atomic_store(&gi->ff_stop, false);
        if (pthread_create(&gi->ff_thread, NULL, ff_rumble_main, gi) == 0) {
            gi->ff_thread_started = true;
        }
    }
    wake_ff_thread(gi);
    return true;
}

static bool lgi_send_key(void *ctx, uint16_t hid_usage, bool pressed) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)ctx;
    uint16_t ev_key = rosie_hid_to_linux_evdev(hid_usage);
    if (!gi || ev_key == 0u) return false;
    pthread_mutex_lock(&gi->mu);
    bool ok = ensure_kbm_locked(gi);
    if (ok) {
        uinput_emit(gi->kbm_fd, EV_KEY, ev_key, pressed ? 1 : 0);
        uinput_sync(gi->kbm_fd);
    }
    pthread_mutex_unlock(&gi->mu);
    return ok;
}

static bool lgi_send_rel_mouse(void *ctx, int16_t dx, int16_t dy,
                               int8_t wheel_x, int8_t wheel_y,
                               uint8_t btn_changed, uint8_t btn_mask) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)ctx;
    if (!gi) return false;
    pthread_mutex_lock(&gi->mu);
    bool ok = ensure_kbm_locked(gi);
    if (ok) {
        int fd = gi->kbm_fd;
        if (dx != 0) uinput_emit(fd, EV_REL, REL_X, (int32_t)dx);
        if (dy != 0) uinput_emit(fd, EV_REL, REL_Y, (int32_t)dy);
        if (wheel_y != 0) uinput_emit(fd, EV_REL, REL_WHEEL, (int32_t)wheel_y);
        if (wheel_x != 0) uinput_emit(fd, EV_REL, REL_HWHEEL, (int32_t)wheel_x);
        if (btn_changed & ROSIE_MBTN_LEFT)    uinput_emit(fd, EV_KEY, BTN_LEFT,   (btn_mask & ROSIE_MBTN_LEFT) ? 1 : 0);
        if (btn_changed & ROSIE_MBTN_MIDDLE)  uinput_emit(fd, EV_KEY, BTN_MIDDLE, (btn_mask & ROSIE_MBTN_MIDDLE) ? 1 : 0);
        if (btn_changed & ROSIE_MBTN_RIGHT)   uinput_emit(fd, EV_KEY, BTN_RIGHT,  (btn_mask & ROSIE_MBTN_RIGHT) ? 1 : 0);
        if (btn_changed & ROSIE_MBTN_BACK)    uinput_emit(fd, EV_KEY, BTN_SIDE,   (btn_mask & ROSIE_MBTN_BACK) ? 1 : 0);
        if (btn_changed & ROSIE_MBTN_FORWARD) uinput_emit(fd, EV_KEY, BTN_EXTRA,  (btn_mask & ROSIE_MBTN_FORWARD) ? 1 : 0);
        uinput_sync(fd);
    }
    pthread_mutex_unlock(&gi->mu);
    return ok;
}

static bool lgi_send_gamepad(void *ctx, const RosieGamepadReport *rep) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)ctx;
    if (!gi || !rep || rep->pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    pthread_mutex_lock(&gi->mu);
    bool ok = ensure_pad_locked(gi, rep->pad_id, rep->pad_kind);
    if (ok) {
        int fd = gi->pads[rep->pad_id].fd;
        uint16_t b = rep->buttons;
        uinput_emit(fd, EV_KEY, BTN_SOUTH,  (b & ROSIE_PAD_A) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_EAST,   (b & ROSIE_PAD_B) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_WEST,   (b & ROSIE_PAD_X) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_NORTH,  (b & ROSIE_PAD_Y) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_TL,     (b & ROSIE_PAD_LB) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_TR,     (b & ROSIE_PAD_RB) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_SELECT, (b & ROSIE_PAD_BACK) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_START,  (b & ROSIE_PAD_START) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_MODE,   (b & ROSIE_PAD_GUIDE) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_THUMBL, (b & ROSIE_PAD_L3) ? 1 : 0);
        uinput_emit(fd, EV_KEY, BTN_THUMBR, (b & ROSIE_PAD_R3) ? 1 : 0);

        int32_t hat_x = ((b & ROSIE_PAD_DPAD_RIGHT) ? 1 : 0) - ((b & ROSIE_PAD_DPAD_LEFT) ? 1 : 0);
        int32_t hat_y = ((b & ROSIE_PAD_DPAD_DOWN)  ? 1 : 0) - ((b & ROSIE_PAD_DPAD_UP)   ? 1 : 0);
        uinput_emit(fd, EV_ABS, ABS_HAT0X, hat_x);
        uinput_emit(fd, EV_ABS, ABS_HAT0Y, hat_y);
        uinput_emit(fd, EV_ABS, ABS_X,     (int32_t)rep->lx);
        uinput_emit(fd, EV_ABS, ABS_Y,     (int32_t)rep->ly);
        uinput_emit(fd, EV_ABS, ABS_RX,    (int32_t)rep->rx);
        uinput_emit(fd, EV_ABS, ABS_RY,    (int32_t)rep->ry);
        uinput_emit(fd, EV_ABS, ABS_Z,     (int32_t)rep->lt);
        uinput_emit(fd, EV_ABS, ABS_RZ,    (int32_t)rep->rt);
        uinput_sync(fd);
    }
    pthread_mutex_unlock(&gi->mu);
    return ok;
}

static void lgi_disconnect_gamepad(void *ctx, uint8_t pad_id) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)ctx;
    if (!gi || pad_id >= ROSIE_GAMEPAD_MAX_PADS) return;
    pthread_mutex_lock(&gi->mu);
    int fd = gi->pads[pad_id].fd;
    gi->pads[pad_id].fd = -1;
    pthread_mutex_unlock(&gi->mu);
    if (fd >= 0) {
        wake_ff_thread(gi);
        (void)ioctl(fd, UI_DEV_DESTROY);
        close(fd);
    }
}

static void lgi_set_rumble_cb(void *ctx, RosieRumbleCb cb, void *userdata) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)ctx;
    if (!gi) return;
    pthread_mutex_lock(&gi->mu);
    gi->rumble_cb = cb;
    gi->rumble_ud = userdata;
    pthread_mutex_unlock(&gi->mu);
}

RosieLinuxGameInput *rosie_linux_game_input_new(void) {
    RosieLinuxGameInput *gi = (RosieLinuxGameInput *)calloc(1u, sizeof(*gi));
    if (!gi) return NULL;
    pthread_mutex_init(&gi->mu, NULL);
    gi->kbm_fd = -1;
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) gi->pads[i].fd = -1;
    gi->ff_wake[0] = gi->ff_wake[1] = -1;
    if (pipe2(gi->ff_wake, O_NONBLOCK | O_CLOEXEC) != 0) {
        gi->ff_wake[0] = gi->ff_wake[1] = -1;
    }
    gi->vtable = (RosieGameInputBackend){
        .name               = "linux-uinput",
        .send_key           = lgi_send_key,
        .send_rel_mouse     = lgi_send_rel_mouse,
        .send_gamepad       = lgi_send_gamepad,
        .disconnect_gamepad = lgi_disconnect_gamepad,
        .set_rumble_cb      = lgi_set_rumble_cb,
        .ctx                = gi,
    };
    return gi;
}

void rosie_linux_game_input_free(RosieLinuxGameInput *gi) {
    if (!gi) return;
    atomic_store(&gi->ff_stop, true);
    wake_ff_thread(gi);
    if (gi->ff_thread_started) {
        pthread_join(gi->ff_thread, NULL);
        gi->ff_thread_started = false;
    }
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
        if (gi->pads[i].fd >= 0) {
            (void)ioctl(gi->pads[i].fd, UI_DEV_DESTROY);
            close(gi->pads[i].fd);
            gi->pads[i].fd = -1;
        }
    }
    if (gi->kbm_fd >= 0) {
        (void)ioctl(gi->kbm_fd, UI_DEV_DESTROY);
        close(gi->kbm_fd);
        gi->kbm_fd = -1;
    }
    if (gi->ff_wake[0] >= 0) close(gi->ff_wake[0]);
    if (gi->ff_wake[1] >= 0) close(gi->ff_wake[1]);
    pthread_mutex_destroy(&gi->mu);
    free(gi);
}

const RosieGameInputBackend *rosie_linux_game_input_backend(RosieLinuxGameInput *gi) {
    return gi ? &gi->vtable : NULL;
}
