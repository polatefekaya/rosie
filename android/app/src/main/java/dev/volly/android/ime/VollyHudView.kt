package dev.volly.android.ime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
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
import kotlin.math.cos
import kotlin.math.ln1p
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * Smoked-Obsidian Volly Voice HUD rendered natively at display refresh rate (60-120 Hz):
 *  - Top 3-color ambient bezel glow (Gemini blue for EN, Crimson for TR, Gold-Rose for Voice Edit)
 *  - Top Live Expressive Caption Bar (per-word loudness scaling + streaming delta handoff)
 *  - Center reactive glass pill with 26-bar critically-damped spring waveform or polishing ribbon
 *  - Zero redraw / 0% CPU when idle and settled!
 */
class VollyHudView(context: Context) : View(context) {

    enum class Mode { IDLE, RECORDING, PROCESSING }

    var onPillTap: (() -> Unit)? = null
    var onPillPressDown: (() -> Unit)? = null
    var onPillReleaseUp: (() -> Unit)? = null
    var holdToTalk: Boolean = false

    private val dp = resources.displayMetrics.density
    private fun spPx(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    private var mode: Mode = Mode.IDLE
    private var editMode: Boolean = false
    private var connected: Boolean = false
    private var activeLang: String = "en"
    private var stageText: String = "Polishing"
    private var statusHint: String = "Tap to speak"
    private var rttLabel: String = ""
    private var recordStartMs: Long = 0L

    private var previewWords: List<VwpProtocol.PreviewWord> = emptyList()
    private var committedCount: Int = 0
    private var streamText: String = ""

    private val barCount = 26
    private val rawLevels = FloatArray(barCount)
    private val barVals = FloatArray(barCount) { 0.08f }
    private val barVels = FloatArray(barCount)
    private var volVal = 0f
    private var volVel = 0f
    private var glowAlpha = 0.25f
    private var animTime = 0f
    private var lastFrameMs = 0L
    private var animating = false

    private val pillRect = RectF()
    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE }
    private val glowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeCap = Paint.Cap.ROUND }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    private val boldTypeface = Typeface.create("sans-serif", Typeface.BOLD)
    private val medTypeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    private val regTypeface = Typeface.create("sans-serif", Typeface.NORMAL)

    private fun paletteColors(): IntArray = when {
        editMode -> intArrayOf(
            Color.rgb(245, 158, 11),
            Color.rgb(244, 114, 182),
            Color.rgb(251, 191, 36),
        )
        activeLang.equals("tr", ignoreCase = true) -> intArrayOf(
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

    fun setConnectionState(isConnected: Boolean, rttMs: Double, err: String?) {
        connected = isConnected
        rttLabel = if (isConnected && rttMs > 0.0) String.format("%.0f ms", rttMs) else ""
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
        activeLang = lang
        invalidate()
    }

    fun setMode(newMode: Mode, isEdit: Boolean = false, stage: String = "Polishing") {
        mode = newMode
        editMode = isEdit
        stageText = stage
        if (newMode == Mode.RECORDING) {
            recordStartMs = SystemClock.elapsedRealtime()
            previewWords = emptyList()
            streamText = ""
            rawLevels.fill(0f)
            startAnim()
        } else if (newMode == Mode.PROCESSING) {
            startAnim()
        } else {
            previewWords = emptyList()
            streamText = ""
            statusHint = when {
                !connected -> "Connecting..."
                holdToTalk -> "Hold to speak"
                else -> "Tap to speak"
            }
            startAnim() // smooth settle back to idle
        }
        invalidate()
    }

    fun setEditReady(hasSelection: Boolean) {
        if (mode == Mode.IDLE) {
            editMode = hasSelection
            if (connected) {
                statusHint = if (hasSelection) "Voice Edit selection" else if (holdToTalk) "Hold to speak" else "Tap to speak"
            }
            invalidate()
        }
    }

    fun pushAudioLevel(level01: Float) {
        System.arraycopy(rawLevels, 1, rawLevels, 0, barCount - 1)
        rawLevels[barCount - 1] = level01.coerceIn(0f, 1f)
        startAnim()
    }

    fun setPreview(msg: VwpProtocol.PreviewMsg) {
        previewWords = msg.words
        committedCount = msg.committedWords
        streamText = ""
        invalidate()
    }

    fun setStreamDelta(text: String) {
        streamText = text
        invalidate()
    }

    private fun startAnim() {
        if (!animating) {
            animating = true
            lastFrameMs = SystemClock.elapsedRealtime()
            postInvalidateOnAnimation()
        }
    }

    private fun stepSpring(v: Float, vel: Float, target: Float, k: Float, c: Float, dt: Float): Pair<Float, Float> {
        val acc = k * (target - v) - c * vel
        val nv = vel + acc * dt
        val nx = v + nv * dt
        return nx to nv
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val inPill = pillRect.contains(event.x, event.y) ||
            (event.y > height * 0.35f && event.y < height * 0.98f)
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

        val now = SystemClock.elapsedRealtime()
        val dt = if (lastFrameMs > 0L) ((now - lastFrameMs) / 1000f).coerceIn(0.001f, 0.05f) else 0.016f
        lastFrameMs = now
        animTime += dt

        val pal = paletteColors()

        // Step physics springs
        val targetVol = if (mode == Mode.RECORDING) rawLevels[barCount - 1] else 0f
        val (nv, nvel) = stepSpring(volVal, volVel, targetVol, 250f, 21f, dt)
        volVal = nv.coerceIn(0f, 1f)
        volVel = nvel

        var maxMotion = abs(volVel)
        for (i in 0 until barCount) {
            val target = if (mode == Mode.RECORDING) max(0.08f, rawLevels[i]) else 0.08f
            val (bx, bv) = stepSpring(barVals[i], barVels[i], target, 320f, 22f, dt)
            barVals[i] = bx.coerceIn(0.06f, 1f)
            barVels[i] = bv
            maxMotion = max(maxMotion, abs(bv))
        }

        val targetGlow = when (mode) {
            Mode.RECORDING -> 0.85f + 0.15f * volVal
            Mode.PROCESSING -> 0.78f
            Mode.IDLE -> if (editMode) 0.45f else 0.24f
        }
        glowAlpha += (targetGlow - glowAlpha) * min(1f, dt * 8f)

        // 1. Top bezel 3-color ambient glow (matches Linux/Windows Volly HUD!)
        val glowR = w * 0.56f
        val glowCx = w * 0.5f + sin(animTime * 1.4f) * (w * 0.06f)
        val glowColor = pal[1]
        val alphaInt = (glowAlpha * 115f).toInt().coerceIn(0, 180)
        glowPaint.shader = RadialGradient(
            glowCx, -12f * dp, glowR,
            intArrayOf(
                Color.argb(alphaInt, Color.red(glowColor), Color.green(glowColor), Color.blue(glowColor)),
                Color.argb((alphaInt * 0.45f).toInt(), Color.red(pal[0]), Color.green(pal[0]), Color.blue(pal[0])),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0f, 0.45f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawRect(0f, 0f, w, h, glowPaint)

        // 2. Top Live Expressive Caption Bar (shows real-time preview OR streaming delta!)
        drawCaptionStrip(canvas, w, pal)

        // 3. Center Frosted Smoked-Obsidian Glass Pill
        val basePillW = min(w - 36f * dp, if (mode == Mode.RECORDING) 288f * dp + 18f * dp * volVal else 264f * dp)
        val pillH = 54f * dp
        val pillCy = h - 38f * dp
        pillRect.set((w - basePillW) * 0.5f, pillCy - pillH * 0.5f, (w + basePillW) * 0.5f, pillCy + pillH * 0.5f)
        val radius = pillH * 0.5f

        // Soft under-pill ambient halo
        glowPaint.shader = RadialGradient(
            w * 0.5f, pillCy + 4f * dp, basePillW * 0.62f,
            intArrayOf(
                Color.argb((glowAlpha * 95f).toInt().coerceIn(0, 140), Color.red(pal[0]), Color.green(pal[0]), Color.blue(pal[0])),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0f, 1f),
            Shader.TileMode.CLAMP,
        )
        canvas.drawOval(pillRect.left - 18f * dp, pillRect.top - 10f * dp, pillRect.right + 18f * dp, pillRect.bottom + 14f * dp, glowPaint)

        // Smoked obsidian fill
        pillPaint.shader = null
        pillPaint.color = Color.argb(238, 13, 17, 24)
        canvas.drawRoundRect(pillRect, radius, radius, pillPaint)

        // Luminous hairline rim gradient
        strokePaint.strokeWidth = 1.25f * dp
        strokePaint.shader = LinearGradient(
            pillRect.left, pillRect.top, pillRect.right, pillRect.bottom,
            intArrayOf(
                Color.argb(130, Color.red(pal[0]), Color.green(pal[0]), Color.blue(pal[0])),
                Color.argb(60, 255, 255, 255),
                Color.argb(130, Color.red(pal[2]), Color.green(pal[2]), Color.blue(pal[2])),
            ),
            null,
            Shader.TileMode.CLAMP,
        )
        canvas.drawRoundRect(pillRect, radius, radius, strokePaint)

        when (mode) {
            Mode.IDLE -> drawIdlePill(canvas, pillRect, pal)
            Mode.RECORDING -> drawRecordingPill(canvas, pillRect, pal, now)
            Mode.PROCESSING -> drawProcessingPill(canvas, pillRect, pal)
        }

        // Keep ticking only while active or settling (0.0% idle CPU!)
        val keepRunning = (mode != Mode.IDLE) || maxMotion > 0.015f || abs(targetGlow - glowAlpha) > 0.01f
        if (keepRunning) {
            postInvalidateOnAnimation()
        } else {
            animating = false
        }
    }

    private fun drawCaptionStrip(canvas: Canvas, w: Float, pal: IntArray) {
        val cy = 34f * dp
        val padX = 18f * dp
        val maxW = w - padX * 2f

        if (streamText.isNotBlank()) {
            textPaint.typeface = medTypeface
            textPaint.textSize = spPx(15.5f)
            textPaint.color = Color.argb(245, 242, 247, 255)
            textPaint.textAlign = Paint.Align.CENTER
            var disp = streamText.trim()
            while (disp.length > 10 && textPaint.measureText(disp) > maxW) {
                disp = "…" + disp.substring(disp.length - (disp.length * 0.85f).toInt())
            }
            canvas.drawText(disp, w * 0.5f, cy + 5f * dp, textPaint)
            return
        }

        if (previewWords.isEmpty()) {
            if (mode == Mode.IDLE && rttLabel.isNotEmpty()) {
                textPaint.typeface = regTypeface
                textPaint.textSize = spPx(11.5f)
                textPaint.color = Color.argb(120, 180, 198, 220)
                textPaint.textAlign = Paint.Align.CENTER
                canvas.drawText("TLS 1.3 · $rttLabel", w * 0.5f, cy, textPaint)
            }
            return
        }

        // Expressive per-word loudness typography (matches desktop volly_expressive_px!)
        val tail = if (previewWords.size > 10) previewWords.takeLast(10) else previewWords
        val spaceW = 6f * dp
        val widths = FloatArray(tail.size)
        val sizes = FloatArray(tail.size)
        var totalW = 0f

        for (i in tail.indices) {
            val u = tail[i].loudness.toDouble().coerceIn(0.0, 1.0)
            val shaped = 0.55 * (ln1p(2.5 * u) / ln1p(2.5)) + 0.45 * u.pow(1.35)
            val px = spPx((13.5 + 10.0 * shaped).toFloat())
            sizes[i] = px
            textPaint.textSize = px
            textPaint.typeface = if (u >= 0.55) boldTypeface else medTypeface
            widths[i] = textPaint.measureText(tail[i].text)
            totalW += widths[i] + if (i > 0) spaceW else 0f
        }

        // Trim oldest words if wider than screen so the latest spoken words stay crisp & centered!
        var startIdx = 0
        while (startIdx < tail.size - 1 && totalW > maxW) {
            totalW -= widths[startIdx] + spaceW
            startIdx++
        }

        var x = (w - totalW) * 0.5f
        val baseline = cy + 7f * dp
        textPaint.textAlign = Paint.Align.LEFT
        val baseOffset = previewWords.size - tail.size
        for (i in startIdx until tail.size) {
            val word = tail[i]
            val committed = (baseOffset + i) < committedCount
            textPaint.textSize = sizes[i]
            textPaint.typeface = if (word.loudness >= 0.55f) boldTypeface else medTypeface
            textPaint.color = if (committed) {
                Color.argb(245, 244, 248, 255)
            } else {
                Color.argb(210, Color.red(pal[2]) / 2 + 127, Color.green(pal[2]) / 2 + 127, Color.blue(pal[2]) / 2 + 127)
            }
            canvas.drawText(word.text, x, baseline, textPaint)
            x += widths[i] + spaceW
        }
    }

    private fun drawIdlePill(canvas: Canvas, r: RectF, pal: IntArray) {
        // Status dot
        dotPaint.color = when {
            connected && editMode -> pal[0]
            connected -> Color.rgb(52, 211, 153)
            else -> Color.rgb(245, 158, 11)
        }
        val dotX = r.left + 26f * dp
        canvas.drawCircle(dotX, r.centerY(), 4.5f * dp, dotPaint)

        // Prompt label
        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(14.5f)
        textPaint.color = Color.argb(235, 238, 244, 252)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(statusHint, r.centerX() + 4f * dp, ty, textPaint)
    }

    private fun drawRecordingPill(canvas: Canvas, r: RectF, pal: IntArray, nowMs: Long) {
        val elapsedSec = max(0L, (nowMs - recordStartMs) / 1000L)
        val timer = String.format("%d:%02d", elapsedSec / 60, elapsedSec % 60)

        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(13.5f)
        textPaint.color = Color.argb(230, 232, 240, 250)
        textPaint.textAlign = Paint.Align.LEFT
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(timer, r.left + 20f * dp, ty, textPaint)

        // 26-bar spring-damped gradient waveform
        val waveLeft = r.left + 68f * dp
        val waveRight = r.right - 22f * dp
        val waveW = max(40f, waveRight - waveLeft)
        val step = waveW / (barCount - 1).toFloat()
        barPaint.strokeWidth = max(2.2f * dp, step * 0.48f)
        barPaint.shader = LinearGradient(waveLeft, r.top, waveRight, r.bottom, pal, null, Shader.TileMode.CLAMP)

        val maxHalfH = r.height() * 0.34f
        for (i in 0 until barCount) {
            val env = sin(Math.PI * i.toDouble() / (barCount - 1).toDouble()).toFloat().pow(0.45f)
            val halfH = max(2.2f * dp, barVals[i] * maxHalfH * (0.45f + 0.55f * env))
            val x = waveLeft + i * step
            canvas.drawLine(x, r.centerY() - halfH, x, r.centerY() + halfH, barPaint)
        }
    }

    private fun drawProcessingPill(canvas: Canvas, r: RectF, pal: IntArray) {
        // Flowing 3-color ribbon behind centered stage text
        val left = r.left + 22f * dp
        val right = r.right - 22f * dp
        barPaint.strokeWidth = 2.8f * dp
        barPaint.shader = LinearGradient(left, r.top, right, r.bottom, pal, null, Shader.TileMode.CLAMP)
        val segs = 28
        val step = (right - left) / segs
        for (i in 0 until segs) {
            val t0 = i.toFloat() / segs
            val t1 = (i + 1).toFloat() / segs
            val y0 = r.centerY() + sin(t0 * 8f + animTime * 5.2f) * 6f * dp * sin(t0 * Math.PI).toFloat()
            val y1 = r.centerY() + sin(t1 * 8f + animTime * 5.2f) * 6f * dp * sin(t1 * Math.PI).toFloat()
            canvas.drawLine(left + i * step, y0, left + (i + 1) * step, y1, barPaint)
        }

        // Scrim + crisp stage label
        pillPaint.color = Color.argb(200, 13, 17, 24)
        canvas.drawRoundRect(r.centerX() - 48f * dp, r.centerY() - 13f * dp, r.centerX() + 48f * dp, r.centerY() + 13f * dp, 13f * dp, 13f * dp, pillPaint)

        textPaint.typeface = boldTypeface
        textPaint.textSize = spPx(13.5f)
        textPaint.color = Color.argb(245, 244, 248, 255)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(stageText, r.centerX(), ty, textPaint)
    }
}
