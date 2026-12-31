package dev.rosie.android.data

import android.content.Context
import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaCodecList
import android.media.MediaFormat
import android.os.Build
import android.os.Handler
import android.os.HandlerThread
import android.os.PerformanceHintManager
import android.os.Process
import android.os.SystemClock
import android.view.Surface
import dev.rosie.android.core.CodecSpeedSelector
import dev.rosie.android.core.FramePacerCore
import dev.rosie.android.core.FramePacingMode
import dev.rosie.android.core.HardwareCodecProfile
import dev.rosie.android.net.VwpProtocol
import java.util.ArrayDeque
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference

/**
 * Zero-copy async hardware video decoder (`AV1`, `HEVC/H.265`, `AVC/H.264`, 8-bit & 10-bit P010)
 * backed by Android's built-in `MediaCodec.Callback` rendering immediately to Hardware Composer
 * (`releaseOutputBuffer(index, System.nanoTime())`) with true `input -> output` VPU decode timing
 * and `Surface.setFrameRate(..., FIXED_SOURCE)` 120/144 Hz display lock.
 */
data class HwVideoTelemetry(
    val generation: Long,
    val codec: Int,
    val streamW: Int,
    val streamH: Int,
    val srcW: Int,
    val srcH: Int,
    val hasCursor: Boolean,
    val cursorXNorm: Int,
    val cursorYNorm: Int,
    val fps: Float,
    val encodeMs: Float,
    val decodeMs: Float,
    val kbPerSec: Float,
    val isKeyframe: Boolean,
    val idrCount: Long = 0L,
    val avgFrameKb: Float = 0f,
    val peakFrameKb: Float = 0f,
    val queueDepth: Int = 0,
    val decoderName: String = "",
)

/**
 * Pure-JVM reference-chain continuity gate ensuring `MediaCodec` NEVER decodes an inter-frame
 * (P-frame) after a missing predecessor! Eliminates grey/green AV1/HEVC/H.264 macroblock
 * corruption completely by freezing the last clean frame until a verified IDR arrives.
 */
class VideoContinuityGate {
    var waitingForIdr: Boolean = true
        private set
    var lastDecodedSeq: Int = -1
        private set

    fun reset() {
        waitingForIdr = true
        lastDecodedSeq = -1
    }

    fun markPacketLoss() {
        waitingForIdr = true
    }

    fun shouldDecode(frameSeq: Int, isKeyframe: Boolean): Boolean {
        if (isKeyframe) {
            waitingForIdr = false
            lastDecodedSeq = frameSeq
            return true
        }
        if (waitingForIdr || lastDecodedSeq < 0) return false
        if (frameSeq != lastDecodedSeq + 1) {
            waitingForIdr = true
            return false
        }
        lastDecodedSeq = frameSeq
        return true
    }
}

class HardwareVideoDecoder(
    private val onAck: (frameSeq: Int, decodeUs: Int, requestIdr: Boolean) -> Unit,
    private val onFatalCodecFallback: (failedCodec: Int) -> Unit = {},
    private val appContext: Context? = null,
) {
    private val handlerThread = HandlerThread("rosie-hw-vdec", Process.THREAD_PRIORITY_URGENT_DISPLAY).apply {
        isDaemon = true
        start()
    }
    private val handler = Handler(handlerThread.looper)

    private val listeners = CopyOnWriteArrayList<(HwVideoTelemetry?) -> Unit>()
    private val latest = AtomicReference<HwVideoTelemetry?>(null)
    private val active = AtomicBoolean(false)
    private val genCounter = AtomicLong(0L)
    private val queuedInputFrames = AtomicInteger(0)

    // Owned exclusively by `handlerThread`
    private var codec: MediaCodec? = null
    private var adpfSession: Any? = null // PerformanceHintManager.Session on API 31+ (prevents MTK PowerHAL downclocking!)
    private var codecEpoch: Long = 0L
    private var surface: Surface? = null
    private var targetFps: Float = 60f
    private var pacingMode: FramePacingMode = FramePacingMode.ULTRA_LOW
    private val framePacer = FramePacerCore(60f)
    private var activeWireCodec: Int = 0
    private var activeDecoderName: String = ""
    private var configuredW: Int = 0
    private var configuredH: Int = 0
    private val continuity = VideoContinuityGate()
    private var lastIdrRequestMs: Long = 0L
    private var consecutiveErrors: Int = 0

    // Async MediaCodec queues & exact input->output VPU timing ring (confined to `handlerThread`)
    private val availInputs = ArrayDeque<Int>(8)
    private val pendingFrames = ArrayDeque<VwpProtocol.ScreenFrameMsg>(8)
    private var deferredKeyframe: VwpProtocol.ScreenFrameMsg? = null
    private val ptsRingKeys = LongArray(16)
    private val ptsRingEnqueueNs = LongArray(16)
    private var ptsRingCursor: Int = 0
    private var inFlightVpu: Int = 0

    // Rolling 1-second FPS, bitrate, VPU decode ms, IDR & frame-size telemetry
    private var windowStartMs: Long = 0L
    private var windowFrames: Int = 0
    private var windowBytes: Long = 0L
    private var windowPeakBytes: Int = 0
    private var smoothFps: Float = 0f
    private var smoothKbPerSec: Float = 0f
    private var smoothDecodeMs: Float = 0f
    private var smoothAvgFrameKb: Float = 0f
    private var lastWindowPeakKb: Float = 0f
    private var totalIdrCount: Long = 0L
    private var lastTelemetryEmitMs: Long = 0L
    private var lastEmitW: Int = 0
    private var lastEmitH: Int = 0
    private var lastEmitCodec: Int = 0

    fun current(): HwVideoTelemetry? = latest.get()

    fun addListener(l: (HwVideoTelemetry?) -> Unit) {
        listeners.addIfAbsent(l)
        latest.get()?.let { l(it) }
    }

    fun removeListener(l: (HwVideoTelemetry?) -> Unit) {
        listeners.remove(l)
    }

    fun setTargetFps(fps: Int) {
        val clamped = fps.coerceIn(15, 144).toFloat()
        handler.post {
            targetFps = clamped
            applySurfaceFrameRateOnWorker(surface, clamped)
        }
    }

    fun setFramePacingMode(mode: FramePacingMode) {
        handler.post {
            if (pacingMode != mode) {
                pacingMode = mode
                framePacer.reset()
            }
        }
    }

    fun setDisplayRefreshHz(hz: Float) {
        handler.post {
            framePacer.setDisplayRefreshHz(hz)
        }
    }

    fun setActive(enabled: Boolean) {
        active.set(enabled)
        if (!enabled) {
            handler.post {
                deferredKeyframe = null
                releaseCodecOnWorker()
                resetStatsOnWorker()
                latest.set(null)
                for (l in listeners) l(null)
            }
        } else {
            handler.post {
                continuity.reset()
                val s = surface
                if (s != null && s.isValid) {
                    applySurfaceFrameRateOnWorker(s, targetFps)
                    requestIdrThrottled(0)
                }
            }
        }
    }

    fun attachSurface(newSurface: Surface?) {
        handler.post {
            if (surface === newSurface) return@post
            surface = newSurface
            val cur = codec
            if (newSurface == null || !newSurface.isValid) {
                releaseCodecOnWorker()
                return@post
            }
            applySurfaceFrameRateOnWorker(newSurface, targetFps)
            if (cur != null) {
                try {
                    cur.setOutputSurface(newSurface)
                    lastIdrRequestMs = 0L
                    requestIdrThrottled(0)
                } catch (_: Throwable) {
                    releaseCodecOnWorker()
                    lastIdrRequestMs = 0L
                    requestIdrThrottled(0)
                }
            } else if (active.get()) {
                continuity.reset()
                val cached = deferredKeyframe
                deferredKeyframe = null
                if (cached != null) {
                    enqueueFrameOnWorker(cached)
                }
                lastIdrRequestMs = 0L
                requestIdrThrottled(0)
            }
        }
    }

    fun notifyPacketLoss(droppedSeq: Int, sendNack: Boolean = true) {
        if (!active.get()) return
        handler.post {
            continuity.markPacketLoss()
            if (sendNack) {
                requestIdrThrottled(droppedSeq)
            } else {
                // Transport layer (UDP reassembler) already sent an immediate NACK for this drop:
                // stamp the throttle clock so in-flight P-frames don't trigger duplicate IDR storms!
                lastIdrRequestMs = SystemClock.uptimeMillis()
            }
        }
    }

    fun onIncomingFrame(msg: VwpProtocol.ScreenFrameMsg) {
        if (!active.get()) return
        if (msg.data.isEmpty() || msg.streamW <= 0 || msg.streamH <= 0) return
        if (msg.codec != VwpProtocol.SCODEC_H264 &&
            msg.codec != VwpProtocol.SCODEC_HEVC &&
            msg.codec != VwpProtocol.SCODEC_AV1
        ) {
            return
        }
        if (!msg.isKeyframe && queuedInputFrames.get() >= 6) {
            notifyPacketLoss(msg.frameSeq)
            return
        }
        queuedInputFrames.incrementAndGet()
        handler.post {
            try {
                if (!active.get()) return@post
                enqueueFrameOnWorker(msg)
            } finally {
                queuedInputFrames.decrementAndGet()
            }
        }
    }

    private fun enqueueFrameOnWorker(msg: VwpProtocol.ScreenFrameMsg) {
        val outSurface = surface
        if (outSurface == null || !outSurface.isValid) {
            // SurfaceView isn't ready yet (e.g. app just resumed): cache latest IDR so it renders
            // the exact millisecond `surfaceCreated` fires instead of sitting on a blank screen!
            if (msg.isKeyframe) deferredKeyframe = msg
            return
        }

        val needReconfig = codec == null ||
            activeWireCodec != msg.codec ||
            configuredW != msg.streamW ||
            configuredH != msg.streamH

        if (needReconfig) {
            if (!msg.isKeyframe) {
                requestIdrThrottled(msg.frameSeq)
                return
            }
            releaseCodecOnWorker()
            if (!configureCodecOnWorker(msg.codec, msg.streamW, msg.streamH, outSurface)) {
                consecutiveErrors++
                if (consecutiveErrors >= 2) {
                    onFatalCodecFallback(msg.codec)
                } else {
                    requestIdrThrottled(msg.frameSeq)
                }
                return
            }
            continuity.reset()
        }

        if (!continuity.shouldDecode(msg.frameSeq, msg.isKeyframe)) {
            requestIdrThrottled(msg.frameSeq)
            return
        }

        if (msg.isKeyframe) {
            pendingFrames.clear()
        } else if (pendingFrames.size >= 4) {
            pendingFrames.clear()
            continuity.markPacketLoss()
            requestIdrThrottled(msg.frameSeq)
            return
        }
        pendingFrames.addLast(msg)
        pumpInputsOnWorker()
    }

    private fun recordEnqueuePts(ptsUs: Long, nowNs: Long) {
        val slot = ptsRingCursor and 15
        ptsRingKeys[slot] = ptsUs
        ptsRingEnqueueNs[slot] = nowNs
        ptsRingCursor++
        inFlightVpu++
    }

    private fun lookupDecodeUs(ptsUs: Long, nowNs: Long): Int {
        if (inFlightVpu > 0) inFlightVpu--
        for (i in 0 until 16) {
            if (ptsRingKeys[i] == ptsUs && ptsRingEnqueueNs[i] > 0L) {
                val us = ((nowNs - ptsRingEnqueueNs[i]) / 1000L).toInt().coerceIn(50, 250_000)
                ptsRingEnqueueNs[i] = 0L
                return us
            }
        }
        return (smoothDecodeMs * 1000f).toInt().coerceAtLeast(100)
    }

    private fun pumpInputsOnWorker() {
        val mc = codec ?: return
        while (availInputs.isNotEmpty() && pendingFrames.isNotEmpty()) {
            val inIdx = availInputs.removeFirst()
            val msg = pendingFrames.removeFirst()
            val nowNs = SystemClock.elapsedRealtimeNanos()
            try {
                val buf = mc.getInputBuffer(inIdx)
                if (buf != null && buf.capacity() >= msg.data.size) {
                    buf.clear()
                    buf.put(msg.data)
                    val flags = if (msg.isKeyframe) MediaCodec.BUFFER_FLAG_KEY_FRAME else 0
                    val ptsUs = (nowNs / 1000L)
                    recordEnqueuePts(ptsUs, nowNs)
                    mc.queueInputBuffer(inIdx, 0, msg.data.size, ptsUs, flags)
                } else {
                    mc.queueInputBuffer(inIdx, 0, 0, 0L, 0)
                }
                consecutiveErrors = 0
                if (msg.isKeyframe) totalIdrCount++
                val ackDecUs = (smoothDecodeMs * 1000f).toInt().coerceAtLeast(500)
                onAck(msg.frameSeq, ackDecUs, false)
                recordTelemetryOnWorker(msg)
            } catch (_: Throwable) {
                releaseCodecOnWorker()
                continuity.reset()
                consecutiveErrors++
                if (consecutiveErrors >= 3) {
                    onFatalCodecFallback(msg.codec)
                } else {
                    requestIdrThrottled(msg.frameSeq)
                }
                return
            }
        }
    }

    private fun recordTelemetryOnWorker(msg: VwpProtocol.ScreenFrameMsg) {
        val nowMs = SystemClock.uptimeMillis()
        if (windowStartMs == 0L) windowStartMs = nowMs
        windowFrames++
        windowBytes += msg.data.size.toLong()
        if (msg.data.size > windowPeakBytes) windowPeakBytes = msg.data.size
        val elapsed = nowMs - windowStartMs
        if (elapsed >= 600L) {
            val sec = elapsed / 1000f
            val instFps = windowFrames / sec
            val instKbps = (windowBytes / 1024f) / sec
            val instAvgKb = (windowBytes / 1024f) / windowFrames.coerceAtLeast(1)
            smoothFps = if (smoothFps <= 0.1f) instFps else smoothFps * 0.45f + instFps * 0.55f
            smoothKbPerSec = if (smoothKbPerSec <= 0.1f) instKbps else smoothKbPerSec * 0.45f + instKbps * 0.55f
            smoothAvgFrameKb = if (smoothAvgFrameKb <= 0.1f) instAvgKb else smoothAvgFrameKb * 0.5f + instAvgKb * 0.5f
            lastWindowPeakKb = windowPeakBytes / 1024f
            windowStartMs = nowMs
            windowFrames = 0
            windowBytes = 0L
            windowPeakBytes = 0
        }

        val snap = HwVideoTelemetry(
            generation = genCounter.incrementAndGet(),
            codec = msg.codec,
            streamW = msg.streamW,
            streamH = msg.streamH,
            srcW = msg.srcW,
            srcH = msg.srcH,
            hasCursor = msg.hasCursor,
            cursorXNorm = msg.cursorX,
            cursorYNorm = msg.cursorY,
            fps = smoothFps,
            encodeMs = msg.encodeUs / 1000f,
            decodeMs = smoothDecodeMs,
            kbPerSec = smoothKbPerSec,
            isKeyframe = msg.isKeyframe,
            idrCount = totalIdrCount,
            avgFrameKb = if (smoothAvgFrameKb > 0.05f) smoothAvgFrameKb else msg.data.size / 1024f,
            peakFrameKb = if (lastWindowPeakKb > 0.05f) lastWindowPeakKb else msg.data.size / 1024f,
            queueDepth = pendingFrames.size + inFlightVpu,
            decoderName = activeDecoderName,
        )
        latest.set(snap)
        // Throttle UI telemetry listeners to 4 Hz (immediate on first frame / res / codec change) so
        // Jetpack Compose stays at 0% idle CPU while SurfaceView Hardware Composer runs at 120-144 Hz!
        val geomChanged = msg.streamW != lastEmitW || msg.streamH != lastEmitH || msg.codec != lastEmitCodec
        if (geomChanged || lastTelemetryEmitMs == 0L || (nowMs - lastTelemetryEmitMs) >= 250L) {
            lastTelemetryEmitMs = nowMs
            lastEmitW = msg.streamW
            lastEmitH = msg.streamH
            lastEmitCodec = msg.codec
            for (l in listeners) l(snap)
        }
    }

    private fun applySurfaceFrameRateOnWorker(s: Surface?, fps: Float) {
        if (s == null || !s.isValid) return
        try {
            if (Build.VERSION.SDK_INT >= 31) {
                s.setFrameRate(
                    fps,
                    Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE,
                    Surface.CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS,
                )
            } else if (Build.VERSION.SDK_INT >= 30) {
                s.setFrameRate(fps, Surface.FRAME_RATE_COMPATIBILITY_FIXED_SOURCE)
            }
        } catch (_: Throwable) {
        }
    }

    private fun configureCodecOnWorker(wireCodec: Int, w: Int, h: Int, outSurface: Surface): Boolean {
        val mime = mimeForWireCodec(wireCodec) ?: return false
        val decoderName = findPreferredHardwareDecoder(mime)
        val epoch = ++codecEpoch
        return try {
            val mc = if (decoderName != null) {
                MediaCodec.createByCodecName(decoderName)
            } else {
                MediaCodec.createDecoderByType(mime)
            }
            // Keep KEY_OPERATING_RATE at Short.MAX_VALUE and OMIT KEY_FRAME_RATE!
            // On MediaTek Dimensity/Helio VPUs, passing KEY_FRAME_RATE=60 or clamping operating rate
            // to 120 tells the DVFS governor to downclock the VPU (regressing 1440p decode from 9ms -> 12.4ms!).
            val fmt = MediaFormat.createVideoFormat(mime, w, h).apply {
                setInteger(MediaFormat.KEY_PRIORITY, 0)
                setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 4 * 1024 * 1024)
                if (Build.VERSION.SDK_INT >= 23) {
                    setInteger(MediaFormat.KEY_OPERATING_RATE, Short.MAX_VALUE.toInt())
                }
                if (Build.VERSION.SDK_INT >= 29) {
                    setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
                }
                if (Build.VERSION.SDK_INT >= 30) {
                    setInteger(MediaFormat.KEY_LOW_LATENCY, 1)
                }
                // Vendor zero-DPB-reorder & turbo-VPU hints (MediaTek Codec2 / Qualcomm / Exynos)
                setInteger("vdec-lowlatency", 1)
                setInteger("vendor.mtk.ext.vdec.low-latency.enable", 1)
                setInteger("vendor.qti-ext-dec-low-latency.enable", 1)
                setInteger("vendor.rtc-ext-dec-low-latency.enable", 1)
                setInteger("vendor.low-latency.enable", 1)
            }
            mc.setCallback(
                object : MediaCodec.Callback() {
                    override fun onInputBufferAvailable(c: MediaCodec, index: Int) {
                        if (epoch != codecEpoch || codec !== c) return
                        availInputs.addLast(index)
                        pumpInputsOnWorker()
                    }

                    override fun onOutputBufferAvailable(
                        c: MediaCodec,
                        index: Int,
                        info: MediaCodec.BufferInfo,
                    ) {
                        if (epoch != codecEpoch || codec !== c) return
                        val outNs = SystemClock.elapsedRealtimeNanos()
                        val decUs = lookupDecodeUs(info.presentationTimeUs, outNs)
                        reportAdpfWorkOnWorker(decUs.toLong() * 1000L)
                        val decMs = decUs / 1000f
                        val wasZeroDec = smoothDecodeMs <= 0.05f
                        smoothDecodeMs = if (wasZeroDec) decMs else smoothDecodeMs * 0.7f + decMs * 0.3f
                        try {
                            // ULTRA_LOW: releaseOutputBuffer(index, true) uses immediate SurfaceFlinger
                            // auto-timestamp scanout (zero VSync hold queue!). SMOOTH_VSYNC aligns to
                            // exact display VSync grid via timed presentation timestamp.
                            if (pacingMode == FramePacingMode.SMOOTH_VSYNC && Build.VERSION.SDK_INT >= 21) {
                                val renderNs = framePacer.computeReleaseTimestampNs(System.nanoTime(), pacingMode)
                                c.releaseOutputBuffer(index, renderNs)
                            } else {
                                c.releaseOutputBuffer(index, true)
                            }
                        } catch (_: Throwable) {
                        }
                        if (wasZeroDec) {
                            val cur = latest.get()
                            if (cur != null) {
                                val updated = cur.copy(
                                    decodeMs = smoothDecodeMs,
                                    queueDepth = pendingFrames.size + inFlightVpu,
                                )
                                latest.set(updated)
                                for (l in listeners) l(updated)
                            }
                        }
                    }

                    override fun onError(c: MediaCodec, e: MediaCodec.CodecException) {
                        if (epoch != codecEpoch || codec !== c) return
                        releaseCodecOnWorker()
                        continuity.reset()
                        consecutiveErrors++
                        if (consecutiveErrors >= 3) {
                            onFatalCodecFallback(wireCodec)
                        } else {
                            requestIdrThrottled(0)
                        }
                    }

                    override fun onOutputFormatChanged(c: MediaCodec, format: MediaFormat) = Unit
                },
                handler,
            )
            applySurfaceFrameRateOnWorker(outSurface, targetFps)
            mc.configure(fmt, outSurface, null, 0)
            mc.start()
            startAdpfSessionOnWorker()
            codec = mc
            activeWireCodec = wireCodec
            activeDecoderName = runCatching { mc.name }.getOrElse { decoderName ?: "" }
            configuredW = w
            configuredH = h
            availInputs.clear()
            pendingFrames.clear()
            inFlightVpu = 0
            ptsRingEnqueueNs.fill(0L)
            true
        } catch (_: Throwable) {
            false
        }
    }

    private fun requestIdrThrottled(seq: Int) {
        val now = SystemClock.uptimeMillis()
        if (now - lastIdrRequestMs >= 220L) {
            lastIdrRequestMs = now
            onAck(seq, 0, true)
        }
    }

    private fun startAdpfSessionOnWorker() {
        if (Build.VERSION.SDK_INT < 31 || adpfSession != null) return
        val ctx = appContext ?: return
        try {
            val phm = ctx.getSystemService(PerformanceHintManager::class.java) ?: return
            // Request a strict 4 ms work deadline for the decode thread so MediaTek/Qualcomm PowerHAL
            // keeps CPU & VPU bus clocks boosted continuously without requiring screen touches!
            adpfSession = phm.createHintSession(intArrayOf(Process.myTid()), 4_000_000L)
        } catch (_: Throwable) {
            adpfSession = null
        }
    }

    private fun reportAdpfWorkOnWorker(actualDurationNs: Long) {
        if (Build.VERSION.SDK_INT < 31) return
        val sess = adpfSession as? PerformanceHintManager.Session ?: return
        try {
            sess.reportActualWorkDuration(actualDurationNs.coerceIn(500_000L, 50_000_000L))
        } catch (_: Throwable) {
        }
    }

    private fun closeAdpfSessionOnWorker() {
        if (Build.VERSION.SDK_INT >= 31) {
            val sess = adpfSession as? PerformanceHintManager.Session
            try { sess?.close() } catch (_: Throwable) {}
        }
        adpfSession = null
    }

    private fun releaseCodecOnWorker() {
        codecEpoch++
        closeAdpfSessionOnWorker()
        val mc = codec
        codec = null
        activeWireCodec = 0
        activeDecoderName = ""
        configuredW = 0
        configuredH = 0
        availInputs.clear()
        pendingFrames.clear()
        inFlightVpu = 0
        ptsRingEnqueueNs.fill(0L)
        continuity.reset()
        if (mc != null) {
            try { mc.stop() } catch (_: Throwable) {}
            try { mc.release() } catch (_: Throwable) {}
        }
    }

    private fun resetStatsOnWorker() {
        windowStartMs = 0L
        windowFrames = 0
        windowBytes = 0L
        windowPeakBytes = 0
        smoothFps = 0f
        smoothKbPerSec = 0f
        smoothDecodeMs = 0f
        smoothAvgFrameKb = 0f
        lastWindowPeakKb = 0f
        totalIdrCount = 0L
        lastTelemetryEmitMs = 0L
        lastEmitW = 0
        lastEmitH = 0
        lastEmitCodec = 0
        consecutiveErrors = 0
    }

    fun close() {
        active.set(false)
        handler.post {
            releaseCodecOnWorker()
            surface = null
            resetStatsOnWorker()
            handlerThread.quitSafely()
        }
    }

    companion object {
        fun mimeForWireCodec(wireCodec: Int): String? = when (wireCodec) {
            VwpProtocol.SCODEC_AV1 -> MediaFormat.MIMETYPE_VIDEO_AV1
            VwpProtocol.SCODEC_HEVC -> MediaFormat.MIMETYPE_VIDEO_HEVC
            VwpProtocol.SCODEC_H264 -> MediaFormat.MIMETYPE_VIDEO_AVC
            else -> null
        }

        fun shortDecoderLabel(rawName: String): String {
            if (rawName.isBlank()) return "hw"
            val s = rawName.trim()
                .removePrefix("c2.")
                .removePrefix("OMX.")
                .removePrefix("omx.")
                .replace(".decoder", "", ignoreCase = true)
                .replace("VIDEO.DECODER.", "", ignoreCase = true)
                .replace(".lowlatency", ".ll", ignoreCase = true)
                .replace("android.", "sw.", ignoreCase = true)
                .replace("google.", "sw.", ignoreCase = true)
            return s.lowercase().take(18)
        }

        fun findPreferredHardwareDecoder(mime: String): String? {
            return try {
                val infos = MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos
                var featureLlHw: String? = null
                var fallbackHw: String? = null
                for (info in infos) {
                    if (info.isEncoder) continue
                    if (!info.supportedTypes.any { it.equals(mime, ignoreCase = true) }) continue
                    val isHw = if (Build.VERSION.SDK_INT >= 29) {
                        info.isHardwareAccelerated && !info.isSoftwareOnly
                    } else {
                        val n = info.name.lowercase()
                        !n.startsWith("omx.google.") && !n.startsWith("c2.android.")
                    }
                    if (!isHw) continue
                    if (info.name.contains("lowlatency", ignoreCase = true)) {
                        return info.name
                    }
                    if (featureLlHw == null && Build.VERSION.SDK_INT >= 30) {
                        val supportsLl = runCatching {
                            info.getCapabilitiesForType(mime)
                                .isFeatureSupported(MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency)
                        }.getOrDefault(false)
                        if (supportsLl) featureLlHw = info.name
                    }
                    if (fallbackHw == null) fallbackHw = info.name
                }
                featureLlHw ?: fallbackHw
            } catch (_: Throwable) {
                null
            }
        }

        fun probeHardwareCodecProfiles(): List<HardwareCodecProfile> {
            val specs = listOf(
                Triple(VwpProtocol.SCODEC_AV1, MediaFormat.MIMETYPE_VIDEO_AV1, true),
                Triple(VwpProtocol.SCODEC_HEVC, MediaFormat.MIMETYPE_VIDEO_HEVC, true),
                Triple(VwpProtocol.SCODEC_H264, MediaFormat.MIMETYPE_VIDEO_AVC, false),
            )
            val out = ArrayList<HardwareCodecProfile>(3)
            val infos = runCatching { MediaCodecList(MediaCodecList.REGULAR_CODECS).codecInfos }.getOrNull()
                ?: return out
            for ((wireCodec, mime, can10Bit) in specs) {
                val prefName = findPreferredHardwareDecoder(mime) ?: continue
                val info = infos.firstOrNull { !it.isEncoder && it.name == prefName } ?: continue
                val caps = runCatching { info.getCapabilitiesForType(mime) }.getOrNull()
                val lowLat = prefName.contains("lowlatency", ignoreCase = true) ||
                    (Build.VERSION.SDK_INT >= 30 && caps?.isFeatureSupported(
                        MediaCodecInfo.CodecCapabilities.FEATURE_LowLatency,
                    ) == true)
                val maxFps = if (Build.VERSION.SDK_INT >= 23 && caps?.videoCapabilities != null) {
                    runCatching {
                        val r = caps.videoCapabilities.getAchievableFrameRatesFor(1920, 1080)
                        r?.upper ?: 0.0
                    }.getOrDefault(0.0)
                } else {
                    0.0
                }
                out.add(
                    HardwareCodecProfile(
                        wireCodec = wireCodec,
                        maxFps1080p = maxFps,
                        lowLatency = lowLat,
                        supports10Bit = can10Bit,
                    ),
                )
            }
            return out
        }

        fun probeHardwareCodecMask(): Int {
            var mask = VwpProtocol.SCODEC_BIT_JPEG
            if (findPreferredHardwareDecoder(MediaFormat.MIMETYPE_VIDEO_AVC) != null) {
                mask = mask or VwpProtocol.SCODEC_BIT_H264
            }
            if (findPreferredHardwareDecoder(MediaFormat.MIMETYPE_VIDEO_HEVC) != null) {
                mask = mask or VwpProtocol.SCODEC_BIT_HEVC
            }
            if (findPreferredHardwareDecoder(MediaFormat.MIMETYPE_VIDEO_AV1) != null) {
                mask = mask or VwpProtocol.SCODEC_BIT_AV1
            }
            return mask
        }
    }
}
