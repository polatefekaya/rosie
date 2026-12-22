package dev.volly.android.net

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import java.io.BufferedReader
import java.io.File
import java.io.InputStreamReader
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.math.sin

class VwpProtocolTest {

    @Test
    fun vwpBinaryEncodingAndTruncatedRejection() {
        val auth = VwpProtocol.encodeAuth(7, "tok_256", "Pixel 9")
        val hdr = VwpProtocol.decodeHeader(auth)
        assertNotNull(hdr)
        assertEquals(VwpProtocol.VERSION, hdr!!.version)
        assertEquals(VwpProtocol.MSG_AUTH, hdr.type)
        assertEquals(7, hdr.seq)

        val start = VwpProtocol.encodeStart(
            42,
            VwpProtocol.StartParams(
                codec = VwpProtocol.CODEC_OPUS,
                cleanupMode = VwpProtocol.CLEANUP_POLISHED,
                previewEnabled = true,
                commandsEnabled = true,
                lang = "tr",
                appProfile = "chat",
                editSelection = "eski metin",
            )
        )
        val sh = VwpProtocol.decodeHeader(start)!!
        assertEquals(VwpProtocol.MSG_START, sh.type)
        assertTrue((sh.flags and VwpProtocol.FLAG_EDIT) != 0)
        assertTrue((sh.flags and VwpProtocol.FLAG_TRAILING_SEND) != 0)

        // Truncated/corrupt buffers must fail safely (return null, never throw)
        assertNull(VwpProtocol.decodeHeader(ByteArray(3)))
        assertNull(VwpProtocol.decodeHello(ByteArray(10)))
        assertNull(VwpProtocol.decodeFinal(0, ByteArray(8)))
    }

    @Test
    fun pairUriParsingHandlesAnyDestinationAndRejectsInvalid() {
        // LAN IP
        val lan = VollyPairUri.parse("  \"volly://192.168.1.110:7878?t=abc&fp=012345\" \n")
        assertNotNull(lan)
        assertEquals("192.168.1.110", lan!!.host)
        assertEquals(7878, lan.port)
        assertEquals("abc", lan.token)
        assertEquals("012345", lan.certPin)
        assertTrue(VollyPairUri.isLanOrLocalHost(lan.host))

        // Tailscale / WAN domain destination
        val wan = VollyPairUri.parse("volly://desktop.tail999.ts.net:8443?t=secret&fp=deadbeef")
        assertNotNull(wan)
        assertEquals("desktop.tail999.ts.net", wan!!.host)
        assertEquals(8443, wan.port)
        assertFalse(VollyPairUri.isLanOrLocalHost(wan.host))

        // Invalid URIs rejected
        assertNull(VollyPairUri.parse("https://example.com"))
        assertNull(VollyPairUri.parse("volly://10.0.0.1:99999?t=x"))
        assertNull(VollyPairUri.parse("volly://10.0.0.1:7878?fp=onlypin"))
    }

    @Test
    fun codecNegotiationRespectsAutoAndExplicitOverrides() {
        val capsBoth = VwpProtocol.CAP_PCM16 or VwpProtocol.CAP_OPUS
        assertEquals(VwpProtocol.CODEC_PCM16, VollyAudioEncoder.negotiateCodec("auto", "192.168.1.5", capsBoth))
        assertEquals(VwpProtocol.CODEC_OPUS, VollyAudioEncoder.negotiateCodec("auto", "my-pc.ts.net", capsBoth))
        assertEquals(VwpProtocol.CODEC_OPUS, VollyAudioEncoder.negotiateCodec("opus", "192.168.1.5", capsBoth))
        assertEquals(VwpProtocol.CODEC_PCM16, VollyAudioEncoder.negotiateCodec("pcm16", "my-pc.ts.net", capsBoth))
    }

    @Test
    fun crossLanguageTls13E2eAgainstRealC17Server() {
        val srvBin = File(System.getProperty("volly.test.server.bin") ?: "")
        if (!srvBin.isFile || !srvBin.canExecute()) {
            // Only runs when invoked with the compiled C17 loopback server binary
            return
        }

        val proc = ProcessBuilder(srvBin.absolutePath).redirectErrorStream(false).start()
        try {
            val br = BufferedReader(InputStreamReader(proc.inputStream))
            val ready = br.readLine() ?: error("C17 server exited before READY")
            val parts = ready.trim().split(" ")
            assertEquals("READY", parts[0])
            val port = parts[1].toInt()
            val token = parts[2]
            val pin = parts[3]

            // 1. Valid TLS 1.3 + SHA-256 cert pin probe
            val goodCfg = VollyConfigData(
                host = "127.0.0.1",
                port = port,
                token = token,
                certPin = pin,
                codecPref = "pcm16",
                cleanupMode = VwpProtocol.CLEANUP_MINIMAL,
                previewEnabled = false,
                commandsEnabled = true,
                trailingSend = true,
                trailingSpace = true,
            )
            val probeOk = VollyClient.probe(goodCfg, 4000L)
            assertTrue("Expected probe OK, got: ${probeOk.error}", probeOk.ok)
            assertEquals("TLSv1.3", probeOk.tlsVersion)
            assertEquals("gemma4:e4b", probeOk.serverModel)

            // 2. Wrong SHA-256 cert pin MUST be blocked!
            val badPinProbe = VollyClient.probe(goodCfg.copy(certPin = "0".repeat(64)), 2500L)
            assertFalse("Bad cert pin must be rejected", badPinProbe.ok)

            // 3. Wrong auth token MUST be rejected!
            val badTokProbe = VollyClient.probe(goodCfg.copy(token = "wrong_token"), 2500L)
            assertFalse("Bad auth token must be rejected", badTokProbe.ok)

            // 4. Live persistent client: PCM16 dictation + "send it", Voice Edit, Lang toggle, History sync
            val readyLatch = CountDownLatch(1)
            val finalLatch = CountDownLatch(1)
            val editLatch = CountDownLatch(1)
            val langLatch = CountDownLatch(1)
            val histLatch = CountDownLatch(1)
            var gotFinal: VwpProtocol.FinalMsg? = null
            var gotEdit: VwpProtocol.FinalMsg? = null
            var syncedLang = ""
            var histItems: List<VwpProtocol.HistItem> = emptyList()
            var stage = 0

            val cli = VollyClient(
                deviceName = "android-junit",
                listener = object : VollyClient.Listener {
                    override fun onStateChanged(connected: Boolean, hello: VwpProtocol.HelloMsg?, rttMs: Double, error: String?) {
                        if (connected) readyLatch.countDown()
                    }
                    override fun onFinal(msg: VwpProtocol.FinalMsg) {
                        if (stage == 0) {
                            gotFinal = msg
                            stage = 1
                            finalLatch.countDown()
                        } else {
                            gotEdit = msg
                            editLatch.countDown()
                        }
                    }
                    override fun onLangSync(lang: String) {
                        syncedLang = lang
                        langLatch.countDown()
                    }
                    override fun onHistory(items: List<VwpProtocol.HistItem>) {
                        histItems = items
                        histLatch.countDown()
                    }
                }
            )

            cli.connect(goodCfg)
            assertTrue("Client did not authenticate", readyLatch.await(4, TimeUnit.SECONDS))

            // Generate 300 ms of 440 Hz PCM16 voice tone
            val voice = ShortArray(4800) { i ->
                (0.35 * 32767.0 * sin(2.0 * Math.PI * 440.0 * i / 16000.0)).toInt().toShort()
            }

            // 4a. Normal dictation with trailing "send it" -> autoSubmit == true!
            assertTrue(cli.startSession(goodCfg, "chat") > 0)
            cli.feedPcm(voice, voice.size)
            assertTrue(cli.stopSession())
            assertTrue("Timed out waiting for FINAL", finalLatch.await(4, TimeUnit.SECONDS))
            assertNotNull(gotFinal)
            assertTrue(gotFinal!!.autoSubmit)
            assertEquals("Hello from Android", gotFinal!!.finalText)

            // 4b. Remote Voice Edit
            assertTrue(cli.startSession(goodCfg, "chat", editSelection = "hey bro") > 0)
            cli.feedPcm(voice, voice.size)
            assertTrue(cli.stopSession())
            assertTrue("Timed out waiting for EDIT FINAL", editLatch.await(4, TimeUnit.SECONDS))
            assertEquals("edit", gotEdit!!.historyTag)
            assertEquals("Rewritten by C17 server.", gotEdit!!.finalText)

            // 4c. Remote Language toggle (en -> tr)
            assertTrue(cli.sendLangToggle())
            assertTrue("Timed out waiting for LANG SYNC", langLatch.await(3, TimeUnit.SECONDS))
            assertEquals("tr", syncedLang)

            // 4d. Remote History Delta Sync
            assertTrue(cli.requestHistory(0L, 10))
            assertTrue("Timed out waiting for HIST_DATA", histLatch.await(3, TimeUnit.SECONDS))
            assertTrue("Expected >= 2 synced history items, got ${histItems.size}", histItems.size >= 2)

            cli.close()
        } finally {
            proc.destroyForcibly()
        }
    }
}
