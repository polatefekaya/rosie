package dev.rosie.android.net

import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.Response
import okhttp3.WebSocket
import okhttp3.WebSocketListener
import okio.ByteString
import okio.ByteString.Companion.toByteString
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.atomic.AtomicInteger
import kotlin.math.max
import kotlin.math.min

/**
 * Persistent warm TLS 1.3 binary WebSocket client speaking VWP1.2 to any Rosie desktop server.
 * Zero JSON on the wire, constant-time SHA-256 cert pinning, exponential-backoff auto-reconnect,
 * live RTT tracking, and full Chat / Agent / TTS / Vault / Approval / Orb / Speaker frame support.
 */
class RosieClient(
    private val deviceName: String = "rosie-android",
    listener: Listener? = null,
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
        fun onLlmResp(msg: VwpProtocol.LlmRespMsg) {}
        fun onTtsAudio(msg: VwpProtocol.TtsAudioMsg) {}
        fun onAgentSnap(msg: VwpProtocol.AgentSnapMsg) {}
        fun onChatResp(msg: VwpProtocol.ChatRespMsg) {}
        fun onChatSnap(msg: VwpProtocol.ChatSnapMsg) {}
        fun onSpeakerCtx(msg: VwpProtocol.SpeakerCtxMsg) {}
        fun onOrbState(msg: VwpProtocol.OrbStateMsg) {}
        fun onApprovalReq(msg: VwpProtocol.ApprovalReqMsg) {}
        fun onVaultResp(msg: VwpProtocol.VaultRespMsg) {}
        fun onVaultBlobResp(msg: VwpProtocol.VaultBlobRespMsg) {}
        fun onScreenFrame(msg: VwpProtocol.ScreenFrameMsg) {}
        fun onScreenWindows(items: List<VwpProtocol.ScreenWindowItem>) {}
        fun onMediaSetup(msg: VwpProtocol.MediaSetupMsg) {}
        fun onScreenAudio(msg: VwpProtocol.ScreenAudioMsg) {}
        fun onClipboard(msg: VwpProtocol.ClipboardMsg) {}
    }

    data class ProbeResult(
        val ok: Boolean,
        val rttMs: Double = 0.0,
        val tlsVersion: String = "",
        val serverModel: String = "",
        val serverLang: String = "",
        val serverCaps: Int = 0,
        val error: String = "",
    )

    private val lock = Any()
    private val listeners = CopyOnWriteArrayList<Listener>()
    private val seqGen = AtomicInteger(0)
    private val reqIdGen = AtomicInteger(100)
    private val connEpoch = java.util.concurrent.atomic.AtomicLong(0L)
    private val closed = AtomicBoolean(false)

    val connectionEpoch: Long get() = connEpoch.get()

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
    private var pingThread: Thread? = null
    private var reconnectAttempt: Int = 0

    init {
        if (listener != null) listeners.add(listener)
    }

    fun addListener(l: Listener) {
        listeners.addIfAbsent(l)
    }

    fun removeListener(l: Listener) {
        listeners.remove(l)
    }

    fun connect(config: RosieConfigData) {
        var wasAuth = false
        synchronized(lock) {
            closed.set(false)
            cfg = config
            reconnectAttempt = 0
            wasAuth = authenticated
            disconnectInternal(clearCfg = false)
            if (!config.isConfigured) {
                lastError = "Server not paired"
                notifyState(false, null, 0.0, lastError)
                return
            }
        }
        if (wasAuth) {
            notifyState(false, null, 0.0, "Reconnecting…")
        }
        synchronized(lock) {
            if (!closed.get() && cfg != null && cfg!!.isConfigured) {
                openSocketLocked(cfg!!)
            }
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
            notifyState(false, null, 0.0, lastError)
        }
    }

    private fun notifyState(connected: Boolean, hello: VwpProtocol.HelloMsg?, rtt: Double, err: String?) {
        for (l in listeners) l.onStateChanged(connected, hello, rtt, err)
    }

    private inner class WsCallbacks(private val targetCfg: RosieConfigData) : WebSocketListener() {
        override fun onOpen(webSocket: WebSocket, response: Response) {
            tlsVersion = response.handshake?.tlsVersion?.javaName ?: "TLSv1.3"
            val authFrame = VwpProtocol.encodeAuth(seqGen.incrementAndGet(), targetCfg.token, deviceName)
            webSocket.send(authFrame.toByteString())
            sendPing(webSocket)
        }

        override fun onMessage(webSocket: WebSocket, bytes: ByteString) {
            dispatchBinaryFrame(bytes.toByteArray())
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
            pingThread?.interrupt()
            pingThread = null
            shouldSchedule = !closed.get() && (cfg?.isConfigured == true)
        }
        notifyState(false, null, 0.0, reason)
        if (shouldSchedule) scheduleReconnect()
    }

    private fun scheduleReconnect() {
        synchronized(lock) {
            if (reconnectThread?.isAlive == true || closed.get()) return
            val attempt = reconnectAttempt++
            val backoffMs = min(15_000L, (1200L * (1L shl min(attempt, 4))))
            reconnectThread = Thread {
                try {
                    Thread.sleep(backoffMs)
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

    @Volatile private var lastRxMs: Long = 0L

    private fun startKeepaliveLocked() {
        pingThread?.interrupt()
        lastRxMs = System.nanoTime() / 1_000_000L
        pingThread = Thread {
            while (!closed.get() && authenticated) {
                try {
                    Thread.sleep(20_000L)
                } catch (_: InterruptedException) {
                    return@Thread
                }
                val curWs = ws
                val nowMs = System.nanoTime() / 1_000_000L
                if (authenticated && curWs != null) {
                    if (lastRxMs > 0L && (nowMs - lastRxMs) > 45_000L) {
                        curWs.cancel()
                        handleDrop(curWs, "Connection timed out (reconnecting)")
                        return@Thread
                    }
                    sendPing(curWs)
                }
            }
        }.apply { isDaemon = true; start() }
    }

    /**
     * Immediately probes an existing TLS WebSocket on app foreground resume. If Android Doze
     * left the socket half-open (no PONG/frame within `timeoutMs`), cancels the zombie socket
     * and reconnects cleanly with zero backoff so the user never has to force-close the app!
     */
    fun verifyAliveOrReconnect(config: RosieConfigData, timeoutMs: Long = 1200L) {
        val curWs: WebSocket?
        val wasAuth: Boolean
        synchronized(lock) {
            curWs = ws
            wasAuth = authenticated
        }
        if (curWs == null || !wasAuth) {
            connect(config)
            return
        }
        val beforeRx = lastRxMs
        if (!sendPing(curWs)) {
            connect(config)
            return
        }
        Thread {
            try {
                Thread.sleep(timeoutMs)
            } catch (_: InterruptedException) {
                return@Thread
            }
            if (!closed.get() && ws === curWs && lastRxMs == beforeRx) {
                curWs.cancel()
                connect(config)
            }
        }.apply { isDaemon = true; start() }
    }

    /**
     * Decodes and dispatches a single raw VWP1.2 binary frame to registered listeners.
     * Exposed as `internal` so unit tests can verify every frame dispatch cleanly.
     */
    internal fun dispatchBinaryFrame(frame: ByteArray) {
        lastRxMs = System.nanoTime() / 1_000_000L
        val hdr = VwpProtocol.decodeHeader(frame) ?: return
        when (hdr.type) {
            VwpProtocol.MSG_HELLO -> {
                val hm = VwpProtocol.decodeHello(frame) ?: return
                if (hm.status != VwpProtocol.AUTH_OK) {
                    lastError = when (hm.status) {
                        VwpProtocol.AUTH_BAD_TOKEN -> "Authentication failed (bad token)"
                        VwpProtocol.AUTH_GAME_PAUSED -> "Desktop in Game Mode"
                        VwpProtocol.AUTH_BUSY -> "Server busy"
                        else -> "Server rejected connection (${hm.status})"
                    }
                    ws?.close(1008, lastError)
                    notifyState(false, hm, 0.0, lastError)
                    return
                }
                synchronized(lock) {
                    authenticated = true
                    connEpoch.incrementAndGet()
                    reconnectAttempt = 0
                    lastHello = hm
                    lastError = ""
                    if (ws != null) startKeepaliveLocked()
                }
                notifyState(true, hm, rttMs, null)
            }

            VwpProtocol.MSG_PONG -> {
                val pm = VwpProtocol.decodePong(frame) ?: return
                val dtUs = (System.nanoTime() / 1000L) - pm.clientUs
                if (dtUs in 0L..60_000_000L) {
                    rttMs = dtUs / 1000.0
                    if (authenticated) notifyState(true, lastHello, rttMs, null)
                }
            }

            VwpProtocol.MSG_PREVIEW -> {
                VwpProtocol.decodePreview(frame)?.let { msg -> for (l in listeners) l.onPreview(msg) }
            }

            VwpProtocol.MSG_STAGE -> {
                VwpProtocol.decodeStage(frame)?.let { msg -> for (l in listeners) l.onStage(msg) }
            }

            VwpProtocol.MSG_DELTA -> {
                val txt = VwpProtocol.decodeDelta(frame)
                if (txt.isNotEmpty()) for (l in listeners) l.onDelta(txt)
            }

            VwpProtocol.MSG_FINAL -> {
                VwpProtocol.decodeFinal(hdr.flags, frame)?.let { msg -> for (l in listeners) l.onFinal(msg) }
            }

            VwpProtocol.MSG_LANG -> {
                VwpProtocol.decodeLang(frame)?.let {
                    if (it.lang.isNotEmpty()) for (l in listeners) l.onLangSync(it.lang)
                }
            }

            VwpProtocol.MSG_HIST_DATA -> {
                VwpProtocol.decodeHistData(frame)?.let { items -> for (l in listeners) l.onHistory(items) }
            }

            VwpProtocol.MSG_ERROR -> {
                VwpProtocol.decodeError(frame)?.let { err ->
                    lastError = err.message
                    for (l in listeners) l.onError(err.code, err.message)
                }
            }

            VwpProtocol.MSG_LLM_RESP -> {
                VwpProtocol.decodeLlmResp(frame)?.let { msg -> for (l in listeners) l.onLlmResp(msg) }
            }

            VwpProtocol.MSG_TTS_AUDIO -> {
                VwpProtocol.decodeTtsAudio(frame)?.let { msg -> for (l in listeners) l.onTtsAudio(msg) }
            }

            VwpProtocol.MSG_AGENT_SNAP -> {
                VwpProtocol.decodeAgentSnap(frame)?.let { msg -> for (l in listeners) l.onAgentSnap(msg) }
            }

            VwpProtocol.MSG_CHAT_RESP -> {
                VwpProtocol.decodeChatResp(frame)?.let { msg -> for (l in listeners) l.onChatResp(msg) }
            }

            VwpProtocol.MSG_CHAT_SNAP -> {
                VwpProtocol.decodeChatSnap(frame)?.let { msg -> for (l in listeners) l.onChatSnap(msg) }
            }

            VwpProtocol.MSG_SPEAKER_CTX -> {
                VwpProtocol.decodeSpeakerCtx(frame)?.let { msg -> for (l in listeners) l.onSpeakerCtx(msg) }
            }

            VwpProtocol.MSG_ORB_STATE -> {
                VwpProtocol.decodeOrbState(frame)?.let { msg -> for (l in listeners) l.onOrbState(msg) }
            }

            VwpProtocol.MSG_APPROVAL_REQ -> {
                VwpProtocol.decodeApprovalReq(frame)?.let { msg -> for (l in listeners) l.onApprovalReq(msg) }
            }

            VwpProtocol.MSG_VAULT_RESP -> {
                VwpProtocol.decodeVaultResp(frame)?.let { msg -> for (l in listeners) l.onVaultResp(msg) }
            }

            VwpProtocol.MSG_VAULT_BLOB_RESP -> {
                VwpProtocol.decodeVaultBlobResp(frame)?.let { msg -> for (l in listeners) l.onVaultBlobResp(msg) }
            }

            VwpProtocol.MSG_SCREEN_FRAME -> {
                VwpProtocol.decodeScreenFrame(frame)?.let { msg -> for (l in listeners) l.onScreenFrame(msg) }
            }

            VwpProtocol.MSG_SCREEN_WINDOWS -> {
                VwpProtocol.decodeScreenWindows(frame)?.let { items -> for (l in listeners) l.onScreenWindows(items) }
            }

            VwpProtocol.MSG_MEDIA_SETUP -> {
                VwpProtocol.decodeMediaSetup(frame)?.let { msg -> for (l in listeners) l.onMediaSetup(msg) }
            }

            VwpProtocol.MSG_SCREEN_AUDIO -> {
                VwpProtocol.decodeScreenAudio(frame)?.let { msg -> for (l in listeners) l.onScreenAudio(msg) }
            }

            VwpProtocol.MSG_CLIPBOARD -> {
                VwpProtocol.decodeClipboard(frame)?.let { msg -> for (l in listeners) l.onClipboard(msg) }
            }
        }
    }

    private fun sendRaw(frame: ByteArray): Boolean = ws?.send(frame.toByteString()) == true

    fun startSession(
        config: RosieConfigData,
        appProfile: String,
        editSelection: String? = null,
        cursorContext: String? = null,
        desktopMic: Boolean = false,
        submitArmed: Boolean = false,
        incognito: Boolean = config.incognito,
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
                incognito = incognito,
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

    fun sendLangToggle(): Boolean =
        sendRaw(VwpProtocol.encodeLang(seqGen.incrementAndGet(), VwpProtocol.LANG_TOGGLE))

    fun sendLangSet(lang: String): Boolean =
        sendRaw(VwpProtocol.encodeLang(seqGen.incrementAndGet(), VwpProtocol.LANG_SET, lang))

    fun requestHistory(sinceTs: Long = 0L, limit: Int = 35): Boolean =
        sendRaw(VwpProtocol.encodeHistReq(seqGen.incrementAndGet(), sinceTs, limit))

    fun sendChatReq(op: Int, text: String = "", lang: String = "en"): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeChatReq(
            seqGen.incrementAndGet(),
            VwpProtocol.ChatReqMsg(reqId = id, op = op, lang = lang, text = text),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun sendTtsReq(text: String, lang: String = "en", voice: String = "F1", speedX100: Int = 108): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeTtsReq(
            seqGen.incrementAndGet(),
            VwpProtocol.TtsReqMsg(reqId = id, speedX100 = speedX100, lang = lang, voice = voice, text = text),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun sendAgentCmd(cmd: String, arg: String = ""): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeAgentCmd(seqGen.incrementAndGet(), id, cmd, arg)
        return if (sendRaw(frame)) id else 0
    }

    fun sendApprovalResp(reqId: Int, approved: Boolean, code: String = ""): Boolean {
        val frame = VwpProtocol.encodeApprovalResp(
            seqGen.incrementAndGet(),
            VwpProtocol.ApprovalRespMsg(reqId = reqId, approved = approved, code = code),
        )
        return sendRaw(frame)
    }

    fun sendVaultQuery(query: String): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeVaultQuery(
            seqGen.incrementAndGet(),
            VwpProtocol.VaultQueryMsg(reqId = id, query = query),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun sendVaultBlobReq(
        op: Int,
        offset: Long = 0L,
        totalSize: Long = 0L,
        metaJson: String = "",
        data: ByteArray = ByteArray(0),
    ): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeVaultBlobReq(
            seqGen.incrementAndGet(),
            VwpProtocol.VaultBlobReqMsg(
                reqId = id,
                op = op,
                offset = offset,
                totalSize = totalSize,
                metaJson = metaJson,
                data = data,
            ),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun sendScreenCtrl(
        op: Int,
        targetFps: Int = 60,
        quality: Int = 80,
        flags: Int = VwpProtocol.SCTRL_FLAG_AUTO_QUALITY,
        maxDim: Int = 0,
        winId: Long = 0L,
        minBitrateKbps: Int = 0,
        maxBitrateKbps: Int = 0,
        clientW: Int = 0,
        clientH: Int = 0,
        netProfile: Int = 0,
        displayMode: Int = 0,
    ): Boolean {
        val frame = VwpProtocol.encodeScreenCtrl(
            seqGen.incrementAndGet(),
            VwpProtocol.ScreenCtrlMsg(
                op = op,
                targetFps = targetFps,
                quality = quality,
                flags = flags,
                maxDim = maxDim,
                winId = winId,
                minBitrateKbps = minBitrateKbps,
                maxBitrateKbps = maxBitrateKbps,
                clientW = clientW,
                clientH = clientH,
                netProfile = netProfile,
                displayMode = displayMode,
            ),
        )
        return sendRaw(frame)
    }

    fun sendScreenAck(
        ackedSeq: Int,
        decodeUs: Int,
        suggestedFps: Int = 0,
        requestKeyframe: Boolean = false,
    ): Boolean {
        val frame = VwpProtocol.encodeScreenAck(
            seqGen.incrementAndGet(),
            VwpProtocol.ScreenAckMsg(
                ackedSeq = ackedSeq,
                decodeUs = decodeUs,
                suggestedFps = suggestedFps,
                flags = if (requestKeyframe) 1 else 0,
            ),
        )
        return sendRaw(frame)
    }

    fun sendRemoteInput(
        kind: Int,
        button: Int = 1,
        xNorm: Int = 0,
        yNorm: Int = 0,
        x2Norm: Int = 0,
        y2Norm: Int = 0,
        dx: Int = 0,
        dy: Int = 0,
        winId: Long = 0L,
        text: String = "",
    ): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeRemoteInput(
            seqGen.incrementAndGet(),
            VwpProtocol.RemoteInputMsg(
                reqId = id,
                kind = kind,
                button = button,
                xNorm = xNorm,
                yNorm = yNorm,
                x2Norm = x2Norm,
                y2Norm = y2Norm,
                dx = dx,
                dy = dy,
                winId = winId,
                text = text,
            ),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun sendMediaSetup(
        codecMask: Int,
        codecPref: Int,
        wantUdp: Boolean,
        wantAudio: Boolean,
        localUdpPort: Int = 0,
        localLanIp: String = "",
    ): Boolean {
        var flags = 0
        if (wantUdp) flags = flags or VwpProtocol.MSETUP_FLAG_WANT_UDP
        if (wantAudio) flags = flags or VwpProtocol.MSETUP_FLAG_WANT_AUDIO
        val frame = VwpProtocol.encodeMediaSetup(
            seqGen.incrementAndGet(),
            VwpProtocol.MediaSetupMsg(
                codecMask = codecMask,
                codecPref = codecPref,
                flags = flags,
                audioCodec = 2,
                udpPort = localUdpPort,
                lanIp = localLanIp,
            ),
        )
        return sendRaw(frame)
    }

    fun sendClipboard(op: Int, text: String = ""): Boolean {
        val frame = VwpProtocol.encodeClipboard(
            seqGen.incrementAndGet(),
            VwpProtocol.ClipboardMsg(op = op, text = text),
        )
        return sendRaw(frame)
    }

    fun sendLlmReq(
        sysPrompt: String,
        userPrompt: String,
        maxTokens: Int = 512,
        imageBytes: ByteArray = ByteArray(0),
    ): Int {
        val id = reqIdGen.incrementAndGet()
        val frame = VwpProtocol.encodeLlmReq(
            seqGen.incrementAndGet(),
            VwpProtocol.LlmReqMsg(
                reqId = id,
                maxTokens = maxTokens,
                sysPrompt = sysPrompt,
                userPrompt = userPrompt,
                imageBytes = imageBytes,
            ),
        )
        return if (sendRaw(frame)) id else 0
    }

    fun ping(): Boolean = sendPing(ws)

    private fun sendPing(socket: WebSocket?): Boolean {
        if (socket == null) return false
        val frame = VwpProtocol.encodePing(seqGen.incrementAndGet(), System.nanoTime() / 1000L)
        return socket.send(frame.toByteString())
    }

    private fun disconnectInternal(clearCfg: Boolean) {
        pingThread?.interrupt()
        pingThread = null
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
        /** Fast synchronous one-shot TLS 1.3 + SHA-256 cert-pin + AUTH + PING probe. */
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
                                serverCaps = hello.caps,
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
