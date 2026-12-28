package dev.rosie.android.mascot

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.sin

class RosieMascotPhysicsTest {

    @Test
    fun springConvergesSmoothlyWithoutNaN() {
        val sp = RosieSpring(0.0, stiffness = 200.0, damping = 22.0)
        for (i in 0 until 240) {
            sp.step(1.0, 1.0 / 60.0)
        }
        assertTrue("Spring value must be finite", sp.value.isFinite())
        assertEquals(1.0, sp.value, 0.002)
        assertTrue("Velocity should settle near zero", abs(sp.velocity) < 0.02)
    }

    @Test
    fun paletteWeightsAlwaysSumToOneAcrossAllTransitions() {
        val eng = RosieMascotEngine(12345L)
        val input = MascotInput(MascotState.IDLE, MascotPersonality.PLAYFUL)
        val pose = MascotPose()

        val states = listOf(
            MascotState.IDLE,
            MascotState.LISTENING,
            MascotState.POLISHING,
            MascotState.EDITING,
            MascotState.PAUSED,
            MascotState.SENT,
            MascotState.CANCELLED,
            MascotState.ALERT,
            MascotState.IDLE,
        )

        for (st in states) {
            input.state = st
            if (st == MascotState.LISTENING) {
                input.voiceLevel = 0.72
                input.voicePeak = 0.88
                for (b in 0 until RosieMascotMath.ROSE_PETALS) input.bandEnergy[b] = 0.5 + 0.1 * b
            } else {
                input.voiceLevel = 0.0
                input.voicePeak = 0.0
                input.bandEnergy.fill(0.0)
            }
            for (step in 0 until 35) {
                eng.step(input, 1.0 / 60.0, pose)
                val sum = pose.colorW.sum()
                assertEquals("Palette weights must sum to 1.0 in state $st", 1.0, sum, 1e-6)
                for (ch in 0 until 3) {
                    assertTrue(pose.accentRgb[ch] in 0.0..1.0)
                }
                for (p in pose.petals) {
                    for (pt in p.pts) {
                        assertTrue(pt.x.isFinite() && pt.y.isFinite())
                    }
                }
            }
        }
    }

    @Test
    fun goertzelFilterbankSeparatesLowAndHighVocalBands() {
        val sr = 16000
        val n = 512
        val lowTone = ShortArray(n) { i ->
            (0.45 * 32767.0 * sin(2.0 * PI * 190.0 * i / sr)).toInt().toShort()
        }
        val highTone = ShortArray(n) { i ->
            (0.45 * 32767.0 * sin(2.0 * PI * 3700.0 * i / sr)).toInt().toShort()
        }

        val lowFrame = MascotAudioFrame()
        val highFrame = MascotAudioFrame()
        RosieMascotMath.analyzePcm16(lowTone, n, sr, 1.0, lowFrame)
        RosieMascotMath.analyzePcm16(highTone, n, sr, 1.0, highFrame)

        assertTrue("190Hz tone should energize band 0 > band 4", lowFrame.bandEnergy[0] > lowFrame.bandEnergy[4] + 0.3)
        assertTrue("3700Hz tone should energize band 4 > band 0", highFrame.bandEnergy[4] > highFrame.bandEnergy[0] + 0.3)
        assertTrue("High tone should report higher ZCR brightness", highFrame.voiceBrightness > lowFrame.voiceBrightness)
    }

    @Test
    fun sentStateMorphsToGlyphAndCelebrates() {
        val eng = RosieMascotEngine(77L)
        val inp = MascotInput(MascotState.IDLE, MascotPersonality.PLAYFUL)
        val pose = MascotPose()
        eng.step(inp, 1.0 / 60.0, pose)

        inp.state = MascotState.SENT
        for (i in 0 until 60) {
            eng.step(inp, 1.0 / 60.0, pose)
        }
        assertEquals(MascotMood.SENT, pose.mood)
        assertTrue("Active checkmark arms should enter glyph mode", pose.petals[0].glyphMode > 0.85)
        assertTrue("Active checkmark arm 1 visible", pose.petals[1].alpha > 0.9)
        assertTrue("Unused petals fade out cleanly", pose.petals[2].alpha < 0.05)
        assertTrue("Sent sage palette weight dominates", pose.colorW[RosieMascotMath.MPAL_SAGE] > 0.9)
    }
}
