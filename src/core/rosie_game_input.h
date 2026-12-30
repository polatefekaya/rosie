/* Pure C17 Universal Gaming Input Core (`src/core/rosie_game_input.{h,c}`).
 *
 * ZERO OS headers — compiles identically across Linux, Windows, macOS, and ASan/UBSan tests.
 * Provides:
 *   - Compact binary codecs for raw HID KEY_DOWN/KEY_UP, unbuffered FPS relative mouse deltas,
 *     multi-controller Xbox 360 / DualShock 4 gamepad reports, and bidirectional haptic rumble.
 *   - Universal USB HID Usage Page 0x07 -> Linux evdev / Windows Set-1 scancode / macOS CGKeyCode
 *     translation tables.
 *   - `RosieGameInputState`: stuck-key-proof 256-bit held-key tracker, out-of-order sequence filter,
 *     and 1.5s dead-man auto-release watchdog if Wi-Fi drops mid-action.
 *   - Narrow SOLID `RosieGameInputBackend` vtable implemented per OS (`uinput` on Linux,
 *     `SendInput` + runtime `ViGEmClient.dll` on Windows, future `CGEvent`/`IOHIDUserDevice` on macOS).
 */
#ifndef ROSIE_CORE_GAME_INPUT_H
#define ROSIE_CORE_GAME_INPUT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_GAMEPAD_MAX_PADS     4u
#define ROSIE_GAME_KEY_WIRE_BYTES  8u
#define ROSIE_GAME_MSE_WIRE_BYTES  11u
#define ROSIE_GAME_PAD_WIRE_BYTES  20u
#define ROSIE_GAME_RMB_WIRE_BYTES  8u
#define ROSIE_GAME_REL_CLAMP       4096

/* Mouse button bitmask (matches USB HID / Linux / Windows / Android) */
#define ROSIE_MBTN_LEFT    (1u << 0)
#define ROSIE_MBTN_MIDDLE  (1u << 1)
#define ROSIE_MBTN_RIGHT   (1u << 2)
#define ROSIE_MBTN_BACK    (1u << 3)
#define ROSIE_MBTN_FORWARD (1u << 4)

/* Canonical XInput / Xbox 360 / DualShock 4 gamepad button bitmask */
#define ROSIE_PAD_DPAD_UP    (1u << 0)
#define ROSIE_PAD_DPAD_DOWN  (1u << 1)
#define ROSIE_PAD_DPAD_LEFT  (1u << 2)
#define ROSIE_PAD_DPAD_RIGHT (1u << 3)
#define ROSIE_PAD_START      (1u << 4)
#define ROSIE_PAD_BACK       (1u << 5)
#define ROSIE_PAD_L3         (1u << 6)
#define ROSIE_PAD_R3         (1u << 7)
#define ROSIE_PAD_LB         (1u << 8)
#define ROSIE_PAD_RB         (1u << 9)
#define ROSIE_PAD_GUIDE      (1u << 10)
#define ROSIE_PAD_A          (1u << 12) /* Cross on PS */
#define ROSIE_PAD_B          (1u << 13) /* Circle on PS */
#define ROSIE_PAD_X          (1u << 14) /* Square on PS */
#define ROSIE_PAD_Y          (1u << 15) /* Triangle on PS */

typedef enum {
    ROSIE_PAD_KIND_XBOX360 = 0,
    ROSIE_PAD_KIND_DS4     = 1,
} RosieGamepadKind;

typedef struct {
    uint32_t seq;
    uint16_t hid_usage; /* USB HID Usage Page 0x07 (0x04..0xE7) */
    bool     pressed;
    uint8_t  flags;
} RosieGameKeyEvent;

typedef struct {
    uint32_t seq;
    int16_t  dx;
    int16_t  dy;
    int8_t   wheel_x;
    int8_t   wheel_y;
    uint8_t  buttons_mask; /* ROSIE_MBTN_* */
} RosieGameRelMouseEvent;

typedef struct {
    uint32_t seq;
    uint8_t  pad_id;       /* 0..ROSIE_GAMEPAD_MAX_PADS-1 */
    uint8_t  pad_kind;     /* RosieGamepadKind */
    uint16_t buttons;      /* ROSIE_PAD_* */
    int16_t  lx;           /* -32768..32767 (left stick X) */
    int16_t  ly;           /* -32768..32767 (left stick Y, +up or standard axis) */
    int16_t  rx;           /* -32768..32767 (right stick X) */
    int16_t  ry;           /* -32768..32767 (right stick Y) */
    uint8_t  lt;           /* 0..255 left trigger */
    uint8_t  rt;           /* 0..255 right trigger */
} RosieGamepadReport;

typedef struct {
    uint8_t  pad_id;       /* 0..3 */
    uint8_t  flags;
    uint16_t low_freq;     /* 0..65535 heavy motor */
    uint16_t high_freq;    /* 0..65535 light motor */
    uint16_t duration_ms;  /* 0..5000 (0 = stop) */
} RosieRumbleMsg;

typedef void (*RosieRumbleCb)(const RosieRumbleMsg *rumble, void *userdata);

/* Narrow SOLID OS Backend Vtable (Dependency Inversion Principle). */
typedef struct {
    const char *name;
    bool (*send_key)(void *ctx, uint16_t hid_usage, bool pressed);
    bool (*send_rel_mouse)(void *ctx, int16_t dx, int16_t dy,
                           int8_t wheel_x, int8_t wheel_y,
                           uint8_t btn_changed, uint8_t btn_mask);
    bool (*send_gamepad)(void *ctx, const RosieGamepadReport *report);
    void (*disconnect_gamepad)(void *ctx, uint8_t pad_id);
    void (*set_rumble_cb)(void *ctx, RosieRumbleCb cb, void *userdata);
    void *ctx;
} RosieGameInputBackend;

/* Per-client dead-man safety & deduplication state (owned by server/session). */
typedef struct {
    uint64_t           held_keys[4];                 /* 256-bit bitmap of held HID usages */
    uint8_t            held_mouse_btns;              /* ROSIE_MBTN_* */
    bool               pad_connected[ROSIE_GAMEPAD_MAX_PADS];
    uint32_t           pad_last_seq[ROSIE_GAMEPAD_MAX_PADS];
    bool               pad_has_seq[ROSIE_GAMEPAD_MAX_PADS];
    RosieGamepadReport pad_last[ROSIE_GAMEPAD_MAX_PADS];
    int64_t            last_activity_us;
} RosieGameInputState;

/* ---------- Wire Codecs (strict bounds checking; reject malformed/truncated payloads) ---------- */

bool rosie_game_encode_key(const RosieGameKeyEvent *ev, uint8_t out[ROSIE_GAME_KEY_WIRE_BYTES]);
bool rosie_game_decode_key(const uint8_t *buf, size_t len, RosieGameKeyEvent *out);

bool rosie_game_encode_rel_mouse(const RosieGameRelMouseEvent *ev,
                                 uint8_t out[ROSIE_GAME_MSE_WIRE_BYTES]);
bool rosie_game_decode_rel_mouse(const uint8_t *buf, size_t len, RosieGameRelMouseEvent *out);

bool rosie_game_encode_gamepad(const RosieGamepadReport *rep,
                               uint8_t out[ROSIE_GAME_PAD_WIRE_BYTES]);
bool rosie_game_decode_gamepad(const uint8_t *buf, size_t len, RosieGamepadReport *out);

bool rosie_game_encode_rumble(const RosieRumbleMsg *rmb, uint8_t out[ROSIE_GAME_RMB_WIRE_BYTES]);
bool rosie_game_decode_rumble(const uint8_t *buf, size_t len, RosieRumbleMsg *out);

/* ---------- Universal USB HID Page 0x07 -> OS Scancode Translators ---------- */

/* Returns Linux input-event-codes KEY_* (0 if unknown / unmapped). */
uint16_t rosie_hid_to_linux_evdev(uint16_t hid_usage);

/* Returns Windows IBM PC Set-1 hardware scancode (0 if unknown); sets `*extended_out` for E0 keys. */
uint16_t rosie_hid_to_win_scancode(uint16_t hid_usage, bool *extended_out);

/* Returns macOS Carbon/CoreGraphics CGKeyCode (0xFFFF if unknown). */
uint16_t rosie_hid_to_macos_keycode(uint16_t hid_usage);

/* ---------- Stateful Safe Dispatcher & Dead-Man Auto-Release ---------- */

void rosie_game_input_state_init(RosieGameInputState *st);

bool rosie_game_input_apply_key(RosieGameInputState         *st,
                                const RosieGameInputBackend *be,
                                const RosieGameKeyEvent     *ev,
                                int64_t                      now_us);

bool rosie_game_input_apply_rel_mouse(RosieGameInputState          *st,
                                      const RosieGameInputBackend  *be,
                                      const RosieGameRelMouseEvent *ev,
                                      int64_t                       now_us);

bool rosie_game_input_apply_gamepad(RosieGameInputState         *st,
                                    const RosieGameInputBackend *be,
                                    const RosieGamepadReport    *rep,
                                    int64_t                      now_us);

/* Immediately release all held keys, mouse buttons, and zero/disconnect active gamepads.
 * Safe to call multiple times or with `be == NULL`. */
void rosie_game_input_release_all(RosieGameInputState         *st,
                                  const RosieGameInputBackend *be,
                                  bool                         disconnect_pads);

/* Returns true iff any key/button/gamepad was stuck beyond `timeout_us` and auto-released. */
bool rosie_game_input_check_watchdog(RosieGameInputState         *st,
                                     const RosieGameInputBackend *be,
                                     int64_t                      now_us,
                                     int64_t                      timeout_us);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_GAME_INPUT_H */
