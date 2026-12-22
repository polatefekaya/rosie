package dev.volly.android.ime

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import dev.volly.android.net.VollyAudioEncoder
import kotlin.math.abs
import kotlin.math.log10
import kotlin.math.max
import kotlin.math.pow
import kotlin.math.sqrt

/**
 * Low-latency 16 kHz mono 20 ms AudioRecord capture thread.
 * Drives both the 60-120 Hz HUD spring waveform and VWP1 binary streaming.
 */
class VollyMicRecorder(
    private val onAudioChunk: (samples: ShortArray, count: Int, level01: Float) -> Unit,
) {
    @Volatile private var running = false
    private var thread: Thread? = null

    @SuppressLint("MissingPermission")
    fun start(): Boolean {
        if (running) return true
        val minBuf = AudioRecord.getMinBufferSize(
            VollyAudioEncoder.SAMPLE_RATE,
            AudioFormat.CHANNEL_IN_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (minBuf <= 0) return false

        val recorder = try {
            AudioRecord(
                MediaRecorder.AudioSource.VOICE_RECOGNITION,
                VollyAudioEncoder.SAMPLE_RATE,
                AudioFormat.CHANNEL_IN_MONO,
                AudioFormat.ENCODING_PCM_16BIT,
                max(minBuf, VollyAudioEncoder.FRAME_SAMPLES * 8),
            )
        } catch (_: Throwable) {
            return false
        }
        if (recorder.state != AudioRecord.STATE_INITIALIZED) {
            recorder.release()
            return false
        }

        running = true
        thread = Thread({
            val buf = ShortArray(VollyAudioEncoder.FRAME_SAMPLES)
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
        }, "volly-mic").apply {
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
        val db = if (rms > 1e-6) 20.0 * log10(rms) else -90.0
        val gateDb = -38.0
        val ceilDb = -8.0
        if (db <= gateDb) return 0f
        val dbNorm = ((db - gateDb) / (ceilDb - gateDb)).coerceIn(0.0, 1.0)
        val ampNorm = (peak * 3.2).pow(0.72).coerceIn(0.0, 1.0)
        return max(dbNorm, ampNorm * 0.85).toFloat().coerceIn(0f, 1f)
    }
}
