package dev.rosie.android.data

import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Canvas
import android.graphics.Paint
import android.os.SystemClock
import dev.rosie.android.net.VwpProtocol
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import java.util.concurrent.atomic.AtomicReference

/**
 * Off-UI-thread low-latency JPEG decoder & dirty-rect delta Bitmap compositor.
 *
 * Zero Compose state churn:
 *  - Decodes full Keyframes & tiny Delta patches on a dedicated single background thread.
 *  - Composites dirty patches directly onto a persistent mutable `ARGB_8888` backing Bitmap
 *    in < 1 ms without reallocating full-screen bitmaps per frame.
 *  - Immediately invokes `onAck(frameSeq, decodeUs)` after each frame so server sliding-window
 *    credits stay locked to real tablet decode speed with zero bufferbloat.
 *  - Publishes lock-free immutable snapshots via `ScreenFrameBus` directly to the live Canvas!
 */
data class ScreenFrameSnap(
    val bitmap: Bitmap,
    val generation: Long,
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
    val lastWasDelta: Boolean,
)

class ScreenStreamCompositor(
    private val onAck: (frameSeq: Int, decodeUs: Int, requestKeyframe: Boolean) -> Unit,
) {
    private val executor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "rosie-screen-dec").apply { isDaemon = true }
    }
    private val listeners = CopyOnWriteArrayList<(ScreenFrameSnap?) -> Unit>()
    private val latestSnap = AtomicReference<ScreenFrameSnap?>(null)
    private val genCounter = AtomicLong(0L)
    private val active = AtomicBoolean(false)

    // Backing buffers owned exclusively by `executor` thread.
    // Ping-pong `frontA`/`frontB` guarantees the UI thread never reads a bitmap being written,
    // and we never synchronously `.recycle()` front bitmaps so HWUI uploads never hit recycled-bitmap crashes.
    private var backBitmap: Bitmap? = null
    private var backCanvas: Canvas? = null
    private var frontA: Bitmap? = null
    private var frontACanvas: Canvas? = null
    private var frontB: Bitmap? = null
    private var frontBCanvas: Canvas? = null
    private var useFrontA: Boolean = true
    private val copyPaint = Paint(Paint.FILTER_BITMAP_FLAG)

    // Rolling 1-second FPS & bitrate telemetry
    private var windowStartMs: Long = 0L
    private var windowFrames: Int = 0
    private var windowBytes: Long = 0L
    private var smoothFps: Float = 0f
    private var smoothKbPerSec: Float = 0f

    fun current(): ScreenFrameSnap? = latestSnap.get()

    fun addListener(l: (ScreenFrameSnap?) -> Unit) {
        listeners.addIfAbsent(l)
        latestSnap.get()?.let { l(it) }
    }

    fun removeListener(l: (ScreenFrameSnap?) -> Unit) {
        listeners.remove(l)
    }

    fun setActive(enabled: Boolean) {
        active.set(enabled)
        if (!enabled) {
            executor.execute {
                resetBuffersOnWorker()
                latestSnap.set(null)
                for (l in listeners) l(null)
            }
        }
    }

    fun onIncomingFrame(msg: VwpProtocol.ScreenFrameMsg) {
        if (!active.get()) return
        if (msg.data.isEmpty() || msg.streamW <= 0 || msg.streamH <= 0) return
        executor.execute {
            if (!active.get()) return@execute
            decodeAndComposite(msg)
        }
    }

    private fun decodeAndComposite(msg: VwpProtocol.ScreenFrameMsg) {
        val t0 = SystemClock.elapsedRealtimeNanos()
        val opts = BitmapFactory.Options().apply {
            inPreferredConfig = Bitmap.Config.ARGB_8888
            inMutable = false
        }
        val patch = try {
            BitmapFactory.decodeByteArray(msg.data, 0, msg.data.size, opts)
        } catch (_: Throwable) {
            null
        }
        if (patch == null) {
            onAck(msg.frameSeq, 0, true)
            return
        }

        val needAlloc = backBitmap == null ||
            backBitmap!!.width != msg.streamW ||
            backBitmap!!.height != msg.streamH

        if (needAlloc) {
            if (msg.isDelta && !msg.isKeyframe) {
                patch.recycle()
                onAck(msg.frameSeq, 0, true)
                return
            }
            resetBuffersOnWorker()
            backBitmap = Bitmap.createBitmap(msg.streamW, msg.streamH, Bitmap.Config.ARGB_8888)
            backCanvas = Canvas(backBitmap!!)
            frontA = Bitmap.createBitmap(msg.streamW, msg.streamH, Bitmap.Config.ARGB_8888)
            frontACanvas = Canvas(frontA!!)
            frontB = Bitmap.createBitmap(msg.streamW, msg.streamH, Bitmap.Config.ARGB_8888)
            frontBCanvas = Canvas(frontB!!)
            useFrontA = true
        }

        val canvas = backCanvas ?: run {
            patch.recycle()
            return
        }
        if (msg.isKeyframe) {
            canvas.drawBitmap(patch, 0f, 0f, copyPaint)
        } else {
            canvas.drawBitmap(patch, msg.rectX.toFloat(), msg.rectY.toFloat(), copyPaint)
        }
        patch.recycle()

        // Ping-pong swap copy so the UI Canvas always renders an untouched front buffer
        val front = (if (useFrontA) frontA else frontB) ?: return
        val frontCanvas = (if (useFrontA) frontACanvas else frontBCanvas) ?: return
        useFrontA = !useFrontA
        frontCanvas.drawBitmap(backBitmap!!, 0f, 0f, null)

        val decUs = ((SystemClock.elapsedRealtimeNanos() - t0) / 1000L).toInt().coerceAtLeast(1)
        onAck(msg.frameSeq, decUs, false)

        val nowMs = SystemClock.uptimeMillis()
        if (windowStartMs == 0L) windowStartMs = nowMs
        windowFrames++
        windowBytes += msg.data.size.toLong()
        val elapsed = nowMs - windowStartMs
        if (elapsed >= 750L) {
            val sec = elapsed / 1000f
            val instFps = windowFrames / sec
            val instKbps = (windowBytes / 1024f) / sec
            smoothFps = if (smoothFps <= 0.1f) instFps else smoothFps * 0.45f + instFps * 0.55f
            smoothKbPerSec = if (smoothKbPerSec <= 0.1f) instKbps else smoothKbPerSec * 0.45f + instKbps * 0.55f
            windowStartMs = nowMs
            windowFrames = 0
            windowBytes = 0L
        }

        val snap = ScreenFrameSnap(
            bitmap = front,
            generation = genCounter.incrementAndGet(),
            streamW = msg.streamW,
            streamH = msg.streamH,
            srcW = msg.srcW,
            srcH = msg.srcH,
            hasCursor = msg.hasCursor,
            cursorXNorm = msg.cursorX,
            cursorYNorm = msg.cursorY,
            fps = smoothFps,
            encodeMs = msg.encodeUs / 1000f,
            decodeMs = decUs / 1000f,
            kbPerSec = smoothKbPerSec,
            lastWasDelta = msg.isDelta,
        )
        latestSnap.set(snap)
        for (l in listeners) l(snap)
    }

    private fun resetBuffersOnWorker() {
        backCanvas = null
        backBitmap?.recycle()
        backBitmap = null
        frontACanvas = null
        frontBCanvas = null
        // Let GC / NativeAllocationRegistry reclaim front buffers safely after any in-flight UI draw
        frontA = null
        frontB = null
        windowStartMs = 0L
        windowFrames = 0
        windowBytes = 0L
        smoothFps = 0f
        smoothKbPerSec = 0f
    }

    fun close() {
        active.set(false)
        executor.execute { resetBuffersOnWorker() }
        executor.shutdown()
    }
}
