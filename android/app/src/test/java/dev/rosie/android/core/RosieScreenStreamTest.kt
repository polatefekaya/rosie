package dev.rosie.android.core

import dev.rosie.android.data.VideoContinuityGate
import dev.rosie.android.net.RosieUdpCrypto
import dev.rosie.android.net.UdpVideoReassembler
import dev.rosie.android.net.VwpProtocol
import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.ByteArrayOutputStream
import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs

/**
 * Paranoid JVM unit & fuzz test suite for VWP1.3 Live Screen Sharing + Direct Remote Input
 * wire protocol compatibility and pure-Kotlin `RemoteInputMath` geometry.
 */
class RosieScreenStreamTest {

    private fun buildHelloFrame(extCaps: Int): ByteArray {
        val out = ByteArrayOutputStream()
        // 8-byte VWP header: ver=1, type=MSG_HELLO, flags=0, seq=1
        val hdr = ByteBuffer.allocate(8).order(ByteOrder.LITTLE_ENDIAN)
        hdr.put(VwpProtocol.VERSION.toByte())
        hdr.put(VwpProtocol.MSG_HELLO.toByte())
        hdr.putShort(0)
        hdr.putInt(1)
        out.write(hdr.array())
        // status=0, caps=CHAT|TTS, cleanup=0, ext_caps
        out.write(VwpProtocol.AUTH_OK)
        out.write(VwpProtocol.CAP_CHAT or VwpProtocol.CAP_TTS)
        out.write(0)
        out.write(extCaps)
        // model (u16 len + bytes) = "q35"
        out.write(3); out.write(0); out.write("q35".toByteArray())
        // primary, secondary, active (u8 len + bytes)
        out.write(2); out.write("en".toByteArray())
        out.write(2); out.write("tr".toByteArray())
        out.write(2); out.write("en".toByteArray())
        return out.toByteArray()
    }

    @Test
    fun `VWP1_3 hello extCaps preserves VWP1_2 compatibility`() {
        val v13 = buildHelloFrame(VwpProtocol.EXT_CAP_SCREEN or VwpProtocol.EXT_CAP_REMOTE_INPUT)
        val msg = VwpProtocol.decodeHello(v13)
        assertNotNull(msg)
        assertEquals(VwpProtocol.AUTH_OK, msg!!.status)
        assertTrue(msg.hasCap(VwpProtocol.CAP_CHAT))
        assertTrue(msg.hasCap(VwpProtocol.CAP_TTS))
        assertTrue(msg.hasExtCap(VwpProtocol.EXT_CAP_SCREEN))
        assertTrue(msg.hasExtCap(VwpProtocol.EXT_CAP_REMOTE_INPUT))
        assertEquals("en", msg.activeLang)
        assertEquals("q35", msg.model)

        // Legacy VWP1.2 server sends 0 in byte 3
        val v12 = buildHelloFrame(0)
        val legacy = VwpProtocol.decodeHello(v12)
        assertNotNull(legacy)
        assertFalse(legacy!!.hasExtCap(VwpProtocol.EXT_CAP_SCREEN))
        assertFalse(legacy.hasExtCap(VwpProtocol.EXT_CAP_REMOTE_INPUT))
    }

    @Test
    fun `VWP1_3 SCREEN_CTRL round-trip and exact binary layout`() {
        val orig = VwpProtocol.ScreenCtrlMsg(
            op = VwpProtocol.SCTRL_START,
            targetFps = 24,
            quality = 72,
            flags = 1,
            maxDim = 1280,
            winId = 0x1122334455667788L,
        )
        val wire = VwpProtocol.encodeScreenCtrl(42, orig)
        val hdr = VwpProtocol.decodeHeader(wire)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.MSG_SCREEN_CTRL, hdr!!.type)
        assertEquals(42, hdr.seq)
        assertEquals(8 + 14, wire.size)

        val dec = VwpProtocol.decodeScreenCtrl(wire)
        assertNotNull(dec)
        assertEquals(orig, dec)
    }

    @Test
    fun `VWP1_3 SCREEN_FRAME keyframe and delta round-trip`() {
        val jpegBytes = ByteArray(256) { i -> ((i * 37) and 0xFF).toByte() }
        val orig = VwpProtocol.ScreenFrameMsg(
            frameSeq = 999,
            flags = VwpProtocol.SFRAME_FLAG_DELTA or VwpProtocol.SFRAME_FLAG_HAS_CURSOR,
            codec = VwpProtocol.SCODEC_JPEG,
            srcW = 1920,
            srcH = 1080,
            streamW = 1280,
            streamH = 720,
            rectX = 320,
            rectY = 160,
            rectW = 128,
            rectH = 96,
            cursorX = 5123,
            cursorY = 7412,
            captureTsUs = 1234567890123L,
            encodeUs = 4850,
            data = jpegBytes,
        )
        val wire = VwpProtocol.encodeScreenFrame(77, orig)
        val hdr = VwpProtocol.decodeHeader(wire)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.MSG_SCREEN_FRAME, hdr!!.type)
        assertEquals(8 + 42 + jpegBytes.size, wire.size)

        val dec = VwpProtocol.decodeScreenFrame(wire)
        assertNotNull(dec)
        assertEquals(orig.frameSeq, dec!!.frameSeq)
        assertEquals(orig.codec, dec.codec)
        assertFalse(dec.isKeyframe)
        assertTrue(dec.isDelta)
        assertTrue(dec.hasCursor)
        assertEquals(1280, dec.streamW)
        assertEquals(720, dec.streamH)
        assertEquals(1920, dec.srcW)
        assertEquals(1080, dec.srcH)
        assertEquals(320, dec.rectX)
        assertEquals(160, dec.rectY)
        assertEquals(128, dec.rectW)
        assertEquals(96, dec.rectH)
        assertEquals(5123, dec.cursorX)
        assertEquals(7412, dec.cursorY)
        assertEquals(1234567890123L, dec.captureTsUs)
        assertEquals(4850, dec.encodeUs)
        assertArrayEquals(jpegBytes, dec.data)
    }

    @Test
    fun `VWP1_3 SCREEN_ACK round-trip`() {
        val orig = VwpProtocol.ScreenAckMsg(
            ackedSeq = 123456,
            decodeUs = 3210,
            suggestedFps = 30,
            flags = 1,
        )
        val wire = VwpProtocol.encodeScreenAck(12, orig)
        val hdr = VwpProtocol.decodeHeader(wire)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.MSG_SCREEN_ACK, hdr!!.type)
        assertEquals(8 + 10, wire.size)
        val dec = VwpProtocol.decodeScreenAck(wire)
        assertEquals(orig, dec)
    }

    @Test
    fun `VWP1_3 REMOTE_INPUT round-trip with UTF8 text and drag coords`() {
        val orig = VwpProtocol.RemoteInputMsg(
            reqId = 808,
            kind = VwpProtocol.RINPUT_TYPE_UTF8,
            button = 1,
            xNorm = 2500,
            yNorm = 7500,
            x2Norm = 8100,
            y2Norm = 1200,
            dx = -3,
            dy = 5,
            winId = 0x00AABBCCDDEEFF01L,
            text = "Merhaba Rosie 🚀",
        )
        val wire = VwpProtocol.encodeRemoteInput(9, orig)
        val hdr = VwpProtocol.decodeHeader(wire)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.MSG_REMOTE_INPUT, hdr!!.type)
        val dec = VwpProtocol.decodeRemoteInput(wire)
        assertNotNull(dec)
        assertEquals(orig, dec)
    }

    @Test
    fun `VWP1_3 SCREEN_WINDOWS round-trip`() {
        val items = listOf(
            VwpProtocol.ScreenWindowItem(
                winId = 0x101L,
                focused = true,
                x = 0,
                y = 0,
                w = 1920,
                h = 1080,
                appId = "firefox",
                title = "Firefox — Rosie Docs",
            ),
            VwpProtocol.ScreenWindowItem(
                winId = 0x202L,
                focused = false,
                x = -100,
                y = 50,
                w = 960,
                h = 720,
                appId = "Alacritty",
                title = "Alacritty",
            ),
        )
        val wire = VwpProtocol.encodeScreenWindows(3, items)
        val hdr = VwpProtocol.decodeHeader(wire)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.MSG_SCREEN_WINDOWS, hdr!!.type)
        val dec = VwpProtocol.decodeScreenWindows(wire)
        assertNotNull(dec)
        assertEquals(2, dec!!.size)
        assertEquals(items[0], dec[0])
        assertEquals(items[1], dec[1])
    }

    @Test
    fun `VWP1_3 malformed and truncated payloads fail closed without throwing`() {
        for (len in 0..49) {
            val z = ByteArray(len)
            if (len > 0) z[0] = VwpProtocol.VERSION.toByte()
            assertNull("ScreenFrame len=$len must reject", VwpProtocol.decodeScreenFrame(z))
            if (len < 22) assertNull("ScreenCtrl len=$len must reject", VwpProtocol.decodeScreenCtrl(z))
            if (len < 18) assertNull("ScreenAck len=$len must reject", VwpProtocol.decodeScreenAck(z))
            if (len < 36) assertNull("RemoteInput len=$len must reject", VwpProtocol.decodeRemoteInput(z))
        }
        // Oversized data_len claim inside ScreenFrame payload
        val badFrame = ByteArray(54)
        badFrame[0] = VwpProtocol.VERSION.toByte()
        badFrame[1] = VwpProtocol.MSG_SCREEN_FRAME.toByte()
        // data_len starts at offset 8 + 38 = 46
        badFrame[46] = 0x00
        badFrame[47] = 0x00
        badFrame[48] = 0x10
        badFrame[49] = 0x00 // claims 1MB when only 4 bytes follow
        assertNull(VwpProtocol.decodeScreenFrame(badFrame))

        // Invalid window count > SCREEN_MAX_WINDOWS
        val badWin = ByteArray(16)
        badWin[0] = VwpProtocol.VERSION.toByte()
        badWin[1] = VwpProtocol.MSG_SCREEN_WINDOWS.toByte()
        badWin[8] = 64
        assertNull(VwpProtocol.decodeScreenWindows(badWin))
    }

    @Test
    fun `RemoteInputMath inverse-maps letterboxed viewport accurately`() {
        // 16:9 stream (1280x720) inside 1000x1000 square view -> letterboxed vertically:
        // scale = 1000/1280 = 0.78125, height = 562.5, top = 218.75, bottom = 781.25
        val rect = RemoteInputMath.fittedRect(1000f, 1000f, 1280, 720)
        assertNotNull(rect)
        assertEquals(0f, rect!!.left, 0.01f)
        assertEquals(1000f, rect.width, 0.01f)
        assertEquals(562.5f, rect.height, 0.01f)
        assertEquals(218.75f, rect.top, 0.01f)

        // Touch in top black bar returns null when clampToEdges=false
        assertNull(RemoteInputMath.viewToNorm(500f, 50f, 1000f, 1000f, 1280, 720, clampToEdges = false))
        // Touch in center maps to (5000, 5000)
        val center = RemoteInputMath.viewToNorm(500f, 500f, 1000f, 1000f, 1280, 720)
        assertEquals(NormPoint(5000, 5000), center)

        // Round-trip norm -> view -> norm across corners and interior under zoom + pan
        val zoom = 2.25f
        val (panX, panY) = RemoteInputMath.clampPan(180f, -120f, 1000f, 1000f, 1280, 720, zoom)
        for (xn in listOf(0, 1234, 5000, 8765, 10000)) {
            for (yn in listOf(0, 2222, 5000, 9100, 10000)) {
                val vp = RemoteInputMath.normToView(xn, yn, 1000f, 1000f, 1280, 720, zoom, panX, panY)
                assertNotNull(vp)
                val back = RemoteInputMath.viewToNorm(
                    vp!!.first, vp.second, 1000f, 1000f, 1280, 720, zoom, panX, panY, clampToEdges = true,
                )
                assertNotNull(back)
                assertTrue("x drift: $xn vs ${back!!.x}", abs(xn - back.x) <= 2)
                assertTrue("y drift: $yn vs ${back.y}", abs(yn - back.y) <= 2)
            }
        }
    }

    @Test
    fun `RemoteInputMath clampPan stays zero when unzoomed and bounds when zoomed`() {
        val (px0, py0) = RemoteInputMath.clampPan(500f, -500f, 1000f, 1000f, 1280, 720, 1.0f)
        assertEquals(0f, px0, 0.001f)
        assertEquals(0f, py0, 0.001f)

        val (px2, py2) = RemoteInputMath.clampPan(9999f, -9999f, 1000f, 1000f, 1280, 720, 2.0f)
        // Width at 2x = 2000 -> maxX = 500; height at 2x = 1125 -> maxY = 62.5
        assertEquals(500f, px2, 0.01f)
        assertEquals(-62.5f, py2, 0.01f)
    }

    @Test
    fun `RemoteInputMath trackpadStep accelerates smoothly and clamps cleanly`() {
        val slow = RemoteInputMath.trackpadStep(5000, 5000, 5f, 0f, 1000f, 600f)
        val fast = RemoteInputMath.trackpadStep(5000, 5000, 50f, 0f, 1000f, 600f)
        assertTrue(slow.x > 5000)
        // Fast move must travel more than 10x a slow move due to velocity acceleration
        assertTrue((fast.x - 5000) > (slow.x - 5000) * 10)

        val clamped = RemoteInputMath.trackpadStep(9900, 100, 500f, -500f, 1000f, 600f)
        assertEquals(10000, clamped.x)
        assertEquals(0, clamped.y)
    }

    @Test
    fun `RemoteInputMath appendStepLog deduplicates and bounds ring`() {
        var log = emptyList<AgentStepEntry>()
        log = RemoteInputMath.appendStepLog(log, 1, 1, 10, "gui", "Clicking Firefox", 1000L, maxEntries = 3)
        // Exact duplicate ignored
        log = RemoteInputMath.appendStepLog(log, 1, 1, 10, "gui", "Clicking Firefox", 1200L, maxEntries = 3)
        assertEquals(1, log.size)

        log = RemoteInputMath.appendStepLog(log, 1, 2, 10, "gui", "Typing URL", 2000L, maxEntries = 3)
        log = RemoteInputMath.appendStepLog(log, 1, 3, 10, "gui", "Pressing Enter", 3000L, maxEntries = 3)
        log = RemoteInputMath.appendStepLog(log, 6, 3, 10, "gui", "Done!", 4000L, maxEntries = 3)
        assertEquals(3, log.size)
        assertEquals("Typing URL", log.first().summary)
        assertEquals("Done!", log.last().summary)
        assertEquals(4, log.last().seq)
    }

    @Test
    fun `VWP1_4 MEDIA_SETUP, SCREEN_AUDIO, CLIPBOARD, and POINTER_DOWN_UP round-trip`() {
        val key = ByteArray(32) { i -> (0xA0 + i).toByte() }
        val setupOrig = VwpProtocol.MediaSetupMsg(
            codecMask = VwpProtocol.SCODEC_BIT_JPEG or VwpProtocol.SCODEC_BIT_H264 or VwpProtocol.SCODEC_BIT_HEVC or VwpProtocol.SCODEC_BIT_AV1,
            codecPref = VwpProtocol.SCODEC_AV1,
            flags = VwpProtocol.MSETUP_FLAG_WANT_UDP or VwpProtocol.MSETUP_FLAG_WANT_AUDIO or VwpProtocol.MSETUP_FLAG_IS_REPLY,
            audioCodec = 2,
            udpPort = 7878,
            udpSessionId = 0x12345678,
            udpKey = key,
        )
        val setupWire = VwpProtocol.encodeMediaSetup(11, setupOrig)
        assertEquals(8 + 42, setupWire.size)
        assertEquals(VwpProtocol.MSG_MEDIA_SETUP, VwpProtocol.decodeHeader(setupWire)!!.type)
        val setupDec = VwpProtocol.decodeMediaSetup(setupWire)
        assertNotNull(setupDec)
        assertEquals(setupOrig.codecMask, setupDec!!.codecMask)
        assertEquals(VwpProtocol.SCODEC_AV1, setupDec.codecPref)
        assertTrue(setupDec.wantUdp)
        assertTrue(setupDec.wantAudio)
        assertTrue(setupDec.isReply)
        assertEquals(7878, setupDec.udpPort)
        assertEquals(0x12345678, setupDec.udpSessionId)
        assertArrayEquals(key, setupDec.udpKey)

        val pcm = ByteArray(640) { i -> (i and 0xFF).toByte() }
        val audioOrig = VwpProtocol.ScreenAudioMsg(
            audioSeq = 404,
            sampleRate = 16000,
            channels = 1,
            codec = 2,
            data = pcm,
        )
        val audioWire = VwpProtocol.encodeScreenAudio(12, audioOrig)
        assertEquals(8 + 12 + 640, audioWire.size)
        val audioDec = VwpProtocol.decodeScreenAudio(audioWire)
        assertNotNull(audioDec)
        assertEquals(404, audioDec!!.audioSeq)
        assertEquals(16000, audioDec.sampleRate)
        assertEquals(1, audioDec.channels)
        assertEquals(2, audioDec.codec)
        assertArrayEquals(pcm, audioDec.data)

        val clipOrig = VwpProtocol.ClipboardMsg(VwpProtocol.CLIP_HOST_TEXT, "Merhaba Rosie 📋 AV1!")
        val clipWire = VwpProtocol.encodeClipboard(13, clipOrig)
        val clipDec = VwpProtocol.decodeClipboard(clipWire)
        assertNotNull(clipDec)
        assertEquals(clipOrig, clipDec)

        val pd = VwpProtocol.RemoteInputMsg(reqId = 55, kind = VwpProtocol.RINPUT_POINTER_DOWN, button = 1, xNorm = 4321, yNorm = 8765)
        val pu = VwpProtocol.RemoteInputMsg(reqId = 56, kind = VwpProtocol.RINPUT_POINTER_UP, button = 1, xNorm = 4999, yNorm = 8888)
        assertEquals(pd, VwpProtocol.decodeRemoteInput(VwpProtocol.encodeRemoteInput(14, pd)))
        assertEquals(pu, VwpProtocol.decodeRemoteInput(VwpProtocol.encodeRemoteInput(15, pu)))

        // Truncated VWP1.4 frames fail closed
        for (len in 0..49) {
            val z = ByteArray(len)
            if (len > 0) z[0] = VwpProtocol.VERSION.toByte()
            assertNull(VwpProtocol.decodeMediaSetup(z))
            if (len < 20) assertNull(VwpProtocol.decodeScreenAudio(z))
            if (len < 13) assertNull(VwpProtocol.decodeClipboard(z))
        }
    }

    @Test
    fun `RosieUdpCrypto AES-256-GCM seals, authenticates, rejects tamper, direction mismatch, and replays`() {
        val key = ByteArray(32) { i -> ((i * 19 + 7) and 0xFF).toByte() }
        val pt = "AV1-low-latency-frame-payload".toByteArray()
        val sealed = RosieUdpCrypto.seal(
            key = key,
            dir = RosieUdpCrypto.DIR_S2C,
            pktType = RosieUdpCrypto.PKT_VIDEO_FRAG,
            sessionId = 42,
            nonceSeq = 100L,
            plaintext = pt,
        )
        assertNotNull(sealed)
        assertEquals(RosieUdpCrypto.HDR_BYTES + pt.size + RosieUdpCrypto.TAG_BYTES, sealed!!.size)

        val replay = RosieUdpCrypto.ReplayWindow()
        val opened = RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, replay, sealed)
        assertNotNull(opened)
        assertEquals(RosieUdpCrypto.PKT_VIDEO_FRAG, opened!!.pktType)
        assertEquals(42, opened.sessionId)
        assertEquals(100L, opened.nonceSeq)
        assertArrayEquals(pt, opened.payload)

        // Exact replay must be rejected
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, replay, sealed))

        // Wrong direction (C2S instead of S2C) must fail GCM authentication
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_C2S, 42, null, sealed))

        // Wrong session ID must fail
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 99, null, sealed))

        // Single-bit tamper in AAD header or ciphertext must fail GCM authentication
        val badHeader = sealed.copyOf()
        badHeader[3] = (badHeader[3].toInt() xor 0x01).toByte()
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, null, badHeader))

        val badCt = sealed.copyOf()
        badCt[20] = (badCt[20].toInt() xor 0x80).toByte()
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, null, badCt))

        // Out-of-order within 64-packet window succeeds once then rejects replay
        val pkt98 = RosieUdpCrypto.seal(key, RosieUdpCrypto.DIR_S2C, RosieUdpCrypto.PKT_AUDIO_PCM, 42, 98L, pt)!!
        assertNotNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, replay, pkt98))
        assertNull(RosieUdpCrypto.open(key, RosieUdpCrypto.DIR_S2C, 42, replay, pkt98))
    }

    @Test
    fun `ReplayWindow 512-packet bitmap tolerates deep IDR reordering across word boundaries`() {
        val replay = RosieUdpCrypto.ReplayWindow()
        assertFalse(replay.checkAndAccept(0L))
        assertTrue(replay.checkAndAccept(1000L))
        assertFalse(replay.checkAndAccept(1000L)) // exact duplicate

        // Out-of-order arrivals spanning multiple 64-bit bitmap words (ages 63, 64, 128, 255, 323, 511)
        val deepAges = longArrayOf(1L, 63L, 64L, 65L, 127L, 128L, 255L, 256L, 323L, 511L)
        for (age in deepAges) {
            val seq = 1000L - age
            assertTrue("age $age should be accepted once", replay.checkAndAccept(seq))
            assertFalse("age $age duplicate must be rejected", replay.checkAndAccept(seq))
        }
        // Age 512 is strictly outside the 512-packet window
        assertFalse(replay.checkAndAccept(1000L - 512L))

        // Shifting forward by 70 preserves older bits still within 512 (e.g. 1000 - 323 = 677 has age 393)
        assertTrue(replay.checkAndAccept(1070L))
        assertFalse("seq 677 was already accepted before shift", replay.checkAndAccept(677L))
        assertTrue("seq 678 was unseen and still inside 512 window", replay.checkAndAccept(678L))
        assertFalse("seq 558 now has age 512 and must be rejected", replay.checkAndAccept(558L))

        // Large jump >= 512 clears prior window cleanly
        assertTrue(replay.checkAndAccept(2000L))
        assertTrue(replay.checkAndAccept(1489L)) // age 511 accepted
        assertFalse(replay.checkAndAccept(1488L)) // age 512 rejected
    }

    @Test
    fun `UdpVideoReassembler reassembles out-of-order fragments and triggers loss callback on stale drop`() {
        val completed = mutableListOf<VwpProtocol.ScreenFrameMsg>()
        val losses = mutableListOf<Int>()
        var fakeNowMs = 1000L
        val reasm = UdpVideoReassembler(
            onFrameComplete = { completed.add(it) },
            onPacketLoss = { losses.add(it) },
            clockMs = { fakeNowMs },
            outOfOrderGraceMs = 14L,
        )

        fun makeFrag(seq: Int, idx: Int, cnt: Int, codec: Int, chunk: ByteArray, isKey: Boolean = true): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + chunk.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq)
            bb.putShort(idx.toShort())
            bb.putShort(cnt.toShort())
            bb.put((if (isKey) VwpProtocol.SFRAME_FLAG_KEYFRAME else VwpProtocol.SFRAME_FLAG_DELTA).toByte())
            bb.put(codec.toByte())
            bb.putShort(1920); bb.putShort(1080)
            bb.putShort(1280); bb.putShort(720)
            bb.putShort(0); bb.putShort(0); bb.putShort(1280); bb.putShort(720)
            bb.putShort(5000); bb.putShort(5000)
            bb.putInt(2500)
            bb.put(chunk)
            return bb.array()
        }

        // Frame 10 arrives out of order: frag 2, frag 0, frag 1
        val c0 = byteArrayOf(1, 2, 3)
        val c1 = byteArrayOf(4, 5, 6, 7)
        val c2 = byteArrayOf(8, 9)
        reasm.feedFragment(makeFrag(10, 2, 3, VwpProtocol.SCODEC_AV1, c2))
        reasm.feedFragment(makeFrag(10, 0, 3, VwpProtocol.SCODEC_AV1, c0))
        assertEquals(0, completed.size)
        reasm.feedFragment(makeFrag(10, 1, 3, VwpProtocol.SCODEC_AV1, c1))
        assertEquals(1, completed.size)
        assertEquals(10, completed[0].frameSeq)
        assertEquals(VwpProtocol.SCODEC_AV1, completed[0].codec)
        assertArrayEquals(byteArrayOf(1, 2, 3, 4, 5, 6, 7, 8, 9), completed[0].data)
        assertTrue(losses.isEmpty())

        // Frame 11 (delta) loses frag 1; frame 12 (delta) arrives complete:
        // Within 14 ms grace window, frame 11 is NOT prematurely murdered (allows late FEC/packets!).
        reasm.feedFragment(makeFrag(11, 0, 2, VwpProtocol.SCODEC_HEVC, c0, isKey = false))
        reasm.feedFragment(makeFrag(12, 0, 1, VwpProtocol.SCODEC_HEVC, c1, isKey = false))
        assertTrue("Grace window must hold frame 11 briefly", losses.isEmpty())

        // Once 14 ms grace expires, frame 11 fires loss callback and completed frame 12 flushes cleanly!
        fakeNowMs += 20L
        reasm.expireStaleSlots()
        assertEquals(listOf(11), losses)
        assertEquals(2, completed.size)
        assertEquals(12, completed[1].frameSeq)
        assertArrayEquals(c1, completed[1].data)
    }

    @Test
    fun `UdpVideoReassembler 1-packet XOR FEC recovers any single dropped fragment in 0 ms`() {
        // 4508-byte payload split into 4 fragments (3x 1360 + 428) + 1 XOR parity packet
        val orig = ByteArray(4508) { i -> ((i * 73 + 19) and 0xFF).toByte() }
        val maxChunk = RosieUdpCrypto.VIDEO_MAX_CHUNK
        val nfrags = (orig.size + maxChunk - 1) / maxChunk
        assertEquals(4, nfrags)
        val lastLen = orig.size - (nfrags - 1) * maxChunk
        val parity = ByteArray(maxChunk)
        val chunks = Array(nfrags) { idx ->
            val off = idx * maxChunk
            val len = minOf(maxChunk, orig.size - off)
            val c = orig.copyOfRange(off, off + len)
            for (b in 0 until len) parity[b] = (parity[b].toInt() xor c[b].toInt()).toByte()
            c
        }

        fun makeFrag(seq: Int, idx: Int, chunk: ByteArray): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + chunk.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(idx.toShort()); bb.putShort(nfrags.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_KEYFRAME.toByte()); bb.put(VwpProtocol.SCODEC_AV1.toByte())
            bb.putShort(1920); bb.putShort(1080); bb.putShort(1280); bb.putShort(720)
            bb.putShort(0); bb.putShort(0); bb.putShort(1280); bb.putShort(720)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(2000)
            bb.put(chunk)
            return bb.array()
        }

        fun makeFec(seq: Int): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FEC_HDR + parity.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(nfrags.toShort()); bb.putShort(nfrags.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_KEYFRAME.toByte()); bb.put(VwpProtocol.SCODEC_AV1.toByte())
            bb.putShort(1920); bb.putShort(1080); bb.putShort(1280); bb.putShort(720)
            bb.putShort(0); bb.putShort(0); bb.putShort(1280); bb.putShort(720)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(2000)
            bb.putShort(lastLen.toShort())
            bb.put(parity)
            return bb.array()
        }

        // Test dropping EVERY fragment position (0, 1, 2, uneven last=3) AND arriving FEC first!
        for (drop in 0 until nfrags) {
            val completed = mutableListOf<VwpProtocol.ScreenFrameMsg>()
            val losses = mutableListOf<Int>()
            val reasm = UdpVideoReassembler(
                onFrameComplete = { completed.add(it) },
                onPacketLoss = { losses.add(it) },
            )
            val seq = 100 + drop
            if (drop == 0) reasm.feedFecParity(makeFec(seq)) // FEC arrives BEFORE any data fragment!
            for (idx in 0 until nfrags) {
                if (idx != drop) reasm.feedFragment(makeFrag(seq, idx, chunks[idx]))
            }
            if (drop != 0) reasm.feedFecParity(makeFec(seq))
            assertEquals("drop=$drop must recover complete frame", 1, completed.size)
            assertTrue("drop=$drop must report zero packet loss", losses.isEmpty())
            assertArrayEquals("drop=$drop exact payload mismatch", orig, completed[0].data)
        }
    }

    @Test
    fun `VideoContinuityGate blocks P-frames after any gap until verified IDR arrives`() {
        val gate = VideoContinuityGate()
        // Before first IDR, P-frames are rejected
        assertFalse(gate.shouldDecode(frameSeq = 1, isKeyframe = false))
        assertTrue(gate.waitingForIdr)

        // IDR opens the chain
        assertTrue(gate.shouldDecode(frameSeq = 2, isKeyframe = true))
        assertFalse(gate.waitingForIdr)
        assertTrue(gate.shouldDecode(frameSeq = 3, isKeyframe = false))
        assertTrue(gate.shouldDecode(frameSeq = 4, isKeyframe = false))

        // Frame 5 dropped -> frame 6 P-frame MUST be rejected (prevents grey/green block corruption!)
        assertFalse(gate.shouldDecode(frameSeq = 6, isKeyframe = false))
        assertTrue(gate.waitingForIdr)
        // Frame 7 P-frame still rejected while waiting for IDR
        assertFalse(gate.shouldDecode(frameSeq = 7, isKeyframe = false))
        // Frame 8 real IDR immediately recovers cleanly!
        assertTrue(gate.shouldDecode(frameSeq = 8, isKeyframe = true))
        assertTrue(gate.shouldDecode(frameSeq = 9, isKeyframe = false))

        // Explicit packet-loss notification also locks gate until next IDR
        gate.markPacketLoss()
        assertFalse(gate.shouldDecode(frameSeq = 10, isKeyframe = false))
        assertTrue(gate.shouldDecode(frameSeq = 11, isKeyframe = true))
    }

    @Test
    fun `LiveOverlayMachine Option A two-step reveal and default Agent route`() {
        // Default DesktopControl route MUST land on AGENT so Live Screen never starts accidentally
        val defRoute = RosieRoute.DesktopControl()
        assertEquals(DesktopTab.AGENT, defRoute.initialTab)

        // Upgraded 60 fps presets
        assertEquals(60, ScreenPreset.AUTO.targetFps)
        assertEquals(1920, ScreenPreset.AUTO.maxDim)
        assertEquals(60, ScreenPreset.ULTRA_LOW.targetFps)
        assertEquals(2560, ScreenPreset.SHARP.maxDim)

        // Option A: HIDDEN --(3-finger tap)--> TRIGGER_PILL --(tap Controls)--> FULL_PANEL --(scrim)--> HIDDEN
        var stage = LiveOverlayStage.HIDDEN
        stage = LiveOverlayMachine.onThreeFingerTap(stage)
        assertEquals(LiveOverlayStage.TRIGGER_PILL, stage)

        stage = LiveOverlayMachine.onOpenControls(stage)
        assertEquals(LiveOverlayStage.FULL_PANEL, stage)

        stage = LiveOverlayMachine.onDismissScrim()
        assertEquals(LiveOverlayStage.HIDDEN, stage)

        // 3-finger tap while TRIGGER_PILL or FULL_PANEL cleanly hides back to pure full-screen
        assertEquals(LiveOverlayStage.HIDDEN, LiveOverlayMachine.onThreeFingerTap(LiveOverlayStage.TRIGGER_PILL))
        assertEquals(LiveOverlayStage.HIDDEN, LiveOverlayMachine.onThreeFingerTap(LiveOverlayStage.FULL_PANEL))

        // System Back safety net: HIDDEN -> TRIGGER_PILL (consume), FULL_PANEL -> HIDDEN (consume), TRIGGER_PILL -> exit
        assertEquals(LiveOverlayStage.TRIGGER_PILL to false, LiveOverlayMachine.onSystemBack(LiveOverlayStage.HIDDEN))
        assertEquals(LiveOverlayStage.HIDDEN to false, LiveOverlayMachine.onSystemBack(LiveOverlayStage.FULL_PANEL))
        assertEquals(LiveOverlayStage.HIDDEN to true, LiveOverlayMachine.onSystemBack(LiveOverlayStage.TRIGGER_PILL))

        // Fine-grained LiveStreamConfig defaults to Native @ 60 fps and encodes VWP1.5 min/max kbps cleanly
        val defCfg = LiveStreamConfig()
        assertEquals(StreamResCap.NATIVE, defCfg.resCap)
        assertEquals(60, defCfg.targetFps)
        val clamped = LiveStreamConfig(StreamResCap.QHD, 120, true, minBitrateMbps = 20f, maxBitrateMbps = 10f).normalized()
        assertEquals(10f, clamped.minBitrateMbps, 0.01f)
        assertEquals(10000, clamped.maxBitrateKbps)

        val ctrlWire = VwpProtocol.encodeScreenCtrl(
            seq = 7,
            m = VwpProtocol.ScreenCtrlMsg(
                op = VwpProtocol.SCTRL_CONFIG,
                targetFps = 120,
                quality = 88,
                flags = VwpProtocol.SCTRL_FLAG_AUTO_QUALITY or VwpProtocol.SCTRL_FLAG_NATIVE_RES,
                maxDim = 0,
                winId = 0L,
                minBitrateKbps = 4000,
                maxBitrateKbps = 24000,
            ),
        )
        val decCtrl = VwpProtocol.decodeScreenCtrl(ctrlWire)
        assertNotNull(decCtrl)
        assertEquals(120, decCtrl!!.targetFps)
        assertEquals(4000, decCtrl.minBitrateKbps)
        assertEquals(24000, decCtrl.maxBitrateKbps)
        assertTrue((decCtrl.flags and VwpProtocol.SCTRL_FLAG_NATIVE_RES) != 0)
    }

    @Test
    fun `UdpVideoReassembler block-interleaved XOR FEC recovers 19 simultaneous IDR drops at 1360B MTU`() {
        val total = 200 * 1024 - 333
        val orig = ByteArray(total) { i -> ((i * 131 + 17) and 0xFF).toByte() }
        val maxChunk = RosieUdpCrypto.VIDEO_MAX_CHUNK // 1360 B LAN-MTU
        val groupSz = RosieUdpCrypto.FEC_GROUP_IDR    // 8-frag IDR blocks
        val nfrags = (total + maxChunk - 1) / maxChunk
        val nblocks = (nfrags + groupSz - 1) / groupSz
        assertEquals(151, nfrags)
        assertEquals(19, nblocks)

        val completed = mutableListOf<VwpProtocol.ScreenFrameMsg>()
        val losses = mutableListOf<Int>()
        var fecRecoveries = 0
        val reasm = UdpVideoReassembler(
            onFrameComplete = { completed.add(it) },
            onPacketLoss = { losses.add(it) },
            onFecRecovered = { fecRecoveries++ },
        )

        fun makeFrag(seq: Int, idx: Int, chunk: ByteArray): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + chunk.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(idx.toShort()); bb.putShort(nfrags.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_KEYFRAME.toByte()); bb.put(VwpProtocol.SCODEC_AV1.toByte())
            bb.putShort(2560); bb.putShort(1440); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(0); bb.putShort(0); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(1900)
            bb.put(chunk)
            return bb.array()
        }

        fun makeBlkFec(seq: Int, gStart: Int, gCnt: Int, lastLen: Int, parity: ByteArray): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FEC_BLK_HDR + parity.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(gStart.toShort()); bb.putShort(nfrags.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_KEYFRAME.toByte()); bb.put(VwpProtocol.SCODEC_AV1.toByte())
            bb.putShort(2560); bb.putShort(1440); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(0); bb.putShort(0); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(1900)
            bb.putShort(gCnt.toShort()); bb.putShort(lastLen.toShort())
            bb.put(parity)
            return bb.array()
        }

        // Drop 1 fragment in EVERY SINGLE 8-frag IDR block (19 simultaneous drops, including uneven last frag!)
        for (b in 0 until nblocks) {
            val gStart = b * groupSz
            val gCnt = minOf(groupSz, nfrags - gStart)
            val parity = ByteArray(maxChunk)
            var lastLen = maxChunk
            for (k in 0 until gCnt) {
                val idx = gStart + k
                val off = idx * maxChunk
                val len = minOf(maxChunk, total - off)
                if (k == gCnt - 1) lastLen = len
                for (p in 0 until len) parity[p] = (parity[p].toInt() xor orig[off + p].toInt()).toByte()
            }
            val dropLocal = if (b == nblocks - 1) gCnt - 1 else (b % gCnt)
            for (k in 0 until gCnt) {
                if (k == dropLocal) continue
                val idx = gStart + k
                val off = idx * maxChunk
                val len = minOf(maxChunk, total - off)
                reasm.feedFragment(makeFrag(500, idx, orig.copyOfRange(off, off + len)))
            }
            reasm.feedBlockFecParity(makeBlkFec(500, gStart, gCnt, lastLen, parity))
        }

        assertEquals("19 simultaneous block drops must recover cleanly", 1, completed.size)
        assertEquals("Exact 19 FEC recoveries expected", 19, fecRecoveries)
        assertTrue("Zero packet loss callbacks expected", losses.isEmpty())
        assertArrayEquals(orig, completed[0].data)
    }

    @Test
    fun `BitrateSliderCurve maps 0_5 to 500 Mbps monotonically and LiveStreamConfig honors 500 Mbps`() {
        assertEquals(0.5f, BitrateSliderCurve.sliderToMbps(0f), 0.01f)
        assertEquals(40.0f, BitrateSliderCurve.sliderToMbps(0.5f), 0.5f)
        assertEquals(150.0f, BitrateSliderCurve.sliderToMbps(0.8f), 5.0f)
        assertEquals(500.0f, BitrateSliderCurve.sliderToMbps(1.0f), 0.01f)

        var prev = 0f
        for (i in 0..100) {
            val v = BitrateSliderCurve.sliderToMbps(i / 100f)
            assertTrue("Curve must be non-decreasing at i=$i", v >= prev)
            prev = v
        }
        val cfg500 = LiveStreamConfig(minBitrateMbps = 25f, maxBitrateMbps = 500f).normalized()
        assertEquals(25_000, cfg500.minBitrateKbps)
        assertEquals(500_000, cfg500.maxBitrateKbps)
        assertEquals("500 Mbps", BitrateSliderCurve.formatMbps(500f))
        assertEquals("12.5 Mbps", BitrateSliderCurve.formatMbps(12.5f))
    }

    @Test
    fun `SessionCrypto zero-alloc cipher reuse matches static seal and enforces anti-replay`() {
        val key = ByteArray(32) { (it * 7 + 3).toByte() }
        val tx = RosieUdpCrypto.SessionCrypto(key)
        val rx = RosieUdpCrypto.SessionCrypto(key)
        val replay = RosieUdpCrypto.ReplayWindow()
        val wire = ByteArray(1500)
        val plainOut = ByteArray(1200)

        for (seq in 1L..200L) {
            val msg = "pkt-$seq-rosie".toByteArray()
            val wireLen = tx.sealInto(RosieUdpCrypto.DIR_S2C, RosieUdpCrypto.PKT_VIDEO_FRAG, 777, seq, msg, msg.size, wire)
            assertTrue(wireLen > RosieUdpCrypto.HDR_BYTES + RosieUdpCrypto.TAG_BYTES)
            val opened = rx.openInto(RosieUdpCrypto.DIR_S2C, 777, replay, wire, wireLen, plainOut)
            assertNotNull(opened)
            assertEquals(msg.size, opened!!.payloadLen)
            assertArrayEquals(msg, opened.payload.copyOf(opened.payloadLen))
            // Replay of exact same packet must be rejected
            assertNull(rx.openInto(RosieUdpCrypto.DIR_S2C, 777, replay, wire, wireLen, plainOut))
        }
    }

    @Test
    fun `HardwareKeyMapper maps combos, F-keys, navigation keys, and UTF-8 text`() {
        assertEquals(MappedHardwareKey.Combo("Return"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_ENTER, 10))
        assertEquals(MappedHardwareKey.Combo("Escape"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_ESCAPE, 0))
        assertEquals(MappedHardwareKey.Combo("BackSpace"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_DEL, 0))
        assertEquals(MappedHardwareKey.Combo("Delete"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_FORWARD_DEL, 0))
        assertEquals(MappedHardwareKey.Combo("F1"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_F1, 0))
        assertEquals(MappedHardwareKey.Combo("F12"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_F12, 0))
        assertEquals(MappedHardwareKey.Combo("Alt+Tab"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_TAB, 0, alt = true))
        assertEquals(
            MappedHardwareKey.Combo("Ctrl+Shift+c"),
            HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_A + 2, 0, ctrl = true, shift = true),
        )
        assertEquals(
            MappedHardwareKey.Combo("Super+l"),
            HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_A + 11, 0, meta = true),
        )
        assertEquals(MappedHardwareKey.Text("A"), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_A, 'A'.code, shift = true))
        assertEquals(MappedHardwareKey.Text(" "), HardwareKeyMapper.mapKey(HardwareKeyMapper.KEYCODE_SPACE, ' '.code))
    }

    @Test
    fun `RemoteInputMath Fill mode fills 16x10 viewport edge-to-edge with exact inverse mapping`() {
        // 2560x1440 (16:9) desktop on 2560x1600 (16:10) tablet
        val fit = RemoteInputMath.fittedRect(2560f, 1600f, 2560, 1440, fillMode = false)!!
        assertEquals(2560f, fit.width, 0.5f)
        assertEquals(1440f, fit.height, 0.5f)
        assertEquals(80f, fit.top, 0.5f)

        val fill = RemoteInputMath.fittedRect(2560f, 1600f, 2560, 1440, fillMode = true)!!
        assertEquals(1600f, fill.height, 0.5f)
        assertTrue(fill.width > 2560f)
        assertEquals(0f, fill.top, 0.5f)

        // Round-trip normToView <-> viewToNorm in Fill mode
        val (vx, vy) = RemoteInputMath.normToView(5000, 2500, 2560f, 1600f, 2560, 1440, fillMode = true)!!
        val back = RemoteInputMath.viewToNorm(vx, vy, 2560f, 1600f, 2560, 1440, fillMode = true)!!
        assertEquals(5000, back.x)
        assertEquals(2500, back.y)

        // VWP1.5 MediaSetup lanIp + HDR10_P010 round-trip
        val msWire = VwpProtocol.encodeMediaSetup(
            seq = 19,
            m = VwpProtocol.MediaSetupMsg(
                codecMask = VwpProtocol.SCODEC_BIT_AV1,
                codecPref = VwpProtocol.SCODEC_AV1,
                flags = VwpProtocol.MSETUP_FLAG_IS_REPLY or VwpProtocol.MSETUP_FLAG_WANT_UDP,
                audioCodec = 1,
                udpPort = 9876,
                udpSessionId = 42,
                udpKey = ByteArray(32) { 5 },
                lanIp = "192.168.1.42",
            ),
        )
        val msDec = VwpProtocol.decodeMediaSetup(msWire)!!
        assertEquals("192.168.1.42", msDec.lanIp)
        assertEquals(1, msDec.audioCodec)

        val cfg = LiveStreamConfig(scaleMode = StreamScaleMode.FILL, hdr10Bit = true)
        assertEquals(StreamScaleMode.FILL, cfg.scaleMode)
        assertTrue(cfg.hdr10Bit)

        assertEquals("mtk.hevc.ll", dev.rosie.android.data.HardwareVideoDecoder.shortDecoderLabel("c2.mtk.hevc.decoder.lowlatency"))
        assertEquals("qti.av1.ll", dev.rosie.android.data.HardwareVideoDecoder.shortDecoderLabel("c2.qti.av1.decoder.lowlatency"))
        assertEquals("sw.av1-dav1d", dev.rosie.android.data.HardwareVideoDecoder.shortDecoderLabel("c2.android.av1-dav1d.decoder"))
        assertEquals("hw", dev.rosie.android.data.HardwareVideoDecoder.shortDecoderLabel(""))
    }

    @Test
    fun `Cauchy RS-FEC and 4-slot reassembler survive 4 consecutive burst drops plus out-of-order next frame`() {
        val maxChunk = RosieUdpCrypto.VIDEO_MAX_CHUNK // 1360 B
        val total = 18 * maxChunk + 513 // 19 frags -> blk0(0..15, k=16, m=4) + blk1(16..18, k=3, m=2)
        val orig100 = ByteArray(total) { i -> ((i * 109 + 23) and 0xFF).toByte() }
        val orig101 = ByteArray(2400) { i -> ((i * 37 + 91) and 0xFF).toByte() }

        val completed = mutableListOf<VwpProtocol.ScreenFrameMsg>()
        val losses = mutableListOf<Int>()
        var fecRecoveries = 0
        var fakeMs = 5000L
        val reasm = UdpVideoReassembler(
            onFrameComplete = { completed.add(it) },
            onPacketLoss = { losses.add(it) },
            onFecRecovered = { fecRecoveries++ },
            clockMs = { fakeMs },
            outOfOrderGraceMs = 14L,
        )

        fun makeFrag(seq: Int, idx: Int, fcnt: Int, chunk: ByteArray, isKey: Boolean): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + chunk.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(idx.toShort()); bb.putShort(fcnt.toShort())
            bb.put((if (isKey) VwpProtocol.SFRAME_FLAG_KEYFRAME else VwpProtocol.SFRAME_FLAG_DELTA).toByte())
            bb.put(VwpProtocol.SCODEC_HEVC.toByte())
            bb.putShort(2560); bb.putShort(1440); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(0); bb.putShort(0); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(2100)
            bb.put(chunk)
            return bb.array()
        }

        fun makeRs(seq: Int, blkStart: Int, fcnt: Int, k: Int, m: Int, pidx: Int, lastLen: Int, par: ByteArray, isKey: Boolean): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_RS_HDR + par.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(blkStart.toShort()); bb.putShort(fcnt.toShort())
            bb.put((if (isKey) VwpProtocol.SFRAME_FLAG_KEYFRAME else VwpProtocol.SFRAME_FLAG_DELTA).toByte())
            bb.put(VwpProtocol.SCODEC_HEVC.toByte())
            bb.putShort(2560); bb.putShort(1440); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(0); bb.putShort(0); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(2100)
            bb.put(k.toByte()); bb.put(m.toByte()); bb.put(pidx.toByte()); bb.put(0.toByte())
            bb.putShort(lastLen.toShort())
            bb.put(par)
            return bb.array()
        }

        val frags100 = Array(19) { idx ->
            val off = idx * maxChunk
            val len = minOf(maxChunk, orig100.size - off)
            orig100.copyOfRange(off, off + len)
        }
        val blk0Data = Array(16) { i -> frags100[i] }
        val blk1Data = Array(3) { i -> frags100[16 + i] }

        // Feed frame 100 dropping 4 CONSECUTIVE Wi-Fi burst fragments [4, 5, 6, 7] + tail frag 18!
        for (i in 0 until 19) {
            if (i in 4..7 || i == 18) continue
            reasm.feedFragment(makeFrag(100, i, 19, frags100[i], isKey = true))
        }

        // Frame 101 arrives completely EARLY (2 ms later) BEFORE frame 100's RS shards arrive!
        fakeMs += 2L
        reasm.feedFragment(makeFrag(101, 0, 2, orig101.copyOfRange(0, maxChunk), isKey = false))
        reasm.feedFragment(makeFrag(101, 1, 2, orig101.copyOfRange(maxChunk, orig101.size), isKey = false))
        assertTrue("Frame 100 must NOT be murdered by early frame 101!", losses.isEmpty())
        assertEquals("Frame 101 must wait briefly so frames emit strictly in-order!", 0, completed.size)

        // Now frame 100's Cauchy RS parity shards arrive 1 ms later -> recovers all 5 drops & flushes 100 then 101!
        fakeMs += 1L
        for (p in 0 until 4) {
            val par = dev.rosie.android.net.RosieFec.encodeParity(blk0Data, 16, p, maxChunk)!!
            reasm.feedRsParity(makeRs(100, 0, 19, 16, 4, p, maxChunk, par, isKey = true))
        }
        val parTail = dev.rosie.android.net.RosieFec.encodeParity(blk1Data, 3, 0, maxChunk)!!
        reasm.feedRsParity(makeRs(100, 16, 19, 3, 2, 0, 513, parTail, isKey = true))

        assertTrue("Zero packet losses expected!", losses.isEmpty())
        assertEquals("Exact 5 RS-FEC fragment recoveries expected!", 5, fecRecoveries)
        assertEquals("Both frame 100 and frame 101 must complete strictly in order!", 2, completed.size)
        assertEquals(100, completed[0].frameSeq)
        assertEquals(101, completed[1].frameSeq)
        assertArrayEquals(orig100, completed[0].data)
        assertArrayEquals(orig101, completed[1].data)
    }

    @Test
    fun `UdpVideoReassembler fires sub-frame ARQ NACK on burst loss and completes with ZERO drops when retx arrives`() {
        val completed = mutableListOf<VwpProtocol.ScreenFrameMsg>()
        val losses = mutableListOf<Int>()
        val nacked = mutableListOf<Pair<Int, List<Int>>>()
        var fakeMs = 5000L

        val reasm = UdpVideoReassembler(
            onFrameComplete = { completed.add(it) },
            onPacketLoss = { losses.add(it) },
            onRequestFragRetx = { fseq, _, missing, count ->
                nacked.add(fseq to (0 until count).map { missing[it] })
            },
            clockMs = { fakeMs },
            outOfOrderGraceMs = 28L,
        )

        val maxChunk = 1360
        val orig = ByteArray(maxChunk * 10 + 400) { ((it * 19 + 3) and 0xFF).toByte() }
        val frags = Array(11) { idx ->
            val off = idx * maxChunk
            val len = minOf(maxChunk, orig.size - off)
            orig.copyOfRange(off, off + len)
        }
        fun makeFrag(seq: Int, idx: Int, fcnt: Int, chunk: ByteArray): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + chunk.size).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(idx.toShort()); bb.putShort(fcnt.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_DELTA.toByte()); bb.put(VwpProtocol.SCODEC_HEVC.toByte())
            bb.putShort(2560); bb.putShort(1440); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(0); bb.putShort(0); bb.putShort(2560); bb.putShort(1440)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(1800)
            bb.put(chunk)
            return bb.array()
        }

        // Drop fragments [2, 3, 4] of frame 200 (no FEC arrives), then frame 201 arrives 3 ms later
        for (i in 0 until 11) {
            if (i in 2..4) continue
            reasm.feedFragment(makeFrag(200, i, 11, frags[i]))
        }
        fakeMs += 3L
        val nextFrame = ByteArray(300) { 0x44 }
        reasm.feedFragment(makeFrag(201, 0, 1, nextFrame))

        assertEquals("Sub-frame NACK must fire immediately when superseded!", 1, nacked.size)
        assertEquals(200, nacked[0].first)
        assertEquals(listOf(2, 3, 4), nacked[0].second)
        assertTrue("No drop should fire before grace window!", losses.isEmpty())

        // Server retransmits [2, 3, 4] within 2 ms on LAN -> BOTH frame 200 & 201 emit cleanly with 0 drops!
        fakeMs += 2L
        for (idx in listOf(2, 3, 4)) {
            reasm.feedFragment(makeFrag(200, idx, 11, frags[idx]))
        }
        assertTrue("ZERO drops expected after ARQ retx!", losses.isEmpty())
        assertEquals(2, completed.size)
        assertEquals(200, completed[0].frameSeq)
        assertEquals(201, completed[1].frameSeq)
        assertArrayEquals(orig, completed[0].data)
        assertArrayEquals(nextFrame, completed[1].data)
    }

    @Test
    fun `RemoteInputMath 240Hz pinch lock and Fill mode zoom-out preserve exact cursor mapping`() {
        // Sampling-rate-independent cumulative span lock (ignores tiny 2px jitter, locks on 6% / 22px pinch)
        assertFalse(RemoteInputMath.shouldLockPinch(400f, 402f))
        assertTrue(RemoteInputMath.shouldLockPinch(400f, 430f))
        assertTrue(RemoteInputMath.shouldLockPinch(400f, 370f))

        // 16:9 desktop (2560x1440) inside 16:10 tablet (2560x1600): Fill minZoom = 0.9f so pinch-out reveals full width!
        assertEquals(1.0f, RemoteInputMath.minZoomFor(2560f, 1600f, 2560, 1440, fillMode = false), 0.001f)
        val minFillZ = RemoteInputMath.minZoomFor(2560f, 1600f, 2560, 1440, fillMode = true)
        assertEquals(0.9f, minFillZ, 0.001f)

        // Pinched out all the way in Fill mode -> exact 2560x1440 centered rect with exact inverse touch mapping!
        val outRect = RemoteInputMath.fittedRect(2560f, 1600f, 2560, 1440, zoom = minFillZ, fillMode = true)!!
        assertEquals(2560f, outRect.width, 0.5f)
        assertEquals(1440f, outRect.height, 0.5f)
        val pt = RemoteInputMath.viewToNorm(0f, 800f, 2560f, 1600f, 2560, 1440, zoom = minFillZ, fillMode = true)!!
        assertEquals(0, pt.x)
        assertEquals(5000, pt.y)
    }

    @Test
    fun `HidKeyMapper covers full gaming keyboard with ZERO collisions and rejects invalid codes`() {
        val seen = HashSet<Int>()
        val mustMap = buildList {
            for (k in HidKeyMapper.KEYCODE_A..HidKeyMapper.KEYCODE_Z) add(k)
            for (k in HidKeyMapper.KEYCODE_0..HidKeyMapper.KEYCODE_9) add(k)
            for (k in HidKeyMapper.KEYCODE_F1..HidKeyMapper.KEYCODE_F12) add(k)
            addAll(
                listOf(
                    HidKeyMapper.KEYCODE_ENTER, HidKeyMapper.KEYCODE_ESCAPE, HidKeyMapper.KEYCODE_DEL,
                    HidKeyMapper.KEYCODE_TAB, HidKeyMapper.KEYCODE_SPACE,
                    HidKeyMapper.KEYCODE_DPAD_UP, HidKeyMapper.KEYCODE_DPAD_DOWN,
                    HidKeyMapper.KEYCODE_DPAD_LEFT, HidKeyMapper.KEYCODE_DPAD_RIGHT,
                    HidKeyMapper.KEYCODE_CTRL_LEFT, HidKeyMapper.KEYCODE_SHIFT_LEFT,
                    HidKeyMapper.KEYCODE_ALT_LEFT, HidKeyMapper.KEYCODE_META_LEFT,
                    HidKeyMapper.KEYCODE_CTRL_RIGHT, HidKeyMapper.KEYCODE_SHIFT_RIGHT,
                    HidKeyMapper.KEYCODE_ALT_RIGHT, HidKeyMapper.KEYCODE_META_RIGHT,
                ),
            )
        }
        for (kc in mustMap) {
            val hid = HidKeyMapper.androidKeyCodeToHid(kc)
            assertTrue("KeyCode $kc must map to valid HID (got $hid)", hid in 1..255)
            assertTrue("Duplicate HID mapping collision $hid for keyCode $kc!", seen.add(hid))
        }
        // Adversarial out-of-range keycodes fail closed to 0
        assertEquals(0, HidKeyMapper.androidKeyCodeToHid(-1))
        assertEquals(0, HidKeyMapper.androidKeyCodeToHid(0))
        assertEquals(0, HidKeyMapper.androidKeyCodeToHid(99999))
    }

    @Test
    fun `GamepadMapper torture test handles NaN Inf deadzone saturation DS4 detection and rumble bounds`() {
        // Adversarial NaN / Infinity / extreme values must NEVER throw or produce garbage
        assertEquals(0, GamepadMapper.stickAxisToI16(Float.NaN))
        assertEquals(0, GamepadMapper.stickAxisToI16(Float.POSITIVE_INFINITY))
        assertEquals(0, GamepadMapper.stickAxisToI16(Float.NEGATIVE_INFINITY))
        assertEquals(32767, GamepadMapper.stickAxisToI16(999f))
        assertEquals(-32767, GamepadMapper.stickAxisToI16(-999f))
        // Deadzone kills stick drift strictly inside +-0.08 and scales smoothly outside
        assertEquals(0, GamepadMapper.stickAxisToI16(0.079f))
        assertEquals(0, GamepadMapper.stickAxisToI16(-0.079f))
        assertTrue(GamepadMapper.stickAxisToI16(0.15f) > 0)
        assertTrue(GamepadMapper.stickAxisToI16(-0.15f) < 0)

        // Trigger conversion bounds
        assertEquals(0, GamepadMapper.triggerAxisToU8(Float.NaN))
        assertEquals(0, GamepadMapper.triggerAxisToU8(-5f))
        assertEquals(255, GamepadMapper.triggerAxisToU8(5f))
        assertEquals(128, GamepadMapper.triggerAxisToU8(0.5f))

        // Controller identity detection (Sony VID 0x054C / DualSense / Xbox / generic)
        assertEquals(GamepadMapper.PAD_KIND_DS4, GamepadMapper.detectPadKind("Wireless Controller", 0x054C))
        assertEquals(GamepadMapper.PAD_KIND_DS4, GamepadMapper.detectPadKind("DualSense Wireless Controller", 0))
        assertEquals(GamepadMapper.PAD_KIND_XBOX360, GamepadMapper.detectPadKind("Xbox Wireless Controller", 0x045E))

        // Rumble amplitude clamping
        assertEquals(0, GamepadMapper.rumbleAmplitudeU8(0, 0))
        assertEquals(0, GamepadMapper.rumbleAmplitudeU8(-100, -50))
        assertEquals(255, GamepadMapper.rumbleAmplitudeU8(65535, 65535))
        assertEquals(255, GamepadMapper.rumbleAmplitudeU8(999999, 0))
        assertTrue(GamepadMapper.rumbleAmplitudeU8(1, 0) >= 1)
    }

    @Test
    fun `VWP1_6 SCREEN_CTRL client viewport aspect round-trip and LiveStreamConfig defaults`() {
        val defCfg = LiveStreamConfig()
        assertTrue("Keep Screen Awake must default to ON!", defCfg.keepScreenAwake)
        assertTrue("Match Device Aspect must default to ON!", defCfg.matchDeviceAspect)

        val msg = VwpProtocol.ScreenCtrlMsg(
            op = VwpProtocol.SCTRL_START,
            targetFps = 120,
            quality = 88,
            flags = VwpProtocol.SCTRL_FLAG_NATIVE_RES or VwpProtocol.SCTRL_FLAG_MATCH_ASPECT,
            maxDim = 0,
            winId = 0L,
            minBitrateKbps = 5000,
            maxBitrateKbps = 200_000,
            clientW = 2560,
            clientH = 1600,
        )
        val wire = VwpProtocol.encodeScreenCtrl(7, msg)
        val dec = VwpProtocol.decodeScreenCtrl(wire)!!
        assertEquals(2560, dec.clientW)
        assertEquals(1600, dec.clientH)
        assertEquals(120, dec.targetFps)
        assertEquals(200_000, dec.maxBitrateKbps)
    }

    @Test
    fun `Data-driven StreamNetProfile, StreamDisplayMode, VWP1_7 wire, and ARQ-off Cellular grace window`() {
        // 1. Open/Closed profile table invariants + adversarial wireId fallback
        assertTrue(StreamNetProfile.LAN.enableArq)
        assertEquals(24L, StreamNetProfile.LAN.graceMs)
        assertFalse(StreamNetProfile.REMOTE_WIFI.enableArq)
        assertEquals(45L, StreamNetProfile.REMOTE_WIFI.graceMs)
        assertFalse(StreamNetProfile.CELLULAR.enableArq)
        assertEquals(70L, StreamNetProfile.CELLULAR.graceMs)
        assertEquals(StreamNetProfile.LAN, StreamNetProfile.fromWireId(99))
        assertEquals(StreamNetProfile.CELLULAR, StreamNetProfile.fromWireId(2))
        assertEquals(StreamDisplayMode.MIRROR_AUTO, StreamDisplayMode.fromWireId(-1))
        assertEquals(StreamDisplayMode.EXTEND_RIGHT, StreamDisplayMode.fromWireId(1))
        assertEquals(StreamDisplayMode.EXTEND_LEFT, StreamDisplayMode.fromWireId(2))

        // 2. VWP1.7 28-byte ScreenCtrl round-trip + backward compatibility
        val v17 = VwpProtocol.ScreenCtrlMsg(
            op = VwpProtocol.SCTRL_START,
            targetFps = 60,
            quality = 80,
            flags = VwpProtocol.SCTRL_FLAG_NATIVE_RES or VwpProtocol.SCTRL_FLAG_MATCH_ASPECT,
            maxDim = 0,
            winId = 0L,
            minBitrateKbps = 2000,
            maxBitrateKbps = 15_000,
            clientW = 2560,
            clientH = 1600,
            netProfile = StreamNetProfile.CELLULAR.wireId,
            displayMode = StreamDisplayMode.EXTEND_LEFT.wireId,
        )
        val wire = VwpProtocol.encodeScreenCtrl(12, v17)
        assertEquals(VwpProtocol.HDR_SIZE + 28, wire.size)
        val dec = VwpProtocol.decodeScreenCtrl(wire)!!
        assertEquals(StreamNetProfile.CELLULAR.wireId, dec.netProfile)
        assertEquals(StreamDisplayMode.EXTEND_LEFT.wireId, dec.displayMode)

        // 3. Cellular profile MUST disable ARQ NACK spam AND honor 70 ms out-of-order grace window!
        var fakeMs = 10_000L
        var nackCount = 0
        val losses = mutableListOf<Int>()
        val reasm = UdpVideoReassembler(
            onFrameComplete = {},
            onPacketLoss = { losses.add(it) },
            onRequestFragRetx = { _, _, _, _ -> nackCount++ },
            clockMs = { fakeMs },
        )
        reasm.setNetProfile(
            enableArq = StreamNetProfile.CELLULAR.enableArq,
            graceMs = StreamNetProfile.CELLULAR.graceMs,
        )

        fun frag(seq: Int, idx: Int, fcnt: Int): ByteArray {
            val bb = ByteBuffer.allocate(RosieUdpCrypto.VIDEO_FRAG_HDR + 16).order(ByteOrder.LITTLE_ENDIAN)
            bb.putInt(seq); bb.putShort(idx.toShort()); bb.putShort(fcnt.toShort())
            bb.put(VwpProtocol.SFRAME_FLAG_KEYFRAME.toByte()); bb.put(VwpProtocol.SCODEC_HEVC.toByte())
            bb.putShort(1920); bb.putShort(1080); bb.putShort(1920); bb.putShort(1080)
            bb.putShort(0); bb.putShort(0); bb.putShort(1920); bb.putShort(1080)
            bb.putShort(5000); bb.putShort(5000); bb.putInt(2000)
            bb.put(ByteArray(16) { idx.toByte() })
            return bb.array()
        }

        // Frame 10 arrives with frag 0 and frag 8 (missing 1..7) -> then frame 11 supersedes it!
        reasm.feedFragment(frag(10, 0, 9))
        reasm.feedFragment(frag(10, 8, 9))
        reasm.feedFragment(frag(11, 0, 2))
        assertEquals("Cellular profile must NOT emit late ARQ NACKs!", 0, nackCount)

        // At +50 ms (past LAN 24 ms, still inside Cellular 70 ms grace) -> frame 10 must NOT drop yet!
        fakeMs += 50L
        reasm.expireStaleSlots(fakeMs)
        assertTrue("Frame 10 should still wait inside 70 ms cellular jitter grace", losses.isEmpty())

        // At +71 ms -> expires cleanly
        fakeMs += 21L
        reasm.expireStaleSlots(fakeMs)
        assertEquals(listOf(10), losses)
        assertEquals(0, nackCount)
    }

    @Test
    fun `Slice 3 FramePacerCore 120Hz jitter torture, DisplayMode selector, CursorShape wire & MultiSlice flags`() {
        // 1. Display mode selector: MUST prefer native resolution 120 Hz over 60 Hz & lower-res 144 Hz!
        val modes = listOf(
            DisplayModeCandidate(modeId = 1, width = 2560, height = 1600, refreshRate = 60f),
            DisplayModeCandidate(modeId = 2, width = 2560, height = 1600, refreshRate = 120f),
            DisplayModeCandidate(modeId = 3, width = 1920, height = 1200, refreshRate = 144f),
            DisplayModeCandidate(modeId = 4, width = 2560, height = 1600, refreshRate = 90f),
        )
        assertEquals(2, FramePacerCore.selectBestDisplayModeId(modes, 2560, 1600, 120f))
        assertEquals(4, FramePacerCore.selectBestDisplayModeId(modes, 2560, 1600, 90f))
        assertEquals(1, FramePacerCore.selectBestDisplayModeId(modes, 2560, 1600, 60f))
        assertEquals(-1, FramePacerCore.selectBestDisplayModeId(emptyList(), 2560, 1600, 120f))

        // 2. FramePacerCore: ULTRA_LOW has 0 ns delay; SMOOTH_VSYNC survives 500-frame jitter burst
        //    with strict monotonic spacing, zero double-presentations, and <= 2*VSync latency cap!
        val pacer = FramePacerCore(120f)
        pacer.setDisplayRefreshHz(Float.NaN) // hostile NaN ignored
        pacer.setDisplayRefreshHz(-50f)      // hostile negative ignored
        assertEquals(120f, pacer.refreshHz, 0.01f)
        val periodNs = pacer.vsyncPeriodNs
        assertTrue(periodNs in 8_300_000L..8_360_000L)

        var nowNs = 10_000_000_000L
        assertEquals(nowNs, pacer.computeReleaseTimestampNs(nowNs, FramePacingMode.ULTRA_LOW))

        pacer.reset()
        pacer.onVsync(nowNs)
        var prevTs = 0L
        var rng = 0x52051E33L
        for (i in 0 until 500) {
            rng = (rng * 1103515245L + 12345L) and 0x7FFFFFFFL
            // Adversarial Wi-Fi jitter: bursts arriving 1 ms..15 ms apart!
            val stepMs = 1L + (rng % 15L)
            nowNs += stepMs * 1_000_000L
            val ts = pacer.computeReleaseTimestampNs(nowNs, FramePacingMode.SMOOTH_VSYNC)
            assertTrue("Presentation timestamp must never be in the past", ts >= nowNs)
            assertTrue("Latency cap must never exceed 2 VSync periods", ts <= nowNs + periodNs * 2L)
            assertTrue("Presentation timestamps must remain monotonic", ts >= prevTs)
            prevTs = ts
        }
        assertEquals(500L, pacer.pacedFrames)

        // 3. CursorShapeMsg binary wire round-trip (matches C17 rosie_cursor_plane byte-for-byte!)
        val rgba = ByteArray(16 * 16 * 4) { idx -> ((idx * 19 + 5) and 0xFF).toByte() }
        val cur = VwpProtocol.CursorShapeMsg(
            hash = 0x1122334455667788L,
            width = 16,
            height = 16,
            hotX = 4,
            hotY = 7,
            visible = true,
            rgba = rgba,
        )
        val cwire = VwpProtocol.encodeCursorShape(42, cur)!!
        assertEquals(VwpProtocol.HDR_SIZE + 18 + 16 * 16 * 4, cwire.size)
        val cdec = VwpProtocol.decodeCursorShape(cwire)!!
        assertEquals(cur.hash, cdec.hash)
        assertEquals(16, cdec.width)
        assertEquals(16, cdec.height)
        assertEquals(4, cdec.hotX)
        assertEquals(7, cdec.hotY)
        assertTrue(cdec.visible)
        assertTrue(rgba.contentEquals(cdec.rgba))

        // Hostile oversized (>64x64) and truncated cursor frames MUST fail closed
        assertNull(VwpProtocol.encodeCursorShape(1, cur.copy(width = 65, height = 65, rgba = ByteArray(65 * 65 * 4))))
        assertNull(VwpProtocol.decodeCursorShape(cwire.copyOf(cwire.size - 1)))

        // 4. Multi-Slice & 4:4:4 flags bit parity with C17 + LiveStreamConfig defaults
        assertEquals(1 shl 6, VwpProtocol.SCTRL_FLAG_MULTI_SLICE)
        assertEquals(1 shl 7, VwpProtocol.SCTRL_FLAG_CHROMA_444)
        val defCfg = LiveStreamConfig()
        assertTrue(defCfg.multiSliceEncode)
        assertFalse(defCfg.chroma444)
        assertEquals(FramePacingMode.ULTRA_LOW, defCfg.framePacingMode)
    }

    @Test
    fun `Slice 4 USB classifier, 3-tier sticky promotion, Dynamic PMTUD PPPoE-1492 & VWP1_8 usbIp torture`() {
        // 1. USB NIC classifier
        assertTrue(UsbNetClassifier.isUsbInterfaceName("usb0"))
        assertTrue(UsbNetClassifier.isUsbInterfaceName("rndis0"))
        assertTrue(UsbNetClassifier.isUsbInterfaceName("ncm0"))
        assertTrue(UsbNetClassifier.isUsbInterfaceName("enp0s20f0u2"))
        assertFalse(UsbNetClassifier.isUsbInterfaceName("wlan0"))
        assertFalse(UsbNetClassifier.isUsbInterfaceName("tun0"))
        assertFalse(UsbNetClassifier.isUsbInterfaceName("tailscale0"))
        assertFalse(UsbNetClassifier.isUsbInterfaceName("enp4s0"))

        assertTrue(UsbNetClassifier.isUsbSubnet("192.168.42.129"))
        assertTrue(UsbNetClassifier.isUsbSubnet("192.168.137.1"))
        assertTrue(UsbNetClassifier.isUsbSubnet("172.20.10.2"))
        assertFalse(UsbNetClassifier.isUsbSubnet("192.168.1.50"))
        assertFalse(UsbNetClassifier.isUsbSubnet("100.77.198.115"))

        // 2. 3-tier sticky promotion: USB > LAN > WAN
        assertTrue(UsbNetClassifier.shouldSwitchPath(UdpPathTier.WAN, UdpPathTier.LAN, 1000L, 999L))
        assertTrue(UsbNetClassifier.shouldSwitchPath(UdpPathTier.LAN, UdpPathTier.USB, 1000L, 999L))
        assertFalse(UsbNetClassifier.shouldSwitchPath(UdpPathTier.USB, UdpPathTier.LAN, 3999L, 1000L))
        assertTrue(UsbNetClassifier.shouldSwitchPath(UdpPathTier.USB, UdpPathTier.LAN, 4000L, 1000L))

        // 3. Dynamic PMTUD: Turkish PPPoE 1492 MTU locks cleanly at 1360 B without black-hole!
        val pm = PathMtuDiscovery(UdpPathTier.WAN)
        assertEquals(1160, pm.bestChunk)
        val p1 = pm.nextProbe(1000L)!!
        assertEquals(1280, p1.chunkBytes)
        assertFalse(pm.onAck(p1.token + 99, 1280, 1010L)) // spoofed token ignored
        assertTrue(pm.onAck(p1.token, 1280, 1010L))

        val p2 = pm.nextProbe(1020L)!!
        assertEquals(1360, p2.chunkBytes)
        assertTrue(pm.onAck(p2.token, 1360, 1030L))

        // 1400 B dropped twice on PPPoE 1492 -> converges at 1360 B!
        val p3a = pm.nextProbe(1040L)!!
        assertEquals(1400, p3a.chunkBytes)
        assertNull(pm.nextProbe(1200L)) // inside 350 ms retry wait
        val p3b = pm.nextProbe(1400L)!!
        assertEquals(1400, p3b.chunkBytes)
        assertNull(pm.nextProbe(1800L))
        assertTrue(pm.converged)
        assertEquals(1360, pm.effectiveChunk(1400))

        // Path upgrade to USB re-arms probing immediately!
        pm.onPathChange(UdpPathTier.USB)
        assertFalse(pm.converged)
        assertEquals(1280, pm.nextProbe(1900L)!!.chunkBytes)

        // 4. VWP1.8 MEDIA_SETUP usbIp round-trip (airplane mode USB-only with empty lanIp!) + SCTRL_PAUSE
        val msWire = VwpProtocol.encodeMediaSetup(
            seq = 5,
            m = VwpProtocol.MediaSetupMsg(
                codecMask = VwpProtocol.SCODEC_BIT_HEVC,
                codecPref = VwpProtocol.SCODEC_HEVC,
                flags = VwpProtocol.MSETUP_FLAG_IS_REPLY or VwpProtocol.MSETUP_FLAG_WANT_UDP,
                udpPort = 7878,
                udpSessionId = 99,
                lanIp = "",
                usbIp = "192.168.42.10",
            ),
        )
        val msDec = VwpProtocol.decodeMediaSetup(msWire)!!
        assertEquals("", msDec.lanIp)
        assertEquals("192.168.42.10", msDec.usbIp)
        assertEquals(7, VwpProtocol.SCTRL_PAUSE)
    }

    @Test
    fun `Slice 5 PKT_MIC_AUDIO AEAD-UDP bidirectional audio wire parity`() {
        assertEquals(16, RosieUdpCrypto.PKT_MIC_AUDIO)
        assertEquals(1, dev.rosie.android.data.RosieMicSender.CODEC_OPUS)
        assertEquals(2, dev.rosie.android.data.RosieMicSender.CODEC_PCM16)

        val key = ByteArray(32) { (0x41 + it).toByte() }
        val tx = RosieUdpCrypto.SessionCrypto(key)
        val rx = RosieUdpCrypto.SessionCrypto(key)
        val replay = RosieUdpCrypto.ReplayWindow()

        // Pack 10 ms @ 48 kHz mono PCM16 (8B hdr + 960B audio = 968B, fits 1 UDP datagram!)
        val plain = ByteArray(8 + 960)
        val bb = ByteBuffer.wrap(plain).order(ByteOrder.LITTLE_ENDIAN)
        bb.putInt(42)
        bb.put(dev.rosie.android.data.RosieMicSender.CODEC_PCM16.toByte())
        bb.put(0.toByte())
        bb.putShort(48000.toShort())
        for (i in 0 until 960) plain[8 + i] = (i and 0xFF).toByte()

        val wire = ByteArray(RosieUdpCrypto.HDR_BYTES + plain.size + RosieUdpCrypto.TAG_BYTES)
        val wlen = tx.sealInto(RosieUdpCrypto.DIR_C2S, RosieUdpCrypto.PKT_MIC_AUDIO, 0x52007777, 1L, plain, plain.size, wire)
        assertTrue(wlen == wire.size)

        val outPlain = ByteArray(RosieUdpCrypto.MAX_PAYLOAD)
        val opened = rx.openInto(RosieUdpCrypto.DIR_C2S, 0x52007777, replay, wire, wlen, outPlain)!!
        assertEquals(RosieUdpCrypto.PKT_MIC_AUDIO, opened.pktType)
        assertEquals(968, opened.payloadLen)
        val rbb = ByteBuffer.wrap(outPlain, 0, 8).order(ByteOrder.LITTLE_ENDIAN)
        assertEquals(42, rbb.int)
        assertEquals(2, rbb.get().toInt() and 0xFF)
        assertEquals(0, rbb.get().toInt() and 0xFF)
        assertEquals(48000, rbb.short.toInt() and 0xFFFF)
    }

    @Test
    fun `Universal CodecSpeedSelector picks fastest silicon block without SoC hardcoding`() {
        val allHost = setOf(VwpProtocol.SCODEC_H264, VwpProtocol.SCODEC_HEVC, VwpProtocol.SCODEC_AV1)

        // Asymmetric VPU (e.g. H.264 248 fps / 4ms vs AV1 145 fps / 6.9ms vs HEVC 91 fps / 11ms):
        // Auto MUST pick H.264 (lowest decode latency) in 8-bit mode, and AV1 in 10-bit mode!
        val asym = listOf(
            HardwareCodecProfile(VwpProtocol.SCODEC_AV1, 145.0, lowLatency = true, supports10Bit = true),
            HardwareCodecProfile(VwpProtocol.SCODEC_HEVC, 91.0, lowLatency = true, supports10Bit = true),
            HardwareCodecProfile(VwpProtocol.SCODEC_H264, 248.0, lowLatency = true, supports10Bit = false),
        )
        assertEquals(VwpProtocol.SCODEC_H264, CodecSpeedSelector.pickAutoCodec(asym, allHost, prefer10Bit = false))
        assertEquals(VwpProtocol.SCODEC_AV1, CodecSpeedSelector.pickAutoCodec(asym, allHost, prefer10Bit = true))

        // Flagship balanced VPU (all >= 240 fps, within 20%): Auto prefers AV1 > HEVC > H.264
        val flagship = listOf(
            HardwareCodecProfile(VwpProtocol.SCODEC_AV1, 240.0, lowLatency = true, supports10Bit = true),
            HardwareCodecProfile(VwpProtocol.SCODEC_HEVC, 260.0, lowLatency = true, supports10Bit = true),
            HardwareCodecProfile(VwpProtocol.SCODEC_H264, 270.0, lowLatency = true, supports10Bit = false),
        )
        assertEquals(VwpProtocol.SCODEC_AV1, CodecSpeedSelector.pickAutoCodec(flagship, allHost, prefer10Bit = false))
        // If host doesn't advertise AV1, falls back to HEVC (still within 20% of 270 fps)
        assertEquals(
            VwpProtocol.SCODEC_HEVC,
            CodecSpeedSelector.pickAutoCodec(flagship, setOf(VwpProtocol.SCODEC_H264, VwpProtocol.SCODEC_HEVC)),
        )

        // Unknown / unmeasured OS table -> safely returns SCODEC_AUTO
        val unmeasured = listOf(
            HardwareCodecProfile(VwpProtocol.SCODEC_HEVC, 0.0, lowLatency = true, supports10Bit = true),
        )
        assertEquals(VwpProtocol.SCODEC_AUTO, CodecSpeedSelector.pickAutoCodec(unmeasured, allHost))
    }
}
