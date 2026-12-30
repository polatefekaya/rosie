package dev.rosie.android.ui.components

import android.graphics.SurfaceTexture
import android.os.SystemClock
import android.view.Surface
import android.view.TextureView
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
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import dev.rosie.android.core.NormPoint
import dev.rosie.android.core.RemoteInputMath
import dev.rosie.android.core.RemotePointerMode
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.ScreenCodecChoice
import dev.rosie.android.core.ScreenPreset
import dev.rosie.android.data.HardwareVideoDecoder
import dev.rosie.android.data.HwVideoTelemetry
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
import kotlinx.coroutines.delay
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
 * High-refresh zero-border Live Desktop Screen Viewer with:
 *  - Zero-copy hardware `MediaCodec` (`AV1` / `H.265` / `H.264`) rendered onto a GPU `TextureView`
 *    + automatic `JPEG-Delta` Canvas fallback.
 *  - Authenticated AEAD-UDP fast lane (60 Hz live pointer dragging & sub-frame latency).
 *  - Direct Touch with live real-time dragging (`POINTER_DOWN` -> `MOVE` -> `POINTER_UP`),
 *    Trackpad Mode (single clean cursor, zero double-cursor overlap), Pinch-to-Zoom/Pan,
 *    Live Desktop Audio toggle, Bidirectional Clipboard Sync, Window Picker, Shortcut Strip,
 *    and Auto-Hiding Immersive Fullscreen mode.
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
    val reduceMotion = LocalRosieReduceMotion.current

    var pointerMode by remember { mutableStateOf(RemotePointerMode.DIRECT) }
    var isFullscreen by remember { mutableStateOf(false) }
    var showWindowPicker by remember { mutableStateOf(false) }
    var showCodecPicker by remember { mutableStateOf(false) }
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

    val togglePointerMode = {
        if (pointerMode == RemotePointerMode.DIRECT) {
            // Seed Trackpad virtual cursor from latest real desktop cursor so it never jumps
            val hw = controller.hub.hwVideoDecoder.current()
            val jp = controller.hub.screenCompositor.current()
            val sx = hw?.takeIf { it.hasCursor }?.cursorXNorm ?: jp?.takeIf { it.hasCursor }?.cursorXNorm
            val sy = hw?.takeIf { it.hasCursor }?.cursorYNorm ?: jp?.takeIf { it.hasCursor }?.cursorYNorm
            if (sx != null && sy != null && sx in 0..10000 && sy in 0..10000) {
                virtualCursor = NormPoint(sx, sy)
            }
            pointerMode = RemotePointerMode.TRACKPAD
        } else {
            pointerMode = RemotePointerMode.DIRECT
        }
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
                    hwDecoder = controller.hub.hwVideoDecoder,
                    negotiatedCodec = state.negotiatedScreenCodec,
                    isUdpActive = state.isUdpMediaActive,
                    attachHwSurface = !isFullscreen,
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
                    onPointerDown = { pt, btn ->
                        virtualCursor = pt
                        controller.hub.sendRemotePointerDown(pt.x, pt.y, btn)
                    },
                    onPointerUp = { pt, btn ->
                        virtualCursor = pt
                        controller.hub.sendRemotePointerUp(pt.x, pt.y, btn)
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
            enter = fadeIn(tween(if (reduceMotion) 60 else 150)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 120)),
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
            enter = fadeIn(tween(if (reduceMotion) 60 else 160)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 120)),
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

        // Compact Control Strip: Mode + Codec + Audio + Clipboard + Keyboard + Windows + Presets + Dictate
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
                onClick = togglePointerMode,
            )
            RosieChip(
                text = if (state.screenCodecChoice == ScreenCodecChoice.AUTO) {
                    "Auto (${VwpProtocol.screenCodecName(state.negotiatedScreenCodec)})"
                } else {
                    state.screenCodecChoice.label
                },
                selected = state.negotiatedScreenCodec != VwpProtocol.SCODEC_JPEG,
                onClick = { showCodecPicker = true },
            )
            if (state.supportsDesktopAudio) {
                RosieChip(
                    text = if (state.desktopAudioEnabled) "Audio On" else "Audio",
                    icon = if (state.desktopAudioEnabled) RosieIconId.VOLUME_ON else RosieIconId.VOLUME_OFF,
                    selected = state.desktopAudioEnabled,
                    onClick = { controller.hub.toggleDesktopAudio() },
                )
            }
            if (state.supportsClipboard) {
                RosieChip(
                    text = "Copy PC",
                    icon = RosieIconId.COPY,
                    selected = false,
                    onClick = { controller.hub.requestDesktopClipboard() },
                )
                RosieChip(
                    text = "Paste PC",
                    icon = RosieIconId.SHARE,
                    selected = false,
                    onClick = { controller.hub.sendClipboardToDesktop() },
                )
            }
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

        // Tactile Shortcut Keys Strip with clean bottom clearance above gesture bar
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(bottom = 14.dp),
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

    // Immersive Edge-to-Edge Fullscreen Remote Desktop Dialog (Auto-Hiding HUD!)
    if (isFullscreen) {
        var fsShowTools by remember { mutableStateOf(false) }
        var hudVisible by remember { mutableStateOf(true) }
        var chromeTouchSeq by remember { mutableLongStateOf(0L) }

        LaunchedEffect(isFullscreen, hudVisible, fsShowTools, chromeTouchSeq) {
            if (hudVisible && !fsShowTools) {
                delay(3200L)
                hudVisible = false
            }
        }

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
                    hwDecoder = controller.hub.hwVideoDecoder,
                    negotiatedCodec = state.negotiatedScreenCodec,
                    isUdpActive = state.isUdpMediaActive,
                    attachHwSurface = true,
                    rttMs = state.rttMs,
                    pointerMode = pointerMode,
                    zoom = zoom,
                    panX = panX,
                    panY = panY,
                    virtualCursor = virtualCursor,
                    tapRipple = tapRipple,
                    interactive = true,
                    showOverlayChrome = hudVisible,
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
                        chromeTouchSeq++
                    },
                    onMove = { pt ->
                        virtualCursor = pt
                        controller.hub.sendRemoteMove(pt.x, pt.y)
                    },
                    onPointerDown = { pt, btn ->
                        virtualCursor = pt
                        controller.hub.sendRemotePointerDown(pt.x, pt.y, btn)
                    },
                    onPointerUp = { pt, btn ->
                        virtualCursor = pt
                        controller.hub.sendRemotePointerUp(pt.x, pt.y, btn)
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
                    onScroll = { pt, dx, dy ->
                        controller.hub.sendRemoteScroll(pt.x, pt.y, dx, dy)
                    },
                    onRequestKeyframe = {
                        chromeTouchSeq++
                        controller.hub.requestScreenKeyframe()
                    },
                    onOpenWindows = {
                        chromeTouchSeq++
                        controller.hub.requestScreenWindows()
                        showWindowPicker = true
                    },
                    onToggleFullscreen = { isFullscreen = false },
                    modifier = Modifier.fillMaxSize(),
                )

                // Subtle corner reveal pill when HUD auto-hides so Waybar stays 100% unobstructed
                AnimatedVisibility(
                    visible = !hudVisible,
                    enter = fadeIn(tween(if (reduceMotion) 60 else 180)),
                    exit = fadeOut(tween(if (reduceMotion) 60 else 120)),
                    modifier = Modifier
                        .align(Alignment.BottomEnd)
                        .navigationBarsPadding()
                        .padding(end = 14.dp, bottom = 18.dp),
                ) {
                    Surface(
                        onClick = {
                            hudVisible = true
                            chromeTouchSeq++
                        },
                        shape = CircleShape,
                        color = Color(0x7A12131A),
                        modifier = Modifier.size(36.dp),
                    ) {
                        Box(contentAlignment = Alignment.Center) {
                            RosieIcon(
                                id = RosieIconId.MORE_HORIZ,
                                tint = c.inkPrimary.copy(alpha = 0.78f),
                                size = 18.dp,
                            )
                        }
                    }
                }

                // Auto-Hiding Bottom Floating Toolbar in Fullscreen (clears gesture bar cleanly!)
                AnimatedVisibility(
                    visible = hudVisible,
                    enter = fadeIn(tween(if (reduceMotion) 60 else 180)),
                    exit = fadeOut(tween(if (reduceMotion) 60 else 180)),
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .fillMaxWidth()
                        .navigationBarsPadding()
                        .padding(start = 16.dp, end = 16.dp, top = 8.dp, bottom = 18.dp),
                ) {
                    Column(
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
                                            onClick = {
                                                chromeTouchSeq++
                                                controller.hub.sendRemoteKeyCombo(combo)
                                            },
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
                            color = Color(0xD614151C),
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
                                        chromeTouchSeq++
                                        togglePointerMode()
                                    },
                                )
                                if (state.supportsDesktopAudio) {
                                    RosieIconCircleButton(
                                        icon = if (state.desktopAudioEnabled) RosieIconId.VOLUME_ON else RosieIconId.VOLUME_OFF,
                                        contentDescription = "Toggle desktop audio",
                                        containerColor = if (state.desktopAudioEnabled) c.accentSoft else Color.Transparent,
                                        tint = if (state.desktopAudioEnabled) c.accent else c.inkPrimary,
                                        size = 36.dp,
                                        iconSize = 18.dp,
                                        onClick = {
                                            chromeTouchSeq++
                                            controller.hub.toggleDesktopAudio()
                                        },
                                    )
                                }
                                if (state.supportsClipboard) {
                                    RosieIconCircleButton(
                                        icon = RosieIconId.COPY,
                                        contentDescription = "Copy desktop clipboard",
                                        containerColor = Color.Transparent,
                                        size = 36.dp,
                                        iconSize = 18.dp,
                                        onClick = {
                                            chromeTouchSeq++
                                            controller.hub.requestDesktopClipboard()
                                        },
                                    )
                                }
                                RosieIconCircleButton(
                                    icon = RosieIconId.KEYBOARD,
                                    contentDescription = "Toggle keyboard & shortcuts",
                                    containerColor = if (fsShowTools) c.accentSoft else Color.Transparent,
                                    tint = if (fsShowTools) c.accent else c.inkPrimary,
                                    size = 36.dp,
                                    iconSize = 18.dp,
                                    onClick = {
                                        chromeTouchSeq++
                                        fsShowTools = !fsShowTools
                                    },
                                )
                                RosieIconCircleButton(
                                    icon = RosieIconId.LAYERS,
                                    contentDescription = "Windows",
                                    containerColor = Color.Transparent,
                                    size = 36.dp,
                                    iconSize = 18.dp,
                                    onClick = {
                                        chromeTouchSeq++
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

    // Hardware Video Codec Picker Modal
    if (showCodecPicker) {
        CodecPickerDialog(
            selected = state.screenCodecChoice,
            negotiatedCodec = state.negotiatedScreenCodec,
            hello = state.hello,
            onDismiss = { showCodecPicker = false },
            onSelect = { choice ->
                controller.hub.setScreenCodecChoice(choice)
                showCodecPicker = false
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
    hwDecoder: HardwareVideoDecoder,
    negotiatedCodec: Int,
    isUdpActive: Boolean,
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
            hwDecoder = hwDecoder,
            negotiatedCodec = negotiatedCodec,
            isUdpActive = isUdpActive,
            attachHwSurface = true,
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
            onPointerDown = { _, _ -> },
            onPointerUp = { _, _ -> },
            onClick = {},
            onDoubleClick = {},
            onRightClick = {},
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
 * Isolated leaf viewport composable hosting both:
 *  1. Zero-copy GPU `TextureView` driven directly by `HardwareVideoDecoder` (`AV1`/`HEVC`/`H.264`),
 *  2. `ScreenStreamCompositor` JPEG-Delta `Canvas` fallback.
 *
 * Frame updates never recompose parent screens!
 */
@Composable
private fun LiveScreenCanvas(
    compositor: ScreenStreamCompositor,
    hwDecoder: HardwareVideoDecoder,
    negotiatedCodec: Int,
    isUdpActive: Boolean,
    attachHwSurface: Boolean,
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
    onPointerDown: (NormPoint, Int) -> Unit,
    onPointerUp: (NormPoint, Int) -> Unit,
    onClick: (NormPoint) -> Unit,
    onDoubleClick: (NormPoint) -> Unit,
    onRightClick: (NormPoint) -> Unit,
    onScroll: (NormPoint, Int, Int) -> Unit,
    onRequestKeyframe: () -> Unit,
    onOpenWindows: () -> Unit,
    onToggleFullscreen: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val density = LocalDensity.current
    val reduceMotion = LocalRosieReduceMotion.current

    var jpegSnap by remember { mutableStateOf(compositor.current()) }
    var hwSnap by remember { mutableStateOf(hwDecoder.current()) }
    var viewW by remember { mutableIntStateOf(0) }
    var viewH by remember { mutableIntStateOf(0) }
    var trackpadGliding by remember { mutableStateOf(false) }

    DisposableEffect(compositor) {
        val listener: (ScreenFrameSnap?) -> Unit = { next -> jpegSnap = next }
        compositor.addListener(listener)
        onDispose { compositor.removeListener(listener) }
    }

    DisposableEffect(hwDecoder) {
        val listener: (HwVideoTelemetry?) -> Unit = { next -> hwSnap = next }
        hwDecoder.addListener(listener)
        onDispose { hwDecoder.removeListener(listener) }
    }

    val isHwCodec = negotiatedCodec == VwpProtocol.SCODEC_AV1 ||
        negotiatedCodec == VwpProtocol.SCODEC_HEVC ||
        negotiatedCodec == VwpProtocol.SCODEC_H264
    val useHwPath = isHwCodec && (hwSnap != null || jpegSnap == null)

    val streamW = if (useHwPath) (hwSnap?.streamW ?: 1280) else (jpegSnap?.streamW ?: 0)
    val streamH = if (useHwPath) (hwSnap?.streamH ?: 720) else (jpegSnap?.streamH ?: 0)
    val hasLiveVideo = if (useHwPath) hwSnap != null else jpegSnap != null

    // Smooth tap-ripple animation (0f -> 1f)
    val rippleProgress = remember { Animatable(1f) }
    LaunchedEffect(tapRipple?.seq) {
        if (tapRipple != null) {
            rippleProgress.snapTo(0f)
            rippleProgress.animateTo(1f, tween(if (reduceMotion) 120 else 300))
        }
    }

    val latestState = remember {
        object {
            var streamW: Int = 0
            var streamH: Int = 0
            var hasVideo: Boolean = false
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
    latestState.streamW = streamW
    latestState.streamH = streamH
    latestState.hasVideo = hasLiveVideo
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
                if (!latestState.hasVideo || latestState.streamW <= 0 || latestState.streamH <= 0) {
                    return@awaitEachGesture
                }
                val vw = size.width.toFloat()
                val vh = size.height.toFloat()
                if (vw <= 1f || vh <= 1f) return@awaitEachGesture

                val downPos = firstDown.position
                val downTimeMs = SystemClock.uptimeMillis()
                var movedDist = 0f
                var multiTouch = false
                var longPressFired = false
                var liveDragging = false
                var lastDragNorm: NormPoint? = null
                val dragStartNorm: NormPoint? = RemoteInputMath.viewToNorm(
                    downPos.x, downPos.y, vw, vh, latestState.streamW, latestState.streamH,
                    latestState.zoom, latestState.panX, latestState.panY,
                )
                var prevPos = downPos
                var scrollAccumX = 0f
                var scrollAccumY = 0f

                while (true) {
                    val event = awaitPointerEvent(PointerEventPass.Main)
                    val pressed = event.changes.filter { it.pressed }
                    if (pressed.isEmpty()) {
                        trackpadGliding = false
                        if (liveDragging) {
                            val endPt = lastDragNorm ?: dragStartNorm
                            if (endPt != null) onPointerUp(endPt, 1)
                            liveDragging = false
                        } else if (!multiTouch && !longPressFired) {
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
                            }
                        }
                        break
                    }

                    if (pressed.size >= 2) {
                        if (liveDragging) {
                            val endPt = lastDragNorm ?: dragStartNorm
                            if (endPt != null) onPointerUp(endPt, 1)
                            liveDragging = false
                        }
                        multiTouch = true
                        trackpadGliding = false
                        val zFactor = event.calculateZoom()
                        val pan = event.calculatePan()
                        val pinching = abs(zFactor - 1f) > 0.015f
                        if (pinching || latestState.zoom > 1.05f) {
                            val nextZoom = (latestState.zoom * zFactor).coerceIn(1f, 3.5f)
                            val (cpx, cpy) = RemoteInputMath.clampPan(
                                latestState.panX + pan.x,
                                latestState.panY + pan.y,
                                vw, vh, latestState.streamW, latestState.streamH, nextZoom,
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
                        if (!longPressFired && !liveDragging && movedDist < 16f && heldMs >= 420L) {
                            longPressFired = true
                            val pt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                latestState.cursor
                            } else {
                                dragStartNorm
                            }
                            if (pt != null) onRightClick(pt)
                        }

                        if (movedDist >= 10f && !longPressFired) {
                            if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                trackpadGliding = true
                                val nextCur = RemoteInputMath.trackpadStep(
                                    latestState.cursor.x, latestState.cursor.y, dx, dy, vw, vh,
                                )
                                latestState.cursor = nextCur
                                val now = SystemClock.uptimeMillis()
                                if (now - latestState.lastMoveSentMs >= 14L) {
                                    latestState.lastMoveSentMs = now
                                    onMove(nextCur)
                                }
                            } else if (latestState.zoom > 1.06f) {
                                // Direct touch when zoomed in -> smoothly pan the magnified view
                                val (cpx, cpy) = RemoteInputMath.clampPan(
                                    latestState.panX + dx,
                                    latestState.panY + dy,
                                    vw, vh, latestState.streamW, latestState.streamH, latestState.zoom,
                                )
                                onZoomPanChanged(latestState.zoom, cpx, cpy)
                            } else if (dragStartNorm != null) {
                                // Direct touch when unzoomed -> LIVE REAL-TIME DRAGGING!
                                val curNorm = RemoteInputMath.viewToNorm(
                                    cur.x, cur.y, vw, vh, latestState.streamW, latestState.streamH,
                                    latestState.zoom, latestState.panX, latestState.panY,
                                    clampToEdges = true,
                                )
                                if (curNorm != null) {
                                    if (!liveDragging) {
                                        liveDragging = true
                                        onPointerDown(dragStartNorm, 1)
                                    }
                                    lastDragNorm = curNorm
                                    val now = SystemClock.uptimeMillis()
                                    if (now - latestState.lastMoveSentMs >= 14L) {
                                        latestState.lastMoveSentMs = now
                                        onMove(curNorm)
                                    }
                                }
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
        // Layer 1: Zero-copy GPU TextureView when hardware AV1/HEVC/H.264 is active
        if (isHwCodec && attachHwSurface) {
            val baseRect = if (viewW > 0 && viewH > 0 && streamW > 0 && streamH > 0) {
                RemoteInputMath.fittedRect(viewW.toFloat(), viewH.toFloat(), streamW, streamH, 1f, 0f, 0f)
            } else {
                null
            }
            val tvWidthDp = with(density) { (baseRect?.width ?: viewW.toFloat()).coerceAtLeast(1f).toDp() }
            val tvHeightDp = with(density) { (baseRect?.height ?: viewH.toFloat()).coerceAtLeast(1f).toDp() }

            var ownedSurface by remember { mutableStateOf<Surface?>(null) }
            DisposableEffect(hwDecoder, attachHwSurface) {
                onDispose {
                    hwDecoder.attachSurface(null)
                    ownedSurface?.release()
                    ownedSurface = null
                }
            }

            Box(
                modifier = Modifier.fillMaxSize(),
                contentAlignment = Alignment.Center,
            ) {
                AndroidView(
                    factory = { ctx ->
                        TextureView(ctx).apply {
                            isOpaque = true
                            surfaceTextureListener = object : TextureView.SurfaceTextureListener {
                                override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
                                    ownedSurface?.release()
                                    val s = Surface(st)
                                    ownedSurface = s
                                    hwDecoder.attachSurface(s)
                                }

                                override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) {}

                                override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
                                    hwDecoder.attachSurface(null)
                                    ownedSurface?.release()
                                    ownedSurface = null
                                    return true
                                }

                                override fun onSurfaceTextureUpdated(st: SurfaceTexture) {}
                            }
                        }
                    },
                    modifier = Modifier
                        .size(tvWidthDp, tvHeightDp)
                        .graphicsLayer {
                            scaleX = zoom
                            scaleY = zoom
                            translationX = panX
                            translationY = panY
                        },
                )
            }
        }

        // Layer 2: JPEG-Delta Bitmap Canvas (fallback) + Transparent Overlay (Tap Ripple & Trackpad Ring)
        if (!hasLiveVideo) {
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
                    val codecTag = VwpProtocol.screenCodecName(negotiatedCodec)
                    val laneTag = if (isUdpActive) "AEAD-UDP" else "PQ-E2EE"
                    Text(
                        text = "Waiting for $codecTag keyframe over $laneTag",
                        style = RosieType.Caption,
                        color = c.inkMuted,
                    )
                }
            }
        } else {
            Canvas(modifier = Modifier.fillMaxSize()) {
                // Draw JPEG bitmap ONLY when using the JPEG-Delta fallback path
                if (!useHwPath) {
                    val jp = jpegSnap
                    if (jp != null) {
                        val rect = RemoteInputMath.fittedRect(
                            size.width, size.height, jp.streamW, jp.streamH, zoom, panX, panY,
                        )
                        if (rect != null) {
                            drawImage(
                                image = jp.bitmap.asImageBitmap(),
                                dstOffset = IntOffset(rect.left.roundToInt(), rect.top.roundToInt()),
                                dstSize = IntSize(
                                    rect.width.roundToInt().coerceAtLeast(1),
                                    rect.height.roundToInt().coerceAtLeast(1),
                                ),
                                filterQuality = FilterQuality.Medium,
                            )
                        }
                    }
                }

                // Single clean cursor: NEVER draw a duplicate dot in Direct Touch mode!
                // In Trackpad mode, show a subtle precision ring ONLY while actively gliding.
                if (pointerMode == RemotePointerMode.TRACKPAD && trackpadGliding && streamW > 0 && streamH > 0) {
                    val pos = RemoteInputMath.normToView(
                        virtualCursor.x, virtualCursor.y, size.width, size.height,
                        streamW, streamH, zoom, panX, panY,
                    )
                    if (pos != null) {
                        val pt = Offset(pos.first, pos.second)
                        val r = 9.dp.toPx()
                        drawCircle(
                            color = c.accent.copy(alpha = 0.72f),
                            radius = r,
                            center = pt,
                            style = Stroke(width = 1.8.dp.toPx()),
                        )
                    }
                }

                // Brief animated tap ripple at clicked desktop coordinate
                val rp = tapRipple
                val prog = rippleProgress.value
                if (rp != null && prog < 0.99f && streamW > 0 && streamH > 0) {
                    val pos = RemoteInputMath.normToView(
                        rp.xNorm, rp.yNorm, size.width, size.height,
                        streamW, streamH, zoom, panX, panY,
                    )
                    if (pos != null) {
                        val col = if (rp.isRightClick) c.amber else c.accent
                        val rad = (7f + prog * 20f).dp.toPx()
                        drawCircle(
                            color = col.copy(alpha = (1f - prog) * 0.40f),
                            radius = rad,
                            center = Offset(pos.first, pos.second),
                        )
                    }
                }
            }
        }

        // Layer 3: Auto-hiding top telemetry HUD & quick viewport buttons
        AnimatedVisibility(
            visible = showOverlayChrome,
            enter = fadeIn(tween(if (reduceMotion) 60 else 180)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 180)),
            modifier = Modifier.fillMaxSize(),
        ) {
            Box(modifier = Modifier.fillMaxSize()) {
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
                                .background(if (hasLiveVideo) c.sage else c.amber),
                        )
                        val lane = if (isUdpActive) "UDP" else "TCP"
                        val hudText = if (useHwPath && hwSnap != null) {
                            val s = hwSnap!!
                            val cname = VwpProtocol.screenCodecName(s.codec)
                            val fps = s.fps.roundToInt().coerceAtLeast(0)
                            val kbps = s.kbPerSec.roundToInt().coerceAtLeast(0)
                            "$cname · $lane · $fps fps · ${rttMs.toInt()} ms · $kbps KB/s"
                        } else if (jpegSnap != null) {
                            val s = jpegSnap!!
                            val fps = s.fps.roundToInt().coerceAtLeast(0)
                            val kbps = s.kbPerSec.roundToInt().coerceAtLeast(0)
                            val tag = if (s.lastWasDelta) "Δ" else "KF"
                            "JPEG · $lane · $fps fps · ${rttMs.toInt()} ms · $kbps KB/s · $tag"
                        } else {
                            "LIVE · ${VwpProtocol.screenCodecName(negotiatedCodec)} · ${rttMs.toInt()} ms"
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
}

@Composable
private fun CodecPickerDialog(
    selected: ScreenCodecChoice,
    negotiatedCodec: Int,
    hello: VwpProtocol.HelloMsg?,
    onDismiss: () -> Unit,
    onSelect: (ScreenCodecChoice) -> Unit,
) {
    val c = LocalRosieColors.current
    RosieModalDialog(
        title = "Video Codec",
        subtitle = "Auto picks the fastest hardware encoder & low-latency decoder on both devices",
        onDismiss = onDismiss,
        footer = {
            RosiePrimaryButton(text = "Done", onClick = onDismiss)
        },
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
            ScreenCodecChoice.entries.forEach { choice ->
                val hostSupports = when (choice) {
                    ScreenCodecChoice.AUTO, ScreenCodecChoice.JPEG -> true
                    ScreenCodecChoice.AV1 -> hello?.hasExtCap(VwpProtocol.EXT_CAP_AV1) == true
                    ScreenCodecChoice.HEVC -> hello?.hasExtCap(VwpProtocol.EXT_CAP_HEVC) == true
                    ScreenCodecChoice.H264 -> hello?.hasExtCap(VwpProtocol.EXT_CAP_H264) == true
                }
                val isSelected = selected == choice
                val sub = when (choice) {
                    ScreenCodecChoice.AUTO -> "Active: ${VwpProtocol.screenCodecName(negotiatedCodec)} (prefers AV1 → H.265 → H.264)"
                    ScreenCodecChoice.AV1 -> if (hostSupports) "Best quality per KB · Hardware VA-API / MediaCodec" else "Not reported by host"
                    ScreenCodecChoice.HEVC -> if (hostSupports) "Ultra-low latency · 10-bit capable hardware codec" else "Not reported by host"
                    ScreenCodecChoice.H264 -> if (hostSupports) "Universal hardware compatibility" else "Not reported by host"
                    ScreenCodecChoice.JPEG -> "Zero-dependency dirty-rect tile fallback"
                }
                Surface(
                    onClick = { onSelect(choice) },
                    enabled = hostSupports,
                    shape = RoundedCornerShape(14.dp),
                    color = if (isSelected) c.accentSoft else c.composer,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Row(
                        modifier = Modifier.padding(horizontal = 14.dp, vertical = 11.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Column(modifier = Modifier.weight(1f)) {
                            Text(
                                text = choice.label,
                                style = if (isSelected) RosieType.RowTitleMedium else RosieType.RowTitle,
                                color = if (hostSupports) c.inkPrimary else c.inkMuted,
                            )
                            Text(
                                text = sub,
                                style = RosieType.Caption,
                                color = if (hostSupports) c.inkSecondary else c.inkMuted,
                            )
                        }
                        if (isSelected) {
                            RosieIcon(id = RosieIconId.CHECK, tint = c.accent, size = 18.dp)
                        }
                    }
                }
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
