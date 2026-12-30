/* Pure C17 Universal Gaming Input Core implementation (`src/core/rosie_game_input.c`).
 *
 * ZERO OS dependencies. All HID tables, wire codecs, wrap-safe sequence comparisons, and
 * 256-bit dead-man key/button release tracking run identically across Linux, Windows, and macOS.
 */
#include "core/rosie_game_input.h"

#include <string.h>

static void wr_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}
static void wr_u32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}
static uint16_t rd_u16(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}
static uint32_t rd_u32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int16_t clamp_rel(int16_t v) {
    if (v < -ROSIE_GAME_REL_CLAMP) return -ROSIE_GAME_REL_CLAMP;
    if (v >  ROSIE_GAME_REL_CLAMP) return  ROSIE_GAME_REL_CLAMP;
    return v;
}

/* Wrap-safe unsigned 32-bit sequence ordering: true iff `a` is strictly newer than `b`. */
static bool seq_is_newer(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) > 0;
}

/* ---------------- Wire Codecs ---------------- */

bool rosie_game_encode_key(const RosieGameKeyEvent *ev, uint8_t out[ROSIE_GAME_KEY_WIRE_BYTES]) {
    if (!ev || !out || ev->hid_usage == 0u || ev->hid_usage > 0xFFu) return false;
    wr_u32(out + 0, ev->seq);
    wr_u16(out + 4, ev->hid_usage);
    out[6] = ev->pressed ? 1u : 0u;
    out[7] = ev->flags;
    return true;
}

bool rosie_game_decode_key(const uint8_t *buf, size_t len, RosieGameKeyEvent *out) {
    if (!buf || !out || len < ROSIE_GAME_KEY_WIRE_BYTES) return false;
    uint16_t hid = rd_u16(buf + 4);
    if (hid == 0u || hid > 0xFFu) return false;
    if (buf[6] > 1u) return false; /* strict boolean validation */
    out->seq       = rd_u32(buf + 0);
    out->hid_usage = hid;
    out->pressed   = (buf[6] != 0u);
    out->flags     = buf[7];
    return true;
}

bool rosie_game_encode_rel_mouse(const RosieGameRelMouseEvent *ev,
                                 uint8_t out[ROSIE_GAME_MSE_WIRE_BYTES]) {
    if (!ev || !out) return false;
    wr_u32(out + 0, ev->seq);
    wr_u16(out + 4, (uint16_t)clamp_rel(ev->dx));
    wr_u16(out + 6, (uint16_t)clamp_rel(ev->dy));
    out[8]  = (uint8_t)ev->wheel_x;
    out[9]  = (uint8_t)ev->wheel_y;
    out[10] = (uint8_t)(ev->buttons_mask & 0x1Fu);
    return true;
}

bool rosie_game_decode_rel_mouse(const uint8_t *buf, size_t len, RosieGameRelMouseEvent *out) {
    if (!buf || !out || len < ROSIE_GAME_MSE_WIRE_BYTES) return false;
    out->seq          = rd_u32(buf + 0);
    out->dx           = clamp_rel((int16_t)rd_u16(buf + 4));
    out->dy           = clamp_rel((int16_t)rd_u16(buf + 6));
    out->wheel_x      = (int8_t)buf[8];
    out->wheel_y      = (int8_t)buf[9];
    out->buttons_mask = (uint8_t)(buf[10] & 0x1Fu);
    return true;
}

bool rosie_game_encode_gamepad(const RosieGamepadReport *rep,
                               uint8_t out[ROSIE_GAME_PAD_WIRE_BYTES]) {
    if (!rep || !out || rep->pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    wr_u32(out + 0,  rep->seq);
    out[4] = rep->pad_id;
    out[5] = (rep->pad_kind <= (uint8_t)ROSIE_PAD_KIND_DS4) ? rep->pad_kind : (uint8_t)ROSIE_PAD_KIND_XBOX360;
    wr_u16(out + 6,  rep->buttons);
    wr_u16(out + 8,  (uint16_t)rep->lx);
    wr_u16(out + 10, (uint16_t)rep->ly);
    wr_u16(out + 12, (uint16_t)rep->rx);
    wr_u16(out + 14, (uint16_t)rep->ry);
    out[16] = rep->lt;
    out[17] = rep->rt;
    out[18] = 0u;
    out[19] = 0u;
    return true;
}

bool rosie_game_decode_gamepad(const uint8_t *buf, size_t len, RosieGamepadReport *out) {
    if (!buf || !out || len < ROSIE_GAME_PAD_WIRE_BYTES) return false;
    if (buf[4] >= ROSIE_GAMEPAD_MAX_PADS) return false;
    out->seq      = rd_u32(buf + 0);
    out->pad_id   = buf[4];
    out->pad_kind = (buf[5] <= (uint8_t)ROSIE_PAD_KIND_DS4) ? buf[5] : (uint8_t)ROSIE_PAD_KIND_XBOX360;
    out->buttons  = rd_u16(buf + 6);
    out->lx       = (int16_t)rd_u16(buf + 8);
    out->ly       = (int16_t)rd_u16(buf + 10);
    out->rx       = (int16_t)rd_u16(buf + 12);
    out->ry       = (int16_t)rd_u16(buf + 14);
    out->lt       = buf[16];
    out->rt       = buf[17];
    return true;
}

bool rosie_game_encode_rumble(const RosieRumbleMsg *rmb, uint8_t out[ROSIE_GAME_RMB_WIRE_BYTES]) {
    if (!rmb || !out || rmb->pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    uint16_t dur = rmb->duration_ms > 5000u ? 5000u : rmb->duration_ms;
    out[0] = rmb->pad_id;
    out[1] = rmb->flags;
    wr_u16(out + 2, rmb->low_freq);
    wr_u16(out + 4, rmb->high_freq);
    wr_u16(out + 6, dur);
    return true;
}

bool rosie_game_decode_rumble(const uint8_t *buf, size_t len, RosieRumbleMsg *out) {
    if (!buf || !out || len < ROSIE_GAME_RMB_WIRE_BYTES) return false;
    if (buf[0] >= ROSIE_GAMEPAD_MAX_PADS) return false;
    uint16_t dur = rd_u16(buf + 6);
    if (dur > 5000u) dur = 5000u;
    out->pad_id      = buf[0];
    out->flags       = buf[1];
    out->low_freq    = rd_u16(buf + 2);
    out->high_freq   = rd_u16(buf + 4);
    out->duration_ms = dur;
    return true;
}

/* ---------------- Universal USB HID Page 0x07 Translation Tables ---------------- */

uint16_t rosie_hid_to_linux_evdev(uint16_t hid) {
    /* Canonical Linux <linux/input-event-codes.h> numeric values (zero Linux header dependency!) */
    static const uint16_t k_letters[26] = {
        30, 48, 46, 32, 18, 33, 34, 35, 23, 36, 37, 38, 50, /* A..M */
        49, 24, 25, 16, 19, 31, 20, 22, 47, 17, 45, 21, 44  /* N..Z */
    };
    if (hid >= 0x04u && hid <= 0x1Du) return k_letters[hid - 0x04u];
    if (hid >= 0x1Eu && hid <= 0x26u) return (uint16_t)(2u + (hid - 0x1Eu)); /* 1..9 -> KEY_1..KEY_9 */
    if (hid == 0x27u) return 11u;  /* KEY_0 */
    if (hid >= 0x3Au && hid <= 0x43u) return (uint16_t)(59u + (hid - 0x3Au)); /* F1..F10 */

    switch (hid) {
    case 0x28u: return 28u;  /* KEY_ENTER */
    case 0x29u: return 1u;   /* KEY_ESC */
    case 0x2Au: return 14u;  /* KEY_BACKSPACE */
    case 0x2Bu: return 15u;  /* KEY_TAB */
    case 0x2Cu: return 57u;  /* KEY_SPACE */
    case 0x2Du: return 12u;  /* KEY_MINUS */
    case 0x2Eu: return 13u;  /* KEY_EQUAL */
    case 0x2Fu: return 26u;  /* KEY_LEFTBRACE */
    case 0x30u: return 27u;  /* KEY_RIGHTBRACE */
    case 0x31u: return 43u;  /* KEY_BACKSLASH */
    case 0x33u: return 39u;  /* KEY_SEMICOLON */
    case 0x34u: return 40u;  /* KEY_APOSTROPHE */
    case 0x35u: return 41u;  /* KEY_GRAVE */
    case 0x36u: return 51u;  /* KEY_COMMA */
    case 0x37u: return 52u;  /* KEY_DOT */
    case 0x38u: return 53u;  /* KEY_SLASH */
    case 0x39u: return 58u;  /* KEY_CAPSLOCK */
    case 0x44u: return 87u;  /* KEY_F11 */
    case 0x45u: return 88u;  /* KEY_F12 */
    case 0x46u: return 99u;  /* KEY_SYSRQ */
    case 0x47u: return 70u;  /* KEY_SCROLLLOCK */
    case 0x48u: return 119u; /* KEY_PAUSE */
    case 0x49u: return 110u; /* KEY_INSERT */
    case 0x4Au: return 102u; /* KEY_HOME */
    case 0x4Bu: return 104u; /* KEY_PAGEUP */
    case 0x4Cu: return 111u; /* KEY_DELETE */
    case 0x4Du: return 107u; /* KEY_END */
    case 0x4Eu: return 109u; /* KEY_PAGEDOWN */
    case 0x4Fu: return 106u; /* KEY_RIGHT */
    case 0x50u: return 105u; /* KEY_LEFT */
    case 0x51u: return 108u; /* KEY_DOWN */
    case 0x52u: return 103u; /* KEY_UP */
    case 0x53u: return 69u;  /* KEY_NUMLOCK */
    case 0x54u: return 98u;  /* KEY_KPSLASH */
    case 0x55u: return 55u;  /* KEY_KPASTERISK */
    case 0x56u: return 74u;  /* KEY_KPMINUS */
    case 0x57u: return 78u;  /* KEY_KPPLUS */
    case 0x58u: return 96u;  /* KEY_KPENTER */
    case 0x59u: return 79u;  /* KEY_KP1 */
    case 0x5Au: return 80u;  /* KEY_KP2 */
    case 0x5Bu: return 81u;  /* KEY_KP3 */
    case 0x5Cu: return 75u;  /* KEY_KP4 */
    case 0x5Du: return 76u;  /* KEY_KP5 */
    case 0x5Eu: return 77u;  /* KEY_KP6 */
    case 0x5Fu: return 71u;  /* KEY_KP7 */
    case 0x60u: return 72u;  /* KEY_KP8 */
    case 0x61u: return 73u;  /* KEY_KP9 */
    case 0x62u: return 82u;  /* KEY_KP0 */
    case 0x63u: return 83u;  /* KEY_KPDOT */
    case 0xE0u: return 29u;  /* KEY_LEFTCTRL */
    case 0xE1u: return 42u;  /* KEY_LEFTSHIFT */
    case 0xE2u: return 56u;  /* KEY_LEFTALT */
    case 0xE3u: return 125u; /* KEY_LEFTMETA */
    case 0xE4u: return 97u;  /* KEY_RIGHTCTRL */
    case 0xE5u: return 54u;  /* KEY_RIGHTSHIFT */
    case 0xE6u: return 100u; /* KEY_RIGHTALT */
    case 0xE7u: return 126u; /* KEY_RIGHTMETA */
    default:    return 0u;
    }
}

uint16_t rosie_hid_to_win_scancode(uint16_t hid, bool *extended_out) {
    if (extended_out) *extended_out = false;
    /* IBM PC Set-1 hardware scancodes match Linux evdev 1:1 for main cluster & F1..F12! */
    switch (hid) {
    case 0x49u: if (extended_out) *extended_out = true; return 0x52u; /* Insert */
    case 0x4Au: if (extended_out) *extended_out = true; return 0x47u; /* Home */
    case 0x4Bu: if (extended_out) *extended_out = true; return 0x49u; /* PageUp */
    case 0x4Cu: if (extended_out) *extended_out = true; return 0x53u; /* Delete */
    case 0x4Du: if (extended_out) *extended_out = true; return 0x4Fu; /* End */
    case 0x4Eu: if (extended_out) *extended_out = true; return 0x51u; /* PageDown */
    case 0x4Fu: if (extended_out) *extended_out = true; return 0x4Du; /* Right */
    case 0x50u: if (extended_out) *extended_out = true; return 0x4Bu; /* Left */
    case 0x51u: if (extended_out) *extended_out = true; return 0x50u; /* Down */
    case 0x52u: if (extended_out) *extended_out = true; return 0x48u; /* Up */
    case 0x54u: if (extended_out) *extended_out = true; return 0x35u; /* KP Slash */
    case 0x58u: if (extended_out) *extended_out = true; return 0x1Cu; /* KP Enter */
    case 0xE3u: if (extended_out) *extended_out = true; return 0x5Bu; /* Left Win */
    case 0xE4u: if (extended_out) *extended_out = true; return 0x1Du; /* Right Ctrl */
    case 0xE6u: if (extended_out) *extended_out = true; return 0x38u; /* Right Alt */
    case 0xE7u: if (extended_out) *extended_out = true; return 0x5Cu; /* Right Win */
    case 0x46u: if (extended_out) *extended_out = true; return 0x37u; /* PrintScreen */
    case 0x48u: return 0x45u; /* Pause */
    default: {
        uint16_t ev = rosie_hid_to_linux_evdev(hid);
        return (ev > 0u && ev <= 0x58u) ? ev : 0u;
    }
    }
}

uint16_t rosie_hid_to_macos_keycode(uint16_t hid) {
    /* Canonical Carbon HIToolbox Events.h kVK_* values (zero Apple SDK headers!) */
    static const uint16_t k_mac_letters[26] = {
        0x00, 0x0B, 0x08, 0x02, 0x0E, 0x03, 0x05, 0x04, 0x22, 0x26, 0x28, 0x25, 0x2E, /* A..M */
        0x2D, 0x1F, 0x23, 0x0C, 0x0F, 0x01, 0x11, 0x20, 0x09, 0x0D, 0x07, 0x10, 0x06  /* N..Z */
    };
    static const uint16_t k_mac_digits[10] = {
        0x12, 0x13, 0x14, 0x15, 0x17, 0x16, 0x1A, 0x1C, 0x19, 0x1D /* 1..9, 0 */
    };
    if (hid >= 0x04u && hid <= 0x1Du) return k_mac_letters[hid - 0x04u];
    if (hid >= 0x1Eu && hid <= 0x27u) return k_mac_digits[hid - 0x1Eu];
    switch (hid) {
    case 0x28u: return 0x24u; /* Return */
    case 0x29u: return 0x35u; /* Escape */
    case 0x2Au: return 0x33u; /* Delete/Bksp */
    case 0x2Bu: return 0x30u; /* Tab */
    case 0x2Cu: return 0x31u; /* Space */
    case 0x2Du: return 0x1Bu; /* Minus */
    case 0x2Eu: return 0x18u; /* Equal */
    case 0x2Fu: return 0x21u; /* LeftBracket */
    case 0x30u: return 0x1Eu; /* RightBracket */
    case 0x31u: return 0x2Au; /* Backslash */
    case 0x33u: return 0x29u; /* Semicolon */
    case 0x34u: return 0x27u; /* Quote */
    case 0x35u: return 0x32u; /* Grave */
    case 0x36u: return 0x2Bu; /* Comma */
    case 0x37u: return 0x2Fu; /* Period */
    case 0x38u: return 0x2Cu; /* Slash */
    case 0x39u: return 0x39u; /* CapsLock */
    case 0x3Au: return 0x7Au; /* F1 */
    case 0x3Bu: return 0x78u; /* F2 */
    case 0x3Cu: return 0x63u; /* F3 */
    case 0x3Du: return 0x76u; /* F4 */
    case 0x3Eu: return 0x60u; /* F5 */
    case 0x3Fu: return 0x61u; /* F6 */
    case 0x40u: return 0x62u; /* F7 */
    case 0x41u: return 0x64u; /* F8 */
    case 0x42u: return 0x65u; /* F9 */
    case 0x43u: return 0x6Du; /* F10 */
    case 0x44u: return 0x67u; /* F11 */
    case 0x45u: return 0x6Fu; /* F12 */
    case 0x4Au: return 0x73u; /* Home */
    case 0x4Bu: return 0x74u; /* PageUp */
    case 0x4Cu: return 0x75u; /* ForwardDelete */
    case 0x4Du: return 0x77u; /* End */
    case 0x4Eu: return 0x79u; /* PageDown */
    case 0x4Fu: return 0x7Cu; /* RightArrow */
    case 0x50u: return 0x7Bu; /* LeftArrow */
    case 0x51u: return 0x7Du; /* DownArrow */
    case 0x52u: return 0x7Eu; /* UpArrow */
    case 0xE0u: return 0x3Bu; /* Control */
    case 0xE1u: return 0x38u; /* Shift */
    case 0xE2u: return 0x3Au; /* Option */
    case 0xE3u: return 0x37u; /* Command */
    case 0xE4u: return 0x3Eu; /* RightControl */
    case 0xE5u: return 0x3Cu; /* RightShift */
    case 0xE6u: return 0x3Du; /* RightOption */
    case 0xE7u: return 0x36u; /* RightCommand */
    default:    return 0xFFFFu;
    }
}

/* ---------------- Dead-Man Safety State Tracker ---------------- */

void rosie_game_input_state_init(RosieGameInputState *st) {
    if (st) memset(st, 0, sizeof(*st));
}

static bool key_is_held(const RosieGameInputState *st, uint16_t hid) {
    if (hid > 0xFFu) return false;
    return (st->held_keys[hid >> 6] & (1ULL << (hid & 63u))) != 0ULL;
}

static void key_set_held(RosieGameInputState *st, uint16_t hid, bool held) {
    if (hid > 0xFFu) return;
    uint64_t bit = 1ULL << (hid & 63u);
    if (held) st->held_keys[hid >> 6] |= bit;
    else      st->held_keys[hid >> 6] &= ~bit;
}

static bool any_input_held(const RosieGameInputState *st) {
    if ((st->held_keys[0] | st->held_keys[1] | st->held_keys[2] | st->held_keys[3]) != 0ULL) {
        return true;
    }
    if (st->held_mouse_btns != 0u) return true;
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
        if (!st->pad_connected[i]) continue;
        const RosieGamepadReport *p = &st->pad_last[i];
        if (p->buttons != 0u || p->lx != 0 || p->ly != 0 || p->rx != 0 || p->ry != 0 ||
            p->lt != 0u || p->rt != 0u) {
            return true;
        }
    }
    return false;
}

bool rosie_game_input_apply_key(RosieGameInputState         *st,
                                const RosieGameInputBackend *be,
                                const RosieGameKeyEvent     *ev,
                                int64_t                      now_us) {
    if (!st || !ev || ev->hid_usage == 0u || ev->hid_usage > 0xFFu) return false;
    st->last_activity_us = now_us;
    bool was_held = key_is_held(st, ev->hid_usage);
    if (ev->pressed == was_held) {
        /* Suppress duplicate down (from 2x UDP redundancy or key-repeat) & spurious up! */
        return true;
    }
    key_set_held(st, ev->hid_usage, ev->pressed);
    if (be && be->send_key) {
        return be->send_key(be->ctx, ev->hid_usage, ev->pressed);
    }
    return true;
}

bool rosie_game_input_apply_rel_mouse(RosieGameInputState          *st,
                                      const RosieGameInputBackend  *be,
                                      const RosieGameRelMouseEvent *ev,
                                      int64_t                       now_us) {
    if (!st || !ev) return false;
    st->last_activity_us = now_us;
    uint8_t next_mask = (uint8_t)(ev->buttons_mask & 0x1Fu);
    uint8_t changed   = (uint8_t)(next_mask ^ st->held_mouse_btns);
    st->held_mouse_btns = next_mask;
    int16_t dx = clamp_rel(ev->dx);
    int16_t dy = clamp_rel(ev->dy);
    if (dx == 0 && dy == 0 && ev->wheel_x == 0 && ev->wheel_y == 0 && changed == 0u) {
        return true;
    }
    if (be && be->send_rel_mouse) {
        return be->send_rel_mouse(be->ctx, dx, dy, ev->wheel_x, ev->wheel_y, changed, next_mask);
    }
    return true;
}

bool rosie_game_input_apply_gamepad(RosieGameInputState         *st,
                                    const RosieGameInputBackend *be,
                                    const RosieGamepadReport    *rep,
                                    int64_t                      now_us) {
    if (!st || !rep || rep->pad_id >= ROSIE_GAMEPAD_MAX_PADS) return false;
    uint8_t id = rep->pad_id;
    if (st->pad_has_seq[id] && !seq_is_newer(rep->seq, st->pad_last_seq[id])) {
        /* Reject stale / out-of-order UDP gamepad report so sticks NEVER snap backwards! */
        return false;
    }
    st->pad_has_seq[id]   = true;
    st->pad_last_seq[id]  = rep->seq;
    st->pad_connected[id] = true;
    st->pad_last[id]      = *rep;
    st->last_activity_us  = now_us;
    if (be && be->send_gamepad) {
        return be->send_gamepad(be->ctx, rep);
    }
    return true;
}

void rosie_game_input_release_all(RosieGameInputState         *st,
                                  const RosieGameInputBackend *be,
                                  bool                         disconnect_pads) {
    if (!st) return;
    /* Release every held HID key cleanly */
    for (uint32_t w = 0u; w < 4u; w++) {
        uint64_t bits = st->held_keys[w];
        if (bits == 0ULL) continue;
        st->held_keys[w] = 0ULL;
        for (uint32_t b = 0u; b < 64u; b++) {
            if ((bits & (1ULL << b)) != 0ULL) {
                uint16_t hid = (uint16_t)(w * 64u + b);
                if (be && be->send_key) {
                    (void)be->send_key(be->ctx, hid, false);
                }
            }
        }
    }
    /* Release any held mouse buttons */
    if (st->held_mouse_btns != 0u) {
        uint8_t changed = st->held_mouse_btns;
        st->held_mouse_btns = 0u;
        if (be && be->send_rel_mouse) {
            (void)be->send_rel_mouse(be->ctx, 0, 0, 0, 0, changed, 0u);
        }
    }
    /* Neutralize (and optionally unplug) all active virtual gamepads */
    for (uint32_t i = 0u; i < ROSIE_GAMEPAD_MAX_PADS; i++) {
        if (!st->pad_connected[i]) continue;
        RosieGamepadReport neutral;
        memset(&neutral, 0, sizeof(neutral));
        neutral.pad_id   = (uint8_t)i;
        neutral.pad_kind = st->pad_last[i].pad_kind;
        neutral.seq      = st->pad_last_seq[i] + 1u;
        st->pad_last[i]  = neutral;
        if (be && be->send_gamepad) {
            (void)be->send_gamepad(be->ctx, &neutral);
        }
        if (disconnect_pads) {
            if (be && be->disconnect_gamepad) {
                be->disconnect_gamepad(be->ctx, (uint8_t)i);
            }
            st->pad_connected[i] = false;
            st->pad_has_seq[i]   = false;
            st->pad_last_seq[i]  = 0u;
        }
    }
}

bool rosie_game_input_check_watchdog(RosieGameInputState         *st,
                                     const RosieGameInputBackend *be,
                                     int64_t                      now_us,
                                     int64_t                      timeout_us) {
    if (!st || timeout_us <= 0LL) return false;
    if (!any_input_held(st)) return false;
    if (st->last_activity_us > 0LL && (now_us - st->last_activity_us) >= timeout_us) {
        rosie_game_input_release_all(st, be, false);
        return true;
    }
    return false;
}
