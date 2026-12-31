package dev.rosie.android.core

import kotlin.math.abs
import kotlin.math.roundToLong

/**
 * Pure-Kotlin Portable Frame Pacing & Native Refresh-Rate Mode Selector (ZERO Android imports —
 * translates 1:1 to iOS SwiftUI `CADisplayLink` / `CAMetalDisplayLink`).
 */
enum class FramePacingMode(
    val label: String,
    val subtitle: String,
) {
    ULTRA_LOW(
        label = "Ultra-Low",
        subtitle = "Zero artificial pacing delay · Immediate VPU-to-screen presentation for gaming",
    ),
    SMOOTH_VSYNC(
        label = "Smooth VSync",
        subtitle = "Locks frame timestamps to exact display VSync cadence for silky 120 Hz scrolling",
    ),
    ;

    companion object {
        fun fromName(name: String?): FramePacingMode =
            entries.firstOrNull { it.name == name } ?: ULTRA_LOW
    }
}

data class DisplayModeCandidate(
    val modeId: Int,
    val width: Int,
    val height: Int,
    val refreshRate: Float,
)

class FramePacerCore(initialRefreshHz: Float = 60f) {
    var refreshHz: Float = initialRefreshHz.coerceIn(30f, 240f)
        private set
    var vsyncPeriodNs: Long = (1_000_000_000.0 / refreshHz.toDouble()).roundToLong()
        private set

    private var lastScheduledNs: Long = 0L
    private var vsyncAnchorNs: Long = 0L
    var pacedFrames: Long = 0L
        private set
    var clampedLateFrames: Long = 0L
        private set

    fun setDisplayRefreshHz(hz: Float) {
        if (!hz.isFinite() || hz < 24f || hz > 360f) return
        refreshHz = hz.coerceIn(30f, 240f)
        vsyncPeriodNs = (1_000_000_000.0 / refreshHz.toDouble()).roundToLong().coerceAtLeast(2_000_000L)
    }

    fun onVsync(vsyncTimeNs: Long) {
        if (vsyncTimeNs > 0L) {
            vsyncAnchorNs = vsyncTimeNs
        }
    }

    fun reset() {
        lastScheduledNs = 0L
        vsyncAnchorNs = 0L
        pacedFrames = 0L
        clampedLateFrames = 0L
    }

    /**
     * Compute the exact `MediaCodec.releaseOutputBuffer(index, renderTimeNs)` presentation timestamp:
     *  - `ULTRA_LOW`: returns `nowNs` immediately (0 ms pacing delay).
     *  - `SMOOTH_VSYNC`: aligns presentation to the next monotonic display VSync boundary so jittery
     *    Wi-Fi frame bursts NEVER double-present on one VSync (which looks like 60 fps judder on 120 Hz!).
     *    Hard-capped at `nowNs + 2 * vsyncPeriodNs` so latency can NEVER accumulate or drift!
     */
    fun computeReleaseTimestampNs(nowNs: Long, mode: FramePacingMode): Long {
        if (mode == FramePacingMode.ULTRA_LOW) {
            lastScheduledNs = nowNs
            return nowNs
        }
        val period = vsyncPeriodNs.coerceAtLeast(2_000_000L)
        // Minimum spacing of 75% of one VSync period prevents two jitter-bunched frames from collapsing
        // onto the same hardware scanout while tolerating normal clock phase drift.
        val minSpacing = (period * 3L) / 4L
        var target = if (lastScheduledNs > 0L && lastScheduledNs + minSpacing > nowNs) {
            lastScheduledNs + period
        } else {
            nowNs + (period / 4L)
        }

        // Snap onto known display VSync phase grid if Choreographer has provided an anchor
        if (vsyncAnchorNs > 0L && target > vsyncAnchorNs) {
            val delta = target - vsyncAnchorNs
            val k = (delta + period - 1L) / period
            target = vsyncAnchorNs + k * period
        }

        // Anti-drift ceiling: NEVER push a frame more than 2 VSync intervals into the future!
        val maxFuture = nowNs + period * 2L
        if (target > maxFuture) {
            target = maxFuture
            clampedLateFrames++
        }
        if (target < nowNs) {
            target = nowNs
        }
        lastScheduledNs = target
        pacedFrames++
        return target
    }

    companion object {
        /**
         * Universal Display.Mode selector: picks the exact native-resolution mode matching `targetFps`
         * (e.g., 120 Hz on a 120/144 Hz tablet, NEVER downgrading resolution or picking 60 Hz when 120 Hz exists!).
         * Returns `-1` if `modes` is empty.
         */
        fun selectBestDisplayModeId(
            modes: List<DisplayModeCandidate>,
            nativeW: Int,
            nativeH: Int,
            targetFps: Float,
        ): Int {
            if (modes.isEmpty()) return -1
            val sameRes = modes.filter { it.width == nativeW && it.height == nativeH }
            val pool = if (sameRes.isNotEmpty()) sameRes else modes
            val want = targetFps.coerceIn(30f, 240f)
            // Prefer exact match or smallest refresh >= targetFps (e.g. 120 Hz for 120 fps, or 120 Hz for 60 fps)
            val atOrAbove = pool.filter { it.refreshRate >= want - 1.0f }
            if (atOrAbove.isNotEmpty()) {
                return atOrAbove.minWith(
                    compareBy<DisplayModeCandidate> { abs(it.refreshRate - want) }
                        .thenByDescending { it.refreshRate },
                ).modeId
            }
            // Otherwise pick the highest refresh rate available on the panel
            return pool.maxBy { it.refreshRate }.modeId
        }
    }
}
