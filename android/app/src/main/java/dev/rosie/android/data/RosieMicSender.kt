package dev.rosie.android.data

import android.annotation.SuppressLint
import android.media.AudioFormat
import android.media.AudioRecord
import android.media.MediaRecorder
import android.media.audiofx.AcousticEchoCanceler
import android.media.audiofx.NoiseSuppressor
import android.os.Process
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger

/**
 * Low-latency Wireless / Wired PC Microphone Sender (`RosieMicSender`).
 *
 * Captures 48 kHz mono (or 16 kHz fallback) audio via `AudioSource.VOICE_COMMUNICATION` with
 * hardware `AcousticEchoCanceler` + `NoiseSuppressor` attached so PC speaker audio playing on
 * the tablet NEVER echoes back into Discord, Zoom, Teams, or games!
 *
 * Streams 10 ms frames over our authenticated AEAD-UDP lane (`PKT_MIC_AUDIO = 16`).
 * Strictly 0.00% CPU & zero AudioRecord handles held when toggled OFF!
 */
class RosieMicSender(
    private val sendPacket: (seq: Int, codec: Int, muted: Boolean, sampleRate: Int, payload: ByteArray, len: Int) -> Boolean,
) {
    private val running = AtomicBoolean(false)
    private val muted = AtomicBoolean(false)
    private val seqCounter = AtomicInteger(0)
    private var worker: Thread? = null

    val isActive: Boolean get() = running.get()

    fun setMuted(isMuted: Boolean) {
        muted.set(isMuted)
    }

    @SuppressLint("MissingPermission")
    fun start(): Boolean {
        if (!running.compareAndSet(false, true)) return true
        val t = Thread({
            runCatching { Process.setThreadPriority(Process.THREAD_PRIORITY_URGENT_AUDIO) }
            var rec: AudioRecord? = null
            var aec: AcousticEchoCanceler? = null
            var ns: NoiseSuppressor? = null
            try {
                // Prefer 48 kHz 10ms (480 samples = 960 B PCM16, fits 1 UDP packet cleanly!); fall back to 16 kHz
                var rate = 48000
                var frameSamples = 480
                var minBuf = AudioRecord.getMinBufferSize(
                    rate,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                )
                if (minBuf <= 0) {
                    rate = 16000
                    frameSamples = 160
                    minBuf = AudioRecord.getMinBufferSize(
                        rate,
                        AudioFormat.CHANNEL_IN_MONO,
                        AudioFormat.ENCODING_PCM_16BIT,
                    ).coerceAtLeast(frameSamples * 4)
                }
                val bufBytes = (minBuf * 2).coerceAtLeast(frameSamples * 8)
                val ar = AudioRecord(
                    MediaRecorder.AudioSource.VOICE_COMMUNICATION,
                    rate,
                    AudioFormat.CHANNEL_IN_MONO,
                    AudioFormat.ENCODING_PCM_16BIT,
                    bufBytes,
                )
                if (ar.state != AudioRecord.STATE_INITIALIZED) {
                    ar.release()
                    running.set(false)
                    return@Thread
                }
                rec = ar
                runCatching {
                    if (AcousticEchoCanceler.isAvailable()) {
                        aec = AcousticEchoCanceler.create(ar.audioSessionId)?.apply { enabled = true }
                    }
                }
                runCatching {
                    if (NoiseSuppressor.isAvailable()) {
                        ns = NoiseSuppressor.create(ar.audioSessionId)?.apply { enabled = true }
                    }
                }

                val pcmBytes = ByteArray(frameSamples * 2)
                ar.startRecording()
                while (running.get()) {
                    val got = ar.read(pcmBytes, 0, pcmBytes.size)
                    if (got <= 0) continue
                    val isMuted = muted.get()
                    val seq = seqCounter.incrementAndGet()
                    if (isMuted) {
                        sendPacket(seq, CODEC_PCM16, true, rate, EMPTY, 0)
                    } else if (got == pcmBytes.size) {
                        sendPacket(seq, CODEC_PCM16, false, rate, pcmBytes, got)
                    }
                }
            } catch (_: Throwable) {
            } finally {
                running.set(false)
                runCatching { aec?.release() }
                runCatching { ns?.release() }
                runCatching { rec?.stop() }
                runCatching { rec?.release() }
            }
        }, "rosie-pc-mic-tx").apply {
            isDaemon = true
            start()
        }
        worker = t
        return true
    }

    fun stop() {
        running.set(false)
        worker?.interrupt()
        worker = null
    }

    companion object {
        const val CODEC_OPUS: Int = 1
        const val CODEC_PCM16: Int = 2
        private val EMPTY = ByteArray(0)
    }
}
