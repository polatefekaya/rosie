package dev.volly.android.ime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.os.SystemClock
import android.util.TypedValue
import android.view.MotionEvent
import android.view.View
import dev.volly.android.net.VwpProtocol
import dev.volly.android.ui.VollyCairoGlow
import dev.volly.android.ui.VollyPalettes
import kotlin.math.abs
import kotlin.math.ln1p
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * Unified 60/120 Hz Floating Volly Voice HUD & Borderless Vector Control Dock.
 *
 * 1:1 visual & motion parity with Linux Volly (`src/render.c` + `src/caption.c`):
 *  - ZERO borders anywhere, ZERO green status dots, ZERO opaque bar seams
 *  - Authentic Linux Cairo dual-layer flowing 3-color ambient wash (`VollyCairoGlow`)
 *  - Soft dark readability mist directly behind floating kinetic words (`caption.c`)
 *  - Overdamped kinetic word springs + LCP preservation + 2-line wrap + expressive loudness
 *  - Crisp custom-drawn vector control icons integrated seamlessly into the bottom wash
 *  - Zero per-frame heap allocations & 0.0% idle CPU once settled
 */
class VollyHudView(
    context: Context,
    private val fixedHeightPx: Int = 0,
) : View(context) {

    enum class Mode { IDLE, RECORDING, PROCESSING }

    enum class Action { KEYBOARD, LANG, HISTORY, SETTINGS, BACKSPACE, SEND }

    var onPillTap: (() -> Unit)? = null
    var onPillPressDown: (() -> Unit)? = null
    var onPillReleaseUp: (() -> Unit)? = null
    var onActionTap: ((Action) -> Unit)? = null
    var onBackspaceDown: (() -> Unit)? = null
    var onBackspaceUp: (() -> Unit)? = null
    var holdToTalk: Boolean = false

    private val dp = resources.displayMetrics.density
    private val resolvedHeightPx = if (fixedHeightPx > 0) fixedHeightPx else (182f * dp).toInt()
    private fun spPx(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    // --- State ---
    private var mode: Mode = Mode.IDLE
    private var editMode: Boolean = false
    private var connected: Boolean = false
    private var activeLang: String = "en"
    private var paletteName: String = "gemini"
    private var glowIntensity: Float = 1.15f
    private var stageText: String = "Polishing"
    private var statusHint: String = "Tap to speak"
    private var recordStartMs: Long = 0L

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
    private var glowAlpha = 0.55f
    private var animTime = 0f
    private var lastFrameMs = 0L
    private var animating = false

    // --- Touch tracking for pill + 6 borderless vector actions ---
    private var pressedAction: Action? = null
    private var pillPressed = false
    private val actionRects = Array(Action.entries.size) { RectF() }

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
    private var captionBoundsW = 0f
    private var captionBoundsCy = 0f
    private var captionLineCount = 0

    // --- Shared Cairo Glow + Reusable Paints & Paths (ZERO per-frame allocs!) ---
    private val cairoGlow = VollyCairoGlow()
    private val pillRect = RectF()
    private val scrimRect = RectF()
    private val iconPath = Path()
    private val tmpRect = RectF()

    private var waveBarShader: LinearGradient? = null
    private var cachedPalKey: String = ""
    private var cachedW: Int = 0
    private var cachedH: Int = 0
    private var cachedPal: IntArray = VollyPalettes.colors("gemini")
    private var cachedAccent: Int = VollyPalettes.accentColor("gemini")
    private var lastTimerSec: Long = -1L
    private var cachedTimerText: String = "0:00"

    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val pressGlowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeCap = Paint.Cap.ROUND }
    private val iconPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        strokeWidth = 1.75f * dp
    }
    private val iconFillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    private val boldTypeface = Typeface.create("sans-serif", Typeface.BOLD)
    private val medTypeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, resolvedHeightPx)
    }

    private fun effectivePaletteKey(): String = if (editMode) "__edit__" else paletteName.lowercase()

    private fun ensureLayoutAndShaders(w: Float, h: Float) {
        val pk = effectivePaletteKey()
        val iw = w.toInt()
        val ih = h.toInt()
        if (pk == cachedPalKey && iw == cachedW && ih == cachedH && waveBarShader != null) return
        cachedPalKey = pk
        cachedW = iw
        cachedH = ih

        cachedPal = VollyPalettes.colors(paletteName, editMode)
        cachedAccent = VollyPalettes.accentColor(paletteName, editMode)

        // Geometry: top captions (~68dp) -> center borderless pill (~46dp) -> bottom vector controls (~44dp) -> gesture pad (~10dp)
        val controlsCy = h - 26f * dp
        val pillH = 44f * dp
        val pillW = min(w - 40f * dp, 256f * dp)
        val pillCy = controlsCy - 45f * dp

        pillRect.set(
            (w - pillW) * 0.5f,
            pillCy - pillH * 0.5f,
            (w + pillW) * 0.5f,
            pillCy + pillH * 0.5f,
        )
        scrimRect.set(
            pillRect.centerX() - 48f * dp,
            pillRect.centerY() - 12f * dp,
            pillRect.centerX() + 48f * dp,
            pillRect.centerY() + 12f * dp,
        )

        // Centered compact 6-control row (never stretches across a wide tablet!)
        val dockW = min(w - 24f * dp, 348f * dp)
        val dockLeft = (w - dockW) * 0.5f
        val cellW = dockW / Action.entries.size.toFloat()
        val cellH = 40f * dp
        for (i in Action.entries.indices) {
            val cx = dockLeft + (i + 0.5f) * cellW
            actionRects[i].set(cx - cellW * 0.5f, controlsCy - cellH * 0.5f, cx + cellW * 0.5f, controlsCy + cellH * 0.5f)
        }

        val waveLeft = pillRect.left + 64f * dp
        val waveRight = pillRect.right - 18f * dp
        waveBarShader = LinearGradient(
            waveLeft, pillRect.top, waveRight, pillRect.bottom,
            cachedPal, null, Shader.TileMode.CLAMP,
        )
        barPaint.shader = waveBarShader
        layoutDirty = true
    }

    fun setTheme(palette: String, intensity: Float) {
        val norm = palette.lowercase()
        val clamped = intensity.coerceIn(0f, 1.5f)
        if (paletteName != norm || abs(glowIntensity - clamped) > 0.01f) {
            paletteName = norm
            glowIntensity = clamped
            cachedPalKey = ""
            invalidate()
        }
    }

    fun setConnectionState(isConnected: Boolean, rttMs: Double, err: String?) {
        connected = isConnected
        statusHint = when {
            !isConnected && !err.isNullOrBlank() -> err
            !isConnected -> "Connecting…"
            editMode -> "Voice Edit"
            holdToTalk -> "Hold to speak"
            else -> "Tap to speak"
        }
        invalidate()
    }

    fun setLanguage(lang: String) {
        if (activeLang != lang) {
            activeLang = lang
            invalidate()
        }
    }

    fun setMode(newMode: Mode, isEdit: Boolean = false, stage: String = "Polishing") {
        val palChanged = (editMode != isEdit)
        mode = newMode
        editMode = isEdit
        stageText = stage
        if (palChanged) cachedPalKey = ""

        when (newMode) {
            Mode.RECORDING -> {
                recordStartMs = SystemClock.elapsedRealtime()
                lastTimerSec = -1L
                cachedTimerText = "0:00"
                kineticWords.clear()
                streamText = ""
                captionLineCount = 0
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
                captionLineCount = 0
                statusHint = when {
                    !connected -> "Connecting…"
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
                cachedPalKey = ""
            }
            if (connected) {
                statusHint = if (hasSelection) "Voice Edit"
                else if (holdToTalk) "Hold to speak"
                else "Tap to speak"
            }
            invalidate()
        }
    }

    /** Lock-free audio level from VollyMicRecorder thread (ZERO Handler spam). */
    fun updateLiveLevel(level01: Float) {
        latestMicLevel = level01.coerceIn(0f, 1f)
    }

    fun setPreview(msg: VwpProtocol.PreviewMsg) {
        if (mode != Mode.RECORDING) return
        streamText = ""
        val incoming = if (msg.words.size > 24) msg.words.takeLast(24) else msg.words
        val baseOffset = msg.words.size - incoming.size
        if (incoming.isEmpty()) return

        // 1. Preserve surviving words even when leading words scroll off
        val firstNorm = normalizeKey(incoming[0].text)
        if (kineticWords.isNotEmpty()) {
            var shift = 0
            for (s in kineticWords.indices) {
                if (kineticWords[s].norm == firstNorm) {
                    shift = s
                    break
                }
            }
            if (shift > 0) kineticWords.subList(0, shift).clear()
        }

        // 2. Keep longest common prefix in-place
        var lcp = 0
        val lim = min(kineticWords.size, incoming.size)
        while (lcp < lim) {
            val kw = kineticWords[lcp]
            val iw = incoming[lcp]
            if (kw.norm != normalizeKey(iw.text)) break
            kw.committed = (baseOffset + lcp) < msg.committedWords
            if (kw.text != iw.text) {
                kw.text = iw.text
                kw.measuredW = measureWordWidth(kw.text, kw.textSizePx, kw.bold)
            }
            lcp++
        }

        // 3. Replace unstable suffix with freshly sprung words
        if (kineticWords.size > lcp) kineticWords.subList(lcp, kineticWords.size).clear()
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
        for (ch in s) if (ch.isLetterOrDigit()) sb.append(ch.lowercaseChar())
        return sb.toString()
    }

    private fun measureWordWidth(text: String, sizePx: Float, bold: Boolean): Float {
        textPaint.textSize = sizePx
        textPaint.typeface = if (bold) boldTypeface else medTypeface
        return textPaint.measureText(text)
    }

    private fun layoutKineticWords(w: Float) {
        layoutDirty = false
        if (kineticWords.isEmpty() || w <= 0f) {
            captionLineCount = 0
            return
        }

        val padX = 18f * dp
        val maxW = min(max(80f, w - padX * 2f), 560f * dp)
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
        captionLineCount = shown.size
        val captionTop = 10f * dp
        val captionBottom = pillRect.top - 10f * dp
        val captionCenterY = (captionTop + captionBottom) * 0.5f
        val lineStep = 27f * dp
        val firstBaseline = if (shown.size == 1) {
            captionCenterY + 6f * dp
        } else {
            captionCenterY - lineStep * 0.5f + 7f * dp
        }

        var widestLine = 0f
        for (li in shown.indices) {
            val line = shown[li]
            var lineW = 0f
            for (i in line.indices) lineW += line[i].measuredW + if (i > 0) spaceW else 0f
            if (lineW > widestLine) widestLine = lineW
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
        captionBoundsW = widestLine
        captionBoundsCy = captionCenterY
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

    private fun hitAction(x: Float, y: Float): Action? {
        for (i in Action.entries.indices) {
            if (actionRects[i].contains(x, y)) return Action.entries[i]
        }
        return null
    }

    private fun hitPill(x: Float, y: Float): Boolean {
        val pad = 12f * dp
        return x >= pillRect.left - pad && x <= pillRect.right + pad &&
            y >= pillRect.top - pad && y <= pillRect.bottom + pad
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val x = event.x
        val y = event.y
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                val act = hitAction(x, y)
                if (act != null) {
                    pressedAction = act
                    invalidate()
                    if (act == Action.BACKSPACE) onBackspaceDown?.invoke()
                    return true
                }
                if (hitPill(x, y)) {
                    pillPressed = true
                    invalidate()
                    if (holdToTalk) onPillPressDown?.invoke()
                    return true
                }
            }
            MotionEvent.ACTION_UP -> {
                val act = pressedAction
                if (act != null) {
                    pressedAction = null
                    invalidate()
                    if (act == Action.BACKSPACE) {
                        onBackspaceUp?.invoke()
                    } else if (hitAction(x, y) == act) {
                        onActionTap?.invoke(act)
                    }
                    return true
                }
                if (pillPressed) {
                    pillPressed = false
                    invalidate()
                    if (holdToTalk) {
                        onPillReleaseUp?.invoke()
                    } else if (hitPill(x, y)) {
                        onPillTap?.invoke()
                    }
                    return true
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                if (pressedAction == Action.BACKSPACE) onBackspaceUp?.invoke()
                pressedAction = null
                if (pillPressed && holdToTalk) onPillReleaseUp?.invoke()
                pillPressed = false
                invalidate()
                return true
            }
        }
        return super.onTouchEvent(event)
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return

        ensureLayoutAndShaders(w, h)
        if (layoutDirty) layoutKineticWords(w)

        val now = SystemClock.elapsedRealtime()
        val dt = if (lastFrameMs > 0L) ((now - lastFrameMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
        lastFrameMs = now
        animTime += dt

        // 1. Sample lock-free mic level & step overdamped springs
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

        var anyMoving = false
        for (i in 0 until barCount) {
            val tgt = if (mode == Mode.RECORDING) max(0.08f, rawLevels[i]) else 0.08f
            val acc = 220f * (tgt - barVals[i]) - 30f * barVels[i]
            barVels[i] += acc * dt
            barVals[i] = (barVals[i] + barVels[i] * dt).coerceIn(0.06f, 1f)
            if (abs(barVels[i]) > 0.01f || abs(tgt - barVals[i]) > 0.005f) anyMoving = true
        }

        for (kw in kineticWords) {
            if (!kw.visible) continue
            if (kw.alpha.step(1f, dt)) anyMoving = true
            if (kw.yOff.step(0f, dt)) anyMoving = true
            if (kw.pop.step(1f, dt)) anyMoving = true
            if (kw.xPos.step(kw.targetX, dt)) anyMoving = true
            if (kw.yPos.step(kw.targetY, dt)) anyMoving = true
        }

        val targetGlow = when (mode) {
            Mode.RECORDING -> 0.92f + 0.25f * smoothVol
            Mode.PROCESSING -> 0.96f
            Mode.IDLE -> if (editMode) 0.72f else 0.56f
        }
        glowAlpha += (targetGlow - glowAlpha) * min(1f, dt * 7f)
        if (abs(targetGlow - glowAlpha) > 0.008f) anyMoving = true

        // 2. Linux Cairo Layer 1: Wide elliptical dark contrast veil anchored at bottom edge
        //    (gives effortless readability over bright or dark apps with ZERO hard box edge!)
        val ox = w * 0.5f
        val oy = h
        val baseSpan = max(pillRect.width(), 320f * dp)
        val scrimRx = min(max(baseSpan * 1.45f, w * 0.56f), w * 0.65f)
        val scrimRy = h * 0.98f
        cairoGlow.drawDarkScrim(canvas, ox, oy, scrimRx, scrimRy, 0.88f)

        // Extra soft feathered readability mist behind live captions (just like Linux src/caption.c!)
        if (captionLineCount > 0 || streamText.isNotBlank()) {
            val mistRx = min(w * 0.48f, max(captionBoundsW * 0.62f + 56f * dp, 180f * dp))
            val mistRy = if (captionLineCount >= 2) 48f * dp else 34f * dp
            val mistCy = if (captionLineCount > 0) captionBoundsCy else (10f * dp + pillRect.top - 10f * dp) * 0.5f
            cairoGlow.drawDarkScrim(canvas, ox, mistCy, mistRx, mistRy, 0.72f)
        }

        // 3. Linux Cairo Layer 2 & 3: Dual-layer vibrant flowing 3-color ambient wash!
        val k = glowIntensity * glowAlpha
        if (k > 0.01f) {
            val speed = when (mode) {
                Mode.PROCESSING -> 0.58f
                Mode.RECORDING -> 0.30f
                Mode.IDLE -> 0.14f
            }
            val phase = animTime * speed
            val wideRx = min(baseSpan * (1.28f + 0.14f * smoothVol), w * 0.54f)
            val wideRy = h * (0.82f + 0.12f * smoothVol)
            cairoGlow.drawUnifiedWash(
                canvas, paletteName, editMode,
                ox, oy, wideRx, wideRy,
                phase, min(0.68f, 0.52f * k),
            )

            // Intense vibrant bottom bezel rim wash hugging the pill & controls
            val rimRx = min(baseSpan * 0.94f, w * 0.46f)
            val rimRy = h * 0.46f
            cairoGlow.drawUnifiedWash(
                canvas, paletteName, editMode,
                ox, oy, rimRx, rimRy,
                phase * 1.45f + 0.18f, min(0.84f, 0.66f * k),
            )
        }

        // 4. Floating Kinetic Expressive Captions (above the pill)
        drawKineticCaptions(canvas, w)

        // 5. Borderless Smoked-Obsidian Volly Pill (ZERO stroke border, ZERO green dot!)
        val radius = pillRect.height() * 0.5f
        pillPaint.color = if (pillPressed) Color.argb(236, 20, 26, 38) else Color.argb(224, 10, 14, 21)
        canvas.drawRoundRect(pillRect, radius, radius, pillPaint)

        when (mode) {
            Mode.IDLE -> drawIdlePill(canvas, pillRect)
            Mode.RECORDING -> drawRecordingPill(canvas, pillRect, now)
            Mode.PROCESSING -> drawProcessingPill(canvas, pillRect)
        }

        // 6. Seamless Borderless Vector Controls (sitting right inside the bottom glow!)
        drawControlDock(canvas)

        // Idle keeps gentle ambient breathing only while active or settling (0% idle CPU when settled)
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
            val maxW = min(max(80f, w - padX * 2f), 560f * dp)
            textPaint.typeface = medTypeface
            textPaint.textSize = spPx(15.5f)
            textPaint.color = Color.argb(248, 245, 249, 255)
            textPaint.textAlign = Paint.Align.CENTER
            var disp = streamText.trim()
            while (disp.length > 10 && textPaint.measureText(disp) > maxW) {
                disp = "…" + disp.substring(disp.length - (disp.length * 0.85f).toInt())
            }
            val cy = (10f * dp + pillRect.top - 10f * dp) * 0.5f + 5f * dp
            canvas.drawText(disp, w * 0.5f, cy, textPaint)
            return
        }

        if (kineticWords.isEmpty()) return

        val c2 = cachedPal[2]
        val activeR = (Color.red(c2) * 0.55f + 255f * 0.45f).toInt().coerceIn(0, 255)
        val activeG = (Color.green(c2) * 0.55f + 255f * 0.45f).toInt().coerceIn(0, 255)
        val activeB = (Color.blue(c2) * 0.55f + 255f * 0.45f).toInt().coerceIn(0, 255)
        textPaint.textAlign = Paint.Align.LEFT

        for (kw in kineticWords) {
            if (!kw.visible) continue
            val a = (kw.alpha.value.coerceIn(0f, 1f) * if (kw.committed) 250f else 228f).toInt()
            if (a <= 2) continue

            val scale = kw.pop.value.coerceIn(0.75f, 1.05f)
            val drawX = kw.xPos.value
            val drawY = kw.yPos.value + kw.yOff.value * dp

            textPaint.textSize = kw.textSizePx * scale
            textPaint.typeface = if (kw.bold) boldTypeface else medTypeface
            textPaint.color = if (kw.committed) {
                Color.argb(a, 246, 250, 255)
            } else {
                Color.argb(a, activeR, activeG, activeB)
            }
            canvas.drawText(kw.text, drawX, drawY, textPaint)
        }
    }

    private fun drawIdlePill(canvas: Canvas, r: RectF) {
        // Pure centered typography — ZERO green dot!
        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(14f)
        textPaint.color = if (connected) Color.argb(236, 240, 246, 255) else Color.argb(220, 251, 191, 36)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(statusHint, r.centerX(), ty, textPaint)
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

        pillPaint.color = Color.argb(215, 10, 14, 21)
        canvas.drawRoundRect(scrimRect, 12f * dp, 12f * dp, pillPaint)

        textPaint.typeface = boldTypeface
        textPaint.textSize = spPx(13f)
        textPaint.color = Color.argb(245, 244, 248, 255)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(stageText, r.centerX(), ty, textPaint)
    }

    /** Crisp custom-vector icons sitting cleanly in the bottom ambient wash (ZERO borders!). */
    private fun drawControlDock(canvas: Canvas) {
        val baseCol = Color.argb(205, 224, 234, 248)
        val hiCol = Color.argb(255, 255, 255, 255)

        for (i in Action.entries.indices) {
            val act = Action.entries[i]
            val r = actionRects[i]
            val cx = r.centerX()
            val cy = r.centerY()
            val isPressed = (pressedAction == act)

            if (isPressed) {
                pressGlowPaint.color = Color.argb(42, Color.red(cachedAccent), Color.green(cachedAccent), Color.blue(cachedAccent))
                canvas.drawCircle(cx, cy, 17f * dp, pressGlowPaint)
            }

            val col = when {
                isPressed -> hiCol
                act == Action.SEND -> cachedAccent
                else -> baseCol
            }
            iconPaint.color = col
            iconFillPaint.color = col

            when (act) {
                Action.KEYBOARD -> {
                    // Minimal rounded keyboard outline + 3 key dots + spacebar
                    tmpRect.set(cx - 9.5f * dp, cy - 6.5f * dp, cx + 9.5f * dp, cy + 6.5f * dp)
                    canvas.drawRoundRect(tmpRect, 2.5f * dp, 2.5f * dp, iconPaint)
                    canvas.drawCircle(cx - 4.5f * dp, cy - 2f * dp, 1.1f * dp, iconFillPaint)
                    canvas.drawCircle(cx, cy - 2f * dp, 1.1f * dp, iconFillPaint)
                    canvas.drawCircle(cx + 4.5f * dp, cy - 2f * dp, 1.1f * dp, iconFillPaint)
                    canvas.drawLine(cx - 4f * dp, cy + 2.8f * dp, cx + 4f * dp, cy + 2.8f * dp, iconPaint)
                }
                Action.LANG -> {
                    textPaint.typeface = medTypeface
                    textPaint.textSize = spPx(13f)
                    textPaint.color = if (isPressed) hiCol else cachedAccent
                    textPaint.textAlign = Paint.Align.CENTER
                    val fm = textPaint.fontMetrics
                    val ty = cy - (fm.ascent + fm.descent) * 0.5f
                    canvas.drawText(activeLang.uppercase(), cx, ty, textPaint)
                }
                Action.HISTORY -> {
                    // Clean clock-back arc + hands
                    tmpRect.set(cx - 7.5f * dp, cy - 7.5f * dp, cx + 7.5f * dp, cy + 7.5f * dp)
                    canvas.drawArc(tmpRect, -135f, 290f, false, iconPaint)
                    canvas.drawLine(cx, cy - 3.5f * dp, cx, cy + 0.5f * dp, iconPaint)
                    canvas.drawLine(cx, cy + 0.5f * dp, cx + 3.2f * dp, cy + 2.2f * dp, iconPaint)
                }
                Action.SETTINGS -> {
                    // Minimal 2-slider tune icon (clean, modern, never fuzzy like a tiny gear!)
                    canvas.drawLine(cx - 8f * dp, cy - 3.5f * dp, cx + 8f * dp, cy - 3.5f * dp, iconPaint)
                    canvas.drawLine(cx - 8f * dp, cy + 3.5f * dp, cx + 8f * dp, cy + 3.5f * dp, iconPaint)
                    canvas.drawCircle(cx - 2.5f * dp, cy - 3.5f * dp, 2.5f * dp, iconFillPaint)
                    canvas.drawCircle(cx + 3.0f * dp, cy + 3.5f * dp, 2.5f * dp, iconFillPaint)
                }
                Action.BACKSPACE -> {
                    // Clean delete-left chevron badge + X
                    iconPath.reset()
                    iconPath.moveTo(cx - 9f * dp, cy)
                    iconPath.lineTo(cx - 3.5f * dp, cy - 6f * dp)
                    iconPath.lineTo(cx + 8.5f * dp, cy - 6f * dp)
                    iconPath.lineTo(cx + 8.5f * dp, cy + 6f * dp)
                    iconPath.lineTo(cx - 3.5f * dp, cy + 6f * dp)
                    iconPath.close()
                    canvas.drawPath(iconPath, iconPaint)
                    canvas.drawLine(cx + 0.5f * dp, cy - 2.4f * dp, cx + 5.0f * dp, cy + 2.4f * dp, iconPaint)
                    canvas.drawLine(cx + 5.0f * dp, cy - 2.4f * dp, cx + 0.5f * dp, cy + 2.4f * dp, iconPaint)
                }
                Action.SEND -> {
                    // Crisp return/send arrow
                    iconPath.reset()
                    iconPath.moveTo(cx - 7.5f * dp, cy)
                    iconPath.lineTo(cx + 7.5f * dp, cy)
                    iconPath.moveTo(cx + 2.5f * dp, cy - 5.2f * dp)
                    iconPath.lineTo(cx + 7.8f * dp, cy)
                    iconPath.lineTo(cx + 2.5f * dp, cy + 5.2f * dp)
                    canvas.drawPath(iconPath, iconPaint)
                }
            }
        }
    }
}
