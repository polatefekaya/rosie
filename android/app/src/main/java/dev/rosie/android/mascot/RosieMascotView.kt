package dev.rosie.android.mascot

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.os.SystemClock
import android.view.MotionEvent
import android.view.View
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosiePalettes
import kotlin.math.min

/**
 * Interactive 60/120 Hz Wild-Rose Mascot View.
 *
 * Powers the hero centerpiece in Chat, live agent indicator in Agent Studio, voice enrollment orb,
 * and Theme/Personality previewer in Settings with zero per-frame allocations.
 */
class RosieMascotView(
    context: Context,
    seed: Long = SystemClock.uptimeMillis() xor 0x6D2B79F5L,
) : View(context) {

    var onMascotTap: (() -> Unit)? = null
    var onMoodChanged: ((MascotMood) -> Unit)? = null
    var drawAmbientHalo: Boolean = true
    var haloAlpha: Float = 0.34f
    var radiusFraction: Float = 0.34f

    private val engine = RosieMascotEngine(seed)
    private val renderer = RosieMascotRenderer()
    private val input = MascotInput()
    private val pose = MascotPose()

    private val audioLock = Any()
    private val pendingAudio = MascotAudioFrame()
    private var hasPendingAudio = false

    private var paletteName: String = "rose"
    private var colorMode: String = "theme"
    private var privacyHalo: Int = VwpProtocol.HALO_OWNER
    private var active: Boolean = true
    private var lastFrameMs: Long = 0L
    private var lastReportedMood: MascotMood = MascotMood.REST
    private var lastTapMs: Long = 0L

    fun setState(state: MascotState) {
        if (input.state != state) {
            input.state = state
            invalidate()
        }
    }

    fun getState(): MascotState = input.state

    fun setPersonality(personality: MascotPersonality) {
        input.personality = personality
    }

    fun setPersonalityName(name: String) {
        input.personality = if (name.equals("calm", ignoreCase = true)) {
            MascotPersonality.CALM
        } else {
            MascotPersonality.PLAYFUL
        }
    }

    fun setTheme(palette: String) {
        paletteName = palette.lowercase()
        invalidate()
    }

    fun setColorMode(mode: String) {
        val next = mode.lowercase()
        if (colorMode != next) {
            colorMode = next
            invalidate()
        }
    }

    fun setPrivacyHalo(halo: Int) {
        if (privacyHalo != halo) {
            privacyHalo = halo
            invalidate()
        }
    }

    fun feedAudio(frame: MascotAudioFrame) {
        synchronized(audioLock) {
            pendingAudio.copyFrom(frame)
            hasPendingAudio = true
        }
    }

    fun feedLevel(level01: Float, peak01: Float = level01, brightness01: Float = 0.35f) {
        val lvl = level01.toDouble().coerceIn(0.0, 1.0)
        val pk = peak01.toDouble().coerceIn(0.0, 1.0)
        val br = brightness01.toDouble().coerceIn(0.0, 1.0)
        synchronized(audioLock) {
            pendingAudio.voiceLevel = lvl
            pendingAudio.voicePeak = pk
            pendingAudio.voiceBrightness = br
            for (i in 0 until RosieMascotMath.ROSE_PETALS) {
                val shape = 0.72 + 0.28 * kotlin.math.sin(i * 1.15 + SystemClock.uptimeMillis() * 0.008)
                pendingAudio.bandEnergy[i] = (lvl * shape).coerceIn(0.0, 1.0)
            }
            hasPendingAudio = true
        }
    }

    fun clearAudio() {
        synchronized(audioLock) {
            pendingAudio.reset()
            hasPendingAudio = true
        }
    }

    fun triggerWake() {
        input.wakePulse = true
        postInvalidateOnAnimation()
    }

    fun triggerBlink(doubleBlink: Boolean = false) {
        engine.triggerBlink(doubleBlink)
        postInvalidateOnAnimation()
    }

    fun jiggle(strength: Double = 0.85) {
        engine.jiggleKick(strength)
        postInvalidateOnAnimation()
    }

    fun currentMood(): MascotMood = pose.mood

    fun setActive(isActive: Boolean) {
        active = isActive
        if (active) {
            lastFrameMs = SystemClock.elapsedRealtime()
            postInvalidateOnAnimation()
        }
    }

    override fun onAttachedToWindow() {
        super.onAttachedToWindow()
        lastFrameMs = SystemClock.elapsedRealtime()
        if (active) postInvalidateOnAnimation()
    }

    override fun onDetachedFromWindow() {
        active = false
        super.onDetachedFromWindow()
    }

    override fun onTouchEvent(event: MotionEvent): Boolean {
        if (event.actionMasked == MotionEvent.ACTION_DOWN) {
            return true
        }
        if (event.actionMasked == MotionEvent.ACTION_UP) {
            val now = SystemClock.elapsedRealtime()
            if (now - lastTapMs < 320L) {
                engine.triggerBlink(true)
            } else {
                engine.jiggleKick(0.75)
                onMascotTap?.invoke()
            }
            lastTapMs = now
            return true
        }
        return super.onTouchEvent(event)
    }

    private fun resolvedPrimaryColor(): Int {
        return when (privacyHalo) {
            VwpProtocol.HALO_INCOGNITO -> Color.rgb(164, 134, 248) // calm violet incognito halo
            VwpProtocol.HALO_LOCKED -> Color.rgb(239, 98, 108) // soft crimson lock
            VwpProtocol.HALO_APPROVAL -> Color.rgb(242, 168, 66) // warm approval amber
            else -> when (colorMode) {
                "rose" -> Color.rgb(227, 87, 110) // signature Wild Rose Crimson
                "ink" -> Color.rgb(242, 245, 250) // crisp chalk ink
                else -> RosiePalettes.primaryMascotColor(paletteName)
            }
        }
    }

    override fun onDraw(canvas: Canvas) {
        val w = width.toFloat()
        val h = height.toFloat()
        if (w <= 0f || h <= 0f) return

        val now = SystemClock.elapsedRealtime()
        val dt = if (lastFrameMs > 0L) ((now - lastFrameMs) / 1000.0).coerceIn(0.001, 0.033) else 0.016
        lastFrameMs = now

        synchronized(audioLock) {
            if (hasPendingAudio) {
                input.applyAudio(pendingAudio)
                hasPendingAudio = false
            }
        }

        engine.step(input, dt, pose)

        if (pose.mood != lastReportedMood) {
            lastReportedMood = pose.mood
            onMoodChanged?.invoke(pose.mood)
        }

        val radius = min(w, h) * radiusFraction
        renderer.draw(
            canvas = canvas,
            cx = w * 0.5f,
            cy = h * 0.5f,
            radius = radius,
            pose = pose,
            accentColorOpt = resolvedPrimaryColor(),
            useAccent = true,
            drawHalo = drawAmbientHalo,
            haloAlpha = haloAlpha,
        )

        if (active && isAttachedToWindow) {
            postInvalidateOnAnimation()
        }
    }
}
