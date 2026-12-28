package dev.rosie.android.design

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class RosieTokensTest {

    @Test
    fun languageLabelsAreCalmHumanText() {
        assertEquals("English", RosieTokens.languageLabel("en"))
        assertEquals("Türkçe", RosieTokens.languageLabel("tr"))
        assertEquals("Deutsch", RosieTokens.languageLabel("de"))
        assertEquals("English", RosieTokens.languageLabel(""))
        // Never ALL-CAPS shouting codes
        assertFalse(RosieTokens.languageLabel("en") == "EN")
        assertFalse(RosieTokens.languageLabel("tr") == "TR")
    }

    @Test
    fun sentenceCaseNormalizesEnumNames() {
        assertEquals("Listening", RosieTokens.sentenceCase("LISTENING"))
        assertEquals("Game mode", RosieTokens.sentenceCase("GAME_MODE"))
        assertEquals("Idle", RosieTokens.sentenceCase("idle"))
        assertEquals("", RosieTokens.sentenceCase("   "))
    }

    @Test
    fun obsidianSurfaceAndAlphaHelpersAreValid() {
        assertEquals(0xFF08090D.toInt(), RosieTokens.CANVAS)
        val half = RosieTokens.withAlpha(0xFFFFFFFF.toInt(), 0.5f)
        val alpha = (half ushr 24) and 0xFF
        assertTrue(alpha in 127..128)

        val mid = RosieTokens.blend(0xFF000000.toInt(), 0xFFFFFFFF.toInt(), 0.5f)
        val red = (mid ushr 16) and 0xFF
        assertTrue(red in 127..128)
    }
}
