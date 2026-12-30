package dev.rosie.android.net

import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicLong
import javax.crypto.Cipher
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec

/**
 * Pure-JVM 1:1 mirror of `src/core/rosie_udp_media.{h,c}`:
 *  - Zero-allocation reusable thread-confined `AES/GCM/NoPadding` ciphers (`SessionCrypto`)
 *  - 64-packet anti-replay sliding window
 *  - Block-interleaved XOR FEC (`16`-fragment groups across up to `1024` fragments / 1 MB native
 *    4K/1440p keyframes) + backward-compatible legacy whole-frame XOR FEC
 *  - Automatic Direct-LAN UDP fast-lane bypass (parallel probe to LAN IP + Tailscale IP)
 */
object RosieUdpCrypto {
    const val MAGIC0: Byte = 0x52 // 'R'
    const val MAGIC1: Byte = 0x55 // 'U'
    const val VERSION: Byte = 1
    const val HDR_BYTES: Int = 16
    const val TAG_BYTES: Int = 16
    const val MAX_PAYLOAD: Int = 1200
    const val VIDEO_FRAG_HDR: Int = 34
    const val VIDEO_FEC_HDR: Int = 36
    const val VIDEO_FEC_BLK_HDR: Int = 38
    const val VIDEO_MAX_CHUNK: Int = 1024
    const val VIDEO_MAX_FRAGS: Int = 1024
    const val FEC_GROUP_SIZE: Int = 16
    const val DIR_S2C: Int = 0
    const val DIR_C2S: Int = 1

    const val PKT_PROBE: Int = 1
    const val PKT_VIDEO_FRAG: Int = 2
    const val PKT_AUDIO_PCM: Int = 3
    const val PKT_INPUT_MOVE: Int = 4
    const val PKT_IDR_NACK: Int = 5
    const val PKT_VIDEO_FEC: Int = 6
    const val PKT_VIDEO_FEC_BLK: Int = 7

    data class OpenedPacket(
        val pktType: Int,
        val sessionId: Int,
        val nonceSeq: Long,
        val payload: ByteArray,
        val payloadLen: Int = payload.size,
    )

    class ReplayWindow {
        private var maxSeq: Long = 0L
        private var mask: Long = 0L
        private var initialized: Boolean = false

        fun reset() {
            maxSeq = 0L
            mask = 0L
            initialized = false
        }

        fun checkAndAccept(seq: Long): Boolean {
            if (seq <= 0L) return false
            if (!initialized) {
                initialized = true
                maxSeq = seq
                mask = 1L
                return true
            }
            if (seq > maxSeq) {
                val diff = seq - maxSeq
                mask = if (diff >= 64L) 1L else (mask shl diff.toInt()) or 1L
                maxSeq = seq
                return true
            }
            val age = maxSeq - seq
            if (age >= 64L) return false
            val bit = 1L shl age.toInt()
            if ((mask and bit) != 0L) return false
            mask = mask or bit
            return true
        }
    }

    /**
     * Thread-confined zero-allocation AEAD helper reusing a single `Cipher` instance, `SecretKeySpec`,
     * IV scratch array, and packet scratch buffer across thousands of UDP packets/second!
     */
    class SessionCrypto(key: ByteArray) {
        private val keySpec = SecretKeySpec(key, "AES")
        private val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        private val ivBuf = ByteArray(12)
        private val ivBb = ByteBuffer.wrap(ivBuf).order(ByteOrder.LITTLE_ENDIAN)
        private val hdrBuf = ByteArray(HDR_BYTES)
        private val hdrBb = ByteBuffer.wrap(hdrBuf).order(ByteOrder.LITTLE_ENDIAN)

        private fun fillIv(dir: Int, nonceSeq: Long) {
            ivBb.clear()
            ivBb.putInt(dir)
            ivBb.putLong(nonceSeq)
        }

        fun sealInto(
            dir: Int,
            pktType: Int,
            sessionId: Int,
            nonceSeq: Long,
            plaintext: ByteArray,
            plaintextLen: Int,
            outPacket: ByteArray,
        ): Int {
            if (sessionId == 0 || nonceSeq <= 0L || plaintextLen < 0 || plaintextLen > MAX_PAYLOAD) return -1
            if (outPacket.size < HDR_BYTES + plaintextLen + TAG_BYTES) return -1
            hdrBb.clear()
            hdrBb.put(MAGIC0)
            hdrBb.put(MAGIC1)
            hdrBb.put(VERSION)
            hdrBb.put(pktType.toByte())
            hdrBb.putInt(sessionId)
            hdrBb.putLong(nonceSeq)
            System.arraycopy(hdrBuf, 0, outPacket, 0, HDR_BYTES)

            return try {
                fillIv(dir, nonceSeq)
                cipher.init(Cipher.ENCRYPT_MODE, keySpec, GCMParameterSpec(128, ivBuf))
                cipher.updateAAD(hdrBuf, 0, HDR_BYTES)
                val written = cipher.doFinal(plaintext, 0, plaintextLen, outPacket, HDR_BYTES)
                HDR_BYTES + written
            } catch (_: Throwable) {
                -1
            }
        }

        fun openInto(
            expectedDir: Int,
            expectedSessionId: Int,
            replay: ReplayWindow?,
            packet: ByteArray,
            packetLen: Int,
            outPlaintext: ByteArray,
        ): OpenedPacket? {
            if (packetLen < HDR_BYTES + TAG_BYTES || packetLen > packet.size) return null
            if (packet[0] != MAGIC0 || packet[1] != MAGIC1 || packet[2] != VERSION) return null
            val bb = ByteBuffer.wrap(packet, 0, HDR_BYTES).order(ByteOrder.LITTLE_ENDIAN)
            bb.position(3)
            val pktType = bb.get().toInt() and 0xFF
            val sid = bb.int
            val nseq = bb.long
            if (sid == 0 || nseq <= 0L) return null
            if (expectedSessionId != 0 && sid != expectedSessionId) return null

            val ctPlusTagLen = packetLen - HDR_BYTES
            val ptLen = ctPlusTagLen - TAG_BYTES
            if (ptLen < 0 || ptLen > MAX_PAYLOAD || outPlaintext.size < ptLen) return null

            val decodedLen = try {
                fillIv(expectedDir, nseq)
                cipher.init(Cipher.DECRYPT_MODE, keySpec, GCMParameterSpec(128, ivBuf))
                cipher.updateAAD(packet, 0, HDR_BYTES)
                cipher.doFinal(packet, HDR_BYTES, ctPlusTagLen, outPlaintext, 0)
            } catch (_: Throwable) {
                return null
            }

            if (replay != null && !replay.checkAndAccept(nseq)) return null
            return OpenedPacket(pktType, sid, nseq, outPlaintext, decodedLen)
        }
    }

    private fun buildIv(dir: Int, nonceSeq: Long): ByteArray {
        val bb = ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN)
        bb.putInt(dir)
        bb.putLong(nonceSeq)
        return bb.array()
    }

    fun seal(
        key: ByteArray,
        dir: Int,
        pktType: Int,
        sessionId: Int,
        nonceSeq: Long,
        plaintext: ByteArray,
    ): ByteArray? {
        if (key.size != 32 || sessionId == 0 || nonceSeq <= 0L || plaintext.size > MAX_PAYLOAD) {
            return null
        }
        val hdr = ByteArray(HDR_BYTES)
        val bb = ByteBuffer.wrap(hdr).order(ByteOrder.LITTLE_ENDIAN)
        bb.put(MAGIC0)
        bb.put(MAGIC1)
        bb.put(VERSION)
        bb.put(pktType.toByte())
        bb.putInt(sessionId)
        bb.putLong(nonceSeq)

        return try {
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(
                Cipher.ENCRYPT_MODE,
                SecretKeySpec(key, "AES"),
                GCMParameterSpec(128, buildIv(dir, nonceSeq)),
            )
            cipher.updateAAD(hdr)
            val ctAndTag = cipher.doFinal(plaintext)
            val out = ByteArray(HDR_BYTES + ctAndTag.size)
            System.arraycopy(hdr, 0, out, 0, HDR_BYTES)
            System.arraycopy(ctAndTag, 0, out, HDR_BYTES, ctAndTag.size)
            out
        } catch (_: Throwable) {
            null
        }
    }

    fun open(
        key: ByteArray,
        expectedDir: Int,
        expectedSessionId: Int,
        replay: ReplayWindow?,
        packet: ByteArray,
        packetLen: Int = packet.size,
    ): OpenedPacket? {
        if (key.size != 32 || packetLen < HDR_BYTES + TAG_BYTES || packetLen > packet.size) return null
        if (packet[0] != MAGIC0 || packet[1] != MAGIC1 || packet[2] != VERSION) return null
        val bb = ByteBuffer.wrap(packet, 0, HDR_BYTES).order(ByteOrder.LITTLE_ENDIAN)
        bb.position(3)
        val pktType = bb.get().toInt() and 0xFF
        val sid = bb.int
        val nseq = bb.long
        if (sid == 0 || nseq <= 0L) return null
        if (expectedSessionId != 0 && sid != expectedSessionId) return null

        val ctPlusTagLen = packetLen - HDR_BYTES
        if (ctPlusTagLen - TAG_BYTES > MAX_PAYLOAD) return null

        val pt = try {
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(
                Cipher.DECRYPT_MODE,
                SecretKeySpec(key, "AES"),
                GCMParameterSpec(128, buildIv(expectedDir, nseq)),
            )
            cipher.updateAAD(packet, 0, HDR_BYTES)
            cipher.doFinal(packet, HDR_BYTES, ctPlusTagLen)
        } catch (_: Throwable) {
            return null
        }

        if (replay != null && !replay.checkAndAccept(nseq)) return null
        return OpenedPacket(pktType, sid, nseq, pt, pt.size)
    }
}

/**
 * Pure-JVM latest-frame-wins video fragment reassembler with Block-Interleaved XOR FEC
 * (up to 1024 fragments / 1 MB native 4K/1440p keyframes; recovers 1 drop per 16-fragment block
 * in 0 ms!).
 */
class UdpVideoReassembler(
    private val onFrameComplete: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onPacketLoss: (droppedFrameSeq: Int) -> Unit = {},
) {
    private var curSeq: Int = -1
    private var curFragCount: Int = 0
    private var receivedCount: Int = 0
    private var frags: Array<ByteArray?> = emptyArray()

    // Legacy single-block FEC (fcnt 2..16)
    private var fecParity: ByteArray? = null
    private var fecLastChunkLen: Int = 0

    // Slice 8A/8D: Block-interleaved XOR FEC (1 parity packet per 16-fragment group)
    private var blkParity: Array<ByteArray?> = emptyArray()
    private var blkLastLen: IntArray = IntArray(0)
    private var blkGroupCount: IntArray = IntArray(0)

    private var flags: Int = 0
    private var codec: Int = 0
    private var srcW: Int = 0
    private var srcH: Int = 0
    private var streamW: Int = 0
    private var streamH: Int = 0
    private var rectX: Int = 0
    private var rectY: Int = 0
    private var rectW: Int = 0
    private var rectH: Int = 0
    private var cursorX: Int = 0
    private var cursorY: Int = 0
    private var encodeUs: Int = 0
    private var lastCompletedSeq: Int = -1

    fun reset() {
        curSeq = -1
        curFragCount = 0
        receivedCount = 0
        frags = emptyArray()
        fecParity = null
        fecLastChunkLen = 0
        blkParity = emptyArray()
        blkLastLen = IntArray(0)
        blkGroupCount = IntArray(0)
        lastCompletedSeq = -1
    }

    private fun startNewFrame(
        fseq: Int,
        fcnt: Int,
        fFlags: Int,
        fCodec: Int,
        fSrcW: Int,
        fSrcH: Int,
        fStreamW: Int,
        fStreamH: Int,
        fRectX: Int,
        fRectY: Int,
        fRectW: Int,
        fRectH: Int,
        fCursorX: Int,
        fCursorY: Int,
        fEncUs: Int,
    ) {
        if (curSeq >= 0 && receivedCount < curFragCount) {
            val dropped = curSeq
            curSeq = -1
            onPacketLoss(dropped)
        }
        curSeq = fseq
        curFragCount = fcnt
        receivedCount = 0
        frags = arrayOfNulls(fcnt)
        fecParity = null
        fecLastChunkLen = 0
        val nBlocks = (fcnt + RosieUdpCrypto.FEC_GROUP_SIZE - 1) / RosieUdpCrypto.FEC_GROUP_SIZE
        blkParity = arrayOfNulls(nBlocks)
        blkLastLen = IntArray(nBlocks)
        blkGroupCount = IntArray(nBlocks)
        flags = fFlags
        codec = fCodec
        srcW = fSrcW
        srcH = fSrcH
        streamW = fStreamW
        streamH = fStreamH
        rectX = fRectX
        rectY = fRectY
        rectW = fRectW
        rectH = fRectH
        cursorX = fCursorX
        cursorY = fCursorY
        encodeUs = fEncUs
    }

    private fun tryRecoverBlock(blkIdx: Int) {
        if (blkIdx < 0 || blkIdx >= blkParity.size) return
        val par = blkParity[blkIdx] ?: return
        val gStart = blkIdx * RosieUdpCrypto.FEC_GROUP_SIZE
        val gCnt = blkGroupCount[blkIdx].takeIf { it >= 2 }
            ?: minOf(RosieUdpCrypto.FEC_GROUP_SIZE, curFragCount - gStart)
        if (gCnt < 2 || gStart + gCnt > curFragCount) return

        var missingIdx = -1
        var missingCount = 0
        for (i in gStart until gStart + gCnt) {
            if (frags[i] == null) {
                missingIdx = i
                missingCount++
                if (missingCount > 1) return
            }
        }
        if (missingCount != 1 || missingIdx < 0) return

        val recovered = par.copyOf()
        for (i in gStart until gStart + gCnt) {
            val c = frags[i] ?: continue
            val n = minOf(c.size, recovered.size)
            for (b in 0 until n) {
                recovered[b] = (recovered[b].toInt() xor c[b].toInt()).toByte()
            }
        }
        val exactLen = if (missingIdx == gStart + gCnt - 1) {
            blkLastLen[blkIdx].coerceIn(1, recovered.size)
        } else {
            recovered.size
        }
        frags[missingIdx] = if (exactLen == recovered.size) recovered else recovered.copyOf(exactLen)
        blkParity[blkIdx] = null
        receivedCount++
    }

    private fun tryCompleteFrame() {
        if (curSeq < 0 || curFragCount <= 0) return

        // Attempt 0-RTT block-interleaved XOR FEC recovery across all blocks
        if (receivedCount < curFragCount && blkParity.isNotEmpty()) {
            for (b in blkParity.indices) {
                if (blkParity[b] != null) tryRecoverBlock(b)
            }
        }

        // Legacy whole-frame XOR FEC recovery (frames 2..16 frags)
        if (receivedCount == curFragCount - 1 && fecParity != null && curFragCount >= 2) {
            var missingIdx = -1
            for (i in 0 until curFragCount) {
                if (frags[i] == null) {
                    missingIdx = i
                    break
                }
            }
            if (missingIdx >= 0) {
                val par = fecParity!!
                val recovered = par.copyOf()
                for (i in 0 until curFragCount) {
                    val c = frags[i] ?: continue
                    val n = minOf(c.size, recovered.size)
                    for (b in 0 until n) {
                        recovered[b] = (recovered[b].toInt() xor c[b].toInt()).toByte()
                    }
                }
                val exactLen = if (missingIdx == curFragCount - 1) {
                    fecLastChunkLen.coerceIn(1, recovered.size)
                } else {
                    recovered.size
                }
                frags[missingIdx] = if (exactLen == recovered.size) recovered else recovered.copyOf(exactLen)
                receivedCount++
            }
        }

        if (receivedCount != curFragCount) return

        var totalBytes = 0
        for (i in 0 until curFragCount) {
            totalBytes += frags[i]?.size ?: return
        }
        val full = ByteArray(totalBytes)
        var pos = 0
        for (i in 0 until curFragCount) {
            val c = frags[i] ?: return
            System.arraycopy(c, 0, full, pos, c.size)
            pos += c.size
        }
        val msg = VwpProtocol.ScreenFrameMsg(
            frameSeq = curSeq,
            flags = flags,
            codec = codec,
            srcW = srcW,
            srcH = srcH,
            streamW = streamW,
            streamH = streamH,
            rectX = rectX,
            rectY = rectY,
            rectW = rectW,
            rectH = rectH,
            cursorX = cursorX,
            cursorY = cursorY,
            captureTsUs = 0L,
            encodeUs = encodeUs,
            data = full,
        )
        lastCompletedSeq = curSeq
        curSeq = -1
        frags = emptyArray()
        fecParity = null
        fecLastChunkLen = 0
        blkParity = emptyArray()
        receivedCount = 0
        onFrameComplete(msg)
    }

    fun feedFragment(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FRAG_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt <= 0 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || fidx >= fcnt) return
        if (lastCompletedSeq >= 0 && fseq <= lastCompletedSeq) return

        val fFlags = bb.get().toInt() and 0xFF
        val fCodec = bb.get().toInt() and 0xFF
        val fSrcW = bb.short.toInt() and 0xFFFF
        val fSrcH = bb.short.toInt() and 0xFFFF
        val fStreamW = bb.short.toInt() and 0xFFFF
        val fStreamH = bb.short.toInt() and 0xFFFF
        val fRectX = bb.short.toInt() and 0xFFFF
        val fRectY = bb.short.toInt() and 0xFFFF
        val fRectW = bb.short.toInt() and 0xFFFF
        val fRectH = bb.short.toInt() and 0xFFFF
        val fCursorX = bb.short.toInt() and 0xFFFF
        val fCursorY = bb.short.toInt() and 0xFFFF
        val fEncUs = bb.int

        val chunkLen = payloadLen - RosieUdpCrypto.VIDEO_FRAG_HDR
        val chunk = ByteArray(chunkLen)
        System.arraycopy(payload, RosieUdpCrypto.VIDEO_FRAG_HDR, chunk, 0, chunkLen)

        if (fseq < curSeq) return
        if (fseq != curSeq) {
            startNewFrame(
                fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
                fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
            )
        }

        if (fidx < frags.size && frags[fidx] == null) {
            frags[fidx] = chunk
            receivedCount++
        }
        tryCompleteFrame()
    }

    fun feedFecParity(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FEC_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || fidx != fcnt) return
        if (lastCompletedSeq >= 0 && fseq <= lastCompletedSeq) return

        val fFlags = bb.get().toInt() and 0xFF
        val fCodec = bb.get().toInt() and 0xFF
        val fSrcW = bb.short.toInt() and 0xFFFF
        val fSrcH = bb.short.toInt() and 0xFFFF
        val fStreamW = bb.short.toInt() and 0xFFFF
        val fStreamH = bb.short.toInt() and 0xFFFF
        val fRectX = bb.short.toInt() and 0xFFFF
        val fRectY = bb.short.toInt() and 0xFFFF
        val fRectW = bb.short.toInt() and 0xFFFF
        val fRectH = bb.short.toInt() and 0xFFFF
        val fCursorX = bb.short.toInt() and 0xFFFF
        val fCursorY = bb.short.toInt() and 0xFFFF
        val fEncUs = bb.int
        val lastLen = bb.short.toInt() and 0xFFFF

        val parLen = payloadLen - RosieUdpCrypto.VIDEO_FEC_HDR
        if (parLen <= 0 || lastLen <= 0 || lastLen > parLen) return
        val parity = ByteArray(parLen)
        System.arraycopy(payload, RosieUdpCrypto.VIDEO_FEC_HDR, parity, 0, parLen)

        if (fseq < curSeq) return
        if (fseq != curSeq) {
            startNewFrame(
                fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
                fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
            )
        }

        fecParity = parity
        fecLastChunkLen = lastLen
        tryCompleteFrame()
    }

    fun feedBlockFecParity(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FEC_BLK_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val groupStart = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || groupStart >= fcnt) return
        if (lastCompletedSeq >= 0 && fseq <= lastCompletedSeq) return

        val fFlags = bb.get().toInt() and 0xFF
        val fCodec = bb.get().toInt() and 0xFF
        val fSrcW = bb.short.toInt() and 0xFFFF
        val fSrcH = bb.short.toInt() and 0xFFFF
        val fStreamW = bb.short.toInt() and 0xFFFF
        val fStreamH = bb.short.toInt() and 0xFFFF
        val fRectX = bb.short.toInt() and 0xFFFF
        val fRectY = bb.short.toInt() and 0xFFFF
        val fRectW = bb.short.toInt() and 0xFFFF
        val fRectH = bb.short.toInt() and 0xFFFF
        val fCursorX = bb.short.toInt() and 0xFFFF
        val fCursorY = bb.short.toInt() and 0xFFFF
        val fEncUs = bb.int
        val groupCount = bb.short.toInt() and 0xFFFF
        val lastLen = bb.short.toInt() and 0xFFFF

        val parLen = payloadLen - RosieUdpCrypto.VIDEO_FEC_BLK_HDR
        if (parLen <= 0 || groupCount < 2 || groupStart + groupCount > fcnt || lastLen <= 0 || lastLen > parLen) return
        val blkIdx = groupStart / RosieUdpCrypto.FEC_GROUP_SIZE
        val parity = ByteArray(parLen)
        System.arraycopy(payload, RosieUdpCrypto.VIDEO_FEC_BLK_HDR, parity, 0, parLen)

        if (fseq < curSeq) return
        if (fseq != curSeq) {
            startNewFrame(
                fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
                fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
            )
        }

        if (blkIdx < blkParity.size) {
            blkParity[blkIdx] = parity
            blkLastLen[blkIdx] = lastLen
            blkGroupCount[blkIdx] = groupCount
        }
        tryCompleteFrame()
    }
}

/**
 * Live zero-allocation AEAD-UDP client socket with automatic Direct-LAN fast-lane bypass:
 *  - Probes BOTH `lanHost` (if provided) and primary `host` (e.g. Tailscale) in parallel.
 *  - Automatically locks onto Direct-LAN whenever reachable on the same Wi-Fi/subnet!
 *  - Reuses thread-confined `SessionCrypto` ciphers & scratch buffers for 0 GC stalls at 120 fps.
 */
class RosieUdpMediaClient(
    private val host: String,
    private val udpPort: Int,
    private val sessionId: Int,
    key: ByteArray,
    private val lanHost: String = "",
    private val onVideoFrame: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onAudioPacket: (VwpProtocol.ScreenAudioMsg) -> Unit,
    private val onUdpStateChanged: (ready: Boolean) -> Unit,
    private val onDirectLanChanged: (isDirectLan: Boolean) -> Unit = {},
    private val onUnrecoverableVideoLoss: (droppedSeq: Int) -> Unit = {},
) {
    private val udpKey: ByteArray = key.copyOf()
    private val txCrypto = RosieUdpCrypto.SessionCrypto(udpKey)
    private val rxCrypto = RosieUdpCrypto.SessionCrypto(udpKey)
    private val txSeq = AtomicLong(0L)
    private val running = AtomicBoolean(false)
    private val readyFlag = AtomicBoolean(false)
    private val directLanFlag = AtomicBoolean(false)
    private val rxReplay = RosieUdpCrypto.ReplayWindow()
    private val sendLock = Any()

    // TX scratch buffers guarded by `sendLock` (0 per-packet heap allocs!)
    private val txPlainBuf = ByteArray(64)
    private val txWireBuf = ByteArray(RosieUdpCrypto.HDR_BYTES + 64 + RosieUdpCrypto.TAG_BYTES)

    @Volatile private var socket: DatagramSocket? = null
    @Volatile private var primaryAddr: InetAddress? = null
    @Volatile private var lanAddr: InetAddress? = null
    @Volatile private var activePeerAddr: InetAddress? = null
    private var rxThread: Thread? = null
    private var probeThread: Thread? = null
    private var lastNackMs: Long = 0L

    private val reassembler = UdpVideoReassembler(
        onFrameComplete = { msg -> onVideoFrame(msg) },
        onPacketLoss = { droppedSeq ->
            onUnrecoverableVideoLoss(droppedSeq)
            val now = System.currentTimeMillis()
            if (now - lastNackMs >= 100L) {
                lastNackMs = now
                sendAckOrNack(ackedSeq = droppedSeq, decodeUs = 0, requestIdr = true)
            }
        },
    )

    val isReady: Boolean get() = readyFlag.get()
    val isDirectLan: Boolean get() = directLanFlag.get()

    fun start() {
        if (!running.compareAndSet(false, true)) return
        rxThread = Thread({
            try {
                val pAddr = InetAddress.getByName(host)
                val lAddr = if (lanHost.isNotBlank() && lanHost != host && lanHost != "127.0.0.1") {
                    try { InetAddress.getByName(lanHost) } catch (_: Throwable) { null }
                } else {
                    null
                }
                val ds = DatagramSocket()
                ds.soTimeout = 500
                try {
                    ds.receiveBufferSize = 2 * 1024 * 1024
                    ds.sendBufferSize = 256 * 1024
                } catch (_: Throwable) {
                }
                primaryAddr = pAddr
                lanAddr = lAddr
                activePeerAddr = pAddr
                socket = ds

                startProbeLoop()
                sendProbes()

                val rxWireBuf = ByteArray(1500)
                val rxPlainBuf = ByteArray(RosieUdpCrypto.MAX_PAYLOAD + 32)
                val pkt = DatagramPacket(rxWireBuf, rxWireBuf.size)
                while (running.get()) {
                    try {
                        ds.receive(pkt)
                    } catch (_: java.net.SocketTimeoutException) {
                        continue
                    } catch (_: Throwable) {
                        if (!running.get()) break
                        continue
                    }
                    val opened = rxCrypto.openInto(
                        expectedDir = RosieUdpCrypto.DIR_S2C,
                        expectedSessionId = sessionId,
                        replay = rxReplay,
                        packet = pkt.data,
                        packetLen = pkt.length,
                        outPlaintext = rxPlainBuf,
                    ) ?: continue

                    // Direct-LAN auto-upgrade: if authenticated packet arrived from LAN IP, lock onto LAN!
                    val fromLan = lAddr != null && pkt.address == lAddr
                    if (fromLan && directLanFlag.compareAndSet(false, true)) {
                        activePeerAddr = lAddr
                        onDirectLanChanged(true)
                    }

                    if (readyFlag.compareAndSet(false, true)) {
                        onUdpStateChanged(true)
                    }

                    when (opened.pktType) {
                        RosieUdpCrypto.PKT_VIDEO_FRAG -> {
                            reassembler.feedFragment(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_VIDEO_FEC -> {
                            reassembler.feedFecParity(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_VIDEO_FEC_BLK -> {
                            reassembler.feedBlockFecParity(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_AUDIO_PCM -> {
                            if (opened.payloadLen > 8) {
                                val bb = ByteBuffer.wrap(opened.payload, 0, opened.payloadLen).order(ByteOrder.LITTLE_ENDIAN)
                                val aseq = bb.int
                                val rate = bb.short.toInt() and 0xFFFF
                                val ch = bb.get().toInt() and 0xFF
                                val codec = bb.get().toInt() and 0xFF
                                val audio = ByteArray(opened.payloadLen - 8)
                                System.arraycopy(opened.payload, 8, audio, 0, audio.size)
                                onAudioPacket(VwpProtocol.ScreenAudioMsg(aseq, rate, ch, codec, audio))
                            }
                        }
                    }
                }
            } catch (_: Throwable) {
            } finally {
                if (directLanFlag.compareAndSet(true, false)) {
                    onDirectLanChanged(false)
                }
                if (readyFlag.compareAndSet(true, false)) {
                    onUdpStateChanged(false)
                }
            }
        }, "rosie-udp-rx").apply {
            isDaemon = true
            priority = Thread.MAX_PRIORITY
            start()
        }
    }

    private fun startProbeLoop() {
        probeThread = Thread({
            var probes = 0
            while (running.get()) {
                try {
                    Thread.sleep(if (!readyFlag.get() && probes < 6) 220L else 4000L)
                } catch (_: InterruptedException) {
                    return@Thread
                }
                if (!running.get()) break
                probes++
                sendProbes()
            }
        }, "rosie-udp-probe").apply { isDaemon = true; start() }
    }

    private fun sendSealedTo(addr: InetAddress, pktType: Int, payloadLen: Int): Boolean {
        val ds = socket ?: return false
        val seq = txSeq.incrementAndGet()
        return try {
            synchronized(sendLock) {
                val wireLen = txCrypto.sealInto(
                    dir = RosieUdpCrypto.DIR_C2S,
                    pktType = pktType,
                    sessionId = sessionId,
                    nonceSeq = seq,
                    plaintext = txPlainBuf,
                    plaintextLen = payloadLen,
                    outPacket = txWireBuf,
                )
                if (wireLen <= 0) return false
                ds.send(DatagramPacket(txWireBuf, wireLen, addr, udpPort))
            }
            true
        } catch (_: Throwable) {
            false
        }
    }

    private fun sendProbes() {
        val nowNs = System.nanoTime()
        val lAddr = lanAddr
        val pAddr = primaryAddr
        // Always probe Direct-LAN first if known (once locked on LAN, keepalive ONLY LAN so host stays on LAN!)
        if (directLanFlag.get() && lAddr != null) {
            synchronized(sendLock) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(1.toByte())
            }
            sendSealedTo(lAddr, RosieUdpCrypto.PKT_PROBE, 9)
            return
        }
        if (lAddr != null) {
            synchronized(sendLock) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(1.toByte())
            }
            sendSealedTo(lAddr, RosieUdpCrypto.PKT_PROBE, 9)
        }
        if (pAddr != null) {
            synchronized(sendLock) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(0.toByte())
            }
            sendSealedTo(pAddr, RosieUdpCrypto.PKT_PROBE, 9)
        }
    }

    fun sendPointerMove(kind: Int, button: Int, xNorm: Int, yNorm: Int): Boolean {
        if (!readyFlag.get()) return false
        val addr = activePeerAddr ?: return false
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 6).order(ByteOrder.LITTLE_ENDIAN)
            bb.put(kind.toByte())
            bb.put(button.toByte())
            bb.putShort(xNorm.coerceIn(0, 10000).toShort())
            bb.putShort(yNorm.coerceIn(0, 10000).toShort())
            return sendSealedTo(addr, RosieUdpCrypto.PKT_INPUT_MOVE, 6)
        }
    }

    fun sendAckOrNack(ackedSeq: Int, decodeUs: Int, requestIdr: Boolean): Boolean {
        if (!readyFlag.get()) return false
        val addr = activePeerAddr ?: return false
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(ackedSeq)
            bb.putInt(decodeUs.coerceAtLeast(0))
            bb.put((if (requestIdr) 1 else 0).toByte())
            return sendSealedTo(addr, RosieUdpCrypto.PKT_IDR_NACK, 9)
        }
    }

    fun close() {
        running.set(false)
        val wasReady = readyFlag.getAndSet(false)
        val wasLan = directLanFlag.getAndSet(false)
        probeThread?.interrupt()
        probeThread = null
        try {
            socket?.close()
        } catch (_: Throwable) {
        }
        socket = null
        rxThread?.interrupt()
        rxThread = null
        reassembler.reset()
        udpKey.fill(0)
        if (wasLan) onDirectLanChanged(false)
        if (wasReady) onUdpStateChanged(false)
    }
}
