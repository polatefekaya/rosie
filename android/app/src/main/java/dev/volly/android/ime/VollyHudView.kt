package dev.volly.android.ime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.os.SystemClock
import android.util.TypedValue
import android.view.MotionEvent
import android.view.View
import dev.volly.android.net.VwpProtocol
import kotlin.math.abs
import kotlin.math.ln1p
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * Locked 60/120 Hz Floating Smoked-Obsidian Volly Voice HUD (zero per-frame allocations).
 *
 * Visual & physics parity with Linux Volly (`src/caption.c` + `src/render.c`):
 *  - Compact fixed height (`onMeasure` enforces exact height -> NEVER expands fullscreen!)
 *  - Feathered top-to-bottom dark mist + ONE continuous bottom-anchored elliptical ambient glow
 *    (unit-circle 5-stop Gaussian RadialGradient scaled by Matrix -> ZERO hard oval clip edges!)
 *  - Fixed-geometry frosted pill (zero horizontal jitter) with overdamped 26-bar waveform
 *  - Overdamped Kinetic Caption Engine: per-word alpha/rise/pop/x/y springs + LCP preservation
 *    + 2-line centered word wrap + expressive loudness typography + live punctuation
 *  - 0.0% idle CPU: automatically halts Choreographer ticks once all springs settle
 */
class VollyHudView(
    context: Context,
    private val fixedHeightPx: Int = 0,
) : View(context) {

    enum class Mode { IDLE, RECORDING, PROCESSING }

    var onPillTap: (() -> Unit)? = null
    var onPillPressDown: (() -> Unit)? = null
    var onPillReleaseUp: (() -> Unit)? = null
    var holdToTalk: Boolean = false

    private val dp = resources.displayMetrics.density
    private val resolvedHeightPx = if (fixedHeightPx > 0) fixedHeightPx else (142f * dp).toInt()
    private fun spPx(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    // --- State ---
    private var mode: Mode = Mode.IDLE
    private var editMode: Boolean = false
    private var connected: Boolean = false
    private var activeLang: String = "en"
    private var stageText: String = "Polishing"
    private var statusHint: String = "Tap to speak"
    private var recordStartMs: Long = 0L

    // Lock-free audio level written by VollyMicRecorder thread & sampled smoothly on VSync
    @Volatile private var latestMicLevel: Float = 0f

    // --- Overdamped Waveform Physics (zeta >= 1.0 -> zero bounce / zero jitter!) ---
    private val barCount = 26
    private val rawLevels = FloatArray(barCount)
    private val barVals = FloatArray(barCount) { 0.08f }
    private val barVels = FloatArray(barCount)
    private val barEnv = FloatArray(barCount) { i ->
        sin(Math.PI * i.toDouble() / (barCount - 1).toDouble()).toFloat().pow(0.45f)
    }
    private var smoothVol = 0f
    private var barScrollAccum = 0f
    private var glowAlpha = 0.24f
    private var animTime = 0f
    private var lastFrameMs = 0L
    private var animating = false

    // --- Kinetic Caption Engine (mirrors Linux src/caption.c!) ---
    private class Spring(
        var value: Float,
        val stiffness: Float,
        val damping: Float,
    ) {
        var vel: Float = 0f

        fun step(target: Float, dt: Float): Boolean {
            val acc = stiffness * (target - value) - damping * vel
            vel += acc * dt
            value += vel * dt
            if (abs(target - value) < 0.002f && abs(vel) < 0.01f) {
                value = target
                vel = 0f
                return false
            }
            return true
        }

        fun snap(v: Float) {
            value = v
            vel = 0f
        }
    }

    private class KineticWord(
        var text: String,
        val norm: String,
        var loudness: Float,
        var committed: Boolean,
        var textSizePx: Float,
        var bold: Boolean,
        var measuredW: Float,
    ) {
        // Overdamped springs (c >= 2*sqrt(k)) -> buttery glide, zero overshoot, zero teleporting!
        val alpha = Spring(0f, 260f, 34f)
        val yOff = Spring(5f, 260f, 34f)
        val pop = Spring(0.90f, 280f, 35f)
        val xPos = Spring(0f, 240f, 33f)
        val yPos = Spring(0f, 240f, 33f)
        var targetX = 0f
        var targetY = 0f
        var posInit = false
        var visible = true
    }

    private val kineticWords = ArrayList<KineticWord>(28)
    private var streamText: String = ""
    private var layoutDirty: Boolean = false

    // --- Reusable Paints, Geometry & Pre-Cached Shaders (ZERO per-frame allocs!) ---
    private val pillRect = RectF()
    private val scrimRect = RectF()
    private val outerGlowMatrix = Matrix()
    private val innerGlowMatrix = Matrix()
    private var backdropShader: LinearGradient? = null
    private var outerGlowShader: RadialGradient? = null
    private var innerGlowShader: RadialGradient? = null
    private var waveBarShader: LinearGradient? = null
    private var cachedPalKey: Int = -1
    private var cachedW: Int = 0
    private var cachedH: Int = 0
    private var cachedPal: IntArray = intArrayOf(
        Color.rgb(56, 189, 248),
        Color.rgb(99, 102, 241),
        Color.rgb(192, 132, 252),
    )
    private var lastTimerSec: Long = -1L
    private var cachedTimerText: String = "0:00"

    private val backdropPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val outerGlowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val innerGlowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 1.0f * dp
        color = Color.argb(30, 255, 255, 255)
    }
    private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeCap = Paint.Cap.ROUND }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    private val boldTypeface = Typeface.create("sans-serif", Typeface.BOLD)
    private val medTypeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, resolvedHeightPx)
    }

    private fun paletteKey(): Int = when {
        editMode -> 2
        activeLang.equals("tr", ignoreCase = true) -> 1
        else -> 0
    }

    private fun paletteColors(): IntArray = when (paletteKey()) {
        2 -> intArrayOf(
            Color.rgb(245, 158, 11),
            Color.rgb(244, 114, 182),
            Color.rgb(251, 191, 36),
        )
        1 -> intArrayOf(
            Color.rgb(232, 30, 52),
            Color.rgb(255, 77, 90),
            Color.rgb(255, 133, 144),
        )
        else -> intArrayOf(
            Color.rgb(56, 189, 248),
            Color.rgb(99, 102, 241),
            Color.rgb(192, 132, 252),
        )
    }

    private fun ensureShaders(w: Float, h: Float) {
        val pk = paletteKey()
        val iw = w.toInt()
        val ih = h.toInt()
        if (pk == cachedPalKey && iw == cachedW && ih == cachedH && outerGlowShader != null) return
        cachedPalKey = pk
        cachedW = iw
        cachedH = ih

        // Fixed pill geometry (never resizes horizontally -> ZERO jiggle!)
        val pillW = min(w - 36f * dp, 260f * dp)
        val pillH = 46f * dp
        val pillCy = h - 28f * dp
        pillRect.set((w - pillW) * 0.5f, pillCy - pillH * 0.5f, (w + pillW) * 0.5f, pillCy + pillH * 0.5f)
        scrimRect.set(
            pillRect.centerX() - 48f * dp,
            pillRect.centerY() - 12f * dp,
            pillRect.centerX() + 48f * dp,
            pillRect.centerY() + 12f * dp,
        )

        val pal = paletteColors()
        cachedPal = pal

        // Feathered top-to-bottom smoked-obsidian backdrop (blends seamlessly into the app above!)
        backdropShader = LinearGradient(
            0f, 0f, 0f, h,
            intArrayOf(
                Color.argb(0, 8, 11, 16),
                Color.argb(150, 8, 11, 16),
                Color.argb(226, 8, 11, 16),
                Color.argb(238, 8, 11, 16),
            ),
            floatArrayOf(0f, 0.24f, 0.65f, 1f),
            Shader.TileMode.CLAMP,
        )
        backdropPaint.shader = backdropShader

        // Continuous bottom-anchored 5-stop Gaussian elliptical wash (ZERO clipped oval edges!)
        // Unit-circle RadialGradient scaled by Matrix(rx, ry) so it fades to 0% BEFORE top edge.
        val c0 = pal[0]
        val c1 = pal[1]
        val c2 = pal[2]
        outerGlowShader = RadialGradient(
            0f, 0f, 1f,
            intArrayOf(
                Color.argb(128, Color.red(c1), Color.green(c1), Color.blue(c1)),
                Color.argb(82, Color.red(c0), Color.green(c0), Color.blue(c0)),
                Color.argb(34, Color.red(c2), Color.green(c2), Color.blue(c2)),
                Color.argb(9, Color.red(c0), Color.green(c0), Color.blue(c0)),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0f, 0.26f, 0.54f, 0.80f, 1f),
            Shader.TileMode.CLAMP,
        )
        outerGlowPaint.shader = outerGlowShader

        // Soft diffused inner pill bloom (full-canvas rect, NEVER drawOval -> zero hard edges!)
        innerGlowShader = RadialGradient(
            0f, 0f, 1f,
            intArrayOf(
                Color.argb(110, Color.red(c0), Color.green(c0), Color.blue(c0)),
                Color.argb(46, Color.red(c1), Color.green(c1), Color.blue(c1)),
                Color.argb(10, Color.red(c2), Color.green(c2), Color.blue(c2)),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0f, 0.38f, 0.72f, 1f),
            Shader.TileMode.CLAMP,
        )
        innerGlowPaint.shader = innerGlowShader

        val waveLeft = pillRect.left + 64f * dp
        val waveRight = pillRect.right - 18f * dp
        waveBarShader = LinearGradient(
            waveLeft, pillRect.top, waveRight, pillRect.bottom,
            pal, null, Shader.TileMode.CLAMP,
        )
        barPaint.shader = waveBarShader
        layoutDirty = true
    }

    fun setConnectionState(isConnected: Boolean, rttMs: Double, err: String?) {
        connected = isConnected
        statusHint = when {
            !isConnected && !err.isNullOrBlank() -> err
            !isConnected -> "Connecting..."
            editMode -> "Tap to voice-edit selection"
            holdToTalk -> "Hold to speak"
            else -> "Tap to speak"
        }
        invalidate()
    }

    fun setLanguage(lang: String) {
        if (activeLang != lang) {
            activeLang = lang
            cachedPalKey = -1
            invalidate()
        }
    }

    fun setMode(newMode: Mode, isEdit: Boolean = false, stage: String = "Polishing") {
        val palChanged = (editMode != isEdit)
        mode = newMode
        editMode = isEdit
        stageText = stage
        if (palChanged) cachedPalKey = -1

        when (newMode) {
            Mode.RECORDING -> {
                recordStartMs = SystemClock.elapsedRealtime()
                lastTimerSec = -1L
                cachedTimerText = "0:00"
                kineticWords.clear()
                streamText = ""
                latestMicLevel = 0f
                smoothVol = 0f
                barScrollAccum = 0f
                rawLevels.fill(0f)
                startAnim()
            }
            Mode.PROCESSING -> {
                latestMicLevel = 0f
                startAnim()
            }
            Mode.IDLE -> {
                latestMicLevel = 0f
                kineticWords.clear()
                streamText = ""
                statusHint = when {
                    !connected -> "Connecting..."
                    holdToTalk -> "Hold to speak"
                    else -> "Tap to speak"
                }
                startAnim()
            }
        }
        invalidate()
    }

    fun setEditReady(hasSelection: Boolean) {
        if (mode == Mode.IDLE) {
            if (editMode != hasSelection) {
                editMode = hasSelection
                cachedPalKey = -1
            }
            if (connected) {
                statusHint = if (hasSelection) "Voice Edit selection"
                else if (holdToTalk) "Hold to speak"
                else "Tap to speak"
            }
            invalidate()
        }
    }

    /** Called lock-free from the audio capture thread — ZERO Handler spam! */
    fun updateLiveLevel(level01: Float) {
        latestMicLevel = level01.coerceIn(0f, 1f)
    }

    fun setPreview(msg: VwpProtocol.PreviewMsg) {
        if (mode != Mode.RECORDING) return
        streamText = ""
        val incoming = if (msg.words.size > 24) msg.words.takeLast(24) else msg.words
        val baseOffset = msg.words.size - incoming.size
        if (incoming.isEmpty()) return

        // 1. Preserve surviving words even when leading words scroll off (exact Linux caption.c LCP!)
        val firstNorm = normalizeKey(incoming[0].text)
        if (kineticWords.isNotEmpty()) {
            var shift = 0
            for (s in kineticWords.indices) {
                if (kineticWords[s].norm == firstNorm) {
                    shift = s
                    break
                }
            }
            if (shift > 0) {
                kineticWords.subList(0, shift).clear()
            }
        }

        // 2. Keep longest common prefix in-place so surviving words NEVER re-pop or flicker!
        var lcp = 0
        val lim = min(kineticWords.size, incoming.size)
        while (lcp < lim) {
            val kw = kineticWords[lcp]
            val iw = incoming[lcp]
            val nk = normalizeKey(iw.text)
            if (kw.norm != nk) break
            kw.committed = (baseOffset + lcp) < msg.committedWords
            if (kw.text != iw.text) {
                kw.text = iw.text
                kw.measuredW = measureWordWidth(kw.text, kw.textSizePx, kw.bold)
            }
            lcp++
        }

        // 3. Replace unstable suffix with freshly sprung words
        if (kineticWords.size > lcp) {
            kineticWords.subList(lcp, kineticWords.size).clear()
        }
        for (i in lcp until incoming.size) {
            val iw = incoming[i]
            val u = iw.loudness.toDouble().coerceIn(0.0, 1.0)
            val shaped = 0.55 * (ln1p(2.5 * u) / ln1p(2.5)) + 0.45 * u.pow(1.35)
            val px = spPx((13.0 + 8.5 * shaped).toFloat())
            val bold = u >= 0.52
            val w = measureWordWidth(iw.text, px, bold)
            kineticWords.add(
                KineticWord(
                    text = iw.text,
                    norm = normalizeKey(iw.text),
                    loudness = iw.loudness,
                    committed = (baseOffset + i) < msg.committedWords,
                    textSizePx = px,
                    bold = bold,
                    measuredW = w,
                )
            )
        }

        layoutDirty = true
        startAnim()
    }

    fun setStreamDelta(text: String) {
        streamText = text
        invalidate()
    }

    private fun normalizeKey(s: String): String {
        val sb = StringBuilder(s.length)
        for (ch in s) {
            if (ch.isLetterOrDigit()) sb.append(ch.lowercaseChar())
        }
        return sb.toString()
    }

    private fun measureWordWidth(text: String, sizePx: Float, bold: Boolean): Float {
        textPaint.textSize = sizePx
        textPaint.typeface = if (bold) boldTypeface else medTypeface
        return textPaint.measureText(text)
    }

    /** Multi-line centered word layout (up to 2 crisp lines cleanly above the pill). */
    private fun layoutKineticWords(w: Float) {
        layoutDirty = false
        if (kineticWords.isEmpty() || w <= 0f) return

        val padX = 18f * dp
        val maxW = min(max(80f, w - padX * 2f), 580f * dp)
        val spaceW = 5.5f * dp

        val lines = ArrayList<ArrayList<KineticWord>>(4)
        var curLine = ArrayList<KineticWord>(8)
        var curW = 0f

        for (kw in kineticWords) {
            kw.visible = false
            val addW = if (curLine.isEmpty()) kw.measuredW else (spaceW + kw.measuredW)
            if (curLine.isNotEmpty() && curW + addW > maxW) {
                lines.add(curLine)
                curLine = ArrayList(8)
                curLine.add(kw)
                curW = kw.measuredW
            } else {
                curLine.add(kw)
                curW += addW
            }
        }
        if (curLine.isNotEmpty()) lines.add(curLine)

        val shown = if (lines.size > 2) lines.subList(lines.size - 2, lines.size) else lines
        val captionTop = 14f * dp
        val captionBottom = pillRect.top - 10f * dp
        val captionCenterY = (captionTop + captionBottom) * 0.5f
        val lineStep = 28f * dp
        val firstBaseline = if (shown.size == 1) {
            captionCenterY + 6f * dp
        } else {
            captionCenterY - lineStep * 0.5f + 7f * dp
        }

        for (li in shown.indices) {
            val line = shown[li]
            var lineW = 0f
            for (i in line.indices) {
                lineW += line[i].measuredW + if (i > 0) spaceW else 0f
            }
            var x = (w - lineW) * 0.5f
            val y = firstBaseline + li * lineStep
            for (kw in line) {
                kw.visible = true
                kw.targetX = x
                kw.targetY = y
                if (!kw.posInit) {
                    kw.xPos.snap(x)
                    kw.yPos.snap(y)
                    kw.posInit = true
                }
                x += kw.measuredW + spaceW
            }
        }
    }

    private fun startAnim() {
        if (!animating) {
            animating = true
            lastFrameMs = SystemClock.elapsedRealtime()
            postInvalidateOnAnimation()
        }
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        cachedW = 0
        cachedH = 0
        layoutDirty = true
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val inPill = pillRect.contains(event.x, event.y) ||
            (event.y > pillRect.top - 16f * dp && event.y < height.toFloat())
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                if (inPill) {
                    if (holdToTalk) onPillPressDown?.invoke()
                    return true
                }
            }
            MotionEvent.ACTION_UP -> {
                if (holdToTalk) {
                    onPillReleaseUp?.invoke()
                } else if (inPill) {
                    onPillTap?.invoke()
                }
                return true
            }
            MotionEvent.ACTION_CANCEL -> {
                if (holdToTalk) onPillReleaseUp?.invoke()
                return true
            }
        }
        return super.onTouchEvent(event)
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return

        ensureShaders(w, h)
        if (layoutDirty) layoutKineticWords(w)

        val now = SystemClock.elapsedRealtime()
        val dt = if (lastFrameMs > 0L) ((now - lastFrameMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
        lastFrameMs = now
        animTime += dt

        // 1. Sample lock-free mic level on VSync & shift waveform smoothly at steady 30 Hz cadence
        val targetVol = if (mode == Mode.RECORDING) latestMicLevel else 0f
        smoothVol += (targetVol - smoothVol) * min(1f, dt * 16f)
        if (mode == Mode.RECORDING) {
            barScrollAccum += dt
            while (barScrollAccum >= 0.033f) {
                barScrollAccum -= 0.033f
                System.arraycopy(rawLevels, 1, rawLevels, 0, barCount - 1)
                rawLevels[barCount - 1] = smoothVol
            }
        }

        // Critically/overdamped bar springs (k=220, c=30 -> zeta=1.01, zero bounce!)
        var anyMoving = false
        for (i in 0 until barCount) {
            val tgt = if (mode == Mode.RECORDING) max(0.08f, rawLevels[i]) else 0.08f
            val acc = 220f * (tgt - barVals[i]) - 30f * barVels[i]
            barVels[i] += acc * dt
            barVals[i] = (barVals[i] + barVels[i] * dt).coerceIn(0.06f, 1f)
            if (abs(barVels[i]) > 0.01f || abs(tgt - barVals[i]) > 0.005f) anyMoving = true
        }

        // Step kinetic caption word springs
        for (kw in kineticWords) {
            if (!kw.visible) continue
            if (kw.alpha.step(1f, dt)) anyMoving = true
            if (kw.yOff.step(0f, dt)) anyMoving = true
            if (kw.pop.step(1f, dt)) anyMoving = true
            if (kw.xPos.step(kw.targetX, dt)) anyMoving = true
            if (kw.yPos.step(kw.targetY, dt)) anyMoving = true
        }

        val targetGlow = when (mode) {
            Mode.RECORDING -> 0.80f + 0.20f * smoothVol
            Mode.PROCESSING -> 0.76f
            Mode.IDLE -> if (editMode) 0.45f else 0.24f
        }
        glowAlpha += (targetGlow - glowAlpha) * min(1f, dt * 7f)
        if (abs(targetGlow - glowAlpha) > 0.008f) anyMoving = true

        // 2. Feathered smoked-obsidian backdrop (transparent at top -> dark at bottom)
        canvas.drawRect(0f, 0f, w, h, backdropPaint)

        // 3. Continuous bottom-anchored elliptical ambient glow (ZERO clipping, matches Linux Volly!)
        val driftX = sin(animTime * 1.15f) * min(42f * dp, w * 0.06f)
        val outerRx = min(w * 0.56f, 340f * dp) * (0.94f + 0.08f * smoothVol)
        val outerRy = h * (0.86f + 0.08f * smoothVol)
        outerGlowMatrix.setScale(outerRx, outerRy)
        outerGlowMatrix.postTranslate(w * 0.5f + driftX, h + 6f * dp)
        outerGlowShader?.setLocalMatrix(outerGlowMatrix)
        outerGlowPaint.alpha = (glowAlpha * 240f).toInt().coerceIn(0, 255)
        canvas.drawRect(0f, 0f, w, h, outerGlowPaint)

        // Soft diffused inner bloom behind pill (drawn on full canvas -> ZERO hard oval edges!)
        val innerRx = pillRect.width() * 0.72f
        val innerRy = pillRect.height() * 1.25f
        innerGlowMatrix.setScale(innerRx, innerRy)
        innerGlowMatrix.postTranslate(w * 0.5f - driftX * 0.4f, pillRect.centerY() + 6f * dp)
        innerGlowShader?.setLocalMatrix(innerGlowMatrix)
        innerGlowPaint.alpha = (glowAlpha * 215f).toInt().coerceIn(0, 255)
        canvas.drawRect(0f, 0f, w, h, innerGlowPaint)

        // 4. Kinetic Live Expressive Caption Bar (above the pill)
        drawKineticCaptions(canvas, w)

        // 5. Center Smoked-Obsidian Pill (fixed geometry -> zero jiggle!)
        val radius = pillRect.height() * 0.5f
        pillPaint.color = Color.argb(236, 12, 16, 23)
        canvas.drawRoundRect(pillRect, radius, radius, pillPaint)
        canvas.drawRoundRect(pillRect, radius, radius, strokePaint)

        when (mode) {
            Mode.IDLE -> drawIdlePill(canvas, pillRect)
            Mode.RECORDING -> drawRecordingPill(canvas, pillRect, now)
            Mode.PROCESSING -> drawProcessingPill(canvas, pillRect)
        }

        val keepRunning = (mode != Mode.IDLE) || anyMoving
        if (keepRunning) {
            postInvalidateOnAnimation()
        } else {
            animating = false
        }
    }

    private fun drawKineticCaptions(canvas: Canvas, w: Float) {
        if (streamText.isNotBlank()) {
            val padX = 18f * dp
            val maxW = min(max(80f, w - padX * 2f), 580f * dp)
            textPaint.typeface = medTypeface
            textPaint.textSize = spPx(15.5f)
            textPaint.color = Color.argb(245, 242, 247, 255)
            textPaint.textAlign = Paint.Align.CENTER
            var disp = streamText.trim()
            while (disp.length > 10 && textPaint.measureText(disp) > maxW) {
                disp = "…" + disp.substring(disp.length - (disp.length * 0.85f).toInt())
            }
            val cy = (14f * dp + pillRect.top - 10f * dp) * 0.5f + 5f * dp
            canvas.drawText(disp, w * 0.5f, cy, textPaint)
            return
        }

        if (kineticWords.isEmpty()) return

        val pal = cachedPal
        val activeR = Color.red(pal[2]) / 2 + 127
        val activeG = Color.green(pal[2]) / 2 + 127
        val activeB = Color.blue(pal[2]) / 2 + 127
        textPaint.textAlign = Paint.Align.LEFT

        for (kw in kineticWords) {
            if (!kw.visible) continue
            val a = (kw.alpha.value.coerceIn(0f, 1f) * if (kw.committed) 246f else 222f).toInt()
            if (a <= 2) continue

            val scale = kw.pop.value.coerceIn(0.75f, 1.05f)
            val drawX = kw.xPos.value
            val drawY = kw.yPos.value + kw.yOff.value * dp

            textPaint.textSize = kw.textSizePx * scale
            textPaint.typeface = if (kw.bold) boldTypeface else medTypeface
            textPaint.color = if (kw.committed) {
                Color.argb(a, 244, 248, 255)
            } else {
                Color.argb(a, activeR, activeG, activeB)
            }
            canvas.drawText(kw.text, drawX, drawY, textPaint)
        }
    }

    private fun drawIdlePill(canvas: Canvas, r: RectF) {
        val pal = cachedPal
        dotPaint.color = when {
            connected && editMode -> pal[0]
            connected -> Color.rgb(52, 211, 153)
            else -> Color.rgb(245, 158, 11)
        }
        canvas.drawCircle(r.left + 24f * dp, r.centerY(), 4.2f * dp, dotPaint)

        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(14f)
        textPaint.color = Color.argb(235, 238, 244, 252)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(statusHint, r.centerX() + 4f * dp, ty, textPaint)
    }

    private fun drawRecordingPill(canvas: Canvas, r: RectF, nowMs: Long) {
        val elapsedSec = max(0L, (nowMs - recordStartMs) / 1000L)
        if (elapsedSec != lastTimerSec) {
            lastTimerSec = elapsedSec
            val mins = elapsedSec / 60
            val secs = elapsedSec % 60
            cachedTimerText = if (secs < 10) "$mins:0$secs" else "$mins:$secs"
        }

        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(13f)
        textPaint.color = Color.argb(230, 232, 240, 250)
        textPaint.textAlign = Paint.Align.LEFT
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(cachedTimerText, r.left + 18f * dp, ty, textPaint)

        val waveLeft = r.left + 64f * dp
        val waveRight = r.right - 18f * dp
        val step = max(2f, (waveRight - waveLeft) / (barCount - 1).toFloat())
        barPaint.strokeWidth = max(2.2f * dp, step * 0.48f)

        val maxHalfH = r.height() * 0.34f
        for (i in 0 until barCount) {
            val halfH = max(2.2f * dp, barVals[i] * maxHalfH * (0.45f + 0.55f * barEnv[i]))
            val x = waveLeft + i * step
            canvas.drawLine(x, r.centerY() - halfH, x, r.centerY() + halfH, barPaint)
        }
    }

    private fun drawProcessingPill(canvas: Canvas, r: RectF) {
        val left = r.left + 20f * dp
        val right = r.right - 20f * dp
        barPaint.strokeWidth = 2.6f * dp
        val segs = 24
        val step = (right - left) / segs
        val phase = animTime * 4.8f
        for (i in 0 until segs) {
            val t0 = i.toFloat() / segs
            val t1 = (i + 1).toFloat() / segs
            val y0 = r.centerY() + sin(t0 * 8f + phase) * 5.0f * dp * sin(t0 * Math.PI).toFloat()
            val y1 = r.centerY() + sin(t1 * 8f + phase) * 5.0f * dp * sin(t1 * Math.PI).toFloat()
            canvas.drawLine(left + i * step, y0, left + (i + 1) * step, y1, barPaint)
        }

        pillPaint.color = Color.argb(215, 12, 16, 23)
        canvas.drawRoundRect(scrimRect, 12f * dp, 12f * dp, pillPaint)

        textPaint.typeface = boldTypeface
        textPaint.textSize = spPx(13f)
        textPaint.color = Color.argb(245, 244, 248, 255)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(stageText, r.centerX(), ty, textPaint)
    }
}
