package dev.rosie.android.ui.components

import android.graphics.RuntimeShader
import android.os.Build
import androidx.annotation.RequiresApi
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxScope
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.drawBehind
import androidx.compose.ui.geometry.CornerRadius
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.ShaderBrush
import androidx.compose.ui.input.pointer.PointerEventPass
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import dev.rosie.android.ui.RosiePalettes
import kotlin.math.cos
import kotlin.math.sin

/**
 * Unified Zero-Border GPU Surface & Calm Dual-Stream Fluid Shader Engine for Rosie Mobile.
 *
 * Strict Engineering & Design Invariants:
 *  - ZERO borders, ZERO outlines, ZERO stroked rings anywhere!
 *  - True GPU-driven AGSL `RuntimeShader` (API 33+) with zero loops, zero texture fetches,
 *    1-LSB triangular dithering, and cached `ShaderBrush` (zero per-frame allocs).
 *  - Fast pure-GPU `Brush` fallback for Android 10–12 (API 29–32).
 *  - ZERO Compose recompositions: all animation & audio uniforms are read ONLY in draw phase.
 */
object RosieGpuShaders {

    /**
     * Deep volumetric smoked-obsidian silk surface (NO borders, NO loud neon rainbow).
     */
    const val SILK_SURFACE_AGSL = """
        uniform float2 uRes;
        uniform float  uTime;
        uniform float3 uBase;
        uniform float3 uC0;
        uniform float3 uC1;
        uniform float3 uC2;
        uniform float2 uTouch;
        uniform float  uTouchEnergy;
        uniform float  uTintStrength;

        half4 main(float2 fragCoord) {
            float2 uv = fragCoord / max(uRes, float2(1.0));

            float w1 = sin(uv.x * 2.1 + uTime * 0.28 + cos(uv.y * 1.9 - uTime * 0.21) * 0.65);
            float w2 = cos(uv.y * 2.4 - uTime * 0.24 + sin(uv.x * 1.7 + uTime * 0.19) * 0.55);
            float silk = 0.5 + 0.5 * (w1 * 0.58 + w2 * 0.42);

            // Smooth cosine 3-color harmony (zero harsh transitions)
            float p = (uv.x * 0.36 + uv.y * 0.28 + silk * 0.22 - uTime * 0.035) * 6.2831853;
            float a0 = max(0.0, cos(p));
            float a1 = max(0.0, cos(p - 2.0943951));
            float a2 = max(0.0, cos(p - 4.1887902));
            float sum = max(a0 + a1 + a2, 0.001);
            float3 pal = (uC0 * a0 + uC1 * a1 + uC2 * a2) / sum;

            float depthLift = (1.0 - uv.y) * 0.020 + silk * 0.014;
            float3 tinted = mix(uBase + float3(depthLift), pal, uTintStrength * (0.35 + 0.65 * silk));

            float d = length(fragCoord - uTouch);
            float spot = exp(-d * 0.0085) * uTouchEnergy;
            float3 col = tinted + mix(float3(0.86, 0.89, 0.98), pal, 0.55) * (spot * 0.15);

            float n = (fract(sin(dot(fragCoord, float2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
            return half4(half3(max(col + n, float3(0.0))), 1.0);
        }
    """

    /**
     * Velvety, ultra-smooth flowing palette fill for primary buttons & active switches.
     * Wide spatial scale + continuous cosine phase blend -> silky luxury drift, NEVER harsh multi-band!
     */
    const val PALETTE_FLOW_AGSL = """
        uniform float2 uRes;
        uniform float  uTime;
        uniform float3 uC0;
        uniform float3 uC1;
        uniform float3 uC2;
        uniform float  uBoost;

        half4 main(float2 fragCoord) {
            float2 uv = fragCoord / max(uRes, float2(1.0));
            // Wide gentle single-sweep wave so a pill shows a serene 2-tone velvety drift
            float sweep = uv.x * 0.34 + uv.y * 0.14 + sin(uv.x * 1.6 - uTime * 0.35) * 0.08 - uTime * 0.055;
            float ang = sweep * 6.2831853;
            float w0 = 0.5 + 0.5 * cos(ang);
            float w1 = 0.5 + 0.5 * cos(ang - 2.0943951);
            float w2 = 0.5 + 0.5 * cos(ang - 4.1887902);
            // Soft squared weights give velvety smooth gradients without abrupt hue bands
            w0 = w0 * w0; w1 = w1 * w1; w2 = w2 * w2;
            float invSum = 1.0 / max(w0 + w1 + w2, 0.001);
            float3 col = (uC0 * w0 + uC1 * w1 + uC2 * w2) * invSum;

            // Gentle refined darkening so white label text stays effortlessly legible
            col = mix(col, col * 0.80, 0.32 - uBoost * 0.12);
            float sheen = (1.0 - uv.y) * 0.07 + uBoost * 0.08;
            col = clamp(col + float3(sheen), 0.0, 1.0);

            float n = (fract(sin(dot(fragCoord, float2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
            return half4(half3(col + n), 1.0);
        }
    """

    /**
     * Calm Dual-Stream Stacked Frequency-Shining Fluid Silk Horizon (`FLUID_FREQUENCY_AGSL`).
     *
     * Two independent counter-flowing fluid silk streams stacked smoothly along the bottom edge:
     *  - Stream A (Deep Primary River, drifting rightward): responds softly to lower/warm vocal
     *    frequencies (`uB0, uB1, uB2`) and amplifies gracefully when YOU speak (`uSourceBias < 0`).
     *  - Stream B (Upper Luminous Veil, counter-drifting leftward): responds softly to mid/upper
     *    vocal harmonics (`uB2, uB3, uB4`) and amplifies gracefully when ROSIE speaks (`uSourceBias > 0`).
     *  - 5 Spectral Shine Nodes gently illuminate distinct horizontal frequency points INSIDE the
     *    fluid streams as frequencies rise — serene, heavily damped, never jittery.
     */
    const val FLUID_FREQUENCY_AGSL = """
        uniform float2 uRes;
        uniform float  uTime;
        uniform float3 uC0;
        uniform float3 uC1;
        uniform float3 uC2;
        uniform float  uAlpha;
        uniform float  uLevel;
        uniform float  uSourceBias; // -1.0 = user speaking, 0.0 = idle, +1.0 = Rosie speaking
        uniform float  uB0;
        uniform float  uB1;
        uniform float  uB2;
        uniform float  uB3;
        uniform float  uB4;

        half4 main(float2 fragCoord) {
            float2 uv = fragCoord / max(uRes, float2(1.0));
            float x = uv.x;
            float y = 1.0 - uv.y; // 0 at bottom edge, 1 at top of wash region

            float userWeight  = clamp(1.0 - uSourceBias * 0.45, 0.45, 1.35);
            float rosieWeight = clamp(1.0 + uSourceBias * 0.45, 0.45, 1.35);
            float hMask = 0.50 + 0.50 * sin(clamp(x, 0.0, 1.0) * 3.14159265);

            // Spatial frequency-point envelopes (5 smooth nodes across the horizon)
            float n0 = exp(-pow((x - 0.16) * 4.2, 2.0)) * uB0;
            float n1 = exp(-pow((x - 0.33) * 4.2, 2.0)) * uB1;
            float n2 = exp(-pow((x - 0.50) * 4.0, 2.0)) * uB2;
            float n3 = exp(-pow((x - 0.67) * 4.2, 2.0)) * uB3;
            float n4 = exp(-pow((x - 0.84) * 4.2, 2.0)) * uB4;

            // --- STREAM A: Joyful Silk River (drifts smoothly rightward, low/mid focus) ---
            float driftA = sin(x * 3.3 - uTime * 0.54 + cos(x * 1.9 + uTime * 0.34) * 0.62) * (0.072 + 0.032 * uLevel);
            float liftA  = (n0 * 0.28 + n1 * 0.32 + n2 * 0.24) * userWeight;
            float crestA = 0.17 + driftA + liftA;
            float bodyA  = pow(smoothstep(crestA + 0.48, crestA - 0.10, y), 1.85);
            float silkA  = exp(-pow((y - crestA) * 7.8, 2.0)) * (0.24 + 0.56 * liftA);

            float pA = (x * 0.58 + driftA * 1.6 - uTime * 0.062) * 6.2831853;
            float3 colA = mix(uC0, uC1, 0.5 + 0.5 * sin(pA));

            // --- STREAM B: Counter-Flowing Luminous Silk Veil (drifts leftward, mid/high focus) ---
            float driftB = cos(x * 4.1 + uTime * 0.44 + sin(x * 2.3 - uTime * 0.28) * 0.58) * (0.066 + 0.034 * uLevel);
            float liftB  = (n2 * 0.24 + n3 * 0.32 + n4 * 0.30) * rosieWeight;
            float crestB = 0.25 + driftB + liftB;
            float bodyB  = pow(smoothstep(crestB + 0.44, crestB - 0.09, y), 2.05) * 0.74;
            float silkB  = exp(-pow((y - crestB) * 8.4, 2.0)) * (0.20 + 0.58 * liftB);

            float pB = (x * 0.56 - driftB * 1.6 + uTime * 0.055) * 6.2831853;
            float3 colB = mix(uC1, uC2, 0.5 + 0.5 * cos(pB));

            // --- Delicate Joyful Caustic Sparkle Thread dancing along active frequency peaks ---
            float sauceWave = sin(x * 7.5 - uTime * 1.25 * (1.0 + uSourceBias * 0.4)) * 0.025 * uLevel;
            float shineUser  = (n0 * 1.1 + n1 * 1.25 + n2 * 0.75) * userWeight  * exp(-pow((y - (crestA + sauceWave)) * 6.0, 2.0));
            float shineRosie = (n2 * 0.75 + n3 * 1.25 + n4 * 1.15) * rosieWeight * exp(-pow((y - (crestB - sauceWave)) * 6.2, 2.0));
            float totalShine = clamp((shineUser + shineRosie) * 0.82, 0.0, 0.68);

            float wA = (bodyA + silkA) * hMask;
            float wB = (bodyB + silkB) * hMask;
            float3 blended = (colA * wA + colB * wB) / max(wA + wB, 0.001);
            float3 pearl = mix(uC2, float3(1.0, 0.97, 0.99), 0.62);
            blended = mix(blended, pearl, totalShine);

            float energyAlpha = uAlpha + uLevel * 0.16 + totalShine * 0.22;
            float a = clamp((wA * 0.68 + wB * 0.56 + totalShine * 0.44) * energyAlpha, 0.0, 0.72);

            float dither = (fract(sin(dot(fragCoord, float2(12.9898, 78.233))) * 43758.5453) - 0.5) / 255.0;
            float3 premul = max(blended * a + dither * step(0.004, a), float3(0.0));
            return half4(half3(premul), half(a));
        }
    """

    @RequiresApi(Build.VERSION_CODES.TIRAMISU)
    fun createSilkSurfaceShader(): RuntimeShader = RuntimeShader(SILK_SURFACE_AGSL)

    @RequiresApi(Build.VERSION_CODES.TIRAMISU)
    fun createPaletteFlowShader(): RuntimeShader = RuntimeShader(PALETTE_FLOW_AGSL)

    @RequiresApi(Build.VERSION_CODES.TIRAMISU)
    fun createFluidFrequencyShader(): RuntimeShader = RuntimeShader(FLUID_FREQUENCY_AGSL)
}

@Composable
fun RosieLivingSurface(
    paletteName: String,
    modifier: Modifier = Modifier,
    cornerRadius: Dp = 22.dp,
    baseColor: Color = Color(0xFF111218),
    tintStrength: Float = 0.065f,
    animateFlow: Boolean = true,
    customRevision: Int = 0,
    content: @Composable BoxScope.() -> Unit,
) {
    val palColors = remember(paletteName, customRevision) {
        val raw = RosiePalettes.colors(paletteName)
        Triple(Color(raw[0]), Color(raw[1]), Color(raw[2]))
    }

    val timeState = remember { mutableFloatStateOf(0f) }
    val touchPos = remember { mutableStateOf(Offset.Zero) }
    val touchEnergy = remember { mutableFloatStateOf(0f) }

    val shaderPair = remember {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            val s = RosieGpuShaders.createSilkSurfaceShader()
            Pair(s, ShaderBrush(s))
        } else null
    }

    LaunchedEffect(animateFlow) {
        if (!animateFlow) return@LaunchedEffect
        var lastNs = 0L
        while (true) {
            withFrameNanos { now ->
                if (lastNs > 0L) {
                    val dt = ((now - lastNs) / 1_000_000_000f).coerceIn(0.001f, 0.05f)
                    timeState.floatValue = (timeState.floatValue + dt) % 628.3185f
                    if (touchEnergy.floatValue > 0.002f) {
                        touchEnergy.floatValue = (touchEnergy.floatValue - dt * 2.5f).coerceAtLeast(0f)
                    }
                }
                lastNs = now
            }
        }
    }

    Box(
        modifier = modifier
            .clip(RoundedCornerShape(cornerRadius))
            .pointerInput(Unit) {
                awaitPointerEventScope {
                    while (true) {
                        val ev = awaitPointerEvent(PointerEventPass.Initial)
                        val ch = ev.changes.firstOrNull()
                        if (ch != null && ch.pressed) {
                            touchPos.value = ch.position
                            touchEnergy.floatValue = 1f
                        }
                    }
                }
            }
            .drawBehind {
                val rPx = cornerRadius.toPx()
                val cr = CornerRadius(rPx, rPx)
                val t = timeState.floatValue
                val tPos = touchPos.value
                val tEn = touchEnergy.floatValue

                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && shaderPair != null) {
                    val (shader, brush) = shaderPair
                    shader.setFloatUniform("uRes", size.width, size.height)
                    shader.setFloatUniform("uTime", t)
                    shader.setFloatUniform("uBase", baseColor.red, baseColor.green, baseColor.blue)
                    shader.setFloatUniform("uC0", palColors.first.red, palColors.first.green, palColors.first.blue)
                    shader.setFloatUniform("uC1", palColors.second.red, palColors.second.green, palColors.second.blue)
                    shader.setFloatUniform("uC2", palColors.third.red, palColors.third.green, palColors.third.blue)
                    shader.setFloatUniform("uTouch", tPos.x, tPos.y)
                    shader.setFloatUniform("uTouchEnergy", tEn)
                    shader.setFloatUniform("uTintStrength", tintStrength)
                    drawRoundRect(brush = brush, cornerRadius = cr)
                } else {
                    val driftX = size.width * (0.35f + 0.30f * sin(t * 0.30f))
                    val driftY = size.height * (0.25f + 0.25f * cos(t * 0.26f))
                    drawRoundRect(color = baseColor, cornerRadius = cr)
                    drawRoundRect(
                        brush = Brush.radialGradient(
                            colors = listOf(
                                palColors.first.copy(alpha = tintStrength * 1.4f),
                                palColors.second.copy(alpha = tintStrength * 0.6f),
                                Color.Transparent,
                            ),
                            center = Offset(driftX, driftY),
                            radius = size.maxDimension * 0.85f,
                        ),
                        cornerRadius = cr,
                    )
                    if (tEn > 0.01f) {
                        drawCircle(
                            brush = Brush.radialGradient(
                                colors = listOf(palColors.first.copy(alpha = 0.16f * tEn), Color.Transparent),
                                center = tPos,
                                radius = 170f,
                            ),
                            center = tPos,
                            radius = 170f,
                        )
                    }
                }
            },
        content = content,
    )
}

@Composable
fun RosiePaletteFlowSurface(
    paletteName: String,
    modifier: Modifier = Modifier,
    cornerRadius: Dp = 999.dp,
    animateFlow: Boolean = true,
    boost: Float = 0f,
    customRevision: Int = 0,
    content: @Composable BoxScope.() -> Unit,
) {
    val palColors = remember(paletteName, customRevision) {
        val raw = RosiePalettes.colors(paletteName)
        Triple(Color(raw[0]), Color(raw[1]), Color(raw[2]))
    }
    val timeState = remember { mutableFloatStateOf(0f) }
    val shaderPair = remember {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            val s = RosieGpuShaders.createPaletteFlowShader()
            Pair(s, ShaderBrush(s))
        } else null
    }

    LaunchedEffect(animateFlow) {
        if (!animateFlow) return@LaunchedEffect
        var lastNs = 0L
        while (true) {
            withFrameNanos { now ->
                if (lastNs > 0L) {
                    val dt = ((now - lastNs) / 1_000_000_000f).coerceIn(0.001f, 0.05f)
                    timeState.floatValue = (timeState.floatValue + dt) % 628.3185f
                }
                lastNs = now
            }
        }
    }

    Box(
        modifier = modifier
            .clip(RoundedCornerShape(cornerRadius))
            .drawBehind {
                val rPx = cornerRadius.toPx().coerceAtMost(size.minDimension * 0.5f)
                val cr = CornerRadius(rPx, rPx)
                val t = timeState.floatValue
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU && shaderPair != null) {
                    val (shader, brush) = shaderPair
                    shader.setFloatUniform("uRes", size.width, size.height)
                    shader.setFloatUniform("uTime", t)
                    shader.setFloatUniform("uC0", palColors.first.red, palColors.first.green, palColors.first.blue)
                    shader.setFloatUniform("uC1", palColors.second.red, palColors.second.green, palColors.second.blue)
                    shader.setFloatUniform("uC2", palColors.third.red, palColors.third.green, palColors.third.blue)
                    shader.setFloatUniform("uBoost", boost)
                    drawRoundRect(brush = brush, cornerRadius = cr)
                } else {
                    val s = 0.5f + 0.5f * sin(t * 0.45f)
                    drawRoundRect(
                        brush = Brush.linearGradient(
                            colors = listOf(palColors.first, palColors.second),
                            start = Offset(-size.width * 0.3f * s, 0f),
                            end = Offset(size.width * (1.2f - 0.3f * s), size.height),
                        ),
                        cornerRadius = cr,
                    )
                }
            },
        content = content,
    )
}
