package dev.rosie.android.net

import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.max

/**
 * Persistent warm TLS 1.3 binary WebSocket client speaking VWP1 to any Rosie desktop server.
 * Zero JSON on the wire, constant-time SHA-256 cert pinning, automatic reconnect, live RTT tracking.
 */
class RosieClient(
    private val deviceName: String = "rosie-android",
    private val listener: Listener? = null,
) {
    interface Listener {
        fun onStateChanged(connected: Boolean, hello: VwpProtocol.HelloMsg?, rttMs: Double, error: String?) {}
        fun onPreview(msg: VwpProtocol.PreviewMsg) {}
        fun onStage(msg: VwpProtocol.StageMsg) {}
        fun onDelta(partialText: String) {}
        fun onFinal(msg: VwpProtocol.FinalMsg) {}
        fun onLangSync(lang: String) {}
        fun onHistory(items: List<VwpProtocol.HistItem>) {}
        fun onError(code: Int, message: String) {}
    }

    data class ProbeResult(
        val ok: Boolean,
        val rttMs: Double = 0.0,
        val tlsVersion: String = "",
        val serverModel: String = "",
        val serverLang: String = "",
        val error: String = "",
    )

    private val lock = Any()
    private val seqGen = AtomicInteger(0)
    private val closed = AtomicBoolean(false)

    @Volatile private var cfg: RosieConfigData? = null
    @Volatile private var httpClient: OkHttpClient? = null
    @Volatile private var ws: WebSocket? = null
    @Volatile var authenticated: Boolean = false
        private set
    @Volatile var lastHello: VwpProtocol.HelloMsg? = null
        private set
    @Volatile var rttMs: Double = 0.0
        private set
    @Volatile var tlsVersion: String = ""
        private set
    @Volatile var lastError: String = ""
        private set

    private var activeSessionSeq: Int = 0
    private var encoder: RosieAudioEncoder? = null
    private var accum = ShortArray(RosieAudioEncoder.FRAME_SAMPLES)
    private var accumLen = 0
    private var reconnectThread: Thread? = null

    fun connect(config: RosieConfigData) {
        synchronized(lock) {
            closed.set(false)
            cfg = config
            disconnectInternal(clearCfg = false)
            if (!config.isConfigured) {
                lastError = "Server not paired"
                listener?.onStateChanged(false, null, 0.0, lastError)
                return
            }
            openSocketLocked(config)
        }
    }

    private fun openSocketLocked(config: RosieConfigData) {
        try {
            val client = RosieTlsPinning.buildPinnedClient(config.certPin)
            httpClient = client
            val url = "https://${config.host}:${config.port}/v1"
            val req = Request.Builder().url(url).build()
            ws = client.newWebSocket(req, WsCallbacks(config))
        } catch (t: Throwable) {
            lastError = t.message ?: "TLS init failed"
            listener?.onStateChanged(false, null, 0.0, lastError)
        }
    }

    private inner class WsCallbacks(private val targetCfg: RosieConfigData) : WebSocketListener() {
        override fun onOpen(webSocket: WebSocket, response: Response) {
            tlsVersion = response.handshake?.tlsVersion?.javaName ?: "TLSv1.3"
            val authFrame = VwpProtocol.encodeAuth(seqGen.incrementAndGet(), targetCfg.token, deviceName)
            webSocket.send(authFrame.toByteString())
            sendPing(webSocket)
        }

        override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
            handleBinary(bytes.toByteArray())
        }

        override fun onClosing(webSocket: WebSocket, code: Int, reason: String) {
            webSocket.close(1000, null)
        }

        override fun onClosed(webSocket: WebSocket, code: Int, reason: String) {
            handleDrop(webSocket, if (reason.isNotBlank()) reason else "Disconnected")
        }

        override fun onFailure(webSocket: WebSocket, t: Throwable, response: Response?) {
            val msg = t.message ?: t.javaClass.simpleName
            handleDrop(webSocket, msg)
        }
    }

    private fun handleDrop(failedWs: WebSocket, reason: String) {
        var shouldSchedule = false
        synchronized(lock) {
            if (ws !== failedWs) return
            ws = null
            authenticated = false
            encoder?.close()
            encoder = null
            accumLen = 0
            lastError = reason
            shouldSchedule = !closed.get() && (cfg?.isConfigured == true)
        }
        listener?.onStateChanged(false, null, 0.0, reason)
        if (shouldSchedule) scheduleReconnect()
    }

    private fun scheduleReconnect() {
        synchronized(lock) {
            if (reconnectThread?.isAlive == true || closed.get()) return
            reconnectThread = Thread {
                try {
                    Thread.sleep(1500)
                } catch (_: InterruptedException) {
                    return@Thread
                }
                synchronized(lock) {
                    val c = cfg
                    if (!closed.get() && ws == null && c != null && c.isConfigured) {
                        openSocketLocked(c)
                    }
                }
            }.apply { isDaemon = true; start() }
        }
    }

    private fun handleBinary(frame: ByteArray) {
        val hdr = VwpProtocol.decodeHeader(frame) ?: return
        when (hdr.type) {
            VwpProtocol.MSG_HELLO -> {
                val hm = VwpProtocol.decodeHello(frame) ?: return
                if (hm.status != VwpProtocol.AUTH_OK) {
                    lastError = if (hm.status == VwpProtocol.AUTH_BAD_TOKEN) {
                        "Authentication failed (bad token)"
                    } else {
                        "Server rejected connection (${hm.status})"
                    }
                    ws?.close(1008, lastError)
                    listener?.onStateChanged(false, hm, 0.0, lastError)
                    return
                }
                authenticated = true
                lastHello = hm
                lastError = ""
                listener?.onStateChanged(true, hm, rttMs, null)
            }

            VwpProtocol.MSG_PONG -> {
                val pm = VwpProtocol.decodePong(frame) ?: return
                val dtUs = (System.nanoTime() / 1000L) - pm.clientUs
                if (dtUs in 0L..60_000_000L) {
                    rttMs = dtUs / 1000.0
                }
            }

            VwpProtocol.MSG_PREVIEW -> {
                VwpProtocol.decodePreview(frame)?.let { listener?.onPreview(it) }
            }

            VwpProtocol.MSG_STAGE -> {
                VwpProtocol.decodeStage(frame)?.let { listener?.onStage(it) }
            }

            VwpProtocol.MSG_DELTA -> {
                val txt = VwpProtocol.decodeDelta(frame)
                if (txt.isNotEmpty()) listener?.onDelta(txt)
            }

            VwpProtocol.MSG_FINAL -> {
                VwpProtocol.decodeFinal(hdr.flags, frame)?.let { listener?.onFinal(it) }
            }

            VwpProtocol.MSG_LANG -> {
                VwpProtocol.decodeLang(frame)?.let {
                    if (it.lang.isNotEmpty()) listener?.onLangSync(it.lang)
                }
            }

            VwpProtocol.MSG_HIST_DATA -> {
                VwpProtocol.decodeHistData(frame)?.let { listener?.onHistory(it) }
            }

            VwpProtocol.MSG_ERROR -> {
                VwpProtocol.decodeError(frame)?.let {
                    lastError = it.message
                    listener?.onError(it.code, it.message)
                }
            }
        }
    }

    fun startSession(
        config: RosieConfigData,
        appProfile: String,
        editSelection: String? = null,
        cursorContext: String? = null,
        desktopMic: Boolean = false,
        submitArmed: Boolean = false,
    ): Int {
        val socket: WebSocket
        val seq: Int
        val negotiated: Int
        synchronized(lock) {
            val curWs = ws
            if (!authenticated || curWs == null) return 0
            socket = curWs
            encoder?.close()
            val caps = lastHello?.caps ?: VwpProtocol.CAP_PCM16
            val wanted = RosieAudioEncoder.negotiateCodec(config.codecPref, config.host, caps)
            val enc = RosieAudioEncoder(wanted)
            encoder = enc
            negotiated = enc.activeCodec
            accumLen = 0
            seq = seqGen.incrementAndGet()
            activeSessionSeq = seq
        }

        val startFrame = VwpProtocol.encodeStart(
            seq,
            VwpProtocol.StartParams(
                codec = negotiated,
                cleanupMode = config.cleanupMode,
                previewEnabled = config.previewEnabled,
                commandsEnabled = config.commandsEnabled,
                sampleRate = RosieAudioEncoder.SAMPLE_RATE,
                lang = config.lang,
                appProfile = appProfile,
                editSelection = editSelection,
                cursorContext = cursorContext,
                desktopMic = desktopMic,
                submitArmed = submitArmed,
                trailingSpace = config.trailingSpace,
                trailingSend = config.trailingSend,
            )
        )
        return if (socket.send(startFrame.toByteString())) seq else 0
    }

    fun feedPcm(samples: ShortArray, count: Int) {
        if (count <= 0) return
        var pos = 0
        while (pos < count) {
            var frameToEncode: ShortArray? = null
            synchronized(lock) {
                if (encoder == null || ws == null) return
                val need = RosieAudioEncoder.FRAME_SAMPLES - accumLen
                val take = minOf(count - pos, need)
                System.arraycopy(samples, pos, accum, accumLen, take)
                accumLen += take
                pos += take
                if (accumLen == RosieAudioEncoder.FRAME_SAMPLES) {
                    frameToEncode = accum.copyOf()
                    accumLen = 0
                }
            }
            val frame = frameToEncode ?: continue
            sendEncodedFrame(frame)
        }
    }

    private fun sendEncodedFrame(frame: ShortArray) {
        val enc: RosieAudioEncoder
        val socket: WebSocket
        val seq: Int
        synchronized(lock) {
            enc = encoder ?: return
            socket = ws ?: return
            seq = activeSessionSeq
        }
        enc.encodeFrame(frame, frame.size) { pkt ->
            val bin = VwpProtocol.encodeAudio(seq, pkt)
            socket.send(bin.toByteString())
        }
    }

    fun stopSession(submitArmed: Boolean = false, isPaused: Boolean = false): Boolean {
        var tail: ShortArray? = null
        val socket: WebSocket?
        val seq: Int
        synchronized(lock) {
            socket = ws
            seq = activeSessionSeq
            if (accumLen > 0) {
                tail = ShortArray(RosieAudioEncoder.FRAME_SAMPLES)
                System.arraycopy(accum, 0, tail!!, 0, accumLen)
                accumLen = 0
            }
        }
        tail?.let { sendEncodedFrame(it) }
        synchronized(lock) {
            encoder?.close()
            encoder = null
        }
        val frame = VwpProtocol.encodeStop(seq, submitArmed, isPaused)
        return socket?.send(frame.toByteString()) == true
    }

    fun cancelSession(): Boolean {
        val socket: WebSocket?
        val seq: Int
        synchronized(lock) {
            socket = ws
            seq = activeSessionSeq
            accumLen = 0
            encoder?.close()
            encoder = null
        }
        val frame = VwpProtocol.encodeCancel(seq)
        return socket?.send(frame.toByteString()) == true
    }

    fun sendLangToggle(): Boolean {
        val frame = VwpProtocol.encodeLang(seqGen.incrementAndGet(), VwpProtocol.LANG_TOGGLE)
        return ws?.send(frame.toByteString()) == true
    }

    fun sendLangSet(lang: String): Boolean {
        val frame = VwpProtocol.encodeLang(seqGen.incrementAndGet(), VwpProtocol.LANG_SET, lang)
        return ws?.send(frame.toByteString()) == true
    }

    fun requestHistory(sinceTs: Long = 0L, limit: Int = 25): Boolean {
        val frame = VwpProtocol.encodeHistReq(seqGen.incrementAndGet(), sinceTs, limit)
        return ws?.send(frame.toByteString()) == true
    }

    fun ping(): Boolean = sendPing(ws)

    private fun sendPing(socket: WebSocket?): Boolean {
        if (socket == null) return false
        val frame = VwpProtocol.encodePing(seqGen.incrementAndGet(), System.nanoTime() / 1000L)
        return socket.send(frame.toByteString())
    }

    private fun disconnectInternal(clearCfg: Boolean) {
        ws?.close(1000, "client closing")
        ws = null
        authenticated = false
        encoder?.close()
        encoder = null
        accumLen = 0
        httpClient?.dispatcher?.executorService?.shutdown()
        httpClient?.connectionPool?.evictAll()
        httpClient = null
        if (clearCfg) cfg = null
    }

    fun close() {
        synchronized(lock) {
            closed.set(true)
            reconnectThread?.interrupt()
            reconnectThread = null
            disconnectInternal(clearCfg = true)
        }
    }

    companion object {
        /**
         * Fast synchronous one-shot TLS 1.3 + SHA-256 cert-pin + AUTH + PING probe.
         */
        fun probe(config: RosieConfigData, timeoutMs: Long = 3000L): ProbeResult {
            if (!config.isConfigured) {
                return ProbeResult(ok = false, error = "Server not configured")
            }
            val latch = CountDownLatch(1)
            var result = ProbeResult(ok = false, error = "Timed out")
            var probeClient: RosieClient? = null
            val t0 = System.nanoTime()
            probeClient = RosieClient(
                deviceName = "rosie-android-probe",
                listener = object : Listener {
                    override fun onStateChanged(
                        connected: Boolean,
                        hello: VwpProtocol.HelloMsg?,
                        rttMs: Double,
                        error: String?,
                    ) {
                        if (connected && hello != null) {
                            val measured = max(rttMs, (System.nanoTime() - t0) / 1_000_000.0)
                            result = ProbeResult(
                                ok = true,
                                rttMs = measured,
                                tlsVersion = probeClient?.tlsVersion ?: "TLSv1.3",
                                serverModel = hello.model,
                                serverLang = hello.activeLang,
                            )
                        } else {
                            result = ProbeResult(ok = false, error = error ?: "Connection failed")
                        }
                        latch.countDown()
                    }
                }
            )
            probeClient.connect(config)
            latch.await(timeoutMs, TimeUnit.MILLISECONDS)
            val measuredRtt = probeClient.rttMs
            if (result.ok && measuredRtt > 0.0) {
                result = result.copy(rttMs = measuredRtt)
            }
            probeClient.close()
            return result
        }
    }
}
