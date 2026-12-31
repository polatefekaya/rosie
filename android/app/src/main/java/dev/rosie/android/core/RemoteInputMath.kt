package dev.rosie.android.core

import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Pure-Kotlin portable remote-desktop math, stream presets, hardware keyboard mapper,
 * and agent activity log (ZERO Android imports — translates 1:1 to iOS SwiftUI!).
 */
enum class StreamResCap(val label: String, val maxDim: Int) {
    NATIVE("Native", 0),
    QHD("1440p", 2560),
    FHD("1080p", 1920),
    HD("720p", 1280),
}

enum class StreamScaleMode(val label: String) {
    FIT("Fit (Desktop)"),
    FILL("Fill (Tablet)"),
}

/**
 * Data-driven Open/Closed network profile table (1:1 mirror of `src/core/rosie_net_profile.{h,c}`).
 * Adding or tuning a network profile only requires adding an enum entry here and in `k_net_profiles[]`.
 */
enum class StreamNetProfile(
    val wireId: Int,
    val label: String,
    val badge: String,
    val subtitle: String,
    val enableArq: Boolean,
    val graceMs: Long,
) {
    LAN(
        wireId = 0,
        label = "LAN",
        badge = "LAN",
        subtitle = "Home Wi-Fi / Ethernet · Sub-15 ms, fast ARQ + high burst headroom",
        enableArq = true,
        graceMs = 24L,
    ),
    REMOTE_WIFI(
        wireId = 1,
        label = "Remote Wi-Fi",
        badge = "Remote",
        subtitle = "External Wi-Fi / Tailscale · Smooth upload pacing + extra RS-FEC, no late ARQ",
        enableArq = false,
        graceMs = 45L,
    ),
    CELLULAR(
        wireId = 2,
        label = "Hotspot / 5G",
        badge = "5G/Hotspot",
        subtitle = "Mobile hotspot / 4G / 5G · Compact IDRs + strong RS-FEC, zero bufferbloat",
        enableArq = false,
        graceMs = 70L,
    ),
    ;

    companion object {
        fun fromWireId(id: Int): StreamNetProfile = entries.firstOrNull { it.wireId == id } ?: LAN
    }
}

/**
 * Universal virtual display topology mode (1:1 mirror of `RosieDisplayMode` in `rosie_vdisplay.h`).
 */
enum class StreamDisplayMode(
    val wireId: Int,
    val label: String,
    val subtitle: String,
) {
    MIRROR_AUTO(
        wireId = 0,
        label = "Mirror / Auto",
        subtitle = "Streams your main monitor (auto-creates virtual display only when monitor is asleep)",
    ),
    EXTEND_RIGHT(
        wireId = 1,
        label = "2nd (Right)",
        subtitle = "Adds a virtual 2nd monitor to the right of your PC screen & streams only it",
    ),
    EXTEND_LEFT(
        wireId = 2,
        label = "2nd (Left)",
        subtitle = "Adds a virtual 2nd monitor to the left of your PC screen & streams only it",
    ),
    ;

    companion object {
        fun fromWireId(id: Int): StreamDisplayMode = entries.firstOrNull { it.wireId == id } ?: MIRROR_AUTO
    }
}

/**
 * Pure-Kotlin piecewise bitrate slider curve spanning `0.5 .. 500 Mbps`:
 *  - `0.0 .. 0.5` -> `0.5 .. 40 Mbps`  (0.5 Mbps precision for everyday Wi-Fi / WAN)
 *  - `0.5 .. 0.8` -> `40 .. 150 Mbps`  (5 Mbps steps for Wi-Fi 6 / 5 GHz LAN)
 *  - `0.8 .. 1.0` -> `150 .. 500 Mbps` (10 Mbps steps for Wi-Fi 6E / 7 near-lossless LAN)
 */
object BitrateSliderCurve {
    const val MIN_MBPS = 0.5f
    const val MAX_MBPS = 500.0f

    fun sliderToMbps(t: Float): Float {
        val x = t.coerceIn(0f, 1f)
        return when {
            x <= 0.5f -> {
                val raw = MIN_MBPS + (x / 0.5f) * (40.0f - MIN_MBPS)
                ((raw * 2f).roundToInt() / 2f).coerceIn(MIN_MBPS, 40.0f)
            }
            x <= 0.8f -> {
                val raw = 40.0f + ((x - 0.5f) / 0.3f) * (150.0f - 40.0f)
                (((raw / 5f).roundToInt()) * 5f).coerceIn(40.0f, 150.0f)
            }
            else -> {
                val raw = 150.0f + ((x - 0.8f) / 0.2f) * (MAX_MBPS - 150.0f)
                (((raw / 10f).roundToInt()) * 10f).coerceIn(150.0f, MAX_MBPS)
            }
        }
    }

    fun mbpsToSlider(mbps: Float): Float {
        val m = mbps.coerceIn(MIN_MBPS, MAX_MBPS)
        return when {
            m <= 40.0f -> ((m - MIN_MBPS) / (40.0f - MIN_MBPS)) * 0.5f
            m <= 150.0f -> 0.5f + ((m - 40.0f) / (150.0f - 40.0f)) * 0.3f
            else -> 0.8f + ((m - 150.0f) / (MAX_MBPS - 150.0f)) * 0.2f
        }.coerceIn(0f, 1f)
    }

    fun formatMbps(mbps: Float): String =
        if (mbps >= 40f) "${mbps.roundToInt()} Mbps" else "${"%.1f".format(mbps)} Mbps"
}

/**
 * Portable fine-grained Live Desktop stream settings (persisted on Android & 1:1 portable to iOS).
 * Defaults to **Native resolution @ 60 fps, 3–25 Mbps auto-adaptive** (adjustable up to 500 Mbps!).
 */
data class LiveStreamConfig(
    val resCap: StreamResCap = StreamResCap.NATIVE,
    val targetFps: Int = 60,
    val autoBitrate: Boolean = true,
    val minBitrateMbps: Float = 3.0f,
    val maxBitrateMbps: Float = 25.0f,
    val scaleMode: StreamScaleMode = StreamScaleMode.FIT,
    val hdr10Bit: Boolean = false,
    val keepScreenAwake: Boolean = true,
    val matchDeviceAspect: Boolean = true,
    val netProfile: StreamNetProfile = StreamNetProfile.LAN,
    val displayMode: StreamDisplayMode = StreamDisplayMode.MIRROR_AUTO,
    val framePacingMode: FramePacingMode = FramePacingMode.ULTRA_LOW,
    val multiSliceEncode: Boolean = true,
    val chroma444: Boolean = false,
) {
    fun normalized(): LiveStreamConfig {
        val fps = targetFps.coerceIn(15, 120)
        val maxMb = maxBitrateMbps.coerceIn(1.0f, BitrateSliderCurve.MAX_MBPS)
        val minMb = if (autoBitrate) minBitrateMbps.coerceIn(BitrateSliderCurve.MIN_MBPS, maxMb) else maxMb
        return copy(targetFps = fps, minBitrateMbps = minMb, maxBitrateMbps = maxMb)
    }

    val minBitrateKbps: Int get() = (normalized().minBitrateMbps * 1000f).roundToInt().coerceIn(500, 500_000)
    val maxBitrateKbps: Int get() = (normalized().maxBitrateMbps * 1000f).roundToInt().coerceIn(1000, 500_000)
    val jpegQuality: Int
        get() = when {
            maxBitrateMbps >= 18f -> 88
            maxBitrateMbps >= 10f -> 80
            maxBitrateMbps >= 5f -> 72
            else -> 60
        }
}

enum class ScreenPreset(
    val label: String,
    val maxDim: Int,
    val targetFps: Int,
    val quality: Int,
    val autoQuality: Boolean,
) {
    AUTO("Auto", 1920, 60, 76, true),
    ULTRA_LOW("Ultra Low", 1280, 60, 60, true),
    SHARP("Sharp", 2560, 45, 86, false),
}

enum class LiveOverlayStage {
    HIDDEN,
    TRIGGER_PILL,
    FULL_PANEL,
}

object LiveOverlayMachine {
    fun onThreeFingerTap(current: LiveOverlayStage): LiveOverlayStage = when (current) {
        LiveOverlayStage.HIDDEN -> LiveOverlayStage.TRIGGER_PILL
        LiveOverlayStage.TRIGGER_PILL, LiveOverlayStage.FULL_PANEL -> LiveOverlayStage.HIDDEN
    }

    fun onOpenControls(current: LiveOverlayStage): LiveOverlayStage = when (current) {
        LiveOverlayStage.HIDDEN, LiveOverlayStage.TRIGGER_PILL -> LiveOverlayStage.FULL_PANEL
        LiveOverlayStage.FULL_PANEL -> LiveOverlayStage.HIDDEN
    }

    fun onDismissScrim(): LiveOverlayStage = LiveOverlayStage.HIDDEN

    fun onSystemBack(current: LiveOverlayStage): Pair<LiveOverlayStage, Boolean> = when (current) {
        LiveOverlayStage.HIDDEN -> LiveOverlayStage.TRIGGER_PILL to false
        LiveOverlayStage.FULL_PANEL -> LiveOverlayStage.HIDDEN to false
        LiveOverlayStage.TRIGGER_PILL -> LiveOverlayStage.HIDDEN to true
    }
}

enum class ScreenCodecChoice(
    val label: String,
    val wireCodec: Int,
) {
    AUTO("Auto", 0),
    AV1("AV1", 4),
    HEVC("H.265", 3),
    H264("H.264", 2),
    JPEG("JPEG", 1),
}

enum class RemotePointerMode(val label: String) {
    DIRECT("Direct Touch"),
    TRACKPAD("Trackpad"),
}

data class NormPoint(val x: Int, val y: Int)

data class FittedRect(
    val left: Float,
    val top: Float,
    val width: Float,
    val height: Float,
)

data class AgentStepEntry(
    val seq: Int,
    val state: Int,
    val step: Int,
    val maxSteps: Int,
    val channel: String,
    val summary: String,
    val timestampMs: Long,
)

/**
 * Pure-Kotlin Bluetooth/USB Hardware Keyboard mapper (Android `KeyEvent.KEYCODE_*` -> VWP X11 key
 * combos & UTF-8 typing). Zero Android SDK imports so it runs in JVM unit tests and ports 1:1!
 */
sealed class MappedHardwareKey {
    data class Combo(val combo: String) : MappedHardwareKey()
    data class Text(val utf8: String) : MappedHardwareKey()
}

object HardwareKeyMapper {
    // Canonical Android KeyEvent constants (kept numeric to remain 100% pure-Kotlin/JVM)
    const val KEYCODE_ENTER = 66
    const val KEYCODE_NUMPAD_ENTER = 160
    const val KEYCODE_DEL = 67
    const val KEYCODE_FORWARD_DEL = 112
    const val KEYCODE_TAB = 61
    const val KEYCODE_ESCAPE = 111
    const val KEYCODE_SPACE = 62
    const val KEYCODE_DPAD_UP = 19
    const val KEYCODE_DPAD_DOWN = 20
    const val KEYCODE_DPAD_LEFT = 21
    const val KEYCODE_DPAD_RIGHT = 22
    const val KEYCODE_MOVE_HOME = 122
    const val KEYCODE_MOVE_END = 123
    const val KEYCODE_PAGE_UP = 92
    const val KEYCODE_PAGE_DOWN = 93
    const val KEYCODE_INSERT = 124
    const val KEYCODE_F1 = 131
    const val KEYCODE_F12 = 142
    const val KEYCODE_A = 29
    const val KEYCODE_Z = 54
    const val KEYCODE_0 = 7
    const val KEYCODE_9 = 16

    fun mapKey(
        keyCode: Int,
        unicodeChar: Int,
        ctrl: Boolean = false,
        alt: Boolean = false,
        shift: Boolean = false,
        meta: Boolean = false,
    ): MappedHardwareKey? {
        val special = when (keyCode) {
            KEYCODE_ENTER, KEYCODE_NUMPAD_ENTER -> "Return"
            KEYCODE_DEL -> "BackSpace"
            KEYCODE_FORWARD_DEL -> "Delete"
            KEYCODE_TAB -> "Tab"
            KEYCODE_ESCAPE -> "Escape"
            KEYCODE_DPAD_UP -> "Up"
            KEYCODE_DPAD_DOWN -> "Down"
            KEYCODE_DPAD_LEFT -> "Left"
            KEYCODE_DPAD_RIGHT -> "Right"
            KEYCODE_MOVE_HOME -> "Home"
            KEYCODE_MOVE_END -> "End"
            KEYCODE_PAGE_UP -> "Page_Up"
            KEYCODE_PAGE_DOWN -> "Page_Down"
            KEYCODE_INSERT -> "Insert"
            in KEYCODE_F1..KEYCODE_F12 -> "F${keyCode - KEYCODE_F1 + 1}"
            else -> null
        }

        if (special != null) {
            return MappedHardwareKey.Combo(prefixModifiers(special, ctrl, alt, shift, meta))
        }

        if (ctrl || alt || meta) {
            val baseKey = when (keyCode) {
                KEYCODE_SPACE -> "space"
                in KEYCODE_A..KEYCODE_Z -> ('a' + (keyCode - KEYCODE_A)).toString()
                in KEYCODE_0..KEYCODE_9 -> ('0' + (keyCode - KEYCODE_0)).toString()
                else -> if (unicodeChar in 33..126) unicodeChar.toChar().lowercaseChar().toString() else null
            } ?: return null
            return MappedHardwareKey.Combo(prefixModifiers(baseKey, ctrl, alt, shift, meta))
        }

        if (keyCode == KEYCODE_SPACE) return MappedHardwareKey.Text(" ")
        if (unicodeChar >= 32 && unicodeChar != 127) {
            return MappedHardwareKey.Text(String(Character.toChars(unicodeChar)))
        }
        return null
    }

    private fun prefixModifiers(
        key: String,
        ctrl: Boolean,
        alt: Boolean,
        shift: Boolean,
        meta: Boolean,
    ): String {
        val sb = StringBuilder()
        if (ctrl) sb.append("Ctrl+")
        if (alt) sb.append("Alt+")
        if (meta) sb.append("Super+")
        if (shift) sb.append("Shift+")
        sb.append(key)
        return sb.toString()
    }
}

object RemoteInputMath {

    /**
     * Minimum allowed pinch zoom for the active scaling mode:
     *  - `Fit` mode: `1.0f` (entire desktop already visible)
     *  - `Fill` mode: `min(sx, sy) / max(sx, sy)` (e.g. `~0.90f` for 16:9 on 16:10 tablet) so users
     *    can smoothly pinch-zoom out from edge-to-edge Fill to inspect cropped edges anytime!
     */
    fun minZoomFor(
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        fillMode: Boolean,
    ): Float {
        if (!fillMode || viewW <= 1f || viewH <= 1f || streamW <= 0 || streamH <= 0) return 1f
        val sx = viewW / streamW.toFloat()
        val sy = viewH / streamH.toFloat()
        val hi = max(sx, sy)
        if (hi <= 0f) return 1f
        return (min(sx, sy) / hi).coerceIn(0.5f, 1f)
    }

    /**
     * Sampling-rate-independent two-finger pinch lock detector (works identically at 60/120/240 Hz
     * unbuffered touch dispatch where per-event `calculateZoom()` deltas are < 0.005!).
     */
    fun shouldLockPinch(initialSpanPx: Float, currentSpanPx: Float): Boolean {
        if (initialSpanPx <= 1f || currentSpanPx <= 1f) return false
        val ratioDelta = kotlin.math.abs((currentSpanPx / initialSpanPx) - 1f)
        val pxDelta = kotlin.math.abs(currentSpanPx - initialSpanPx)
        return ratioDelta > 0.055f || pxDelta > 20f
    }

    /**
     * Compute the exact aspect-fit (`fillMode = false`) or edge-to-edge fill (`fillMode = true`)
     * rectangle of a `streamW x streamH` video inside a `viewW x viewH` viewport, accounting for
     * local pinch `zoom` and `panX/panY`.
     */
    fun fittedRect(
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float = 1f,
        panX: Float = 0f,
        panY: Float = 0f,
        fillMode: Boolean = false,
    ): FittedRect? {
        if (viewW <= 1f || viewH <= 1f || streamW <= 0 || streamH <= 0) return null
        val minZ = minZoomFor(viewW, viewH, streamW, streamH, fillMode)
        val z = zoom.coerceIn(minZ, 4f)
        val sx = viewW / streamW.toFloat()
        val sy = viewH / streamH.toFloat()
        val scale = (if (fillMode) max(sx, sy) else min(sx, sy)) * z
        val rw = streamW * scale
        val rh = streamH * scale
        val cx = viewW * 0.5f + panX
        val cy = viewH * 0.5f + panY
        return FittedRect(
            left = cx - rw * 0.5f,
            top = cy - rh * 0.5f,
            width = rw,
            height = rh,
        )
    }

    fun clampPan(
        panX: Float,
        panY: Float,
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float,
        fillMode: Boolean = false,
    ): Pair<Float, Float> {
        val base = fittedRect(viewW, viewH, streamW, streamH, zoom = zoom, panX = 0f, panY = 0f, fillMode = fillMode)
            ?: return Pair(0f, 0f)
        val maxX = ((base.width - viewW) * 0.5f).coerceAtLeast(0f)
        val maxY = ((base.height - viewH) * 0.5f).coerceAtLeast(0f)
        return Pair(panX.coerceIn(-maxX, maxX), panY.coerceIn(-maxY, maxY))
    }

    fun viewToNorm(
        touchX: Float,
        touchY: Float,
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float = 1f,
        panX: Float = 0f,
        panY: Float = 0f,
        clampToEdges: Boolean = false,
        fillMode: Boolean = false,
    ): NormPoint? {
        val rect = fittedRect(viewW, viewH, streamW, streamH, zoom, panX, panY, fillMode) ?: return null
        if (rect.width <= 1f || rect.height <= 1f) return null
        val u = (touchX - rect.left) / rect.width
        val v = (touchY - rect.top) / rect.height
        if (!clampToEdges && (u < 0f || u > 1f || v < 0f || v > 1f)) return null
        val xn = (u.coerceIn(0f, 1f) * 10000f).roundToInt().coerceIn(0, 10000)
        val yn = (v.coerceIn(0f, 1f) * 10000f).roundToInt().coerceIn(0, 10000)
        return NormPoint(xn, yn)
    }

    fun normToView(
        xNorm: Int,
        yNorm: Int,
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float = 1f,
        panX: Float = 0f,
        panY: Float = 0f,
        fillMode: Boolean = false,
    ): Pair<Float, Float>? {
        val rect = fittedRect(viewW, viewH, streamW, streamH, zoom, panX, panY, fillMode) ?: return null
        val u = xNorm.coerceIn(0, 10000) / 10000f
        val v = yNorm.coerceIn(0, 10000) / 10000f
        return Pair(rect.left + u * rect.width, rect.top + v * rect.height)
    }

    fun trackpadStep(
        curXNorm: Int,
        curYNorm: Int,
        dragDxPx: Float,
        dragDyPx: Float,
        viewW: Float,
        viewH: Float,
        sensitivity: Float = 1.35f,
    ): NormPoint {
        if (viewW <= 1f || viewH <= 1f) return NormPoint(curXNorm.coerceIn(0, 10000), curYNorm.coerceIn(0, 10000))
        val speed = hypot(dragDxPx.toDouble(), dragDyPx.toDouble()).toFloat()
        val accel = (1f + (speed / 28f).coerceAtMost(1.25f)) * sensitivity.coerceIn(0.4f, 3.0f)
        val nx = (curXNorm + (dragDxPx / viewW) * 10000f * accel).roundToInt().coerceIn(0, 10000)
        val ny = (curYNorm + (dragDyPx / viewH) * 10000f * accel).roundToInt().coerceIn(0, 10000)
        return NormPoint(nx, ny)
    }

    fun appendStepLog(
        existing: List<AgentStepEntry>,
        state: Int,
        step: Int,
        maxSteps: Int,
        channel: String,
        statusLine: String,
        nowMs: Long,
        maxEntries: Int = 24,
    ): List<AgentStepEntry> {
        val text = statusLine.trim()
        if (text.isEmpty()) return existing
        val last = existing.lastOrNull()
        if (last != null && last.state == state && last.step == step && last.summary == text) {
            return existing
        }
        val nextSeq = (last?.seq ?: 0) + 1
        val item = AgentStepEntry(
            seq = nextSeq,
            state = state,
            step = step,
            maxSteps = maxSteps,
            channel = channel,
            summary = text,
            timestampMs = nowMs,
        )
        val combined = existing + item
        return if (combined.size > maxEntries) combined.takeLast(maxEntries) else combined
    }
}
