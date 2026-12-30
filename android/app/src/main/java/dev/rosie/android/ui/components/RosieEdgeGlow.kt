package dev.rosie.android.ui.components

import android.os.Build
import androidx.compose.foundation.Canvas
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ShaderBrush
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.ui.RosiePalettes
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import kotlin.math.PI
import kotlin.math.sin

private class HorizonAudioState {
    val lock = Any()
    val targetBands = FloatArray(5)
    var targetLevel = 0f
    // Two-stage critically damped smoothing (stage1 -> smooth) so audio swells calmly like silk water
    val stage1Bands = FloatArray(5)
    val smoothBands = FloatArray(5)
    var stage1Level = 0f
    var smoothLevel = 0f
    var smoothBias = 0f
    // Continuously damped overall horizon alpha so starting/stopping speech or leaving Live blends silkily!
    var smoothAlpha = 0f
}

/**
 * Calm Dual-Stream Stacked Audio-Reactive Fluid Silk Horizon (120/144 Hz Pure GPU).
 *
 *  - Two counter-flowing fluid silk streams stacked smoothly with crisp-velvet attack + serene release
 *  - Continuously blends opacity (`smoothAlpha`) when speech starts/ends or when transitioning screens,
 *    and detaches the frame clock cleanly (`0%` idle CPU/GPU) once faded completely to zero!
 *  - `speakerBias`: `-1f` when the USER is speaking (swells & shines left-to-center bass/mid stream),
 *    `+1f` when ROSIE is speaking (swells & shines center-to-right mid/high stream), `0f` when idle
 *  - Zero Compose recompositions (reads audio & clock strictly inside GPU draw scope)
 */
@Composable
fun RosieBottomEdgeGlow(
    paletteName: String,
    intensity: Float,
    active: Boolean,
    modifier: Modifier = Modifier,
    customRevision: Int = 0,
    peakScale: Float = 0.28f,
    audioBus: MascotAudioBus? = null,
    speakerBias: Float = 0f,
) {
    val reduceMotion = LocalRosieReduceMotion.current
    val clamped = intensity.coerceIn(0f, 1.5f)
    val wantVisible = active && clamped > 0.04f
    val targetAlpha = if (wantVisible) (peakScale * clamped).coerceIn(0.06f, 0.52f) else 0f

    val latestWantVisible by rememberUpdatedState(wantVisible)
    val latestTargetAlpha by rememberUpdatedState(targetAlpha)
    val latestBias by rememberUpdatedState(speakerBias.coerceIn(-1f, 1f))
    val latestReduceMotion by rememberUpdatedState(reduceMotion)

    val audio = remember { HorizonAudioState() }
    var loopAlive by remember { mutableStateOf(wantVisible) }
    if (wantVisible && !loopAlive) {
        loopAlive = true
    }
    if (!loopAlive) return

    val colors = remember(paletteName, customRevision) {
        val raw = RosiePalettes.colors(paletteName)
        Triple(Color(raw[0]), Color(raw[1]), Color(raw[2]))
    }
    val shaderPair = remember {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            val s = RosieGpuShaders.createFluidFrequencyShader()
            Pair(s, ShaderBrush(s))
        } else null
    }
    val timeState = remember { mutableFloatStateOf(0f) }

    DisposableEffect(audioBus, wantVisible) {
        val unsub = if (audioBus != null && wantVisible) {
            audioBus.subscribe { frame: MascotAudioFrame ->
                synchronized(audio.lock) {
                    audio.targetLevel = frame.voiceLevel.toFloat().coerceIn(0f, 1f)
                    for (i in 0 until 5) {
                        audio.targetBands[i] = frame.bandEnergy[i].toFloat().coerceIn(0f, 1f)
                    }
                }
            }
        } else null
        onDispose { unsub?.invoke() }
    }

    LaunchedEffect(loopAlive) {
        var lastNs = 0L
        while (loopAlive) {
            withFrameNanos { now ->
                if (lastNs > 0L) {
                    val dt = ((now - lastNs) / 1_000_000_000f).coerceIn(0.001f, 0.05f)
                    val reduced = latestReduceMotion
                    synchronized(audio.lock) {
                        val lvA = if (audio.targetLevel > audio.stage1Level) 8.4f else 2.8f
                        audio.stage1Level += (audio.targetLevel - audio.stage1Level) * (dt * lvA).coerceAtMost(1f)
                        audio.smoothLevel += (audio.stage1Level - audio.smoothLevel) * (dt * 6.2f).coerceAtMost(1f)

                        for (i in 0 until 5) {
                            val tgt = audio.targetBands[i]
                            val r1 = if (tgt > audio.stage1Bands[i]) 9.2f else 3.0f
                            audio.stage1Bands[i] += (tgt - audio.stage1Bands[i]) * (dt * r1).coerceAtMost(1f)
                            audio.smoothBands[i] += (audio.stage1Bands[i] - audio.smoothBands[i]) * (dt * 6.6f).coerceAtMost(1f)
                            audio.targetBands[i] = (audio.targetBands[i] - dt * 1.6f).coerceAtLeast(0f)
                        }
                        audio.targetLevel = (audio.targetLevel - dt * 1.5f).coerceAtLeast(0f)
                        audio.smoothBias += (latestBias - audio.smoothBias) * (dt * 3.4f).coerceAtMost(1f)

                        val alphaTarget = latestTargetAlpha
                        val alphaRate = when {
                            reduced -> 14f
                            alphaTarget > audio.smoothAlpha -> 4.6f
                            else -> 3.2f
                        }
                        audio.smoothAlpha += (alphaTarget - audio.smoothAlpha) * (dt * alphaRate).coerceAtMost(1f)
                    }
                    val speed = if (reduced) 0.25f else 1f
                    timeState.floatValue = (timeState.floatValue + dt * speed) % (200f * PI.toFloat())
                    if (!latestWantVisible && audio.smoothAlpha < 0.004f) {
                        audio.smoothAlpha = 0f
                        loopAlive = false
                    }
                }
                lastNs = now
            }
        }
    }

    Canvas(modifier = modifier) {
        val w = size.width
        val h = size.height
        val alpha = audio.smoothAlpha
        if (w <= 2f || h <= 2f || alpha <= 0.003f) return@Canvas

        val t = timeState.floatValue
        val lvl = audio.smoothLevel
        val bias = audio.smoothBias
        val b0 = audio.smoothBands[0]
        val b1 = audio.smoothBands[1]
        val b2 = audio.smoothBands[2]
        val b3 = audio.smoothBands[3]
        val b4 = audio.smoothBands[4]

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && shaderPair != null) {
            val (shader, brush) = shaderPair
            shader.setFloatUniform("uRes", w, h)
            shader.setFloatUniform("uTime", t)
            shader.setFloatUniform("uC0", colors.first.red, colors.first.green, colors.first.blue)
            shader.setFloatUniform("uC1", colors.second.red, colors.second.green, colors.second.blue)
            shader.setFloatUniform("uC2", colors.third.red, colors.third.green, colors.third.blue)
            shader.setFloatUniform("uAlpha", alpha)
            shader.setFloatUniform("uLevel", lvl)
            shader.setFloatUniform("uSourceBias", bias)
            shader.setFloatUniform("uB0", b0)
            shader.setFloatUniform("uB1", b1)
            shader.setFloatUniform("uB2", b2)
            shader.setFloatUniform("uB3", b3)
            shader.setFloatUniform("uB4", b4)
            drawRect(brush = brush)
        } else {
            val baseY = h * 1.05f
            val bands = floatArrayOf(b0, b1, b2, b3, b4)
            val cols = arrayOf(colors.first, colors.second, colors.third, colors.second, colors.first)
            for (i in 0 until 5) {
                val frac = 0.16f + i * 0.17f
                val drift = sin(t * (0.35f + i * 0.06f) + i) * 0.05f
                val cx = w * (frac + drift)
                val cy = baseY - h * (0.04f + bands[i] * 0.24f + lvl * 0.06f)
                val r = w * (0.32f + bands[i] * 0.16f)
                val a = (alpha * (0.58f + bands[i] * 0.55f)).coerceIn(0f, 0.62f)
                drawCircle(
                    brush = Brush.radialGradient(
                        colors = listOf(cols[i].copy(alpha = a), Color.Transparent),
                        center = Offset(cx, cy),
                        radius = r,
                    ),
                    radius = r,
                    center = Offset(cx, cy),
                )
            }
        }
    }
}
