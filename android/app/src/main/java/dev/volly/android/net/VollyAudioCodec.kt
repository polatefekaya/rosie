package dev.volly.android.net

import android.media.MediaCodec
import android.media.MediaFormat
import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * 16 kHz mono 20 ms (320-sample) audio encoder for Volly VWP1 frames:
 *  - PCM16: zero-overhead 640-byte little-endian frames (32 KB/s, lossless)
 *  - Opus : Android 10+ native OS MediaCodec (`audio/opus`, 24 kbps VOIP) with automatic PCM16 fallback
 */
class VollyAudioEncoder(requestedCodec: Int) {
    val activeCodec: Int
    private var mediaCodec: MediaCodec? = null
    private var ptsUs: Long = 0L

    init {
        var codec: MediaCodec? = null
        if (requestedCodec == VwpProtocol.CODEC_OPUS) {
            codec = tryCreateOpusEncoder()
        }
        mediaCodec = codec
        activeCodec = if (codec != null) VwpProtocol.CODEC_OPUS else VwpProtocol.CODEC_PCM16
    }

    private fun tryCreateOpusEncoder(): MediaCodec? {
        return try {
            val format = MediaFormat.createAudioFormat(MediaFormat.MIMETYPE_AUDIO_OPUS, 16000, 1).apply {
                setInteger(MediaFormat.KEY_BIT_RATE, 24000)
                setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 2048)
                setInteger(MediaFormat.KEY_COMPLEXITY, 5)
            }
            MediaCodec.createEncoderByType(MediaFormat.MIMETYPE_AUDIO_OPUS).apply {
                configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
                start()
            }
        } catch (_: Throwable) {
            null
        }
    }

    /**
     * Encodes one 320-sample (20 ms @ 16 kHz) PCM16 short frame into 0..N wire payloads.
     */
    fun encodeFrame(samples: ShortArray, count: Int, onPacket: (ByteArray) -> Unit) {
        val pcmBytes = ByteArray(count * 2)
        val bb = ByteBuffer.wrap(pcmBytes).order(ByteOrder.LITTLE_ENDIAN)
        for (i in 0 until count) bb.putShort(samples[i])

        val mc = mediaCodec
        if (mc == null) {
            onPacket(pcmBytes)
            return
        }

        try {
            val inIdx = mc.dequeueInputBuffer(5000)
            if (inIdx >= 0) {
                val inBuf = mc.getInputBuffer(inIdx)
                inBuf?.clear()
                inBuf?.put(pcmBytes)
                mc.queueInputBuffer(inIdx, 0, pcmBytes.size, ptsUs, 0)
                ptsUs += 20_000L
            }

            val info = MediaCodec.BufferInfo()
            while (true) {
                val outIdx = mc.dequeueOutputBuffer(info, 0)
                if (outIdx >= 0) {
                    val isConfig = (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG) != 0
                    if (!isConfig && info.size > 0) {
                        val outBuf = mc.getOutputBuffer(outIdx)
                        if (outBuf != null) {
                            val pkt = ByteArray(info.size)
                            outBuf.position(info.offset)
                            outBuf.get(pkt)
                            onPacket(pkt)
                        }
                    }
                    mc.releaseOutputBuffer(outIdx, false)
                } else {
                    break
                }
            }
        } catch (_: Throwable) {
            // Keep streaming smoothly on transient encoder hiccup
        }
    }

    fun close() {
        try {
            mediaCodec?.stop()
            mediaCodec?.release()
        } catch (_: Throwable) {
        }
        mediaCodec = null
    }

    companion object {
        const val SAMPLE_RATE = 16000
        const val FRAME_SAMPLES = 320 // 20 ms

        fun negotiateCodec(pref: String, host: String, serverCaps: Int): Int {
            val serverOpus = (serverCaps and VwpProtocol.CAP_OPUS) != 0
            return when (pref.lowercase()) {
                "pcm16" -> VwpProtocol.CODEC_PCM16
                "opus" -> if (serverOpus) VwpProtocol.CODEC_OPUS else VwpProtocol.CODEC_PCM16
                else -> if (VollyPairUri.isLanOrLocalHost(host) || !serverOpus) {
                    VwpProtocol.CODEC_PCM16
                } else {
                    VwpProtocol.CODEC_OPUS
                }
            }
        }
    }
}
