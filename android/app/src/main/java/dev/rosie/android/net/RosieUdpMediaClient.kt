package dev.rosie.android.net

import dev.rosie.android.core.PathMtuDiscovery
import dev.rosie.android.core.UdpPathTier
import dev.rosie.android.core.UsbNetClassifier
import java.net.DatagramPacket
import java.net.DatagramSocket
import java.net.Inet4Address
import java.net.InetAddress
import java.net.NetworkInterface
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import java.util.concurrent.atomic.AtomicLong
import javax.crypto.Cipher
import javax.crypto.spec.GCMParameterSpec
import javax.crypto.spec.SecretKeySpec
import kotlin.math.abs

/**
 * Pure-JVM 1:1 mirror of `src/core/rosie_udp_media.{h,c}`:
 *  - Zero-allocation reusable thread-confined `AES/GCM/NoPadding` ciphers (`SessionCrypto`)
 *  - 64-packet anti-replay sliding window
 *  - Path-aware MTU (`1360 B` LAN-UDP / `1160 B` WAN-UDP), up to `2048` fragments (~2.78 MB frames)
 *  - Block-interleaved XOR FEC (`8`-frag IDR blocks / `16`-frag P-frame blocks) + legacy FEC
 *  - Wi-Fi WMM `AC_VI` Video DSCP priority (`trafficClass = 0xA0`)
 *  - 2x redundant all-input fast lane (`PKT_INPUT_REL`) with O(1) server-side seq dedup
 */
object RosieUdpCrypto {
    const val MAGIC0: Byte = 0x52 // 'R'
    const val MAGIC1: Byte = 0x55 // 'U'
    const val VERSION: Byte = 1
    const val HDR_BYTES: Int = 16
    const val TAG_BYTES: Int = 16
    const val MAX_PAYLOAD: Int = 1440
    const val VIDEO_FRAG_HDR: Int = 34
    const val VIDEO_FEC_HDR: Int = 36
    const val VIDEO_FEC_BLK_HDR: Int = 38
    const val VIDEO_RS_HDR: Int = 40
    const val VIDEO_MAX_CHUNK: Int = 1360
    const val VIDEO_MAX_FRAGS: Int = 2048
    const val FEC_GROUP_SIZE: Int = 16
    const val FEC_GROUP_IDR: Int = 8
    const val DIR_S2C: Int = 0
    const val DIR_C2S: Int = 1

    const val PKT_PROBE: Int = 1
    const val PKT_VIDEO_FRAG: Int = 2
    const val PKT_AUDIO_PCM: Int = 3
    const val PKT_INPUT_MOVE: Int = 4
    const val PKT_IDR_NACK: Int = 5
    const val PKT_VIDEO_FEC: Int = 6
    const val PKT_VIDEO_FEC_BLK: Int = 7
    const val PKT_INPUT_REL: Int = 8
    const val PKT_VIDEO_RS: Int = 9
    const val PKT_VIDEO_NACK: Int = 10
    const val PKT_INPUT_KEY: Int = 11
    const val PKT_INPUT_REL_MSE: Int = 12
    const val PKT_GAMEPAD: Int = 13
    const val PKT_RUMBLE: Int = 14
    const val PKT_MTU_PROBE: Int = 15
    const val PKT_MIC_AUDIO: Int = 16
    const val NACK_MAX_INDICES: Int = 32

    /** Discover active wired USB-NCM / RNDIS IPv4 address (`rndis0`, `ncm0`, `usb0`). */
    fun detectLocalUsbIpv4(): String {
        return try {
            val ifaces = NetworkInterface.getNetworkInterfaces() ?: return ""
            while (ifaces.hasMoreElements()) {
                val iface = ifaces.nextElement()
                if (!iface.isUp || iface.isLoopback || iface.isVirtual) continue
                if (!UsbNetClassifier.isUsbInterfaceName(iface.name)) continue
                val addrs = iface.inetAddresses
                while (addrs.hasMoreElements()) {
                    val addr = addrs.nextElement()
                    if (addr !is Inet4Address || addr.isLoopbackAddress) continue
                    val host = addr.hostAddress ?: continue
                    if (host.isNotBlank()) return host
                }
            }
            ""
        } catch (_: Throwable) {
            ""
        }
    }

    /** Discover active RFC 1918 local Wi-Fi/Ethernet IPv4 (excludes loopback & Tailscale 100.64/10). */
    fun detectLocalLanIpv4(): String {
        return try {
            var fallback = ""
            val ifaces = NetworkInterface.getNetworkInterfaces() ?: return ""
            while (ifaces.hasMoreElements()) {
                val iface = ifaces.nextElement()
                if (!iface.isUp || iface.isLoopback || iface.isVirtual) continue
                val n = iface.name.lowercase()
                if (n.startsWith("tun") || n.startsWith("tailscale") || n.startsWith("wg") || n.startsWith("rmnet")) {
                    continue
                }
                val addrs = iface.inetAddresses
                while (addrs.hasMoreElements()) {
                    val addr = addrs.nextElement()
                    if (addr !is Inet4Address || addr.isLoopbackAddress) continue
                    val b = addr.address
                    val a = b[0].toInt() and 0xFF
                    val c = b[1].toInt() and 0xFF
                    val isRfc1918 = (a == 192 && c == 168) || a == 10 || (a == 172 && c in 16..31)
                    if (!isRfc1918) continue
                    val host = addr.hostAddress ?: continue
                    if (n.startsWith("wlan") || n.startsWith("eth")) return host
                    if (fallback.isEmpty()) fallback = host
                }
            }
            fallback
        } catch (_: Throwable) {
            ""
        }
    }

    data class OpenedPacket(
        val pktType: Int,
        val sessionId: Int,
        val nonceSeq: Long,
        val payload: ByteArray,
        val payloadLen: Int = payload.size,
    )

    /** 512-packet sliding anti-replay window (zero-alloc 8×64-bit bitmap). */
    class ReplayWindow {
        private var maxSeq: Long = 0L
        private val words = LongArray(8)
        private var initialized: Boolean = false

        fun reset() {
            maxSeq = 0L
            words.fill(0L)
            initialized = false
        }

        private fun shiftLeft(shift: Int) {
            if (shift >= 512) {
                words.fill(0L)
                return
            }
            val wordShift = shift ushr 6
            val bitShift = shift and 63
            for (i in 7 downTo 0) {
                val src = i - wordShift
                var v = if (src >= 0) words[src] shl bitShift else 0L
                if (bitShift != 0 && src - 1 >= 0) {
                    v = v or (words[src - 1] ushr (64 - bitShift))
                }
                words[i] = v
            }
        }

        fun checkAndAccept(seq: Long): Boolean {
            if (seq <= 0L) return false
            if (!initialized) {
                initialized = true
                maxSeq = seq
                words.fill(0L)
                words[0] = 1L
                return true
            }
            if (seq > maxSeq) {
                val diff = seq - maxSeq
                if (diff >= 512L) {
                    words.fill(0L)
                    words[0] = 1L
                } else {
                    shiftLeft(diff.toInt())
                    words[0] = words[0] or 1L
                }
                maxSeq = seq
                return true
            }
            val age = maxSeq - seq
            if (age >= 512L) return false
            val wIdx = (age ushr 6).toInt()
            val bit = 1L shl (age and 63L).toInt()
            if ((words[wIdx] and bit) != 0L) return false
            words[wIdx] = words[wIdx] or bit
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

data class UdpMediaTelemetry(
    val fecRecoveredCount: Long = 0L,
    val retxRequestedCount: Long = 0L,
    val droppedFramesCount: Long = 0L,
    val udpRttMs: Float = 0f,
    val udpJitterMs: Float = 0f,
    val mtuChunk: Int = PathMtuDiscovery.MIN_CHUNK,
    val transportTier: UdpPathTier = UdpPathTier.WAN,
)

/**
 * Pure-JVM 4-slot jitter-aware video fragment reassembler with Systematic Cauchy Reed-Solomon
 * `GF(2^8)` FEC (`PKT_VIDEO_RS`), sub-frame per-packet NACK/ARQ (`PKT_VIDEO_NACK`), and
 * backward-compatible Block-XOR & Legacy-XOR FEC.
 *
 * Out-of-order packets or trailing parity/retransmitted shards from frame `N` are NEVER murdered
 * by frame `N+1` arriving early: incomplete frames stay alive for a `28 ms` grace window (or until
 * evicted by `N+4`), requesting sub-frame ARQ retransmission within ~2 ms on LAN!
 */
class UdpVideoReassembler(
    private val onFrameComplete: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onPacketLoss: (droppedFrameSeq: Int) -> Unit = {},
    private val onFecRecovered: () -> Unit = {},
    private val onRequestFragRetx: (frameSeq: Int, fragCount: Int, missing: IntArray, count: Int) -> Unit = { _, _, _, _ -> },
    private val clockMs: () -> Long = { System.nanoTime() / 1_000_000L },
    private val outOfOrderGraceMs: Long = 28L,
) {
    private class RsBlockState(val start: Int, val k: Int, val m: Int, val lastLen: Int) {
        val parity: Array<ByteArray?> = arrayOfNulls(m)
        var parityCount: Int = 0
        var maxShardLen: Int = 0
    }

    private class FrameSlot(
        val seq: Int,
        val fragCount: Int,
        val flags: Int,
        val codec: Int,
        val srcW: Int,
        val srcH: Int,
        val streamW: Int,
        val streamH: Int,
        val rectX: Int,
        val rectY: Int,
        val rectW: Int,
        val rectH: Int,
        val cursorX: Int,
        val cursorY: Int,
        val encodeUs: Int,
    ) {
        val frags: Array<ByteArray?> = arrayOfNulls(fragCount)
        var receivedCount: Int = 0
        var highestFragIdx: Int = -1
        var supersededAtMs: Long = 0L
        var lastNackMs: Long = 0L
        var nackAttempts: Int = 0

        // Legacy single-block XOR FEC
        var fecParity: ByteArray? = null
        var fecLastChunkLen: Int = 0

        // Legacy block-interleaved XOR FEC (indexed by groupStart / 8)
        val nBlkSlots: Int = (fragCount + RosieUdpCrypto.FEC_GROUP_IDR - 1) / RosieUdpCrypto.FEC_GROUP_IDR
        val blkParity: Array<ByteArray?> = arrayOfNulls(nBlkSlots)
        val blkStart: IntArray = IntArray(nBlkSlots)
        val blkLastLen: IntArray = IntArray(nBlkSlots)
        val blkGroupCount: IntArray = IntArray(nBlkSlots)

        // Systematic Cauchy Reed-Solomon GF(2^8) blocks (indexed by blkStart / 8)
        val rsBlocks: Array<RsBlockState?> = arrayOfNulls(nBlkSlots)
    }

    private val slots: Array<FrameSlot?> = arrayOfNulls(4)
    private val nackScratch = IntArray(RosieUdpCrypto.NACK_MAX_INDICES)
    private var highestSeenSeq: Int = -1
    private var lastCompletedSeq: Int = -1
    @Volatile private var arqEnabled: Boolean = true
    @Volatile private var graceWindowMs: Long = outOfOrderGraceMs

    fun setNetProfile(enableArq: Boolean, graceMs: Long) {
        arqEnabled = enableArq
        graceWindowMs = graceMs.coerceIn(10L, 250L)
    }

    fun reset() {
        for (i in slots.indices) slots[i] = null
        highestSeenSeq = -1
        lastCompletedSeq = -1
    }

    private fun maybeRequestMissingFrags(s: FrameSlot, nowMs: Long, superseded: Boolean) {
        if (!arqEnabled) return
        if (s.receivedCount >= s.fragCount || s.nackAttempts >= 2) return
        if (s.lastNackMs > 0L && (nowMs - s.lastNackMs) < 7L) return
        // When superseded by the next frame, scan all frag indices; while in-flight, only scan
        // indices strictly behind (highestFragIdx - 5) so normal Wi-Fi reordering / RS-FEC aren't NACKed early!
        val scanEnd = if (superseded) s.fragCount else (s.highestFragIdx - 5)
        if (scanEnd <= 0) return
        var mcnt = 0
        for (i in 0 until scanEnd) {
            if (s.frags[i] == null) {
                nackScratch[mcnt++] = i
                if (mcnt >= RosieUdpCrypto.NACK_MAX_INDICES) break
            }
        }
        if (mcnt > 0) {
            s.lastNackMs = nowMs
            s.nackAttempts++
            onRequestFragRetx(s.seq, s.fragCount, nackScratch, mcnt)
        }
    }

    private fun getOrCreateSlot(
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
    ): FrameSlot? {
        if (lastCompletedSeq >= 0 && fseq <= lastCompletedSeq) return null
        if (highestSeenSeq >= 0 && fseq < highestSeenSeq - 3) return null

        val idx = fseq and 3
        val existing = slots[idx]
        if (existing != null && existing.seq == fseq) {
            return existing
        }

        val nowMs = clockMs()
        // If this ring slot holds an older incomplete frame, evict it cleanly as lost
        if (existing != null) {
            val dropped = existing.seq
            slots[idx] = null
            if (dropped > lastCompletedSeq) {
                lastCompletedSeq = dropped
                onPacketLoss(dropped)
            }
        }

        // Mark any older incomplete frames as superseded so their grace window begins AND fire an
        // immediate sub-frame ARQ NACK for any missing fragments (~2 ms LAN recovery before drop!).
        if (fseq > highestSeenSeq) {
            highestSeenSeq = fseq
            for (i in slots.indices) {
                val other = slots[i] ?: continue
                if (other.seq < fseq) {
                    if (other.supersededAtMs == 0L) {
                        other.supersededAtMs = nowMs
                    }
                    maybeRequestMissingFrags(other, nowMs, superseded = true)
                }
            }
        }

        val fresh = FrameSlot(
            fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
            fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
        )
        slots[idx] = fresh
        expireStaleSlots(nowMs)
        return fresh
    }

    fun expireStaleSlots(nowMs: Long = clockMs()) {
        // Expire older incomplete frames only after the out-of-order grace window elapses
        var oldestExpired = -1
        for (i in slots.indices) {
            val s = slots[i] ?: continue
            if (s.supersededAtMs > 0L && (nowMs - s.supersededAtMs) >= graceWindowMs) {
                slots[i] = null
                if (s.seq > oldestExpired) oldestExpired = s.seq
            }
        }
        if (oldestExpired > lastCompletedSeq) {
            lastCompletedSeq = oldestExpired
            onPacketLoss(oldestExpired)
            emitCompletedFrames()
        }
    }

    private fun tryRecoverRsBlock(s: FrameSlot, rs: RsBlockState) {
        if (rs.parityCount <= 0 || rs.maxShardLen <= 0) return
        if (rs.start < 0 || rs.start + rs.k > s.fragCount) return
        var missingData = 0
        for (i in 0 until rs.k) {
            if (s.frags[rs.start + i] == null) missingData++
        }
        if (missingData == 0 || missingData > rs.parityCount) return

        val shards = arrayOfNulls<ByteArray>(rs.k + rs.m)
        for (i in 0 until rs.k) shards[i] = s.frags[rs.start + i]
        for (p in 0 until rs.m) shards[rs.k + p] = rs.parity[p]

        if (RosieFec.decodeMissingInPlace(shards, rs.k, rs.m, rs.maxShardLen, rs.lastLen)) {
            var recoveredNow = 0
            for (i in 0 until rs.k) {
                if (s.frags[rs.start + i] == null && shards[i] != null) {
                    s.frags[rs.start + i] = shards[i]
                    s.receivedCount++
                    recoveredNow++
                }
            }
            if (recoveredNow > 0) {
                for (r in 0 until recoveredNow) onFecRecovered()
            }
        }
    }

    private fun tryRecoverBlock(s: FrameSlot, slot: Int) {
        if (slot < 0 || slot >= s.blkParity.size) return
        val par = s.blkParity[slot] ?: return
        val gStart = s.blkStart[slot]
        val gCnt = s.blkGroupCount[slot]
        if (gCnt < 2 || gStart < 0 || gStart + gCnt > s.fragCount) return

        var missingIdx = -1
        var missingCount = 0
        for (i in gStart until gStart + gCnt) {
            if (s.frags[i] == null) {
                missingIdx = i
                missingCount++
                if (missingCount > 1) return
            }
        }
        if (missingCount != 1 || missingIdx < 0) return

        val recovered = par.copyOf()
        for (i in gStart until gStart + gCnt) {
            val c = s.frags[i] ?: continue
            val n = minOf(c.size, recovered.size)
            for (b in 0 until n) {
                recovered[b] = (recovered[b].toInt() xor c[b].toInt()).toByte()
            }
        }
        val exactLen = if (missingIdx == gStart + gCnt - 1) {
            s.blkLastLen[slot].coerceIn(1, recovered.size)
        } else {
            recovered.size
        }
        s.frags[missingIdx] = if (exactLen == recovered.size) recovered else recovered.copyOf(exactLen)
        s.blkParity[slot] = null
        s.receivedCount++
        onFecRecovered()
    }

    private fun tryCompleteSlot(s: FrameSlot) {
        if (s.receivedCount < s.fragCount) {
            for (i in s.rsBlocks.indices) {
                val rs = s.rsBlocks[i] ?: continue
                tryRecoverRsBlock(s, rs)
                if (s.receivedCount == s.fragCount) break
            }
        }
        if (s.receivedCount < s.fragCount && s.blkParity.isNotEmpty()) {
            for (idx in s.blkParity.indices) {
                if (s.blkParity[idx] != null) tryRecoverBlock(s, idx)
            }
        }
        if (s.receivedCount == s.fragCount - 1 && s.fecParity != null && s.fragCount >= 2) {
            var missingIdx = -1
            for (i in 0 until s.fragCount) {
                if (s.frags[i] == null) {
                    missingIdx = i
                    break
                }
            }
            if (missingIdx >= 0) {
                val par = s.fecParity!!
                val recovered = par.copyOf()
                for (i in 0 until s.fragCount) {
                    val c = s.frags[i] ?: continue
                    val n = minOf(c.size, recovered.size)
                    for (b in 0 until n) {
                        recovered[b] = (recovered[b].toInt() xor c[b].toInt()).toByte()
                    }
                }
                val exactLen = if (missingIdx == s.fragCount - 1) {
                    s.fecLastChunkLen.coerceIn(1, recovered.size)
                } else {
                    recovered.size
                }
                s.frags[missingIdx] = if (exactLen == recovered.size) recovered else recovered.copyOf(exactLen)
                s.receivedCount++
                onFecRecovered()
            }
        }

        if (s.receivedCount != s.fragCount) return

        // Flush any completed frames in sequence order! (If an older frame in the ring is ALSO
        // complete, emit it first; if older frames are still waiting inside grace window, wait for
        // them ONLY if this is NOT a keyframe and an older frame is < graceMs old!)
        val isKey = (s.flags and VwpProtocol.SFRAME_FLAG_KEYFRAME) != 0
        if (isKey) {
            // A fresh keyframe makes all older incomplete frames obsolete immediately — discard silently!
            for (i in slots.indices) {
                val other = slots[i] ?: continue
                if (other.seq < s.seq) slots[i] = null
            }
        }
        emitCompletedFrames()
    }

    private fun emitCompletedFrames() {
        while (true) {
            var bestIdx = -1
            var bestSeq = Int.MAX_VALUE
            for (i in slots.indices) {
                val cand = slots[i] ?: continue
                if (cand.seq < bestSeq) {
                    bestSeq = cand.seq
                    bestIdx = i
                }
            }
            if (bestIdx < 0) return
            val oldest = slots[bestIdx] ?: return
            if (oldest.receivedCount != oldest.fragCount) {
                // Oldest slot still waiting inside grace window for 1-2 delayed packets; hold newer
                // completed P-frames briefly so we emit strictly in-order without breaking P-chain!
                return
            }
            slots[bestIdx] = null
            var totalBytes = 0
            var ok = true
            for (i in 0 until oldest.fragCount) {
                val c = oldest.frags[i]
                if (c == null) {
                    ok = false
                    break
                }
                totalBytes += c.size
            }
            if (!ok) continue
            val full = ByteArray(totalBytes)
            var pos = 0
            for (i in 0 until oldest.fragCount) {
                val c = oldest.frags[i]!!
                System.arraycopy(c, 0, full, pos, c.size)
                pos += c.size
            }
            lastCompletedSeq = oldest.seq
            onFrameComplete(
                VwpProtocol.ScreenFrameMsg(
                    frameSeq = oldest.seq,
                    flags = oldest.flags,
                    codec = oldest.codec,
                    srcW = oldest.srcW,
                    srcH = oldest.srcH,
                    streamW = oldest.streamW,
                    streamH = oldest.streamH,
                    rectX = oldest.rectX,
                    rectY = oldest.rectY,
                    rectW = oldest.rectW,
                    rectH = oldest.rectH,
                    cursorX = oldest.cursorX,
                    cursorY = oldest.cursorY,
                    captureTsUs = 0L,
                    encodeUs = oldest.encodeUs,
                    data = full,
                ),
            )
        }
    }

    fun feedFragment(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FRAG_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt <= 0 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || fidx >= fcnt) return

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

        val slot = getOrCreateSlot(
            fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
            fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
        ) ?: return

        val chunkLen = payloadLen - RosieUdpCrypto.VIDEO_FRAG_HDR
        if (fidx < slot.frags.size && slot.frags[fidx] == null) {
            val chunk = ByteArray(chunkLen)
            System.arraycopy(payload, RosieUdpCrypto.VIDEO_FRAG_HDR, chunk, 0, chunkLen)
            slot.frags[fidx] = chunk
            slot.receivedCount++
            if (fidx > slot.highestFragIdx) slot.highestFragIdx = fidx
        }
        tryCompleteSlot(slot)
        if (slot.receivedCount < slot.fragCount && slot.fragCount >= 8 &&
            (slot.highestFragIdx + 1 - slot.receivedCount) >= 5
        ) {
            // Burst exceeded 4-shard RS-FEC inside an in-flight frame: request fast ARQ immediately!
            maybeRequestMissingFrags(slot, clockMs(), superseded = false)
        }
    }

    fun feedFecParity(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FEC_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val fidx = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || fidx != fcnt) return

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
        val slot = getOrCreateSlot(
            fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
            fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
        ) ?: return

        val parity = ByteArray(parLen)
        System.arraycopy(payload, RosieUdpCrypto.VIDEO_FEC_HDR, parity, 0, parLen)
        slot.fecParity = parity
        slot.fecLastChunkLen = lastLen
        tryCompleteSlot(slot)
    }

    fun feedBlockFecParity(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_FEC_BLK_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val groupStart = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || groupStart >= fcnt) return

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
        val slot = getOrCreateSlot(
            fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
            fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
        ) ?: return

        val blkIdx = groupStart / RosieUdpCrypto.FEC_GROUP_IDR
        if (blkIdx in slot.blkParity.indices) {
            val parity = ByteArray(parLen)
            System.arraycopy(payload, RosieUdpCrypto.VIDEO_FEC_BLK_HDR, parity, 0, parLen)
            slot.blkParity[blkIdx] = parity
            slot.blkStart[blkIdx] = groupStart
            slot.blkLastLen[blkIdx] = lastLen
            slot.blkGroupCount[blkIdx] = groupCount
        }
        tryCompleteSlot(slot)
    }

    fun feedRsParity(payload: ByteArray, payloadLen: Int = payload.size) {
        if (payloadLen <= RosieUdpCrypto.VIDEO_RS_HDR || payloadLen > payload.size) return
        val bb = ByteBuffer.wrap(payload, 0, payloadLen).order(ByteOrder.LITTLE_ENDIAN)
        val fseq = bb.int
        val blkStart = bb.short.toInt() and 0xFFFF
        val fcnt = bb.short.toInt() and 0xFFFF
        if (fcnt < 2 || fcnt > RosieUdpCrypto.VIDEO_MAX_FRAGS || blkStart >= fcnt) return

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
        val blkK = bb.get().toInt() and 0xFF
        val blkM = bb.get().toInt() and 0xFF
        val pidx = bb.get().toInt() and 0xFF
        bb.get() // reserved
        val lastLen = bb.short.toInt() and 0xFFFF

        val parLen = payloadLen - RosieUdpCrypto.VIDEO_RS_HDR
        if (parLen <= 0 || blkK < 2 || blkK > RosieFec.MAX_DATA || blkM < 1 || blkM > RosieFec.MAX_PARITY ||
            pidx >= blkM || blkStart + blkK > fcnt || lastLen <= 0 || lastLen > parLen
        ) {
            return
        }

        val slot = getOrCreateSlot(
            fseq, fcnt, fFlags, fCodec, fSrcW, fSrcH, fStreamW, fStreamH,
            fRectX, fRectY, fRectW, fRectH, fCursorX, fCursorY, fEncUs,
        ) ?: return

        val blkIdx = blkStart / RosieUdpCrypto.FEC_GROUP_IDR
        if (blkIdx in slot.rsBlocks.indices) {
            var rs = slot.rsBlocks[blkIdx]
            if (rs == null || rs.k != blkK || rs.m != blkM || rs.start != blkStart) {
                rs = RsBlockState(blkStart, blkK, blkM, lastLen)
                slot.rsBlocks[blkIdx] = rs
            }
            if (rs.parity[pidx] == null) {
                val par = ByteArray(parLen)
                System.arraycopy(payload, RosieUdpCrypto.VIDEO_RS_HDR, par, 0, parLen)
                rs.parity[pidx] = par
                rs.parityCount++
                if (parLen > rs.maxShardLen) rs.maxShardLen = parLen
            }
        }
        tryCompleteSlot(slot)
    }
}

/**
 * Live zero-allocation AEAD-UDP client socket with:
 *  - Automatic Direct-LAN fast-lane bypass (probes LAN IP + Tailscale IP in parallel)
 *  - Wi-Fi WMM `AC_VI` video priority (`trafficClass = 0xA0`) & 4 MB RX buffer
 *  - 2x redundant all-input fast lane (`sendReliableInput`) with server-side seq dedup
 *  - Real-time UDP RTT, Jitter, FEC recovery, and drop telemetry for the Performance Debug HUD
 */
class RosieUdpMediaClient(
    private val host: String,
    private val udpPort: Int,
    private val sessionId: Int,
    key: ByteArray,
    private val lanHost: String = "",
    private val usbHost: String = "",
    private val preBoundSocket: DatagramSocket? = null,
    private val onVideoFrame: (VwpProtocol.ScreenFrameMsg) -> Unit,
    private val onAudioPacket: (VwpProtocol.ScreenAudioMsg) -> Unit,
    private val onUdpStateChanged: (ready: Boolean) -> Unit,
    private val onDirectLanChanged: (isDirectLan: Boolean) -> Unit = {},
    private val onTransportTierChanged: (UdpPathTier) -> Unit = {},
    private val onUnrecoverableVideoLoss: (droppedSeq: Int) -> Unit = {},
    private val onGamepadRumble: (padId: Int, lowFreq: Int, highFreq: Int, durationMs: Int) -> Unit = { _, _, _, _ -> },
) {
    private val udpKey: ByteArray = key.copyOf()
    private val txCrypto = RosieUdpCrypto.SessionCrypto(udpKey)
    private val rxCrypto = RosieUdpCrypto.SessionCrypto(udpKey)
    private val txSeq = AtomicLong(0L)
    private val relInputSeq = AtomicInteger(0)
    private val gameKeySeq = AtomicInteger(0)
    private val gameRelSeq = AtomicInteger(0)
    private val gamepadSeq = AtomicInteger(0)
    private val running = AtomicBoolean(false)
    private val readyFlag = AtomicBoolean(false)
    private val directLanFlag = AtomicBoolean(false)
    private val rxReplay = RosieUdpCrypto.ReplayWindow()
    private val sendLock = Any()

    // Live atomic telemetry for the Performance Debug HUD
    private val fecRecoveredCounter = AtomicLong(0L)
    private val retxRequestedCounter = AtomicLong(0L)
    private val droppedFramesCounter = AtomicLong(0L)
    @Volatile private var smoothUdpRttMs: Float = 0f
    @Volatile private var smoothUdpJitterMs: Float = 0f

    // TX scratch buffers guarded by `sendLock` (sized for full 1440B PMTUD probes, 0 heap allocs!)
    private val txPlainBuf = ByteArray(RosieUdpCrypto.MAX_PAYLOAD)
    private val txWireBuf = ByteArray(RosieUdpCrypto.HDR_BYTES + RosieUdpCrypto.MAX_PAYLOAD + RosieUdpCrypto.TAG_BYTES)

    @Volatile private var socket: DatagramSocket? = null
    @Volatile private var primaryAddr: InetAddress? = null
    @Volatile private var lanAddr: InetAddress? = null
    @Volatile private var usbAddr: InetAddress? = null
    @Volatile private var activePeerAddr: InetAddress? = null
    @Volatile private var activeTier: UdpPathTier = UdpPathTier.WAN
    @Volatile private var lastTierRxMs: Long = 0L
    private val pmtud = PathMtuDiscovery(UdpPathTier.WAN)
    private var rxThread: Thread? = null
    private var probeThread: Thread? = null
    private var lastNackMs: Long = 0L

    private val reassembler = UdpVideoReassembler(
        onFrameComplete = { msg -> onVideoFrame(msg) },
        onPacketLoss = { droppedSeq ->
            droppedFramesCounter.incrementAndGet()
            onUnrecoverableVideoLoss(droppedSeq)
            val now = System.currentTimeMillis()
            if (now - lastNackMs >= 100L) {
                lastNackMs = now
                sendAckOrNack(ackedSeq = droppedSeq, decodeUs = 0, requestIdr = true)
            }
        },
        onFecRecovered = {
            fecRecoveredCounter.incrementAndGet()
        },
        onRequestFragRetx = { fseq, fcnt, missing, count ->
            if (sendVideoFragNack(fseq, fcnt, missing, count)) {
                retxRequestedCounter.addAndGet(count.toLong())
            }
        },
    )

    val isReady: Boolean get() = readyFlag.get()
    val isDirectLan: Boolean get() = directLanFlag.get()

    fun setNetProfile(enableArq: Boolean, graceMs: Long) {
        reassembler.setNetProfile(enableArq, graceMs)
    }

    fun telemetry(): UdpMediaTelemetry = UdpMediaTelemetry(
        fecRecoveredCount = fecRecoveredCounter.get(),
        retxRequestedCount = retxRequestedCounter.get(),
        droppedFramesCount = droppedFramesCounter.get(),
        udpRttMs = smoothUdpRttMs,
        udpJitterMs = smoothUdpJitterMs,
        mtuChunk = pmtud.bestChunk,
        transportTier = activeTier,
    )

    fun start() {
        if (!running.compareAndSet(false, true)) return
        rxThread = Thread({
            runCatching {
                android.os.Process.setThreadPriority(android.os.Process.THREAD_PRIORITY_URGENT_DISPLAY)
            }
            try {
                val pAddr = InetAddress.getByName(host)
                val lAddr = if (lanHost.isNotBlank() && lanHost != host && lanHost != "127.0.0.1") {
                    try { InetAddress.getByName(lanHost) } catch (_: Throwable) { null }
                } else {
                    null
                }
                val uAddr = if (usbHost.isNotBlank() && usbHost != "127.0.0.1") {
                    try { InetAddress.getByName(usbHost) } catch (_: Throwable) { null }
                } else {
                    null
                }
                val ds = preBoundSocket?.takeIf { !it.isClosed } ?: DatagramSocket()
                ds.soTimeout = 15 // 15ms timeout drives out-of-order grace expiration cleanly!
                try {
                    ds.trafficClass = 0xA0 // DSCP CS5 -> Wi-Fi WMM AC_VI Video priority!
                    ds.receiveBufferSize = 4 * 1024 * 1024
                    ds.sendBufferSize = 512 * 1024
                } catch (_: Throwable) {
                }
                primaryAddr = pAddr
                lanAddr = lAddr
                usbAddr = uAddr
                activePeerAddr = uAddr ?: lAddr ?: pAddr
                socket = ds

                startProbeLoop()
                // 3-Tier Fast Start: probe USB-UDP & LAN-UDP first for 180ms before falling back to WAN/TS!
                sendProbes(allowPrimaryFallback = (uAddr == null && lAddr == null))

                val rxWireBuf = ByteArray(1600)
                val rxPlainBuf = ByteArray(RosieUdpCrypto.MAX_PAYLOAD + 32)
                val pkt = DatagramPacket(rxWireBuf, rxWireBuf.size)
                while (running.get()) {
                    try {
                        ds.receive(pkt)
                    } catch (_: java.net.SocketTimeoutException) {
                        reassembler.expireStaleSlots()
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

                    val nowMs = System.currentTimeMillis()
                    val fromUsb = uAddr != null && pkt.address == uAddr
                    val fromLan = lAddr != null && pkt.address == lAddr
                    val candTier = when {
                        fromUsb -> UdpPathTier.USB
                        fromLan -> UdpPathTier.LAN
                        else -> UdpPathTier.WAN
                    }
                    if (!readyFlag.get() ||
                        UsbNetClassifier.shouldSwitchPath(activeTier, candTier, nowMs, lastTierRxMs)
                    ) {
                        val prevTier = activeTier
                        activeTier = candTier
                        lastTierRxMs = nowMs
                        activePeerAddr = when (candTier) {
                            UdpPathTier.USB -> uAddr ?: activePeerAddr
                            UdpPathTier.LAN -> lAddr ?: activePeerAddr
                            UdpPathTier.WAN -> pAddr
                        }
                        if (prevTier != candTier) {
                            synchronized(sendLock) { pmtud.onPathChange(candTier) }
                            val isLocal = candTier.wireRank >= UdpPathTier.LAN.wireRank
                            if (directLanFlag.getAndSet(isLocal) != isLocal) {
                                onDirectLanChanged(isLocal)
                            }
                            onTransportTierChanged(candTier)
                        }
                    } else if (candTier == activeTier) {
                        lastTierRxMs = nowMs
                    }

                    if (readyFlag.compareAndSet(false, true)) {
                        onUdpStateChanged(true)
                        onTransportTierChanged(activeTier)
                    }

                    when (opened.pktType) {
                        RosieUdpCrypto.PKT_PROBE -> {
                            if (opened.payloadLen >= 8) {
                                val sentNs = ByteBuffer.wrap(opened.payload, 0, 8)
                                    .order(ByteOrder.LITTLE_ENDIAN).long
                                val flag = if (opened.payloadLen >= 9) (opened.payload[8].toInt() and 0xFF) else 0
                                if (sentNs == 0L && flag == 2) {
                                    // Server-initiated symmetric LAN hole-punch! Reply immediately over LAN!
                                    sendProbes(allowPrimaryFallback = false)
                                } else if (sentNs > 0L) {
                                    val rttMs = ((System.nanoTime() - sentNs).coerceAtLeast(100_000L)) / 1_000_000f
                                    if (rttMs in 0.1f..2000f) {
                                        val prev = smoothUdpRttMs
                                        smoothUdpRttMs = if (prev <= 0.01f) rttMs else (prev * 0.7f + rttMs * 0.3f)
                                        val diff = abs(rttMs - smoothUdpRttMs)
                                        val pj = smoothUdpJitterMs
                                        smoothUdpJitterMs = if (pj <= 0.01f) diff else (pj * 0.75f + diff * 0.25f)
                                    }
                                }
                            }
                        }
                        RosieUdpCrypto.PKT_MTU_PROBE -> {
                            if (opened.payloadLen >= 8) {
                                val mbb = ByteBuffer.wrap(opened.payload, 0, 8).order(ByteOrder.LITTLE_ENDIAN)
                                val tok = mbb.int
                                val chunk = mbb.short.toInt() and 0xFFFF
                                val improved = synchronized(sendLock) {
                                    pmtud.onAck(tok, chunk, System.currentTimeMillis())
                                }
                                if (improved) {
                                    // Immediately trigger next PMTUD rung or report final confirmed MTU to server
                                    sendNextMtuProbeIfDue()
                                }
                            }
                        }
                        RosieUdpCrypto.PKT_VIDEO_FRAG -> {
                            reassembler.feedFragment(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_VIDEO_FEC -> {
                            reassembler.feedFecParity(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_VIDEO_FEC_BLK -> {
                            reassembler.feedBlockFecParity(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_VIDEO_RS -> {
                            reassembler.feedRsParity(opened.payload, opened.payloadLen)
                        }
                        RosieUdpCrypto.PKT_RUMBLE -> {
                            if (opened.payloadLen >= 8) {
                                val rbb = ByteBuffer.wrap(opened.payload, 0, 8).order(ByteOrder.LITTLE_ENDIAN)
                                val padId = rbb.get().toInt() and 0xFF
                                rbb.get() // flags
                                val lowF = rbb.short.toInt() and 0xFFFF
                                val highF = rbb.short.toInt() and 0xFFFF
                                val durMs = (rbb.short.toInt() and 0xFFFF).coerceIn(0, 5000)
                                onGamepadRumble(padId, lowF, highF, durMs)
                            }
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
                    Thread.sleep(if (!readyFlag.get() && probes < 8) 180L else 1200L)
                } catch (_: InterruptedException) {
                    return@Thread
                }
                if (!running.get()) break
                probes++
                sendProbes(allowPrimaryFallback = (probes >= 2 || readyFlag.get()))
                if (readyFlag.get()) {
                    sendNextMtuProbeIfDue()
                }
            }
        }, "rosie-udp-probe").apply { isDaemon = true; start() }
    }

    private fun sendNextMtuProbeIfDue() {
        val addr = activePeerAddr ?: return
        synchronized(sendLock) {
            val req = pmtud.nextProbe(System.currentTimeMillis()) ?: return
            val padLen = (req.chunkBytes + 40).coerceIn(8, RosieUdpCrypto.MAX_PAYLOAD)
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 8).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(req.token)
            bb.putShort(req.chunkBytes.toShort())
            bb.putShort(req.confirmedBest.toShort())
            java.util.Arrays.fill(txPlainBuf, 8, padLen, 0.toByte())
            sendSealedToLocked(addr, RosieUdpCrypto.PKT_MTU_PROBE, padLen)
        }
    }

    private fun sendSealedToLocked(addr: InetAddress, pktType: Int, payloadLen: Int): Boolean {
        val ds = socket ?: return false
        val seq = txSeq.incrementAndGet()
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
        return try {
            ds.send(DatagramPacket(txWireBuf, wireLen, addr, udpPort))
            true
        } catch (_: Throwable) {
            false
        }
    }

    private fun sendProbes(allowPrimaryFallback: Boolean = true) {
        val nowNs = System.nanoTime()
        val uAddr = usbAddr
        val lAddr = lanAddr
        val pAddr = primaryAddr
        synchronized(sendLock) {
            if (activeTier == UdpPathTier.USB && readyFlag.get() && uAddr != null) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(3.toByte())
                sendSealedToLocked(uAddr, RosieUdpCrypto.PKT_PROBE, 9)
                return
            }
            if (uAddr != null) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(3.toByte())
                sendSealedToLocked(uAddr, RosieUdpCrypto.PKT_PROBE, 9)
            }
            if (activeTier == UdpPathTier.LAN && readyFlag.get() && lAddr != null) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(1.toByte())
                sendSealedToLocked(lAddr, RosieUdpCrypto.PKT_PROBE, 9)
                return
            }
            if (lAddr != null) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(1.toByte())
                sendSealedToLocked(lAddr, RosieUdpCrypto.PKT_PROBE, 9)
            }
            if (allowPrimaryFallback && pAddr != null) {
                ByteBuffer.wrap(txPlainBuf, 0, 9).order(ByteOrder.LITTLE_ENDIAN)
                    .putLong(nowNs).put(0.toByte())
                sendSealedToLocked(pAddr, RosieUdpCrypto.PKT_PROBE, 9)
            }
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
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_MOVE, 6)
        }
    }

    /**
     * 2x micro-redundant reliable-UDP input fast lane for clicks, pointer down/up, scroll wheel,
     * and keyboard combos/short text (< 1 ms on LAN, immune to single Wi-Fi packet loss!).
     */
    fun sendReliableInput(
        kind: Int,
        button: Int = 0,
        xNorm: Int = 0,
        yNorm: Int = 0,
        dx: Int = 0,
        dy: Int = 0,
        text: String = "",
    ): Boolean {
        if (!readyFlag.get()) return false
        val addr = activePeerAddr ?: return false
        val tb = if (text.isNotEmpty()) text.toByteArray(StandardCharsets.UTF_8) else ByteArray(0)
        if (tb.size > 200) return false // long pastes go over TCP cleanly
        val iseq = relInputSeq.incrementAndGet()
        synchronized(sendLock) {
            val totalLen = 15 + tb.size
            val bb = ByteBuffer.wrap(txPlainBuf, 0, totalLen).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(iseq)
            bb.put(kind.toByte())
            bb.put(button.toByte())
            bb.putShort(xNorm.coerceIn(0, 10000).toShort())
            bb.putShort(yNorm.coerceIn(0, 10000).toShort())
            bb.putShort(dx.coerceIn(-32768, 32767).toShort())
            bb.putShort(dy.coerceIn(-32768, 32767).toShort())
            bb.put(tb.size.toByte())
            if (tb.isNotEmpty()) bb.put(tb)
            // Send 2 redundant copies with distinct AEAD nonces; server deduplicates `iseq` in O(1)!
            val ok1 = sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_REL, totalLen)
            val ok2 = sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_REL, totalLen)
            return ok1 || ok2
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
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_IDR_NACK, 9)
        }
    }

    /**
     * Sub-frame per-packet ARQ NACK (`PKT_VIDEO_NACK`): requests ONLY the missing 1360 B fragments
     * of an in-flight frame so a ~2 ms LAN retransmission completes it with ZERO Drop and ZERO IDR!
     */
    fun sendVideoFragNack(frameSeq: Int, fragCount: Int, missing: IntArray, count: Int): Boolean {
        if (!readyFlag.get() || count <= 0 || fragCount <= 0) return false
        val addr = activePeerAddr ?: return false
        val lim = count.coerceAtMost(RosieUdpCrypto.NACK_MAX_INDICES).coerceAtMost(missing.size)
        if (lim <= 0) return false
        val totalLen = 8 + lim * 2
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, totalLen).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(frameSeq)
            bb.putShort(fragCount.toShort())
            bb.putShort(lim.toShort())
            for (i in 0 until lim) {
                bb.putShort(missing[i].toShort())
            }
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_VIDEO_NACK, totalLen)
        }
    }

    /** 2x redundant USB HID KEY_DOWN / KEY_UP fast lane (for held WASD / Shift / Space gaming). */
    fun sendGameKey(hidUsage: Int, pressed: Boolean): Boolean {
        if (!readyFlag.get() || hidUsage !in 1..255) return false
        val addr = activePeerAddr ?: return false
        val seq = gameKeySeq.incrementAndGet()
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 8).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq)
            bb.putShort(hidUsage.toShort())
            bb.put((if (pressed) 1 else 0).toByte())
            bb.put(0.toByte())
            val ok1 = sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_KEY, 8)
            val ok2 = sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_KEY, 8)
            return ok1 || ok2
        }
    }

    /** Raw unbuffered relative FPS mouse delta + wheel + button mask (11 B). */
    fun sendGameRelMouse(dx: Int, dy: Int, wheelX: Int, wheelY: Int, buttonsMask: Int): Boolean {
        if (!readyFlag.get()) return false
        val addr = activePeerAddr ?: return false
        val seq = gameRelSeq.incrementAndGet()
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 11).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq)
            bb.putShort(dx.coerceIn(-4096, 4096).toShort())
            bb.putShort(dy.coerceIn(-4096, 4096).toShort())
            bb.put(wheelX.coerceIn(-127, 127).toByte())
            bb.put(wheelY.coerceIn(-127, 127).toByte())
            bb.put((buttonsMask and 0x1F).toByte())
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_INPUT_REL_MSE, 11)
        }
    }

    /** Full-rate multi-controller Xbox 360 / DualShock 4 gamepad state packet (20 B). */
    fun sendGamepadReport(
        padId: Int,
        padKind: Int,
        buttons: Int,
        lx: Int,
        ly: Int,
        rx: Int,
        ry: Int,
        lt: Int,
        rt: Int,
    ): Boolean {
        if (!readyFlag.get() || padId !in 0 until 4) return false
        val addr = activePeerAddr ?: return false
        val seq = gamepadSeq.incrementAndGet()
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, 20).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq)
            bb.put(padId.toByte())
            bb.put(padKind.coerceIn(0, 1).toByte())
            bb.putShort((buttons and 0xFFFF).toShort())
            bb.putShort(lx.coerceIn(-32768, 32767).toShort())
            bb.putShort(ly.coerceIn(-32768, 32767).toShort())
            bb.putShort(rx.coerceIn(-32768, 32767).toShort())
            bb.putShort(ry.coerceIn(-32768, 32767).toShort())
            bb.put(lt.coerceIn(0, 255).toByte())
            bb.put(rt.coerceIn(0, 255).toByte())
            bb.putShort(0)
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_GAMEPAD, 20)
        }
    }

    /** Bidirectional Audio: stream 10 ms companion microphone frame to host virtual PC mic! */
    fun sendMicAudioPacket(
        seq: Int,
        codec: Int,
        muted: Boolean,
        sampleRate: Int,
        payload: ByteArray,
        payloadLen: Int = payload.size,
    ): Boolean {
        if (!readyFlag.get() || seq <= 0 || payloadLen < 0 || payloadLen > 1024) return false
        val addr = activePeerAddr ?: return false
        val total = 8 + payloadLen
        synchronized(sendLock) {
            val bb = ByteBuffer.wrap(txPlainBuf, 0, total).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq)
            bb.put(codec.toByte())
            bb.put((if (muted) 1 else 0).toByte())
            bb.putShort(sampleRate.coerceIn(8000, 48000).toShort())
            if (payloadLen > 0) bb.put(payload, 0, payloadLen)
            return sendSealedToLocked(addr, RosieUdpCrypto.PKT_MIC_AUDIO, total)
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
