package dev.rosie.android.ui.components

import android.os.SystemClock
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import dev.rosie.android.core.NormPoint
import dev.rosie.android.core.RemoteInputMath
import dev.rosie.android.core.RemotePointerMode
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.ScreenPreset
import dev.rosie.android.data.ScreenFrameSnap
import dev.rosie.android.data.ScreenStreamCompositor
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

private data class TapRippleEvent(
    val xNorm: Int,
    val yNorm: Int,
    val isRightClick: Boolean,
    val seq: Long,
)

private val QUICK_SHORTCUTS: List<Pair<String, String>> = listOf(
    "Esc" to "Escape",
    "Tab" to "Tab",
    "Enter" to "Return",
    "Bksp" to "BackSpace",
    "Ctrl+C" to "Ctrl+c",
    "Ctrl+V" to "Ctrl+v",
    "Ctrl+Z" to "Ctrl+z",
    "Alt+Tab" to "Alt+Tab",
    "Super" to "Super",
)

/**
 * High-refresh zero-border Live Desktop Screen Viewer with Direct Touch, Trackpad Mode,
 * Pinch-to-Zoom/Pan, Window Picker, Keyboard/Shortcut Bar, and Immersive Fullscreen mode.
 *
 * Frame updates flow directly from `ScreenStreamCompositor` into the leaf Canvas composable
 * so 24-30 FPS frames NEVER recompose the surrounding screen or controls.
 */
@Composable
fun LiveScreenWorkspace(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onRequestMicAndRun: (() -> Unit) -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val haptic = LocalHapticFeedback.current

    var pointerMode by remember { mutableStateOf(RemotePointerMode.DIRECT) }
    var isFullscreen by remember { mutableStateOf(false) }
    var showWindowPicker by remember { mutableStateOf(false) }
    var showKeyboardBar by remember { mutableStateOf(false) }
    var keyboardDraft by remember { mutableStateOf("") }

    var zoom by remember { mutableFloatStateOf(1f) }
    var panX by remember { mutableFloatStateOf(0f) }
    var panY by remember { mutableFloatStateOf(0f) }
    var virtualCursor by remember { mutableStateOf(NormPoint(5000, 5000)) }
    var tapRipple by remember { mutableStateOf<TapRippleEvent?>(null) }
    var rippleSeq by remember { mutableLongStateOf(0L) }

    val triggerRipple = { pt: NormPoint, rightClick: Boolean ->
        rippleSeq++
        tapRipple = TapRippleEvent(pt.x, pt.y, rightClick, rippleSeq)
    }

    Column(
        modifier = modifier
            .fillMaxSize()
            .padding(horizontal = RosieDimens.Gutter),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        // Primary Live Viewport Container (Pure Obsidian, zero borders)
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .weight(1f)
                .clip(RoundedCornerShape(RosieDimens.RadiusGroup))
                .background(Color(0xFF07080B)),
        ) {
            if (!state.connected) {
                LiveScreenEmptyPlaceholder(
                    title = "Desktop offline",
                    subtitle = "Pair or reconnect your Linux/Windows host in Settings to stream your screen.",
                    mascotState = MascotState.IDLE,
                    state = state,
                    active = isScreenActive,
                )
            } else {
                LiveScreenCanvas(
                    compositor = controller.hub.screenCompositor,
                    rttMs = state.rttMs,
                    pointerMode = pointerMode,
                    zoom = zoom,
                    panX = panX,
                    panY = panY,
                    virtualCursor = virtualCursor,
                    tapRipple = tapRipple,
                    interactive = true,
                    showOverlayChrome = true,
                    isFullscreen = false,
                    activeWinLabel = activeWindowLabel(state.screenWindows, state.activeScreenWinId),
                    onZoomPanChanged = { z, px, py ->
                        zoom = z
                        panX = px
                        panY = py
                    },
                    onResetZoom = {
                        zoom = 1f
                        panX = 0f
                        panY = 0f
                    },
                    onMove = { pt ->
                        virtualCursor = pt
                        controller.hub.sendRemoteMove(pt.x, pt.y)
                    },
                    onClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        triggerRipple(pt, false)
                        controller.hub.sendRemoteClick(pt.x, pt.y)
                    },
                    onDoubleClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        triggerRipple(pt, false)
                        controller.hub.sendRemoteDoubleClick(pt.x, pt.y)
                    },
                    onRightClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        triggerRipple(pt, true)
                        controller.hub.sendRemoteRightClick(pt.x, pt.y)
                    },
                    onDrag = { p1, p2 ->
                        virtualCursor = p2
                        controller.hub.sendRemoteDrag(p1.x, p1.y, p2.x, p2.y)
                    },
                    onScroll = { pt, dx, dy ->
                        controller.hub.sendRemoteScroll(pt.x, pt.y, dx, dy)
                    },
                    onRequestKeyframe = {
                        controller.hub.requestScreenKeyframe()
                        controller.showToast("Refreshed frame")
                    },
                    onOpenWindows = {
                        controller.hub.requestScreenWindows()
                        showWindowPicker = true
                    },
                    onToggleFullscreen = { isFullscreen = true },
                    modifier = Modifier.fillMaxSize(),
                )
            }
        }

        // Trackpad dedicated quick-click strip (only visible in Trackpad mode)
        AnimatedVisibility(
            visible = pointerMode == RemotePointerMode.TRACKPAD && state.connected,
            enter = fadeIn(tween(150)),
            exit = fadeOut(tween(120)),
        ) {
            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                TrackpadButton(
                    label = "Left Click",
                    modifier = Modifier.weight(1f),
                    onClick = {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        triggerRipple(virtualCursor, false)
                        controller.hub.sendRemoteClick(virtualCursor.x, virtualCursor.y, 1)
                    },
                )
                TrackpadButton(
                    label = "Right Click",
                    modifier = Modifier.weight(1f),
                    onClick = {
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        triggerRipple(virtualCursor, true)
                        controller.hub.sendRemoteRightClick(virtualCursor.x, virtualCursor.y)
                    },
                )
                TrackpadButton(
                    label = "↑",
                    modifier = Modifier.width(46.dp),
                    onClick = { controller.hub.sendRemoteScroll(virtualCursor.x, virtualCursor.y, 0, -3) },
                )
                TrackpadButton(
                    label = "↓",
                    modifier = Modifier.width(46.dp),
                    onClick = { controller.hub.sendRemoteScroll(virtualCursor.x, virtualCursor.y, 0, 3) },
                )
            }
        }

        // Expandable Remote UTF-8 Keyboard Input Capsule
        AnimatedVisibility(
            visible = showKeyboardBar && state.connected,
            enter = fadeIn(tween(160)),
            exit = fadeOut(tween(120)),
        ) {
            RemoteKeyboardBar(
                value = keyboardDraft,
                onValueChange = { keyboardDraft = it },
                onSend = {
                    val txt = keyboardDraft
                    if (txt.isNotEmpty()) {
                        controller.hub.sendRemoteTypeText(txt)
                        keyboardDraft = ""
                    }
                },
                onSendEnter = {
                    if (keyboardDraft.isNotEmpty()) {
                        controller.hub.sendRemoteTypeText(keyboardDraft)
                        keyboardDraft = ""
                    }
                    controller.hub.sendRemoteKeyCombo("Return")
                },
            )
        }

        // Compact Control Strip: Mode + Quality Preset + Keyboard + Windows + Voice Steer
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState()),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            RosieChip(
                text = if (pointerMode == RemotePointerMode.DIRECT) "Direct Touch" else "Trackpad",
                icon = if (pointerMode == RemotePointerMode.DIRECT) RosieIconId.CURSOR else RosieIconId.TRACKPAD,
                selected = pointerMode == RemotePointerMode.TRACKPAD,
                onClick = {
                    pointerMode = if (pointerMode == RemotePointerMode.DIRECT) {
                        RemotePointerMode.TRACKPAD
                    } else {
                        RemotePointerMode.DIRECT
                    }
                },
            )
            RosieChip(
                text = "Type",
                icon = RosieIconId.KEYBOARD,
                selected = showKeyboardBar,
                onClick = { showKeyboardBar = !showKeyboardBar },
            )
            RosieChip(
                text = activeWindowLabel(state.screenWindows, state.activeScreenWinId),
                icon = RosieIconId.LAYERS,
                selected = state.activeScreenWinId != 0L,
                onClick = {
                    controller.hub.requestScreenWindows()
                    showWindowPicker = true
                },
            )
            ScreenPreset.entries.forEach { preset ->
                RosieChip(
                    text = preset.label,
                    selected = state.screenPreset == preset,
                    onClick = { controller.hub.updateScreenPreset(preset) },
                )
            }
            RosieChip(
                text = "Dictate",
                icon = RosieIconId.MIC,
                selected = false,
                onClick = {
                    onRequestMicAndRun {
                        controller.hub.startRemoteDictate()
                        controller.refresh()
                    }
                },
            )
        }

        // Tactile Shortcut Keys Strip (Esc, Tab, Enter, Ctrl+C/V/Z, Alt+Tab, Super)
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(bottom = 10.dp),
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            QUICK_SHORTCUTS.forEach { (label, combo) ->
                Surface(
                    onClick = {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        controller.hub.sendRemoteKeyCombo(combo)
                    },
                    enabled = state.connected,
                    shape = RoundedCornerShape(10.dp),
                    color = c.container,
                ) {
                    Text(
                        text = label,
                        style = RosieType.MonoCaption,
                        color = if (state.connected) c.inkPrimary else c.inkMuted,
                        modifier = Modifier.padding(horizontal = 11.dp, vertical = 7.dp),
                    )
                }
            }
        }
    }

    // Immersive Edge-to-Edge Fullscreen Remote Desktop Dialog
    if (isFullscreen) {
        var fsShowTools by remember { mutableStateOf(false) }
        Dialog(
            onDismissRequest = { isFullscreen = false },
            properties = DialogProperties(
                usePlatformDefaultWidth = false,
                decorFitsSystemWindows = false,
            ),
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Color.Black)
                    .imePadding(),
            ) {
                LiveScreenCanvas(
                    compositor = controller.hub.screenCompositor,
                    rttMs = state.rttMs,
                    pointerMode = pointerMode,
                    zoom = zoom,
                    panX = panX,
                    panY = panY,
                    virtualCursor = virtualCursor,
                    tapRipple = tapRipple,
                    interactive = true,
                    showOverlayChrome = true,
                    isFullscreen = true,
                    activeWinLabel = activeWindowLabel(state.screenWindows, state.activeScreenWinId),
                    onZoomPanChanged = { z, px, py ->
                        zoom = z
                        panX = px
                        panY = py
                    },
                    onResetZoom = {
                        zoom = 1f
                        panX = 0f
                        panY = 0f
                    },
                    onMove = { pt ->
                        virtualCursor = pt
                        controller.hub.sendRemoteMove(pt.x, pt.y)
                    },
                    onClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        triggerRipple(pt, false)
                        controller.hub.sendRemoteClick(pt.x, pt.y)
                    },
                    onDoubleClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        triggerRipple(pt, false)
                        controller.hub.sendRemoteDoubleClick(pt.x, pt.y)
                    },
                    onRightClick = { pt ->
                        virtualCursor = pt
                        haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                        triggerRipple(pt, true)
                        controller.hub.sendRemoteRightClick(pt.x, pt.y)
                    },
                    onDrag = { p1, p2 ->
                        virtualCursor = p2
                        controller.hub.sendRemoteDrag(p1.x, p1.y, p2.x, p2.y)
                    },
                    onScroll = { pt, dx, dy ->
                        controller.hub.sendRemoteScroll(pt.x, pt.y, dx, dy)
                    },
                    onRequestKeyframe = { controller.hub.requestScreenKeyframe() },
                    onOpenWindows = {
                        controller.hub.requestScreenWindows()
                        showWindowPicker = true
                    },
                    onToggleFullscreen = { isFullscreen = false },
                    modifier = Modifier.fillMaxSize(),
                )

                // Collapsible Bottom Floating Toolbar in Fullscreen
                Column(
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .navigationBarsPadding()
                        .padding(horizontal = 16.dp, vertical = 12.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    AnimatedVisibility(visible = fsShowTools) {
                        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                            RemoteKeyboardBar(
                                value = keyboardDraft,
                                onValueChange = { keyboardDraft = it },
                                onSend = {
                                    if (keyboardDraft.isNotEmpty()) {
                                        controller.hub.sendRemoteTypeText(keyboardDraft)
                                        keyboardDraft = ""
                                    }
                                },
                                onSendEnter = {
                                    if (keyboardDraft.isNotEmpty()) {
                                        controller.hub.sendRemoteTypeText(keyboardDraft)
                                        keyboardDraft = ""
                                    }
                                    controller.hub.sendRemoteKeyCombo("Return")
                                },
                            )
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .horizontalScroll(rememberScrollState()),
                                horizontalArrangement = Arrangement.spacedBy(6.dp),
                            ) {
                                QUICK_SHORTCUTS.forEach { (label, combo) ->
                                    Surface(
                                        onClick = { controller.hub.sendRemoteKeyCombo(combo) },
                                        shape = RoundedCornerShape(10.dp),
                                        color = Color(0xCC181A22),
                                    ) {
                                        Text(
                                            text = label,
                                            style = RosieType.MonoCaption,
                                            color = c.inkPrimary,
                                            modifier = Modifier.padding(horizontal = 11.dp, vertical = 7.dp),
                                        )
                                    }
                                }
                            }
                        }
                    }

                    Surface(
                        shape = CircleShape,
                        color = Color(0xCC14151C),
                    ) {
                        Row(
                            modifier = Modifier.padding(horizontal = 8.dp, vertical = 6.dp),
                            horizontalArrangement = Arrangement.spacedBy(6.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            RosieIconCircleButton(
                                icon = if (pointerMode == RemotePointerMode.DIRECT) RosieIconId.CURSOR else RosieIconId.TRACKPAD,
                                contentDescription = "Toggle pointer mode",
                                containerColor = if (pointerMode == RemotePointerMode.TRACKPAD) c.accentSoft else Color.Transparent,
                                tint = if (pointerMode == RemotePointerMode.TRACKPAD) c.accent else c.inkPrimary,
                                size = 36.dp,
                                iconSize = 18.dp,
                                onClick = {
                                    pointerMode = if (pointerMode == RemotePointerMode.DIRECT) {
                                        RemotePointerMode.TRACKPAD
                                    } else {
                                        RemotePointerMode.DIRECT
                                    }
                                },
                            )
                            RosieIconCircleButton(
                                icon = RosieIconId.KEYBOARD,
                                contentDescription = "Toggle keyboard & shortcuts",
                                containerColor = if (fsShowTools) c.accentSoft else Color.Transparent,
                                tint = if (fsShowTools) c.accent else c.inkPrimary,
                                size = 36.dp,
                                iconSize = 18.dp,
                                onClick = { fsShowTools = !fsShowTools },
                            )
                            RosieIconCircleButton(
                                icon = RosieIconId.LAYERS,
                                contentDescription = "Windows",
                                containerColor = Color.Transparent,
                                size = 36.dp,
                                iconSize = 18.dp,
                                onClick = {
                                    controller.hub.requestScreenWindows()
                                    showWindowPicker = true
                                },
                            )
                            RosieIconCircleButton(
                                icon = RosieIconId.EXIT_FULLSCREEN,
                                contentDescription = "Exit fullscreen",
                                containerColor = Color.Transparent,
                                size = 36.dp,
                                iconSize = 18.dp,
                                onClick = { isFullscreen = false },
                            )
                        }
                    }
                }
            }
        }
    }

    // Window Picker Modal (Pure Obsidian RosieModalDialog)
    if (showWindowPicker) {
        WindowPickerDialog(
            windows = state.screenWindows,
            activeWinId = state.activeScreenWinId,
            onDismiss = { showWindowPicker = false },
            onRefresh = { controller.hub.requestScreenWindows() },
            onSelectStream = { winId, title ->
                controller.hub.selectScreenWindow(winId)
                if (winId != 0L) controller.hub.focusDesktopWindow(winId, title)
                showWindowPicker = false
            },
            onFocusOnly = { winId, title ->
                controller.hub.focusDesktopWindow(winId, title)
                controller.showToast("Focused ${title.take(28)}")
            },
        )
    }
}

/**
 * Compact 16:9 Live PiP monitor card embedded inside the Agent tab so you can watch Rosie
 * operate your desktop in real time without leaving the task feed.
 */
@Composable
fun LiveScreenMiniPip(
    compositor: ScreenStreamCompositor,
    rttMs: Double,
    onExpand: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    Box(
        modifier = modifier
            .fillMaxWidth()
            .aspectRatio(16f / 9f)
            .clip(RoundedCornerShape(18.dp))
            .background(Color(0xFF07080B))
            .clickable(onClick = onExpand),
    ) {
        LiveScreenCanvas(
            compositor = compositor,
            rttMs = rttMs,
            pointerMode = RemotePointerMode.DIRECT,
            zoom = 1f,
            panX = 0f,
            panY = 0f,
            virtualCursor = NormPoint(5000, 5000),
            tapRipple = null,
            interactive = false,
            showOverlayChrome = false,
            isFullscreen = false,
            activeWinLabel = "",
            onZoomPanChanged = { _, _, _ -> },
            onResetZoom = {},
            onMove = {},
            onClick = {},
            onDoubleClick = {},
            onRightClick = {},
            onDrag = { _, _ -> },
            onScroll = { _, _, _ -> },
            onRequestKeyframe = {},
            onOpenWindows = {},
            onToggleFullscreen = onExpand,
            modifier = Modifier.fillMaxSize(),
        )
        Surface(
            shape = CircleShape,
            color = Color(0xBD12131A),
            modifier = Modifier
                .align(Alignment.BottomEnd)
                .padding(10.dp),
        ) {
            Row(
                modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.spacedBy(5.dp),
            ) {
                RosieIcon(id = RosieIconId.FULLSCREEN, tint = c.inkPrimary, size = 13.dp)
                Text(text = "Control", style = RosieType.Caption, color = c.inkPrimary)
            }
        }
    }
}

/**
 * Isolated leaf Canvas composable that subscribes directly to `ScreenStreamCompositor`.
 * Zero parent recompositions on every frame!
 */
@Composable
private fun LiveScreenCanvas(
    compositor: ScreenStreamCompositor,
    rttMs: Double,
    pointerMode: RemotePointerMode,
    zoom: Float,
    panX: Float,
    panY: Float,
    virtualCursor: NormPoint,
    tapRipple: TapRippleEvent?,
    interactive: Boolean,
    showOverlayChrome: Boolean,
    isFullscreen: Boolean,
    activeWinLabel: String,
    onZoomPanChanged: (Float, Float, Float) -> Unit,
    onResetZoom: () -> Unit,
    onMove: (NormPoint) -> Unit,
    onClick: (NormPoint) -> Unit,
    onDoubleClick: (NormPoint) -> Unit,
    onRightClick: (NormPoint) -> Unit,
    onDrag: (NormPoint, NormPoint) -> Unit,
    onScroll: (NormPoint, Int, Int) -> Unit,
    onRequestKeyframe: () -> Unit,
    onOpenWindows: () -> Unit,
    onToggleFullscreen: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val reduceMotion = LocalRosieReduceMotion.current

    var snap by remember { mutableStateOf(compositor.current()) }
    var viewW by remember { mutableIntStateOf(0) }
    var viewH by remember { mutableIntStateOf(0) }

    DisposableEffect(compositor) {
        val listener: (ScreenFrameSnap?) -> Unit = { next -> snap = next }
        compositor.addListener(listener)
        onDispose { compositor.removeListener(listener) }
    }

    // Smooth tap-ripple animation (0f -> 1f)
    val rippleProgress = remember { Animatable(1f) }
    LaunchedEffect(tapRipple?.seq) {
        if (tapRipple != null) {
            rippleProgress.snapTo(0f)
            rippleProgress.animateTo(1f, tween(if (reduceMotion) 120 else 320))
        }
    }

    val latestState = remember {
        object {
            var snap: ScreenFrameSnap? = null
            var mode: RemotePointerMode = RemotePointerMode.DIRECT
            var zoom: Float = 1f
            var panX: Float = 0f
            var panY: Float = 0f
            var cursor: NormPoint = NormPoint(5000, 5000)
            var lastTapMs: Long = 0L
            var lastTapPt: NormPoint? = null
            var lastMoveSentMs: Long = 0L
        }
    }
    latestState.snap = snap
    latestState.mode = pointerMode
    latestState.zoom = zoom
    latestState.panX = panX
    latestState.panY = panY
    latestState.cursor = virtualCursor

    val gestureModifier = if (!interactive) {
        Modifier
    } else {
        Modifier.pointerInput(Unit) {
            awaitEachGesture {
                val firstDown = awaitFirstDown(requireUnconsumed = false)
                val s0 = latestState.snap ?: return@awaitEachGesture
                val vw = size.width.toFloat()
                val vh = size.height.toFloat()
                if (vw <= 1f || vh <= 1f) return@awaitEachGesture

                val downPos = firstDown.position
                val downTimeMs = SystemClock.uptimeMillis()
                var movedDist = 0f
                var multiTouch = false
                var longPressFired = false
                var dragStartNorm: NormPoint? = RemoteInputMath.viewToNorm(
                    downPos.x, downPos.y, vw, vh, s0.streamW, s0.streamH,
                    latestState.zoom, latestState.panX, latestState.panY,
                )
                var prevPos = downPos
                var scrollAccumX = 0f
                var scrollAccumY = 0f

                while (true) {
                    val event = awaitPointerEvent(PointerEventPass.Main)
                    val pressed = event.changes.filter { it.pressed }
                    if (pressed.isEmpty()) {
                        // Finger lifted -> resolve tap / double-tap / drag-end
                        if (!multiTouch && !longPressFired) {
                            val now = SystemClock.uptimeMillis()
                            if (movedDist < 18f) {
                                val targetPt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                    latestState.cursor
                                } else {
                                    dragStartNorm
                                }
                                if (targetPt != null) {
                                    val isDouble = (now - latestState.lastTapMs) < 310L &&
                                        latestState.lastTapPt != null &&
                                        abs(targetPt.x - latestState.lastTapPt!!.x) < 420 &&
                                        abs(targetPt.y - latestState.lastTapPt!!.y) < 420
                                    if (isDouble) {
                                        latestState.lastTapMs = 0L
                                        latestState.lastTapPt = null
                                        onDoubleClick(targetPt)
                                    } else {
                                        latestState.lastTapMs = now
                                        latestState.lastTapPt = targetPt
                                        onClick(targetPt)
                                    }
                                }
                            } else if (latestState.mode == RemotePointerMode.DIRECT && latestState.zoom <= 1.06f) {
                                val endNorm = RemoteInputMath.viewToNorm(
                                    prevPos.x, prevPos.y, vw, vh, s0.streamW, s0.streamH,
                                    latestState.zoom, latestState.panX, latestState.panY,
                                    clampToEdges = true,
                                )
                                if (dragStartNorm != null && endNorm != null) {
                                    onDrag(dragStartNorm, endNorm)
                                }
                            }
                        }
                        break
                    }

                    if (pressed.size >= 2) {
                        multiTouch = true
                        val zFactor = event.calculateZoom()
                        val pan = event.calculatePan()
                        val pinching = abs(zFactor - 1f) > 0.015f
                        if (pinching || latestState.zoom > 1.05f) {
                            val nextZoom = (latestState.zoom * zFactor).coerceIn(1f, 3.5f)
                            val (cpx, cpy) = RemoteInputMath.clampPan(
                                latestState.panX + pan.x,
                                latestState.panY + pan.y,
                                vw, vh, s0.streamW, s0.streamH, nextZoom,
                            )
                            onZoomPanChanged(nextZoom, cpx, cpy)
                        } else {
                            // 2-finger parallel drag -> smooth remote mouse wheel scroll
                            scrollAccumX += pan.x
                            scrollAccumY += pan.y
                            val stepPx = 28f
                            val sx = (scrollAccumX / stepPx).toInt()
                            val sy = (scrollAccumY / stepPx).toInt()
                            if (sx != 0 || sy != 0) {
                                scrollAccumX -= sx * stepPx
                                scrollAccumY -= sy * stepPx
                                val pt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                    latestState.cursor
                                } else {
                                    dragStartNorm ?: NormPoint(5000, 5000)
                                }
                                // Natural touch scroll direction
                                onScroll(pt, -sx, -sy)
                            }
                        }
                        event.changes.forEach { it.consume() }
                    } else if (!multiTouch) {
                        val cur = pressed.first().position
                        val dx = cur.x - prevPos.x
                        val dy = cur.y - prevPos.y
                        movedDist += hypot(dx.toDouble(), dy.toDouble()).toFloat()
                        prevPos = cur

                        // Long press -> Right Click (when stationary for >= 420ms)
                        val heldMs = SystemClock.uptimeMillis() - downTimeMs
                        if (!longPressFired && movedDist < 16f && heldMs >= 420L) {
                            longPressFired = true
                            val pt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                latestState.cursor
                            } else {
                                dragStartNorm
                            }
                            if (pt != null) onRightClick(pt)
                        }

                        if (movedDist >= 8f && !longPressFired) {
                            if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                val nextCur = RemoteInputMath.trackpadStep(
                                    latestState.cursor.x, latestState.cursor.y, dx, dy, vw, vh,
                                )
                                latestState.cursor = nextCur
                                val now = SystemClock.uptimeMillis()
                                if (now - latestState.lastMoveSentMs >= 16L) {
                                    latestState.lastMoveSentMs = now
                                    onMove(nextCur)
                                }
                            } else if (latestState.zoom > 1.06f) {
                                // Direct touch when zoomed in -> smoothly pan the magnified view
                                val (cpx, cpy) = RemoteInputMath.clampPan(
                                    latestState.panX + dx,
                                    latestState.panY + dy,
                                    vw, vh, s0.streamW, s0.streamH, latestState.zoom,
                                )
                                onZoomPanChanged(latestState.zoom, cpx, cpy)
                            }
                            pressed.first().consume()
                        }
                    }
                }
            }
        }
    }

    Box(
        modifier = modifier
            .onSizeChanged { sz ->
                viewW = sz.width
                viewH = sz.height
            }
            .then(gestureModifier),
    ) {
        val currentSnap = snap
        if (currentSnap == null) {
            Box(
                modifier = Modifier.fillMaxSize(),
                contentAlignment = Alignment.Center,
            ) {
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    Text(
                        text = "Connecting live desktop…",
                        style = RosieType.RowTitle,
                        color = c.inkPrimary,
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = "Waiting for first keyframe over PQ-E2EE",
                        style = RosieType.Caption,
                        color = c.inkMuted,
                    )
                }
            }
        } else {
            Canvas(modifier = Modifier.fillMaxSize()) {
                val rect = RemoteInputMath.fittedRect(
                    size.width, size.height, currentSnap.streamW, currentSnap.streamH, zoom, panX, panY,
                ) ?: return@Canvas

                drawImage(
                    image = currentSnap.bitmap.asImageBitmap(),
                    dstOffset = IntOffset(rect.left.roundToInt(), rect.top.roundToInt()),
                    dstSize = IntSize(rect.width.roundToInt().coerceAtLeast(1), rect.height.roundToInt().coerceAtLeast(1)),
                    filterQuality = FilterQuality.Medium,
                )

                // Draw crisp desktop cursor overlay
                val drawXNorm = if (pointerMode == RemotePointerMode.TRACKPAD) {
                    virtualCursor.x
                } else if (currentSnap.hasCursor) {
                    currentSnap.cursorXNorm
                } else -1
                val drawYNorm = if (pointerMode == RemotePointerMode.TRACKPAD) {
                    virtualCursor.y
                } else if (currentSnap.hasCursor) {
                    currentSnap.cursorYNorm
                } else -1

                if (drawXNorm in 0..10000 && drawYNorm in 0..10000) {
                    val pos = RemoteInputMath.normToView(
                        drawXNorm, drawYNorm, size.width, size.height,
                        currentSnap.streamW, currentSnap.streamH, zoom, panX, panY,
                    )
                    if (pos != null) {
                        val pt = Offset(pos.first, pos.second)
                        val r = if (pointerMode == RemotePointerMode.TRACKPAD) 7.dp.toPx() else 5.dp.toPx()
                        drawCircle(color = Color.Black.copy(alpha = 0.65f), radius = r + 2.dp.toPx(), center = pt)
                        drawCircle(color = c.accent, radius = r, center = pt)
                        drawCircle(color = Color.White, radius = r * 0.42f, center = pt)
                    }
                }

                // Draw animated tap ripple at exact clicked desktop coordinate
                val rp = tapRipple
                val prog = rippleProgress.value
                if (rp != null && prog < 0.99f) {
                    val pos = RemoteInputMath.normToView(
                        rp.xNorm, rp.yNorm, size.width, size.height,
                        currentSnap.streamW, currentSnap.streamH, zoom, panX, panY,
                    )
                    if (pos != null) {
                        val col = if (rp.isRightClick) c.amber else c.accent
                        val rad = (8f + prog * 22f).dp.toPx()
                        drawCircle(
                            color = col.copy(alpha = (1f - prog) * 0.42f),
                            radius = rad,
                            center = Offset(pos.first, pos.second),
                        )
                    }
                }
            }
        }

        if (showOverlayChrome) {
            val topPadMod = if (isFullscreen) Modifier.statusBarsPadding() else Modifier

            // Top-left compact telemetry HUD pill (tap to force keyframe)
            Surface(
                onClick = onRequestKeyframe,
                shape = CircleShape,
                color = Color(0xBD101118),
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .then(topPadMod)
                    .padding(10.dp),
            ) {
                Row(
                    modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Box(
                        modifier = Modifier
                            .size(7.dp)
                            .clip(CircleShape)
                            .background(if (currentSnap != null) c.sage else c.amber),
                    )
                    val hudText = if (currentSnap != null) {
                        val fps = currentSnap.fps.roundToInt().coerceAtLeast(0)
                        val kbps = currentSnap.kbPerSec.roundToInt().coerceAtLeast(0)
                        val tag = if (currentSnap.lastWasDelta) "Δ" else "KF"
                        "$fps fps · ${rttMs.toInt()} ms · ${kbps} KB/s · $tag"
                    } else {
                        "LIVE · ${rttMs.toInt()} ms"
                    }
                    Text(
                        text = hudText,
                        style = RosieType.MonoCaption,
                        color = c.inkPrimary.copy(alpha = 0.92f),
                        maxLines = 1,
                    )
                }
            }

            // Top-right quick viewport controls (Zoom reset, Windows, Fullscreen)
            Row(
                modifier = Modifier
                    .align(Alignment.TopEnd)
                    .then(topPadMod)
                    .padding(10.dp),
                horizontalArrangement = Arrangement.spacedBy(6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (zoom > 1.05f) {
                    Surface(
                        onClick = onResetZoom,
                        shape = CircleShape,
                        color = Color(0xBD101118),
                    ) {
                        Text(
                            text = "${"%.1f".format(zoom)}×",
                            style = RosieType.MonoCaption,
                            color = c.accent,
                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                        )
                    }
                }
                if (activeWinLabel.isNotBlank() && activeWinLabel != "Desktop" && !isFullscreen) {
                    Surface(
                        onClick = onOpenWindows,
                        shape = CircleShape,
                        color = Color(0xBD101118),
                    ) {
                        Text(
                            text = activeWinLabel.take(18),
                            style = RosieType.Caption,
                            color = c.inkPrimary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                        )
                    }
                }
                RosieIconCircleButton(
                    icon = if (isFullscreen) RosieIconId.EXIT_FULLSCREEN else RosieIconId.FULLSCREEN,
                    contentDescription = if (isFullscreen) "Exit fullscreen" else "Fullscreen",
                    containerColor = Color(0xBD101118),
                    size = 34.dp,
                    iconSize = 16.dp,
                    onClick = onToggleFullscreen,
                )
            }
        }
    }
}

@Composable
private fun LiveScreenEmptyPlaceholder(
    title: String,
    subtitle: String,
    mascotState: MascotState,
    state: RosieUiState,
    active: Boolean,
) {
    val c = LocalRosieColors.current
    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
        verticalArrangement = Arrangement.Center,
    ) {
        RosieMascotHost(
            state = mascotState,
            paletteName = state.cfg.palette,
            personality = state.cfg.mascotPersonality,
            colorMode = state.cfg.mascotColorMode,
            privacyHalo = state.privacyHalo,
            drawHalo = false,
            radiusFraction = 0.42f,
            active = active,
            modifier = Modifier.size(72.dp),
        )
        Spacer(Modifier.height(12.dp))
        Text(text = title, style = RosieType.RowTitleMedium, color = c.inkPrimary)
        Spacer(Modifier.height(4.dp))
        Text(
            text = subtitle,
            style = RosieType.Subtitle,
            color = c.inkSecondary,
            textAlign = androidx.compose.ui.text.style.TextAlign.Center,
        )
    }
}

@Composable
private fun TrackpadButton(
    label: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    Surface(
        onClick = onClick,
        shape = RoundedCornerShape(14.dp),
        color = c.container,
        modifier = modifier.height(40.dp),
    ) {
        Box(contentAlignment = Alignment.Center) {
            Text(text = label, style = RosieType.Caption, color = c.inkPrimary)
        }
    }
}

@Composable
private fun RemoteKeyboardBar(
    value: String,
    onValueChange: (String) -> Unit,
    onSend: () -> Unit,
    onSendEnter: () -> Unit,
) {
    val c = LocalRosieColors.current
    Surface(
        shape = RoundedCornerShape(RosieDimens.RadiusComposer),
        color = c.composer,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Row(
            modifier = Modifier.padding(start = 16.dp, end = 6.dp, top = 6.dp, bottom = 6.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            Box(modifier = Modifier.weight(1f)) {
                if (value.isEmpty()) {
                    Text(
                        text = "Type directly to focused desktop window…",
                        style = RosieType.Subtitle,
                        color = c.inkMuted,
                    )
                }
                BasicTextField(
                    value = value,
                    onValueChange = onValueChange,
                    singleLine = true,
                    textStyle = RosieType.Prose.copy(color = c.inkPrimary),
                    cursorBrush = SolidColor(c.accent),
                    keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                    keyboardActions = KeyboardActions(onSend = { onSendEnter() }),
                    modifier = Modifier.fillMaxWidth(),
                )
            }
            Surface(
                onClick = onSend,
                enabled = value.isNotEmpty(),
                shape = CircleShape,
                color = if (value.isNotEmpty()) c.elevated else Color.Transparent,
                modifier = Modifier.height(34.dp),
            ) {
                Box(
                    contentAlignment = Alignment.Center,
                    modifier = Modifier.padding(horizontal = 12.dp),
                ) {
                    Text(
                        text = "Type",
                        style = RosieType.Caption,
                        color = if (value.isNotEmpty()) c.inkPrimary else c.inkMuted,
                    )
                }
            }
            Surface(
                onClick = onSendEnter,
                shape = CircleShape,
                color = c.accent,
                modifier = Modifier.size(34.dp),
            ) {
                Box(contentAlignment = Alignment.Center) {
                    RosieIcon(id = RosieIconId.ARROW_UP, tint = c.inkOnAccent, size = 16.dp)
                }
            }
        }
    }
}

@Composable
private fun WindowPickerDialog(
    windows: List<VwpProtocol.ScreenWindowItem>,
    activeWinId: Long,
    onDismiss: () -> Unit,
    onRefresh: () -> Unit,
    onSelectStream: (Long, String) -> Unit,
    onFocusOnly: (Long, String) -> Unit,
) {
    val c = LocalRosieColors.current
    RosieModalDialog(
        title = "Desktop & Windows",
        subtitle = "Select full desktop or stream a single window",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Refresh", icon = RosieIconId.REFRESH, onClick = onRefresh)
            RosiePrimaryButton(text = "Done", onClick = onDismiss)
        },
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            WindowPickerRow(
                title = "Full Desktop",
                subtitle = "Stream entire monitor",
                selected = activeWinId == 0L,
                focused = false,
                onClick = { onSelectStream(0L, "") },
                onFocus = null,
            )
            if (windows.isEmpty()) {
                Text(
                    text = "No individual windows reported by compositor.",
                    style = RosieType.Caption,
                    color = c.inkMuted,
                    modifier = Modifier.padding(horizontal = 6.dp, vertical = 6.dp),
                )
            } else {
                windows.forEach { w ->
                    val label = w.title.ifBlank { w.appId.ifBlank { "Window ${w.winId}" } }
                    val meta = buildList {
                        if (w.appId.isNotBlank()) add(w.appId)
                        if (w.w > 0 && w.h > 0) add("${w.w}×${w.h}")
                    }.joinToString(" · ")
                    WindowPickerRow(
                        title = label,
                        subtitle = meta,
                        selected = activeWinId == w.winId,
                        focused = w.focused,
                        onClick = { onSelectStream(w.winId, label) },
                        onFocus = { onFocusOnly(w.winId, label) },
                    )
                }
            }
        }
    }
}

@Composable
private fun WindowPickerRow(
    title: String,
    subtitle: String,
    selected: Boolean,
    focused: Boolean,
    onClick: () -> Unit,
    onFocus: (() -> Unit)?,
) {
    val c = LocalRosieColors.current
    Surface(
        onClick = onClick,
        shape = RoundedCornerShape(14.dp),
        color = if (selected) c.accentSoft else c.composer,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 14.dp, vertical = 11.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(10.dp),
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Row(
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(6.dp),
                ) {
                    Text(
                        text = title,
                        style = if (selected) RosieType.RowTitleMedium else RosieType.RowTitle,
                        color = if (selected) c.inkPrimary else c.inkPrimary.copy(alpha = 0.92f),
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.weight(1f, fill = false),
                    )
                    if (focused) {
                        RosieBadge(text = "Active", tint = c.sage, background = c.sage.copy(alpha = 0.14f))
                    }
                }
                if (subtitle.isNotBlank()) {
                    Text(
                        text = subtitle,
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
            }
            if (onFocus != null) {
                Surface(
                    onClick = onFocus,
                    shape = CircleShape,
                    color = c.elevated,
                ) {
                    Text(
                        text = "Focus",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 5.dp),
                    )
                }
            }
        }
    }
}

private fun activeWindowLabel(windows: List<VwpProtocol.ScreenWindowItem>, activeWinId: Long): String {
    if (activeWinId == 0L) return "Desktop"
    val match = windows.firstOrNull { it.winId == activeWinId } ?: return "Window"
    return match.appId.ifBlank { match.title }.ifBlank { "Window" }
}
