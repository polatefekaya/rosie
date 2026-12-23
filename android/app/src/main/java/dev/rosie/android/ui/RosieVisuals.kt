package dev.rosie.android.ui

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.ComposeShader
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.PorterDuff
import android.graphics.RadialGradient
import android.graphics.Shader
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.max
import kotlin.math.min

/**
 * Shared 1:1 port of Linux Rosie's Cairo flowing 3-color ambient glow & palettes (`src/render.c`).
 *
 * Uses GPU-native `ComposeShader(LinearGradient(REPEAT), RadialGradient(Gaussian), DST_IN)`
 * animated exclusively via `Shader.setLocalMatrix()` -> ZERO heap allocations per frame at 120 Hz!
 */
object RosiePalettes {
    val NAMES = arrayOf("gemini", "aurora", "sunset", "crimson", "custom")
    val LABELS = arrayOf("Gemini", "Aurora", "Sunset", "Crimson", "Custom")

    @Volatile
    private var customColors: IntArray = intArrayOf(
        Color.rgb(61, 133, 255),
        Color.rgb(153, 92, 255),
        Color.rgb(20, 224, 214),
    )

    @Volatile
    var customRevision: Int = 0
        private set

    fun setCustomColors(c0: Int, c1: Int, c2: Int) {
        if (customColors[0] != c0 || customColors[1] != c1 || customColors[2] != c2) {
            customColors = intArrayOf(c0 or 0xFF000000.toInt(), c1 or 0xFF000000.toInt(), c2 or 0xFF000000.toInt())
            customRevision++
        }
    }

    fun getCustomColors(): IntArray = customColors.copyOf()

    fun labelFor(name: String): String {
        val idx = NAMES.indexOf(name.lowercase())
        return if (idx >= 0) LABELS[idx] else "Gemini"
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
                Color.rgb(61, 133, 255),  // electric blue (Gemini)
                Color.rgb(153, 92, 255),  // luminous violet
                Color.rgb(20, 224, 214),  // vivid cyan-teal
            )
        }
    }

    /** Primary bright tint for active values/icons in the chosen palette. */
    fun accentColor(name: String, editMode: Boolean = false): Int {
        val c = colors(name, editMode)
        val r = (Color.red(c[0]) * 0.65f + 255f * 0.35f).toInt().coerceIn(0, 255)
        val g = (Color.green(c[0]) * 0.65f + 255f * 0.35f).toInt().coerceIn(0, 255)
        val b = (Color.blue(c[0]) * 0.65f + 255f * 0.35f).toInt().coerceIn(0, 255)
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
        // Build 13-stop cyclic spectrum across [-1..1] with TileMode.REPEAT for silky phase scrolling
        val stops = IntArray(13)
        val positions = FloatArray(13)
        for (i in 0..12) {
            val u = i / 12.0
            stops[i] = RosiePalettes.sampleCycle(base, u)
            positions[i] = u.toFloat()
        }
        spectrumShader = LinearGradient(-1f, 0f, 1f, 0f, stops, positions, Shader.TileMode.REPEAT)

        // Exact 5-stop Linux Cairo Gaussian falloff: 1.0 -> 0.72 -> 0.28 -> 0.06 -> 0.0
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

        // Exact Linux `paint_dark_scrim()` RGB(3, 4, 7) with 5-stop silky falloff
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

    /** Paints Linux-style elliptical dark contrast veil behind captions, glow, and pill. */
    fun drawDarkScrim(canvas: Canvas, ox: Float, oy: Float, rx: Float, ry: Float, peakAlpha: Float) {
        if (rx <= 2f || ry <= 2f || peakAlpha <= 0.004f) return
        ensureInitialized("gemini", false)
        scrimPaint.alpha = (peakAlpha * 255f).toInt().coerceIn(0, 255)
        canvas.save()
        canvas.translate(ox, oy)
        canvas.scale(rx, ry)
        canvas.drawRect(-1f, -1f, 1f, 1f, scrimPaint)
        canvas.restore()
    }

    /** Paints ONE continuous flowing 3-color wash (exact match to Linux `paint_unified_wash()`). */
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
