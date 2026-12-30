package dev.rosie.android.ui.components

import android.os.Build
import android.view.HapticFeedbackConstants
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.snap
import androidx.compose.animation.core.spring
import androidx.compose.foundation.background
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.input.pointer.PointerInputChange
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalView
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosiePalette
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieType
import kotlin.math.abs
import kotlin.math.roundToInt

private fun performDetentBump(view: android.view.View) {
    val flag = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
        HapticFeedbackConstants.SEGMENT_FREQUENT_TICK
    } else {
        HapticFeedbackConstants.CLOCK_TICK
    }
    view.performHapticFeedback(flag)
}

/**
 * Shared scroll-safe horizontal scrubber gesture modifier:
 *  - Uses ONE `pointerInput(Unit)` + `rememberUpdatedState` so recompositions NEVER cancel a live drag!
 *  - Yields immediately to parent `verticalScroll` when the user swipes vertically, while locking
 *    silky-smoothly into horizontal scrubbing when moving horizontally or tapping directly.
 */
@Composable
private fun Modifier.rosieScrubPointer(
    onTapX: (Float) -> Unit,
    onDragStartX: (Float) -> Unit,
    onDragMoveX: (Float) -> Unit,
    onDragEndX: (Float) -> Unit,
    onDragCancel: () -> Unit,
): Modifier {
    val tapCb by rememberUpdatedState(onTapX)
    val startCb by rememberUpdatedState(onDragStartX)
    val moveCb by rememberUpdatedState(onDragMoveX)
    val endCb by rememberUpdatedState(onDragEndX)
    val cancelCb by rememberUpdatedState(onDragCancel)

    return this.pointerInput(Unit) {
        val slop = viewConfiguration.touchSlop
        awaitEachGesture {
            val down = awaitFirstDown(requireUnconsumed = false)
            val startX = down.position.x
            val startY = down.position.y
            var lastX = startX
            var lockedHorizontal = false
            var abortedForVerticalScroll = false

            while (true) {
                val event = awaitPointerEvent()
                val change: PointerInputChange = event.changes.firstOrNull { it.id == down.id }
                    ?: event.changes.firstOrNull()
                    ?: break

                if (!change.pressed) {
                    if (lockedHorizontal) {
                        change.consume()
                        endCb(lastX)
                    } else if (!abortedForVerticalScroll && !change.isConsumed) {
                        change.consume()
                        tapCb(change.position.x)
                    }
                    break
                }

                val dx = change.position.x - startX
                val dy = change.position.y - startY
                if (!lockedHorizontal) {
                    if (abs(dy) > slop && abs(dy) > abs(dx) * 1.15f) {
                        abortedForVerticalScroll = true
                        break
                    }
                    if (abs(dx) > slop * 0.35f && abs(dx) >= abs(dy)) {
                        lockedHorizontal = true
                        lastX = change.position.x
                        change.consume()
                        startCb(lastX)
                    }
                } else {
                    lastX = change.position.x
                    change.consume()
                    moveCb(lastX)
                }
            }

            if (lockedHorizontal && abortedForVerticalScroll) {
                cancelCb()
            }
        }
    }
}

/**
 * Shared Sculpted Capsule-in-Capsule GPU Scrubber Rail (ZERO protruding white balls, ZERO borders!).
 *
 *  - Recessed obsidian capsule (`34dp` resting -> `38dp` gently expanding while scrubbing)
 *  - Nested GPU-flowing palette fill pill with `24dp` minimum cap width so `0%` stays crisp & balanced
 *  - Refined internal tactile vertical grip bar tucked inside the fill tip
 *  - Optional subtle vertical hairline detent ticks inside the unfilled track
 */
@Composable
private fun RosieCapsuleRail(
    fraction: Float,
    dragging: Boolean,
    detentCount: Int,
    fillBrushColor: Color?,
    onTapX: (Float, Float) -> Unit,
    onDragStartX: (Float, Float) -> Unit,
    onDragMoveX: (Float, Float) -> Unit,
    onDragEndX: (Float, Float) -> Unit,
    onDragCancel: () -> Unit,
) {
    val pal = LocalRosiePalette.current
    val reduceMotion = LocalRosieReduceMotion.current
    val density = LocalDensity.current

    val capsuleHeight by animateDpAsState(
        targetValue = if (dragging && !reduceMotion) 38.dp else 34.dp,
        animationSpec = if (reduceMotion) snap() else spring(dampingRatio = 0.78f, stiffness = 540f),
        label = "capsuleH",
    )
    val notchHeight by animateDpAsState(
        targetValue = if (dragging) 17.dp else 13.dp,
        animationSpec = if (reduceMotion) snap() else spring(dampingRatio = 0.75f, stiffness = 560f),
        label = "notchH",
    )
    val clamped = fraction.coerceIn(0f, 1f)

    BoxWithConstraints(
        modifier = Modifier
            .fillMaxWidth()
            .height(42.dp),
        contentAlignment = Alignment.CenterStart,
    ) {
        val totalWidthDp = maxWidth.coerceAtLeast(40.dp)
        val totalWidthPx = with(density) { totalWidthDp.toPx() }.coerceAtLeast(1f)
        val insetDp = 3.dp
        val minPillDp = 24.dp
        val innerMaxDp = (totalWidthDp - insetDp * 2).coerceAtLeast(minPillDp)
        val fillWidthDp = minPillDp + (innerMaxDp - minPillDp) * clamped

        Box(
            modifier = Modifier
                .fillMaxWidth()
                .height(42.dp)
                .rosieScrubPointer(
                    onTapX = { x -> onTapX(x, totalWidthPx) },
                    onDragStartX = { x -> onDragStartX(x, totalWidthPx) },
                    onDragMoveX = { x -> onDragMoveX(x, totalWidthPx) },
                    onDragEndX = { x -> onDragEndX(x, totalWidthPx) },
                    onDragCancel = onDragCancel,
                ),
            contentAlignment = Alignment.CenterStart,
        ) {
            // Outer recessed obsidian capsule
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .height(capsuleHeight)
                    .clip(RoundedCornerShape(13.dp))
                    .background(Color(0xFF151721)),
                contentAlignment = Alignment.CenterStart,
            ) {
                // Subtle internal hairline detent notches along the dark recessed track
                if (detentCount > 2) {
                    val usableSpanDp = (innerMaxDp - minPillDp).coerceAtLeast(1.dp)
                    for (i in 1 until detentCount - 1) {
                        val f = i.toFloat() / (detentCount - 1).toFloat()
                        val tickX = insetDp + (minPillDp / 2f) + usableSpanDp * f - 1.dp
                        Box(
                            modifier = Modifier
                                .offset(x = tickX)
                                .width(2.dp)
                                .height(8.dp)
                                .clip(CircleShape)
                                .background(Color(0x26FFFFFF)),
                        )
                    }
                }

                // Active nested GPU-flowing pill bar with tucked internal grip notch
                Box(
                    modifier = Modifier
                        .padding(insetDp)
                        .width(fillWidthDp)
                        .fillMaxHeight()
                        .clip(RoundedCornerShape(10.dp)),
                    contentAlignment = Alignment.CenterEnd,
                ) {
                    if (fillBrushColor != null) {
                        Box(
                            modifier = Modifier
                                .matchParentSize()
                                .background(fillBrushColor),
                        )
                    } else {
                        RosiePaletteFlowSurface(
                            paletteName = pal.name,
                            customRevision = pal.customRevision,
                            cornerRadius = 10.dp,
                            animateFlow = !reduceMotion,
                            boost = if (dragging) 0.18f else 0f,
                            modifier = Modifier.matchParentSize(),
                        ) {}
                    }

                    // Internal vertical tactile grip bar (zero protruding lollipop dot!)
                    Box(
                        modifier = Modifier
                            .padding(end = 6.dp)
                            .width(if (dragging) 3.5.dp else 3.dp)
                            .height(notchHeight)
                            .clip(CircleShape)
                            .background(if (dragging) Color.White else Color(0xD8FFFFFF)),
                    )
                }
            }
        }
    }
}

/**
 * Custom Tactile Detent Capsule Slider with GPU Flowing Fill & Haptic Bump on Every Step.
 *
 * Strictly for genuinely ordinal / stepped scales (e.g. `Thinking` level, `Image Edge` resolution,
 * `Image Detail`, `Dictation Polish`) — NEVER for categorical lists like protocols or providers!
 */
@Composable
fun RosieDetentSlider(
    label: String,
    options: List<String>,
    selectedIndex: Int,
    onSelectIndex: (Int) -> Unit,
    modifier: Modifier = Modifier,
    displayLabels: List<String> = options,
    valueBadge: String? = null,
    subtitle: String? = null,
) {
    if (options.isEmpty()) return
    val c = LocalRosieColors.current
    val reduceMotion = LocalRosieReduceMotion.current
    val view = LocalView.current

    val safeExternalIdx = selectedIndex.coerceIn(0, options.lastIndex)
    val latestOnSelect by rememberUpdatedState(onSelectIndex)

    // Optimistic local index prevents snap-back while waiting for server WebSocket round-trip!
    var optimisticIdx by remember(safeExternalIdx, options.size) { mutableIntStateOf(safeExternalIdx) }
    var dragging by remember { mutableStateOf(false) }
    var dragFraction by remember(safeExternalIdx, options.size) {
        mutableFloatStateOf(if (options.size <= 1) 0f else safeExternalIdx.toFloat() / (options.size - 1).toFloat())
    }
    var lastHapticIdx by remember(options.size) { mutableIntStateOf(safeExternalIdx) }

    val targetFraction = if (dragging) {
        dragFraction
    } else {
        if (options.size <= 1) 0f else optimisticIdx.toFloat() / (options.size - 1).toFloat()
    }
    val smoothFraction by animateFloatAsState(
        targetValue = targetFraction,
        animationSpec = if (reduceMotion || dragging) snap() else spring(dampingRatio = 0.82f, stiffness = 520f),
        label = "detentCapsulePos",
    )

    val activeIdx = if (dragging && options.size > 1) {
        (dragFraction * (options.size - 1)).roundToInt().coerceIn(0, options.lastIndex)
    } else optimisticIdx.coerceIn(0, options.lastIndex)
    val badgeText = valueBadge?.takeIf { !dragging && activeIdx == safeExternalIdx }
        ?: displayLabels.getOrElse(activeIdx) { options[activeIdx] }

    fun fracFromX(xPx: Float, widthPx: Float): Float {
        val margin = (widthPx * 0.04f).coerceAtLeast(12f)
        val span = (widthPx - margin * 2f).coerceAtLeast(1f)
        return ((xPx - margin) / span).coerceIn(0f, 1f)
    }

    fun stepFromFrac(frac: Float): Int =
        if (options.size <= 1) 0 else (frac * (options.size - 1)).roundToInt().coerceIn(0, options.lastIndex)

    Column(modifier = modifier.fillMaxWidth()) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(text = label, style = RosieType.RowTitle, color = c.inkPrimary)
                if (!subtitle.isNullOrBlank()) {
                    Text(
                        text = subtitle,
                        style = RosieType.Caption,
                        color = c.inkMuted,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            Spacer(Modifier.width(10.dp))
            Box(
                modifier = Modifier
                    .clip(CircleShape)
                    .background(c.accentSoft)
                    .padding(horizontal = 10.dp, vertical = 4.dp),
            ) {
                Text(
                    text = badgeText,
                    style = RosieType.MonoCaption,
                    color = c.accent,
                )
            }
        }

        Spacer(Modifier.height(6.dp))

        RosieCapsuleRail(
            fraction = smoothFraction,
            dragging = dragging,
            detentCount = options.size,
            fillBrushColor = null,
            onTapX = { x, w ->
                val f = fracFromX(x, w)
                val idx = stepFromFrac(f)
                if (idx != lastHapticIdx) {
                    lastHapticIdx = idx
                    performDetentBump(view)
                }
                optimisticIdx = idx
                dragFraction = if (options.size <= 1) 0f else idx.toFloat() / (options.size - 1).toFloat()
                latestOnSelect(idx)
            },
            onDragStartX = { x, w ->
                dragging = true
                val f = fracFromX(x, w)
                dragFraction = f
                val idx = stepFromFrac(f)
                if (idx != lastHapticIdx) {
                    lastHapticIdx = idx
                    performDetentBump(view)
                }
            },
            onDragMoveX = { x, w ->
                val f = fracFromX(x, w)
                dragFraction = f
                val idx = stepFromFrac(f)
                if (idx != lastHapticIdx) {
                    lastHapticIdx = idx
                    performDetentBump(view)
                }
            },
            onDragEndX = { x, w ->
                val f = fracFromX(x, w)
                val finalIdx = stepFromFrac(f)
                optimisticIdx = finalIdx
                dragging = false
                latestOnSelect(finalIdx)
            },
            onDragCancel = {
                dragging = false
            },
        )

        // Compact step labels aligned beneath the capsule
        if (displayLabels.size in 2..6) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 4.dp),
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                displayLabels.forEachIndexed { idx, lbl ->
                    Text(
                        text = lbl,
                        style = RosieType.Caption,
                        color = if (idx == activeIdx) c.inkPrimary else c.inkMuted,
                        maxLines = 1,
                    )
                }
            }
        }
    }
}

/**
 * Custom Tactile Continuous GPU Capsule Scrubber with periodic Haptic Ticks
 * (for Temperature, Top-P, Min-P, Speech Pace, Ambient Glow, Custom Color HSV).
 */
@Composable
fun RosieContinuousSlider(
    label: String,
    valueText: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    onValueChange: (Float) -> Unit,
    modifier: Modifier = Modifier,
    onValueChangeFinished: ((Float) -> Unit)? = null,
    hapticTicks: Int = 16,
    fillBrushColor: Color? = null,
) {
    val c = LocalRosieColors.current
    val view = LocalView.current

    val span = (range.endInclusive - range.start).coerceAtLeast(0.0001f)
    val latestOnChange by rememberUpdatedState(onValueChange)
    val latestOnFinish by rememberUpdatedState(onValueChangeFinished)

    var dragging by remember { mutableStateOf(false) }
    var localVal by remember(value) { mutableFloatStateOf(value.coerceIn(range.start, range.endInclusive)) }
    val displayVal = if (dragging) localVal else value.coerceIn(range.start, range.endInclusive)
    val frac = ((displayVal - range.start) / span).coerceIn(0f, 1f)
    var lastBucket by remember(hapticTicks) { mutableIntStateOf((frac * hapticTicks).roundToInt()) }

    fun emitX(xPx: Float, widthPx: Float, finish: Boolean) {
        val margin = (widthPx * 0.04f).coerceAtLeast(12f)
        val usable = (widthPx - margin * 2f).coerceAtLeast(1f)
        val f = ((xPx - margin) / usable).coerceIn(0f, 1f)
        val bucket = (f * hapticTicks).roundToInt()
        if (bucket != lastBucket) {
            lastBucket = bucket
            performDetentBump(view)
        }
        val v = range.start + f * span
        localVal = v
        latestOnChange(v)
        if (finish) latestOnFinish?.invoke(v)
    }

    Column(modifier = modifier.fillMaxWidth()) {
        Row(
            modifier = Modifier.fillMaxWidth(),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.SpaceBetween,
        ) {
            Text(text = label, style = RosieType.RowTitle, color = c.inkPrimary)
            Text(text = valueText, style = RosieType.MonoCaption, color = c.inkSecondary)
        }

        Spacer(Modifier.height(6.dp))

        RosieCapsuleRail(
            fraction = frac,
            dragging = dragging,
            detentCount = 0,
            fillBrushColor = fillBrushColor,
            onTapX = { x, w -> emitX(x, w, finish = true) },
            onDragStartX = { x, w ->
                dragging = true
                emitX(x, w, finish = false)
            },
            onDragMoveX = { x, w -> emitX(x, w, finish = false) },
            onDragEndX = { x, w ->
                emitX(x, w, finish = true)
                dragging = false
            },
            onDragCancel = {
                dragging = false
            },
        )
    }
}
