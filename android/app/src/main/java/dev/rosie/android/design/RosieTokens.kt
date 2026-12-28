package dev.rosie.android.design

import android.content.Context
import android.graphics.Color
import android.graphics.Typeface
import kotlin.math.roundToInt

/**
 * Unified Rosie Android Design Tokens.
 *
 * Mirrors Rosie's desktop smoked-obsidian aesthetic (`src/settings.c`, `src/chat_hud.c`, `src/theme.c`):
 *  - Pure deep obsidian canvas (`#08090D`), zero nested cards or stacked grey containers
 *  - Calm opacity-driven ink hierarchy separated by razor-thin translucent hairlines
 *  - Strict sentence-case typography (never ALL-CAPS section headers or shouting labels)
 */
object RosieTokens {

    // ---- Surfaces (Obsidian-first, strictly flat & borderless) ----
    const val CANVAS: Int = 0xFF08090D.toInt()
    const val SHEET_SURFACE: Int = 0xFF0E1017.toInt()
    const val SCRIM: Int = 0xB8040508.toInt()

    // ---- Hairlines & Whisper Washes ----
    const val HAIRLINE: Int = 0x14FFFFFF
    const val HAIRLINE_STRONG: Int = 0x24FFFFFF
    const val WASH_PRESS: Int = 0x0FFFFFFF
    const val WASH_INPUT: Int = 0x0AFFFFFF

    // ---- Ink Hierarchy ----
    const val INK_PRIMARY: Int = 0xFFF4F6FA.toInt()
    const val INK_SECONDARY: Int = 0xFFA5AEBF.toInt()
    const val INK_MUTED: Int = 0xFF6B7487.toInt()
    const val INK_FAINT: Int = 0xFF424A5C.toInt()
    const val INK_ON_ACCENT: Int = 0xFF0A0C12.toInt()

    // ---- Semantic Status Colors ----
    const val SAGE: Int = 0xFF5CC79E.toInt()
    const val AMBER: Int = 0xFFF2A842.toInt()
    const val CORAL: Int = 0xFFF06C76.toInt()
    const val INCOGNITO: Int = 0xFFA486F8.toInt()

    // ---- Typography ----
    object Type {
        val REGULAR: Typeface = Typeface.create("sans-serif", Typeface.NORMAL)
        val MEDIUM: Typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
        val LIGHT: Typeface = Typeface.create("sans-serif-light", Typeface.NORMAL)
        val MONO: Typeface = Typeface.create("monospace", Typeface.NORMAL)

        const val DISPLAY_SP: Float = 22f
        const val TITLE_SP: Float = 17f
        const val BODY_SP: Float = 15f
        const val PROSE_SP: Float = 15.5f
        const val SUBTITLE_SP: Float = 13f
        const val CAPTION_SP: Float = 12f
    }

    // ---- Spacing Scale (dp) ----
    object Space {
        const val XS: Float = 4f
        const val SM: Float = 8f
        const val MD: Float = 16f
        const val GUTTER: Float = 20f
        const val LG: Float = 24f
        const val XL: Float = 32f
    }

    fun dp(ctx: Context, value: Float): Int =
        (value * ctx.resources.displayMetrics.density).roundToInt()

    fun dpf(ctx: Context, value: Float): Float =
        value * ctx.resources.displayMetrics.density

    fun hairlinePx(ctx: Context): Int =
        (0.65f * ctx.resources.displayMetrics.density).roundToInt().coerceAtLeast(1)

    fun withAlpha(color: Int, alpha01: Float): Int {
        val a = (alpha01.coerceIn(0f, 1f) * 255f).roundToInt().coerceIn(0, 255)
        return (a shl 24) or (color and 0x00FFFFFF)
    }

    fun withAlphaByte(color: Int, alpha: Int): Int {
        val a = alpha.coerceIn(0, 255)
        return (a shl 24) or (color and 0x00FFFFFF)
    }

    fun blend(c0: Int, c1: Int, t01: Float): Int {
        val t = t01.coerceIn(0f, 1f)
        val a0 = (c0 ushr 24) and 0xFF
        val r0 = (c0 ushr 16) and 0xFF
        val g0 = (c0 ushr 8) and 0xFF
        val b0 = c0 and 0xFF
        val a1 = (c1 ushr 24) and 0xFF
        val r1 = (c1 ushr 16) and 0xFF
        val g1 = (c1 ushr 8) and 0xFF
        val b1 = c1 and 0xFF
        val a = (a0 + (a1 - a0) * t).roundToInt().coerceIn(0, 255)
        val r = (r0 + (r1 - r0) * t).roundToInt().coerceIn(0, 255)
        val g = (g0 + (g1 - g0) * t).roundToInt().coerceIn(0, 255)
        val b = (b0 + (b1 - b0) * t).roundToInt().coerceIn(0, 255)
        return (a shl 24) or (r shl 16) or (g shl 8) or b
    }

    /** Calm human-readable language labels (never shouting ALL-CAPS codes). */
    fun languageLabel(code: String): String = when (code.trim().lowercase()) {
        "en" -> "English"
        "tr" -> "Türkçe"
        "de" -> "Deutsch"
        "fr" -> "Français"
        "es" -> "Español"
        "it" -> "Italiano"
        "pt" -> "Português"
        "ja" -> "日本語"
        "ko" -> "한국어"
        "zh" -> "中文"
        else -> code.trim().lowercase().replaceFirstChar { it.titlecase() }.ifEmpty { "English" }
    }

    /** Calm sentence-case formatter for enum names and section labels. */
    fun sentenceCase(raw: String): String {
        val clean = raw.trim().replace('_', ' ')
        if (clean.isEmpty()) return ""
        val lower = clean.lowercase()
        return lower.replaceFirstChar { it.titlecase() }
    }
}
