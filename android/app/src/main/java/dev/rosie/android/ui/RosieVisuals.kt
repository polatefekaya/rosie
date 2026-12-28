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
import dev.rosie.android.design.RosieTokens
import kotlin.math.cos
import kotlin.math.floor

/**
 * Shared 1:1 port of Linux Rosie's Cairo flowing 3-color ambient glow & palettes (`src/render.c`).
 *
 * Supports all Rosie themes: Rose (signature Wild Rose Crimson), Gemini, Aurora, Sunset, Crimson, Custom HSL.
 * Shared cleanly across both the Companion App and Keyboard IME.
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
 * Lightweight token shim forwarding to `RosieTokens` (zero legacy card-box or uppercase helpers).
 */
object RosieUiKit {
    const val BG_OBSIDIAN: Int = RosieTokens.CANVAS
    const val TEXT_PRIMARY: Int = RosieTokens.INK_PRIMARY
    const val TEXT_SECONDARY: Int = RosieTokens.INK_SECONDARY
    const val TEXT_MUTED: Int = RosieTokens.INK_MUTED
    const val COLOR_SAGE: Int = RosieTokens.SAGE
    const val COLOR_AMBER: Int = RosieTokens.AMBER
    const val COLOR_CORAL: Int = RosieTokens.CORAL
    const val COLOR_INCOGNITO: Int = RosieTokens.INCOGNITO

    val FONT_MEDIUM: Typeface get() = RosieTokens.Type.MEDIUM
    val FONT_REGULAR: Typeface get() = RosieTokens.Type.REGULAR
    val FONT_MONO: Typeface get() = RosieTokens.Type.MONO

    fun dp(ctx: Context, v: Float): Int = RosieTokens.dp(ctx, v)
    fun dpf(ctx: Context, v: Float): Float = RosieTokens.dpf(ctx, v)
    fun tintedFill(color: Int, alpha: Int): Int = RosieTokens.withAlphaByte(color, alpha)
}
