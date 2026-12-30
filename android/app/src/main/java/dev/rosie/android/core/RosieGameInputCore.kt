package dev.rosie.android.core

import kotlin.math.abs
import kotlin.math.roundToInt

/**
 * Pure-Kotlin Universal Gaming Input Core (ZERO Android SDK imports — translates 1:1 to iOS!).
 *
 * Mirrors `src/core/rosie_game_input.{h,c}` bit-for-bit:
 *  - `HidKeyMapper`: Android `KeyEvent.KEYCODE_*` -> canonical USB HID Usage Page 0x07 (`0x04..0xE7`).
 *  - `GamepadMapper`: multi-controller Xbox 360 / DualShock 4 / DualSense / Switch Pro button +
 *    deadzone-compensated analog stick & trigger mapping + rumble motor amplitude helpers.
 */
object HidKeyMapper {
    // Canonical Android KeyEvent numeric constants (pure JVM — zero android.view import!)
    const val KEYCODE_0 = 7
    const val KEYCODE_9 = 16
    const val KEYCODE_DPAD_UP = 19
    const val KEYCODE_DPAD_DOWN = 20
    const val KEYCODE_DPAD_LEFT = 21
    const val KEYCODE_DPAD_RIGHT = 22
    const val KEYCODE_A = 29
    const val KEYCODE_Z = 54
    const val KEYCODE_COMMA = 55
    const val KEYCODE_PERIOD = 56
    const val KEYCODE_ALT_LEFT = 57
    const val KEYCODE_ALT_RIGHT = 58
    const val KEYCODE_SHIFT_LEFT = 59
    const val KEYCODE_SHIFT_RIGHT = 60
    const val KEYCODE_TAB = 61
    const val KEYCODE_SPACE = 62
    const val KEYCODE_ENTER = 66
    const val KEYCODE_DEL = 67
    const val KEYCODE_GRAVE = 68
    const val KEYCODE_MINUS = 69
    const val KEYCODE_EQUALS = 70
    const val KEYCODE_LEFT_BRACKET = 71
    const val KEYCODE_RIGHT_BRACKET = 72
    const val KEYCODE_BACKSLASH = 73
    const val KEYCODE_SEMICOLON = 74
    const val KEYCODE_APOSTROPHE = 75
    const val KEYCODE_SLASH = 76
    const val KEYCODE_ESCAPE = 111
    const val KEYCODE_FORWARD_DEL = 112
    const val KEYCODE_CTRL_LEFT = 113
    const val KEYCODE_CTRL_RIGHT = 114
    const val KEYCODE_CAPS_LOCK = 115
    const val KEYCODE_SCROLL_LOCK = 116
    const val KEYCODE_META_LEFT = 117
    const val KEYCODE_META_RIGHT = 118
    const val KEYCODE_SYSRQ = 120
    const val KEYCODE_BREAK = 121
    const val KEYCODE_MOVE_HOME = 122
    const val KEYCODE_MOVE_END = 123
    const val KEYCODE_INSERT = 124
    const val KEYCODE_PAGE_UP = 92
    const val KEYCODE_PAGE_DOWN = 93
    const val KEYCODE_F1 = 131
    const val KEYCODE_F12 = 142
    const val KEYCODE_NUM_LOCK = 143
    const val KEYCODE_NUMPAD_0 = 144
    const val KEYCODE_NUMPAD_9 = 153
    const val KEYCODE_NUMPAD_DIVIDE = 154
    const val KEYCODE_NUMPAD_MULTIPLY = 155
    const val KEYCODE_NUMPAD_SUBTRACT = 156
    const val KEYCODE_NUMPAD_ADD = 157
    const val KEYCODE_NUMPAD_DOT = 158
    const val KEYCODE_NUMPAD_ENTER = 160

    /** Map Android KeyCode -> USB HID Usage Page 0x07 (returns 0 if unmapped). */
    fun androidKeyCodeToHid(keyCode: Int): Int = when (keyCode) {
        in KEYCODE_A..KEYCODE_Z -> 0x04 + (keyCode - KEYCODE_A)
        KEYCODE_0 -> 0x27
        in (KEYCODE_0 + 1)..KEYCODE_9 -> 0x1E + (keyCode - (KEYCODE_0 + 1))
        KEYCODE_ENTER -> 0x28
        KEYCODE_ESCAPE -> 0x29
        KEYCODE_DEL -> 0x2A
        KEYCODE_TAB -> 0x2B
        KEYCODE_SPACE -> 0x2C
        KEYCODE_MINUS -> 0x2D
        KEYCODE_EQUALS -> 0x2E
        KEYCODE_LEFT_BRACKET -> 0x2F
        KEYCODE_RIGHT_BRACKET -> 0x30
        KEYCODE_BACKSLASH -> 0x31
        KEYCODE_SEMICOLON -> 0x33
        KEYCODE_APOSTROPHE -> 0x34
        KEYCODE_GRAVE -> 0x35
        KEYCODE_COMMA -> 0x36
        KEYCODE_PERIOD -> 0x37
        KEYCODE_SLASH -> 0x38
        KEYCODE_CAPS_LOCK -> 0x39
        in KEYCODE_F1..KEYCODE_F12 -> 0x3A + (keyCode - KEYCODE_F1)
        KEYCODE_SYSRQ -> 0x46
        KEYCODE_SCROLL_LOCK -> 0x47
        KEYCODE_BREAK -> 0x48
        KEYCODE_INSERT -> 0x49
        KEYCODE_MOVE_HOME -> 0x4A
        KEYCODE_PAGE_UP -> 0x4B
        KEYCODE_FORWARD_DEL -> 0x4C
        KEYCODE_MOVE_END -> 0x4D
        KEYCODE_PAGE_DOWN -> 0x4E
        KEYCODE_DPAD_RIGHT -> 0x4F
        KEYCODE_DPAD_LEFT -> 0x50
        KEYCODE_DPAD_DOWN -> 0x51
        KEYCODE_DPAD_UP -> 0x52
        KEYCODE_NUM_LOCK -> 0x53
        KEYCODE_NUMPAD_DIVIDE -> 0x54
        KEYCODE_NUMPAD_MULTIPLY -> 0x55
        KEYCODE_NUMPAD_SUBTRACT -> 0x56
        KEYCODE_NUMPAD_ADD -> 0x57
        KEYCODE_NUMPAD_ENTER -> 0x58
        in (KEYCODE_NUMPAD_0 + 1)..KEYCODE_NUMPAD_9 -> 0x59 + (keyCode - (KEYCODE_NUMPAD_0 + 1))
        KEYCODE_NUMPAD_0 -> 0x62
        KEYCODE_NUMPAD_DOT -> 0x63
        KEYCODE_CTRL_LEFT -> 0xE0
        KEYCODE_SHIFT_LEFT -> 0xE1
        KEYCODE_ALT_LEFT -> 0xE2
        KEYCODE_META_LEFT -> 0xE3
        KEYCODE_CTRL_RIGHT -> 0xE4
        KEYCODE_SHIFT_RIGHT -> 0xE5
        KEYCODE_ALT_RIGHT -> 0xE6
        KEYCODE_META_RIGHT -> 0xE7
        else -> 0
    }
}

data class GamepadState(
    val padId: Int = 0,
    val padKind: Int = GamepadMapper.PAD_KIND_XBOX360,
    val buttons: Int = 0,
    val lx: Int = 0,
    val ly: Int = 0,
    val rx: Int = 0,
    val ry: Int = 0,
    val lt: Int = 0,
    val rt: Int = 0,
)

data class GameRumbleMsg(
    val padId: Int,
    val lowFreq: Int,
    val highFreq: Int,
    val durationMs: Int,
)

object GamepadMapper {
    const val MAX_PADS: Int = 4
    const val PAD_KIND_XBOX360: Int = 0
    const val PAD_KIND_DS4: Int = 1

    const val PAD_DPAD_UP: Int = 1 shl 0
    const val PAD_DPAD_DOWN: Int = 1 shl 1
    const val PAD_DPAD_LEFT: Int = 1 shl 2
    const val PAD_DPAD_RIGHT: Int = 1 shl 3
    const val PAD_START: Int = 1 shl 4
    const val PAD_BACK: Int = 1 shl 5
    const val PAD_L3: Int = 1 shl 6
    const val PAD_R3: Int = 1 shl 7
    const val PAD_LB: Int = 1 shl 8
    const val PAD_RB: Int = 1 shl 9
    const val PAD_GUIDE: Int = 1 shl 10
    const val PAD_A: Int = 1 shl 12
    const val PAD_B: Int = 1 shl 13
    const val PAD_X: Int = 1 shl 14
    const val PAD_Y: Int = 1 shl 15

    // Canonical Android KeyEvent gamepad button codes (pure JVM)
    const val KEYCODE_BUTTON_A = 96
    const val KEYCODE_BUTTON_B = 97
    const val KEYCODE_BUTTON_X = 99
    const val KEYCODE_BUTTON_Y = 100
    const val KEYCODE_BUTTON_L1 = 102
    const val KEYCODE_BUTTON_R1 = 103
    const val KEYCODE_BUTTON_L2 = 104
    const val KEYCODE_BUTTON_R2 = 105
    const val KEYCODE_BUTTON_THUMBL = 106
    const val KEYCODE_BUTTON_THUMBR = 107
    const val KEYCODE_BUTTON_START = 108
    const val KEYCODE_BUTTON_SELECT = 109
    const val KEYCODE_BUTTON_MODE = 110

    fun detectPadKind(deviceName: String, vendorId: Int = 0): Int {
        if (vendorId == 0x054C) return PAD_KIND_DS4
        val n = deviceName.lowercase()
        return if (n.contains("dualsense") || n.contains("dualshock") ||
            n.contains("playstation") || n.contains("ps4") || n.contains("ps5")
        ) {
            PAD_KIND_DS4
        } else {
            PAD_KIND_XBOX360
        }
    }

    fun mapButtonKeyCode(keyCode: Int): Int = when (keyCode) {
        KEYCODE_BUTTON_A -> PAD_A
        KEYCODE_BUTTON_B -> PAD_B
        KEYCODE_BUTTON_X -> PAD_X
        KEYCODE_BUTTON_Y -> PAD_Y
        KEYCODE_BUTTON_L1 -> PAD_LB
        KEYCODE_BUTTON_R1 -> PAD_RB
        KEYCODE_BUTTON_THUMBL -> PAD_L3
        KEYCODE_BUTTON_THUMBR -> PAD_R3
        KEYCODE_BUTTON_START -> PAD_START
        KEYCODE_BUTTON_SELECT -> PAD_BACK
        KEYCODE_BUTTON_MODE -> PAD_GUIDE
        HidKeyMapper.KEYCODE_DPAD_UP -> PAD_DPAD_UP
        HidKeyMapper.KEYCODE_DPAD_DOWN -> PAD_DPAD_DOWN
        HidKeyMapper.KEYCODE_DPAD_LEFT -> PAD_DPAD_LEFT
        HidKeyMapper.KEYCODE_DPAD_RIGHT -> PAD_DPAD_RIGHT
        else -> 0
    }

    /** Apply smooth deadzone compensation to an analog stick axis `[-1..1]` -> `[-32768..32767]`. */
    fun stickAxisToI16(raw: Float, deadzone: Float = 0.08f): Int {
        if (raw.isNaN() || raw.isInfinite()) return 0
        val clamped = raw.coerceIn(-1f, 1f)
        val dz = deadzone.coerceIn(0f, 0.45f)
        val mag = abs(clamped)
        if (mag <= dz) return 0
        val scaled = ((mag - dz) / (1f - dz)).coerceIn(0f, 1f)
        val signed = if (clamped < 0f) -scaled else scaled
        return (signed * 32767f).roundToInt().coerceIn(-32768, 32767)
    }

    /** Convert analog trigger `[0..1]` -> `[0..255]`, guarding NaN/Inf/out-of-range safely. */
    fun triggerAxisToU8(raw: Float): Int {
        if (raw.isNaN() || raw.isInfinite()) return 0
        return (raw.coerceIn(0f, 1f) * 255f).roundToInt().coerceIn(0, 255)
    }

    /** Combine dual-motor 16-bit rumble magnitudes into Android VibrationEffect amplitude `0..255`. */
    fun rumbleAmplitudeU8(lowFreq: Int, highFreq: Int): Int {
        val lo = lowFreq.coerceIn(0, 65535)
        val hi = highFreq.coerceIn(0, 65535)
        val peak = maxOf(lo, (hi * 85) / 100)
        if (peak <= 0) return 0
        return ((peak * 255) / 65535).coerceIn(1, 255)
    }
}
