package dev.rosie.android.ime

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.os.Build
import dev.rosie.android.net.RosieAudioEncoder
import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * Low-latency 16 kHz mono 20 ms AudioRecord capture thread.
 *
 * Uses an adaptive floor/peak dB envelope so quieter Android VOICE_RECOGNITION
 * mics drive the HUD waveform cleanly without clipping or going flat, and never
 * posts onto the UI Handler (the HUD samples the lock-free volatile level on VSync).
 */
class RosieMicRecorder(
    private val onAudioChunk: (samples: ShortArray, count: Int, level01: Float) -> Unit,
) {
    @Volatile private var running = false
    private var thread: Thread? = null

    private var adaptiveFloorDb = -52.0
    private var adaptivePeakDb = -16.0

    @SuppressLint("MissingPermission")
    fun start(): Boolean {
        if (running) return true
        val minBuf = AudioRecord.getMinBufferSize(
            RosieAudioEncoder.SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (minBuf <= 0) return false

        val bufSize = max(minBuf, RosieAudioEncoder.FRAME_SAMPLES * 8)
        // Prefer UNPROCESSED (API 24+) to preserve natural vocal timbre/formants for neural speaker ID
        // without aggressive OEM voice DSP; fall back cleanly to VOICE_RECOGNITION then MIC.
        val sources = buildList {
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.N) {
                add(MediaRecorder.AudioSource.UNPROCESSED)
            }
            add(MediaRecorder.AudioSource.VOICE_RECOGNITION)
            add(MediaRecorder.AudioSource.MIC)
        }
        var recorder: AudioRecord? = null
        for (src in sources) {
            val candidate = try {
                AudioRecord(
                    src,
                    RosieAudioEncoder.SAMPLE_RATE,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    bufSize,
                )
            } catch (_: Throwable) {
                null
            }
            if (candidate != null && candidate.state == AudioRecord.STATE_INITIALIZED) {
                recorder = candidate
                break
            }
            try {
                candidate?.release()
            } catch (_: Throwable) {
            }
        }
        if (recorder == null) return false

        adaptiveFloorDb = -52.0
        adaptivePeakDb = -16.0
        running = true
        thread = Thread({
            val buf = ShortArray(RosieAudioEncoder.FRAME_SAMPLES)
            try {
                recorder.startRecording()
                while (running) {
                    val n = recorder.read(buf, 0, buf.size)
                    if (n > 0) {
                        val lvl = measureLevel(buf, n)
                        onAudioChunk(buf, n, lvl)
                    }
                }
            } catch (_: Throwable) {
            } finally {
                try {
                    recorder.stop()
                } catch (_: Throwable) {
                }
                recorder.release()
            }
        }, "rosie-mic").apply {
            priority = Thread.MAX_PRIORITY
            start()
        }
        return true
    }

    fun stop() {
        running = false
        try {
            thread?.join(600)
        } catch (_: InterruptedException) {
        }
        thread = null
    }

    private fun measureLevel(samples: ShortArray, n: Int): Float {
        var sumSq = 0.0
        var peak = 0.0
        for (i in 0 until n) {
            val s = samples[i] / 32768.0
            sumSq += s * s
            val a = abs(s)
            if (a > peak) peak = a
        }
        val rms = sqrt(sumSq / n.toDouble())
        val rmsDb = if (rms > 1e-6) 20.0 * log10(rms) else -90.0
        val peakDb = if (peak > 1e-6) 20.0 * log10(peak) else -90.0
        val effDb = rmsDb * 0.50 + peakDb * 0.50

        // Fast-attack, slow-release adaptive dynamic range for any phone mic gain
        adaptivePeakDb = if (effDb > adaptivePeakDb) {
            adaptivePeakDb * 0.40 + effDb * 0.60
        } else {
            adaptivePeakDb * 0.992 + effDb * 0.008
        }.coerceIn(-30.0, -4.0)

        adaptiveFloorDb = if (effDb < adaptiveFloorDb) {
            adaptiveFloorDb * 0.75 + effDb * 0.25
        } else if (effDb < adaptiveFloorDb + 6.0) {
            adaptiveFloorDb * 0.96 + effDb * 0.04
        } else {
            adaptiveFloorDb
        }.coerceIn(-62.0, -34.0)

        val gateDb = (adaptiveFloorDb + 5.0).coerceAtMost(adaptivePeakDb - 14.0)
        if (effDb <= gateDb || peak < 0.004) return 0f
        val span = max(14.0, adaptivePeakDb - gateDb)
        val norm = ((effDb - gateDb) / span).coerceIn(0.0, 1.0)
        return norm.pow(0.75).toFloat().coerceIn(0f, 1f)
    }
}
