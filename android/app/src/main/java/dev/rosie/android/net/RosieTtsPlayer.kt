package dev.rosie.android.net

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.RosieMascotMath
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.max
import kotlin.math.min

/**
 * Streams and plays Rosie's spoken `VWP_MSG_TTS_AUDIO` replies via Android `AudioTrack`.
 *
 * Systems notes:
 *  - Uses `USAGE_MEDIA` + `CONTENT_TYPE_SPEECH` so Android never silently ducks or mutes replies
 *    on devices where `USAGE_ASSISTANT` routes to an unamplified or muted channel.
 *  - Supports both immediate interruption (`play`) and gapless queued sentence streaming (`enqueue`)
 *    on a single serialized worker thread.
 *  - Feeds live ~33 Hz 5-band Goertzel spectral frames directly to the Wild-Rose mascot!
 */
class RosieTtsPlayer(
    private val onSpeakingChanged: ((Boolean) -> Unit)? = null,
    private val onAudioFrame: ((MascotAudioFrame) -> Unit)? = null,
) {
    private val executor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "rosie-tts-play").apply { isDaemon = true }
    }
    private val playGen = AtomicInteger(0)
    private val pendingJobs = AtomicInteger(0)
    private val stopped = AtomicBoolean(false)

    @Volatile private var activeTrack: AudioTrack? = null
    @Volatile var isSpeaking: Boolean = false
        private set

    /** Interrupt any active speech and play this audio immediately. */
    fun play(msg: VwpProtocol.TtsAudioMsg) {
        if (!msg.ok || msg.audioBytes.size < 2 || msg.codec != VwpProtocol.CODEC_PCM16) return
        val sr = if (msg.sampleRate in 8000..48000) msg.sampleRate else 44100
        val gen = playGen.incrementAndGet()
        stopped.set(false)
        stopActiveTrack()
        pendingJobs.set(1)
        val pcm = msg.audioBytes.copyOf()
        executor.execute {
            runChunk(gen, pcm, sr)
        }
    }

    /** Append a streamed sentence to play gaplessly right after the current turn's speech. */
    fun enqueue(msg: VwpProtocol.TtsAudioMsg) {
        if (!msg.ok || msg.audioBytes.size < 2 || msg.codec != VwpProtocol.CODEC_PCM16) return
        val sr = if (msg.sampleRate in 8000..48000) msg.sampleRate else 44100
        val gen = if (stopped.getAndSet(false)) {
            pendingJobs.set(0)
            playGen.incrementAndGet()
        } else {
            playGen.get()
        }
        pendingJobs.incrementAndGet()
        val pcm = msg.audioBytes.copyOf()
        executor.execute {
            runChunk(gen, pcm, sr)
        }
    }

    fun stop() {
        playGen.incrementAndGet()
        pendingJobs.set(0)
        stopped.set(true)
        stopActiveTrack()
        if (isSpeaking) {
            isSpeaking = false
            onSpeakingChanged?.invoke(false)
        }
    }

    fun release() {
        stop()
        executor.shutdownNow()
    }

    private fun stopActiveTrack() {
        val tr = activeTrack
        activeTrack = null
        if (tr != null) {
            try {
                tr.pause()
                tr.flush()
                tr.stop()
            } catch (_: Throwable) {
            }
            try {
                tr.release()
            } catch (_: Throwable) {
            }
        }
    }

    private fun runChunk(gen: Int, pcmBytes: ByteArray, sampleRate: Int) {
        try {
            if (playGen.get() != gen || stopped.get()) return
            playBlocking(gen, pcmBytes, sampleRate)
        } finally {
            if (playGen.get() == gen) {
                val rem = pendingJobs.decrementAndGet().coerceAtLeast(0)
                if (rem == 0 && isSpeaking) {
                    isSpeaking = false
                    val zero = MascotAudioFrame()
                    onAudioFrame?.invoke(zero)
                    onSpeakingChanged?.invoke(false)
                }
            }
        }
    }

    private fun playBlocking(gen: Int, pcmBytes: ByteArray, sampleRate: Int) {
        val minBuf = AudioTrack.getMinBufferSize(
            sampleRate,
            AudioFormat.CHANNEL_OUT_MONO,
            AudioFormat.ENCODING_PCM_16BIT,
        )
        if (minBuf <= 0) return

        val track = try {
            AudioTrack.Builder()
                .setAudioAttributes(
                    AudioAttributes.Builder()
                        .setUsage(AudioAttributes.USAGE_MEDIA)
                        .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                        .build()
                )
                .setAudioFormat(
                    AudioFormat.Builder()
                        .setEncoding(AudioFormat.ENCODING_PCM_16BIT)
                        .setSampleRate(sampleRate)
                        .setChannelMask(AudioFormat.CHANNEL_OUT_MONO)
                        .build()
                )
                .setTransferMode(AudioTrack.MODE_STREAM)
                .setBufferSizeInBytes(max(minBuf, sampleRate / 4 * 2))
                .build()
        } catch (_: Throwable) {
            return
        }

        if (track.state != AudioTrack.STATE_INITIALIZED) {
            track.release()
            return
        }

        activeTrack = track
        if (!isSpeaking) {
            isSpeaking = true
            onSpeakingChanged?.invoke(true)
        }

        val chunkSamples = max(256, sampleRate / 30) // ~33ms chunks -> smooth 30 Hz mascot reactivity
        val chunkBytes = chunkSamples * 2
        val shortTmp = ShortArray(chunkSamples)
        val frame = MascotAudioFrame()

        try {
            track.play()
            var offset = 0
            while (offset < pcmBytes.size && playGen.get() == gen && !stopped.get()) {
                val len = min(chunkBytes, pcmBytes.size - offset)
                val samples = len / 2
                if (samples > 0) {
                    val bb = ByteBuffer.wrap(pcmBytes, offset, samples * 2).order(ByteOrder.LITTLE_ENDIAN)
                    for (i in 0 until samples) shortTmp[i] = bb.short
                    RosieMascotMath.analyzePcm16(shortTmp, samples, sampleRate, 1.15, frame)
                    onAudioFrame?.invoke(frame)
                    val written = track.write(pcmBytes, offset, samples * 2)
                    if (written < 0) break
                }
                offset += len
            }
            if (playGen.get() == gen && !stopped.get()) {
                // Brief flush pad so final syllable doesn't clip before track.stop()
                val pad = ByteArray(min(chunkBytes, 1024))
                track.write(pad, 0, pad.size)
            }
        } catch (_: Throwable) {
        } finally {
            if (activeTrack === track) {
                activeTrack = null
            }
            try {
                track.stop()
            } catch (_: Throwable) {
            }
            try {
                track.release()
            } catch (_: Throwable) {
            }
        }
    }
}
