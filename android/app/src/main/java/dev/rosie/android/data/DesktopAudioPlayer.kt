package dev.rosie.android.data

import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioTrack
import android.media.MediaCodec
import android.media.MediaFormat
import android.os.Build
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Ultra-low-latency live desktop audio playback supporting BOTH:
 *  - Codec 1: 48 kHz Stereo Opus (10 ms frames, built-in Android `MediaCodec` `audio/opus`, ~120 B/pkt)
 *  - Codec 2: Raw PCM16 LE fallback (16/48 kHz mono/stereo)
 *
 * Strictly zero idle battery / CPU: `AudioTrack` and `MediaCodec` are allocated lazily ONLY when
 * the user toggles Speaker ON and are completely stopped & released the instant Speaker is muted.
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

    private var opusCodec: MediaCodec? = null
    private var opusRate: Int = 0
    private var opusChannels: Int = 0
    private var opusPtsUs: Long = 0L
    private var pcmScratch = ByteArray(8192)
    private val outInfo = MediaCodec.BufferInfo()

    fun setEnabled(on: Boolean) {
        enabled.set(on)
        if (!on) {
            executor.execute { releaseAllOnWorker() }
        }
    }

    fun feedPacket(sampleRate: Int, channels: Int, codec: Int, data: ByteArray) {
        if (!enabled.get() || data.isEmpty()) return
        if (codec == 1) {
            feedOpus(sampleRate, channels, data)
        } else {
            feedPcm16(sampleRate, channels, data)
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

    private fun feedOpus(sampleRate: Int, channels: Int, opusBytes: ByteArray) {
        val rate = if (sampleRate in listOf(8000, 12000, 16000, 24000, 48000)) sampleRate else 48000
        val ch = if (channels == 2) 2 else 1
        executor.execute {
            if (!enabled.get()) return@execute
            val mc = ensureOpusDecoderOnWorker(rate, ch) ?: return@execute
            val at = ensureTrackOnWorker(rate, ch) ?: return@execute
            try {
                val inIdx = mc.dequeueInputBuffer(4_000L)
                if (inIdx >= 0) {
                    val ib = mc.getInputBuffer(inIdx)
                    if (ib != null && ib.capacity() >= opusBytes.size) {
                        ib.clear()
                        ib.put(opusBytes)
                        mc.queueInputBuffer(inIdx, 0, opusBytes.size, opusPtsUs, 0)
                        opusPtsUs += 5_000L // 5 ms ultra-low-latency Opus frame step
                    } else {
                        mc.queueInputBuffer(inIdx, 0, 0, 0L, 0)
                    }
                }
                var waitUs = 2_000L
                for (iter in 0 until 4) {
                    val outIdx = mc.dequeueOutputBuffer(outInfo, waitUs)
                    waitUs = 0L
                    if (outIdx >= 0) {
                        val ob = mc.getOutputBuffer(outIdx)
                        val sz = outInfo.size
                        if (ob != null && sz > 0) {
                            ob.position(outInfo.offset)
                            ob.limit(outInfo.offset + sz)
                            if (pcmScratch.size < sz) pcmScratch = ByteArray(sz)
                            ob.get(pcmScratch, 0, sz)
                            at.write(pcmScratch, 0, sz, AudioTrack.WRITE_NON_BLOCKING)
                        }
                        mc.releaseOutputBuffer(outIdx, false)
                    } else if (outIdx == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        continue
                    } else {
                        break
                    }
                }
            } catch (_: Throwable) {
                releaseOpusOnWorker()
            }
        }
    }

    private fun ensureOpusDecoderOnWorker(rate: Int, ch: Int): MediaCodec? {
        val existing = opusCodec
        if (existing != null && opusRate == rate && opusChannels == ch) return existing
        releaseOpusOnWorker()
        return try {
            val mime = if (Build.VERSION.SDK_INT >= 21) MediaFormat.MIMETYPE_AUDIO_OPUS else "audio/opus"
            val mc = MediaCodec.createDecoderByType(mime)
            val fmt = MediaFormat.createAudioFormat(mime, rate, ch)
            // RFC 7845 OpusHead (19 bytes) + CSD-1 (pre-skip ns) + CSD-2 (seek pre-roll ns)
            val opusHead = ByteBuffer.allocate(19).order(ByteOrder.LITTLE_ENDIAN).apply {
                put('O'.code.toByte()); put('p'.code.toByte()); put('u'.code.toByte()); put('s'.code.toByte())
                put('H'.code.toByte()); put('e'.code.toByte()); put('a'.code.toByte()); put('d'.code.toByte())
                put(1.toByte()) // version
                put(ch.toByte())
                putShort(0) // pre-skip (0 for live low-delay stream)
                putInt(rate)
                putShort(0) // output gain
                put(0.toByte()) // channel mapping family 0
                flip()
            }
            val csd1 = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(0L).apply { flip() }
            val csd2 = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN).putLong(80_000_000L).apply { flip() }
            fmt.setByteBuffer("csd-0", opusHead)
            fmt.setByteBuffer("csd-1", csd1)
            fmt.setByteBuffer("csd-2", csd2)
            mc.configure(fmt, null, null, 0)
            mc.start()
            opusCodec = mc
            opusRate = rate
            opusChannels = ch
            opusPtsUs = 0L
            mc
        } catch (_: Throwable) {
            null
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
        // Target ~30 ms low-latency ring buffer (3 Opus packets) without underruns
        val targetBytes = maxOf(minBuf, (rate * ch * 2 * 30) / 1000)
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

    private fun releaseOpusOnWorker() {
        val mc = opusCodec
        opusCodec = null
        opusRate = 0
        opusChannels = 0
        opusPtsUs = 0L
        if (mc != null) {
            try { mc.stop() } catch (_: Throwable) {}
            try { mc.release() } catch (_: Throwable) {}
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

    private fun releaseAllOnWorker() {
        releaseOpusOnWorker()
        releaseTrackOnWorker()
    }

    fun close() {
        enabled.set(false)
        executor.execute { releaseAllOnWorker() }
        executor.shutdown()
    }
}
