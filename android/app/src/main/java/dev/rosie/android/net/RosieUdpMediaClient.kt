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
 * Authenticated AES-256-GCM AEAD-UDP fast lane with 64-packet anti-replay sliding window
 * and latest-frame-wins MTU-safe video fragment reassembly.
 *
 * ZERO external dependencies — uses standard JCA `AES/GCM/NoPadding` matching `rosie_pqc.h`
 * byte-for-byte.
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
    const val VIDEO_MAX_CHUNK: Int = 1024
    const val DIR_S2C: Int = 0
    const val DIR_C2S: Int = 1

    const val PKT_PROBE: Int = 1
    const val PKT_VIDEO_FRAG: Int = 2
    const val PKT_AUDIO_PCM: Int = 3
    const val PKT_INPUT_MOVE: Int = 4
    const val PKT_IDR_NACK: Int = 5
    const val PKT_VIDEO_FEC: Int = 6

    data class OpenedPacket(
        val pktType: Int,
        val sessionId: Int,
        val nonceSeq: Long,
        val payload: ByteArray,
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

        // Enforce anti-replay ONLY AFTER valid GCM authentication tag verification
        if (replay != null && !replay.checkAndAccept(nseq)) return null
        return OpenedPacket(pktType, sid, nseq, pt)
    }
}

/**
 * Pure-JVM latest-frame-wins video fragment reassembler for AEAD-UDP.
 *
 * When a newer `frameSeq` arrives while an older frame is incomplete, immediately drops the
 * stale frame (0 head-of-line blocking) and signals `onPacketLoss(droppedSeq)` so the caller
 * can fire an instant `IDR_NACK` for P-frame recovery.
 */
class UdpVideoReassembler(
    private val onFrameComplete: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onPacketLoss: (droppedFrameSeq: Int) -> Unit = {},
) {
    private var curSeq: Int = -1
    private var curFragCount: Int = 0
    private var receivedCount: Int = 0
    private var frags: Array<ByteArray?> = emptyArray()
    private var fecParity: ByteArray? = null
    private var fecLastChunkLen: Int = 0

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

    private fun tryCompleteFrame() {
        if (curSeq < 0 || curFragCount <= 0) return
        if (receivedCount == curFragCount - 1 && fecParity != null && curFragCount >= 2) {
            // 0-RTT XOR FEC single-drop recovery! Reconstruct the exact missing fragment.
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
        receivedCount = 0
        onFrameComplete(msg)
    }

    fun feedFragment(payload: ByteArray) {
        if (payload.size <= RosieUdpCrypto.VIDEO_FRAG_HDR) return
        val bb = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt <= 0 || fcnt > 255 || fidx >= fcnt) return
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

        val chunkLen = payload.size - RosieUdpCrypto.VIDEO_FRAG_HDR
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

    fun feedFecParity(payload: ByteArray) {
        if (payload.size <= RosieUdpCrypto.VIDEO_FEC_HDR) return
        val bb = ByteBuffer.wrap(payload).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > 255 || fidx != fcnt) return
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

        val parLen = payload.size - RosieUdpCrypto.VIDEO_FEC_HDR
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
}

/**
 * Live AEAD-UDP client socket connected to the desktop host's UDP media port.
 * Sends periodic authenticated `PROBE` packets to punch NAT/Tailscale firewalls and confirms
 * `isUdpReady` the instant the host replies.
 */
class RosieUdpMediaClient(
    private val host: String,
    private val udpPort: Int,
    private val sessionId: Int,
    key: ByteArray,
    private val onVideoFrame: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onAudioPacket: (VwpProtocol.ScreenAudioMsg) -> Unit,
    private val onUdpStateChanged: (ready: Boolean) -> Unit,
    private val onUnrecoverableVideoLoss: (droppedSeq: Int) -> Unit = {},
) {
    private val udpKey: ByteArray = key.copyOf()
    private val txSeq = AtomicLong(0L)
    private val running = AtomicBoolean(false)
    private val readyFlag = AtomicBoolean(false)
    private val rxReplay = RosieUdpCrypto.ReplayWindow()
    private val sendLock = Any()

    @Volatile private var socket: DatagramSocket? = null
    @Volatile private var peerAddr: InetAddress? = null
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

    fun start() {
        if (!running.compareAndSet(false, true)) return
        rxThread = Thread({
            try {
                val addr = InetAddress.getByName(host)
                val ds = DatagramSocket()
                ds.soTimeout = 500
                try {
                    ds.receiveBufferSize = 1024 * 1024
                    ds.sendBufferSize = 256 * 1024
                } catch (_: Throwable) {
                }
                peerAddr = addr
                socket = ds

                // Start lightweight NAT punch + keepalive probe loop
                startProbeLoop()
                sendProbe()

                val buf = ByteArray(1500)
                val pkt = DatagramPacket(buf, buf.size)
                while (running.get()) {
                    try {
                        ds.receive(pkt)
                    } catch (_: java.net.SocketTimeoutException) {
                        continue
                    } catch (_: Throwable) {
                        if (!running.get()) break
                        continue
                    }
                    val opened = RosieUdpCrypto.open(
                        key = udpKey,
                        expectedDir = RosieUdpCrypto.DIR_S2C,
                        expectedSessionId = sessionId,
                        replay = rxReplay,
                        packet = pkt.data,
                        packetLen = pkt.length,
                    ) ?: continue

                    if (readyFlag.compareAndSet(false, true)) {
                        onUdpStateChanged(true)
                    }

                    when (opened.pktType) {
                        RosieUdpCrypto.PKT_VIDEO_FRAG -> {
                            reassembler.feedFragment(opened.payload)
                        }
                        RosieUdpCrypto.PKT_VIDEO_FEC -> {
                            reassembler.feedFecParity(opened.payload)
                        }
                        RosieUdpCrypto.PKT_AUDIO_PCM -> {
                            if (opened.payload.size > 8) {
                                val bb = ByteBuffer.wrap(opened.payload).order(ByteOrder.LITTLE_ENDIAN)
                                val aseq = bb.int
                                val rate = bb.short.toInt() and 0xFFFF
                                val ch = bb.get().toInt() and 0xFF
                                val codec = bb.get().toInt() and 0xFF
                                val pcm = ByteArray(opened.payload.size - 8)
                                System.arraycopy(opened.payload, 8, pcm, 0, pcm.size)
                                onAudioPacket(VwpProtocol.ScreenAudioMsg(aseq, rate, ch, codec, pcm))
                            }
                        }
                    }
                }
            } catch (_: Throwable) {
            } finally {
                if (readyFlag.compareAndSet(true, false)) {
                    onUdpStateChanged(false)
                }
            }
        }, "rosie-udp-rx").apply { isDaemon = true; start() }
    }

    private fun startProbeLoop() {
        probeThread = Thread({
            var probes = 0
            while (running.get()) {
                try {
                    Thread.sleep(if (!readyFlag.get() && probes < 6) 250L else 4000L)
                } catch (_: InterruptedException) {
                    return@Thread
                }
                if (!running.get()) break
                probes++
                sendProbe()
            }
        }, "rosie-udp-probe").apply { isDaemon = true; start() }
    }

    private fun sendSealed(pktType: Int, payload: ByteArray): Boolean {
        val ds = socket ?: return false
        val addr = peerAddr ?: return false
        val seq = txSeq.incrementAndGet()
        val sealed = RosieUdpCrypto.seal(
            key = udpKey,
            dir = RosieUdpCrypto.DIR_C2S,
            pktType = pktType,
            sessionId = sessionId,
            nonceSeq = seq,
            plaintext = payload,
        ) ?: return false
        return try {
            synchronized(sendLock) {
                ds.send(DatagramPacket(sealed, sealed.size, addr, udpPort))
            }
            true
        } catch (_: Throwable) {
            false
        }
    }

    fun sendProbe(): Boolean {
        val payload = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
            .putLong(System.nanoTime())
            .array()
        return sendSealed(RosieUdpCrypto.PKT_PROBE, payload)
    }

    fun sendPointerMove(kind: Int, button: Int, xNorm: Int, yNorm: Int): Boolean {
        if (!readyFlag.get()) return false
        val bb = ByteBuffer.allocate(6).order(ByteOrder.LITTLE_ENDIAN)
        bb.put(kind.toByte())
        bb.put(button.toByte())
        bb.putShort(xNorm.coerceIn(0, 10000).toShort())
        bb.putShort(yNorm.coerceIn(0, 10000).toShort())
        return sendSealed(RosieUdpCrypto.PKT_INPUT_MOVE, bb.array())
    }

    fun sendAckOrNack(ackedSeq: Int, decodeUs: Int, requestIdr: Boolean): Boolean {
        if (!readyFlag.get()) return false
        val bb = ByteBuffer.allocate(9).order(ByteOrder.LITTLE_ENDIAN)
        bb.putInt(ackedSeq)
        bb.putInt(decodeUs.coerceAtLeast(0))
        bb.put((if (requestIdr) 1 else 0).toByte())
        return sendSealed(RosieUdpCrypto.PKT_IDR_NACK, bb.array())
    }

    fun close() {
        running.set(false)
        val wasReady = readyFlag.getAndSet(false)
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
        if (wasReady) onUdpStateChanged(false)
    }
}
