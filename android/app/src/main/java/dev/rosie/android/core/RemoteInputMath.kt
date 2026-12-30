package dev.rosie.android.core

import kotlin.math.hypot
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Pure-Kotlin portable remote-desktop math, stream presets, and agent activity log
 * (ZERO Android imports — translates 1:1 to iOS SwiftUI!).
 */
enum class StreamResCap(val label: String, val maxDim: Int) {
    NATIVE("Native", 0),
    QHD("1440p", 2560),
    FHD("1080p", 1920),
    HD("720p", 1280),
}

/**
 * Portable fine-grained Live Desktop stream settings (persisted on Android & 1:1 portable to iOS).
 * Defaults to **Native resolution @ 60 fps, 3–14 Mbps auto-adaptive** so you never lose sharpness!
 */
data class LiveStreamConfig(
    val resCap: StreamResCap = StreamResCap.NATIVE,
    val targetFps: Int = 60,
    val autoBitrate: Boolean = true,
    val minBitrateMbps: Float = 3.0f,
    val maxBitrateMbps: Float = 14.0f,
) {
    fun normalized(): LiveStreamConfig {
        val fps = targetFps.coerceIn(15, 120)
        val maxMb = maxBitrateMbps.coerceIn(1.0f, 40.0f)
        val minMb = if (autoBitrate) minBitrateMbps.coerceIn(0.5f, maxMb) else maxMb
        return copy(targetFps = fps, minBitrateMbps = minMb, maxBitrateMbps = maxMb)
    }

    val minBitrateKbps: Int get() = (normalized().minBitrateMbps * 1000f).roundToInt().coerceIn(500, 40000)
    val maxBitrateKbps: Int get() = (normalized().maxBitrateMbps * 1000f).roundToInt().coerceIn(1000, 40000)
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

/**
 * Portable two-step immersive overlay state machine for full-screen Live Desktop (Option A):
 *  - `HIDDEN`       : 100% pure edge-to-edge desktop; zero chrome, zero accidental taps.
 *  - `TRIGGER_PILL` : Revealed by a deliberate 3-finger tap OR System Back gesture; shows top nav
 *                     bar + floating "Controls" button so a single tap expands the full shadowed deck.
 *  - `FULL_PANEL`   : Full shadowed scrim overlay displaying all tool rows & shortcut keys cleanly.
 */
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

    /**
     * System Back gesture safety net on full-screen Live Desktop:
     *  - `HIDDEN` -> reveals `TRIGGER_PILL` (returns `Pair(TRIGGER_PILL, false)` = consume Back)
     *  - `FULL_PANEL` -> collapses to `HIDDEN` (consume Back)
     *  - `TRIGGER_PILL` -> allows navigating back out of Desktop Control (`true`)
     */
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

object RemoteInputMath {

    /**
     * Compute the exact aspect-fit rectangle of a `streamW x streamH` video inside
     * a `viewW x viewH` viewport, accounting for local pinch `zoom >= 1f` and `panX/panY`.
     */
    fun fittedRect(
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float = 1f,
        panX: Float = 0f,
        panY: Float = 0f,
    ): FittedRect? {
        if (viewW <= 1f || viewH <= 1f || streamW <= 0 || streamH <= 0) return null
        val z = zoom.coerceIn(1f, 4f)
        val scale = min(viewW / streamW.toFloat(), viewH / streamH.toFloat()) * z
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

    /**
     * Clamp pan offset so zoomed content never drifts completely off-screen.
     */
    fun clampPan(
        panX: Float,
        panY: Float,
        viewW: Float,
        viewH: Float,
        streamW: Int,
        streamH: Int,
        zoom: Float,
    ): Pair<Float, Float> {
        val base = fittedRect(viewW, viewH, streamW, streamH, zoom = zoom, panX = 0f, panY = 0f)
            ?: return Pair(0f, 0f)
        val maxX = ((base.width - viewW) * 0.5f).coerceAtLeast(0f)
        val maxY = ((base.height - viewH) * 0.5f).coerceAtLeast(0f)
        return Pair(panX.coerceIn(-maxX, maxX), panY.coerceIn(-maxY, maxY))
    }

    /**
     * Inverse-map a viewport touch `(touchX, touchY)` to `0..10000` normalized desktop coordinates.
     * Returns `null` if the touch falls outside the active video rect (letterbox margins) unless
     * `clampToEdges = true`.
     */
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
    ): NormPoint? {
        val rect = fittedRect(viewW, viewH, streamW, streamH, zoom, panX, panY) ?: return null
        if (rect.width <= 1f || rect.height <= 1f) return null
        val u = (touchX - rect.left) / rect.width
        val v = (touchY - rect.top) / rect.height
        if (!clampToEdges && (u < 0f || u > 1f || v < 0f || v > 1f)) return null
        val xn = (u.coerceIn(0f, 1f) * 10000f).roundToInt().coerceIn(0, 10000)
        val yn = (v.coerceIn(0f, 1f) * 10000f).roundToInt().coerceIn(0, 10000)
        return NormPoint(xn, yn)
    }

    /**
     * Map `0..10000` normalized desktop coordinates back into viewport pixels (for cursor / ripple overlay).
     */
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
    ): Pair<Float, Float>? {
        val rect = fittedRect(viewW, viewH, streamW, streamH, zoom, panX, panY) ?: return null
        val u = xNorm.coerceIn(0, 10000) / 10000f
        val v = yNorm.coerceIn(0, 10000) / 10000f
        return Pair(rect.left + u * rect.width, rect.top + v * rect.height)
    }

    /**
     * Laptop-style relative trackpad cursor glide with subtle velocity acceleration so tiny
     * 1-pixel targets are easy to hit while fast swipes cross the whole monitor effortlessly.
     */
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

    /**
     * Append a deduplicated agent telemetry entry into a bounded ring (most recent last).
     */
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
