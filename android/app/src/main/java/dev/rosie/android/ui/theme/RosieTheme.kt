package dev.rosie.android.ui.theme

import android.provider.Settings
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Typography
import androidx.compose.material3.darkColorScheme
import androidx.compose.runtime.Composable
import androidx.compose.runtime.CompositionLocalProvider
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.runtime.staticCompositionLocalOf
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalLifecycleOwner
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import dev.rosie.android.ui.RosiePalettes

/**
 * Rosie Mobile Design Language — "Pure Obsidian & Living Wild Rose".
 *
 * Calibrated borderless 4-step OLED tonal hierarchy inspired by Gemini & ChatGPT restraint:
 *  - `#000000` true black canvas -> `#131418` grouped container -> `#1B1C22` composer/input -> `#22242C` popover
 *  - ZERO cheap gray box borders around cards, buttons, chips, or inputs; depth comes purely from surface tone
 *  - Ultra-subtle `0.5dp` hairlines (`6.5%` white) ONLY between grouped list rows
 *  - Remembered scheme/typography instances for zero recomposition allocation overhead at 120 Hz
 */
@Immutable
data class RosieColors(
    val canvas: Color,
    val container: Color,
    val composer: Color,
    val elevated: Color,
    val scrim: Color,
    val hairline: Color,
    val hairlineStrong: Color,
    val inkPrimary: Color,
    val inkSecondary: Color,
    val inkMuted: Color,
    val inkFaint: Color,
    val inkOnAccent: Color,
    val accent: Color,
    val accentSoft: Color,
    val accentPrimaryRaw: Color,
    val sage: Color,
    val amber: Color,
    val coral: Color,
    val incognito: Color,
)

object RosieDimens {
    val Gutter = 16.dp
    val ProseGutter = 20.dp
    val MaxReadingWidth = 720.dp
    val MaxSettingsWidth = 640.dp
    val RadiusComposer = 28.dp
    val RadiusGroup = 22.dp
    val RadiusPopover = 20.dp
    val RadiusBubble = 20.dp
    val RadiusInput = 14.dp
    val RadiusChip = 12.dp
    val RowMinHeight = 54.dp
    val TopBarHeight = 56.dp
}

@Immutable
data class RosiePaletteContext(
    val name: String = "rose",
    val customRevision: Int = 0,
)

val LocalRosieColors = staticCompositionLocalOf { buildRosieColors("rose") }
val LocalRosiePalette = staticCompositionLocalOf { RosiePaletteContext() }
val LocalRosieReduceMotion = staticCompositionLocalOf { false }

fun buildRosieColors(paletteName: String): RosieColors {
    val primaryRaw = Color(RosiePalettes.primaryMascotColor(paletteName))
    val accentBright = Color(RosiePalettes.accentColor(paletteName))
    return RosieColors(
        canvas = Color(0xFF000000),
        container = Color(0xFF131418),
        composer = Color(0xFF1B1C22),
        elevated = Color(0xFF22242C),
        scrim = Color(0xC2000000),
        hairline = Color(0x11FFFFFF),
        hairlineStrong = Color(0x1FFFFFFF),
        inkPrimary = Color(0xFFF5F6FA),
        inkSecondary = Color(0xFF9EA5B5),
        inkMuted = Color(0xFF666E7F),
        inkFaint = Color(0xFF3A404F),
        inkOnAccent = Color(0xFF07080B),
        accent = accentBright,
        accentSoft = accentBright.copy(alpha = 0.16f),
        accentPrimaryRaw = primaryRaw,
        sage = Color(0xFF56C596),
        amber = Color(0xFFF0A742),
        coral = Color(0xFFEE6672),
        incognito = Color(0xFFA288F8),
    )
}

object RosieType {
    val Display = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 26.sp,
        lineHeight = 33.sp,
        letterSpacing = (-0.4).sp,
    )
    val ScreenTitle = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 22.sp,
        lineHeight = 28.sp,
        letterSpacing = (-0.25).sp,
    )
    val SectionHeader = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 13.sp,
        lineHeight = 18.sp,
    )
    val Prose = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 16.sp,
        lineHeight = 24.sp,
    )
    val RowTitle = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 15.5.sp,
        lineHeight = 21.sp,
    )
    val RowTitleMedium = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Medium,
        fontSize = 15.5.sp,
        lineHeight = 21.sp,
    )
    val Subtitle = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 13.5.sp,
        lineHeight = 19.sp,
    )
    val Caption = TextStyle(
        fontFamily = FontFamily.SansSerif,
        fontWeight = FontWeight.Normal,
        fontSize = 12.sp,
        lineHeight = 16.sp,
    )
    val Mono = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontWeight = FontWeight.Normal,
        fontSize = 13.sp,
        lineHeight = 19.sp,
        fontFeatureSettings = "tnum",
    )
    val MonoCaption = TextStyle(
        fontFamily = FontFamily.Monospace,
        fontWeight = FontWeight.Normal,
        fontSize = 12.sp,
        lineHeight = 16.sp,
        fontFeatureSettings = "tnum",
    )
}

private val RosieM3Typography = Typography(
    headlineMedium = RosieType.Display,
    titleLarge = RosieType.ScreenTitle,
    titleMedium = RosieType.RowTitleMedium,
    bodyLarge = RosieType.Prose,
    bodyMedium = RosieType.RowTitle,
    bodySmall = RosieType.Subtitle,
    labelMedium = RosieType.Caption,
)

private fun readOsReduceMotion(context: android.content.Context): Boolean {
    return try {
        val scale = Settings.Global.getFloat(
            context.contentResolver,
            Settings.Global.ANIMATOR_DURATION_SCALE,
            1f,
        )
        scale <= 0.01f
    } catch (_: Throwable) {
        false
    }
}

@Composable
fun RosieTheme(
    paletteName: String,
    customRevision: Int = 0,
    motionMode: String = "system",
    content: @Composable () -> Unit,
) {
    val context = LocalContext.current
    val lifecycleOwner = LocalLifecycleOwner.current
    var osReduceMotion by remember(context) { mutableStateOf(readOsReduceMotion(context)) }
    DisposableEffect(lifecycleOwner, context) {
        val obs = LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_RESUME) {
                osReduceMotion = readOsReduceMotion(context)
            }
        }
        lifecycleOwner.lifecycle.addObserver(obs)
        onDispose { lifecycleOwner.lifecycle.removeObserver(obs) }
    }
    val reduceMotion = when (motionMode.lowercase()) {
        "reduced" -> true
        "full" -> false
        else -> osReduceMotion
    }

    val colors = remember(paletteName, customRevision) { buildRosieColors(paletteName) }
    val paletteCtx = remember(paletteName, customRevision) { RosiePaletteContext(paletteName, customRevision) }
    val m3Scheme = remember(colors) {
        darkColorScheme(
            primary = colors.accent,
            onPrimary = colors.inkOnAccent,
            background = colors.canvas,
            onBackground = colors.inkPrimary,
            surface = colors.container,
            onSurface = colors.inkPrimary,
            surfaceVariant = colors.elevated,
            onSurfaceVariant = colors.inkSecondary,
            outline = colors.hairlineStrong,
            error = colors.coral,
        )
    }
    CompositionLocalProvider(
        LocalRosieColors provides colors,
        LocalRosiePalette provides paletteCtx,
        LocalRosieReduceMotion provides reduceMotion,
    ) {
        MaterialTheme(
            colorScheme = m3Scheme,
            typography = RosieM3Typography,
            content = content,
        )
    }
}
