package dev.rosie.android.core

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
}
