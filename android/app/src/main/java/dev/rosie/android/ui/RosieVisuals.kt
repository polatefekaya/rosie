package dev.rosie.android.ui

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ComposeShader
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.RadialGradient
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.TextView
import kotlin.math.cos
import kotlin.math.floor

/**
 * Shared 1:1 port of Linux Rosie's Cairo flowing 3-color ambient glow & palettes (`src/render.c`).
 *
 * Supports all Rosie themes: Rose (signature Wild Rose Crimson), Gemini, Aurora, Sunset, Crimson, Custom HSL.
 * Uses GPU-native `ComposeShader(LinearGradient(REPEAT), RadialGradient(Gaussian), DST_IN)`
 * animated exclusively via `Shader.setLocalMatrix()` -> ZERO heap allocations per frame at 120 Hz!
 */
object RosiePalettes {
    val NAMES = arrayOf("rose", "gemini", "aurora", "sunset", "crimson", "custom")
    val LABELS = arrayOf("Rose", "Gemini", "Aurora", "Sunset", "Crimson", "Custom")

    @Volatile
    private var customColors: IntArray = intArrayOf(
        Color.rgb(227, 87, 110),  // Wild Rose Crimson
        Color.rgb(194, 56, 112),  // Velvet Berry
        Color.rgb(245, 128, 148), // Sunlit Petal Blush
    )

    @Volatile
    var customRevision: Int = 0
        private set

    fun setCustomColors(c0: Int, c1: Int, c2: Int) {
        val a0 = c0 or 0xFF000000.toInt()
        val a1 = c1 or 0xFF000000.toInt()
        val a2 = c2 or 0xFF000000.toInt()
        if (customColors[0] != a0 || customColors[1] != a1 || customColors[2] != a2) {
            customColors = intArrayOf(a0, a1, a2)
            customRevision++
        }
    }

    fun getCustomColors(): IntArray = customColors.copyOf()

    fun labelFor(name: String): String {
        val idx = NAMES.indexOf(name.lowercase())
        return if (idx >= 0) LABELS[idx] else "Rose"
    }

    /** Exact RGB triples from Linux `src/render.c` (plus live user custom colors). */
    fun colors(name: String, editMode: Boolean = false): IntArray {
        if (editMode) {
            return intArrayOf(
                Color.rgb(255, 184, 56),  // warm gold
                Color.rgb(245, 92, 158),  // rose
                Color.rgb(189, 107, 255), // violet
            )
        }
        return when (name.lowercase()) {
            "custom" -> customColors.copyOf()
            "gemini" -> intArrayOf(
                Color.rgb(61, 133, 255),  // electric blue
                Color.rgb(153, 92, 255),  // luminous violet
                Color.rgb(20, 224, 214),  // vivid cyan-teal
            )
            "aurora" -> intArrayOf(
                Color.rgb(20, 230, 168),  // emerald
                Color.rgb(36, 184, 255),  // sky cyan
                Color.rgb(138, 87, 255),  // ultraviolet
            )
            "sunset" -> intArrayOf(
                Color.rgb(255, 82, 107),  // coral
                Color.rgb(245, 71, 173),  // rose magenta
                Color.rgb(143, 82, 250),  // twilight violet
            )
            "crimson" -> intArrayOf(
                Color.rgb(232, 30, 52),   // vivid crimson
                Color.rgb(255, 77, 90),   // rose crimson
                Color.rgb(255, 133, 144), // bright coral
            )
            else -> intArrayOf(
                Color.rgb(227, 87, 110),  // Wild Rose Crimson (#E3576E)
                Color.rgb(194, 56, 112),  // Velvet Berry-Rose (#C23870)
                Color.rgb(245, 128, 148), // Sunlit Petal Blush (#F58094)
            )
        }
    }

    /** Exact primary botanical color for the monolithic Wild-Rose mascot blade fill. */
    fun primaryMascotColor(name: String, editMode: Boolean = false): Int {
        val c = colors(name, editMode)
        return c[0]
    }

    /** Primary bright tint for active values/icons in the chosen palette. */
    fun accentColor(name: String, editMode: Boolean = false): Int {
        val c = colors(name, editMode)
        val r = (Color.red(c[0]) * 0.72f + 255f * 0.28f).toInt().coerceIn(0, 255)
        val g = (Color.green(c[0]) * 0.72f + 255f * 0.28f).toInt().coerceIn(0, 255)
        val b = (Color.blue(c[0]) * 0.72f + 255f * 0.28f).toInt().coerceIn(0, 255)
        return Color.rgb(r, g, b)
    }

    /** Cosine-eased cyclic 3-color sampler identical to Linux `sample_cycle()`. */
    fun sampleCycle(colors: IntArray, u: Double): Int {
        val wrapped = u - floor(u)
        val pos = wrapped * 3.0
        val idx = pos.toInt() % 3
        val nxt = (idx + 1) % 3
        val frac = pos - floor(pos)
        val t = (0.5 - 0.5 * cos(frac * Math.PI)).toFloat()
        val c0 = colors[idx]
        val c1 = colors[nxt]
        val r = (Color.red(c0) + (Color.red(c1) - Color.red(c0)) * t).toInt().coerceIn(0, 255)
        val g = (Color.green(c0) + (Color.green(c1) - Color.green(c0)) * t).toInt().coerceIn(0, 255)
        val b = (Color.blue(c0) + (Color.blue(c1) - Color.blue(c0)) * t).toInt().coerceIn(0, 255)
        return Color.rgb(r, g, b)
    }
}

/**
 * Reusable zero-allocation GPU ambient glow painter mirroring Linux `paint_unified_wash()`
 * and `paint_dark_scrim()` from `src/render.c`.
 */
class RosieCairoGlow {
    private val scrimPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val washPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val linearMatrix = Matrix()

    private var scrimShader: RadialGradient? = null
    private var maskShader: RadialGradient? = null
    private var spectrumShader: LinearGradient? = null
    private var composedShader: ComposeShader? = null
    private var cachedKey: String = ""

    private fun ensureInitialized(paletteName: String, editMode: Boolean) {
        val key = when {
            editMode -> "__edit__"
            paletteName.equals("custom", ignoreCase = true) -> "custom_${RosiePalettes.customRevision}"
            else -> paletteName.lowercase()
        }
        if (key == cachedKey && composedShader != null) return
        cachedKey = key

        val base = RosiePalettes.colors(paletteName, editMode)
        val stops = IntArray(13)
        val positions = FloatArray(13)
        for (i in 0..12) {
            val u = i / 12.0
            stops[i] = RosiePalettes.sampleCycle(base, u)
            positions[i] = u.toFloat()
        }
        spectrumShader = LinearGradient(-1f, 0f, 1f, 0f, stops, positions, Shader.TileMode.REPEAT)

        maskShader = RadialGradient(
            0f, 0f, 1f,
            intArrayOf(
                Color.argb(255, 255, 255, 255),
                Color.argb(184, 255, 255, 255),
                Color.argb(71, 255, 255, 255),
                Color.argb(15, 255, 255, 255),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0.00f, 0.30f, 0.60f, 0.84f, 1.00f),
            Shader.TileMode.CLAMP,
        )
        composedShader = ComposeShader(spectrumShader!!, maskShader!!, PorterDuff.Mode.DST_IN)
        washPaint.shader = composedShader

        scrimShader = RadialGradient(
            0f, 0f, 1f,
            intArrayOf(
                Color.argb(255, 3, 4, 7),
                Color.argb(199, 3, 4, 7),
                Color.argb(87, 3, 4, 7),
                Color.argb(20, 3, 4, 7),
                Color.TRANSPARENT,
            ),
            floatArrayOf(0.00f, 0.34f, 0.64f, 0.86f, 1.00f),
            Shader.TileMode.CLAMP,
        )
        scrimPaint.shader = scrimShader
    }

    fun drawDarkScrim(canvas: Canvas, ox: Float, oy: Float, rx: Float, ry: Float, peakAlpha: Float) {
        if (rx <= 2f || ry <= 2f || peakAlpha <= 0.004f) return
        ensureInitialized("rose", false)
        scrimPaint.alpha = (peakAlpha * 255f).toInt().coerceIn(0, 255)
        canvas.save()
        canvas.translate(ox, oy)
        canvas.scale(rx, ry)
        canvas.drawRect(-1f, -1f, 1f, 1f, scrimPaint)
        canvas.restore()
    }

    fun drawUnifiedWash(
        canvas: Canvas,
        paletteName: String,
        editMode: Boolean,
        ox: Float,
        oy: Float,
        rx: Float,
        ry: Float,
        phase: Float,
        peakAlpha: Float,
    ) {
        if (rx <= 2f || ry <= 2f || peakAlpha <= 0.004f) return
        ensureInitialized(paletteName, editMode)

        val wrappedPhase = phase - floor(phase.toDouble()).toFloat()
        linearMatrix.setTranslate(wrappedPhase * 2f, 0f)
        spectrumShader?.setLocalMatrix(linearMatrix)
        washPaint.alpha = (peakAlpha * 255f).toInt().coerceIn(0, 255)

        canvas.save()
        canvas.translate(ox, oy)
        canvas.scale(rx, ry)
        canvas.drawRect(-1f, -1f, 1f, 1f, washPaint)
        canvas.restore()
    }
}

/**
 * Cohesive Smoked-Obsidian dark-glass visual kit for the Rosie Companion App.
 * Lean typography, zero borders/slop, spring-driven touch micro-interactions.
 */
object RosieUiKit {
    val BG_OBSIDIAN = Color.rgb(7, 9, 13)
    val SURFACE_GLASS = Color.argb(198, 14, 18, 28)
    val SURFACE_ELEVATED = Color.argb(226, 20, 26, 40)
    val SURFACE_SUBTLE = Color.argb(140, 18, 24, 36)
    val STROKE_HAIRLINE = Color.argb(34, 210, 224, 250)

    val TEXT_PRIMARY = Color.rgb(244, 247, 252)
    val TEXT_SECONDARY = Color.argb(190, 194, 208, 232)
    val TEXT_MUTED = Color.argb(132, 162, 178, 204)

    val COLOR_SAGE = Color.rgb(92, 199, 158)
    val COLOR_AMBER = Color.rgb(242, 162, 66)
    val COLOR_CORAL = Color.rgb(242, 108, 118)
    val COLOR_INCOGNITO = Color.rgb(164, 134, 248)

    val FONT_MEDIUM: Typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
    val FONT_REGULAR: Typeface = Typeface.create("sans-serif", Typeface.NORMAL)
    val FONT_MONO: Typeface = Typeface.create("monospace", Typeface.NORMAL)

    fun dp(ctx: Context, v: Float): Int = (v * ctx.resources.displayMetrics.density).toInt()
    fun dpf(ctx: Context, v: Float): Float = v * ctx.resources.displayMetrics.density

    fun glassBg(
        ctx: Context,
        fillColor: Int = SURFACE_GLASS,
        radiusDp: Float = 18f,
        strokeColor: Int = STROKE_HAIRLINE,
        strokeDp: Float = 0.75f,
    ): GradientDrawable = GradientDrawable().apply {
        setColor(fillColor)
        cornerRadius = dpf(ctx, radiusDp)
        if (strokeColor != 0 && strokeDp > 0f) {
            setStroke(dp(ctx, strokeDp).coerceAtLeast(1), strokeColor)
        }
    }

    fun pillBg(ctx: Context, fillColor: Int, radiusDp: Float = 20f): GradientDrawable =
        GradientDrawable().apply {
            setColor(fillColor)
            cornerRadius = dpf(ctx, radiusDp)
        }

    fun tintedFill(color: Int, alpha: Int): Int =
        Color.argb(alpha.coerceIn(0, 255), Color.red(color), Color.green(color), Color.blue(color))

    /** Subtle tactile spring scale-down on press, smooth settle on release. */
    fun attachSpringTouch(view: View) {
        view.setOnTouchListener { v, ev ->
            when (ev.actionMasked) {
                MotionEvent.ACTION_DOWN -> v.animate().scaleX(0.96f).scaleY(0.96f).setDuration(85L).start()
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL ->
                    v.animate().scaleX(1f).scaleY(1f).setDuration(140L).start()
            }
            false
        }
    }

    fun sectionLabel(ctx: Context, title: String): TextView = TextView(ctx).apply {
        text = title.uppercase()
        textSize = 11f
        letterSpacing = 0.12f
        typeface = FONT_MEDIUM
        setTextColor(TEXT_MUTED)
        setPadding(dp(ctx, 4f), dp(ctx, 16f), dp(ctx, 4f), dp(ctx, 8f))
        layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
    }

    fun actionPill(
        ctx: Context,
        label: String,
        accent: Int? = null,
        filled: Boolean = false,
        onClick: () -> Unit,
    ): TextView = TextView(ctx).apply {
        text = label
        textSize = 13f
        gravity = Gravity.CENTER
        typeface = FONT_MEDIUM
        setPadding(dp(ctx, 14f), dp(ctx, 8f), dp(ctx, 14f), dp(ctx, 8f))
        val col = accent ?: TEXT_PRIMARY
        if (filled && accent != null) {
            setTextColor(Color.rgb(12, 14, 20))
            background = pillBg(ctx, accent, 18f)
        } else {
            setTextColor(col)
            background = glassBg(
                ctx,
                fillColor = if (accent != null) tintedFill(accent, 34) else SURFACE_ELEVATED,
                radiusDp = 18f,
                strokeColor = if (accent != null) tintedFill(accent, 90) else STROKE_HAIRLINE,
            )
        }
        attachSpringTouch(this)
        setOnClickListener { onClick() }
    }
}
