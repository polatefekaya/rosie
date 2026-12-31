package dev.rosie.android.ui.components

import android.app.Activity
import android.content.Context
import android.content.ContextWrapper
import android.content.Intent
import android.graphics.SurfaceTexture
import android.os.Build
import android.os.SystemClock
import android.provider.Settings
import android.view.MotionEvent
import android.view.Surface
import android.view.SurfaceHolder
import android.view.SurfaceView
import android.view.TextureView
import android.view.WindowManager
import androidx.activity.compose.BackHandler
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.gestures.calculatePan
import androidx.compose.foundation.gestures.calculateZoom
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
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
import androidx.compose.foundation.layout.requiredSize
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
import androidx.compose.ui.draw.clipToBounds
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.foundation.focusable
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.FilterQuality
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Fill
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.input.key.onPreviewKeyEvent
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.PointerEventType
import androidx.compose.ui.input.pointer.PointerId
import androidx.compose.ui.input.pointer.PointerType
import androidx.compose.ui.input.pointer.isPrimaryPressed
import androidx.compose.ui.input.pointer.isSecondaryPressed
import androidx.compose.ui.input.pointer.isTertiaryPressed
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.layout.onSizeChanged
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.platform.LocalLifecycleOwner
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import dev.rosie.android.core.BitrateSliderCurve
import dev.rosie.android.core.DisplayModeCandidate
import dev.rosie.android.core.FramePacerCore
import dev.rosie.android.core.FramePacingMode
import dev.rosie.android.core.HardwareKeyMapper
import dev.rosie.android.core.HidKeyMapper
import dev.rosie.android.core.StreamDisplayMode
import dev.rosie.android.core.StreamNetProfile
import dev.rosie.android.core.LiveOverlayMachine
import dev.rosie.android.core.LiveOverlayStage
import dev.rosie.android.core.LiveStreamConfig
import dev.rosie.android.core.MappedHardwareKey
import dev.rosie.android.core.NormPoint
import dev.rosie.android.core.RemoteInputMath
import dev.rosie.android.core.RemotePointerMode
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.ScreenCodecChoice
import dev.rosie.android.core.StreamResCap
import dev.rosie.android.core.StreamScaleMode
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
 * Immersive Edge-to-Edge Full-Screen Live Desktop Workspace:
 *  - Zero-extra-VSync Hardware Composer `SurfaceView` for `AV1`/`H.265`/`H.264` + JPEG fallback.
 *  - 1-finger tap = Left Click · 2-finger tap = Right Click · 2-finger drag = Scroll · Pinch = Zoom.
 *  - Option A Two-Step Controls Reveal:
 *      - `HIDDEN` by default (100% pure unobstructed desktop!)
 *      - 3-finger tap -> `TRIGGER_PILL` (floating top bar + compact "Controls" pill button)
 *      - Tap "Controls" -> `FULL_PANEL` (all tool rows & shortcuts floating over a soft dark shadow scrim)
 */
@Composable
fun LiveScreenWorkspace(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onBack: () -> Unit = {},
    onRequestMicAndRun: (() -> Unit) -> Unit,
    topBar: @Composable () -> Unit = {},
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val haptic = LocalHapticFeedback.current
    val reduceMotion = LocalRosieReduceMotion.current

    val pointerMode = state.pointerMode
    var overlayStage by remember { mutableStateOf(LiveOverlayStage.HIDDEN) }
    var showWindowPicker by remember { mutableStateOf(false) }
    var showStreamSettings by remember { mutableStateOf(false) }
    var showKeyboardBar by remember { mutableStateOf(false) }
    var keyboardDraft by remember { mutableStateOf("") }
    var showGestureHint by remember { mutableStateOf(true) }

    var zoom by remember { mutableFloatStateOf(1f) }
    var panX by remember { mutableFloatStateOf(0f) }
    var panY by remember { mutableFloatStateOf(0f) }
    var virtualCursor by remember { mutableStateOf(NormPoint(5000, 5000)) }
    var tapRipple by remember { mutableStateOf<TapRippleEvent?>(null) }
    var rippleSeq by remember { mutableLongStateOf(0L) }
    var hasLiveVideo by remember { mutableStateOf(false) }
    var fpsPointerLocked by remember { mutableStateOf(false) }
    var lastBackGestureMs by remember { mutableLongStateOf(0L) }
    val hwKeyFocusRequester = remember { FocusRequester() }
    val fillMode = state.liveStreamConfig.scaleMode == StreamScaleMode.FILL
    val keepAwake = state.liveStreamConfig.keepScreenAwake
    val targetFps = state.liveStreamConfig.targetFps
    val hostActivity = LocalContext.current.findHostActivity()
    val lifecycleOwner = LocalLifecycleOwner.current

    // Warm Session Keep-Alive: switching to another app pauses capture at 0% host CPU for 20s while
    // keeping virtual 2nd monitor + MediaCodec warm -> instant <50ms resume with ZERO black screen!
    DisposableEffect(lifecycleOwner, isScreenActive) {
        val obs = LifecycleEventObserver { _, ev ->
            if (!isScreenActive) return@LifecycleEventObserver
            when (ev) {
                Lifecycle.Event.ON_PAUSE -> controller.hub.pauseScreenStreamWarm()
                Lifecycle.Event.ON_RESUME -> controller.hub.resumeScreenStreamWarm()
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(obs)
        onDispose { lifecycleOwner.lifecycle.removeObserver(obs) }
    }

    // Keep display awake, hide top status bar & bottom navigation pill (true immersive fullscreen),
    // and request exact native high-refresh Display.Mode (e.g. 120/144 Hz) while Live Desktop is active!
    DisposableEffect(hostActivity, isScreenActive, state.connected, keepAwake, targetFps) {
        val win = hostActivity?.window
        val active = isScreenActive && state.connected && win != null
        if (active) {
            if (keepAwake) {
                win.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
            }
            val attrs = win.attributes
            attrs.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
            attrs.preferredRefreshRate = targetFps.toFloat()
            var panelHz = targetFps.toFloat()
            if (Build.VERSION.SDK_INT >= 23) {
                runCatching {
                    val disp = if (Build.VERSION.SDK_INT >= 30) {
                        hostActivity.display
                    } else {
                        @Suppress("DEPRECATION")
                        hostActivity.windowManager.defaultDisplay
                    }
                    if (disp != null) {
                        val curMode = disp.mode
                        val cands = disp.supportedModes.map { m ->
                            DisplayModeCandidate(m.modeId, m.physicalWidth, m.physicalHeight, m.refreshRate)
                        }
                        val bestId = FramePacerCore.selectBestDisplayModeId(
                            modes = cands,
                            nativeW = curMode.physicalWidth,
                            nativeH = curMode.physicalHeight,
                            targetFps = targetFps.toFloat(),
                        )
                        if (bestId > 0) {
                            attrs.preferredDisplayModeId = bestId
                            panelHz = cands.firstOrNull { it.modeId == bestId }?.refreshRate ?: curMode.refreshRate
                        } else {
                            panelHz = curMode.refreshRate
                        }
                    }
                }
            }
            controller.hub.hwVideoDecoder.setDisplayRefreshHz(panelHz)
            win.attributes = attrs
            val insetsCtrl = WindowCompat.getInsetsController(win, win.decorView)
            insetsCtrl.systemBarsBehavior =
                WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
            insetsCtrl.hide(WindowInsetsCompat.Type.systemBars())
        }
        onDispose {
            if (active) {
                win.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
                val attrs = win.attributes
                attrs.preferredRefreshRate = 0f
                if (Build.VERSION.SDK_INT >= 23) {
                    attrs.preferredDisplayModeId = 0
                }
                win.attributes = attrs
                val insetsCtrl = WindowCompat.getInsetsController(win, win.decorView)
                insetsCtrl.show(WindowInsetsCompat.Type.systemBars())
            }
        }
    }

    // Reset zoom & pan cleanly whenever switching between Fit (Desktop) and Fill (Tablet)
    LaunchedEffect(fillMode) {
        zoom = 1f
        panX = 0f
        panY = 0f
    }

    LaunchedEffect(isScreenActive, hasLiveVideo, showKeyboardBar, showWindowPicker, showStreamSettings) {
        if (isScreenActive && hasLiveVideo && !showKeyboardBar && !showWindowPicker && !showStreamSettings) {
            try {
                hwKeyFocusRequester.requestFocus()
            } catch (_: Throwable) {
            }
        }
    }

    // System Back safety net: reveals Controls pill cleanly even if tablet OS intercepts 3-finger touch!
    BackHandler(enabled = !showWindowPicker && !showStreamSettings) {
        lastBackGestureMs = SystemClock.uptimeMillis()
        val (nextStage, shouldExit) = LiveOverlayMachine.onSystemBack(overlayStage)
        overlayStage = nextStage
        if (shouldExit) onBack()
    }

    // Brief non-intrusive hint once when first entering live video
    LaunchedEffect(hasLiveVideo) {
        if (hasLiveVideo && showGestureHint) {
            delay(3600L)
            showGestureHint = false
        }
    }

    val triggerRipple = { pt: NormPoint, rightClick: Boolean ->
        rippleSeq++
        tapRipple = TapRippleEvent(pt.x, pt.y, rightClick, rippleSeq)
    }

    val togglePointerMode = {
        if (pointerMode == RemotePointerMode.DIRECT) {
            val hw = controller.hub.hwVideoDecoder.current()
            val jp = controller.hub.screenCompositor.current()
            val sx = hw?.takeIf { it.hasCursor }?.cursorXNorm ?: jp?.takeIf { it.hasCursor }?.cursorXNorm
            val sy = hw?.takeIf { it.hasCursor }?.cursorYNorm ?: jp?.takeIf { it.hasCursor }?.cursorYNorm
            if (sx != null && sy != null && sx in 0..10000 && sy in 0..10000) {
                virtualCursor = NormPoint(sx, sy)
            }
            controller.hub.setPointerMode(RemotePointerMode.TRACKPAD)
            controller.showToast("Mouse Move mode")
        } else {
            controller.hub.setPointerMode(RemotePointerMode.DIRECT)
            controller.showToast("Tap Anywhere mode")
        }
    }

    val showTopChrome = !state.connected || !hasLiveVideo || overlayStage != LiveOverlayStage.HIDDEN

    Box(
        modifier = modifier
            .fillMaxSize()
            .background(Color.Black)
            .imePadding()
            .focusRequester(hwKeyFocusRequester)
            .focusable()
            .onPreviewKeyEvent { keyEv ->
                val native = keyEv.nativeKeyEvent
                val isDown = native.action == android.view.KeyEvent.ACTION_DOWN
                val isUp = native.action == android.view.KeyEvent.ACTION_UP
                if (!isDown && !isUp) return@onPreviewKeyEvent false
                if (!state.connected || !hasLiveVideo || showKeyboardBar || showWindowPicker || showStreamSettings) {
                    return@onPreviewKeyEvent false
                }
                // Ctrl+Alt+G toggles FPS Pointer Lock cleanly (and Esc unlocks if pointer-locked!)
                if (isDown && native.repeatCount == 0 && native.isCtrlPressed && native.isAltPressed &&
                    native.keyCode == HidKeyMapper.KEYCODE_A + 6
                ) {
                    fpsPointerLocked = !fpsPointerLocked
                    controller.showToast(if (fpsPointerLocked) "FPS Mouse Lock ON (Ctrl+Alt+G to release)" else "FPS Mouse Lock OFF")
                    return@onPreviewKeyEvent true
                }
                // True hardware keyboard KEY_DOWN / KEY_UP HID forwarding over AEAD-UDP (supports held WASD/Shift/Space!)
                val hid = HidKeyMapper.androidKeyCodeToHid(native.keyCode)
                if (hid > 0 && state.isUdpMediaActive) {
                    if (native.repeatCount == 0) {
                        controller.hub.sendGameKey(hid, pressed = isDown)
                    }
                    return@onPreviewKeyEvent true
                }
                if (!isDown) return@onPreviewKeyEvent false
                val mapped = HardwareKeyMapper.mapKey(
                    keyCode = native.keyCode,
                    unicodeChar = native.unicodeChar,
                    ctrl = native.isCtrlPressed,
                    alt = native.isAltPressed,
                    shift = native.isShiftPressed,
                    meta = native.isMetaPressed,
                ) ?: return@onPreviewKeyEvent false
                when (mapped) {
                    is MappedHardwareKey.Combo -> controller.hub.sendRemoteKeyCombo(mapped.combo)
                    is MappedHardwareKey.Text -> controller.hub.sendRemoteTypeText(mapped.utf8)
                }
                true
            },
    ) {
        // Layer 0: True 100% edge-to-edge full-screen desktop stream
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
                isDirectLanUdp = state.isDirectLanUdp,
                fillMode = fillMode,
                liveConfig = state.liveStreamConfig,
                showDebugHud = state.cfg.liveDebugHud,
                lastBackGestureMs = lastBackGestureMs,
                udpTelemetryProvider = { controller.hub.udpTelemetry() },
                attachHwSurface = true,
                useDirectSurfaceView = true,
                rttMs = state.rttMs,
                pointerMode = pointerMode,
                zoom = zoom,
                panX = panX,
                panY = panY,
                virtualCursor = virtualCursor,
                tapRipple = tapRipple,
                interactive = overlayStage != LiveOverlayStage.FULL_PANEL,
                showTelemetryBadge = overlayStage != LiveOverlayStage.HIDDEN,
                fpsPointerLocked = fpsPointerLocked,
                onFpsPointerLockChanged = { locked -> fpsPointerLocked = locked },
                onGameRelMouse = { dx, dy, wx, wy, btns ->
                    controller.hub.sendGameRelMouse(dx, dy, wx, wy, btns)
                },
                onLiveVideoChanged = { live -> hasLiveVideo = live },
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
                onThreeFingerTap = {
                    haptic.performHapticFeedback(HapticFeedbackType.LongPress)
                    showGestureHint = false
                    overlayStage = LiveOverlayMachine.onThreeFingerTap(overlayStage)
                },
                onRequestKeyframe = {
                    showStreamSettings = true
                },
                modifier = Modifier.fillMaxSize(),
            )
        }

        // Layer 1: Brief non-blocking gesture discovery hint on initial connect
        AnimatedVisibility(
            visible = hasLiveVideo && showGestureHint && overlayStage == LiveOverlayStage.HIDDEN,
            enter = fadeIn(tween(if (reduceMotion) 60 else 200)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 260)),
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .navigationBarsPadding()
                .padding(bottom = 18.dp),
        ) {
            Surface(
                shape = CircleShape,
                color = Color(0xB80E1017),
            ) {
                Text(
                    text = "3-finger tap or Back for controls · 2-finger tap to right-click",
                    style = RosieType.Caption,
                    color = c.inkPrimary.copy(alpha = 0.88f),
                    modifier = Modifier.padding(horizontal = 14.dp, vertical = 7.dp),
                )
            }
        }

        // Layer 2: Shadowed Full-Panel Scrim Overlay (Stage = FULL_PANEL)
        AnimatedVisibility(
            visible = overlayStage == LiveOverlayStage.FULL_PANEL && state.connected,
            enter = fadeIn(tween(if (reduceMotion) 60 else 180)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 150)),
            modifier = Modifier.fillMaxSize(),
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Color(0x9E05060A))
                    .clickable(
                        interactionSource = remember { MutableInteractionSource() },
                        indication = null,
                        onClick = { overlayStage = LiveOverlayMachine.onDismissScrim() },
                    ),
            )
        }

        // Layer 3: Floating Top Bar over soft top gradient shadow (visible on connect OR 3-finger reveal)
        AnimatedVisibility(
            visible = showTopChrome,
            enter = fadeIn(tween(if (reduceMotion) 60 else 180)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 150)),
            modifier = Modifier
                .align(Alignment.TopCenter)
                .fillMaxWidth(),
        ) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(
                        Brush.verticalGradient(
                            colors = listOf(Color(0xCC06070B), Color(0x7006070B), Color.Transparent),
                        ),
                    ),
            ) {
                topBar()
            }
        }

        // Layer 4 (Option A Step 1): Floating "Controls" trigger pill revealed ONLY by 3-finger tap
        AnimatedVisibility(
            visible = overlayStage == LiveOverlayStage.TRIGGER_PILL && state.connected,
            enter = fadeIn(tween(if (reduceMotion) 60 else 160)) + slideInVertically(
                tween(if (reduceMotion) 60 else 180),
                initialOffsetY = { it / 2 },
            ),
            exit = fadeOut(tween(if (reduceMotion) 60 else 120)) + slideOutVertically(
                tween(if (reduceMotion) 60 else 140),
                targetOffsetY = { it / 2 },
            ),
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .navigationBarsPadding()
                .padding(bottom = 22.dp),
        ) {
            Row(
                horizontalArrangement = Arrangement.spacedBy(10.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Surface(
                    onClick = {
                        haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                        overlayStage = LiveOverlayMachine.onOpenControls(overlayStage)
                    },
                    shape = CircleShape,
                    color = Color(0xE014161F),
                    shadowElevation = 14.dp,
                ) {
                    Row(
                        modifier = Modifier.padding(horizontal = 18.dp, vertical = 11.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieIcon(id = RosieIconId.SLIDERS, tint = c.accent, size = 16.dp)
                        Text(text = "Controls", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    }
                }
                if (zoom > 1.05f) {
                    Surface(
                        onClick = {
                            zoom = 1f
                            panX = 0f
                            panY = 0f
                        },
                        shape = CircleShape,
                        color = Color(0xE014161F),
                        shadowElevation = 12.dp,
                    ) {
                        Text(
                            text = "Reset ${"%.1f".format(zoom)}×",
                            style = RosieType.Caption,
                            color = c.accent,
                            modifier = Modifier.padding(horizontal = 14.dp, vertical = 11.dp),
                        )
                    }
                }
                Surface(
                    onClick = { overlayStage = LiveOverlayMachine.onDismissScrim() },
                    shape = CircleShape,
                    color = Color(0xD014161F),
                    shadowElevation = 12.dp,
                    modifier = Modifier.size(40.dp),
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        RosieIcon(id = RosieIconId.CLOSE, tint = c.inkSecondary, size = 17.dp)
                    }
                }
            }
        }

        // Layer 5 (Option A Step 2): Shadowed Bottom Controls Deck (all rows readable over desktop!)
        AnimatedVisibility(
            visible = overlayStage == LiveOverlayStage.FULL_PANEL && state.connected,
            enter = fadeIn(tween(if (reduceMotion) 60 else 180)) + slideInVertically(
                tween(if (reduceMotion) 60 else 200),
                initialOffsetY = { it / 3 },
            ),
            exit = fadeOut(tween(if (reduceMotion) 60 else 130)) + slideOutVertically(
                tween(if (reduceMotion) 60 else 140),
                targetOffsetY = { it / 3 },
            ),
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .fillMaxWidth(),
        ) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(
                        Brush.verticalGradient(
                            colors = listOf(Color.Transparent, Color(0xD80A0B10), Color(0xF50A0B10)),
                        ),
                    )
                    .navigationBarsPadding()
                    .padding(horizontal = RosieDimens.Gutter, vertical = 14.dp),
                verticalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                // Optional Trackpad dedicated quick-click bar (when in Trackpad mode)
                if (pointerMode == RemotePointerMode.TRACKPAD) {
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
                AnimatedVisibility(visible = showKeyboardBar) {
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

                // Row 1: Pointer Mode + Fine-Grained Stream Settings + Audio + Clipboard + Keyboard + Windows + Dictate
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    RosieChip(
                        text = if (pointerMode == RemotePointerMode.TRACKPAD) "Mouse Move" else "Tap Anywhere",
                        icon = if (pointerMode == RemotePointerMode.TRACKPAD) RosieIconId.TRACKPAD else RosieIconId.CURSOR,
                        selected = pointerMode == RemotePointerMode.TRACKPAD,
                        onClick = togglePointerMode,
                    )
                    val sc = state.liveStreamConfig
                    val codecTag = VwpProtocol.screenCodecName(state.negotiatedScreenCodec)
                    RosieChip(
                        text = "${sc.resCap.label} · ${sc.targetFps}fps · $codecTag",
                        icon = RosieIconId.SLIDERS,
                        selected = true,
                        onClick = { showStreamSettings = true },
                    )
                    if (state.supportsDesktopAudio) {
                        RosieChip(
                            text = if (state.desktopAudioEnabled) "Audio On" else "Audio",
                            icon = if (state.desktopAudioEnabled) RosieIconId.VOLUME_ON else RosieIconId.VOLUME_OFF,
                            selected = state.desktopAudioEnabled,
                            onClick = { controller.hub.toggleDesktopAudio() },
                        )
                    }
                    RosieChip(
                        text = if (state.pcMicBridgeEnabled) "PC Mic On" else "PC Mic",
                        icon = RosieIconId.MIC,
                        selected = state.pcMicBridgeEnabled,
                        onClick = {
                            if (state.pcMicBridgeEnabled) {
                                controller.hub.togglePcMicBridge()
                            } else {
                                onRequestMicAndRun {
                                    if (controller.hub.togglePcMicBridge()) {
                                        controller.showToast("PC Mic streaming to Rosie Companion Mic!")
                                    }
                                }
                            }
                        },
                    )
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
                        text = if (fpsPointerLocked) "FPS Lock On" else "FPS Lock",
                        icon = RosieIconId.FULLSCREEN,
                        selected = fpsPointerLocked,
                        onClick = {
                            fpsPointerLocked = !fpsPointerLocked
                            if (fpsPointerLocked) {
                                overlayStage = LiveOverlayStage.HIDDEN
                                controller.showToast("FPS Mouse Lock ON (Ctrl+Alt+G or Esc to exit)")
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
                    RosieChip(
                        text = "USB Cable",
                        icon = RosieIconId.LINK,
                        selected = state.udpTransportTier == dev.rosie.android.core.UdpPathTier.USB,
                        onClick = {
                            val act = hostActivity
                            if (act != null) {
                                runCatching {
                                    act.startActivity(Intent("android.settings.TETHER_SETTINGS"))
                                }.onFailure {
                                    runCatching { act.startActivity(Intent(Settings.ACTION_WIRELESS_SETTINGS)) }
                                }
                                controller.showToast("Turn on USB Tethering for <0.3 ms USB-UDP!")
                            }
                        },
                    )
                    RosieChip(
                        text = "Refresh IDR",
                        icon = RosieIconId.REFRESH,
                        selected = false,
                        onClick = {
                            controller.hub.requestScreenKeyframe()
                            controller.showToast("Refreshed frame")
                        },
                    )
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

                // Row 2: Tactile Shortcut Keys Strip + Done/Hide button
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    Row(
                        modifier = Modifier
                            .weight(1f)
                            .horizontalScroll(rememberScrollState()),
                        horizontalArrangement = Arrangement.spacedBy(6.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        QUICK_SHORTCUTS.forEach { (label, combo) ->
                            Surface(
                                onClick = {
                                    haptic.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                                    controller.hub.sendRemoteKeyCombo(combo)
                                },
                                shape = RoundedCornerShape(10.dp),
                                color = Color(0xE01A1C26),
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
                    Surface(
                        onClick = { overlayStage = LiveOverlayMachine.onDismissScrim() },
                        shape = CircleShape,
                        color = Color(0xE020222E),
                    ) {
                        Text(
                            text = "Hide",
                            style = RosieType.Caption,
                            color = c.inkPrimary,
                            modifier = Modifier.padding(horizontal = 13.dp, vertical = 7.dp),
                        )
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

    // Fine-Grained Live Stream Settings Modal (Resolution, FPS, Codec, 0.5-500 Mbps, Scale, 10-bit, Debug HUD)
    if (showStreamSettings) {
        LiveStreamSettingsDialog(
            currentConfig = state.liveStreamConfig,
            currentCodec = state.screenCodecChoice,
            negotiatedCodec = state.negotiatedScreenCodec,
            debugHudEnabled = state.cfg.liveDebugHud,
            hello = state.hello,
            onDismiss = { showStreamSettings = false },
            onToggleDebugHud = { enabled ->
                controller.hub.updateConfig { it.copy(liveDebugHud = enabled) }
            },
            onApply = { cfg, codec ->
                controller.hub.updateLiveStreamConfig(cfg, codec)
                showStreamSettings = false
                controller.showToast("${cfg.resCap.label} · ${cfg.targetFps}fps · ${BitrateSliderCurve.formatMbps(cfg.maxBitrateMbps)}")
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
            isDirectLanUdp = false,
            fillMode = false,
            liveConfig = LiveStreamConfig(),
            showDebugHud = false,
            udpTelemetryProvider = { dev.rosie.android.net.UdpMediaTelemetry() },
            attachHwSurface = true,
            useDirectSurfaceView = false,
            rttMs = rttMs,
            pointerMode = RemotePointerMode.DIRECT,
            zoom = 1f,
            panX = 0f,
            panY = 0f,
            virtualCursor = NormPoint(5000, 5000),
            tapRipple = null,
            interactive = false,
            showTelemetryBadge = false,
            fpsPointerLocked = false,
            onFpsPointerLockChanged = {},
            onGameRelMouse = { _, _, _, _, _ -> },
            onLiveVideoChanged = {},
            onZoomPanChanged = { _, _, _ -> },
            onResetZoom = {},
            onMove = {},
            onPointerDown = { _, _ -> },
            onPointerUp = { _, _ -> },
            onClick = {},
            onDoubleClick = {},
            onRightClick = {},
            onScroll = { _, _, _ -> },
            onThreeFingerTap = {},
            onRequestKeyframe = {},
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
    isDirectLanUdp: Boolean,
    fillMode: Boolean,
    liveConfig: LiveStreamConfig,
    showDebugHud: Boolean,
    lastBackGestureMs: Long = 0L,
    udpTelemetryProvider: () -> dev.rosie.android.net.UdpMediaTelemetry,
    attachHwSurface: Boolean,
    useDirectSurfaceView: Boolean,
    rttMs: Double,
    pointerMode: RemotePointerMode,
    zoom: Float,
    panX: Float,
    panY: Float,
    virtualCursor: NormPoint,
    tapRipple: TapRippleEvent?,
    interactive: Boolean,
    showTelemetryBadge: Boolean,
    fpsPointerLocked: Boolean,
    onFpsPointerLockChanged: (Boolean) -> Unit,
    onGameRelMouse: (dx: Int, dy: Int, wheelX: Int, wheelY: Int, buttonsMask: Int) -> Unit,
    onLiveVideoChanged: (Boolean) -> Unit,
    onZoomPanChanged: (Float, Float, Float) -> Unit,
    onResetZoom: () -> Unit,
    onMove: (NormPoint) -> Unit,
    onPointerDown: (NormPoint, Int) -> Unit,
    onPointerUp: (NormPoint, Int) -> Unit,
    onClick: (NormPoint) -> Unit,
    onDoubleClick: (NormPoint) -> Unit,
    onRightClick: (NormPoint) -> Unit,
    onScroll: (NormPoint, Int, Int) -> Unit,
    onThreeFingerTap: () -> Unit,
    onRequestKeyframe: () -> Unit,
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

    val streamW = if (useHwPath) (hwSnap?.streamW ?: 1920) else (jpegSnap?.streamW ?: 0)
    val streamH = if (useHwPath) (hwSnap?.streamH ?: 1080) else (jpegSnap?.streamH ?: 0)
    val hasLiveVideo = if (useHwPath) hwSnap != null else jpegSnap != null

    LaunchedEffect(hasLiveVideo) {
        onLiveVideoChanged(hasLiveVideo)
    }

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
            var fillMode: Boolean = false
            var isUdp: Boolean = false
            var cursor: NormPoint = NormPoint(5000, 5000)
            var lastTapMs: Long = 0L
            var lastTapPt: NormPoint? = null
            var lastMoveSentMs: Long = 0L
            var lastBackGestureMs: Long = 0L
            var mouseBtnMask: Int = 0
        }
    }
    latestState.streamW = streamW
    latestState.streamH = streamH
    latestState.hasVideo = hasLiveVideo
    latestState.mode = pointerMode
    latestState.zoom = zoom
    latestState.panX = panX
    latestState.panY = panY
    latestState.fillMode = fillMode
    latestState.isUdp = isUdpActive
    latestState.cursor = virtualCursor
    latestState.lastBackGestureMs = lastBackGestureMs

    // Dedicated external Bluetooth/USB Mouse passthrough (hover, wheel scroll, left/right/middle buttons)
    val mouseModifier = if (!interactive) {
        Modifier
    } else {
        Modifier.pointerInput(Unit) {
            awaitPointerEventScope {
                while (true) {
                    val ev = awaitPointerEvent(PointerEventPass.Initial)
                    val first = ev.changes.firstOrNull() ?: continue
                    if (first.type != PointerType.Mouse) continue
                    if (!latestState.hasVideo || latestState.streamW <= 0 || latestState.streamH <= 0) continue
                    val vw = size.width.toFloat()
                    val vh = size.height.toFloat()
                    if (vw <= 1f || vh <= 1f) continue

                    val pt = RemoteInputMath.viewToNorm(
                        first.position.x, first.position.y, vw, vh,
                        latestState.streamW, latestState.streamH,
                        latestState.zoom, latestState.panX, latestState.panY,
                        clampToEdges = true, fillMode = latestState.fillMode,
                    ) ?: continue

                    when (ev.type) {
                        PointerEventType.Move -> {
                            val now = SystemClock.uptimeMillis()
                            val minMoveMs = if (latestState.isUdp) 4L else 6L
                            if (now - latestState.lastMoveSentMs >= minMoveMs) {
                                latestState.lastMoveSentMs = now
                                onMove(pt)
                            }
                        }
                        PointerEventType.Scroll -> {
                            val sd = first.scrollDelta
                            val sx = (sd.x * 2f).roundToInt()
                            val sy = (sd.y * 3f).roundToInt()
                            if (sx != 0 || sy != 0) onScroll(pt, sx, sy)
                            first.consume()
                        }
                        PointerEventType.Press, PointerEventType.Release -> {
                            val curMask = (if (ev.buttons.isPrimaryPressed) 1 else 0) or
                                (if (ev.buttons.isTertiaryPressed) 2 else 0) or
                                (if (ev.buttons.isSecondaryPressed) 4 else 0)
                            val prevMask = latestState.mouseBtnMask
                            latestState.mouseBtnMask = curMask
                            val pressedBits = curMask and prevMask.inv()
                            val releasedBits = prevMask and curMask.inv()
                            if ((pressedBits and 1) != 0) onPointerDown(pt, 1)
                            if ((pressedBits and 2) != 0) onPointerDown(pt, 2)
                            if ((pressedBits and 4) != 0) onPointerDown(pt, 3)
                            if ((releasedBits and 1) != 0) onPointerUp(pt, 1)
                            if ((releasedBits and 2) != 0) onPointerUp(pt, 2)
                            if ((releasedBits and 4) != 0) onPointerUp(pt, 3)
                            first.consume()
                        }
                        else -> Unit
                    }
                }
            }
        }
    }

    val gestureModifier = if (!interactive) {
        Modifier
    } else {
        Modifier.pointerInput(Unit) {
            awaitEachGesture {
                val firstDown = awaitFirstDown(requireUnconsumed = false, pass = PointerEventPass.Initial)
                if (firstDown.type == PointerType.Mouse) return@awaitEachGesture
                if (!latestState.hasVideo || latestState.streamW <= 0 || latestState.streamH <= 0) {
                    return@awaitEachGesture
                }
                val vw = size.width.toFloat()
                val vh = size.height.toFloat()
                if (vw <= 1f || vh <= 1f) return@awaitEachGesture

                val downPos = firstDown.position
                val downTimeMs = SystemClock.uptimeMillis()
                // System edge-back gesture gutter (32 dp on left/right edges): NEVER click or move
                // the remote desktop when the user pulls inward from the left/right edge to go Back!
                val edgeBackPx = 32.dp.toPx()
                if (downPos.x < edgeBackPx || downPos.x > (vw - edgeBackPx)) {
                    return@awaitEachGesture
                }
                val seenPointerIds = LinkedHashSet<PointerId>(4)
                seenPointerIds.add(firstDown.id)

                // Detect double-tap-and-drag (tap -> lift -> tap+slide within 280ms holds left mouse button)
                val isDoubleTapDragStart = (downTimeMs - latestState.lastTapMs) < 280L &&
                    latestState.lastTapPt != null

                var movedDist = 0f
                var didSlide = false
                var multiTouch = false
                var multiMovedDist = 0f
                var twoFingerInitSpan = 0f
                var pinchLocked = false
                var didZoomOrScroll = false
                var longPressFired = false
                var liveDragging = false
                var lastDragNorm: NormPoint? = null
                val dragStartNorm: NormPoint? = RemoteInputMath.viewToNorm(
                    downPos.x, downPos.y, vw, vh, latestState.streamW, latestState.streamH,
                    latestState.zoom, latestState.panX, latestState.panY,
                    fillMode = latestState.fillMode,
                )
                var prevPos = downPos
                var scrollAccumX = 0f
                var scrollAccumY = 0f

                while (true) {
                    val event = awaitPointerEvent(PointerEventPass.Initial)
                    for (ch in event.changes) {
                        if (ch.pressed) seenPointerIds.add(ch.id)
                    }
                    val pressed = event.changes.filter { it.pressed }
                    val distinctFingers = seenPointerIds.size

                    if (pressed.isEmpty()) {
                        trackpadGliding = false
                        val durMs = SystemClock.uptimeMillis() - downTimeMs
                        val nowUp = SystemClock.uptimeMillis()
                        val cleanRelease = event.type == PointerEventType.Release &&
                            event.changes.none { it.isConsumed } &&
                            (nowUp - latestState.lastBackGestureMs) >= 400L
                        if (liveDragging) {
                            val endPt = lastDragNorm ?: dragStartNorm
                            if (endPt != null) onPointerUp(endPt, 1)
                            liveDragging = false
                        } else if (!cleanRelease) {
                            // System canceled gesture (e.g. Android edge back / bar swipe) -> zero clicks!
                        } else if (distinctFingers >= 3 && multiMovedDist < 68f && durMs < 560L) {
                            // Reliable staggered-aware 3-finger tap -> Option A Controls Trigger Reveal!
                            latestState.lastTapMs = 0L
                            latestState.lastTapPt = null
                            onThreeFingerTap()
                        } else if (distinctFingers == 2 && !didZoomOrScroll && multiMovedDist < 26f && durMs < 340L) {
                            // Strict 2-finger tap (NEVER when 3rd finger appeared!) -> Right Click!
                            latestState.lastTapMs = 0L
                            latestState.lastTapPt = null
                            val targetPt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                latestState.cursor
                            } else {
                                dragStartNorm
                            }
                            if (targetPt != null) onRightClick(targetPt)
                        } else if (distinctFingers == 1 && !multiTouch && !longPressFired && !didSlide && movedDist < 16f) {
                            // Clean stationary tap ONLY — sliding/gliding NEVER emits a click on lift!
                            val now = SystemClock.uptimeMillis()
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
                        break
                    }

                    if (distinctFingers >= 3 || pressed.size >= 3) {
                        if (liveDragging) {
                            val endPt = lastDragNorm ?: dragStartNorm
                            if (endPt != null) onPointerUp(endPt, 1)
                            liveDragging = false
                        }
                        multiTouch = true
                        trackpadGliding = false
                        val pan = event.calculatePan()
                        multiMovedDist += hypot(pan.x.toDouble(), pan.y.toDouble()).toFloat()
                        event.changes.forEach { it.consume() }
                    } else if (pressed.size == 2) {
                        if (liveDragging) {
                            val endPt = lastDragNorm ?: dragStartNorm
                            if (endPt != null) onPointerUp(endPt, 1)
                            liveDragging = false
                        }
                        multiTouch = true
                        trackpadGliding = false
                        val p0 = pressed[0].position
                        val p1 = pressed[1].position
                        val curSpan = hypot((p0.x - p1.x).toDouble(), (p0.y - p1.y).toDouble()).toFloat()
                        if (twoFingerInitSpan <= 1f && curSpan > 1f) {
                            twoFingerInitSpan = curSpan
                        }
                        val zFactor = event.calculateZoom()
                        val pan = event.calculatePan()
                        multiMovedDist += hypot(pan.x.toDouble(), pan.y.toDouble()).toFloat()
                        if (!pinchLocked && RemoteInputMath.shouldLockPinch(twoFingerInitSpan, curSpan)) {
                            pinchLocked = true
                        }
                        val minZ = RemoteInputMath.minZoomFor(
                            vw, vh, latestState.streamW, latestState.streamH, latestState.fillMode,
                        )
                        if (pinchLocked || (latestState.zoom > 1.04f && multiMovedDist > 10f)) {
                            didZoomOrScroll = true
                            val nextZoom = (latestState.zoom * zFactor).coerceIn(minZ, 3.5f)
                            val (cpx, cpy) = RemoteInputMath.clampPan(
                                latestState.panX + pan.x,
                                latestState.panY + pan.y,
                                vw, vh, latestState.streamW, latestState.streamH, nextZoom,
                                fillMode = latestState.fillMode,
                            )
                            latestState.zoom = nextZoom
                            latestState.panX = cpx
                            latestState.panY = cpy
                            onZoomPanChanged(nextZoom, cpx, cpy)
                        } else if (multiMovedDist > 14f) {
                            scrollAccumX += pan.x
                            scrollAccumY += pan.y
                            val stepPx = 28f
                            val sx = (scrollAccumX / stepPx).toInt()
                            val sy = (scrollAccumY / stepPx).toInt()
                            if (sx != 0 || sy != 0) {
                                didZoomOrScroll = true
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
                    } else if (!multiTouch && distinctFingers == 1) {
                        val cur = pressed.first().position
                        val dx = cur.x - prevPos.x
                        val dy = cur.y - prevPos.y
                        movedDist += hypot(dx.toDouble(), dy.toDouble()).toFloat()
                        prevPos = cur

                        // Long press -> Right Click (when stationary for >= 450ms)
                        val heldMs = SystemClock.uptimeMillis() - downTimeMs
                        if (!longPressFired && !liveDragging && !didSlide && movedDist < 14f && heldMs >= 450L) {
                            longPressFired = true
                            val pt = if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                latestState.cursor
                            } else {
                                dragStartNorm
                            }
                            if (pt != null) onRightClick(pt)
                        }

                        if (movedDist >= 10f && !longPressFired) {
                            didSlide = true
                            if (latestState.mode == RemotePointerMode.TRACKPAD) {
                                // Mouse Move Mode: swipe moves cursor freely (zero click on lift!);
                                // double-tap-and-slide holds left button for clean drag & drop!
                                trackpadGliding = true
                                val nextCur = RemoteInputMath.trackpadStep(
                                    latestState.cursor.x, latestState.cursor.y, dx, dy, vw, vh,
                                )
                                latestState.cursor = nextCur
                                if (isDoubleTapDragStart && !liveDragging) {
                                    liveDragging = true
                                    onPointerDown(latestState.cursor, 1)
                                }
                                lastDragNorm = nextCur
                                val now = SystemClock.uptimeMillis()
                                val minMoveMs = if (latestState.isUdp) 4L else 8L
                                if (now - latestState.lastMoveSentMs >= minMoveMs) {
                                    latestState.lastMoveSentMs = now
                                    onMove(nextCur)
                                }
                            } else if (latestState.zoom > 1.06f) {
                                val (cpx, cpy) = RemoteInputMath.clampPan(
                                    latestState.panX + dx,
                                    latestState.panY + dy,
                                    vw, vh, latestState.streamW, latestState.streamH, latestState.zoom,
                                    fillMode = latestState.fillMode,
                                )
                                onZoomPanChanged(latestState.zoom, cpx, cpy)
                            } else {
                                // Tap Anywhere Mode: sliding moves cursor cleanly WITHOUT clicking on lift;
                                // double-tap-and-slide drags with left button held!
                                val curNorm = RemoteInputMath.viewToNorm(
                                    cur.x, cur.y, vw, vh, latestState.streamW, latestState.streamH,
                                    latestState.zoom, latestState.panX, latestState.panY,
                                    clampToEdges = true, fillMode = latestState.fillMode,
                                )
                                if (curNorm != null) {
                                    if (isDoubleTapDragStart && !liveDragging && dragStartNorm != null) {
                                        liveDragging = true
                                        onPointerDown(dragStartNorm, 1)
                                    }
                                    lastDragNorm = curNorm
                                    val now = SystemClock.uptimeMillis()
                                    val minMoveMs = if (latestState.isUdp) 4L else 8L
                                    if (now - latestState.lastMoveSentMs >= minMoveMs) {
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
            .clipToBounds()
            .onSizeChanged { sz ->
                viewW = sz.width
                viewH = sz.height
            }
            .then(mouseModifier)
            .then(gestureModifier),
    ) {
        // Layer 1: Direct Hardware Composer SurfaceView (full-screen 0-extra-VSync!) or TextureView (Mini PiP)
        if (isHwCodec && attachHwSurface) {
            // Apply pinch zoom directly to the SurfaceView layout rect (not View.scaleX/Y, which Android
            // Hardware Composer ignores on separate SurfaceControl video layers!).
            val zoomedRect = if (viewW > 0 && viewH > 0 && streamW > 0 && streamH > 0) {
                RemoteInputMath.fittedRect(viewW.toFloat(), viewH.toFloat(), streamW, streamH, zoom, 0f, 0f, fillMode)
            } else {
                null
            }
            val tvWidthDp = with(density) { (zoomedRect?.width ?: viewW.toFloat()).coerceAtLeast(1f).toDp() }
            val tvHeightDp = with(density) { (zoomedRect?.height ?: viewH.toFloat()).coerceAtLeast(1f).toDp() }

            if (useDirectSurfaceView) {
                DisposableEffect(hwDecoder, attachHwSurface) {
                    onDispose { hwDecoder.attachSurface(null) }
                }
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .clipToBounds(),
                    contentAlignment = Alignment.Center,
                ) {
                    AndroidView(
                        factory = { ctx ->
                            SurfaceView(ctx).apply {
                                isFocusable = true
                                isFocusableInTouchMode = true
                                if (Build.VERSION.SDK_INT >= 26) {
                                    setOnCapturedPointerListener { _, ev ->
                                        val dx = ev.x.roundToInt()
                                        val dy = ev.y.roundToInt()
                                        val wx = if (ev.actionMasked == MotionEvent.ACTION_SCROLL) {
                                            ev.getAxisValue(MotionEvent.AXIS_HSCROLL).roundToInt()
                                        } else {
                                            0
                                        }
                                        val wy = if (ev.actionMasked == MotionEvent.ACTION_SCROLL) {
                                            ev.getAxisValue(MotionEvent.AXIS_VSCROLL).roundToInt()
                                        } else {
                                            0
                                        }
                                        val bs = ev.buttonState
                                        val bmask = (if ((bs and MotionEvent.BUTTON_PRIMARY) != 0) 1 else 0) or
                                            (if ((bs and MotionEvent.BUTTON_TERTIARY) != 0) 2 else 0) or
                                            (if ((bs and MotionEvent.BUTTON_SECONDARY) != 0) 4 else 0) or
                                            (if ((bs and MotionEvent.BUTTON_BACK) != 0) 8 else 0) or
                                            (if ((bs and MotionEvent.BUTTON_FORWARD) != 0) 16 else 0)
                                        onGameRelMouse(dx, dy, wx, wy, bmask)
                                        true
                                    }
                                }
                                holder.addCallback(object : SurfaceHolder.Callback {
                                    override fun surfaceCreated(holder: SurfaceHolder) {
                                        hwDecoder.attachSurface(holder.surface)
                                    }

                                    override fun surfaceChanged(holder: SurfaceHolder, format: Int, width: Int, height: Int) {
                                        hwDecoder.attachSurface(holder.surface)
                                    }

                                    override fun surfaceDestroyed(holder: SurfaceHolder) {
                                        hwDecoder.attachSurface(null)
                                    }
                                })
                            }
                        },
                        update = { sv ->
                            sv.scaleX = 1f
                            sv.scaleY = 1f
                            sv.translationX = panX
                            sv.translationY = panY
                            if (Build.VERSION.SDK_INT >= 26) {
                                if (fpsPointerLocked && !sv.hasPointerCapture()) {
                                    sv.requestFocus()
                                    sv.requestPointerCapture()
                                } else if (!fpsPointerLocked && sv.hasPointerCapture()) {
                                    sv.releasePointerCapture()
                                }
                            }
                        },
                        // requiredSize prevents Compose from clamping Fill/zoomed video back to 100%
                        // and physically resizes the Hardware Composer SurfaceControl at 120/144 Hz!
                        modifier = Modifier.requiredSize(tvWidthDp, tvHeightDp),
                    )
                }
            } else {
                var ownedSurface by remember { mutableStateOf<Surface?>(null) }
                DisposableEffect(hwDecoder, attachHwSurface) {
                    onDispose {
                        hwDecoder.attachSurface(null)
                        ownedSurface?.release()
                        ownedSurface = null
                    }
                }
                Box(
                    modifier = Modifier
                        .fillMaxSize()
                        .clipToBounds(),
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
                            .requiredSize(tvWidthDp, tvHeightDp)
                            .graphicsLayer {
                                scaleX = zoom
                                scaleY = zoom
                                translationX = panX
                                translationY = panY
                            },
                    )
                }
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
                if (!useHwPath) {
                    val jp = jpegSnap
                    if (jp != null) {
                        val rect = RemoteInputMath.fittedRect(
                            size.width, size.height, jp.streamW, jp.streamH, zoom, panX, panY, fillMode,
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

                // 144 Hz Client-Side Native Vector Cursor in Mouse Move mode (0 ms local glide latency!)
                if (pointerMode == RemotePointerMode.TRACKPAD && streamW > 0 && streamH > 0) {
                    val pos = RemoteInputMath.normToView(
                        virtualCursor.x, virtualCursor.y, size.width, size.height,
                        streamW, streamH, zoom, panX, panY, fillMode,
                    )
                    if (pos != null) {
                        val tipX = pos.first
                        val tipY = pos.second
                        val s = 1.dp.toPx()
                        val arrow = Path().apply {
                            moveTo(tipX, tipY)
                            lineTo(tipX, tipY + 17.5f * s)
                            lineTo(tipX + 4.4f * s, tipY + 13.6f * s)
                            lineTo(tipX + 7.6f * s, tipY + 20.0f * s)
                            lineTo(tipX + 10.2f * s, tipY + 18.8f * s)
                            lineTo(tipX + 7.1f * s, tipY + 12.5f * s)
                            lineTo(tipX + 12.5f * s, tipY + 12.3f * s)
                            close()
                        }
                        if (trackpadGliding) {
                            drawCircle(
                                color = c.accent.copy(alpha = 0.28f),
                                radius = 11f * s,
                                center = Offset(tipX, tipY),
                            )
                        }
                        drawPath(arrow, color = Color(0xFF0A0B0F), style = Stroke(width = 2.6f * s))
                        drawPath(arrow, color = Color.White, style = Fill)
                    }
                }

                val rp = tapRipple
                val prog = rippleProgress.value
                if (rp != null && prog < 0.99f && streamW > 0 && streamH > 0) {
                    val pos = RemoteInputMath.normToView(
                        rp.xNorm, rp.yNorm, size.width, size.height,
                        streamW, streamH, zoom, panX, panY, fillMode,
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

        // Layer 3: Compact telemetry badge ONLY when user deliberately revealed controls via 3-finger tap
        AnimatedVisibility(
            visible = showTelemetryBadge && !showDebugHud,
            enter = fadeIn(tween(if (reduceMotion) 60 else 160)),
            exit = fadeOut(tween(if (reduceMotion) 60 else 140)),
            modifier = Modifier
                .align(Alignment.TopStart)
                .statusBarsPadding()
                .padding(start = 16.dp, top = 62.dp),
        ) {
            Surface(
                onClick = onRequestKeyframe,
                shape = CircleShape,
                color = Color(0xCC101118),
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
                    val lane = when {
                        isUdpActive && isDirectLanUdp -> "LAN-UDP"
                        isUdpActive -> "UDP"
                        else -> "TCP"
                    }
                    val hudText = if (useHwPath && hwSnap != null) {
                        val s = hwSnap!!
                        val cname = VwpProtocol.screenCodecName(s.codec)
                        val fps = s.fps.roundToInt().coerceAtLeast(0)
                        val mbps = (s.kbPerSec * 8f) / 1000f
                        "$cname · $lane · $fps fps · ${rttMs.toInt()} ms · ${"%.1f".format(mbps)} Mbps"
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
        }

        // Layer 4: Pro Click-Through Performance Debug HUD (Moonlight-style, zero touch interception!)
        if (showDebugHud) {
            LivePerformanceDebugHud(
                hwSnap = hwSnap,
                jpegSnap = jpegSnap,
                negotiatedCodec = negotiatedCodec,
                isUdpActive = isUdpActive,
                isDirectLanUdp = isDirectLanUdp,
                tcpRttMs = rttMs,
                liveConfig = liveConfig,
                udpTelemetryProvider = udpTelemetryProvider,
                modifier = Modifier
                    .align(Alignment.TopStart)
                    .statusBarsPadding()
                    .padding(start = 14.dp, top = if (showTelemetryBadge) 60.dp else 10.dp),
            )
        }
    }
}

/**
 * Click-through translucent performance overlay showing exact real-time pipeline latency
 * (Encode + Net + Decode), FPS vs Target, Live Mbps vs Cap, FEC recoveries, Drops, and IDRs.
 * Refreshes UDP stats at 4 Hz with ZERO pointer interception!
 */
@Composable
private fun LivePerformanceDebugHud(
    hwSnap: HwVideoTelemetry?,
    jpegSnap: ScreenFrameSnap?,
    negotiatedCodec: Int,
    isUdpActive: Boolean,
    isDirectLanUdp: Boolean,
    tcpRttMs: Double,
    liveConfig: LiveStreamConfig,
    udpTelemetryProvider: () -> dev.rosie.android.net.UdpMediaTelemetry,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    var udpStats by remember { mutableStateOf(udpTelemetryProvider()) }
    LaunchedEffect(isUdpActive) {
        while (true) {
            udpStats = udpTelemetryProvider()
            delay(250L)
        }
    }

    val basePath = when {
        isUdpActive && udpStats.transportTier == dev.rosie.android.core.UdpPathTier.USB -> "USB-UDP"
        isUdpActive && (isDirectLanUdp || udpStats.transportTier == dev.rosie.android.core.UdpPathTier.LAN) -> "LAN-UDP"
        isUdpActive -> "TS-UDP"
        else -> "TCP"
    }
    val profTag = if (liveConfig.netProfile != StreamNetProfile.LAN) "·${liveConfig.netProfile.badge}" else ""
    val extTag = if (liveConfig.displayMode != StreamDisplayMode.MIRROR_AUTO) "·2nd" else ""
    val mtuTag = if (isUdpActive && udpStats.mtuChunk > 0) "·${udpStats.mtuChunk}B" else ""
    val pathLabel = "$basePath$profTag$extTag$mtuTag"
    val pathTint = when {
        isUdpActive && udpStats.transportTier == dev.rosie.android.core.UdpPathTier.USB -> c.sage
        isUdpActive && isDirectLanUdp -> c.sage
        isUdpActive -> c.accent
        else -> c.amber
    }

    val netRttMs = if (isUdpActive && udpStats.udpRttMs > 0.05f) udpStats.udpRttMs else tcpRttMs.toFloat().coerceAtLeast(0f)
    val oneWayNetMs = netRttMs * 0.5f
    val bitTag = if (liveConfig.hdr10Bit) "10b" else "8b"

    val line1: String
    val line2: String
    val line3: String

    if (hwSnap != null) {
        val cname = VwpProtocol.screenCodecName(hwSnap.codec)
        val liveMbps = (hwSnap.kbPerSec * 8f) / 1000f
        val estTotalMs = hwSnap.encodeMs + oneWayNetMs + hwSnap.decodeMs
        val capShort = BitrateSliderCurve.formatMbps(liveConfig.maxBitrateMbps).replace(" Mbps", "M")
        val brTag = if (liveConfig.autoBitrate) "${"%.1f".format(liveMbps)}M (Auto≤$capShort)" else "${"%.1f".format(liveMbps)}M (Fix $capShort)"
        val decShort = HardwareVideoDecoder.shortDecoderLabel(hwSnap.decoderName)
        val retxTag = if (udpStats.retxRequestedCount > 0L) " · ARQ +${udpStats.retxRequestedCount}" else ""
        line1 = "$cname($bitTag) · ${hwSnap.streamW}×${hwSnap.streamH} · ${hwSnap.fps.roundToInt()}/${liveConfig.targetFps} fps · $brTag"
        line2 = "Enc ${"%.1f".format(hwSnap.encodeMs)}ms · Net ${"%.1f".format(oneWayNetMs)}ms (±${"%.1f".format(udpStats.udpJitterMs)}) · Dec ${"%.1f".format(hwSnap.decodeMs)}ms · Est ${"%.1f".format(estTotalMs)}ms"
        line3 = "$decShort · FEC +${udpStats.fecRecoveredCount}$retxTag · Drop ${udpStats.droppedFramesCount} · IDR ${hwSnap.idrCount} · Frm ${"%.0f".format(hwSnap.avgFrameKb)}/${"%.0f".format(hwSnap.peakFrameKb)}KB · Q ${hwSnap.queueDepth}"
    } else if (jpegSnap != null) {
        val liveMbps = (jpegSnap.kbPerSec * 8f) / 1000f
        val estTotalMs = jpegSnap.encodeMs + oneWayNetMs + jpegSnap.decodeMs
        line1 = "JPEG · ${jpegSnap.streamW}×${jpegSnap.streamH} · ${jpegSnap.fps.roundToInt()}/${liveConfig.targetFps} fps · ${"%.1f".format(liveMbps)} Mbps"
        line2 = "Enc ${"%.1f".format(jpegSnap.encodeMs)}ms · Net ${"%.1f".format(oneWayNetMs)}ms · Dec ${"%.1f".format(jpegSnap.decodeMs)}ms · Est ${"%.1f".format(estTotalMs)}ms"
        line3 = "FEC +${udpStats.fecRecoveredCount} · Drop ${udpStats.droppedFramesCount} · RTT ${"%.1f".format(netRttMs)}ms"
    } else {
        line1 = "${VwpProtocol.screenCodecName(negotiatedCodec)} · Connecting · Target ${liveConfig.targetFps} fps"
        line2 = "RTT ${"%.1f".format(netRttMs)}ms · Cap ${BitrateSliderCurve.formatMbps(liveConfig.maxBitrateMbps)}"
        line3 = "FEC +${udpStats.fecRecoveredCount} · Drop ${udpStats.droppedFramesCount}"
    }

    Column(
        modifier = modifier
            .clip(RoundedCornerShape(12.dp))
            .background(Color(0xC8090B10))
            .padding(horizontal = 10.dp, vertical = 7.dp),
        verticalArrangement = Arrangement.spacedBy(2.dp),
    ) {
        Row(
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            Box(
                modifier = Modifier
                    .size(6.dp)
                    .clip(CircleShape)
                    .background(pathTint),
            )
            Text(
                text = "$pathLabel · $line1",
                style = RosieType.MonoCaption,
                color = c.inkPrimary,
                maxLines = 1,
            )
        }
        Text(
            text = line2,
            style = RosieType.MonoCaption,
            color = c.inkSecondary,
            maxLines = 1,
        )
        Text(
            text = line3,
            style = RosieType.MonoCaption,
            color = c.inkMuted,
            maxLines = 1,
        )
    }
}

@Composable
private fun LiveStreamSettingsDialog(
    currentConfig: LiveStreamConfig,
    currentCodec: ScreenCodecChoice,
    negotiatedCodec: Int,
    debugHudEnabled: Boolean,
    hello: VwpProtocol.HelloMsg?,
    onDismiss: () -> Unit,
    onToggleDebugHud: (Boolean) -> Unit,
    onApply: (LiveStreamConfig, ScreenCodecChoice) -> Unit,
) {
    val c = LocalRosieColors.current
    var resCap by remember(currentConfig) { mutableStateOf(currentConfig.resCap) }
    var targetFps by remember(currentConfig) { mutableIntStateOf(currentConfig.targetFps) }
    var autoBitrate by remember(currentConfig) { mutableStateOf(currentConfig.autoBitrate) }
    var minMbps by remember(currentConfig) { mutableFloatStateOf(currentConfig.minBitrateMbps) }
    var maxMbps by remember(currentConfig) { mutableFloatStateOf(currentConfig.maxBitrateMbps) }
    var scaleMode by remember(currentConfig) { mutableStateOf(currentConfig.scaleMode) }
    var hdr10Bit by remember(currentConfig) { mutableStateOf(currentConfig.hdr10Bit) }
    var keepScreenAwake by remember(currentConfig) { mutableStateOf(currentConfig.keepScreenAwake) }
    var matchDeviceAspect by remember(currentConfig) { mutableStateOf(currentConfig.matchDeviceAspect) }
    var netProfile by remember(currentConfig) { mutableStateOf(currentConfig.netProfile) }
    var displayMode by remember(currentConfig) { mutableStateOf(currentConfig.displayMode) }
    var framePacingMode by remember(currentConfig) { mutableStateOf(currentConfig.framePacingMode) }
    var multiSliceEncode by remember(currentConfig) { mutableStateOf(currentConfig.multiSliceEncode) }
    var chroma444 by remember(currentConfig) { mutableStateOf(currentConfig.chroma444) }
    var codecChoice by remember(currentCodec) { mutableStateOf(currentCodec) }

    val fpsChoices = listOf(30, 60, 90, 120)
    val fpsIdx = fpsChoices.indexOfFirst { it == targetFps }.let { if (it >= 0) it else 1 }
    val resChoices = StreamResCap.entries
    val scaleChoices = StreamScaleMode.entries
    val netProfileChoices = StreamNetProfile.entries
    val displayModeChoices = StreamDisplayMode.entries
    val pacingChoices = FramePacingMode.entries
    val codecChoices = ScreenCodecChoice.entries.filter { ch ->
        when (ch) {
            ScreenCodecChoice.AUTO, ScreenCodecChoice.JPEG -> true
            ScreenCodecChoice.AV1 -> hello?.hasExtCap(VwpProtocol.EXT_CAP_AV1) != false
            ScreenCodecChoice.HEVC -> hello?.hasExtCap(VwpProtocol.EXT_CAP_HEVC) != false
            ScreenCodecChoice.H264 -> hello?.hasExtCap(VwpProtocol.EXT_CAP_H264) != false
        }
    }
    val codecIdx = codecChoices.indexOf(codecChoice).coerceAtLeast(0)

    RosieModalDialog(
        title = "Live Stream Tuning",
        subtitle = "Active codec: ${VwpProtocol.screenCodecName(negotiatedCodec)} · Applies live immediately",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Apply",
                onClick = {
                    val cfg = LiveStreamConfig(
                        resCap = resCap,
                        targetFps = targetFps,
                        autoBitrate = autoBitrate,
                        minBitrateMbps = minMbps,
                        maxBitrateMbps = maxMbps,
                        scaleMode = scaleMode,
                        hdr10Bit = hdr10Bit,
                        keepScreenAwake = keepScreenAwake,
                        matchDeviceAspect = matchDeviceAspect,
                        netProfile = netProfile,
                        displayMode = displayMode,
                        framePacingMode = framePacingMode,
                        multiSliceEncode = multiSliceEncode,
                        chroma444 = chroma444,
                    ).normalized()
                    onApply(cfg, codecChoice)
                },
            )
        },
    ) {
        Column(verticalArrangement = Arrangement.spacedBy(16.dp)) {
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Resolution", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                RosieSegmentedPill(
                    labels = resChoices.map { it.label },
                    selectedIndex = resChoices.indexOf(resCap).coerceAtLeast(0),
                    onSelect = { idx -> resCap = resChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Frame Rate (FPS)", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                RosieSegmentedPill(
                    labels = fpsChoices.map { "$it" },
                    selectedIndex = fpsIdx,
                    onSelect = { idx -> targetFps = fpsChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Hardware Codec", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                RosieSegmentedPill(
                    labels = codecChoices.map { it.label },
                    selectedIndex = codecIdx,
                    onSelect = { idx -> codecChoice = codecChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Network Profile", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                Text(
                    text = netProfile.subtitle,
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                )
                RosieSegmentedPill(
                    labels = netProfileChoices.map { it.label },
                    selectedIndex = netProfileChoices.indexOf(netProfile).coerceAtLeast(0),
                    onSelect = { idx -> netProfile = netProfileChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Monitor Mode", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                Text(
                    text = displayMode.subtitle,
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                )
                RosieSegmentedPill(
                    labels = displayModeChoices.map { it.label },
                    selectedIndex = displayModeChoices.indexOf(displayMode).coerceAtLeast(0),
                    onSelect = { idx -> displayMode = displayModeChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Adaptive Bitrate Range", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = if (autoBitrate) "Adapts smoothly between min and max Mbps on latency" else "Locks fixed target quality at max Mbps",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = autoBitrate,
                    onCheckedChange = { autoBitrate = it },
                )
            }

            if (autoBitrate) {
                RosieContinuousSlider(
                    label = "Minimum Bitrate",
                    valueText = BitrateSliderCurve.formatMbps(minMbps.coerceAtMost(maxMbps)),
                    value = BitrateSliderCurve.mbpsToSlider(minMbps.coerceAtMost(maxMbps)),
                    range = 0f..1f,
                    onValueChange = { t ->
                        minMbps = BitrateSliderCurve.sliderToMbps(t).coerceIn(BitrateSliderCurve.MIN_MBPS, maxMbps)
                    },
                    hapticTicks = 28,
                )
            }

            RosieContinuousSlider(
                label = if (autoBitrate) "Maximum Bitrate (up to 500 Mbps)" else "Target Bitrate (up to 500 Mbps)",
                valueText = BitrateSliderCurve.formatMbps(maxMbps),
                value = BitrateSliderCurve.mbpsToSlider(maxMbps),
                range = 0f..1f,
                onValueChange = { t ->
                    maxMbps = BitrateSliderCurve.sliderToMbps(t).coerceIn(1.0f, BitrateSliderCurve.MAX_MBPS)
                    if (minMbps > maxMbps) minMbps = maxMbps
                },
                hapticTicks = 36,
            )

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Performance Debug HUD", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Click-through live FPS, Enc/Net/Dec latency, bitrate, FEC & drop overlay",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = debugHudEnabled,
                    onCheckedChange = onToggleDebugHud,
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Display Scaling", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                Text(
                    text = if (scaleMode == StreamScaleMode.FIT) {
                        "Shows the full desktop aspect ratio with zero cropping"
                    } else {
                        "Fills your tablet screen edge-to-edge (pinch out anytime to see edges)"
                    },
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                )
                RosieSegmentedPill(
                    labels = scaleChoices.map { it.label },
                    selectedIndex = scaleChoices.indexOf(scaleMode).coerceAtLeast(0),
                    onSelect = { idx -> scaleMode = scaleChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "10-bit Color (P010)", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Smoother dark-UI gradients on AV1 / HEVC Main10 (auto-falls back to 8-bit)",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = hdr10Bit,
                    onCheckedChange = { hdr10Bit = it },
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Keep Screen Awake", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Prevents tablet/phone display sleep while watching video or gaming",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = keepScreenAwake,
                    onCheckedChange = { keepScreenAwake = it },
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Match Tablet Aspect", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Virtual display adapts to your device aspect ratio (0 black bars, 0 crop)",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = matchDeviceAspect,
                    onCheckedChange = { matchDeviceAspect = it },
                )
            }

            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                Text(text = "Frame Pacing", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                Text(
                    text = framePacingMode.subtitle,
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                )
                RosieSegmentedPill(
                    labels = pacingChoices.map { it.label },
                    selectedIndex = pacingChoices.indexOf(framePacingMode).coerceAtLeast(0),
                    onSelect = { idx -> framePacingMode = pacingChoices[idx] },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Multi-Slice Parallel Decode", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Encodes 4 parallel slices per frame for faster VPU decode (turn OFF if older device stutters)",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = multiSliceEncode,
                    onCheckedChange = { multiSliceEncode = it },
                )
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = "Crisp Text (4:4:4 Chroma)", style = RosieType.RowTitleMedium, color = c.inkPrimary)
                    Text(
                        text = "Razor-sharp small IDE/terminal text on 2nd monitor (auto-falls back to 4:2:0 if unsupported)",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                }
                Spacer(Modifier.width(12.dp))
                RosieSwitch(
                    checked = chroma444,
                    onCheckedChange = { chroma444 = it },
                )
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

private tailrec fun Context.findHostActivity(): Activity? = when (this) {
    is Activity -> this
    is ContextWrapper -> baseContext.findHostActivity()
    else -> null
}
