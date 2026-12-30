package dev.rosie.android.ui.components

import android.graphics.Color as AndroidColor
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableLongStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.drawscope.drawIntoCanvas
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.compose.LocalLifecycleOwner
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotInput
import dev.rosie.android.mascot.MascotPersonality
import dev.rosie.android.mascot.MascotPose
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotEngine
import dev.rosie.android.mascot.RosieMascotRenderer
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosiePalettes
import java.util.concurrent.CopyOnWriteArrayList
import kotlin.math.min

/**
 * Direct audio-frame bus feeding 45 Hz Goertzel 5-band voice energy straight into the active
 * Wild Rose mascot without triggering a single Jetpack Compose recomposition.
 */
class MascotAudioBus {
    private val listeners = CopyOnWriteArrayList<(MascotAudioFrame) -> Unit>()

    fun subscribe(listener: (MascotAudioFrame) -> Unit): () -> Unit {
        listeners.addIfAbsent(listener)
        return { listeners.remove(listener) }
    }

    fun dispatch(frame: MascotAudioFrame) {
        for (l in listeners) l(frame)
    }
}

private class NativeMascotHolder {
    val engine = RosieMascotEngine()
    val renderer = RosieMascotRenderer()
    val input = MascotInput()
    val pose = MascotPose()
    val audioLock = Any()
    val pendingAudio = MascotAudioFrame()
    var hasPendingAudio = false
    var lastFrameNanos = 0L

    init {
        // Step one initial idle frame immediately so even the very first draw pass renders full petals
        engine.step(input, 0.016, pose)
    }
}

/**
 * Pure Native Jetpack Compose 120 Hz Living Wild-Rose Mascot Canvas.
 *
 * ZERO `AndroidView` interop, ZERO ViewTree bridging, ZERO per-frame Compose recomposition:
 *  - Drives `RosieMascotEngine` + `RosieMascotRenderer` directly inside Compose's hardware GPU draw phase
 *  - `frameNanos` state is read ONLY inside `Canvas { ... }` -> layout & composition are completely skipped
 *  - Always visible across drawers, headers, chat, voice live, meetings, and tablets
 *  - Automatically stops its frame clock when `active == false` or app pauses (0% idle CPU)
 */
@Composable
fun RosieMascotHost(
    state: MascotState,
    paletteName: String,
    modifier: Modifier = Modifier,
    personality: String = "playful",
    colorMode: String = "theme",
    privacyHalo: Int = VwpProtocol.HALO_OWNER,
    drawHalo: Boolean = true,
    haloAlpha: Float = 0.30f,
    radiusFraction: Float = 0.38f,
    active: Boolean = true,
    audioBus: MascotAudioBus? = null,
    listenToAudio: Boolean = false,
    onTap: (() -> Unit)? = null,
) {
    val lifecycleOwner = LocalLifecycleOwner.current
    var resumed by remember { mutableStateOf(true) }
    val holder = remember { NativeMascotHolder() }
    val frameTick = remember { mutableLongStateOf(0L) }

    val latestState by rememberUpdatedState(state)
    val latestPalette by rememberUpdatedState(paletteName)
    val latestPersonality by rememberUpdatedState(personality)
    val latestColorMode by rememberUpdatedState(colorMode)
    val latestHalo by rememberUpdatedState(privacyHalo)
    val latestDrawHalo by rememberUpdatedState(drawHalo)
    val latestHaloAlpha by rememberUpdatedState(haloAlpha)
    val latestRadiusFrac by rememberUpdatedState(radiusFraction)
    val latestOnTap by rememberUpdatedState(onTap)

    DisposableEffect(lifecycleOwner) {
        val observer = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> resumed = true
                Lifecycle.Event.ON_PAUSE, Lifecycle.Event.ON_STOP -> resumed = false
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(observer)
        onDispose { lifecycleOwner.lifecycle.removeObserver(observer) }
    }

    val shouldAnimate = active && resumed

    DisposableEffect(audioBus, listenToAudio, shouldAnimate) {
        val unsub = if (audioBus != null && listenToAudio && shouldAnimate) {
            audioBus.subscribe { frame ->
                synchronized(holder.audioLock) {
                    holder.pendingAudio.copyFrom(frame)
                    holder.hasPendingAudio = true
                }
            }
        } else {
            null
        }
        onDispose { unsub?.invoke() }
    }

    LaunchedEffect(shouldAnimate) {
        if (!shouldAnimate) return@LaunchedEffect
        holder.lastFrameNanos = 0L
        while (true) {
            withFrameNanos { now ->
                val dt = if (holder.lastFrameNanos > 0L) {
                    ((now - holder.lastFrameNanos) / 1_000_000_000.0).coerceIn(0.001, 0.033)
                } else {
                    0.016
                }
                holder.lastFrameNanos = now

                holder.input.state = latestState
                holder.input.personality = if (latestPersonality.equals("calm", ignoreCase = true)) {
                    MascotPersonality.CALM
                } else {
                    MascotPersonality.PLAYFUL
                }
                synchronized(holder.audioLock) {
                    if (holder.hasPendingAudio) {
                        holder.input.applyAudio(holder.pendingAudio)
                        holder.hasPendingAudio = false
                    }
                }
                holder.engine.step(holder.input, dt, holder.pose)
                // Only invalidates the Canvas draw phase (ZERO recomposition!)
                frameTick.longValue = now
            }
        }
    }

    val tapMod = if (onTap != null) {
        modifier.pointerInput(holder) {
            detectTapGestures(
                onDoubleTap = { holder.engine.triggerBlink(doubleBlink = true) },
                onTap = {
                    holder.engine.jiggleKick(0.75)
                    latestOnTap?.invoke()
                },
            )
        }
    } else {
        modifier
    }

    Canvas(modifier = tapMod) {
        // Read `frameTick.longValue` ONLY in draw phase so Compose never recomposes at 120 Hz
        @Suppress("UNUSED_VARIABLE")
        val tick = frameTick.longValue
        val w = size.width
        val h = size.height
        if (w <= 2f || h <= 2f) return@Canvas

        val accentColor = when (latestHalo) {
            VwpProtocol.HALO_INCOGNITO -> AndroidColor.rgb(164, 134, 248)
            VwpProtocol.HALO_LOCKED -> AndroidColor.rgb(239, 98, 108)
            VwpProtocol.HALO_APPROVAL -> AndroidColor.rgb(242, 168, 66)
            else -> when (latestColorMode.lowercase()) {
                "rose" -> AndroidColor.rgb(227, 87, 110)
                "ink" -> AndroidColor.rgb(242, 245, 250)
                else -> RosiePalettes.primaryMascotColor(latestPalette)
            }
        }

        val radius = min(w, h) * latestRadiusFrac
        drawIntoCanvas { canvas ->
            holder.renderer.draw(
                canvas = canvas.nativeCanvas,
                cx = w * 0.5f,
                cy = h * 0.5f,
                radius = radius,
                pose = holder.pose,
                accentColorOpt = accentColor,
                useAccent = true,
                drawHalo = latestDrawHalo,
                haloAlpha = latestHaloAlpha,
            )
        }
    }
}
