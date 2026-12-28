package dev.rosie.android.ime

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ComposeShader
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.PorterDuff
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.graphics.Typeface
import android.os.SystemClock
import android.util.TypedValue
import android.view.MotionEvent
import android.view.View
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotInput
import dev.rosie.android.mascot.MascotPersonality
import dev.rosie.android.mascot.MascotPose
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotEngine
import dev.rosie.android.mascot.RosieMascotMath
import dev.rosie.android.mascot.RosieMascotRenderer
import dev.rosie.android.net.RosieAudioEncoder
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosieCairoGlow
import dev.rosie.android.ui.RosiePalettes
import dev.rosie.android.ui.RosieUiKit
import kotlin.math.abs
import kotlin.math.ln1p
import kotlin.math.max
import kotlin.math.min
import kotlin.math.pow
import kotlin.math.sin

/**
 * Upgraded 60/120 Hz Floating Rosie Voice IME HUD with living spring-physics Wild-Rose mascot:
 *  - Top: Floating kinetic expressive captions + unobtrusive Incognito & 1-tap Voice Chat chips when idle
 *  - Center Pill: Living 5-petal Wild-Rose Aperture alongside kinetic waveform / flowing ribbon
 *  - Bottom Row: [Keyboard | Lang | History]  [ Smoked-Obsidian Wild-Rose Pill ]  [Settings | Backspace | Send]
 */
class RosieHudView(
    context: Context,
    private val fixedHeightPx: Int = 0,
) : View(context) {

    enum class Mode { IDLE, RECORDING, PROCESSING, DONE }

    enum class PillMode { DICTATE, VOICE_EDIT, DESKTOP_MIC }

    enum class Action { KEYBOARD, LANG, HISTORY, SETTINGS, BACKSPACE, SEND }

    var onPillTap: (() -> Unit)? = null
    var onPillPressDown: (() -> Unit)? = null
    var onPillReleaseUp: (() -> Unit)? = null
    var onPillModeChanged: ((PillMode) -> Unit)? = null
    var onActionTap: ((Action) -> Unit)? = null
    var onBackspaceDown: (() -> Unit)? = null
    var onBackspaceUp: (() -> Unit)? = null
    var onIncognitoToggle: (() -> Unit)? = null
    var onOpenVoiceChat: (() -> Unit)? = null
    var holdToTalk: Boolean = false

    private val dp = resources.displayMetrics.density
    private val resolvedHeightPx = if (fixedHeightPx > 0) fixedHeightPx else (164f * dp).toInt()
    private fun spPx(v: Float): Float =
        TypedValue.applyDimension(TypedValue.COMPLEX_UNIT_SP, v, resources.displayMetrics)

    // --- State ---
    private var mode: Mode = Mode.IDLE
    private var pillMode: PillMode = PillMode.DICTATE
    private var editMode: Boolean = false
    private var incognito: Boolean = false
    private var connected: Boolean = false
    private var activeLang: String = "en"
    private var paletteName: String = "rose"
    private var glowIntensity: Float = 1.15f
    private var stageText: String = "Polishing"
    private var statusHint: String = "Tap to speak"
    private var recordStartMs: Long = 0L
    private var doneUntilMs: Long = 0L
    private var pillDownX: Float = 0f
    private var pillSwipeHandled: Boolean = false
    private var pillSwipeSlideX: Float = 0f

    @Volatile private var latestMicLevel: Float = 0f

    // --- Living Wild-Rose Mascot Engine (zero per-frame allocs) ---
    private val mascotEngine = RosieMascotEngine(0x524F5349L)
    private val mascotRenderer = RosieMascotRenderer()
    private val mascotInput = MascotInput(MascotState.IDLE, MascotPersonality.PLAYFUL)
    private val mascotPose = MascotPose()
    private val mascotAudioLock = Any()
    private val mascotAudioBuf = MascotAudioFrame()
    private val mascotAudioScratch = MascotAudioFrame()
    private var hasMascotAudio = false

    // --- Overdamped Waveform & Transition Physics ---
    private val barCount = 20
    private val rawLevels = FloatArray(barCount)
    private val barVals = FloatArray(barCount) { 0.08f }
    private val barVels = FloatArray(barCount)
    private val barEnv = FloatArray(barCount) { i ->
        sin(Math.PI * i.toDouble() / (barCount - 1).toDouble()).toFloat().pow(0.45f)
    }
    private var smoothVol = 0f
    private var barScrollAccum = 0f
    private var glowAlpha = 0.62f
    private var pillContentAlpha = 1f
    private var animTime = 0f
    private var lastFrameMs = 0L
    private var animating = false

    // --- Touch tracking ---
    private var pressedAction: Action? = null
    private var pillPressed = false
    private var incogPressed = false
    private var chatChipPressed = false
    private val actionRects = Array(Action.entries.size) { RectF() }
    private val incogChipRect = RectF()
    private val chatChipRect = RectF()

    // --- Kinetic Caption Engine (mirrors Linux src/caption.c) ---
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

    // --- Shared Cairo Glow + Reusable Shaders, Paints & Paths ---
    private val cairoGlow = RosieCairoGlow()
    private val pillRect = RectF()
    private val iconPath = Path()
    private val ribbonPath = Path()
    private val tmpRect = RectF()
    private val ribbonMatrix = Matrix()

    private var waveBarShader: LinearGradient? = null
    private var ribbonSpectrum: LinearGradient? = null
    private var ribbonFeather: LinearGradient? = null
    private var ribbonShader: ComposeShader? = null
    private var cushionShader: RadialGradient? = null

    private var cachedPalKey: String = ""
    private var cachedW: Int = 0
    private var cachedH: Int = 0
    private var cachedPal: IntArray = RosiePalettes.colors("rose")
    private var cachedAccent: Int = RosiePalettes.accentColor("rose")
    private var lastTimerSec: Long = -1L
    private var cachedTimerText: String = "0:00"

    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val chipPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val chipStrokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 0.85f * dp
    }
    private val pressGlowPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { strokeCap = Paint.Cap.ROUND }
    private val ribbonHaloPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        strokeWidth = 7.5f * dp
    }
    private val ribbonCorePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        strokeWidth = 2.5f * dp
    }
    private val cushionPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val iconPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
        strokeWidth = 1.75f * dp
    }
    private val iconFillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val captionPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        setShadowLayer(7.5f * dp, 0f, 2f * dp, Color.argb(235, 0, 0, 0))
    }

    private val boldTypeface = Typeface.create("sans-serif", Typeface.BOLD)
    private val medTypeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, resolvedHeightPx)
    }

    private fun activeVisualPalette(): String = when {
        editMode || pillMode == PillMode.VOICE_EDIT -> paletteName
        pillMode == PillMode.DESKTOP_MIC -> "aurora"
        else -> paletteName
    }

    private fun isEditVisual(): Boolean = editMode || pillMode == PillMode.VOICE_EDIT

    private fun effectivePaletteKey(): String = when {
        isEditVisual() -> "__edit__"
        pillMode == PillMode.DESKTOP_MIC -> "aurora"
        paletteName.equals("custom", ignoreCase = true) -> "custom_${RosiePalettes.customRevision}"
        else -> paletteName.lowercase()
    }

    private fun ensureLayoutAndShaders(w: Float, h: Float) {
        val pk = effectivePaletteKey()
        val iw = w.toInt()
        val ih = h.toInt()
        if (pk == cachedPalKey && iw == cachedW && ih == cachedH && waveBarShader != null) return
        cachedPalKey = pk
        cachedW = iw
        cachedH = ih

        cachedPal = RosiePalettes.colors(activeVisualPalette(), isEditVisual())
        cachedAccent = RosiePalettes.accentColor(activeVisualPalette(), isEditVisual())

        val compact = w < 440f * dp
        val pillH = 44f * dp
        val pillCy = h - 40f * dp
        val cellW = if (compact) max(30f * dp, (w - 178f * dp) / 6.4f) else min(46f * dp, (w - 280f * dp) / 6.5f)
        val sideGap = if (compact) 4f * dp else 12f * dp
        val maxPillW = w - (cellW * 6f + sideGap * 2f + 16f * dp)
        val pillW = min(max(158f * dp, maxPillW), if (compact) 196f * dp else 258f * dp)

        pillRect.set(
            (w - pillW) * 0.5f,
            pillCy - pillH * 0.5f,
            (w + pillW) * 0.5f,
            pillCy + pillH * 0.5f,
        )

        val cellH = 42f * dp
        val leftStart = pillRect.left - sideGap - cellW * 3f
        for (i in 0..2) {
            val cx = leftStart + (i + 0.5f) * cellW
            actionRects[i].set(cx - cellW * 0.5f, pillCy - cellH * 0.5f, cx + cellW * 0.5f, pillCy + cellH * 0.5f)
        }
        val rightStart = pillRect.right + sideGap
        for (i in 0..2) {
            val cx = rightStart + (i + 0.5f) * cellW
            actionRects[3 + i].set(cx - cellW * 0.5f, pillCy - cellH * 0.5f, cx + cellW * 0.5f, pillCy + cellH * 0.5f)
        }

        // Top subtle quick-action chips (Incognito toggle on left, 1-tap Voice Chat jump on right)
        val chipH = 26f * dp
        val chipY = 12f * dp
        val marginX = max(14f * dp, leftStart + 4f * dp)
        incogChipRect.set(marginX, chipY, marginX + 86f * dp, chipY + chipH)
        chatChipRect.set(w - marginX - 88f * dp, chipY, w - marginX, chipY + chipH)

        // Waveform horizontal gradient inside pill (leaving space for Wild-Rose + timer)
        val waveLeft = pillRect.left + 76f * dp
        val waveRight = pillRect.right - 14f * dp
        waveBarShader = LinearGradient(
            waveLeft, pillRect.top, waveRight, pillRect.bottom,
            cachedPal, null, Shader.TileMode.CLAMP,
        )
        barPaint.shader = waveBarShader

        val rLeft = pillRect.left + 38f * dp
        val rRight = pillRect.right - 10f * dp
        val rSpan = max(24f, rRight - rLeft)
        val stops = IntArray(13)
        val pos = FloatArray(13)
        for (i in 0..12) {
            val u = i / 12.0
            stops[i] = RosiePalettes.sampleCycle(cachedPal, u)
            pos[i] = u.toFloat()
        }
        ribbonSpectrum = LinearGradient(rLeft, 0f, rLeft + rSpan, 0f, stops, pos, Shader.TileMode.REPEAT)
        ribbonFeather = LinearGradient(
            rLeft, 0f, rRight, 0f,
            intArrayOf(
                Color.argb(0, 255, 255, 255),
                Color.argb(107, 255, 255, 255),
                Color.argb(235, 255, 255, 255),
                Color.argb(255, 255, 255, 255),
                Color.argb(235, 255, 255, 255),
                Color.argb(107, 255, 255, 255),
                Color.argb(0, 255, 255, 255),
            ),
            floatArrayOf(0.00f, 0.14f, 0.34f, 0.50f, 0.66f, 0.86f, 1.00f),
            Shader.TileMode.CLAMP,
        )
        ribbonShader = ComposeShader(ribbonSpectrum!!, ribbonFeather!!, PorterDuff.Mode.DST_IN)
        ribbonHaloPaint.shader = ribbonShader
        ribbonCorePaint.shader = ribbonShader

        cushionShader = RadialGradient(
            0f, 0f, 1f,
            intArrayOf(
                Color.argb(175, 8, 10, 14),
                Color.argb(105, 8, 10, 14),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0.00f, 0.55f, 1.00f),
            Shader.TileMode.CLAMP,
        )
        cushionPaint.shader = cushionShader

        layoutDirty = true
    }

    fun setTheme(palette: String, intensity: Float, personality: String = "playful") {
        val norm = palette.lowercase()
        val clamped = intensity.coerceIn(0f, 1.6f)
        mascotInput.personality = if (personality.equals("calm", ignoreCase = true)) {
            MascotPersonality.CALM
        } else {
            MascotPersonality.PLAYFUL
        }
        if (paletteName != norm || abs(glowIntensity - clamped) > 0.01f) {
            paletteName = norm
            glowIntensity = clamped
            cachedPalKey = ""
            invalidate()
        }
    }

    fun setIncognito(enabled: Boolean) {
        if (incognito != enabled) {
            incognito = enabled
            invalidate()
        }
    }

    private fun idlePromptForMode(): String = when {
        !connected -> "Connecting…"
        pillMode == PillMode.DESKTOP_MIC -> "Desktop Mic"
        isEditVisual() -> "Voice Edit"
        holdToTalk -> "Hold to speak"
        else -> "Tap to speak"
    }

    fun getPillMode(): PillMode = pillMode

    fun setPillMode(newPm: PillMode, slideDir: Int = 0) {
        if (pillMode == newPm) return
        pillMode = newPm
        editMode = (newPm == PillMode.VOICE_EDIT)
        cachedPalKey = ""
        statusHint = idlePromptForMode()
        pillContentAlpha = 0f
        pillSwipeSlideX = slideDir * 24f * dp
        mascotEngine.jiggleKick(0.65)
        startAnim()
    }

    fun setConnectionState(isConnected: Boolean, rttMs: Double, err: String?) {
        connected = isConnected
        statusHint = when {
            !isConnected && !err.isNullOrBlank() -> err
            else -> idlePromptForMode()
        }
        if (!isConnected && !err.isNullOrBlank()) {
            mascotInput.state = MascotState.ALERT
        } else if (mode == Mode.IDLE) {
            mascotInput.state = if (isEditVisual()) MascotState.EDITING else MascotState.IDLE
        }
        startAnim()
    }

    fun setLanguage(lang: String) {
        if (activeLang != lang) {
            activeLang = lang
            invalidate()
        }
    }

    fun setMode(newMode: Mode, isEdit: Boolean = false, stage: String = "Polishing") {
        val palChanged = (editMode != isEdit)
        val modeChanged = (mode != newMode)
        mode = newMode
        editMode = isEdit
        stageText = stage
        if (palChanged) cachedPalKey = ""
        if (modeChanged) pillContentAlpha = 0f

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
                mascotInput.state = if (isEdit) MascotState.EDITING else MascotState.LISTENING
                mascotInput.wakePulse = !isEdit
                startAnim()
            }
            Mode.PROCESSING -> {
                latestMicLevel = 0f
                clearMascotAudio()
                mascotInput.state = MascotState.POLISHING
                startAnim()
            }
            Mode.DONE -> {
                latestMicLevel = 0f
                clearMascotAudio()
                kineticWords.clear()
                streamText = ""
                captionLineCount = 0
                doneUntilMs = SystemClock.elapsedRealtime() + 820L
                mascotInput.state = MascotState.SENT
                startAnim()
            }
            Mode.IDLE -> {
                latestMicLevel = 0f
                clearMascotAudio()
                kineticWords.clear()
                streamText = ""
                captionLineCount = 0
                statusHint = idlePromptForMode()
                mascotInput.state = if (isEditVisual()) MascotState.EDITING else MascotState.IDLE
                startAnim()
            }
        }
        invalidate()
    }

    fun setEditReady(hasSelection: Boolean) {
        if (mode == Mode.IDLE && pillMode != PillMode.DESKTOP_MIC) {
            val wantPm = if (hasSelection) PillMode.VOICE_EDIT else PillMode.DICTATE
            if (pillMode != wantPm || editMode != hasSelection) {
                pillMode = wantPm
                editMode = hasSelection
                cachedPalKey = ""
                mascotInput.state = if (hasSelection) MascotState.EDITING else MascotState.IDLE
            }
            if (connected) statusHint = idlePromptForMode()
            startAnim()
        }
    }

    fun updateLiveLevel(level01: Float) {
        latestMicLevel = level01.coerceIn(0f, 1f)
    }

    /** Real-time 16 kHz PCM16 chunk feed for 5-band Wild-Rose Goertzel reactivity! */
    fun updateAudioSamples(samples: ShortArray, count: Int, level01: Float) {
        latestMicLevel = level01.coerceIn(0f, 1f)
        RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, mascotAudioScratch)
        synchronized(mascotAudioLock) {
            mascotAudioBuf.copyFrom(mascotAudioScratch)
            hasMascotAudio = true
        }
    }

    private fun clearMascotAudio() {
        synchronized(mascotAudioLock) {
            mascotAudioBuf.reset()
            hasMascotAudio = true
        }
    }

    fun setPreview(msg: VwpProtocol.PreviewMsg) {
        if (mode != Mode.RECORDING) return
        streamText = ""
        val incoming = if (msg.words.size > 24) msg.words.takeLast(24) else msg.words
        val baseOffset = msg.words.size - incoming.size
        if (incoming.isEmpty()) return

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

        if (kineticWords.size > lcp) kineticWords.subList(lcp, kineticWords.size).clear()
        for (i in lcp until incoming.size) {
            val iw = incoming[i]
            val u = iw.loudness.toDouble().coerceIn(0.0, 1.0)
            val shaped = 0.55 * (ln1p(2.5 * u) / ln1p(2.5)) + 0.45 * u.pow(1.35)
            val px = spPx((13.5 + 8.5 * shaped).toFloat())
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
        captionPaint.textSize = sizePx
        captionPaint.typeface = if (bold) boldTypeface else medTypeface
        return captionPaint.measureText(text)
    }

    private fun layoutKineticWords(w: Float) {
        layoutDirty = false
        if (kineticWords.isEmpty() || w <= 0f) {
            captionLineCount = 0
            return
        }

        val padX = 20f * dp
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
        captionLineCount = shown.size
        val captionTop = 14f * dp
        val captionBottom = pillRect.top - 14f * dp
        val captionCenterY = (captionTop + captionBottom) * 0.5f
        val lineStep = 28f * dp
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
                val prevY = kw.targetY
                kw.visible = true
                kw.targetX = x
                kw.targetY = y
                if (!kw.posInit) {
                    kw.xPos.snap(x)
                    kw.yPos.snap(y)
                    kw.posInit = true
                } else if (abs(y - prevY) > 10f * dp) {
                    kw.xPos.snap(x)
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

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        startAnim()
    }

    override fun onDetachedFromWindow() {
        animating = false
        super.onDetachedFromWindow()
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
        val pad = 8f * dp
        return x >= pillRect.left - pad && x <= pillRect.right + pad &&
            y >= pillRect.top - pad && y <= pillRect.bottom + pad
    }

    private fun showTopChips(): Boolean =
        mode == Mode.IDLE && captionLineCount == 0 && streamText.isBlank()

    override fun onTouchEvent(event: MotionEvent): Boolean {
        val x = event.x
        val y = event.y
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                if (showTopChips()) {
                    if (incogChipRect.contains(x, y)) {
                        incogPressed = true
                        invalidate()
                        return true
                    }
                    if (chatChipRect.contains(x, y)) {
                        chatChipPressed = true
                        invalidate()
                        return true
                    }
                }
                val act = hitAction(x, y)
                if (act != null) {
                    pressedAction = act
                    invalidate()
                    if (act == Action.BACKSPACE) onBackspaceDown?.invoke()
                    return true
                }
                if (hitPill(x, y)) {
                    pillPressed = true
                    pillDownX = x
                    pillSwipeHandled = false
                    invalidate()
                    if (holdToTalk) onPillPressDown?.invoke()
                    return true
                }
            }
            MotionEvent.ACTION_MOVE -> {
                if (pillPressed && !pillSwipeHandled && mode == Mode.IDLE && !holdToTalk) {
                    val dx = x - pillDownX
                    if (abs(dx) >= 36f * dp) {
                        pillSwipeHandled = true
                        val modes = PillMode.entries
                        val cur = modes.indexOf(pillMode)
                        val step = if (dx > 0f) 1 else -1
                        val next = modes[(cur + step + modes.size) % modes.size]
                        setPillMode(next, slideDir = step)
                        onPillModeChanged?.invoke(next)
                        return true
                    }
                }
            }
            MotionEvent.ACTION_UP -> {
                if (incogPressed) {
                    incogPressed = false
                    invalidate()
                    if (incogChipRect.contains(x, y)) onIncognitoToggle?.invoke()
                    return true
                }
                if (chatChipPressed) {
                    chatChipPressed = false
                    invalidate()
                    if (chatChipRect.contains(x, y)) onOpenVoiceChat?.invoke()
                    return true
                }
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
                    val swiped = pillSwipeHandled
                    pillPressed = false
                    pillSwipeHandled = false
                    invalidate()
                    if (holdToTalk) {
                        onPillReleaseUp?.invoke()
                    } else if (!swiped && hitPill(x, y)) {
                        onPillTap?.invoke()
                    }
                    return true
                }
            }
            MotionEvent.ACTION_CANCEL -> {
                incogPressed = false
                chatChipPressed = false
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

        if (mode == Mode.DONE && now >= doneUntilMs) {
            mode = Mode.IDLE
            pillContentAlpha = 0f
            statusHint = idlePromptForMode()
            mascotInput.state = if (isEditVisual()) MascotState.EDITING else MascotState.IDLE
        }

        // Step Wild-Rose spring physics
        synchronized(mascotAudioLock) {
            if (hasMascotAudio) {
                mascotInput.applyAudio(mascotAudioBuf)
                hasMascotAudio = false
            }
        }
        mascotEngine.step(mascotInput, dt.toDouble(), mascotPose)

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

        if (pillContentAlpha < 1f) {
            pillContentAlpha = min(1f, pillContentAlpha + dt * 7.5f)
        }
        if (abs(pillSwipeSlideX) > 0.25f) {
            pillSwipeSlideX *= 0.002.pow(dt.toDouble()).toFloat()
            if (abs(pillSwipeSlideX) <= 0.25f) pillSwipeSlideX = 0f
        }

        for (i in 0 until barCount) {
            val tgt = if (mode == Mode.RECORDING) max(0.08f, rawLevels[i]) else 0.08f
            val acc = 220f * (tgt - barVals[i]) - 30f * barVels[i]
            barVels[i] += acc * dt
            barVals[i] = (barVals[i] + barVels[i] * dt).coerceIn(0.06f, 1f)
        }

        for (kw in kineticWords) {
            if (!kw.visible) continue
            kw.alpha.step(1f, dt)
            kw.yOff.step(0f, dt)
            kw.pop.step(1f, dt)
            kw.xPos.step(kw.targetX, dt)
            kw.yPos.step(kw.targetY, dt)
        }

        val targetGlow = when (mode) {
            Mode.RECORDING -> 0.98f + 0.28f * smoothVol
            Mode.PROCESSING -> 1.05f
            Mode.DONE -> 0.92f
            Mode.IDLE -> if (editMode) 0.78f else 0.64f
        }
        glowAlpha += (targetGlow - glowAlpha) * min(1f, dt * 7f)

        // 1. Dark contrast scrim
        val ox = w * 0.5f
        val oy = h
        val dockSpan = max(pillRect.width() + 260f * dp, 380f * dp)
        val scrimRx = min(max(dockSpan * 1.15f, w * 0.62f), w * 0.74f)
        val scrimRy = h * 0.98f
        cairoGlow.drawDarkScrim(canvas, ox, oy, scrimRx, scrimRy, 0.90f)

        if (captionLineCount > 0 || streamText.isNotBlank()) {
            val mistRx = min(w * 0.50f, max(captionBoundsW * 0.68f + 76f * dp, 210f * dp))
            val mistRy = if (captionLineCount >= 2) 54f * dp else 40f * dp
            val mistCy = if (captionLineCount > 0) captionBoundsCy else (14f * dp + pillRect.top - 14f * dp) * 0.5f
            cairoGlow.drawDarkScrim(canvas, ox, mistCy, mistRx, mistRy, 0.88f)
        }

        // 2. Dual-layer flowing Cairo ambient wash
        val k = glowIntensity * glowAlpha
        if (k > 0.01f) {
            val speed = when (mode) {
                Mode.PROCESSING -> 0.60f
                Mode.RECORDING -> 0.30f
                Mode.DONE -> 0.24f
                Mode.IDLE -> 0.14f
            }
            val phase = animTime * speed
            val wideRx = min(max(dockSpan * 1.12f, w * 0.56f) * (1.0f + 0.10f * smoothVol), w * 0.72f)
            val wideRy = h * (0.94f + 0.10f * smoothVol)
            val visPal = activeVisualPalette()
            val visEdit = isEditVisual()
            cairoGlow.drawUnifiedWash(
                canvas, visPal, visEdit,
                ox, oy, wideRx, wideRy,
                phase, min(0.76f, 0.58f * k),
            )
            val rimRx = min(max(dockSpan * 0.88f, w * 0.48f), w * 0.62f)
            val rimRy = h * 0.58f
            cairoGlow.drawUnifiedWash(
                canvas, visPal, visEdit,
                ox, oy, rimRx, rimRy,
                phase * 1.45f + 0.18f, min(0.92f, 0.74f * k),
            )
        }

        // 3. Floating Kinetic Captions OR Subtle Top Chips (Incognito + Voice Chat)
        if (showTopChips()) {
            drawTopQuickChips(canvas)
        } else {
            drawKineticCaptions(canvas, w)
        }

        // 4. Side Vector Controls
        drawSideControls(canvas)

        // 5. Borderless Smoked-Obsidian Pill + Living Wild-Rose Mascot
        val radius = pillRect.height() * 0.5f
        pillPaint.color = if (pillPressed) Color.argb(236, 20, 26, 38) else Color.argb(228, 10, 14, 21)
        canvas.drawRoundRect(pillRect, radius, radius, pillPaint)

        // Draw living spring-physics Wild-Rose on left edge of pill!
        val roseCx = pillRect.left + 22f * dp
        val roseCy = pillRect.centerY()
        val roseRadius = 12.2f * dp
        val rosePrimary = when {
            incognito -> RosieUiKit.COLOR_INCOGNITO
            else -> RosiePalettes.primaryMascotColor(activeVisualPalette(), isEditVisual())
        }
        mascotRenderer.draw(
            canvas = canvas,
            cx = roseCx,
            cy = roseCy,
            radius = roseRadius,
            pose = mascotPose,
            accentColorOpt = rosePrimary,
            useAccent = true,
            drawHalo = mode == Mode.RECORDING || mode == Mode.PROCESSING,
            haloAlpha = 0.25f,
        )

        when (mode) {
            Mode.IDLE -> drawIdlePill(canvas, pillRect)
            Mode.RECORDING -> drawRecordingPill(canvas, pillRect, now)
            Mode.PROCESSING -> drawProcessingPill(canvas, pillRect)
            Mode.DONE -> drawDonePill(canvas, pillRect)
        }

        if (isAttachedToWindow) {
            postInvalidateOnAnimation()
        } else {
            animating = false
        }
    }

    private fun drawTopQuickChips(canvas: Canvas) {
        // Left chip: Incognito indicator / toggle
        val incCol = if (incognito) RosieUiKit.COLOR_INCOGNITO else Color.argb(175, 194, 208, 232)
        chipPaint.color = when {
            incogPressed -> Color.argb(210, 28, 34, 50)
            incognito -> RosieUiKit.tintedFill(RosieUiKit.COLOR_INCOGNITO, 42)
            else -> Color.argb(150, 12, 16, 26)
        }
        chipStrokePaint.color = if (incognito) RosieUiKit.tintedFill(RosieUiKit.COLOR_INCOGNITO, 120) else Color.argb(38, 200, 214, 240)
        val r = incogChipRect.height() * 0.5f
        canvas.drawRoundRect(incogChipRect, r, r, chipPaint)
        canvas.drawRoundRect(incogChipRect, r, r, chipStrokePaint)

        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(11.5f)
        textPaint.textAlign = Paint.Align.CENTER
        textPaint.color = incCol
        val fm = textPaint.fontMetrics
        val ty = incogChipRect.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(if (incognito) "Incognito" else "Private", incogChipRect.centerX(), ty, textPaint)

        // Right chip: 1-tap Voice Chat / Companion jump
        chipPaint.color = if (chatChipPressed) Color.argb(215, 28, 34, 50) else Color.argb(165, 12, 16, 26)
        chipStrokePaint.color = RosieUiKit.tintedFill(cachedAccent, 95)
        canvas.drawRoundRect(chatChipRect, r, r, chipPaint)
        canvas.drawRoundRect(chatChipRect, r, r, chipStrokePaint)
        textPaint.color = cachedAccent
        canvas.drawText("Voice Chat", chatChipRect.centerX(), ty, textPaint)
    }

    private fun drawKineticCaptions(canvas: Canvas, w: Float) {
        if (streamText.isNotBlank()) {
            val padX = 20f * dp
            val maxW = min(max(80f, w - padX * 2f), 580f * dp)
            captionPaint.typeface = medTypeface
            captionPaint.textSize = spPx(15.5f)
            captionPaint.color = Color.argb(250, 246, 250, 255)
            captionPaint.textAlign = Paint.Align.CENTER
            var disp = streamText.trim()
            while (disp.length > 10 && captionPaint.measureText(disp) > maxW) {
                disp = "…" + disp.substring(disp.length - (disp.length * 0.85f).toInt())
            }
            val cy = (14f * dp + pillRect.top - 14f * dp) * 0.5f + 5f * dp
            canvas.drawText(disp, w * 0.5f, cy, captionPaint)
            return
        }

        if (kineticWords.isEmpty()) return

        val c2 = cachedPal[2]
        val activeR = (Color.red(c2) * 0.50f + 255f * 0.50f).toInt().coerceIn(0, 255)
        val activeG = (Color.green(c2) * 0.50f + 255f * 0.50f).toInt().coerceIn(0, 255)
        val activeB = (Color.blue(c2) * 0.50f + 255f * 0.50f).toInt().coerceIn(0, 255)
        captionPaint.textAlign = Paint.Align.LEFT

        for (kw in kineticWords) {
            if (!kw.visible) continue
            val a = (kw.alpha.value.coerceIn(0f, 1f) * if (kw.committed) 252f else 232f).toInt()
            if (a <= 2) continue

            val scale = kw.pop.value.coerceIn(0.75f, 1.05f)
            val drawX = kw.xPos.value
            val drawY = kw.yPos.value + kw.yOff.value * dp

            captionPaint.textSize = kw.textSizePx * scale
            captionPaint.typeface = if (kw.bold) boldTypeface else medTypeface
            captionPaint.color = if (kw.committed) {
                Color.argb(a, 248, 251, 255)
            } else {
                Color.argb(a, activeR, activeG, activeB)
            }
            canvas.drawText(kw.text, drawX, drawY, captionPaint)
        }
    }

    private fun drawIdlePill(canvas: Canvas, r: RectF) {
        val alpha = (pillContentAlpha * 238f).toInt().coerceIn(0, 255)
        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(13.5f)
        textPaint.color = when {
            !connected -> Color.argb(alpha, 251, 191, 36)
            incognito -> Color.argb(alpha, Color.red(RosieUiKit.COLOR_INCOGNITO), Color.green(RosieUiKit.COLOR_INCOGNITO), Color.blue(RosieUiKit.COLOR_INCOGNITO))
            pillMode != PillMode.DICTATE -> Color.argb(
                alpha, Color.red(cachedAccent), Color.green(cachedAccent), Color.blue(cachedAccent),
            )
            else -> Color.argb(alpha, 240, 246, 255)
        }
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        val textCenterX = r.centerX() + 12f * dp + pillSwipeSlideX
        canvas.drawText(statusHint, textCenterX, ty, textPaint)
    }

    private fun drawDonePill(canvas: Canvas, r: RectF) {
        val alpha = (pillContentAlpha * 245f).toInt().coerceIn(0, 255)
        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(13.5f)
        textPaint.color = Color.argb(alpha, Color.red(RosieUiKit.COLOR_SAGE), Color.green(RosieUiKit.COLOR_SAGE), Color.blue(RosieUiKit.COLOR_SAGE))
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(stageText, r.centerX() + 12f * dp, ty, textPaint)
    }

    private fun drawRecordingPill(canvas: Canvas, r: RectF, nowMs: Long) {
        val elapsedSec = max(0L, (nowMs - recordStartMs) / 1000L)
        if (elapsedSec != lastTimerSec) {
            lastTimerSec = elapsedSec
            val mins = elapsedSec / 60
            val secs = elapsedSec % 60
            cachedTimerText = if (secs < 10) "$mins:0$secs" else "$mins:$secs"
        }

        val alpha = (pillContentAlpha * 235f).toInt().coerceIn(0, 255)
        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(12f)
        textPaint.color = Color.argb(alpha, 232, 240, 250)
        textPaint.textAlign = Paint.Align.LEFT
        val fm = textPaint.fontMetrics
        val ty = r.centerY() - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(cachedTimerText, r.left + 40f * dp, ty, textPaint)

        val waveLeft = r.left + 76f * dp
        val waveRight = r.right - 14f * dp
        val step = max(2f, (waveRight - waveLeft) / (barCount - 1).toFloat())
        barPaint.strokeWidth = max(2.0f * dp, step * 0.48f)
        barPaint.alpha = (pillContentAlpha * 255f).toInt().coerceIn(0, 255)

        val maxHalfH = r.height() * 0.33f
        for (i in 0 until barCount) {
            val halfH = max(2.2f * dp, barVals[i] * maxHalfH * (0.45f + 0.55f * barEnv[i]))
            val x = waveLeft + i * step
            canvas.drawLine(x, r.centerY() - halfH, x, r.centerY() + halfH, barPaint)
        }
    }

    private fun drawProcessingPill(canvas: Canvas, r: RectF) {
        val left = r.left + 38f * dp
        val right = r.right - 10f * dp
        val span = max(24f, right - left)
        val midY = r.centerY()
        val labelCx = (left + right) * 0.5f

        val phase = (animTime * 0.52f) % 1f
        ribbonMatrix.setTranslate(phase * span, 0f)
        ribbonSpectrum?.setLocalMatrix(ribbonMatrix)

        ribbonPath.reset()
        val pts = 56
        for (i in 0..pts) {
            val u = i.toFloat() / pts.toFloat()
            val x = left + u * span
            val env = sin(u * Math.PI).toFloat()
            val envSmooth = env * env
            val y = midY + sin(u * 13.5f - animTime * 5.2f) * 6.0f * dp * (0.25f + 0.75f * envSmooth)
            if (i == 0) ribbonPath.moveTo(x, y) else ribbonPath.lineTo(x, y)
        }

        ribbonHaloPaint.alpha = (pillContentAlpha * 64f).toInt().coerceIn(0, 255)
        canvas.drawPath(ribbonPath, ribbonHaloPaint)
        ribbonCorePaint.alpha = (pillContentAlpha * 255f).toInt().coerceIn(0, 255)
        canvas.drawPath(ribbonPath, ribbonCorePaint)

        val crx = min(span * 0.34f, 58f * dp)
        val cry = max(r.height() * 0.44f, 14f * dp)
        cushionPaint.alpha = (pillContentAlpha * 255f).toInt().coerceIn(0, 255)
        canvas.save()
        canvas.translate(labelCx, midY)
        canvas.scale(crx, cry)
        canvas.drawRect(-1f, -1f, 1f, 1f, cushionPaint)
        canvas.restore()

        textPaint.typeface = medTypeface
        textPaint.textSize = spPx(13f)
        textPaint.color = Color.argb((pillContentAlpha * 246f).toInt().coerceIn(0, 255), 246, 250, 255)
        textPaint.textAlign = Paint.Align.CENTER
        val fm = textPaint.fontMetrics
        val ty = midY - (fm.ascent + fm.descent) * 0.5f
        canvas.drawText(stageText, labelCx, ty, textPaint)
    }

    private fun drawSideControls(canvas: Canvas) {
        val baseCol = Color.argb(215, 226, 236, 250)
        val hiCol = Color.argb(255, 255, 255, 255)

        for (i in Action.entries.indices) {
            val act = Action.entries[i]
            val r = actionRects[i]
            val cx = r.centerX()
            val cy = r.centerY()
            val isPressed = (pressedAction == act)

            if (isPressed) {
                pressGlowPaint.color = Color.argb(52, Color.red(cachedAccent), Color.green(cachedAccent), Color.blue(cachedAccent))
                canvas.drawCircle(cx, cy, 18f * dp, pressGlowPaint)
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
                    tmpRect.set(cx - 9f * dp, cy - 6.2f * dp, cx + 9f * dp, cy + 6.2f * dp)
                    canvas.drawRoundRect(tmpRect, 2.4f * dp, 2.4f * dp, iconPaint)
                    canvas.drawCircle(cx - 4.2f * dp, cy - 1.8f * dp, 1.05f * dp, iconFillPaint)
                    canvas.drawCircle(cx, cy - 1.8f * dp, 1.05f * dp, iconFillPaint)
                    canvas.drawCircle(cx + 4.2f * dp, cy - 1.8f * dp, 1.05f * dp, iconFillPaint)
                    canvas.drawLine(cx - 3.8f * dp, cy + 2.6f * dp, cx + 3.8f * dp, cy + 2.6f * dp, iconPaint)
                }
                Action.LANG -> {
                    textPaint.typeface = medTypeface
                    textPaint.textSize = spPx(13f)
                    textPaint.color = if (isPressed) hiCol else cachedAccent
                    textPaint.textAlign = Paint.Align.CENTER
                    val fm = textPaint.fontMetrics
                    val ty = cy - (fm.ascent + fm.descent) * 0.5f
                    val langDisp = activeLang.trim().lowercase().replaceFirstChar { it.titlecase() }.ifEmpty { "En" }
                    canvas.drawText(langDisp, cx, ty, textPaint)
                }
                Action.HISTORY -> {
                    tmpRect.set(cx - 7.2f * dp, cy - 7.2f * dp, cx + 7.2f * dp, cy + 7.2f * dp)
                    canvas.drawArc(tmpRect, -135f, 290f, false, iconPaint)
                    canvas.drawLine(cx, cy - 3.2f * dp, cx, cy + 0.5f * dp, iconPaint)
                    canvas.drawLine(cx, cy + 0.5f * dp, cx + 3.0f * dp, cy + 2.0f * dp, iconPaint)
                }
                Action.SETTINGS -> {
                    canvas.drawLine(cx - 7.5f * dp, cy - 3.4f * dp, cx + 7.5f * dp, cy - 3.4f * dp, iconPaint)
                    canvas.drawLine(cx - 7.5f * dp, cy + 3.4f * dp, cx + 7.5f * dp, cy + 3.4f * dp, iconPaint)
                    canvas.drawCircle(cx - 2.4f * dp, cy - 3.4f * dp, 2.4f * dp, iconFillPaint)
                    canvas.drawCircle(cx + 2.8f * dp, cy + 3.4f * dp, 2.4f * dp, iconFillPaint)
                }
                Action.BACKSPACE -> {
                    iconPath.reset()
                    iconPath.moveTo(cx - 8.5f * dp, cy)
                    iconPath.lineTo(cx - 3.2f * dp, cy - 5.6f * dp)
                    iconPath.lineTo(cx + 8.0f * dp, cy - 5.6f * dp)
                    iconPath.lineTo(cx + 8.0f * dp, cy + 5.6f * dp)
                    iconPath.lineTo(cx - 3.2f * dp, cy + 5.6f * dp)
                    iconPath.close()
                    canvas.drawPath(iconPath, iconPaint)
                    canvas.drawLine(cx + 0.4f * dp, cy - 2.2f * dp, cx + 4.8f * dp, cy + 2.2f * dp, iconPaint)
                    canvas.drawLine(cx + 4.8f * dp, cy - 2.2f * dp, cx + 0.4f * dp, cy + 2.2f * dp, iconPaint)
                }
                Action.SEND -> {
                    iconPath.reset()
                    iconPath.moveTo(cx - 7.2f * dp, cy)
                    iconPath.lineTo(cx + 7.2f * dp, cy)
                    iconPath.moveTo(cx + 2.4f * dp, cy - 5.0f * dp)
                    iconPath.lineTo(cx + 7.5f * dp, cy)
                    iconPath.lineTo(cx + 2.4f * dp, cy + 5.0f * dp)
                    canvas.drawPath(iconPath, iconPaint)
                }
            }
        }
    }
}
