package dev.rosie.android.data

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Low-latency live desktop audio playback (16 kHz mono PCM16 LE, 20 ms packets) driven by
 * `VWP_MSG_SCREEN_AUDIO` / AEAD-UDP `PKT_AUDIO_PCM`.
 *
 * Strictly zero idle battery / CPU: `AudioTrack` is allocated lazily ONLY when the user toggles
 * Speaker ON and is completely stopped and released the instant Speaker is muted or streaming ends.
 */
class DesktopAudioPlayer {
    private val executor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "rosie-desk-audio").apply { isDaemon = true }
    }
    private val enabled = AtomicBoolean(false)

    // Owned exclusively by `executor` thread
    private var track: AudioTrack? = null
    private var trackRate: Int = 0
    private var trackChannels: Int = 0

    fun setEnabled(on: Boolean) {
        enabled.set(on)
        if (!on) {
            executor.execute { releaseTrackOnWorker() }
        }
    }

    fun feedPcm16(sampleRate: Int, channels: Int, pcmBytes: ByteArray) {
        if (!enabled.get() || pcmBytes.isEmpty()) return
        val rate = if (sampleRate in 8000..48000) sampleRate else 16000
        val ch = if (channels == 2) 2 else 1
        executor.execute {
            if (!enabled.get()) return@execute
            val at = ensureTrackOnWorker(rate, ch) ?: return@execute
            try {
                at.write(pcmBytes, 0, pcmBytes.size, AudioTrack.WRITE_NON_BLOCKING)
            } catch (_: Throwable) {
                releaseTrackOnWorker()
            }
        }
    }

    private fun ensureTrackOnWorker(rate: Int, ch: Int): AudioTrack? {
        val existing = track
        if (existing != null && trackRate == rate && trackChannels == ch &&
            existing.state == AudioTrack.STATE_INITIALIZED
        ) {
            return existing
        }
        releaseTrackOnWorker()
        val chMask = if (ch == 2) AudioFormat.CHANNEL_OUT_STEREO else AudioFormat.CHANNEL_OUT_MONO
        val minBuf = AudioTrack.getMinBufferSize(rate, chMask, AudioFormat.ENCODING_PCM_16BIT)
        if (minBuf <= 0) return null
        // Target ~40 ms low-latency ring buffer (2 packets) without underruns
        val targetBytes = maxOf(minBuf, (rate * ch * 2 * 40) / 1000)
        return try {
            val at = AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_MOVIE)
                        .build(),
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(rate)
                        .setChannelMask(chMask)
                        .build(),
                )
                .setBufferSizeInBytes(targetBytes)
                .setTransferMode(AudioTrack.MODE_STREAM)
                .setPerformanceMode(AudioTrack.PERFORMANCE_MODE_LOW_LATENCY)
                .build()
            at.play()
            track = at
            trackRate = rate
            trackChannels = ch
            at
        } catch (_: Throwable) {
            null
        }
    }

    private fun releaseTrackOnWorker() {
        val at = track
        track = null
        trackRate = 0
        trackChannels = 0
        if (at != null) {
            try {
                at.pause()
                at.flush()
                at.stop()
            } catch (_: Throwable) {
            }
            try {
                at.release()
            } catch (_: Throwable) {
            }
        }
    }

    fun close() {
        enabled.set(false)
        executor.execute { releaseTrackOnWorker() }
        executor.shutdown()
    }
}
