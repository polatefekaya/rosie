package dev.rosie.android.design

import android.animation.ValueAnimator
import android.app.Dialog
import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Rect
import android.graphics.RectF
import android.graphics.drawable.ColorDrawable
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.os.SystemClock
import android.text.TextUtils
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.Window
import android.view.WindowManager
import android.view.animation.DecelerateInterpolator
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import dev.rosie.android.ui.RosieCairoGlow
import dev.rosie.android.ui.RosiePalettes
import kotlin.math.min

/**
 * High-craft, borderless & cardless reusable UI component system for Rosie Android.
 *
 * Design principles:
 *  - Zero nested cards or stacked grey boxes
 *  - Razor-thin translucent hairlines & generous negative space
 *  - Strict sentence-case typography everywhere
 *  - Lightweight hardware-friendly rendering (downsampled aura buffer -> silky 120 Hz scrolling)
 */
object RosieComponents {

    /** Subtle ripple wash for borderless interactive surfaces. */
    fun borderlessRipple(ctx: Context, rippleColor: Int = RosieTokens.WASH_PRESS): RippleDrawable {
        val mask = ColorDrawable(Color.WHITE)
        return RippleDrawable(ColorStateList.valueOf(rippleColor), null, mask)
    }

    /** Crisp 1px translucent hairline separator. */
    fun hairline(ctx: Context, horizontalInsetDp: Float = 0f): View = View(ctx).apply {
        setBackgroundColor(RosieTokens.HAIRLINE)
        val inset = RosieTokens.dp(ctx, horizontalInsetDp)
        layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            RosieTokens.hairlinePx(ctx),
        ).apply {
            leftMargin = inset
            rightMargin = inset
        }
    }

    /**
     * Quiet sentence-case section header with optional right-aligned inline action link.
     * NEVER converts text to uppercase.
     */
    fun sectionHeader(
        ctx: Context,
        title: String,
        actionLabel: String? = null,
        accentColor: Int = RosieTokens.INK_PRIMARY,
        topPaddingDp: Float = 22f,
        onAction: (() -> Unit)? = null,
    ): LinearLayout = LinearLayout(ctx).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        val g = RosieTokens.dp(ctx, RosieTokens.Space.GUTTER)
        setPadding(g, RosieTokens.dp(ctx, topPaddingDp), g, RosieTokens.dp(ctx, 8f))
        layoutParams = LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.WRAP_CONTENT,
        )
        addView(TextView(ctx).apply {
            text = title
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_MUTED)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        if (!actionLabel.isNullOrBlank() && onAction != null) {
            addView(textAction(ctx, actionLabel, accentColor, onAction))
        }
    }

    /** Borderless inline text action with subtle tactile press fade. */
    fun textAction(
        ctx: Context,
        label: String,
        color: Int = RosieTokens.INK_PRIMARY,
        onClick: () -> Unit,
    ): TextView = TextView(ctx).apply {
        text = label
        textSize = 13.5f
        typeface = RosieTokens.Type.MEDIUM
        setTextColor(color)
        gravity = Gravity.CENTER
        val hp = RosieTokens.dp(ctx, 8f)
        val vp = RosieTokens.dp(ctx, 6f)
        setPadding(hp, vp, hp, vp)
        background = borderlessRipple(ctx, RosieTokens.withAlpha(color, 0.16f))
        setOnClickListener { onClick() }
    }

    /**
     * Clean primary action button — single translucent accent wash (no stacked card borders).
     * Used sparingly for primary commitments (Submit, Save, Record, Approve).
     */
    fun accentButton(
        ctx: Context,
        label: String,
        accentColor: Int,
        solid: Boolean = true,
        onClick: () -> Unit,
    ): TextView = TextView(ctx).apply {
        text = label
        textSize = 14f
        typeface = RosieTokens.Type.MEDIUM
        gravity = Gravity.CENTER
        val hp = RosieTokens.dp(ctx, 18f)
        val vp = RosieTokens.dp(ctx, 11f)
        setPadding(hp, vp, hp, vp)
        if (solid) {
            setTextColor(RosieTokens.INK_ON_ACCENT)
            background = GradientDrawable().apply {
                setColor(accentColor)
                cornerRadius = RosieTokens.dpf(ctx, 20f)
            }
        } else {
            setTextColor(accentColor)
            background = GradientDrawable().apply {
                setColor(RosieTokens.withAlpha(accentColor, 0.14f))
                cornerRadius = RosieTokens.dpf(ctx, 20f)
            }
        }
        attachPressScale(this)
        setOnClickListener { onClick() }
    }

    /** Minimal borderless underline input field (zero heavy grey box). */
    fun underlineInput(
        ctx: Context,
        hintText: String,
        initial: String = "",
        accentColor: Int = RosiePalettes.accentColor("rose"),
        singleLine: Boolean = true,
    ): LinearLayout {
        val wrap = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }
        val line = View(ctx).apply {
            setBackgroundColor(RosieTokens.HAIRLINE_STRONG)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                RosieTokens.hairlinePx(ctx),
            )
        }
        val edit = EditText(ctx).apply {
            tag = "input"
            hint = hintText
            setText(initial)
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            setHintTextColor(RosieTokens.INK_MUTED)
            background = null
            isSingleLine = singleLine
            setPadding(0, RosieTokens.dp(ctx, 10f), 0, RosieTokens.dp(ctx, 8f))
            setOnFocusChangeListener { _, hasFocus ->
                line.setBackgroundColor(if (hasFocus) accentColor else RosieTokens.HAIRLINE_STRONG)
            }
        }
        wrap.addView(edit)
        wrap.addView(line)
        return wrap
    }

    fun extractInput(container: ViewGroup): EditText =
        container.findViewWithTag("input")

    /** Gentle tactile scale on press, crisp settle on release. */
    fun attachPressScale(view: View, downScale: Float = 0.965f) {
        view.setOnTouchListener { v, ev ->
            when (ev.actionMasked) {
                MotionEvent.ACTION_DOWN -> v.animate().scaleX(downScale).scaleY(downScale).setDuration(75L).start()
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL ->
                    v.animate().scaleX(1f).scaleY(1f).setDuration(130L).start()
            }
            false
        }
    }

    /**
     * Shows a calm smoked-obsidian bottom sheet dialog (replaces jarring Android AlertDialogs).
     */
    fun showBottomSheet(
        ctx: Context,
        title: String,
        subtitle: String? = null,
        cancelable: Boolean = true,
        contentBuilder: (container: LinearLayout, dismiss: () -> Unit) -> Unit,
    ): Dialog {
        val dialog = Dialog(ctx)
        dialog.requestWindowFeature(Window.FEATURE_NO_TITLE)
        dialog.setCancelable(cancelable)
        dialog.setCanceledOnTouchOutside(cancelable)

        val root = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            val radius = RosieTokens.dpf(ctx, 22f)
            background = GradientDrawable().apply {
                setColor(RosieTokens.SHEET_SURFACE)
                cornerRadii = floatArrayOf(radius, radius, radius, radius, 0f, 0f, 0f, 0f)
            }
            setPadding(0, RosieTokens.dp(ctx, 10f), 0, RosieTokens.dp(ctx, 22f))
        }

        // Top drag handle
        val handle = View(ctx).apply {
            background = GradientDrawable().apply {
                setColor(RosieTokens.HAIRLINE_STRONG)
                cornerRadius = RosieTokens.dpf(ctx, 2f)
            }
            layoutParams = LinearLayout.LayoutParams(
                RosieTokens.dp(ctx, 36f),
                RosieTokens.dp(ctx, 4f),
            ).apply {
                gravity = Gravity.CENTER_HORIZONTAL
                bottomMargin = RosieTokens.dp(ctx, 14f)
            }
        }
        root.addView(handle)

        val g = RosieTokens.dp(ctx, RosieTokens.Space.GUTTER)
        val header = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, 0, g, RosieTokens.dp(ctx, 14f))
        }
        header.addView(TextView(ctx).apply {
            text = title
            textSize = RosieTokens.Type.TITLE_SP
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_PRIMARY)
        })
        if (!subtitle.isNullOrBlank()) {
            header.addView(TextView(ctx).apply {
                text = subtitle
                textSize = RosieTokens.Type.SUBTITLE_SP
                typeface = RosieTokens.Type.REGULAR
                setTextColor(RosieTokens.INK_SECONDARY)
                setPadding(0, RosieTokens.dp(ctx, 3f), 0, 0)
            })
        }
        root.addView(header)
        root.addView(hairline(ctx))

        val bodyScroll = ScrollView(ctx).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }
        val body = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, RosieTokens.dp(ctx, 14f), g, RosieTokens.dp(ctx, 6f))
        }
        contentBuilder(body) { dialog.dismiss() }
        bodyScroll.addView(body)
        root.addView(bodyScroll)

        dialog.setContentView(root)
        dialog.window?.let { win ->
            win.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            win.setDimAmount(0.68f)
            win.setGravity(Gravity.BOTTOM)
            win.setLayout(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
            win.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
        }
        dialog.show()
        return dialog
    }
}

/**
 * Ultra-lightweight downsampled GPU-upscaled ambient aura backdrop.
 *
 * Instead of running two full-screen 1080x2400 ComposeShaders at 120 Hz (which caused scrolling
 * stutter and heat), this renders the exact Linux Rosie `RosieCairoGlow` wash into a tiny
 * `96x160` offscreen bitmap at a calm ~12 fps only while active, and GPU-blits it with bilinear
 * filtering in < 0.05 ms/frame. Zero jank, buttery 120 Hz everywhere!
 */
class RosieAuraBackdrop(context: Context) : View(context) {
    private val cairoGlow = RosieCairoGlow()
    private val bufferW = 96
    private val bufferH = 160
    private val offscreenBitmap: Bitmap = Bitmap.createBitmap(bufferW, bufferH, Bitmap.Config.ARGB_8888)
    private val offscreenCanvas = Canvas(offscreenBitmap)
    private val blitPaint = Paint(Paint.FILTER_BITMAP_FLAG or Paint.DITHER_FLAG)
    private val dstRect = Rect()

    private var palette = "rose"
    private var intensity = 1.0f
    private var active = true
    private var phase = 0f
    private var lastStepMs = 0L
    private var dirty = true

    private val stepRunnable = Runnable {
        if (!active || intensity <= 0.01f) return@Runnable
        val now = SystemClock.elapsedRealtime()
        val dt = if (lastStepMs > 0L) ((now - lastStepMs) / 1000f).coerceIn(0.01f, 0.25f) else 0.08f
        lastStepMs = now
        phase += dt * 0.11f
        dirty = true
        invalidate()
        scheduleNextStep()
    }

    fun setTheme(pal: String, glow: Float) {
        palette = pal.lowercase()
        intensity = glow.coerceIn(0f, 1.6f)
        dirty = true
        invalidate()
        removeCallbacks(stepRunnable)
        if (active && intensity > 0.01f) scheduleNextStep()
    }

    fun setActive(a: Boolean) {
        active = a
        removeCallbacks(stepRunnable)
        if (a && intensity > 0.01f) {
            lastStepMs = SystemClock.elapsedRealtime()
            dirty = true
            invalidate()
            scheduleNextStep()
        }
    }

    private fun scheduleNextStep() {
        removeCallbacks(stepRunnable)
        postDelayed(stepRunnable, 85L) // ~12 Hz calm aurora drift -> negligible GPU/CPU cost
    }

    private fun renderOffscreen() {
        offscreenBitmap.eraseColor(RosieTokens.CANVAS)
        if (intensity > 0.01f) {
            val ox = bufferW * 0.5f
            val rx = bufferW * 0.88f
            val ry = bufferH * 0.44f
            cairoGlow.drawUnifiedWash(
                offscreenCanvas, palette, false,
                ox, 0f, rx, ry,
                phase, min(0.36f, 0.28f * intensity),
            )
            cairoGlow.drawUnifiedWash(
                offscreenCanvas, palette, false,
                ox, 0f, rx * 0.62f, ry * 0.40f,
                phase * 1.35f + 0.22f, min(0.44f, 0.34f * intensity),
            )
        }
        dirty = false
    }

    override fun onDraw(canvas: Canvas) {
        if (width <= 0 || height <= 0) return
        if (dirty) renderOffscreen()
        dstRect.set(0, 0, width, height)
        canvas.drawBitmap(offscreenBitmap, null, dstRect, blitPaint)
    }

    override fun onDetachedFromWindow() {
        removeCallbacks(stepRunnable)
        super.onDetachedFromWindow()
    }
}

/** Tiny luminous status dot (7dp) with optional soft ambient halo. */
class RosieStatusDot(context: Context) : View(context) {
    private val corePaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val haloPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private var dotColor: Int = RosieTokens.INK_MUTED

    init {
        val sz = RosieTokens.dp(context, 12f)
        layoutParams = LinearLayout.LayoutParams(sz, sz)
    }

    fun setColor(color: Int) {
        if (dotColor != color) {
            dotColor = color
            invalidate()
        }
    }

    override fun onDraw(canvas: Canvas) {
        val cx = width * 0.5f
        val cy = height * 0.5f
        val r = min(cx, cy) * 0.52f
        haloPaint.color = RosieTokens.withAlpha(dotColor, 0.28f)
        canvas.drawCircle(cx, cy, r * 1.75f, haloPaint)
        corePaint.color = dotColor
        canvas.drawCircle(cx, cy, r, corePaint)
    }
}

/**
 * Custom smooth spring-animated borderless toggle switch.
 */
class RosieToggle(context: Context) : View(context) {
    var onCheckedChanged: ((Boolean) -> Unit)? = null

    private var checked: Boolean = false
    private var progress: Float = 0f
    private var accentColor: Int = RosiePalettes.accentColor("rose")
    private var animator: ValueAnimator? = null

    private val trackPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val strokePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
    }
    private val thumbPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val trackRect = RectF()
    private val dp = resources.displayMetrics.density

    init {
        isClickable = true
        isFocusable = true
        setOnClickListener {
            setChecked(!checked, animate = true)
            onCheckedChanged?.invoke(checked)
        }
    }

    override fun onMeasure(widthMeasureSpec: Int, heightMeasureSpec: Int) {
        setMeasuredDimension((44f * dp).toInt(), (26f * dp).toInt())
    }

    fun isChecked(): Boolean = checked

    fun setAccentColor(color: Int) {
        if (accentColor != color) {
            accentColor = color
            invalidate()
        }
    }

    fun setChecked(value: Boolean, animate: Boolean = false) {
        if (checked == value && !animate) {
            progress = if (value) 1f else 0f
            invalidate()
            return
        }
        checked = value
        animator?.cancel()
        val target = if (value) 1f else 0f
        if (!animate) {
            progress = target
            invalidate()
            return
        }
        animator = ValueAnimator.ofFloat(progress, target).apply {
            duration = 170L
            interpolator = DecelerateInterpolator(2f)
            addUpdateListener {
                progress = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        val pad = 1.5f * dp
        trackRect.set(pad, pad, w - pad, h - pad)
        val radius = (h - pad * 2f) * 0.5f

        val offFill = RosieTokens.withAlpha(Color.WHITE, 0.08f)
        val onFill = RosieTokens.withAlpha(accentColor, 0.88f)
        trackPaint.color = RosieTokens.blend(offFill, onFill, progress)
        canvas.drawRoundRect(trackRect, radius, radius, trackPaint)

        if (progress < 0.95f) {
            strokePaint.strokeWidth = 0.8f * dp
            strokePaint.color = RosieTokens.withAlpha(Color.WHITE, 0.14f * (1f - progress))
            canvas.drawRoundRect(trackRect, radius, radius, strokePaint)
        }

        val thumbR = radius - 2.6f * dp
        val startX = pad + radius
        val endX = w - pad - radius
        val cx = startX + (endX - startX) * progress
        val cy = h * 0.5f
        thumbPaint.color = RosieTokens.blend(RosieTokens.INK_SECONDARY, Color.WHITE, progress)
        canvas.drawCircle(cx, cy, thumbR, thumbPaint)
    }
}

/**
 * Borderless edge-to-edge interactive row matching Rosie's desktop settings/hub aesthetic.
 * Zero card wrappers — separates cleanly with `RosieComponents.hairline()`.
 */
class RosieRow(
    context: Context,
    title: String = "",
    subtitle: String? = null,
    trailingText: String? = null,
    showChevron: Boolean = false,
) : LinearLayout(context) {

    val statusDot: RosieStatusDot
    val titleView: TextView
    val subtitleView: TextView
    val trailingView: TextView
    val chevronView: TextView
    val accessorySlot: FrameLayout

    init {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        val vp = RosieTokens.dp(context, 14f)
        setPadding(g, vp, g, vp)
        minimumHeight = RosieTokens.dp(context, 54f)
        background = RosieComponents.borderlessRipple(context)
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)

        statusDot = RosieStatusDot(context).apply {
            visibility = GONE
            (layoutParams as LayoutParams).rightMargin = RosieTokens.dp(context, 10f)
        }
        addView(statusDot)

        val textCol = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        titleView = TextView(context).apply {
            text = title
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            maxLines = 2
            ellipsize = TextUtils.TruncateAt.END
        }
        subtitleView = TextView(context).apply {
            text = subtitle ?: ""
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_SECONDARY)
            maxLines = 2
            ellipsize = TextUtils.TruncateAt.END
            setPadding(0, RosieTokens.dp(context, 2f), 0, 0)
            visibility = if (subtitle.isNullOrBlank()) GONE else VISIBLE
        }
        textCol.addView(titleView)
        textCol.addView(subtitleView)
        addView(textCol)

        trailingView = TextView(context).apply {
            text = trailingText ?: ""
            textSize = 13.5f
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_SECONDARY)
            setPadding(RosieTokens.dp(context, 12f), 0, 0, 0)
            visibility = if (trailingText.isNullOrBlank()) GONE else VISIBLE
        }
        addView(trailingView)

        accessorySlot = FrameLayout(context).apply {
            visibility = GONE
            setPadding(RosieTokens.dp(context, 12f), 0, 0, 0)
        }
        addView(accessorySlot)

        chevronView = TextView(context).apply {
            text = "›"
            textSize = 19f
            typeface = RosieTokens.Type.LIGHT
            setTextColor(RosieTokens.INK_FAINT)
            setPadding(RosieTokens.dp(context, 8f), 0, 0, 0)
            visibility = if (showChevron) VISIBLE else GONE
        }
        addView(chevronView)
    }

    fun setTitle(text: String, color: Int = RosieTokens.INK_PRIMARY) {
        titleView.text = text
        titleView.setTextColor(color)
    }

    fun setSubtitle(text: String?, color: Int = RosieTokens.INK_SECONDARY) {
        subtitleView.text = text ?: ""
        subtitleView.setTextColor(color)
        subtitleView.visibility = if (text.isNullOrBlank()) GONE else VISIBLE
    }

    fun setTrailing(text: String?, color: Int = RosieTokens.INK_SECONDARY) {
        trailingView.text = text ?: ""
        trailingView.setTextColor(color)
        trailingView.visibility = if (text.isNullOrBlank()) GONE else VISIBLE
    }

    fun setDotColor(color: Int?) {
        if (color == null) {
            statusDot.visibility = GONE
        } else {
            statusDot.visibility = VISIBLE
            statusDot.setColor(color)
        }
    }

    fun setAccessory(view: View) {
        accessorySlot.removeAllViews()
        accessorySlot.addView(view)
        accessorySlot.visibility = VISIBLE
    }
}

/**
 * Clean borderless hairline-underlined segmented bar (ZERO boxy pill backgrounds).
 */
class RosieSegmentedBar(
    context: Context,
    private val labels: List<String>,
    private val onSelect: (Int) -> Unit,
) : FrameLayout(context) {

    private val row = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
    }
    private val buttons = ArrayList<TextView>(labels.size)
    private val indicatorPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val hairlinePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = RosieTokens.HAIRLINE
    }

    private var selectedIndex: Int = 0
    private var indicatorPos: Float = 0f
    private var accentColor: Int = RosiePalettes.accentColor("rose")
    private var animator: ValueAnimator? = null
    private val dp = resources.displayMetrics.density

    init {
        setWillNotDraw(false)
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        row.setPadding(g, 0, g, 0)
        for (i in labels.indices) {
            val tv = TextView(context).apply {
                text = labels[i]
                textSize = 14f
                typeface = RosieTokens.Type.MEDIUM
                gravity = Gravity.CENTER
                setPadding(0, RosieTokens.dp(context, 10f), 0, RosieTokens.dp(context, 12f))
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener {
                    select(i, animate = true)
                    onSelect(i)
                }
            }
            buttons.add(tv)
            row.addView(tv)
        }
        addView(row, LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        refreshStyles()
    }

    fun select(index: Int, animate: Boolean = false) {
        val clamped = index.coerceIn(0, labels.lastIndex)
        selectedIndex = clamped
        refreshStyles()
        animator?.cancel()
        if (!animate) {
            indicatorPos = clamped.toFloat()
            invalidate()
            return
        }
        animator = ValueAnimator.ofFloat(indicatorPos, clamped.toFloat()).apply {
            duration = 180L
            interpolator = DecelerateInterpolator(2.2f)
            addUpdateListener {
                indicatorPos = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    fun setAccentColor(color: Int) {
        accentColor = color
        refreshStyles()
        invalidate()
    }

    private fun refreshStyles() {
        for (i in buttons.indices) {
            val sel = i == selectedIndex
            buttons[i].setTextColor(if (sel) RosieTokens.INK_PRIMARY else RosieTokens.INK_MUTED)
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val h = height.toFloat()
        val hl = RosieTokens.hairlinePx(context).toFloat()
        canvas.drawRect(0f, h - hl, width.toFloat(), h, hairlinePaint)

        if (labels.isEmpty()) return
        val gutter = RosieTokens.dpf(context, RosieTokens.Space.GUTTER)
        val usable = (width - gutter * 2f).coerceAtLeast(1f)
        val segW = usable / labels.size
        val cx = gutter + (indicatorPos + 0.5f) * segW
        val barW = min(segW * 0.44f, 44f * dp)
        indicatorPaint.color = accentColor
        canvas.drawRoundRect(
            cx - barW * 0.5f,
            h - 2.2f * dp,
            cx + barW * 0.5f,
            h,
            1.1f * dp,
            1.1f * dp,
            indicatorPaint,
        )
    }
}

/**
 * Ultra-clean borderless bottom navigation bar separated by a single top hairline.
 * Active tab is signaled by bright ink + a tiny 4dp luminous rose dot underneath (zero boxes!).
 */
class RosieNavBar(
    context: Context,
    private val labels: List<String>,
    private val onSelect: (Int) -> Unit,
) : FrameLayout(context) {

    private val row = LinearLayout(context).apply {
        orientation = LinearLayout.HORIZONTAL
        gravity = Gravity.CENTER_VERTICAL
    }
    private val buttons = ArrayList<TextView>(labels.size)
    private val dotPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val dotHaloPaint = Paint(Paint.ANTI_ALIAS_FLAG)
    private val hairlinePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = RosieTokens.HAIRLINE
    }

    private var selectedIndex: Int = 0
    private var dotPos: Float = 0f
    private var accentColor: Int = RosiePalettes.accentColor("rose")
    private var animator: ValueAnimator? = null
    private val dp = resources.displayMetrics.density

    init {
        setWillNotDraw(false)
        setBackgroundColor(RosieTokens.withAlpha(RosieTokens.CANVAS, 0.94f))
        row.setPadding(
            RosieTokens.dp(context, 10f),
            RosieTokens.dp(context, 8f),
            RosieTokens.dp(context, 10f),
            RosieTokens.dp(context, 16f),
        )
        for (i in labels.indices) {
            val tv = TextView(context).apply {
                text = labels[i]
                textSize = 13f
                typeface = RosieTokens.Type.MEDIUM
                gravity = Gravity.CENTER
                setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 8f))
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener {
                    select(i, animate = true)
                    onSelect(i)
                }
            }
            buttons.add(tv)
            row.addView(tv)
        }
        addView(row, LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        refreshStyles()
    }

    fun select(index: Int, animate: Boolean = false) {
        val clamped = index.coerceIn(0, labels.lastIndex)
        selectedIndex = clamped
        refreshStyles()
        animator?.cancel()
        if (!animate) {
            dotPos = clamped.toFloat()
            invalidate()
            return
        }
        animator = ValueAnimator.ofFloat(dotPos, clamped.toFloat()).apply {
            duration = 190L
            interpolator = DecelerateInterpolator(2.2f)
            addUpdateListener {
                dotPos = it.animatedValue as Float
                invalidate()
            }
            start()
        }
    }

    fun setAccentColor(color: Int) {
        accentColor = color
        refreshStyles()
        invalidate()
    }

    private fun refreshStyles() {
        for (i in buttons.indices) {
            val sel = i == selectedIndex
            buttons[i].setTextColor(if (sel) RosieTokens.INK_PRIMARY else RosieTokens.INK_MUTED)
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val hl = RosieTokens.hairlinePx(context).toFloat()
        canvas.drawRect(0f, 0f, width.toFloat(), hl, hairlinePaint)

        if (labels.isEmpty()) return
        val pad = 10f * dp
        val usable = (width - pad * 2f).coerceAtLeast(1f)
        val segW = usable / labels.size
        val cx = pad + (dotPos + 0.5f) * segW
        val cy = height - 11f * dp

        dotHaloPaint.color = RosieTokens.withAlpha(accentColor, 0.30f)
        canvas.drawCircle(cx, cy, 4.8f * dp, dotHaloPaint)
        dotPaint.color = accentColor
        canvas.drawCircle(cx, cy, 2.2f * dp, dotPaint)
    }
}
