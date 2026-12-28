package dev.rosie.android.mascot

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.Shader
import kotlin.math.hypot
import kotlin.math.max

/**
 * Zero-allocation Android Canvas renderer mirroring `src/mascot_render.c` (`vox_render_mascot_rose`).
 *
 * Strictly honors the 1-color solid-ink monolithic Wild-Rose Aperture brand silhouette across all
 * 8 states with zero-white-flash continuous palette weight interpolation and optional soft ambient halo.
 */
class RosieMascotRenderer {
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
    }
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.ROUND
        strokeJoin = Paint.Join.ROUND
    }
    private val haloPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val petalPath = Path()
    private val px = FloatArray(RosieMascotMath.PETAL_PTS)
    private val py = FloatArray(RosieMascotMath.PETAL_PTS)

    private var lastHaloColor = 0
    private var haloShader: RadialGradient? = null

    private fun traceSmoothClosedLoop(pts: Array<RosiePt2>, radius: Float, tension: Float) {
        val n = RosieMascotMath.PETAL_PTS
        for (i in 0 until n) {
            px[i] = (pts[i].x * radius).toFloat()
            py[i] = (pts[i].y * radius).toFloat()
        }
        petalPath.reset()
        petalPath.moveTo(px[0], py[0])
        for (i in 0 until n) {
            val iPrev = (i + n - 1) % n
            val iNext = (i + 1) % n
            val iNN = (i + 2) % n

            val c1x = px[i] + (px[iNext] - px[iPrev]) * tension
            val c1y = py[i] + (py[iNext] - py[iPrev]) * tension
            val c2x = px[iNext] - (px[iNN] - px[i]) * tension
            val c2y = py[iNext] - (py[iNN] - py[i]) * tension
            petalPath.cubicTo(c1x, c1y, c2x, c2y, px[iNext], py[iNext])
        }
        petalPath.close()
    }

    /**
     * Draws the monolithic Wild-Rose mascot centered at (cx, cy) with normalized unit `radius`.
     * @param accentColorOpt Optional ARGB override for the primary ROSE palette slot (e.g. active theme).
     * @param drawHalo When true, paints a subtle feathered optical halo behind the rose.
     */
    fun draw(
        canvas: Canvas,
        cx: Float,
        cy: Float,
        radius: Float,
        pose: MascotPose,
        accentColorOpt: Int? = null,
        useAccent: Boolean = true,
        drawHalo: Boolean = false,
        haloAlpha: Float = 0.28f,
    ) {
        if (radius <= 2f) return

        val inkR = 0.95
        val inkG = 0.96
        val inkB = 0.98

        var baseR = pose.accentRgb[0]
        var baseG = pose.accentRgb[1]
        var baseB = pose.accentRgb[2]

        if (accentColorOpt != null) {
            val ar = Color.red(accentColorOpt) / 255.0
            val ag = Color.green(accentColorOpt) / 255.0
            val ab = Color.blue(accentColorOpt) / 255.0
            baseR = pose.colorW[0] * ar + pose.colorW[1] * 0.94 + pose.colorW[2] * inkR +
                pose.colorW[3] * 0.36 + pose.colorW[4] * 0.95
            baseG = pose.colorW[0] * ag + pose.colorW[1] * 0.72 + pose.colorW[2] * inkG +
                pose.colorW[3] * 0.78 + pose.colorW[4] * 0.56
            baseB = pose.colorW[0] * ab + pose.colorW[1] * 0.28 + pose.colorW[2] * inkB +
                pose.colorW[3] * 0.62 + pose.colorW[4] * 0.26
        }

        if (drawHalo && haloAlpha > 0.01f) {
            val hr = (RosieMascotMath.clamp(baseR, 0.0, 1.0) * 255.0).toInt()
            val hg = (RosieMascotMath.clamp(baseG, 0.0, 1.0) * 255.0).toInt()
            val hb = (RosieMascotMath.clamp(baseB, 0.0, 1.0) * 255.0).toInt()
            val hColor = Color.rgb(hr, hg, hb)
            if (haloShader == null || hColor != lastHaloColor) {
                lastHaloColor = hColor
                haloShader = RadialGradient(
                    0f, 0f, 1f,
                    intArrayOf(
                        Color.argb(180, hr, hg, hb),
                        Color.argb(72, hr, hg, hb),
                        Color.argb(16, hr, hg, hb),
                        Color.TRANSPARENT,
                    ),
                    floatArrayOf(0.0f, 0.42f, 0.76f, 1.0f),
                    Shader.TileMode.CLAMP,
                )
                haloPaint.shader = haloShader
            }
            val bloomBoost = 1.0f + 0.24f * pose.bloomOpen.toFloat().coerceIn(0f, 1.2f)
            val haloR = radius * 1.95f * bloomBoost
            haloPaint.alpha = (haloAlpha.coerceIn(0f, 1f) * 255f).toInt()
            canvas.save()
            canvas.translate(cx, cy)
            canvas.scale(haloR, haloR)
            canvas.drawRect(-1f, -1f, 1f, 1f, haloPaint)
            canvas.restore()
        }

        canvas.save()
        canvas.translate(cx, cy)

        for (i in 0 until RosieMascotMath.ROSE_PETALS) {
            val pt = pose.petals[i]
            if (pt.alpha <= 0.01) continue

            val gm = RosieMascotMath.clamp(pt.glyphMode, 0.0, 1.0)
            val pr: Double
            val pg: Double
            val pb: Double
            if (useAccent) {
                val lift = 0.19 * pt.emphasis * (1.0 - gm)
                pr = RosieMascotMath.clamp(baseR + (1.0 - baseR) * lift, 0.0, 1.0)
                pg = RosieMascotMath.clamp(baseG + (1.0 - baseG) * lift, 0.0, 1.0)
                pb = RosieMascotMath.clamp(baseB + (1.0 - baseB) * lift, 0.0, 1.0)
            } else {
                val v = if (pose.polishMorph > 0.05) (0.72 + 0.28 * pt.emphasis) else (0.84 + 0.16 * pt.emphasis)
                pr = inkR * v
                pg = inkG * v
                pb = inkB * v
            }

            val color = Color.argb(
                (RosieMascotMath.clamp(pt.alpha, 0.0, 1.0) * 255.0).toInt(),
                (pr * 255.0).toInt(),
                (pg * 255.0).toInt(),
                (pb * 255.0).toInt(),
            )

            if (gm > 0.86) {
                val x0 = (pt.barP0.x * radius).toFloat()
                val y0 = (pt.barP0.y * radius).toFloat()
                val x1 = (pt.barP1.x * radius).toFloat()
                val y1 = (pt.barP1.y * radius).toFloat()
                val br = max(1f, (pt.barRadius * radius).toFloat())
                if (hypot((x1 - x0).toDouble(), (y1 - y0).toDouble()) < 0.8) {
                    fillPaint.color = color
                    canvas.drawCircle(x0, y0, br, fillPaint)
                } else {
                    strokePaint.color = color
                    strokePaint.strokeWidth = br * 2f
                    canvas.drawLine(x0, y0, x1, y1, strokePaint)
                }
            } else {
                val tension = (0.20 - 0.06 * gm).toFloat()
                traceSmoothClosedLoop(pt.pts, radius, tension)
                fillPaint.color = color
                canvas.drawPath(petalPath, fillPaint)
            }
        }

        canvas.restore()
    }
}
