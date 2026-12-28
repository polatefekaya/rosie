package dev.rosie.android.mascot

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.exp
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * Pure-Kotlin 1:1 port of Rosie's Architectural Wild-Rose Aperture physics rig
 * (`src/core/rosie_physics.{h,c}` + `src/core/rosie_mascot.{h,c}`).
 *
 * 100% platform-agnostic (zero Android imports) so it runs identically in Android UI and JVM JUnit.
 */
object RosieMascotMath {
    const val ROSE_PETALS: Int = 5
    const val PETAL_PTS: Int = 6 // 0:inner_tail, 1:inner_arch, 2:outer_lead, 3:crown_tip, 4:outer_trail, 5:base_tuck

    const val MPAL_ROSE: Int = 0
    const val MPAL_GOLD: Int = 1
    const val MPAL_CHALK: Int = 2
    const val MPAL_SAGE: Int = 3
    const val MPAL_AMBER: Int = 4
    const val MPAL_COUNT: Int = 5

    val PALETTE_RGB: Array<DoubleArray> = arrayOf(
        doubleArrayOf(0.89, 0.34, 0.43), // Wild Rose Crimson
        doubleArrayOf(0.94, 0.72, 0.28), // Voice Edit warm gold
        doubleArrayOf(0.95, 0.96, 0.98), // Paused crisp chalk
        doubleArrayOf(0.36, 0.78, 0.62), // Sent fresh sage
        doubleArrayOf(0.95, 0.56, 0.26), // Alert crisp amber
    )

    private val BAND_HZ = doubleArrayOf(190.0, 460.0, 960.0, 1950.0, 3700.0)
    private val BAND_GAIN = doubleArrayOf(18.0, 16.0, 19.0, 24.0, 32.0)

    internal fun clamp(v: Double, lo: Double, hi: Double): Double =
        if (v < lo) lo else if (v > hi) hi else v

    /**
     * Real-time 5-band vocal Goertzel harmonic filterbank + ZCR brightness analyzer.
     * Matches `rosie_mascot_analyze_pcm` in `src/core/rosie_mascot.c`.
     */
    fun analyzePcm(
        samples: FloatArray,
        count: Int,
        sampleRate: Int,
        sensitivity: Double,
        out: MascotAudioFrame,
    ) {
        out.reset()
        if (count <= 0 || samples.isEmpty()) return

        val total = count.coerceAtMost(samples.size)
        val sr = if (sampleRate > 1000) sampleRate.toDouble() else 16000.0
        val sens = if (sensitivity > 0.1) sensitivity else 1.0

        val n = if (total > 512) 512 else total
        val off = total - n

        var sumSq = 0.0
        var pk = 0.0
        var zcr = 0
        var prev = samples[off]
        for (i in 0 until n) {
            val s = samples[off + i]
            val v = s.toDouble()
            sumSq += v * v
            val a = abs(v)
            if (a > pk) pk = a
            if (i > 0 && ((s >= 0.0f && prev < 0.0f) || (s < 0.0f && prev >= 0.0f))) {
                zcr++
            }
            prev = s
        }

        val rms = sqrt(sumSq / n.toDouble())
        out.voiceLevel = clamp((rms * 11.5 * sens).pow(0.72), 0.0, 1.0)
        out.voicePeak = clamp((pk * 3.9 * sens).pow(0.72), 0.0, 1.0)

        val zcrRate = if (n > 1) zcr.toDouble() / (n - 1).toDouble() else 0.0
        val brightRaw = clamp((zcrRate - 0.04) / 0.34, 0.0, 1.0)
        out.voiceBrightness = if (out.voiceLevel > 0.03) brightRaw else 0.0

        val invN = 1.0 / n.toDouble()
        val winStep = if (n > 1) (2.0 * PI / (n - 1).toDouble()) else 0.0

        for (b in 0 until ROSE_PETALS) {
            val omega = 2.0 * PI * BAND_HZ[b] / sr
            val coeff = 2.0 * cos(omega)
            var s1 = 0.0
            var s2 = 0.0
            for (i in 0 until n) {
                val w = 0.5 * (1.0 - cos(winStep * i.toDouble()))
                val s0 = samples[off + i].toDouble() * w + coeff * s1 - s2
                s2 = s1
                s1 = s0
            }
            val power = s1 * s1 + s2 * s2 - coeff * s1 * s2
            val mag = if (power > 0.0) (sqrt(power) * invN * 2.0) else 0.0
            out.bandEnergy[b] = clamp((mag * BAND_GAIN[b] * sens).pow(0.72), 0.0, 1.0)
        }
    }

    /** Zero-allocation PCM16 ShortArray overload for Android AudioRecord / AudioTrack streams. */
    fun analyzePcm16(
        samples: ShortArray,
        count: Int,
        sampleRate: Int,
        sensitivity: Double,
        out: MascotAudioFrame,
    ) {
        out.reset()
        if (count <= 0 || samples.isEmpty()) return

        val total = count.coerceAtMost(samples.size)
        val sr = if (sampleRate > 1000) sampleRate.toDouble() else 16000.0
        val sens = if (sensitivity > 0.1) sensitivity else 1.0

        val n = if (total > 512) 512 else total
        val off = total - n

        var sumSq = 0.0
        var pk = 0.0
        var zcr = 0
        var prev = samples[off].toInt()
        for (i in 0 until n) {
            val cur = samples[off + i].toInt()
            val v = cur / 32768.0
            sumSq += v * v
            val a = abs(v)
            if (a > pk) pk = a
            if (i > 0 && ((cur >= 0 && prev < 0) || (cur < 0 && prev >= 0))) {
                zcr++
            }
            prev = cur
        }

        val rms = sqrt(sumSq / n.toDouble())
        out.voiceLevel = clamp((rms * 11.5 * sens).pow(0.72), 0.0, 1.0)
        out.voicePeak = clamp((pk * 3.9 * sens).pow(0.72), 0.0, 1.0)

        val zcrRate = if (n > 1) zcr.toDouble() / (n - 1).toDouble() else 0.0
        val brightRaw = clamp((zcrRate - 0.04) / 0.34, 0.0, 1.0)
        out.voiceBrightness = if (out.voiceLevel > 0.03) brightRaw else 0.0

        val invN = 1.0 / n.toDouble()
        val winStep = if (n > 1) (2.0 * PI / (n - 1).toDouble()) else 0.0

        for (b in 0 until ROSE_PETALS) {
            val omega = 2.0 * PI * BAND_HZ[b] / sr
            val coeff = 2.0 * cos(omega)
            var s1 = 0.0
            var s2 = 0.0
            for (i in 0 until n) {
                val w = 0.5 * (1.0 - cos(winStep * i.toDouble()))
                val s0 = (samples[off + i].toDouble() / 32768.0) * w + coeff * s1 - s2
                s2 = s1
                s1 = s0
            }
            val power = s1 * s1 + s2 * s2 - coeff * s1 * s2
            val mag = if (power > 0.0) (sqrt(power) * invN * 2.0) else 0.0
            out.bandEnergy[b] = clamp((mag * BAND_GAIN[b] * sens).pow(0.72), 0.0, 1.0)
        }
    }
}

enum class MascotState {
    IDLE,
    LISTENING,
    POLISHING,
    EDITING,
    PAUSED,
    SENT,
    CANCELLED,
    ALERT,
}

enum class MascotPersonality {
    PLAYFUL,
    CALM,
}

enum class MascotMood(val label: String) {
    REST("Calm Breath"),
    BLINK("Aperture Blink"),
    GLANCE("Curious Glance"),
    STRETCH("Blossom Stretch"),
    BREEZE("Breeze Ripple"),
    WAKE_PERK("Hey Rosie!"),
    WHISPER("Whisper Curl"),
    SPEAKING("Conversational"),
    RAPID("Playful Flow"),
    SURGE("Joyful Twirl"),
    WAITING("Waiting"),
    PEEKING("Peeking Around"),
    ORBIT("Thinking Twirl"),
    EDIT("Voice Edit"),
    SCRIBBLE("Scribbling"),
    PAUSED("Tiptoe Pause"),
    SENT("Delivered!"),
    CANCELLED("Dismissed"),
    ALERT("Attention"),
}

class RosieSpring(
    var value: Double = 0.0,
    var stiffness: Double = 180.0,
    var damping: Double = 20.0,
) {
    var velocity: Double = 0.0

    fun init(v: Double, k: Double, d: Double) {
        value = v
        velocity = 0.0
        stiffness = k
        damping = d
    }

    fun reset(v: Double) {
        value = v
        velocity = 0.0
    }

    fun step(target: Double, dt: Double): Double {
        val force = stiffness * (target - value) - damping * velocity
        velocity += force * dt
        value += velocity * dt
        return value
    }
}

class RosiePt2(var x: Double = 0.0, var y: Double = 0.0) {
    fun set(nx: Double, ny: Double) {
        x = nx
        y = ny
    }

    fun copyFrom(other: RosiePt2) {
        x = other.x
        y = other.y
    }
}

class RosieSpring2D {
    val x = RosieSpring()
    val y = RosieSpring()

    fun init(px: Double, py: Double, k: Double, d: Double) {
        x.init(px, k, d)
        y.init(py, k, d)
    }

    fun snap(p: RosiePt2) {
        x.reset(p.x)
        y.reset(p.y)
    }

    fun stepInto(target: RosiePt2, dt: Double, out: RosiePt2) {
        out.x = x.step(target.x, dt)
        out.y = y.step(target.y, dt)
    }
}

class MascotAudioFrame {
    var voiceLevel: Double = 0.0
    var voicePeak: Double = 0.0
    var voiceBrightness: Double = 0.0
    val bandEnergy: DoubleArray = DoubleArray(RosieMascotMath.ROSE_PETALS)

    fun reset() {
        voiceLevel = 0.0
        voicePeak = 0.0
        voiceBrightness = 0.0
        bandEnergy.fill(0.0)
    }

    fun copyFrom(other: MascotAudioFrame) {
        voiceLevel = other.voiceLevel
        voicePeak = other.voicePeak
        voiceBrightness = other.voiceBrightness
        other.bandEnergy.copyInto(bandEnergy)
    }
}

class MascotInput(
    var state: MascotState = MascotState.IDLE,
    var personality: MascotPersonality = MascotPersonality.PLAYFUL,
) {
    var voiceLevel: Double = 0.0
    var voicePeak: Double = 0.0
    var voiceBrightness: Double = 0.0
    val bandEnergy: DoubleArray = DoubleArray(RosieMascotMath.ROSE_PETALS)
    var wakePulse: Boolean = false
    var blinkPulse: Boolean = false

    fun applyAudio(frame: MascotAudioFrame) {
        voiceLevel = frame.voiceLevel
        voicePeak = frame.voicePeak
        voiceBrightness = frame.voiceBrightness
        frame.bandEnergy.copyInto(bandEnergy)
    }
}

class RosePetal {
    val pts: Array<RosiePt2> = Array(RosieMascotMath.PETAL_PTS) { RosiePt2() }
    val barP0: RosiePt2 = RosiePt2()
    val barP1: RosiePt2 = RosiePt2()
    var barRadius: Double = 0.062
    var alpha: Double = 1.0
    var glyphMode: Double = 0.0
    var emphasis: Double = 0.0
}

class MascotPose {
    var state: MascotState = MascotState.IDLE
    var mood: MascotMood = MascotMood.REST
    var animTime: Double = 0.0
    val petals: Array<RosePetal> = Array(RosieMascotMath.ROSE_PETALS) { RosePetal() }
    val colorW: DoubleArray = DoubleArray(RosieMascotMath.MPAL_COUNT)
    val accentRgb: DoubleArray = DoubleArray(3)

    var bloomOpen: Double = 0.0
    var polishMorph: Double = 0.0
    var editMorph: Double = 0.0
    var pauseMorph: Double = 0.0
    var sentMorph: Double = 0.0
    var cancelMorph: Double = 0.0
    var alertMorph: Double = 0.0
}

private class PetalSoftBody {
    val pts: Array<RosieSpring2D> = Array(RosieMascotMath.PETAL_PTS) { RosieSpring2D() }
    val barP0 = RosieSpring2D()
    val barP1 = RosieSpring2D()
    val barRadius = RosieSpring()
    val alpha = RosieSpring()
    val glyphMode = RosieSpring()
    val emphasis = RosieSpring()
}

/**
 * Stateful Wild-Rose Aperture physics & Pixar character-acting engine.
 * Zero per-step heap allocations for silky 120 Hz rendering.
 */
class RosieMascotEngine(seed: Long = 0x6D2B79F5L) {

    private var lastState: MascotState = MascotState.IDLE
    private var stateAge: Double = 0.0
    private var animTime: Double = 0.0
    private var rotAngle: Double = 0.0
    private var pulsePhase: Double = 0.0
    private var prevPeak: Double = 0.0
    private var initialized: Boolean = false

    private var rng: Long = 0x6D2B79F5L
    private var idleAct: Int = 0 // 0:rest, 1:glance, 2:stretch, 3:breeze
    private var idleTimer: Double = 2.2
    private var idleActAge: Double = 0.0
    private var idleActDur: Double = 0.0
    private var glanceDx: Double = 0.0
    private var glanceDy: Double = 0.0

    private var blinkActive: Boolean = false
    private var blinkDouble: Boolean = false
    private var blinkAge: Double = 0.0
    private var blinkTimer: Double = 2.6

    private var silenceAge: Double = 0.0
    private var speechHeat: Double = 0.0
    private var smoothLevel: Double = 0.0
    private var smoothBright: Double = 0.0
    private var syllableRate: Double = 0.0
    private var lastOnsetAge: Double = 1.0
    private var cadencePhase: Double = 0.0
    private var waveOrigin: Int = 0
    private var waveAge: Double = 10.0
    private var waveStrength: Double = 0.0
    private var eagerBlade: Int = 0
    private var eagerAge: Double = 10.0
    private var eagerAmp: Double = 0.0
    private var surgeCooldown: Double = 0.0
    private var twirlTarget: Double = 0.0
    private var waitRippleAge: Double = 0.0
    private var scribblePhase: Double = 0.0
    private var wasWaiting: Boolean = false
    private var sentCelebrated: Boolean = false

    private var wakeAge: Double = 0.0
    private var wakeActive: Boolean = false

    private val leanS = RosieSpring2D()
    private val shakeXS = RosieSpring()
    private val hopYS = RosieSpring()
    private val squashS = RosieSpring()
    private val tiltS = RosieSpring()
    private val twirlS = RosieSpring()
    private val rotBoostS = RosieSpring()

    private val colorWS = Array(RosieMascotMath.MPAL_COUNT) { RosieSpring() }
    private val bloomS = RosieSpring()
    private val polishS = RosieSpring()
    private val editS = RosieSpring()
    private val pauseS = RosieSpring()
    private val sentS = RosieSpring()
    private val cancelS = RosieSpring()
    private val alertS = RosieSpring()

    private val petals = Array(RosieMascotMath.ROSE_PETALS) { PetalSoftBody() }

    // Scratch buffers (zero per-frame GC!)
    private val tmpLeanTgt = RosiePt2()
    private val tmpCurLean = RosiePt2()
    private val tmpBaseOff = RosiePt2()
    private val tmpTgtPts = Array(RosieMascotMath.PETAL_PTS) { RosiePt2() }
    private val tmpTb0 = RosiePt2()
    private val tmpTb1 = RosiePt2()
    private val tmpP0 = RosiePt2()
    private val tmpP1 = RosiePt2()
    private val tmpRadii = DoubleArray(RosieMascotMath.PETAL_PTS)
    private val tmpAngles = DoubleArray(RosieMascotMath.PETAL_PTS)
    private val tmpGlyphMeta = DoubleArray(3) // 0:t_br, 1:t_alpha, 2:t_glyph

    init {
        init(seed)
    }

    fun init(seed: Long = 0x6D2B79F5L) {
        lastState = MascotState.IDLE
        stateAge = 0.0
        animTime = 0.0
        rotAngle = 0.0
        pulsePhase = 0.0
        prevPeak = 0.0
        initialized = false

        rng = (if (seed != 0L) seed else 0x6D2B79F5L) and 0xFFFFFFFFL
        idleAct = 0
        idleTimer = 2.2
        idleActAge = 0.0
        idleActDur = 0.0
        glanceDx = 0.0
        glanceDy = 0.0

        blinkActive = false
        blinkDouble = false
        blinkAge = 0.0
        blinkTimer = 2.6

        silenceAge = 0.0
        speechHeat = 0.0
        smoothLevel = 0.0
        smoothBright = 0.0
        syllableRate = 0.0
        lastOnsetAge = 1.0
        cadencePhase = 0.0
        waveOrigin = 0
        waveAge = 10.0
        waveStrength = 0.0
        eagerBlade = 0
        eagerAge = 10.0
        eagerAmp = 0.0
        surgeCooldown = 0.0
        twirlTarget = 0.0
        waitRippleAge = 0.0
        scribblePhase = 0.0
        wasWaiting = false
        sentCelebrated = false

        wakeAge = 0.0
        wakeActive = false

        for (c in 0 until RosieMascotMath.MPAL_COUNT) {
            colorWS[c].init(if (c == RosieMascotMath.MPAL_ROSE) 1.0 else 0.0, 175.0, 26.5)
        }

        bloomS.init(0.22, 185.0, 19.8)
        polishS.init(0.00, 160.0, 19.0)
        editS.init(0.00, 210.0, 21.0)
        pauseS.init(0.00, 210.0, 22.0)
        sentS.init(0.00, 220.0, 21.0)
        cancelS.init(0.00, 220.0, 22.0)
        alertS.init(0.00, 220.0, 21.0)

        leanS.init(0.0, 0.0, 120.0, 15.6)
        shakeXS.init(0.0, 460.0, 19.0)
        hopYS.init(0.0, 310.0, 17.8)
        squashS.init(0.0, 290.0, 20.5)
        tiltS.init(0.0, 145.0, 16.5)
        twirlS.init(0.0, 135.0, 17.5)
        rotBoostS.init(0.0, 95.0, 16.5)

        val stiff = doubleArrayOf(265.0, 240.0, 185.0, 200.0, 182.0, 225.0)
        val damp = doubleArrayOf(24.8, 21.8, 15.8, 16.4, 15.6, 20.4)

        for (i in 0 until RosieMascotMath.ROSE_PETALS) {
            val stg = 1.0 + 0.052 * i.toDouble()
            val pr = petals[i]
            for (k in 0 until RosieMascotMath.PETAL_PTS) {
                pr.pts[k].init(0.0, 0.0, stiff[k] * stg, damp[k] * (0.97 + 0.015 * i.toDouble()))
            }
            pr.barP0.init(0.0, 0.0, 225.0 * stg, 20.5)
            pr.barP1.init(0.0, 0.0, 198.0 * stg, 18.2)
            pr.barRadius.init(0.062, 210.0, 21.0)
            pr.alpha.init(1.0, 185.0 * stg, 21.0)
            pr.glyphMode.init(0.0, 200.0, 21.0)
            pr.emphasis.init(0.0, 220.0, 19.5)
        }
    }

    fun triggerWake() {
        wakeActive = true
        wakeAge = 0.0
        idleAct = 0
        blinkActive = false
        squashS.velocity -= 1.9
        hopYS.velocity += 0.65
        rotBoostS.velocity += 2.4
    }

    fun triggerBlink(doubleBlink: Boolean = false) {
        blinkActive = true
        blinkDouble = doubleBlink
        blinkAge = 0.0
    }

    fun jiggleKick(strength: Double = 1.0) {
        val s = strength * 0.60
        for (i in 0 until RosieMascotMath.ROSE_PETALS) {
            val ang = -PI * 0.5 + i.toDouble() * (2.0 * PI / 5.0) + rotAngle + twirlS.value
            val ux = cos(ang)
            val uy = sin(ang)
            val nx = uy
            val ny = -ux
            petals[i].pts[3].x.velocity += ux * (1.45 * s)
            petals[i].pts[3].y.velocity += uy * (1.45 * s)
            petals[i].pts[2].x.velocity += (ux * 0.90 + nx * 0.65) * s
            petals[i].pts[2].y.velocity += (uy * 0.90 + ny * 0.65) * s
            petals[i].pts[4].x.velocity += (ux * 0.90 - nx * 0.65) * s
            petals[i].pts[4].y.velocity += (uy * 0.90 - ny * 0.65) * s
        }
    }

    private fun nextRand01(): Double {
        var x = if (rng != 0L) rng else 0x9E3779B9L
        x = (x xor ((x shl 13) and 0xFFFFFFFFL)) and 0xFFFFFFFFL
        x = (x xor (x ushr 17)) and 0xFFFFFFFFL
        x = (x xor ((x shl 5) and 0xFFFFFFFFL)) and 0xFFFFFFFFL
        rng = x
        return (x and 0x00FFFFFFL).toDouble() / 0x01000000L.toDouble()
    }

    private fun applyActingXform(
        px: Double,
        py: Double,
        scale: Double,
        squash: Double,
        tilt: Double,
        offset: RosiePt2,
        out: RosiePt2,
    ) {
        val sx = scale * (1.0 - squash)
        val sy = scale * (1.0 + squash)
        var x = px * sx
        var y = py * sy
        if (abs(tilt) > 1e-5) {
            val c = cos(tilt)
            val s = sin(tilt)
            val rx = x * c - y * s
            val ry = x * s + y * c
            x = rx
            y = ry
        }
        out.x = x + offset.x
        out.y = y + offset.y
    }

    private fun statePaletteSlot(st: MascotState): Int = when (st) {
        MascotState.EDITING -> RosieMascotMath.MPAL_GOLD
        MascotState.PAUSED -> RosieMascotMath.MPAL_CHALK
        MascotState.SENT -> RosieMascotMath.MPAL_SAGE
        MascotState.ALERT -> RosieMascotMath.MPAL_AMBER
        else -> RosieMascotMath.MPAL_ROSE
    }

    private fun makeApertureBladeTargets(
        ang: Double,
        irisR: Double,
        outerR: Double,
        spiralTwist: Double,
        fullness: Double,
        scale: Double,
        squash: Double,
        tilt: Double,
        offset: RosiePt2,
        outPts: Array<RosiePt2>,
    ) {
        val rIn = max(0.03, irisR)
        val rOut = max(rIn + 0.14, outerR)
        val rMid = rIn + (rOut - rIn) * 0.46
        val rHi = rIn + (rOut - rIn) * 0.86
        val fw = RosieMascotMath.clamp(fullness, -0.07, 0.07)

        tmpAngles[0] = -0.34
        tmpAngles[1] = 0.22 + spiralTwist * 0.14 + fw * 0.25
        tmpAngles[2] = 0.46 + spiralTwist * 0.40 + fw
        tmpAngles[3] = 0.10 + spiralTwist * 0.46
        tmpAngles[4] = -0.34 + spiralTwist * 0.36 - fw
        tmpAngles[5] = -0.44 + spiralTwist * 0.12 - fw * 0.25

        tmpRadii[0] = rIn * 1.06
        tmpRadii[1] = rIn * 1.04
        tmpRadii[2] = rHi
        tmpRadii[3] = rOut
        tmpRadii[4] = rHi * 0.96
        tmpRadii[5] = rMid

        for (k in 0 until RosieMascotMath.PETAL_PTS) {
            val a = ang + tmpAngles[k]
            applyActingXform(cos(a) * tmpRadii[k], sin(a) * tmpRadii[k], scale, squash, tilt, offset, outPts[k])
        }
    }

    private fun makeBarTargets(p0: RosiePt2, p1: RosiePt2, hw: Double, outPts: Array<RosiePt2>) {
        val dx = p1.x - p0.x
        val dy = p1.y - p0.y
        val len = hypot(dx, dy)
        if (len < 1e-4) {
            for (k in 0 until RosieMascotMath.PETAL_PTS) {
                val a = k.toDouble() * (2.0 * PI / RosieMascotMath.PETAL_PTS.toDouble())
                outPts[k].set(p0.x + cos(a) * hw, p0.y + sin(a) * hw)
            }
            return
        }
        val ux = dx / len
        val uy = dy / len
        val nx = uy
        val ny = -ux

        outPts[0].set(p0.x - ux * (hw * 0.85), p0.y - uy * (hw * 0.85))
        outPts[1].set(p0.x + dx * 0.05 + nx * hw, p0.y + dy * 0.05 + ny * hw)
        outPts[2].set(p0.x + dx * 0.95 + nx * hw, p0.y + dy * 0.95 + ny * hw)
        outPts[3].set(p1.x + ux * (hw * 0.85), p1.y + uy * (hw * 0.85))
        outPts[4].set(p0.x + dx * 0.95 - nx * hw, p0.y + dy * 0.95 - ny * hw)
        outPts[5].set(p0.x + dx * 0.05 - nx * hw, p0.y + dy * 0.05 - ny * hw)
    }

    private fun startNextIdleBehavior(forcedAct: Int = 0) {
        val act = if (forcedAct > 0) {
            forcedAct
        } else {
            val r = nextRand01()
            when {
                r < 0.42 -> 1 // Curious Glance
                r < 0.74 -> 3 // Breeze Ripple
                else -> 2 // Blossom Stretch
            }
        }
        idleAct = act
        idleActAge = 0.0
        when (act) {
            1 -> {
                val a = nextRand01() * 2.0 * PI
                glanceDx = cos(a) * 0.115
                glanceDy = sin(a) * 0.080
                idleActDur = 2.0 + nextRand01() * 1.0
            }
            2 -> idleActDur = 2.3
            else -> idleActDur = 1.6
        }
        idleTimer = 2.8 + nextRand01() * 2.4
    }

    private fun stepPaletteColors(st: MascotState, dt: Double, out: MascotPose) {
        val targetPal = statePaletteSlot(st)
        if (!initialized) {
            for (c in 0 until RosieMascotMath.MPAL_COUNT) {
                colorWS[c].reset(if (c == targetPal) 1.0 else 0.0)
            }
        }
        var wSum = 0.0
        for (c in 0 until RosieMascotMath.MPAL_COUNT) {
            val w = RosieMascotMath.clamp(colorWS[c].step(if (c == targetPal) 1.0 else 0.0, dt), 0.0, 1.0)
            out.colorW[c] = w
            wSum += w
        }
        if (wSum > 1e-6) {
            for (c in 0 until RosieMascotMath.MPAL_COUNT) out.colorW[c] /= wSum
        } else {
            out.colorW.fill(0.0)
            out.colorW[targetPal] = 1.0
        }
        for (ch in 0 until 3) {
            var acc = 0.0
            for (c in 0 until RosieMascotMath.MPAL_COUNT) {
                acc += out.colorW[c] * RosieMascotMath.PALETTE_RGB[c][ch]
            }
            out.accentRgb[ch] = RosieMascotMath.clamp(acc, 0.0, 1.0)
        }
    }

    private fun stepBlinkEnvelope(canAutoBlink: Boolean, playScale: Double, dt: Double): Double {
        if (canAutoBlink && !blinkActive && playScale > 0.2) {
            blinkTimer -= dt
            if (blinkTimer <= 0.0) {
                val dbl = nextRand01() < 0.38
                triggerBlink(dbl)
                blinkTimer = 3.8 + nextRand01() * 3.4
            }
        }
        if (!blinkActive) return 0.0

        blinkAge += dt
        val dur1 = 0.115
        val gap = 0.075
        val dur2 = 0.110

        if (blinkAge < dur1) {
            return sin((blinkAge / dur1) * PI).pow(0.85)
        }
        if (blinkDouble) {
            val t2 = blinkAge - (dur1 + gap)
            if (t2 < 0.0) return 0.0
            if (t2 < dur2) return sin((t2 / dur2) * PI).pow(0.85)
        }
        blinkActive = false
        return 0.0
    }

    private fun buildGlyphBlade(
        st: MascotState,
        i: Int,
        lvl: Double,
        playScale: Double,
        scale: Double,
        squash: Double,
        tilt: Double,
        baseOffset: RosiePt2,
    ) {
        var tBr = 0.062
        var tAlpha = 0.0
        val tGlyph = 1.0
        tmpP0.set(0.0, 0.0)
        tmpP1.set(0.0, 0.0)

        when (st) {
            MascotState.SENT -> {
                val arm2Go = stateAge >= 0.055
                when (i) {
                    0 -> {
                        tmpP0.set(-0.46, -0.02)
                        tmpP1.set(-0.14, 0.30)
                        tBr = 0.062
                        tAlpha = 1.0
                    }
                    1 -> {
                        tmpP0.set(-0.14, 0.30)
                        if (arm2Go) tmpP1.set(0.48, -0.34) else tmpP1.set(-0.10, 0.26)
                        tBr = 0.062
                        tAlpha = 1.0
                    }
                    else -> {
                        tmpP0.set(-0.14, 0.30)
                        tmpP1.set(-0.14, 0.30)
                    }
                }
            }
            MascotState.PAUSED -> {
                val hold = (0.020 + 0.012 * playScale) * sin(animTime * 2.0)
                if (i == 0) {
                    tmpP0.set(-0.22, -0.34 - hold)
                    tmpP1.set(-0.22, 0.34 - hold)
                    tBr = 0.076
                    tAlpha = 1.0
                } else if (i == 1) {
                    tmpP0.set(0.22, -0.34 + hold)
                    tmpP1.set(0.22, 0.34 + hold)
                    tBr = 0.076
                    tAlpha = 1.0
                }
            }
            MascotState.CANCELLED -> {
                if (i == 0) {
                    tmpP0.set(-0.35, -0.35)
                    tmpP1.set(0.35, 0.35)
                    tBr = 0.060
                    tAlpha = 1.0
                } else if (i == 1) {
                    tmpP0.set(-0.35, 0.35)
                    tmpP1.set(0.35, -0.35)
                    tBr = 0.060
                    tAlpha = 1.0
                }
            }
            MascotState.EDITING -> {
                val active = RosieMascotMath.clamp((lvl - 0.04) * 2.4, 0.0, 1.0) * (0.45 + 0.55 * playScale)
                val sx = (1.0 - active) * (0.035 * sin(animTime * 3.0)) +
                    active * (0.23 * sin(scribblePhase * 0.52) + 0.055 * sin(scribblePhase * 1.9))
                val sy = -active * (0.055 * abs(sin(scribblePhase * 1.35)) * (0.4 + 0.6 * lvl))
                val topSw = active * (0.065 * cos(scribblePhase * 0.52))
                if (i == 0) {
                    tmpP0.set(-0.20 + sx, 0.16 + sy)
                    tmpP1.set(0.32 + sx + topSw, -0.40 + sy)
                    tBr = 0.066
                    tAlpha = 1.0
                } else if (i == 1) {
                    val bw = 0.41 + 0.05 * active * lvl
                    tmpP0.set(-bw, 0.36)
                    tmpP1.set(bw, 0.36)
                    tBr = 0.056
                    tAlpha = 1.0
                }
            }
            else -> { // ALERT
                if (i == 0) {
                    tmpP0.set(0.0, -0.42)
                    tmpP1.set(0.0, 0.08)
                    tBr = 0.072
                    tAlpha = 1.0
                } else if (i == 1) {
                    tmpP0.set(0.0, 0.36)
                    tmpP1.set(0.0, 0.36)
                    tBr = 0.078
                    tAlpha = 1.0
                }
            }
        }

        applyActingXform(tmpP0.x, tmpP0.y, scale, squash, tilt, baseOffset, tmpTb0)
        applyActingXform(tmpP1.x, tmpP1.y, scale, squash, tilt, baseOffset, tmpTb1)
        if (tAlpha > 0.5) {
            makeBarTargets(tmpTb0, tmpTb1, tBr * scale, tmpTgtPts)
        } else {
            for (k in 0 until RosieMascotMath.PETAL_PTS) tmpTgtPts[k].copyFrom(tmpTb0)
        }
        tmpGlyphMeta[0] = tBr
        tmpGlyphMeta[1] = tAlpha
        tmpGlyphMeta[2] = tGlyph
    }

    fun step(inp: MascotInput, dtRaw: Double, out: MascotPose) {
        val dt = RosieMascotMath.clamp(dtRaw, 0.0005, 0.033)
        val playScale = if (inp.personality == MascotPersonality.CALM) 0.32 else 1.0
        animTime += dt

        if (inp.wakePulse) {
            triggerWake()
            inp.wakePulse = false
        }
        if (inp.blinkPulse) {
            triggerBlink(false)
            inp.blinkPulse = false
        }

        if (initialized && inp.state != lastState) {
            val prev = lastState
            stateAge = 0.0
            sentCelebrated = false
            when {
                inp.state == MascotState.LISTENING && prev == MascotState.IDLE -> triggerWake()
                inp.state == MascotState.CANCELLED -> {
                    shakeXS.velocity += 2.7
                    squashS.velocity -= 1.3 * playScale
                }
                inp.state == MascotState.ALERT -> {
                    hopYS.velocity -= 2.2
                    squashS.velocity += 2.1 * playScale
                }
                inp.state == MascotState.SENT -> {
                    hopYS.velocity -= 0.95
                    squashS.velocity -= 1.2 * playScale
                }
                else -> jiggleKick(0.45)
            }
        } else {
            stateAge += dt
        }
        lastState = inp.state

        if (inp.state == MascotState.SENT && !sentCelebrated && stateAge >= 0.16) {
            sentCelebrated = true
            hopYS.velocity -= 1.05 * playScale
            squashS.velocity += 1.75 * playScale
            tiltS.velocity += 1.15 * playScale
        }

        stepPaletteColors(inp.state, dt, out)

        var wakeBloomDelta = 0.0
        var wakeTwistDelta = 0.0
        var wakeSquashTgt = 0.0
        if (wakeActive) {
            wakeAge += dt
            if (wakeAge < 0.072) {
                val u = wakeAge / 0.072
                wakeBloomDelta = -0.20 * sin(u * PI)
                wakeTwistDelta = 0.24 * u
                wakeSquashTgt = -0.14 * sin(u * PI) * playScale
            } else if (wakeAge < 0.56) {
                val u = (wakeAge - 0.072) / 0.488
                if (u < 0.08 && hopYS.velocity > -0.5) {
                    hopYS.velocity -= 1.65 * playScale
                    squashS.velocity += 2.20 * playScale
                }
                wakeBloomDelta = 0.44 * sin((1.0 - u) * PI * 0.5)
                wakeTwistDelta = -0.24 * (1.0 - u)
            } else {
                wakeActive = false
            }
        }

        val rawLvl = RosieMascotMath.clamp(inp.voiceLevel, 0.0, 1.0)
        val peak = RosieMascotMath.clamp(inp.voicePeak, 0.0, 1.0)
        val bright = RosieMascotMath.clamp(inp.voiceBrightness, 0.0, 1.0)

        val atk = 1.0 - exp(-dt * 28.0)
        val rel = 1.0 - exp(-dt * 7.5)
        smoothLevel += (rawLvl - smoothLevel) * (if (rawLvl > smoothLevel) atk else rel)
        smoothBright += (bright - smoothBright) * (1.0 - exp(-dt * 12.0))
        val lvl = smoothLevel

        var bandSum = 0.0
        var bandWeighted = 0.0
        var domBlade = 0
        var domVal = -1.0
        for (i in 0 until RosieMascotMath.ROSE_PETALS) {
            val b = RosieMascotMath.clamp(inp.bandEnergy[i], 0.0, 1.0)
            bandSum += b
            bandWeighted += b * (i.toDouble() - 2.0) * 0.5
            if (b > domVal) {
                domVal = b
                domBlade = i
            }
        }
        val spectralTilt = if (bandSum > 0.08) RosieMascotMath.clamp(bandWeighted / bandSum, -1.0, 1.0) else 0.0

        lastOnsetAge += dt
        waveAge += dt
        eagerAge += dt
        if (surgeCooldown > 0.0) surgeCooldown -= dt
        if (lastOnsetAge > 0.28) syllableRate *= exp(-dt * 2.2)

        val onset = peak - prevPeak
        prevPeak = peak * 0.70 + prevPeak * 0.30

        if (inp.state == MascotState.EDITING && lvl > 0.04) {
            scribblePhase += dt * (8.5 + 10.5 * lvl)
        }

        if (inp.state == MascotState.LISTENING) {
            val voicePresent = rawLvl > 0.035 || peak > 0.085
            if (voicePresent) {
                if (wasWaiting && silenceAge > 0.72) {
                    hopYS.velocity -= 1.35 * playScale
                    squashS.velocity += 2.40 * playScale
                    rotBoostS.velocity += 1.60
                    blinkActive = false
                    waveOrigin = domBlade
                    waveAge = 0.0
                    waveStrength = RosieMascotMath.clamp(0.50 + 0.50 * rawLvl, 0.50, 1.0)
                    eagerBlade = domBlade
                    eagerAge = 0.0
                    eagerAmp = 0.90
                }
                wasWaiting = false
                silenceAge = 0.0
                waitRippleAge = 0.0
                speechHeat = RosieMascotMath.clamp(speechHeat + dt * 4.2, 0.0, 1.0)
            } else {
                silenceAge += dt
                speechHeat = RosieMascotMath.clamp(speechHeat - dt * 1.15, 0.0, 1.0)
                if (silenceAge > 0.72) {
                    wasWaiting = true
                    waitRippleAge += dt
                }
            }

            if (initialized && onset > 0.055 && lastOnsetAge > 0.075 && (rawLvl > 0.04 || peak > 0.12)) {
                val instHz = RosieMascotMath.clamp(1.0 / max(lastOnsetAge, 0.12), 0.5, 7.5)
                syllableRate = syllableRate * 0.58 + instHz * 0.42
                lastOnsetAge = 0.0

                val activeB = if (domVal > 0.06) domBlade else ((waveOrigin + 1) % RosieMascotMath.ROSE_PETALS)
                waveOrigin = activeB
                waveAge = 0.0
                waveStrength = RosieMascotMath.clamp(0.36 + onset * 2.2 + 0.35 * rawLvl, 0.32, 1.0)

                eagerBlade = activeB
                eagerAge = 0.0
                eagerAmp = RosieMascotMath.clamp(0.45 + 0.55 * rawLvl + 0.8 * onset, 0.40, 1.0)

                val beat = RosieMascotMath.clamp(onset * 2.4 + 0.35 * rawLvl, 0.0, 1.0)
                hopYS.velocity -= 0.62 * beat * playScale
                squashS.velocity += 0.95 * beat * playScale

                if ((rawLvl > 0.62 || peak > 0.80) && surgeCooldown <= 0.0 && playScale > 0.5) {
                    twirlTarget += 2.0 * PI / 5.0
                    surgeCooldown = 0.95
                    hopYS.velocity -= 1.10 * playScale
                    squashS.velocity += 1.65 * playScale
                } else if (onset > 0.16 || peak > 0.72) {
                    rotBoostS.velocity += 1.15 + 1.40 * peak
                }

                for (i in 0 until RosieMascotMath.ROSE_PETALS) {
                    val b = RosieMascotMath.clamp(inp.bandEnergy[i], 0.0, 1.0)
                    val imp = onset * (0.42 + 0.95 * b)
                    val ang = -PI * 0.5 + i.toDouble() * (2.0 * PI / 5.0) + rotAngle + twirlS.value
                    val ux = cos(ang)
                    val uy = sin(ang)
                    val nx = uy
                    val ny = -ux
                    petals[i].pts[3].x.velocity += ux * imp * 1.15
                    petals[i].pts[3].y.velocity += uy * imp * 1.15
                    petals[i].pts[2].x.velocity += (ux * 0.72 + nx * 0.28) * imp
                    petals[i].pts[2].y.velocity += (uy * 0.72 + ny * 0.28) * imp
                    petals[i].pts[4].x.velocity += (ux * 0.72 - nx * 0.28) * imp
                    petals[i].pts[4].y.velocity += (uy * 0.72 - ny * 0.28) * imp
                }
            }
        } else {
            silenceAge = 0.0
            waitRippleAge = 0.0
            wasWaiting = false
            speechHeat = RosieMascotMath.clamp(speechHeat - dt * 2.5, 0.0, 1.0)
        }

        val cadenceHz = 2.4 + RosieMascotMath.clamp(syllableRate, 0.0, 6.5) * 0.95
        cadencePhase += dt * (2.0 * PI * cadenceHz * (0.25 + 0.75 * speechHeat))

        val canBlink = (inp.state == MascotState.IDLE && !wakeActive) ||
            (inp.state == MascotState.LISTENING && silenceAge > 1.8 && !wakeActive)
        val blinkClose = stepBlinkEnvelope(canBlink, playScale, dt)

        tmpLeanTgt.set(0.0, 0.0)
        var tgtTilt = 0.0
        var tgtSquash = wakeSquashTgt - 0.13 * blinkClose * playScale
        var actingSc = 1.0
        var earPerk = 0.0
        var idleStretch = 0.0
        var breezePos = -10.0
        var rapidMix = 0.0
        var whisperMix = 0.0
        var mood = MascotMood.REST

        when (inp.state) {
            MascotState.IDLE -> {
                if (wakeActive) {
                    mood = MascotMood.WAKE_PERK
                    earPerk = 0.75 * playScale
                } else if (blinkClose > 0.08) {
                    mood = MascotMood.BLINK
                } else if (idleAct > 0) {
                    idleActAge += dt
                    val u = RosieMascotMath.clamp(idleActAge / max(0.001, idleActDur), 0.0, 1.0)
                    when (idleAct) {
                        1 -> {
                            val env = sin(u * PI)
                            tmpLeanTgt.set(glanceDx * env, glanceDy * env)
                            tgtTilt = (glanceDx * 1.15) * env * playScale
                            earPerk = 0.55 * env * playScale
                            mood = MascotMood.GLANCE
                        }
                        2 -> {
                            idleStretch = 0.42 * sin(u * PI).pow(1.3)
                            tgtSquash += 0.08 * sin(u * PI) * playScale
                            mood = MascotMood.STRETCH
                        }
                        else -> {
                            breezePos = u * 6.5 - 0.75
                            mood = MascotMood.BREEZE
                        }
                    }
                    if (u >= 1.0) idleAct = 0
                } else {
                    idleTimer -= dt
                    if (idleTimer <= 0.0) startNextIdleBehavior(0)
                    mood = MascotMood.REST
                }
            }
            MascotState.LISTENING -> {
                if (wakeActive) {
                    mood = MascotMood.WAKE_PERK
                    earPerk = 0.85 * playScale
                } else if (silenceAge > 0.72) {
                    if (silenceAge > 5.0) {
                        val pt = silenceAge - 5.0
                        val look = sin(pt * 1.15)
                        val shaped = (if (look >= 0.0) 1.0 else -1.0) * abs(look).pow(0.75)
                        tmpLeanTgt.set(0.105 * shaped * playScale, -0.025 * abs(shaped))
                        tgtTilt = 0.15 * shaped * playScale
                        earPerk = 0.70 * playScale
                        mood = if (blinkClose > 0.12) MascotMood.BLINK else MascotMood.PEEKING
                    } else {
                        val sw = sin(animTime * 1.45)
                        tmpLeanTgt.set(0.045 * sw, -0.022 * cos(animTime * 1.45))
                        tgtTilt = (0.12 + 0.04 * sw) * playScale
                        earPerk = 0.65 * playScale
                        mood = if (blinkClose > 0.12) MascotMood.BLINK else MascotMood.WAITING
                    }
                    if (silenceAge > 2.4) {
                        val cyc = waitRippleAge % 2.35
                        if (cyc < 1.15) breezePos = (cyc / 1.15) * 6.0 - 0.5
                    }
                } else if (lvl > 0.62 || peak > 0.80) {
                    tmpLeanTgt.set(spectralTilt * 0.045, -0.038 * lvl)
                    tgtTilt = spectralTilt * 0.09 * playScale
                    tgtSquash += 0.055 * lvl * playScale
                    mood = MascotMood.SURGE
                } else if (syllableRate > 3.5 && lvl > 0.18) {
                    rapidMix = RosieMascotMath.clamp((syllableRate - 3.0) / 2.2, 0.0, 1.0)
                    tmpLeanTgt.set(
                        spectralTilt * 0.050 + 0.026 * sin(cadencePhase * 0.5) * playScale,
                        0.022 * sin(cadencePhase) * playScale,
                    )
                    tgtTilt = 0.11 * sin(cadencePhase * 0.5) * playScale
                    mood = MascotMood.RAPID
                } else if (lvl > 0.18) {
                    tmpLeanTgt.set(
                        spectralTilt * 0.046,
                        0.018 * sin(cadencePhase * 0.65) * playScale - 0.012 * lvl,
                    )
                    tgtTilt = (spectralTilt * 0.08 + 0.05 * sin(cadencePhase * 0.5)) * playScale
                    mood = MascotMood.SPEAKING
                } else {
                    whisperMix = 1.0
                    actingSc = 1.0 - 0.07 * playScale
                    earPerk = 0.60 * playScale
                    tmpLeanTgt.set(spectralTilt * 0.025 + 0.020 * playScale, 0.032 * playScale)
                    tgtTilt = 0.11 * playScale
                    mood = MascotMood.WHISPER
                }
            }
            MascotState.POLISHING -> mood = MascotMood.ORBIT
            MascotState.EDITING -> mood = if (lvl > 0.05) MascotMood.SCRIBBLE else MascotMood.EDIT
            MascotState.PAUSED -> mood = MascotMood.PAUSED
            MascotState.SENT -> {
                if (sentCelebrated) tgtTilt = 0.065 * playScale
                mood = MascotMood.SENT
            }
            MascotState.CANCELLED -> {
                if (stateAge < 0.22) actingSc = 1.0 - 0.09 * sin((stateAge / 0.22) * PI) * playScale
                mood = MascotMood.CANCELLED
            }
            MascotState.ALERT -> mood = MascotMood.ALERT
        }

        leanS.stepInto(tmpLeanTgt, dt, tmpCurLean)
        val shakeX = shakeXS.step(0.0, dt)
        val hopY = hopYS.step(0.0, dt)
        val squash = RosieMascotMath.clamp(squashS.step(tgtSquash, dt), -0.22, 0.22)
        val tilt = RosieMascotMath.clamp(tiltS.step(tgtTilt, dt), -0.26, 0.26)
        val twirl = twirlS.step(twirlTarget, dt)
        val rotBoost = RosieMascotMath.clamp(rotBoostS.step(0.0, dt), -0.5, 3.2)

        var tBloom = 0.0
        when (inp.state) {
            MascotState.IDLE -> tBloom = 0.20 + 0.035 * sin(animTime * 1.35) + idleStretch + wakeBloomDelta
            MascotState.LISTENING -> {
                tBloom = when (mood) {
                    MascotMood.WAITING, MascotMood.PEEKING -> 0.34 + 0.045 * sin(animTime * 2.15)
                    MascotMood.WHISPER -> 0.34 + 0.28 * lvl
                    MascotMood.SURGE -> 0.62 + 0.52 * lvl
                    else -> 0.48 + 0.56 * lvl + 0.06 * rapidMix
                } + wakeBloomDelta
            }
            MascotState.POLISHING -> tBloom = 0.33 + 0.10 * sin(animTime * 3.4)
            else -> tBloom = 0.0
        }

        val bloom = RosieMascotMath.clamp(bloomS.step(tBloom, dt), 0.0, 1.24)
        val polish = RosieMascotMath.clamp(polishS.step(if (inp.state == MascotState.POLISHING) 1.0 else 0.0, dt), 0.0, 1.0)
        val editM = RosieMascotMath.clamp(editS.step(if (inp.state == MascotState.EDITING) 1.0 else 0.0, dt), 0.0, 1.0)
        val paused = RosieMascotMath.clamp(pauseS.step(if (inp.state == MascotState.PAUSED) 1.0 else 0.0, dt), 0.0, 1.0)
        val sent = RosieMascotMath.clamp(sentS.step(if (inp.state == MascotState.SENT) 1.0 else 0.0, dt), 0.0, 1.0)
        val cancel = RosieMascotMath.clamp(cancelS.step(if (inp.state == MascotState.CANCELLED) 1.0 else 0.0, dt), 0.0, 1.0)
        val alert = RosieMascotMath.clamp(alertS.step(if (inp.state == MascotState.ALERT) 1.0 else 0.0, dt), 0.0, 1.0)

        val isGlyph = inp.state == MascotState.EDITING ||
            inp.state == MascotState.PAUSED ||
            inp.state == MascotState.SENT ||
            inp.state == MascotState.CANCELLED ||
            inp.state == MascotState.ALERT

        val polishCadence = 0.85 + 1.55 * (0.5 + 0.5 * sin(animTime * 3.4)).pow(1.6)
        val listenSpin = if (inp.state == MascotState.LISTENING) {
            0.07 + 0.38 * lvl + 0.36 * rapidMix + 0.55 * max(0.0, rotBoost)
        } else {
            0.0
        }
        val rotVel = if (isGlyph) {
            0.0
        } else {
            0.03 + 0.14 * idleStretch + listenSpin + polishCadence * polish + (if (wakeActive) 1.15 else 0.0)
        }
        rotAngle += dt * rotVel
        pulsePhase += dt * (2.2 + 3.0 * polish + 2.0 * whisperMix)

        out.state = inp.state
        out.mood = mood
        out.animTime = animTime
        out.bloomOpen = bloom
        out.polishMorph = polish
        out.editMorph = editM
        out.pauseMorph = paused
        out.sentMorph = sent
        out.cancelMorph = cancel
        out.alertMorph = alert

        tmpBaseOff.set(
            tmpCurLean.x + shakeX,
            tmpCurLean.y + hopY + 0.03 * (1.0 - polish) * (if (!isGlyph) 1.0 else 0.0),
        )

        var eagerEnv = 0.0
        if (inp.state == MascotState.LISTENING && eagerAge < 0.38 && eagerAmp > 0.01) {
            val u = eagerAge / 0.38
            eagerEnv = eagerAmp * sin(u * PI).pow(0.65) * (1.0 - 0.30 * u) * playScale
        }

        for (i in 0 until RosieMascotMath.ROSE_PETALS) {
            tmpTb0.copyFrom(tmpBaseOff)
            tmpTb1.copyFrom(tmpBaseOff)
            var tBr = 0.062
            var tAlpha = 1.0
            var tGlyph = 0.0
            var tEmph = 0.0

            if (isGlyph) {
                buildGlyphBlade(inp.state, i, lvl, playScale, actingSc, squash * 0.65, tilt, tmpBaseOff)
                tBr = tmpGlyphMeta[0]
                tAlpha = tmpGlyphMeta[1]
                tGlyph = tmpGlyphMeta[2]
            } else {
                val isListen = inp.state == MascotState.LISTENING
                val band = if (isListen) RosieMascotMath.clamp(inp.bandEnergy[i], 0.0, 1.0) else 0.0
                val ang = -PI * 0.5 + i.toDouble() * (2.0 * PI / 5.0) + rotAngle + twirl

                var sylWave = 0.0
                if (isListen && waveAge < 0.44 && waveStrength > 0.01) {
                    val hop = (i - waveOrigin + RosieMascotMath.ROSE_PETALS) % RosieMascotMath.ROSE_PETALS
                    val tBlade = waveAge - hop.toDouble() * 0.038
                    if (tBlade > 0.0 && tBlade < 0.22) {
                        sylWave = waveStrength * sin((tBlade / 0.22) * PI) * (1.0 - 0.14 * hop.toDouble())
                    }
                }

                var eagerReach = 0.0
                var eagerLean = 0.0
                if (eagerEnv > 0.01) {
                    val relI = (i - eagerBlade + RosieMascotMath.ROSE_PETALS) % RosieMascotMath.ROSE_PETALS
                    when (relI) {
                        0 -> eagerReach = 0.145 * eagerEnv
                        1 -> eagerLean = -0.055 * eagerEnv
                        4 -> eagerLean = 0.055 * eagerEnv
                    }
                }

                var cadenceBob = 0.0
                if (isListen && rapidMix > 0.01) {
                    val parity = if (i % 2 == 0) 1.0 else -1.0
                    cadenceBob = rapidMix * parity * 0.062 * sin(cadencePhase) * (0.5 + 0.5 * playScale)
                }

                var whisperWave = 0.0
                if (isListen && whisperMix > 0.01) {
                    var ph = (i.toDouble() - pulsePhase * 0.65) % 5.0
                    if (ph < 0.0) ph += 5.0
                    if (ph > 2.5) ph = 5.0 - ph
                    whisperWave = whisperMix * (0.28 + 0.72 * lvl) * RosieMascotMath.clamp(1.0 - ph * 0.72, 0.0, 1.0)
                }

                var earLift = 0.0
                if (earPerk > 0.01) {
                    val upAlign = max(0.0, -sin(ang))
                    earLift = 0.085 * earPerk * upAlign
                }

                var glanceBoost = 0.0
                if (hypot(tmpCurLean.x, tmpCurLean.y) > 0.005) {
                    glanceBoost = (cos(ang) * tmpCurLean.x + sin(ang) * tmpCurLean.y) * 0.72
                }

                var breezeLift = 0.0
                if (breezePos > -5.0) {
                    val d = abs(i.toDouble() - breezePos)
                    if (d < 1.25) breezeLift = cos(d * (PI * 0.5 / 1.25))
                }

                val angFlex = if (isListen) {
                    0.050 * (band - 0.30) + 0.055 * sylWave + eagerLean - 0.030 * cadenceBob
                } else {
                    0.035 * breezeLift
                }
                val bladeAng = ang + RosieMascotMath.clamp(angFlex, -0.105, 0.105)

                val brightBias = if (isListen) (smoothBright - 0.42) else 0.0
                var irisR = 0.17 + 0.145 * bloom + 0.055 * band + 0.032 * sylWave + 0.030 * breezeLift - 0.032 * whisperMix
                var outerR = 0.66 + 0.245 * bloom + 0.140 * band + 0.085 * sylWave + eagerReach +
                    cadenceBob + 0.045 * whisperWave + earLift + 0.075 * breezeLift + glanceBoost
                var twist = 0.58 - 0.23 * bloom + 0.26 * polish + wakeTwistDelta +
                    0.16 * brightBias - 0.12 * sylWave - 0.10 * breezeLift + 0.08 * (band - 0.35)
                val fullness = if (isListen) {
                    0.042 * (band - 0.25) + 0.042 * sylWave + 0.030 * eagerReach / 0.145 - 0.036 * brightBias - 0.025 * whisperMix
                } else {
                    0.025 * breezeLift
                }

                if (blinkClose > 0.005) {
                    irisR *= (1.0 - 0.78 * blinkClose)
                    outerR *= (1.0 - 0.22 * blinkClose)
                    twist += 0.34 * blinkClose
                }

                makeApertureBladeTargets(
                    bladeAng, irisR, outerR, twist, fullness,
                    actingSc, squash, tilt, tmpBaseOff, tmpTgtPts,
                )
                tmpTb0.copyFrom(tmpTgtPts[0])
                tmpTb1.copyFrom(tmpTgtPts[3])

                var phaseD = (i.toDouble() - pulsePhase) % 5.0
                if (phaseD < 0.0) phaseD += 5.0
                if (phaseD > 2.5) phaseD = 5.0 - phaseD
                val pWave = polish * RosieMascotMath.clamp(1.0 - phaseD * 0.68, 0.0, 1.0)
                tEmph = RosieMascotMath.clamp(
                    pWave + 0.55 * band + 0.68 * sylWave + 0.65 * (eagerReach / 0.145) +
                        0.55 * whisperWave + 0.70 * breezeLift + (if (wakeActive) 0.55 else 0.0),
                    0.0, 1.0,
                )
            }

            val pr = petals[i]
            val outPetal = out.petals[i]
            if (!initialized) {
                for (k in 0 until RosieMascotMath.PETAL_PTS) pr.pts[k].snap(tmpTgtPts[k])
                pr.barP0.snap(tmpTb0)
                pr.barP1.snap(tmpTb1)
                pr.barRadius.reset(tBr)
                pr.alpha.reset(tAlpha)
                pr.glyphMode.reset(tGlyph)
                pr.emphasis.reset(tEmph)
            }

            for (k in 0 until RosieMascotMath.PETAL_PTS) {
                pr.pts[k].stepInto(tmpTgtPts[k], dt, outPetal.pts[k])
            }
            pr.barP0.stepInto(tmpTb0, dt, outPetal.barP0)
            pr.barP1.stepInto(tmpTb1, dt, outPetal.barP1)
            outPetal.barRadius = RosieMascotMath.clamp(pr.barRadius.step(tBr, dt), 0.02, 0.14)
            outPetal.alpha = RosieMascotMath.clamp(pr.alpha.step(tAlpha, dt), 0.0, 1.0)
            outPetal.glyphMode = RosieMascotMath.clamp(pr.glyphMode.step(tGlyph, dt), 0.0, 1.0)
            outPetal.emphasis = RosieMascotMath.clamp(pr.emphasis.step(tEmph, dt), 0.0, 1.0)
        }

        initialized = true
    }
}
