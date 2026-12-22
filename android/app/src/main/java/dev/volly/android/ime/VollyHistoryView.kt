package dev.volly.android.ime

import android.content.Context
import android.graphics.BlurMaskFilter
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.os.SystemClock
import android.text.TextPaint
import android.text.TextUtils
import android.view.MotionEvent
import android.view.VelocityTracker
import android.view.View
import dev.volly.android.net.VwpProtocol
import dev.volly.android.ui.VollyCairoGlow
import dev.volly.android.ui.VollyPalettes
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/**
 * Floating Smoked-Obsidian Vertical History Carousel matching Linux Volly's `picker.c`!
 *
 * Features:
 *  - Transparent floating canvas with feathered dark backdrop + vibrant Linux Cairo bottom wash
 *  - Progressive vertical blur (`BlurMaskFilter`) + smooth alpha & scale falloff away from center
 *  - Borderless frosted obsidian pill glowing softly behind the focused dictation
 *  - Buttery momentum scroll, snap-to-item, tap-to-insert, and smooth open/close fade
 */
class VollyHistoryView(
    context: Context,
    private val fixedHeightPx: Int,
) : View(context) {

    var onItemSelected: ((String) -> Unit)? = null
    var onDismiss: (() -> Unit)? = null

    private val dp = resources.displayMetrics.density
    private val rowStep = 44f * dp

    private var items: List<VwpProtocol.HistItem> = emptyList()
    private var loading = false
    private var paletteName = "gemini"
    private var glowIntensity = 1.15f

    private var scrollPos = 0f // in item index units (0 = first item centered)
    private var scrollVel = 0f
    private var dragging = false
    private var downY = 0f
    private var lastY = 0f
    private var downX = 0f
    private var moved = false
    private var velocityTracker: VelocityTracker? = null

    private var openTarget = 0f
    private var openProgress = 0f
    private var animTime = 0f
    private var lastFrameMs = 0L
    private var animating = false

    private val cairoGlow = VollyCairoGlow()
    private val focusPillRect = RectF()
    private val closeRect = RectF()

    private val pillPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val textPaint = TextPaint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create("sans-serif", Typeface.NORMAL)
    }
    private val labelPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        textSize = 13f * dp
    }

    // Pre-cached 3 progressive blur filters (ZERO per-frame BlurMaskFilter allocations!)
    private val blurLight = BlurMaskFilter(1.6f * dp, BlurMaskFilter.Blur.NORMAL)
    private val blurMed = BlurMaskFilter(3.4f * dp, BlurMaskFilter.Blur.NORMAL)
    private val blurHeavy = BlurMaskFilter(5.6f * dp, BlurMaskFilter.Blur.NORMAL)

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        val w = MeasureSpec.getSize(widthMeasureSpec)
        setMeasuredDimension(w, fixedHeightPx)
    }

    fun setTheme(palette: String, intensity: Float) {
        paletteName = palette.lowercase()
        glowIntensity = intensity.coerceIn(0f, 1.6f)
        invalidate()
    }

    fun openLoading() {
        loading = true
        items = emptyList()
        scrollPos = 0f
        scrollVel = 0f
        openTarget = 1f
        visibility = VISIBLE
        startAnim()
    }

    fun setItems(list: List<VwpProtocol.HistItem>) {
        loading = false
        items = list
        scrollPos = scrollPos.coerceIn(0f, max(0, list.size - 1).toFloat())
        invalidate()
    }

    fun close() {
        openTarget = 0f
        startAnim()
    }

    fun isOpen(): Boolean = visibility == VISIBLE && openTarget > 0.5f

    private fun startAnim() {
        if (!animating) {
            animating = true
            lastFrameMs = SystemClock.elapsedRealtime()
            postInvalidateOnAnimation()
        }
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (openTarget < 0.5f) return false
        when (event.actionMasked) {
            MotionEvent.ACTION_DOWN -> {
                dragging = true
                moved = false
                downX = event.x
                downY = event.y
                lastY = event.y
                scrollVel = 0f
                velocityTracker?.recycle()
                velocityTracker = VelocityTracker.obtain().apply { addMovement(event) }
                return true
            }
            MotionEvent.ACTION_MOVE -> {
                velocityTracker?.addMovement(event)
                val dy = event.y - lastY
                lastY = event.y
                if (abs(event.y - downY) > 6f * dp) moved = true
                if (items.size > 1) {
                    val maxIdx = (items.size - 1).toFloat()
                    scrollPos = (scrollPos - dy / rowStep).coerceIn(-0.35f, maxIdx + 0.35f)
                    startAnim()
                }
                return true
            }
            MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                dragging = false
                velocityTracker?.let { vt ->
                    vt.computeCurrentVelocity(1000)
                    val vy = vt.yVelocity
                    if (moved && items.size > 1) {
                        scrollVel = (-vy / rowStep).coerceIn(-22f, 22f)
                        startAnim()
                    }
                    vt.recycle()
                }
                velocityTracker = null

                if (!moved) {
                    if (closeRect.contains(event.x, event.y)) {
                        close()
                        onDismiss?.invoke()
                        return true
                    }
                    if (items.isNotEmpty()) {
                        val centerY = height * 0.54f
                        val tappedOffset = (event.y - centerY) / rowStep
                        val idx = (scrollPos + tappedOffset).roundToInt()
                        if (idx in items.indices && abs(event.y - centerY) < height * 0.44f) {
                            val chosen = items[idx].text
                            close()
                            onItemSelected?.invoke(chosen)
                            return true
                        }
                    }
                    // Tapping outside rows dismisses cleanly
                    close()
                    onDismiss?.invoke()
                }
                return true
            }
        }
        return true
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return

        val now = SystemClock.elapsedRealtime()
        val dt = if (lastFrameMs > 0L) ((now - lastFrameMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
        lastFrameMs = now
        animTime += dt

        // Open/close smooth easing
        val openSpeed = if (openTarget > openProgress) 9.5f else 11.5f
        openProgress += (openTarget - openProgress) * min(1f, dt * openSpeed)
        if (abs(openTarget - openProgress) < 0.01f) openProgress = openTarget
        if (openProgress <= 0.01f && openTarget == 0f) {
            visibility = GONE
            animating = false
            return
        }

        // Scroll momentum + overdamped snap to nearest item
        var moving = abs(openTarget - openProgress) > 0.01f
        if (!dragging && items.isNotEmpty()) {
            val maxIdx = (items.size - 1).toFloat()
            if (abs(scrollVel) > 0.08f) {
                scrollPos += scrollVel * dt
                scrollVel *= Math.pow(0.04, dt.toDouble()).toFloat()
                if (scrollPos < 0f) {
                    scrollPos = 0f
                    scrollVel = 0f
                } else if (scrollPos > maxIdx) {
                    scrollPos = maxIdx
                    scrollVel = 0f
                }
                moving = true
            } else {
                val targetIdx = scrollPos.roundToInt().coerceIn(0, items.size - 1).toFloat()
                val diff = targetIdx - scrollPos
                if (abs(diff) > 0.003f) {
                    scrollPos += diff * min(1f, dt * 13f)
                    moving = true
                } else {
                    scrollPos = targetIdx
                }
            }
        }

        val p = openProgress
        val ox = w * 0.5f
        val colW = min(w - 32f * dp, 460f * dp)

        // 1. Feathered elliptical dark floating mist + vibrant Cairo bottom glow (ZERO opaque rectangle!)
        cairoGlow.drawDarkScrim(canvas, ox, h, min(w * 0.72f, colW * 0.95f), h * 1.06f, 0.96f * p)
        cairoGlow.drawDarkScrim(canvas, ox, h * 0.52f, min(w * 0.62f, colW * 0.75f), h * 0.58f, 0.84f * p)

        val k = glowIntensity * p
        if (k > 0.01f) {
            cairoGlow.drawUnifiedWash(
                canvas, paletteName, false,
                ox, h, min(w * 0.66f, colW * 0.85f), h * 0.90f,
                animTime * 0.22f, min(0.62f, 0.46f * k),
            )
            cairoGlow.drawUnifiedWash(
                canvas, paletteName, false,
                ox, h, min(w * 0.52f, colW * 0.66f), h * 0.48f,
                animTime * 0.34f + 0.2f, min(0.76f, 0.58f * k),
            )
        }

        val slideY = (1f - p) * 14f * dp
        canvas.save()
        canvas.translate(0f, slideY)

        // Subtle Close action at top-right of centered column
        val closeX = ox + colW * 0.5f - 8f * dp
        val closeY = 20f * dp
        closeRect.set(closeX - 54f * dp, 0f, closeX + 12f * dp, 38f * dp)
        labelPaint.color = Color.argb((p * 175f).toInt(), 196, 210, 232)
        labelPaint.textAlign = Paint.Align.RIGHT
        canvas.drawText("Close", closeX, closeY, labelPaint)

        val centerY = h * 0.56f
        val accent = VollyPalettes.accentColor(paletteName)

        if (loading || items.isEmpty()) {
            labelPaint.color = Color.argb((p * 195f).toInt(), 188, 202, 224)
            labelPaint.textAlign = Paint.Align.CENTER
            canvas.drawText(if (loading) "Loading…" else "No recent dictations", ox, centerY, labelPaint)
            canvas.restore()
            if (moving || loading) postInvalidateOnAnimation() else animating = false
            return
        }

        // 2. Borderless frosted smoked-obsidian highlight pill behind the focused center item
        val pillH = 38f * dp
        focusPillRect.set(ox - colW * 0.5f, centerY - pillH * 0.5f, ox + colW * 0.5f, centerY + pillH * 0.5f)
        // Subtle theme glow right inside the focus slot
        cairoGlow.drawUnifiedWash(
            canvas, paletteName, false,
            ox, centerY + 10f * dp, colW * 0.46f, pillH * 0.95f,
            animTime * 0.28f, min(0.36f, 0.28f * k),
        )
        pillPaint.color = Color.argb((p * 218f).toInt(), 12, 16, 25)
        canvas.drawRoundRect(focusPillRect, pillH * 0.5f, pillH * 0.5f, pillPaint)

        // 3. Draw vertical carousel items with Linux picker.c progressive blur + alpha + scale falloff!
        val textMaxW = colW - 36f * dp
        val centerIdx = scrollPos.roundToInt()
        val firstVisible = max(0, centerIdx - 2)
        val lastVisible = min(items.size - 1, centerIdx + 2)

        textPaint.textAlign = Paint.Align.CENTER
        for (idx in firstVisible..lastVisible) {
            val delta = idx - scrollPos
            val dist = abs(delta)
            if (dist > 2.15f) continue

            val y = centerY + delta * rowStep
            // Smooth falloff matching Linux picker.c: crisp focused center -> soft blurred faded neighbors!
            val alphaFrac = (1f - dist * 0.48f).coerceIn(0.06f, 1f)
            val scale = (1f - dist * 0.085f).coerceIn(0.80f, 1f)
            val alphaInt = (alphaFrac * p * 248f).toInt().coerceIn(0, 255)

            textPaint.textSize = 14.5f * dp * scale
            textPaint.typeface = if (dist < 0.35f) {
                Typeface.create("sans-serif-medium", Typeface.NORMAL)
            } else {
                Typeface.create("sans-serif", Typeface.NORMAL)
            }
            textPaint.maskFilter = when {
                dist < 0.30f -> null
                dist < 0.90f -> blurLight
                dist < 1.50f -> blurMed
                else -> blurHeavy
            }
            textPaint.color = if (dist < 0.35f) {
                Color.argb(alphaInt, 248, 251, 255)
            } else {
                Color.argb(alphaInt, 198, 212, 234)
            }

            val singleLine = items[idx].text.replace('\n', ' ').trim()
            val ellipsized = TextUtils.ellipsize(singleLine, textPaint, textMaxW, TextUtils.TruncateAt.END).toString()
            val fm = textPaint.fontMetrics
            val ty = y - (fm.ascent + fm.descent) * 0.5f
            canvas.drawText(ellipsized, ox, ty, textPaint)
        }
        textPaint.maskFilter = null

        // Subtle centered item index dot/accent tint at top-left
        if (items.size > 1) {
            labelPaint.textAlign = Paint.Align.LEFT
            labelPaint.color = Color.argb((p * 185f).toInt(), Color.red(accent), Color.green(accent), Color.blue(accent))
            canvas.drawText("History", ox - colW * 0.5f + 10f * dp, closeY, labelPaint)
        }

        canvas.restore()

        if (moving || dragging || openTarget > 0.5f) {
            postInvalidateOnAnimation()
        } else {
            animating = false
        }
    }
}
