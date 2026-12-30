package dev.rosie.android.net

import org.junit.Assert.assertArrayEquals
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
                incognito = true,
                desktopMic = true,
            )
        )
        val sh = VwpProtocol.decodeHeader(start)!!
        assertEquals(VwpProtocol.MSG_START, sh.type)
        assertTrue((sh.flags and VwpProtocol.FLAG_EDIT) != 0)
        assertTrue((sh.flags and VwpProtocol.FLAG_TRAILING_SEND) != 0)
        assertTrue((sh.flags and VwpProtocol.FLAG_INCOGNITO) != 0)
        assertTrue((sh.flags and VwpProtocol.FLAG_DESKTOP_MIC) != 0)

        // Truncated/corrupt buffers must fail safely (return null, never throw)
        assertNull(VwpProtocol.decodeHeader(ByteArray(3)))
        assertNull(VwpProtocol.decodeHello(ByteArray(10)))
        assertNull(VwpProtocol.decodeFinal(0, ByteArray(8)))
        assertNull(VwpProtocol.decodeChatResp(ByteArray(9)))
        assertNull(VwpProtocol.decodeAgentSnap(ByteArray(9)))
        assertNull(VwpProtocol.decodeTtsAudio(ByteArray(10)))
        assertNull(VwpProtocol.decodeApprovalReq(ByteArray(9)))
        assertNull(VwpProtocol.decodeVaultResp(ByteArray(9)))
        assertNull(VwpProtocol.decodeVaultBlobReq(ByteArray(12)))
        assertNull(VwpProtocol.decodeVaultBlobResp(ByteArray(12)))
    }

    @Test
    fun vwp12ExtendedFramesRoundTripByteExact() {
        // 1. HELLO with all VWP1.2 capabilities
        val allCaps = VwpProtocol.CAP_PCM16 or VwpProtocol.CAP_OPUS or VwpProtocol.CAP_EDIT or
            VwpProtocol.CAP_HIST or VwpProtocol.CAP_LLM or VwpProtocol.CAP_TTS or
            VwpProtocol.CAP_AGENT or VwpProtocol.CAP_CHAT
        val helloBytes = VwpProtocol.encodeHello(
            1,
            VwpProtocol.HelloMsg(VwpProtocol.AUTH_OK, allCaps, VwpProtocol.CLEANUP_POLISHED, "gemma4:e4b", "en", "tr", "tr"),
        )
        val hello = VwpProtocol.decodeHello(helloBytes)!!
        assertEquals(allCaps, hello.caps)
        assertTrue(hello.hasCap(VwpProtocol.CAP_CHAT))
        assertTrue(hello.hasCap(VwpProtocol.CAP_AGENT))
        assertTrue(hello.hasCap(VwpProtocol.CAP_TTS))
        assertEquals("gemma4:e4b", hello.model)
        assertEquals("tr", hello.activeLang)

        // 2. CHAT_REQ / CHAT_RESP / CHAT_SNAP
        val chatReq = VwpProtocol.decodeChatReq(
            VwpProtocol.encodeChatReq(10, VwpProtocol.ChatReqMsg(101, VwpProtocol.CHAT_OP_TURN, "en", "Turn on studio lights"))
        )!!
        assertEquals(101, chatReq.reqId)
        assertEquals(VwpProtocol.CHAT_OP_TURN, chatReq.op)
        assertEquals("Turn on studio lights", chatReq.text)

        val chatResp = VwpProtocol.decodeChatResp(
            VwpProtocol.encodeChatResp(
                11,
                VwpProtocol.ChatRespMsg(101, ok = true, endChat = false, lookCursor = true, say = "Lights on.", task = "iot:studio", steer = ""),
            )
        )!!
        assertTrue(chatResp.ok)
        assertFalse(chatResp.endChat)
        assertTrue(chatResp.lookCursor)
        assertEquals("Lights on.", chatResp.say)
        assertEquals("iot:studio", chatResp.task)

        val chatSnap = VwpProtocol.decodeChatSnap(
            VwpProtocol.encodeChatSnap(
                12,
                VwpProtocol.ChatSnapMsg(true, VwpProtocol.CHAT_PHASE_SPEAKING, true, 9, 4, "hi", "hello!", "sync"),
            )
        )!!
        assertTrue(chatSnap.active)
        assertEquals(VwpProtocol.CHAT_PHASE_SPEAKING, chatSnap.phase)
        assertEquals(4, chatSnap.turnCount)
        assertEquals("hello!", chatSnap.lastRosie)

        // 3. AGENT_CMD / AGENT_SNAP
        val acmd = VwpProtocol.decodeAgentCmd(VwpProtocol.encodeAgentCmd(13, 202, "steer", "Use dark mode"))!!
        assertEquals(202, acmd.reqId)
        assertEquals("steer", acmd.cmd)
        assertEquals("Use dark mode", acmd.arg)

        val asnap = VwpProtocol.decodeAgentSnap(
            VwpProtocol.encodeAgentSnap(
                14,
                VwpProtocol.AgentSnapMsg(VwpProtocol.AGENT_RUNNING, VwpProtocol.APHASE_ACTING, 3, 20, "desktop", "Opening Notes", "", "Step 3"),
            )
        )!!
        assertEquals(VwpProtocol.AGENT_RUNNING, asnap.state)
        assertEquals(3, asnap.step)
        assertEquals(20, asnap.maxSteps)
        assertEquals("Opening Notes", asnap.statusLine)

        // 4. TTS_REQ / TTS_AUDIO
        val ttsReq = VwpProtocol.decodeTtsReq(
            VwpProtocol.encodeTtsReq(15, VwpProtocol.TtsReqMsg(303, 108, "en", "F1", "Good morning"))
        )!!
        assertEquals(108, ttsReq.speedX100)
        assertEquals("F1", ttsReq.voice)
        assertEquals("Good morning", ttsReq.text)

        val pcmSample = byteArrayOf(0x01, 0x02, 0x03, 0x04)
        val ttsAudio = VwpProtocol.decodeTtsAudio(
            VwpProtocol.encodeTtsAudio(16, VwpProtocol.TtsAudioMsg(303, true, VwpProtocol.CODEC_PCM16, 24000, pcmSample))
        )!!
        assertTrue(ttsAudio.ok)
        assertEquals(24000, ttsAudio.sampleRate)
        assertArrayEquals(pcmSample, ttsAudio.audioBytes)

        // 5. VAULT_QUERY / VAULT_RESP
        val vq = VwpProtocol.decodeVaultQuery(VwpProtocol.encodeVaultQuery(17, VwpProtocol.VaultQueryMsg(404, "tax receipt")))!!
        assertEquals("tax receipt", vq.query)
        val vr = VwpProtocol.decodeVaultResp(VwpProtocol.encodeVaultResp(18, VwpProtocol.VaultRespMsg(404, true, "[owner/tax.md] Total 420")))!!
        assertTrue(vr.ok)
        assertEquals("[owner/tax.md] Total 420", vr.results)

        // 6. APPROVAL_REQ / APPROVAL_RESP
        val areq = VwpProtocol.decodeApprovalReq(
            VwpProtocol.encodeApprovalReq(19, VwpProtocol.ApprovalReqMsg(505, "iot_unlock", "Front Door", "Unlock entry door", "492817"))
        )!!
        assertEquals(505, areq.reqId)
        assertEquals("492817", areq.tier2Code)
        val aresp = VwpProtocol.decodeApprovalResp(
            VwpProtocol.encodeApprovalResp(20, VwpProtocol.ApprovalRespMsg(505, true, "492817"))
        )!!
        assertTrue(aresp.approved)
        assertEquals("492817", aresp.code)

        // 7. ORB_STATE / SPEAKER_CTX / SAT_HELLO / LLM_REQ+RESP
        val orb = VwpProtocol.decodeOrbState(VwpProtocol.encodeOrbState(21, VwpProtocol.OrbStateMsg(2, VwpProtocol.HALO_INCOGNITO, 80, 120, "Thinking")))!!
        assertEquals(VwpProtocol.HALO_INCOGNITO, orb.halo)
        assertEquals("Thinking", orb.caption)

        val spk = VwpProtocol.decodeSpeakerCtx(VwpProtocol.encodeSpeakerCtx(22, VwpProtocol.SpeakerCtxMsg("Polat", VwpProtocol.ROLE_OWNER, VwpProtocol.HALO_OWNER, false, "tr")))!!
        assertEquals("Polat", spk.speakerName)
        assertEquals(VwpProtocol.ROLE_OWNER, spk.role)

        val sat = VwpProtocol.decodeSatHello(VwpProtocol.encodeSatHello(23, VwpProtocol.SatHelloMsg("Studio", "android", VwpProtocol.SAT_CAP_MIC or VwpProtocol.SAT_CAP_SPEAKER, 1080, 2400)))!!
        assertEquals("Studio", sat.room)
        assertEquals(2400, sat.displayH)

        val llmReq = VwpProtocol.decodeLlmReq(VwpProtocol.encodeLlmReq(24, VwpProtocol.LlmReqMsg(606, 256, "sys", "usr", byteArrayOf(9, 8))))!!
        assertEquals(256, llmReq.maxTokens)
        assertArrayEquals(byteArrayOf(9, 8), llmReq.imageBytes)
        val llmResp = VwpProtocol.decodeLlmResp(VwpProtocol.encodeLlmResp(25, 606, true, "answer"))!!
        assertEquals("answer", llmResp.text)

        // 8. VAULT_BLOB_REQ / VAULT_BLOB_RESP (binary chunked upload & download)
        val blobBytes = byteArrayOf(0x50, 0x4B, 0x03, 0x04, 0x11, 0x22, 0x33)
        val breq = VwpProtocol.decodeVaultBlobReq(
            VwpProtocol.encodeVaultBlobReq(
                26,
                VwpProtocol.VaultBlobReqMsg(
                    reqId = 707,
                    op = VwpProtocol.VBLOB_PUT_CHUNK,
                    offset = 65536L,
                    totalSize = 131072L,
                    metaJson = "{\"upload_id\":\"up_abc123\"}",
                    data = blobBytes,
                ),
            ),
        )!!
        assertEquals(707, breq.reqId)
        assertEquals(VwpProtocol.VBLOB_PUT_CHUNK, breq.op)
        assertEquals(65536L, breq.offset)
        assertEquals(131072L, breq.totalSize)
        assertEquals("{\"upload_id\":\"up_abc123\"}", breq.metaJson)
        assertArrayEquals(blobBytes, breq.data)

        val bresp = VwpProtocol.decodeVaultBlobResp(
            VwpProtocol.encodeVaultBlobResp(
                27,
                VwpProtocol.VaultBlobRespMsg(
                    reqId = 707,
                    op = VwpProtocol.VBLOB_GET_CHUNK,
                    ok = true,
                    offset = 7L,
                    totalSize = 7L,
                    metaJson = "{\"eof\":true}",
                    data = blobBytes,
                ),
            ),
        )!!
        assertEquals(707, bresp.reqId)
        assertEquals(VwpProtocol.VBLOB_GET_CHUNK, bresp.op)
        assertTrue(bresp.ok)
        assertEquals(7L, bresp.offset)
        assertEquals(7L, bresp.totalSize)
        assertEquals("{\"eof\":true}", bresp.metaJson)
        assertArrayEquals(blobBytes, bresp.data)
    }

    @Test
    fun clientDispatchesAllVwp12ServerFramesToListeners() {
        var gotChat: VwpProtocol.ChatRespMsg? = null
        var gotAgent: VwpProtocol.AgentSnapMsg? = null
        var gotTts: VwpProtocol.TtsAudioMsg? = null
        var gotVault: VwpProtocol.VaultRespMsg? = null
        var gotApproval: VwpProtocol.ApprovalReqMsg? = null
        var gotSpeaker: VwpProtocol.SpeakerCtxMsg? = null
        var gotOrb: VwpProtocol.OrbStateMsg? = null
        var gotBlob: VwpProtocol.VaultBlobRespMsg? = null

        val client = RosieClient(
            deviceName = "test-dispatch",
            listener = object : RosieClient.Listener {
                override fun onChatResp(msg: VwpProtocol.ChatRespMsg) { gotChat = msg }
                override fun onAgentSnap(msg: VwpProtocol.AgentSnapMsg) { gotAgent = msg }
                override fun onTtsAudio(msg: VwpProtocol.TtsAudioMsg) { gotTts = msg }
                override fun onVaultResp(msg: VwpProtocol.VaultRespMsg) { gotVault = msg }
                override fun onVaultBlobResp(msg: VwpProtocol.VaultBlobRespMsg) { gotBlob = msg }
                override fun onApprovalReq(msg: VwpProtocol.ApprovalReqMsg) { gotApproval = msg }
                override fun onSpeakerCtx(msg: VwpProtocol.SpeakerCtxMsg) { gotSpeaker = msg }
                override fun onOrbState(msg: VwpProtocol.OrbStateMsg) { gotOrb = msg }
            },
        )

        client.dispatchBinaryFrame(VwpProtocol.encodeChatResp(1, VwpProtocol.ChatRespMsg(1, true, say = "Hello from Rosie")))
        client.dispatchBinaryFrame(VwpProtocol.encodeAgentSnap(2, VwpProtocol.AgentSnapMsg(VwpProtocol.AGENT_PAUSED, statusLine = "Paused")))
        client.dispatchBinaryFrame(VwpProtocol.encodeTtsAudio(3, VwpProtocol.TtsAudioMsg(2, true, VwpProtocol.CODEC_PCM16, 24000, byteArrayOf(1, 2))))
        client.dispatchBinaryFrame(VwpProtocol.encodeVaultResp(4, VwpProtocol.VaultRespMsg(3, true, "[owner/plan.md] Ship v2")))
        client.dispatchBinaryFrame(VwpProtocol.encodeApprovalReq(5, VwpProtocol.ApprovalReqMsg(4, "exec", "rm", "Confirm", "123456")))
        client.dispatchBinaryFrame(VwpProtocol.encodeSpeakerCtx(6, VwpProtocol.SpeakerCtxMsg("Polat", VwpProtocol.ROLE_OWNER, VwpProtocol.HALO_OWNER, false, "en")))
        client.dispatchBinaryFrame(VwpProtocol.encodeOrbState(7, VwpProtocol.OrbStateMsg(1, VwpProtocol.HALO_OWNER, 40, 10, "Listening")))
        client.dispatchBinaryFrame(
            VwpProtocol.encodeVaultBlobResp(
                8,
                VwpProtocol.VaultBlobRespMsg(9, VwpProtocol.VBLOB_PUT_COMMIT, true, 1024L, 1024L, "{\"file_id\":\"vf_42\"}"),
            ),
        )

        assertEquals("Hello from Rosie", gotChat?.say)
        assertEquals(VwpProtocol.AGENT_PAUSED, gotAgent?.state)
        assertEquals(24000, gotTts?.sampleRate)
        assertEquals("[owner/plan.md] Ship v2", gotVault?.results)
        assertEquals("123456", gotApproval?.tier2Code)
        assertEquals("Polat", gotSpeaker?.speakerName)
        assertEquals("Listening", gotOrb?.caption)
        assertEquals(VwpProtocol.VBLOB_PUT_COMMIT, gotBlob?.op)
        assertEquals("{\"file_id\":\"vf_42\"}", gotBlob?.metaJson)
        client.close()
    }

    @Test
    fun pairUriParsingHandlesAnyDestinationAndRejectsInvalid() {
        val lan = RosiePairUri.parse("  \"rosie://192.168.1.110:7878?t=abc&fp=012345\" \n")
        assertNotNull(lan)
        assertEquals("192.168.1.110", lan!!.host)
        assertEquals(7878, lan.port)
        assertEquals("abc", lan.token)
        assertEquals("012345", lan.certPin)
        assertTrue(RosiePairUri.isLanOrLocalHost(lan.host))

        val wan = RosiePairUri.parse("rosie://desktop.tail999.ts.net:8443?t=secret&fp=deadbeef")
        assertNotNull(wan)
        assertEquals("desktop.tail999.ts.net", wan!!.host)
        assertEquals(8443, wan.port)
        assertFalse(RosiePairUri.isLanOrLocalHost(wan.host))

        assertNull(RosiePairUri.parse("https://example.com"))
        assertNull(RosiePairUri.parse("rosie://10.0.0.1:99999?t=x"))
        assertNull(RosiePairUri.parse("rosie://10.0.0.1:7878?fp=onlypin"))
    }

    @Test
    fun codecNegotiationRespectsAutoAndExplicitOverrides() {
        val capsBoth = VwpProtocol.CAP_PCM16 or VwpProtocol.CAP_OPUS
        assertEquals(VwpProtocol.CODEC_PCM16, RosieAudioEncoder.negotiateCodec("auto", "192.168.1.5", capsBoth))
        assertEquals(VwpProtocol.CODEC_OPUS, RosieAudioEncoder.negotiateCodec("auto", "my-pc.ts.net", capsBoth))
        assertEquals(VwpProtocol.CODEC_OPUS, RosieAudioEncoder.negotiateCodec("opus", "192.168.1.5", capsBoth))
        assertEquals(VwpProtocol.CODEC_PCM16, RosieAudioEncoder.negotiateCodec("pcm16", "my-pc.ts.net", capsBoth))
    }

    @Test
    fun crossLanguageTls13E2eAgainstRealC17Server() {
        val srvBin = File(System.getProperty("rosie.test.server.bin") ?: "")
        if (!srvBin.isFile || !srvBin.canExecute()) {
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

            val goodCfg = RosieConfigData(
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
            val probeOk = RosieClient.probe(goodCfg, 4000L)
            assertTrue("Expected probe OK, got: ${probeOk.error}", probeOk.ok)
            assertEquals("TLSv1.3", probeOk.tlsVersion)
            assertEquals("gemma4:e4b", probeOk.serverModel)

            val badPinProbe = RosieClient.probe(goodCfg.copy(certPin = "0".repeat(64)), 2500L)
            assertFalse("Bad cert pin must be rejected", badPinProbe.ok)

            val badTokProbe = RosieClient.probe(goodCfg.copy(token = "wrong_token"), 2500L)
            assertFalse("Bad auth token must be rejected", badTokProbe.ok)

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

            val cli = RosieClient(
                deviceName = "android-junit",
                listener = object : RosieClient.Listener {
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

            val voice = ShortArray(4800) { i ->
                (0.35 * 32767.0 * sin(2.0 * Math.PI * 440.0 * i / 16000.0)).toInt().toShort()
            }

            assertTrue(cli.startSession(goodCfg, "chat") > 0)
            cli.feedPcm(voice, voice.size)
            assertTrue(cli.stopSession())
            assertTrue("Timed out waiting for FINAL", finalLatch.await(4, TimeUnit.SECONDS))
            assertNotNull(gotFinal)
            assertTrue(gotFinal!!.autoSubmit)
            assertEquals("Hello from Android", gotFinal!!.finalText)

            assertTrue(cli.startSession(goodCfg, "chat", editSelection = "hey bro") > 0)
            cli.feedPcm(voice, voice.size)
            assertTrue(cli.stopSession())
            assertTrue("Timed out waiting for EDIT FINAL", editLatch.await(4, TimeUnit.SECONDS))
            assertEquals("edit", gotEdit!!.historyTag)
            assertEquals("Rewritten by C17 server.", gotEdit!!.finalText)

            assertTrue(cli.sendLangToggle())
            assertTrue("Timed out waiting for LANG SYNC", langLatch.await(3, TimeUnit.SECONDS))
            assertEquals("tr", syncedLang)

            assertTrue(cli.requestHistory(0L, 10))
            assertTrue("Timed out waiting for HIST_DATA", histLatch.await(3, TimeUnit.SECONDS))
            assertTrue("Expected >= 2 synced history items, got ${histItems.size}", histItems.size >= 2)

            cli.close()
        } finally {
            proc.destroyForcibly()
        }
    }
}
