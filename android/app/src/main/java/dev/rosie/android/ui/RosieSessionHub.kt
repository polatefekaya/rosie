package dev.rosie.android.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.net.Uri
import android.net.wifi.WifiManager
import android.os.Build
import android.os.CombinedVibration
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.os.VibrationEffect
import android.os.Vibrator
import android.os.VibratorManager
import android.view.InputDevice
import dev.rosie.android.core.AgentStepEntry
import dev.rosie.android.core.GamepadMapper
import dev.rosie.android.core.GamepadState
import dev.rosie.android.core.LiveStreamConfig
import dev.rosie.android.core.RemoteInputMath
import dev.rosie.android.core.RemotePointerMode
import dev.rosie.android.core.ScreenCodecChoice
import dev.rosie.android.core.ScreenPreset
import dev.rosie.android.core.StreamResCap
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.data.CompanionSyncParser
import dev.rosie.android.data.DbStatsSnap
import dev.rosie.android.data.DesktopAudioPlayer
import dev.rosie.android.data.HardwareVideoDecoder
import dev.rosie.android.data.KgEdgeItem
import dev.rosie.android.data.MeetingDetailSnap
import dev.rosie.android.data.MeetingLiveSnap
import dev.rosie.android.data.MeetingSummaryItem
import dev.rosie.android.data.MeetingTaskItem
import dev.rosie.android.data.MeetingTemplateItem
import dev.rosie.android.data.MemoryEpisodeItem
import dev.rosie.android.data.MemoryFactItem
import dev.rosie.android.data.ModelRegistrySnap
import dev.rosie.android.data.PrefsBacking
import dev.rosie.android.data.ScreenStreamCompositor
import dev.rosie.android.data.ServerSettingsSnap
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.UnifiedSearchHit
import dev.rosie.android.data.VaultCacheStore
import dev.rosie.android.data.VaultFileItem
import dev.rosie.android.data.VaultReaderSnap
import dev.rosie.android.data.VaultTransferManager
import dev.rosie.android.data.VoiceProfileStore
import dev.rosie.android.data.VoiceSilenceVad
import dev.rosie.android.data.WorkflowStore
import java.io.File
import dev.rosie.android.ime.RosieMicRecorder
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotMath
import dev.rosie.android.net.RosieAudioEncoder
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.RosiePrefs
import dev.rosie.android.net.RosieTtsPlayer
import dev.rosie.android.net.RosieUdpMediaClient
import dev.rosie.android.net.VwpProtocol
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.Executors
import java.util.concurrent.atomic.AtomicBoolean

/**
 * Central Companion App session coordinator bridging VWP1.2 networking, hands-free silence VAD,
 * live expressive preview (`MSG_PREVIEW`), real token-by-token streaming (`MSG_DELTA`),
 * early-sentence Supertonic TTS playback (`MSG_TTS_AUDIO`), and real desktop state sync (`@sync:all`).
 *
 * Strict Client/Server Isolation:
 *  - Normal phone chat (`VOICE_CHAT` / `sendChatMessage`) runs 100% headlessly on the desktop
 *    server (`desktopMic = false`, isolated server `remote_chat` session) -> ZERO desktop HUD
 *    popups and ZERO desktop speaker playback!
 *  - Explicit **Remote Dictate to Desktop** (`REMOTE_DICTATE`, `startRemoteDictate()`) sets
 *    `desktopMic = true` ONLY when deliberately triggered from Control -> Dictate.
 */
class RosieSessionHub(context: Context) {

    interface Observer {
        fun onConnectionChanged(connected: Boolean, hello: VwpProtocol.HelloMsg?, rttMs: Double, error: String?) {}
        fun onConfigChanged(cfg: RosieConfigData) {}
        fun onChatUpdated() {}
        fun onStreamingReplyUpdated(partialText: String) {}
        fun onPreviewUpdated(msg: VwpProtocol.PreviewMsg?) {}
        fun onMascotStateChanged(state: MascotState, whisper: String) {}
        fun onAudioFrame(frame: MascotAudioFrame) {}
        fun onAgentSnapChanged(snap: VwpProtocol.AgentSnapMsg) {}
        fun onApprovalRequested(req: VwpProtocol.ApprovalReqMsg?) {}
        fun onVaultUpdated(ok: Boolean, status: String) {}
        fun onHistoryUpdated() {}
        fun onSpeakerUpdated(ctx: VwpProtocol.SpeakerCtxMsg) {}
        fun onServerSyncUpdated() {}
        fun onRemoteDictationResult(text: String) {}
        fun onProviderModelsFetched(providerId: String, models: List<DiscoveredModel>, error: String) {}
        fun onMeetingDetailLoaded(detail: MeetingDetailSnap?) {}
        fun onMeetingAskAnswer(answer: String) {}
        fun onMeetingExportReady(format: String, content: String) {}
        fun onVaultReaderLoaded(reader: VaultReaderSnap?) {}
        fun onVaultSectionLoaded(sectionId: Long, text: String?) {}
        fun onPendingUploadsChanged() {}
        fun onVaultDownloadReady(file: File, mime: String, title: String) {}
        fun onUnifiedSearchResults(hits: List<UnifiedSearchHit>) {}
        fun onScreenStreamChanged() {}
        fun onToast(message: String) {}
    }

    data class DiscoveredModel(
        val id: String,
        val name: String,
        val caps: Int,
        val ctx: Int,
    )

    enum class MicTarget { NONE, VOICE_CHAT, REMOTE_DICTATE, ENROLL_VOICE }
    private enum class RpcKind {
        SYNC, VAULT_SEARCH, OP, PROVIDER_FETCH, MEETING_GET, MEETING_ASK, MEETING_EXPORT,
        VAULT_READ, VAULT_SECTION, UNIFIED_SEARCH,
    }

    val prefs = RosiePrefs(context)
    private val appContext = context.applicationContext
    val chatStore = ChatSessionStore(PrefsBacking(context, "rosie_chat_store"))
    val workflowStore = WorkflowStore(PrefsBacking(context, "rosie_workflow_store"))
    val smartHomeStore = SmartHomeStore(PrefsBacking(context, "rosie_smarthome_store"))
    val voiceProfileStore = VoiceProfileStore(PrefsBacking(context, "rosie_voice_store"))
    val vaultStore = VaultCacheStore()

    private val mainHandler = Handler(Looper.getMainLooper())
    private val parseExecutor = Executors.newSingleThreadExecutor { r ->
        Thread(r, "rosie-json-parser").apply { isDaemon = true }
    }
    private val observers = CopyOnWriteArrayList<Observer>()
    private val micAudioFrame = MascotAudioFrame()
    private val uiAudioFrameA = MascotAudioFrame()
    private val uiAudioFrameB = MascotAudioFrame()
    private val vad = VoiceSilenceVad()
    private val autoStopScheduled = AtomicBoolean(false)
    private val pendingRpc = ConcurrentHashMap<Int, RpcKind>()

    @Volatile private var useFrameA = true
    @Volatile private var lastAudioBroadcastMs = 0L

    var cfg: RosieConfigData = prefs.load()
        private set
    var serverSettings: ServerSettingsSnap = ServerSettingsSnap()
        private set
    var modelRegistry: ModelRegistrySnap = ModelRegistrySnap()
        private set
    var meetingLive: MeetingLiveSnap = MeetingLiveSnap()
        private set
    var meetingTemplates: List<MeetingTemplateItem> = emptyList()
        private set
    var meetings: List<MeetingSummaryItem> = emptyList()
        private set
    var meetingTasks: List<MeetingTaskItem> = emptyList()
        private set
    var vaultFiles: List<VaultFileItem> = emptyList()
        private set
    var vaultTrash: List<VaultFileItem> = emptyList()
        private set
    var dbStats: DbStatsSnap = DbStatsSnap()
        private set
    var memories: List<MemoryFactItem> = emptyList()
        private set
    var kgEdges: List<KgEdgeItem> = emptyList()
        private set
    var episodes: List<MemoryEpisodeItem> = emptyList()
        private set
    var pendingUploads: List<VaultTransferManager.PendingUploadSnap> = emptyList()
        private set
    private var pendingSectionReqId: Long = 0L
    var connected: Boolean = false
        private set
    var lastHello: VwpProtocol.HelloMsg? = null
        private set
    var rttMs: Double = 0.0
        private set
    var lastError: String? = null
        private set
    var gameModePaused: Boolean = false
        private set

    var agentSnap: VwpProtocol.AgentSnapMsg = VwpProtocol.AgentSnapMsg()
        private set
    var agentStepLog: List<AgentStepEntry> = emptyList()
        private set
    var screenWindows: List<VwpProtocol.ScreenWindowItem> = emptyList()
        private set
    var activeScreenWinId: Long = 0L
        private set
    var isScreenStreaming: Boolean = false
        private set
    var screenPreset: ScreenPreset = ScreenPreset.AUTO
        private set
    var liveStreamConfig: LiveStreamConfig = loadSavedStreamConfig()
        private set
    var screenCodecChoice: ScreenCodecChoice = loadSavedCodecChoice()
        private set
    var pointerMode: RemotePointerMode = loadSavedPointerMode()
        private set
    var negotiatedScreenCodec: Int = VwpProtocol.SCODEC_JPEG
        private set
    var isUdpMediaActive: Boolean = false
        private set
    var isDirectLanUdp: Boolean = false
        private set
    var udpTransportTier: dev.rosie.android.core.UdpPathTier = dev.rosie.android.core.UdpPathTier.WAN
        private set
    var desktopAudioEnabled: Boolean = false
        private set
    var pcMicBridgeEnabled: Boolean = false
        private set
    private val pcMicSender = dev.rosie.android.data.RosieMicSender { seq, codec, muted, rate, pay, len ->
        udpClient?.sendMicAudioPacket(seq, codec, muted, rate, pay, len) ?: false
    }
    private var warmPaused: Boolean = false
    private var warmPauseExpiryRunnable: Runnable? = null
    private val clientHwCodecMask: Int by lazy { HardwareVideoDecoder.probeHardwareCodecMask() }
    private val clientHwCodecProfiles: List<dev.rosie.android.core.HardwareCodecProfile> by lazy {
        HardwareVideoDecoder.probeHardwareCodecProfiles()
    }
    @Volatile private var udpClient: RosieUdpMediaClient? = null
    private var wifiLock: WifiManager.WifiLock? = null
    private var wantScreenStream: Boolean = false
    private var lastStreamConnEpoch: Long = -1L
    @Volatile private var lastVideoFrameRxMs: Long = 0L
    private var streamWatchdog1: Runnable? = null
    private var streamWatchdog2: Runnable? = null
    private val desktopAudio = DesktopAudioPlayer()
    var chatSnap: VwpProtocol.ChatSnapMsg = VwpProtocol.ChatSnapMsg()
        private set
    var pendingApproval: VwpProtocol.ApprovalReqMsg? = null
        private set
    var mascotState: MascotState = MascotState.IDLE
        private set
    var mascotWhisper: String = "Ready"
        private set
    var lastRemoteDictationText: String = ""
        private set

    /** Live streaming reply text while server generates tokens (`""` when idle). */
    var streamingReplyText: String = ""
        private set
    /** Live streaming rich Markdown (preserving headings/lists/code while `<think>` is hidden). */
    var streamingMarkdownText: String = ""
        private set
    /** Live expressive preview words while speaking (`null` when not dictating). */
    var livePreview: VwpProtocol.PreviewMsg? = null
        private set

    val isChatInFlight: Boolean get() = chatInFlight

    var micTarget: MicTarget = MicTarget.NONE
        private set
    var enrollingProfile: String? = null
        private set
    var enrollSecondsLeft: Int = 0
        private set
    var enrollStepIndex: Int = 0
        private set
    var enrollTotalSteps: Int = 4
        private set
    var enrollPromptTitle: String = ""
        private set
    var enrollPromptText: String = ""
        private set
    var enrollWaitingRetry: Boolean = false
        private set
    private var activeSessionTarget: MicTarget = MicTarget.NONE
    private var enrollProfileId: String? = null
    private var enrollTickRunnable: Runnable? = null
    private var enrollNextStepRunnable: Runnable? = null
    private val enrollStepClips = arrayOfNulls<ShortArray>(4)
    private var enrollCurBuf = ShortArray(0)
    private var enrollCurLen = 0
    private var enrollCurActiveFrames = 0
    private var pendingVaultQuery: String = ""
    private var pendingFetchProviderId: String = ""
    private var chatInFlight: Boolean = false
    private var streamedTtsSentLen: Int = 0
    private var streamedTtsActive: Boolean = false
    private var mic: RosieMicRecorder? = null

    private fun dispatchAudioFrameThrottled(src: MascotAudioFrame) {
        val now = SystemClock.uptimeMillis()
        if (now - lastAudioBroadcastMs < 22L) return
        lastAudioBroadcastMs = now
        val target = if (useFrameA) uiAudioFrameA else uiAudioFrameB
        useFrameA = !useFrameA
        target.copyFrom(src)
        mainHandler.post {
            for (o in observers) o.onAudioFrame(target)
        }
    }

    private fun sendScreenAckFast(frameSeq: Int, decodeUs: Int, requestKeyframe: Boolean) {
        if (!connected) return
        val udp = udpClient
        if (udp != null && udp.isReady) {
            val ok = udp.sendAckOrNack(frameSeq, decodeUs, requestKeyframe)
            if (requestKeyframe) {
                // Belt-and-suspenders: also send reliable TCP keyframe request on loss so a dropped
                // UDP NACK can NEVER delay visual recovery!
                client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
            }
            if (ok) return
        }
        client.sendScreenAck(
            ackedSeq = frameSeq,
            decodeUs = decodeUs,
            suggestedFps = screenPreset.targetFps,
            requestKeyframe = requestKeyframe,
        )
    }

    val screenCompositor = ScreenStreamCompositor(
        onAck = { frameSeq, decodeUs, requestKeyframe ->
            sendScreenAckFast(frameSeq, decodeUs, requestKeyframe)
        },
    )

    val hwVideoDecoder = HardwareVideoDecoder(
        onAck = { frameSeq, decodeUs, requestIdr ->
            sendScreenAckFast(frameSeq, decodeUs, requestIdr)
        },
        onFatalCodecFallback = { failedCodec ->
            mainHandler.post {
                if (isScreenStreaming && negotiatedScreenCodec == failedCodec) {
                    screenCodecChoice = ScreenCodecChoice.JPEG
                    negotiatedScreenCodec = VwpProtocol.SCODEC_JPEG
                    sendMediaSetupLocked()
                    for (o in observers) {
                        o.onScreenStreamChanged()
                        o.onToast("Switched to JPEG fallback")
                    }
                }
            }
        },
        appContext = appContext,
    )

    private fun routeIncomingScreenFrame(msg: VwpProtocol.ScreenFrameMsg) {
        lastVideoFrameRxMs = SystemClock.uptimeMillis()
        if (msg.codec == VwpProtocol.SCODEC_JPEG) {
            screenCompositor.onIncomingFrame(msg)
        } else {
            hwVideoDecoder.onIncomingFrame(msg)
        }
    }

    private fun routeIncomingScreenAudio(msg: VwpProtocol.ScreenAudioMsg) {
        if (desktopAudioEnabled && msg.data.isNotEmpty()) {
            desktopAudio.feedPacket(msg.sampleRate, msg.channels, msg.codec, msg.data)
        }
    }

    val ttsPlayer = RosieTtsPlayer(
        onSpeakingChanged = { speaking ->
            mainHandler.post {
                if (speaking) {
                    setMascot(MascotState.LISTENING, "Speaking")
                } else if (micTarget == MicTarget.NONE && !chatInFlight) {
                    setMascot(MascotState.IDLE, defaultIdleWhisper())
                }
            }
        },
        onAudioFrame = { frame ->
            dispatchAudioFrameThrottled(frame)
        },
    )

    val client: RosieClient = RosieClient("rosie-companion", object : RosieClient.Listener {
        override fun onStateChanged(
            connected: Boolean,
            hello: VwpProtocol.HelloMsg?,
            rttMs: Double,
            error: String?,
        ) {
            mainHandler.post {
                val wasConnected = this@RosieSessionHub.connected
                this@RosieSessionHub.connected = connected
                this@RosieSessionHub.lastHello = hello
                this@RosieSessionHub.rttMs = rttMs
                this@RosieSessionHub.lastError = error
                this@RosieSessionHub.gameModePaused = (hello?.status == VwpProtocol.AUTH_GAME_PAUSED)

                if (connected && hello != null) {
                    if (hello.activeLang.isNotBlank() && !hello.activeLang.equals(cfg.lang, ignoreCase = true)) {
                        cfg = cfg.copy(lang = hello.activeLang)
                        prefs.setLang(hello.activeLang)
                        for (o in observers) o.onConfigChanged(cfg)
                    }
                    if (!wasConnected) {
                        if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                            setMascot(MascotState.IDLE, defaultIdleWhisper())
                        }
                        syncFromServer()
                        client.requestHistory(0L, 45)
                        vaultTransfer.flushQueue()
                    }
                    // Auto-resume live desktop stream seamlessly whenever a fresh TLS connection comes up!
                    if (wantScreenStream && (!isScreenStreaming || client.connectionEpoch != lastStreamConnEpoch)) {
                        startScreenStream(screenPreset, activeScreenWinId)
                    }
                } else if (!connected) {
                    chatInFlight = false
                    clearStreamingReply()
                    clearLivePreview()
                    cancelStreamWatchdogs()
                    if (isScreenStreaming) {
                        isScreenStreaming = false
                        screenCompositor.setActive(false)
                        hwVideoDecoder.setActive(false)
                        closeUdpClient()
                        releaseLowLatencyWifiLock()
                        desktopAudio.setEnabled(false)
                        desktopAudioEnabled = false
                        for (o in observers) o.onScreenStreamChanged()
                    }
                    vaultTransfer.onDisconnected()
                    if (gameModePaused) setMascot(MascotState.PAUSED, "Game mode")
                    else if (cfg.isConfigured) setMascot(MascotState.IDLE, "Offline")
                }
                for (o in observers) o.onConnectionChanged(connected, hello, rttMs, error)
            }
        }

        override fun onStage(msg: VwpProtocol.StageMsg) {
            mainHandler.post {
                val isDictate = (micTarget == MicTarget.REMOTE_DICTATE || activeSessionTarget == MicTarget.REMOTE_DICTATE)
                when (msg.stage) {
                    VwpProtocol.STAGE_LISTENING -> setMascot(
                        MascotState.LISTENING,
                        if (isDictate) "Dictating to desktop" else "Listening",
                    )
                    VwpProtocol.STAGE_TRANSCRIBING -> setMascot(
                        MascotState.POLISHING,
                        if (isDictate) "Typing on desktop" else "Transcribing",
                    )
                    VwpProtocol.STAGE_POLISHING -> setMascot(MascotState.POLISHING, "Thinking")
                    VwpProtocol.STAGE_PAUSED -> setMascot(MascotState.PAUSED, "Paused")
                    VwpProtocol.STAGE_ERROR -> setMascot(MascotState.ALERT, msg.detail.ifBlank { "Error" })
                }
            }
        }

        override fun onPreview(msg: VwpProtocol.PreviewMsg) {
            mainHandler.post {
                if (micTarget == MicTarget.VOICE_CHAT || micTarget == MicTarget.REMOTE_DICTATE ||
                    activeSessionTarget == MicTarget.VOICE_CHAT || activeSessionTarget == MicTarget.REMOTE_DICTATE
                ) {
                    livePreview = msg
                    for (o in observers) o.onPreviewUpdated(msg)
                }
            }
        }

        override fun onDelta(text: String) {
            mainHandler.post {
                if (chatInFlight && text.isNotBlank()) {
                    val parsed = dev.rosie.android.core.RosieMarkdown.extractThinking(text)
                    val clean = ChatSessionStore.cleanProse(text)
                    streamingReplyText = clean
                    streamingMarkdownText = parsed.visibleMarkdown.ifBlank { clean }
                    setMascot(MascotState.POLISHING, "Replying")
                    for (o in observers) o.onStreamingReplyUpdated(streamingMarkdownText)
                    maybeEnqueueEarlySentenceTts(clean)
                }
            }
        }

        override fun onFinal(msg: VwpProtocol.FinalMsg) {
            mainHandler.post {
                val target = activeSessionTarget
                activeSessionTarget = MicTarget.NONE
                clearLivePreview()
                val spoken = msg.finalText.ifBlank { msg.pasteText }.trim()
                if (target == MicTarget.ENROLL_VOICE) {
                    val enrolledName = enrollingProfile ?: enrollProfileId ?: "profile"
                    clearEnrollmentState()
                    if (spoken.startsWith("OK:")) {
                        setMascot(MascotState.SENT, "Voice enrolled")
                        for (o in observers) o.onToast("40s voiceprint enrolled for $enrolledName")
                        syncFromServer()
                        mainHandler.postDelayed({
                            if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                                setMascot(MascotState.IDLE, defaultIdleWhisper())
                            }
                        }, 1400L)
                    } else {
                        val err = spoken.removePrefix("ERR:").trim()
                            .ifBlank { "Speak clearly closer to the mic" }
                        setMascot(MascotState.ALERT, "Try again")
                        for (o in observers) o.onToast(err)
                    }
                    return@post
                }
                if (spoken.isEmpty()) {
                    setMascot(MascotState.IDLE, defaultIdleWhisper())
                    return@post
                }
                if (target == MicTarget.REMOTE_DICTATE) {
                    lastRemoteDictationText = spoken
                    setMascot(MascotState.SENT, "Typed on desktop")
                    for (o in observers) o.onRemoteDictationResult(spoken)
                    mainHandler.postDelayed({
                        if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                            setMascot(MascotState.IDLE, defaultIdleWhisper())
                        }
                    }, 1100L)
                } else {
                    sendChatMessage(spoken)
                }
            }
        }

        override fun onLangSync(lang: String) {
            mainHandler.post {
                cfg = cfg.copy(lang = lang)
                prefs.setLang(lang)
                for (o in observers) o.onConfigChanged(cfg)
            }
        }

        override fun onHistory(items: List<VwpProtocol.HistItem>) {
            mainHandler.post {
                vaultStore.updateHistory(items)
                for (o in observers) o.onHistoryUpdated()
            }
        }

        override fun onChatResp(msg: VwpProtocol.ChatRespMsg) {
            mainHandler.post {
                chatInFlight = false
                clearStreamingReply()
                if (!msg.ok) {
                    setMascot(MascotState.ALERT, "Unavailable")
                    for (o in observers) o.onToast("Chat request failed")
                    return@post
                }
                val reply = msg.say.trim()
                val taskTag = msg.task.ifBlank { msg.steer }.trim()
                if (reply.isNotEmpty() || taskTag.isNotEmpty()) {
                    chatStore.appendMessage(
                        role = ChatSessionStore.Role.ASSISTANT,
                        rawText = reply.ifEmpty { "Started: $taskTag" },
                        taskTag = taskTag,
                    )
                    for (o in observers) o.onChatUpdated()
                }
                val cleanReply = ChatSessionStore.cleanProse(reply)
                if (cleanReply.isNotEmpty() && cfg.ttsEnabled && lastHello?.hasCap(VwpProtocol.CAP_TTS) != false) {
                    val tail = if (streamedTtsActive && streamedTtsSentLen in 1 until cleanReply.length) {
                        cleanReply.substring(streamedTtsSentLen).trim()
                    } else if (streamedTtsActive && streamedTtsSentLen >= cleanReply.length) {
                        ""
                    } else {
                        cleanReply
                    }
                    if (tail.isNotEmpty()) {
                        requestPhoneTts(tail)
                    }
                } else {
                    setMascot(MascotState.SENT, "Done")
                    mainHandler.postDelayed({
                        if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                            setMascot(MascotState.IDLE, defaultIdleWhisper())
                        }
                    }, 850L)
                }
                streamedTtsSentLen = 0
                streamedTtsActive = false
            }
        }

        override fun onChatSnap(msg: VwpProtocol.ChatSnapMsg) {
            mainHandler.post {
                chatSnap = msg
            }
        }

        override fun onTtsAudio(msg: VwpProtocol.TtsAudioMsg) {
            if (cfg.ttsEnabled && msg.ok && msg.audioBytes.isNotEmpty()) {
                ttsPlayer.enqueue(msg)
            }
        }

        override fun onAgentSnap(msg: VwpProtocol.AgentSnapMsg) {
            mainHandler.post {
                agentSnap = msg
                val line = msg.statusLine.ifBlank { msg.promptText.ifBlank { msg.lastNotice } }
                if (line.isNotBlank() && msg.state != VwpProtocol.AGENT_IDLE) {
                    agentStepLog = RemoteInputMath.appendStepLog(
                        existing = agentStepLog,
                        state = msg.state,
                        step = msg.step,
                        maxSteps = msg.maxSteps,
                        channel = msg.channel,
                        statusLine = line,
                        nowMs = System.currentTimeMillis(),
                    )
                }
                for (o in observers) o.onAgentSnapChanged(msg)
            }
        }

        override fun onSpeakerCtx(msg: VwpProtocol.SpeakerCtxMsg) {
            mainHandler.post {
                voiceProfileStore.updateActiveSpeaker(msg)
                for (o in observers) o.onSpeakerUpdated(msg)
            }
        }

        override fun onOrbState(msg: VwpProtocol.OrbStateMsg) {
            // Ignored so desktop mic chatter never hijacks the phone mascot
        }

        override fun onApprovalReq(msg: VwpProtocol.ApprovalReqMsg) {
            mainHandler.post {
                pendingApproval = msg
                setMascot(MascotState.ALERT, "Approval needed")
                for (o in observers) o.onApprovalRequested(msg)
            }
        }

        override fun onVaultResp(msg: VwpProtocol.VaultRespMsg) {
            val kind = pendingRpc.remove(msg.reqId) ?: RpcKind.VAULT_SEARCH
            // Offload ALL heavy JSON & Vault parsing off the Android Main Thread -> zero UI freezes!
            parseExecutor.execute {
                when (kind) {
                    RpcKind.PROVIDER_FETCH -> {
                        val root = dev.rosie.android.data.RosieJson.parseObject(msg.results)
                        val err = dev.rosie.android.data.RosieJson.str(root, "error")
                        val list = dev.rosie.android.data.RosieJson.arr(root, "models").map { m ->
                            DiscoveredModel(
                                id = dev.rosie.android.data.RosieJson.str(m, "id"),
                                name = dev.rosie.android.data.RosieJson.str(m, "name").ifBlank { dev.rosie.android.data.RosieJson.str(m, "id") },
                                caps = dev.rosie.android.data.RosieJson.int(m, "caps", 0),
                                ctx = dev.rosie.android.data.RosieJson.int(m, "ctx", 0),
                            )
                        }.filter { it.id.isNotBlank() }
                        val pid = pendingFetchProviderId
                        mainHandler.post {
                            for (o in observers) o.onProviderModelsFetched(pid, list, err)
                        }
                    }
                    RpcKind.MEETING_GET -> {
                        val detail = CompanionSyncParser.parseMeetingDetail(msg.results)
                        mainHandler.post {
                            for (o in observers) o.onMeetingDetailLoaded(detail)
                        }
                    }
                    RpcKind.MEETING_ASK -> {
                        val root = dev.rosie.android.data.RosieJson.parseObject(msg.results)
                        val ans = dev.rosie.android.data.RosieJson.str(root, "answer")
                        mainHandler.post {
                            for (o in observers) o.onMeetingAskAnswer(ans.ifBlank { "No answer returned" })
                        }
                    }
                    RpcKind.MEETING_EXPORT -> {
                        val root = dev.rosie.android.data.RosieJson.parseObject(msg.results)
                        val fmt = dev.rosie.android.data.RosieJson.str(root, "format", "md")
                        val content = dev.rosie.android.data.RosieJson.str(root, "content")
                        mainHandler.post {
                            for (o in observers) o.onMeetingExportReady(fmt, content)
                        }
                    }
                    RpcKind.VAULT_READ -> {
                        val reader = if (msg.ok) CompanionSyncParser.parseVaultReader(msg.results) else null
                        mainHandler.post {
                            for (o in observers) o.onVaultReaderLoaded(reader)
                        }
                    }
                    RpcKind.VAULT_SECTION -> {
                        val sid = pendingSectionReqId
                        val text = if (msg.ok) CompanionSyncParser.parseVaultSectionText(msg.results) else null
                        mainHandler.post {
                            for (o in observers) o.onVaultSectionLoaded(sid, text)
                        }
                    }
                    RpcKind.UNIFIED_SEARCH -> {
                        val hits = if (msg.ok) CompanionSyncParser.parseUnifiedSearch(msg.results) else emptyList()
                        mainHandler.post {
                            for (o in observers) o.onUnifiedSearchResults(hits)
                        }
                    }
                    RpcKind.SYNC, RpcKind.OP -> {
                        val bundle = CompanionSyncParser.parse(msg.results)
                        mainHandler.post {
                            if (bundle != null) {
                                applySyncBundle(bundle)
                            }
                            if (!msg.ok && kind == RpcKind.OP) {
                                for (o in observers) o.onToast("Action couldn't complete on desktop")
                            }
                        }
                    }
                    RpcKind.VAULT_SEARCH -> {
                        val query = pendingVaultQuery
                        val parsedDocs = if (msg.ok) VaultCacheStore.parseVaultResults(msg.results) else emptyList()
                        mainHandler.post {
                            if (msg.ok) {
                                vaultStore.updateVaultResults(query, msg.results)
                                val status = if (parsedDocs.isEmpty()) "No matching documents" else "${parsedDocs.size} document${if (parsedDocs.size == 1) "" else "s"}"
                                for (o in observers) o.onVaultUpdated(true, status)
                            } else {
                                for (o in observers) o.onVaultUpdated(false, "Vault search unavailable")
                            }
                        }
                    }
                }
            }
        }

        override fun onVaultBlobResp(msg: VwpProtocol.VaultBlobRespMsg) {
            vaultTransfer.handleBlobResp(msg)
        }

        override fun onScreenFrame(msg: VwpProtocol.ScreenFrameMsg) {
            routeIncomingScreenFrame(msg)
        }

        override fun onScreenWindows(items: List<VwpProtocol.ScreenWindowItem>) {
            mainHandler.post {
                screenWindows = items
                for (o in observers) o.onScreenStreamChanged()
            }
        }

        override fun onMediaSetup(msg: VwpProtocol.MediaSetupMsg) {
            mainHandler.post {
                val chosen = if (msg.codecPref != VwpProtocol.SCODEC_AUTO) msg.codecPref else VwpProtocol.SCODEC_JPEG
                negotiatedScreenCodec = chosen
                if (msg.wantUdp && msg.udpPort > 0 && msg.udpSessionId != 0 && isScreenStreaming) {
                    startUdpClient(cfg.host, msg.udpPort, msg.udpSessionId, msg.udpKey, msg.lanIp, msg.usbIp)
                } else {
                    closeUdpClient()
                }
                if (!msg.wantAudio && desktopAudioEnabled) {
                    desktopAudioEnabled = false
                    desktopAudio.setEnabled(false)
                }
                for (o in observers) o.onScreenStreamChanged()
            }
        }

        override fun onScreenAudio(msg: VwpProtocol.ScreenAudioMsg) {
            routeIncomingScreenAudio(msg)
        }

        override fun onClipboard(msg: VwpProtocol.ClipboardMsg) {
            if (msg.op == VwpProtocol.CLIP_HOST_TEXT) {
                mainHandler.post {
                    try {
                        val cm = appContext.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
                        cm?.setPrimaryClip(ClipData.newPlainText("Rosie Desktop", msg.text))
                        for (o in observers) {
                            o.onToast(
                                if (msg.text.isNotEmpty()) "Copied from PC (${msg.text.length} chars)"
                                else "PC clipboard is empty",
                            )
                        }
                    } catch (_: Throwable) {
                        for (o in observers) o.onToast("Could not write Android clipboard")
                    }
                }
            }
        }

        override fun onError(code: Int, message: String) {
            mainHandler.post {
                chatInFlight = false
                clearStreamingReply()
                clearLivePreview()
                activeSessionTarget = MicTarget.NONE
                clearEnrollmentState()
                if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
                setMascot(MascotState.ALERT, message.take(32))
                for (o in observers) o.onToast(message)
            }
        }
    })

    private fun applySyncBundle(bundle: dev.rosie.android.data.CompanionSyncBundle) {
        agentSnap = bundle.agentSnap
        workflowStore.syncFromServer(bundle.workflows)
        smartHomeStore.syncFromServer(bundle.iotBridge, bundle.iotDevices)
        voiceProfileStore.syncFromServer(bundle.profiles, bundle.activeSpeaker)
        serverSettings = bundle.settings
        modelRegistry = bundle.modelRegistry
        meetingLive = bundle.meetingLive
        meetingTemplates = bundle.meetingTemplates
        meetings = bundle.meetings
        meetingTasks = bundle.meetingTasks
        vaultFiles = bundle.vaultFiles
        vaultTrash = bundle.vaultTrash
        dbStats = bundle.dbStats
        memories = bundle.memories
        kgEdges = bundle.kgEdges
        episodes = bundle.episodes

        // Keep local vault overview populated when user hasn't run a specific search yet
        if (vaultStore.lastQuery.isBlank() && bundle.vaultOverview.isNotBlank()) {
            vaultStore.updateVaultResults("", bundle.vaultOverview)
            for (o in observers) o.onVaultUpdated(true, "${vaultStore.documents.size} vault notes")
        }

        // Sync key server-side settings cleanly without overwriting phone-only theme prefs
        val cfgChanged = cfg.incognito != bundle.settings.incognito ||
            cfg.iotMqttHost != bundle.iotBridge.mqttHost ||
            cfg.iotMqttPort != bundle.iotBridge.mqttPort ||
            cfg.iotHaUrl != bundle.iotBridge.haUrl
        if (cfgChanged) {
            cfg = cfg.copy(
                incognito = bundle.settings.incognito,
                iotMqttHost = bundle.iotBridge.mqttHost,
                iotMqttPort = bundle.iotBridge.mqttPort,
                iotHaUrl = bundle.iotBridge.haUrl,
            )
            prefs.save(cfg)
            for (o in observers) o.onConfigChanged(cfg)
        }

        for (o in observers) {
            o.onAgentSnapChanged(agentSnap)
            o.onSpeakerUpdated(voiceProfileStore.activeSpeaker)
            o.onServerSyncUpdated()
        }
    }

    private fun clearStreamingReply() {
        if (streamingReplyText.isNotEmpty() || streamingMarkdownText.isNotEmpty()) {
            streamingReplyText = ""
            streamingMarkdownText = ""
            for (o in observers) o.onStreamingReplyUpdated("")
        }
    }

    private fun clearLivePreview() {
        if (livePreview != null) {
            livePreview = null
            for (o in observers) o.onPreviewUpdated(null)
        }
    }

    private fun maybeEnqueueEarlySentenceTts(cleanPartial: String) {
        if (!cfg.ttsEnabled || lastHello?.hasCap(VwpProtocol.CAP_TTS) == false) return
        if (cleanPartial.length <= streamedTtsSentLen + 26) return
        val searchFrom = streamedTtsSentLen + 18
        var endIdx = -1
        for (i in searchFrom until cleanPartial.length - 1) {
            val c = cleanPartial[i]
            val next = cleanPartial[i + 1]
            if ((c == '.' || c == '!' || c == '?') && (next == ' ' || next == '\n')) {
                endIdx = i + 1
                break
            }
        }
        if (endIdx > streamedTtsSentLen) {
            val sentence = cleanPartial.substring(streamedTtsSentLen, endIdx).trim()
            if (sentence.length >= 12) {
                streamedTtsSentLen = endIdx
                streamedTtsActive = true
                requestPhoneTts(sentence)
            }
        }
    }

    private fun requestPhoneTts(text: String) {
        client.sendTtsReq(
            text = text,
            lang = cfg.lang,
            voice = cfg.ttsVoice,
            speedX100 = (cfg.ttsSpeed * 100f).toInt().coerceIn(75, 150),
        )
    }

    fun addObserver(o: Observer) {
        observers.addIfAbsent(o)
    }

    fun removeObserver(o: Observer) {
        observers.remove(o)
    }

    fun start() {
        cfg = prefs.load()
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        if (cfg.isConfigured && !connected) {
            client.connect(cfg)
        }
    }

    fun onAppResumed() {
        val next = prefs.load()
        val destChanged = next.host != cfg.host || next.port != cfg.port ||
            next.token != cfg.token || next.certPin != cfg.certPin
        cfg = next
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        for (o in observers) o.onConfigChanged(cfg)
        if (!cfg.isConfigured) return
        if (!connected || destChanged) {
            // Immediate zero-backoff reconnect whenever returning from another app/tab!
            client.connect(cfg)
            return
        }
        // Probe existing TLS socket immediately: if Android Doze left it half-open in background,
        // verifyAliveOrReconnect() detects the missing PONG within 2.5s and auto-reconnects cleanly!
        client.verifyAliveOrReconnect(cfg)
        syncFromServer()
    }

    fun reloadConfig(reconnectIfNeeded: Boolean = false) {
        val next = prefs.load()
        val destChanged = next.host != cfg.host || next.port != cfg.port ||
            next.token != cfg.token || next.certPin != cfg.certPin
        cfg = next
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        for (o in observers) o.onConfigChanged(cfg)
        if (reconnectIfNeeded || destChanged) {
            if (cfg.isConfigured) client.connect(cfg)
        }
    }

    fun updateConfig(reconnect: Boolean = false, transform: (RosieConfigData) -> RosieConfigData) {
        val next = transform(cfg)
        cfg = next
        prefs.save(next)
        RosiePalettes.setCustomColors(next.customColor0, next.customColor1, next.customColor2)
        for (o in observers) o.onConfigChanged(next)
        if (reconnect && next.isConfigured) {
            client.connect(next)
        }
    }

    fun defaultIdleWhisper(): String = when {
        !cfg.isConfigured -> "Pair your desktop in Settings"
        gameModePaused -> "Game mode active"
        !connected -> "Reconnecting"
        cfg.incognito || chatStore.activeWindow().incognito -> "Incognito"
        else -> "Tap to speak"
    }

    fun currentPrivacyHalo(): Int = when {
        pendingApproval != null -> VwpProtocol.HALO_APPROVAL
        cfg.incognito || chatStore.activeWindow().incognito -> VwpProtocol.HALO_INCOGNITO
        serverSettings.locked -> VwpProtocol.HALO_LOCKED
        else -> VwpProtocol.HALO_OWNER
    }

    private fun setMascot(state: MascotState, whisper: String) {
        mascotState = state
        mascotWhisper = whisper
        for (o in observers) o.onMascotStateChanged(state, whisper)
    }

    // ---------- Real Server Sync & Mutations (`@sync:all` + `@op:*`) ----------

    fun syncFromServer(): Boolean {
        if (!connected) return false
        val id = client.sendVaultQuery("@sync:all")
        if (id > 0) pendingRpc[id] = RpcKind.SYNC
        return id > 0
    }

    private fun sendCompanionOp(opPayload: String): Boolean {
        if (!connected) {
            for (o in observers) o.onToast("Desktop server offline")
            return false
        }
        val id = client.sendVaultQuery("@op:$opPayload")
        if (id > 0) pendingRpc[id] = RpcKind.OP
        return id > 0
    }

    private fun sanitizeArg(s: String): String =
        s.replace('|', ' ').replace('\n', ' ').replace('\r', ' ').trim()

    fun toggleSmartDevice(idOrName: String): Boolean =
        sendCompanionOp("iot_toggle|${sanitizeArg(idOrName)}")

    fun addSmartDevice(name: String, room: String, kind: SmartHomeStore.Kind, endpoint: String): Boolean =
        sendCompanionOp("iot_add|${sanitizeArg(name)}|${sanitizeArg(room)}|${kind.name.lowercase()}|${sanitizeArg(endpoint)}")

    fun removeSmartDevice(idOrName: String): Boolean =
        sendCompanionOp("iot_remove|${sanitizeArg(idOrName)}")

    fun saveSmartBridges(
        mqttEnabled: Boolean,
        mqttHost: String,
        mqttPort: Int,
        haEnabled: Boolean,
        haUrl: String,
        haToken: String,
    ): Boolean {
        val tok = haToken.trim().ifEmpty { "__KEEP__" }
        return sendCompanionOp(
            "iot_config|${if (mqttEnabled) 1 else 0}|${sanitizeArg(mqttHost)}|${mqttPort.coerceIn(1, 65535)}|" +
                "${if (haEnabled) 1 else 0}|${sanitizeArg(haUrl)}|${sanitizeArg(tok)}",
        )
    }

    fun discoverSmartDevices(): Boolean = sendCompanionOp("iot_discover")

    fun runWorkflow(slug: String, dryRun: Boolean): Boolean {
        workflowStore.markStatus(slug, if (dryRun) "Dry run" else "Running")
        for (o in observers) o.onServerSyncUpdated()
        return sendCompanionOp("${if (dryRun) "wf_dry" else "wf_run"}|${sanitizeArg(slug)}")
    }

    fun stopWorkflow(slug: String = ""): Boolean =
        sendCompanionOp(if (slug.isBlank()) "wf_stop" else "wf_stop|${sanitizeArg(slug)}")

    fun saveWorkflow(name: String, description: String, schedule: String, lane: String = "browser_bg"): Boolean =
        sendCompanionOp("wf_save|${sanitizeArg(name)}|${sanitizeArg(description)}|${sanitizeArg(schedule)}|${sanitizeArg(lane)}")

    fun deleteWorkflow(slug: String): Boolean =
        sendCompanionOp("wf_delete|${sanitizeArg(slug)}")

    fun renameProfile(oldName: String, newName: String): Boolean =
        sendCompanionOp("profile_rename|${sanitizeArg(oldName)}|${sanitizeArg(newName)}")

    fun setProfileRole(name: String, roleName: String): Boolean =
        sendCompanionOp("profile_role|${sanitizeArg(name)}|${sanitizeArg(roleName)}")

    fun setProfilePrefs(name: String, lang: String, voice: String): Boolean =
        sendCompanionOp("profile_prefs|${sanitizeArg(name)}|${sanitizeArg(lang)}|${sanitizeArg(voice)}")

    fun deleteProfile(name: String): Boolean =
        sendCompanionOp("profile_delete|${sanitizeArg(name)}")

    fun setProfileAgentPrompt(name: String, prompt: String): Boolean =
        sendCompanionOp("profile_prompt|${sanitizeArg(name)}|${prompt.replace('|', ' ').replace('\r', ' ').trim()}")

    fun setVaultEncryptDefault(enabled: Boolean): Boolean =
        sendCompanionOp("vault_encrypt_default|${if (enabled) "1" else "0"}")

    fun updateServerSetting(key: String, value: String): Boolean =
        sendCompanionOp("settings|${sanitizeArg(key)}|${sanitizeArg(value)}")

    // ---------- Server-Centric Drop-Vault & Data-Lossless Transfer Engine ----------

    val vaultTransfer: VaultTransferManager = VaultTransferManager(
        context = context,
        client = client,
        callbacks = object : VaultTransferManager.Callbacks {
            override fun onPendingUploadsChanged(items: List<VaultTransferManager.PendingUploadSnap>) {
                mainHandler.post {
                    pendingUploads = items
                    for (o in observers) o.onPendingUploadsChanged()
                }
            }

            override fun onUploadCommitted(fileName: String, fileId: String, linkMeetingId: String) {
                mainHandler.post {
                    for (o in observers) o.onToast("Uploaded $fileName")
                    syncFromServer()
                    if (linkMeetingId.isNotBlank()) loadMeetingDetail(linkMeetingId)
                }
            }

            override fun onUploadFailed(fileName: String, error: String) {
                mainHandler.post {
                    for (o in observers) o.onToast("Upload failed ($fileName): $error")
                }
            }

            override fun onDownloadComplete(file: File, mime: String, title: String) {
                mainHandler.post {
                    for (o in observers) o.onVaultDownloadReady(file, mime, title)
                }
            }

            override fun onDownloadFailed(title: String, error: String) {
                mainHandler.post {
                    for (o in observers) o.onToast("Download failed ($title): $error")
                }
            }
        },
    )

    fun enqueueVaultUpload(uri: Uri, scope: String = "private", linkMeetingId: String = "") {
        vaultTransfer.enqueueUri(uri, scope, linkMeetingId)
    }

    fun cancelPendingUpload(uploadId: String) {
        vaultTransfer.cancelUpload(uploadId)
    }

    fun retryPendingUploads() {
        vaultTransfer.flushQueue()
    }

    fun downloadVaultFile(fileId: String, title: String, relPath: String, mime: String) {
        vaultTransfer.downloadOriginal(fileId, title, relPath, mime)
    }

    fun readVaultFile(fileId: String): Boolean {
        if (!connected) return false
        val rid = client.sendVaultQuery("@op:vault_read|${cleanPipe(fileId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.VAULT_READ
        return rid > 0
    }

    fun readVaultSection(fileId: String, sectionId: Long): Boolean {
        if (!connected) return false
        pendingSectionReqId = sectionId
        val rid = client.sendVaultQuery("@op:vault_section|${cleanPipe(fileId)}|$sectionId")
        if (rid > 0) pendingRpc[rid] = RpcKind.VAULT_SECTION
        return rid > 0
    }

    fun linkFileToMeeting(meetingId: String, fileId: String): Boolean =
        sendCompanionOp("vault_link|${cleanPipe(meetingId)}|${cleanPipe(fileId)}")

    fun unlinkFileFromMeeting(meetingId: String, fileId: String): Boolean =
        sendCompanionOp("vault_unlink|${cleanPipe(meetingId)}|${cleanPipe(fileId)}")

    fun trashVaultFile(fileId: String): Boolean =
        sendCompanionOp("vault_trash|${cleanPipe(fileId)}")

    fun restoreVaultFile(fileId: String): Boolean =
        sendCompanionOp("vault_restore|${cleanPipe(fileId)}")

    fun purgeVaultFile(fileId: String): Boolean =
        sendCompanionOp("vault_purge|${cleanPipe(fileId)}")

    fun retryVaultFile(fileId: String): Boolean =
        sendCompanionOp("vault_retry|${cleanPipe(fileId)}")

    fun reconcileVault(): Boolean =
        sendCompanionOp("vault_reconcile")

    fun unifiedSearch(query: String): Boolean {
        val q = query.trim()
        if (!connected || q.isEmpty()) return false
        val rid = client.sendVaultQuery("@op:unified_search|${cleanPipe(q)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.UNIFIED_SEARCH
        return rid > 0
    }

    fun addMemoryFact(scope: String, key: String, value: String, category: String = "fact"): Boolean =
        sendCompanionOp("memory_add|${cleanPipe(scope)}|${cleanPipe(key)}|${cleanPipe(value)}|${cleanPipe(category)}")

    fun forgetMemoryFact(idOrQuery: String): Boolean =
        sendCompanionOp("memory_forget|${cleanPipe(idOrQuery)}")

    fun forgetKgEdge(edgeId: Long): Boolean =
        sendCompanionOp("kg_forget|$edgeId")

    // ---------- Headless Phone Chat & Voice-to-Chat (NEVER wakes desktop HUD/speakers) ----------

    fun sendChatMessage(rawText: String) {
        val text = rawText.trim()
        if (text.isEmpty()) return
        ttsPlayer.stop()
        streamedTtsSentLen = 0
        streamedTtsActive = false
        clearStreamingReply()
        chatStore.appendMessage(ChatSessionStore.Role.USER, text)
        for (o in observers) o.onChatUpdated()

        if (!connected) {
            chatStore.appendMessage(
                ChatSessionStore.Role.ASSISTANT,
                "Desktop server is offline. Pair or reconnect in Settings.",
            )
            for (o in observers) o.onChatUpdated()
            setMascot(MascotState.ALERT, "Offline")
            return
        }
        chatInFlight = true
        setMascot(MascotState.POLISHING, "Thinking")
        val id = client.sendChatReq(VwpProtocol.CHAT_OP_TURN, text, cfg.lang)
        if (id == 0) {
            chatInFlight = false
            setMascot(MascotState.ALERT, "Send failed")
        }
    }

    fun replayReply(text: String) {
        if (!connected) {
            for (o in observers) o.onToast("Desktop server offline")
            return
        }
        ttsPlayer.stop()
        requestPhoneTts(ChatSessionStore.cleanProse(text))
    }

    fun testVoiceOnPhone() {
        if (!connected) {
            for (o in observers) o.onToast("Connect to desktop server first")
            return
        }
        ttsPlayer.stop()
        val sample = if (cfg.lang.startsWith("tr", ignoreCase = true)) {
            "Merhaba, ben Rosie. Telefon ses çıkışı net çalışıyor."
        } else {
            "Hi, I am Rosie. Your phone voice playback is working clearly."
        }
        requestPhoneTts(sample)
    }

    fun startVoiceChatCapture(): Boolean {
        if (!connected) {
            for (o in observers) o.onToast("Connect to desktop server first")
            return false
        }
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) {
            stopMicCapture(cancel = false)
            return true
        }
        val winIncog = cfg.incognito || chatStore.activeWindow().incognito
        // Strictly phone-local: desktopMic = false so desktop NEVER pastes or speaks!
        val chatProfile = if (cfg.trustDeviceAsOwner) "chat@trusted" else "chat"
        val seq = client.startSession(
            config = cfg,
            appProfile = chatProfile,
            desktopMic = false,
            incognito = winIncog,
        )
        if (seq <= 0) {
            for (o in observers) o.onToast("Server unavailable")
            return false
        }
        vad.reset()
        autoStopScheduled.set(false)
        clearLivePreview()

        val recorder = RosieMicRecorder { samples, count, _ ->
            client.feedPcm(samples, count)
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
            if (cfg.autoSendVoice && vad.feed(samples, count, RosieAudioEncoder.SAMPLE_RATE)) {
                if (autoStopScheduled.compareAndSet(false, true)) {
                    mainHandler.post {
                        if (micTarget == MicTarget.VOICE_CHAT) {
                            stopMicCapture(cancel = false)
                        }
                    }
                }
            }
        }
        if (!recorder.start()) {
            client.cancelSession()
            for (o in observers) o.onToast("Microphone unavailable")
            return false
        }
        mic = recorder
        micTarget = MicTarget.VOICE_CHAT
        activeSessionTarget = MicTarget.VOICE_CHAT
        setMascot(MascotState.LISTENING, "Listening")
        return true
    }

    // ---------- Explicit Opt-In Remote Dictate to Desktop (`VWP_FLAG_DESKTOP_MIC`) ----------

    fun startRemoteDictate(): Boolean {
        if (!connected) {
            for (o in observers) o.onToast("Connect to desktop server first")
            return false
        }
        ttsPlayer.stop()
        if (micTarget == MicTarget.REMOTE_DICTATE) {
            stopMicCapture(cancel = false)
            return true
        }
        if (micTarget != MicTarget.NONE) {
            stopMicCapture(cancel = true)
        }
        val dictProfile = if (cfg.trustDeviceAsOwner) "prose@trusted" else "prose"
        val seq = client.startSession(
            config = cfg,
            appProfile = dictProfile,
            desktopMic = true,
            incognito = cfg.incognito,
        )
        if (seq <= 0) {
            for (o in observers) o.onToast("Server unavailable")
            return false
        }
        vad.reset()
        autoStopScheduled.set(false)
        clearLivePreview()

        val recorder = RosieMicRecorder { samples, count, _ ->
            client.feedPcm(samples, count)
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
            if (cfg.autoSendVoice && vad.feed(samples, count, RosieAudioEncoder.SAMPLE_RATE)) {
                if (autoStopScheduled.compareAndSet(false, true)) {
                    mainHandler.post {
                        if (micTarget == MicTarget.REMOTE_DICTATE) {
                            stopMicCapture(cancel = false)
                        }
                    }
                }
            }
        }
        if (!recorder.start()) {
            client.cancelSession()
            for (o in observers) o.onToast("Microphone unavailable")
            return false
        }
        mic = recorder
        micTarget = MicTarget.REMOTE_DICTATE
        activeSessionTarget = MicTarget.REMOTE_DICTATE
        setMascot(MascotState.LISTENING, "Dictating to desktop")
        return true
    }

    private fun clearEnrollmentState() {
        enrollTickRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollTickRunnable = null
        enrollNextStepRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollNextStepRunnable = null
        enrollingProfile = null
        enrollProfileId = null
        enrollSecondsLeft = 0
        enrollStepIndex = 0
        enrollPromptTitle = ""
        enrollPromptText = ""
        enrollWaitingRetry = false
        for (i in enrollStepClips.indices) enrollStepClips[i] = null
        enrollCurBuf = ShortArray(0)
        enrollCurLen = 0
        enrollCurActiveFrames = 0
    }

    private fun enrollPromptFor(stepIdx: Int): Pair<String, String> {
        val isTr = cfg.lang.startsWith("tr", ignoreCase = true)
        val hasTrSecondary = serverSettings.secondaryLang.startsWith("tr", ignoreCase = true)
        val hasEnSecondary = serverSettings.secondaryLang.startsWith("en", ignoreCase = true)
        return if (isTr) {
            when (stepIdx) {
                0 -> "Normal ton" to "Merhaba Rosie, bugün çalışma alanımı düzenliyorum, notlarıma göz atıyorum ve yeni projem için hazırlanıyorum."
                1 -> "Kısa komutlar" to "Terminali aç. İkinci çalışma alanına geç. On dakikalık zamanlayıcı kur. Kasamda tasarım notlarını ara."
                2 -> "Daha yüksek · uzaktan" to "Rosie, müziği duraklat, çalışma lambasını yak ve bugün takvimimde hangi toplantıların olduğunu bana söyle."
                else -> if (hasEnSecondary) {
                    "Soft · English" to "Sometimes I switch to English and speak quietly late at night, so learning my calm bilingual tone helps you recognize me reliably anytime."
                } else {
                    "Kısık · yakın ton" to "Bazen geceleri çok alçak ve sakin bir sesle konuşurum, bu yüzden sakin tonumu öğrenmen beni her zaman doğru tanımanı sağlar."
                }
            }
        } else {
            when (stepIdx) {
                0 -> "Normal voice" to "Hey Rosie, today I am organizing my workspace, checking my notes, and getting ready to focus on my next project."
                1 -> "Quick commands" to "Open my terminal. Switch to workspace two. Set a ten minute timer. Search my vault for design notes."
                2 -> "Louder · step back" to "Rosie, pause the music, turn on the desk lamp, and tell me what meetings are on my schedule today."
                else -> if (hasTrSecondary) {
                    "Soft · Türkçe" to "Bazen geceleri Türkçe ve daha sakin bir tonda konuşurum, bu yüzden her iki dildeki sesimi öğrenmen beni her zaman doğru tanımanı sağlar."
                } else {
                    "Soft · close voice" to "Sometimes I speak quietly late at night, so learning my calm tone helps you recognize me reliably anytime."
                }
            }
        }
    }

    fun startVoiceEnrollment(profileName: String): Boolean {
        if (!connected) {
            for (o in observers) o.onToast("Connect to desktop server first")
            return false
        }
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
        clearEnrollmentState()

        val cleanName = profileName.trim().take(23).ifEmpty { "You" }
        enrollProfileId = cleanName
        enrollingProfile = cleanName
        enrollTotalSteps = 4
        return beginEnrollStep(0)
    }

    fun retryEnrollStep(): Boolean {
        if (enrollingProfile == null) return false
        return beginEnrollStep(enrollStepIndex)
    }

    fun cancelVoiceEnrollment() {
        val wasRecording = (micTarget == MicTarget.ENROLL_VOICE)
        if (wasRecording) {
            stopMicCapture(cancel = true)
        } else {
            if (activeSessionTarget == MicTarget.ENROLL_VOICE) {
                activeSessionTarget = MicTarget.NONE
                client.cancelSession()
            }
            clearEnrollmentState()
            setMascot(MascotState.CANCELLED, "Cancelled")
        }
    }

    private fun beginEnrollStep(stepIdx: Int): Boolean {
        val name = enrollingProfile ?: return false
        enrollTickRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollTickRunnable = null
        enrollNextStepRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollNextStepRunnable = null
        mic?.stop()
        mic = null

        val (title, prompt) = enrollPromptFor(stepIdx)
        enrollStepIndex = stepIdx
        enrollPromptTitle = title
        enrollPromptText = prompt
        enrollSecondsLeft = 10
        enrollWaitingRetry = false
        enrollCurBuf = ShortArray(RosieAudioEncoder.SAMPLE_RATE * 11)
        enrollCurLen = 0
        enrollCurActiveFrames = 0

        val recorder = RosieMicRecorder { samples, count, lvl ->
            val cap = enrollCurBuf.size
            val rem = cap - enrollCurLen
            val take = if (count < rem) count else rem
            if (take > 0) {
                System.arraycopy(samples, 0, enrollCurBuf, enrollCurLen, take)
                enrollCurLen += take
            }
            if (lvl > 0.08f) enrollCurActiveFrames++
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
        }
        if (!recorder.start()) {
            clearEnrollmentState()
            for (o in observers) o.onToast("Microphone unavailable")
            return false
        }
        mic = recorder
        micTarget = MicTarget.ENROLL_VOICE
        setMascot(MascotState.LISTENING, "${stepIdx + 1}/4 · 10s")

        val tick = object : Runnable {
            override fun run() {
                if (micTarget != MicTarget.ENROLL_VOICE || enrollingProfile != name) return
                val next = enrollSecondsLeft - 1
                if (next <= 0) {
                    enrollSecondsLeft = 0
                    finishEnrollStep()
                } else {
                    enrollSecondsLeft = next
                    setMascot(MascotState.LISTENING, "${stepIdx + 1}/4 · ${next}s")
                    mainHandler.postDelayed(this, 1000L)
                }
            }
        }
        enrollTickRunnable = tick
        mainHandler.postDelayed(tick, 1000L)
        return true
    }

    private fun finishEnrollStep() {
        val name = enrollingProfile ?: return
        val stepIdx = enrollStepIndex
        enrollTickRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollTickRunnable = null
        micTarget = MicTarget.NONE
        mic?.stop()
        mic = null
        val zero = MascotAudioFrame()
        for (o in observers) o.onAudioFrame(zero)

        // Require at least ~1.2 s of active speech in the 10-second prompt
        if (enrollCurLen < RosieAudioEncoder.SAMPLE_RATE * 2 || enrollCurActiveFrames < 45) {
            enrollWaitingRetry = true
            setMascot(MascotState.ALERT, "Speak louder · retry")
            for (o in observers) o.onToast("Prompt ${stepIdx + 1}/4 was too quiet — tap Retry")
            return
        }

        enrollStepClips[stepIdx] = enrollCurBuf.copyOf(enrollCurLen)
        enrollCurBuf = ShortArray(0)
        enrollCurLen = 0

        if (stepIdx + 1 < enrollTotalSteps) {
            val nextIdx = stepIdx + 1
            val (nextTitle, nextPrompt) = enrollPromptFor(nextIdx)
            enrollStepIndex = nextIdx
            enrollPromptTitle = nextTitle
            enrollPromptText = nextPrompt
            enrollSecondsLeft = 10
            setMascot(MascotState.POLISHING, "Next: ${nextIdx + 1}/4")
            val adv = Runnable {
                if (enrollingProfile == name && !enrollWaitingRetry) {
                    beginEnrollStep(nextIdx)
                }
            }
            enrollNextStepRunnable = adv
            mainHandler.postDelayed(adv, 900L)
        } else {
            uploadCombinedEnrollment(name)
        }
    }

    private fun uploadCombinedEnrollment(profileName: String) {
        val clips = enrollStepClips.mapNotNull { it }
        if (clips.isEmpty()) {
            clearEnrollmentState()
            for (o in observers) o.onToast("No audio captured")
            return
        }
        val seq = client.startSession(
            config = cfg.copy(previewEnabled = false),
            appProfile = "@enroll:$profileName",
            desktopMic = false,
            incognito = false,
        )
        if (seq <= 0) {
            clearEnrollmentState()
            for (o in observers) o.onToast("Server unavailable")
            return
        }
        activeSessionTarget = MicTarget.ENROLL_VOICE
        setMascot(MascotState.POLISHING, "Saving 40s voiceprint")
        Thread({
            try {
                val frameSize = RosieAudioEncoder.FRAME_SAMPLES
                val chunk = ShortArray(frameSize)
                for (clip in clips) {
                    var off = 0
                    while (off < clip.size) {
                        val n = minOf(frameSize, clip.size - off)
                        System.arraycopy(clip, off, chunk, 0, n)
                        client.feedPcm(chunk, n)
                        off += n
                    }
                }
                client.stopSession()
            } catch (_: Throwable) {
                mainHandler.post {
                    clearEnrollmentState()
                    activeSessionTarget = MicTarget.NONE
                    setMascot(MascotState.ALERT, "Upload failed")
                    for (o in observers) o.onToast("Failed to send enrollment audio")
                }
            }
        }, "rosie-enroll-tx").start()
    }

    fun stopMicCapture(cancel: Boolean = false) {
        val target = micTarget
        micTarget = MicTarget.NONE
        enrollTickRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollTickRunnable = null
        enrollNextStepRunnable?.let { mainHandler.removeCallbacks(it) }
        enrollNextStepRunnable = null
        mic?.stop()
        mic = null
        autoStopScheduled.set(false)
        val zero = MascotAudioFrame()
        for (o in observers) o.onAudioFrame(zero)

        when (target) {
            MicTarget.VOICE_CHAT -> {
                if (cancel) {
                    activeSessionTarget = MicTarget.NONE
                    clearLivePreview()
                    client.cancelSession()
                    setMascot(MascotState.CANCELLED, "Cancelled")
                } else {
                    client.stopSession()
                    setMascot(MascotState.POLISHING, "Transcribing")
                }
            }
            MicTarget.REMOTE_DICTATE -> {
                if (cancel) {
                    activeSessionTarget = MicTarget.NONE
                    clearLivePreview()
                    client.cancelSession()
                    setMascot(MascotState.CANCELLED, "Cancelled")
                } else {
                    client.stopSession()
                    setMascot(MascotState.POLISHING, "Typing on desktop")
                }
            }
            MicTarget.ENROLL_VOICE -> {
                if (cancel) {
                    clearEnrollmentState()
                    if (activeSessionTarget == MicTarget.ENROLL_VOICE) {
                        activeSessionTarget = MicTarget.NONE
                        client.cancelSession()
                    }
                    setMascot(MascotState.CANCELLED, "Cancelled")
                } else {
                    finishEnrollStep()
                }
            }
            MicTarget.NONE -> Unit
        }
    }

    // ---------- Live Screen Sharing & Direct Remote Input (VWP1.3 / VWP1.4) ----------

    val supportsLiveScreen: Boolean
        get() = lastHello?.hasExtCap(VwpProtocol.EXT_CAP_SCREEN) == true

    val supportsRemoteInput: Boolean
        get() = lastHello?.hasExtCap(VwpProtocol.EXT_CAP_REMOTE_INPUT) == true

    val supportsUdpMedia: Boolean
        get() = lastHello?.hasExtCap(VwpProtocol.EXT_CAP_UDP_MEDIA) == true

    val supportsDesktopAudio: Boolean
        get() = lastHello?.hasExtCap(VwpProtocol.EXT_CAP_DESKTOP_AUDIO) == true

    val supportsClipboard: Boolean
        get() = lastHello?.hasExtCap(VwpProtocol.EXT_CAP_CLIPBOARD) == true

    private var pendingUdpSocket: java.net.DatagramSocket? = null

    private fun startUdpClient(
        host: String,
        udpPort: Int,
        sessionId: Int,
        key: ByteArray,
        lanIp: String = "",
        usbIp: String = "",
    ) {
        val preBound = pendingUdpSocket
        pendingUdpSocket = null
        closeUdpClient()
        if (host.isBlank() || udpPort <= 0 || sessionId == 0) {
            runCatching { preBound?.close() }
            return
        }
        val next = RosieUdpMediaClient(
            host = host,
            udpPort = udpPort,
            sessionId = sessionId,
            key = key,
            lanHost = lanIp,
            usbHost = usbIp,
            preBoundSocket = preBound,
            onVideoFrame = { msg -> routeIncomingScreenFrame(msg) },
            onAudioPacket = { msg -> routeIncomingScreenAudio(msg) },
            onUdpStateChanged = { ready ->
                mainHandler.post {
                    isUdpMediaActive = ready
                    if (!ready) {
                        isDirectLanUdp = false
                        udpTransportTier = dev.rosie.android.core.UdpPathTier.WAN
                    }
                    for (o in observers) o.onScreenStreamChanged()
                }
            },
            onDirectLanChanged = { directLan ->
                mainHandler.post {
                    isDirectLanUdp = directLan
                    for (o in observers) o.onScreenStreamChanged()
                }
            },
            onTransportTierChanged = { tier ->
                mainHandler.post {
                    udpTransportTier = tier
                    for (o in observers) o.onScreenStreamChanged()
                }
            },
            onUnrecoverableVideoLoss = { droppedSeq ->
                // UDP client already fired immediate PKT_IDR_NACK — mark continuity without double-NACKing!
                hwVideoDecoder.notifyPacketLoss(droppedSeq, sendNack = false)
                if (connected && !isUdpMediaActive) {
                    client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
                }
            },
            onGamepadRumble = { padId, lowFreq, highFreq, durationMs ->
                triggerGamepadRumble(padId, lowFreq, highFreq, durationMs)
            },
        )
        val scInit = liveStreamConfig.normalized()
        next.setNetProfile(scInit.netProfile.enableArq, scInit.netProfile.graceMs)
        udpClient = next
        next.start()
    }

    private fun closeUdpClient() {
        val prev = udpClient
        udpClient = null
        prev?.close()
        val pb = pendingUdpSocket
        pendingUdpSocket = null
        runCatching { pb?.close() }
        isUdpMediaActive = false
        isDirectLanUdp = false
    }

    private fun sendMediaSetupLocked() {
        if (!connected) return
        var localPort = 0
        var localLanIp = ""
        if (supportsUdpMedia) {
            runCatching { pendingUdpSocket?.close() }
            pendingUdpSocket = null
            try {
                val ds = java.net.DatagramSocket()
                localPort = ds.localPort
                localLanIp = dev.rosie.android.net.RosieUdpCrypto.detectLocalLanIpv4()
                pendingUdpSocket = ds
            } catch (_: Throwable) {
                localPort = 0
                localLanIp = ""
            }
        }
        val effectivePref = if (screenCodecChoice == ScreenCodecChoice.AUTO) {
            val h = lastHello
            val hostSet = buildSet {
                if (h == null || h.hasExtCap(VwpProtocol.EXT_CAP_H264)) add(VwpProtocol.SCODEC_H264)
                if (h == null || h.hasExtCap(VwpProtocol.EXT_CAP_HEVC)) add(VwpProtocol.SCODEC_HEVC)
                if (h != null && h.hasExtCap(VwpProtocol.EXT_CAP_AV1)) add(VwpProtocol.SCODEC_AV1)
            }
            dev.rosie.android.core.CodecSpeedSelector.pickAutoCodec(
                clientProfiles = clientHwCodecProfiles,
                hostSupportedWireCodecs = hostSet,
                prefer10Bit = liveStreamConfig.hdr10Bit,
            )
        } else {
            screenCodecChoice.wireCodec
        }
        client.sendMediaSetup(
            codecMask = clientHwCodecMask,
            codecPref = effectivePref,
            wantUdp = supportsUdpMedia,
            wantAudio = desktopAudioEnabled && supportsDesktopAudio,
            localUdpPort = localPort,
            localLanIp = localLanIp,
        )
    }

    private fun streamPrefs() = appContext.getSharedPreferences("rosie_stream_prefs", Context.MODE_PRIVATE)

    private fun loadSavedStreamConfig(): LiveStreamConfig {
        val p = streamPrefs()
        val resName = p.getString("res_cap", StreamResCap.NATIVE.name)
        val resCap = StreamResCap.entries.firstOrNull { it.name == resName } ?: StreamResCap.NATIVE
        val fps = p.getInt("target_fps", 60).coerceIn(15, 120)
        val autoBr = p.getBoolean("auto_bitrate", true)
        val minMb = p.getFloat("min_mbps", 3.0f)
        val maxMb = p.getFloat("max_mbps", 14.0f)
        val scaleName = p.getString("scale_mode", dev.rosie.android.core.StreamScaleMode.FIT.name)
        val scaleMode = dev.rosie.android.core.StreamScaleMode.entries.firstOrNull { it.name == scaleName }
            ?: dev.rosie.android.core.StreamScaleMode.FIT
        val hdr10 = p.getBoolean("hdr10_bit", false)
        val keepAwake = p.getBoolean("keep_screen_awake", true)
        val matchAspect = p.getBoolean("match_device_aspect", true)
        val profName = p.getString("net_profile", dev.rosie.android.core.StreamNetProfile.LAN.name)
        val netProfile = dev.rosie.android.core.StreamNetProfile.entries.firstOrNull { it.name == profName }
            ?: dev.rosie.android.core.StreamNetProfile.LAN
        val dmodeName = p.getString("display_mode", dev.rosie.android.core.StreamDisplayMode.MIRROR_AUTO.name)
        val displayMode = dev.rosie.android.core.StreamDisplayMode.entries.firstOrNull { it.name == dmodeName }
            ?: dev.rosie.android.core.StreamDisplayMode.MIRROR_AUTO
        val pacing = dev.rosie.android.core.FramePacingMode.fromName(p.getString("frame_pacing", null))
        val multiSlice = p.getBoolean("multi_slice_encode", true)
        val chroma444 = p.getBoolean("chroma_444", false)
        return LiveStreamConfig(
            resCap, fps, autoBr, minMb, maxMb, scaleMode, hdr10, keepAwake, matchAspect,
            netProfile, displayMode, pacing, multiSlice, chroma444,
        ).normalized()
    }

    private fun loadSavedCodecChoice(): ScreenCodecChoice {
        val name = streamPrefs().getString("codec_choice", ScreenCodecChoice.AUTO.name)
        return ScreenCodecChoice.entries.firstOrNull { it.name == name } ?: ScreenCodecChoice.AUTO
    }

    private fun loadSavedPointerMode(): RemotePointerMode {
        val name = streamPrefs().getString("pointer_mode", RemotePointerMode.TRACKPAD.name)
        return RemotePointerMode.entries.firstOrNull { it.name == name } ?: RemotePointerMode.TRACKPAD
    }

    private fun saveStreamSettings(cfg: LiveStreamConfig, codec: ScreenCodecChoice) {
        val norm = cfg.normalized()
        streamPrefs().edit()
            .putString("res_cap", norm.resCap.name)
            .putInt("target_fps", norm.targetFps)
            .putBoolean("auto_bitrate", norm.autoBitrate)
            .putFloat("min_mbps", norm.minBitrateMbps)
            .putFloat("max_mbps", norm.maxBitrateMbps)
            .putString("scale_mode", norm.scaleMode.name)
            .putBoolean("hdr10_bit", norm.hdr10Bit)
            .putBoolean("keep_screen_awake", norm.keepScreenAwake)
            .putBoolean("match_device_aspect", norm.matchDeviceAspect)
            .putString("net_profile", norm.netProfile.name)
            .putString("display_mode", norm.displayMode.name)
            .putString("frame_pacing", norm.framePacingMode.name)
            .putBoolean("multi_slice_encode", norm.multiSliceEncode)
            .putBoolean("chroma_444", norm.chroma444)
            .putString("codec_choice", codec.name)
            .apply()
    }

    fun setPointerMode(mode: RemotePointerMode) {
        pointerMode = mode
        streamPrefs().edit().putString("pointer_mode", mode.name).apply()
        for (o in observers) o.onScreenStreamChanged()
    }

    private fun streamCtrlFlags(sc: LiveStreamConfig): Int {
        var f = 0
        if (sc.autoBitrate) f = f or VwpProtocol.SCTRL_FLAG_AUTO_QUALITY
        if (sc.resCap == StreamResCap.NATIVE) f = f or VwpProtocol.SCTRL_FLAG_NATIVE_RES
        if (sc.hdr10Bit) f = f or VwpProtocol.SCTRL_FLAG_HDR10_P010
        if (sc.matchDeviceAspect) f = f or VwpProtocol.SCTRL_FLAG_MATCH_ASPECT
        if (sc.multiSliceEncode) f = f or VwpProtocol.SCTRL_FLAG_MULTI_SLICE
        if (sc.chroma444) f = f or VwpProtocol.SCTRL_FLAG_CHROMA_444
        return f
    }

    private fun clientLandscapeViewportPx(): Pair<Int, Int> {
        val dm = appContext.resources.displayMetrics
        val w = dm.widthPixels.coerceAtLeast(320)
        val h = dm.heightPixels.coerceAtLeast(240)
        return if (w >= h) Pair(w, h) else Pair(h, w)
    }

    private fun acquireLowLatencyWifiLock() {
        runCatching {
            if (wifiLock?.isHeld == true) return
            val wm = appContext.applicationContext.getSystemService(Context.WIFI_SERVICE) as? WifiManager ?: return
            val mode = if (Build.VERSION.SDK_INT >= 29) {
                WifiManager.WIFI_MODE_FULL_LOW_LATENCY
            } else {
                @Suppress("DEPRECATION")
                WifiManager.WIFI_MODE_FULL_HIGH_PERF
            }
            val lock = wm.createWifiLock(mode, "Rosie:LiveScreen")
            lock.setReferenceCounted(false)
            lock.acquire()
            wifiLock = lock
        }
    }

    private fun releaseLowLatencyWifiLock() {
        runCatching {
            val lock = wifiLock
            wifiLock = null
            if (lock != null && lock.isHeld) lock.release()
        }
    }

    private fun cancelStreamWatchdogs() {
        streamWatchdog1?.let { mainHandler.removeCallbacks(it) }
        streamWatchdog2?.let { mainHandler.removeCallbacks(it) }
        streamWatchdog1 = null
        streamWatchdog2 = null
    }

    fun startScreenStream(preset: ScreenPreset = screenPreset, winId: Long = activeScreenWinId): Boolean {
        screenPreset = preset
        activeScreenWinId = winId
        wantScreenStream = true
        cancelStreamWatchdogs()
        if (!connected) {
            isScreenStreaming = false
            screenCompositor.setActive(false)
            hwVideoDecoder.setActive(false)
            closeUdpClient()
            releaseLowLatencyWifiLock()
            if (cfg.isConfigured) {
                client.connect(cfg)
            }
            for (o in observers) o.onScreenStreamChanged()
            return false
        }
        val sc = liveStreamConfig.normalized()
        acquireLowLatencyWifiLock()
        lastStreamConnEpoch = client.connectionEpoch
        lastVideoFrameRxMs = 0L
        screenCompositor.setActive(true)
        hwVideoDecoder.setTargetFps(sc.targetFps)
        hwVideoDecoder.setFramePacingMode(sc.framePacingMode)
        hwVideoDecoder.setActive(true)
        isScreenStreaming = true
        // Negotiate hardware codec (AV1/HEVC/H.264/JPEG) + AEAD-UDP + Audio BEFORE starting stream!
        sendMediaSetupLocked()
        val (cliW, cliH) = if (sc.matchDeviceAspect) clientLandscapeViewportPx() else Pair(0, 0)
        val ok = client.sendScreenCtrl(
            op = VwpProtocol.SCTRL_START,
            targetFps = sc.targetFps,
            quality = sc.jpegQuality,
            flags = streamCtrlFlags(sc),
            maxDim = sc.resCap.maxDim,
            winId = winId,
            minBitrateKbps = sc.minBitrateKbps,
            maxBitrateKbps = sc.maxBitrateKbps,
            clientW = cliW,
            clientH = cliH,
            netProfile = sc.netProfile.wireId,
            displayMode = sc.displayMode.wireId,
        )
        if (ok) {
            client.sendScreenCtrl(op = VwpProtocol.SCTRL_LIST_WINDOWS)
            // Self-healing post-resume watchdogs: guarantee fast IDR if SurfaceView/UDP finished
            // slightly late, and automatically bounce a silent/half-open TLS socket after 2s!
            val startEpoch = lastStreamConnEpoch
            val w1 = Runnable {
                if (wantScreenStream && isScreenStreaming && connected &&
                    lastStreamConnEpoch == startEpoch && lastVideoFrameRxMs == 0L
                ) {
                    client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
                }
            }
            val w2 = Runnable {
                if (wantScreenStream && isScreenStreaming && connected &&
                    lastStreamConnEpoch == startEpoch && lastVideoFrameRxMs == 0L
                ) {
                    client.verifyAliveOrReconnect(cfg, timeoutMs = 800L)
                    sendMediaSetupLocked()
                    val (rw, rh) = if (sc.matchDeviceAspect) clientLandscapeViewportPx() else Pair(0, 0)
                    client.sendScreenCtrl(
                        op = VwpProtocol.SCTRL_START,
                        targetFps = sc.targetFps,
                        quality = sc.jpegQuality,
                        flags = streamCtrlFlags(sc),
                        maxDim = sc.resCap.maxDim,
                        winId = activeScreenWinId,
                        minBitrateKbps = sc.minBitrateKbps,
                        maxBitrateKbps = sc.maxBitrateKbps,
                        clientW = rw,
                        clientH = rh,
                        netProfile = sc.netProfile.wireId,
                        displayMode = sc.displayMode.wireId,
                    )
                }
            }
            streamWatchdog1 = w1
            streamWatchdog2 = w2
            mainHandler.postDelayed(w1, 600L)
            mainHandler.postDelayed(w2, 2000L)
        } else {
            isScreenStreaming = false
            screenCompositor.setActive(false)
            hwVideoDecoder.setActive(false)
            closeUdpClient()
            releaseLowLatencyWifiLock()
            if (cfg.isConfigured) {
                client.connect(cfg)
            }
        }
        for (o in observers) o.onScreenStreamChanged()
        return ok
    }

    fun togglePcMicBridge(): Boolean {
        if (pcMicBridgeEnabled) {
            pcMicBridgeEnabled = false
            pcMicSender.stop()
        } else {
            if (!isScreenStreaming || !connected) return false
            pcMicBridgeEnabled = pcMicSender.start()
        }
        for (o in observers) o.onScreenStreamChanged()
        return pcMicBridgeEnabled
    }

    fun pauseScreenStreamWarm() {
        if (!isScreenStreaming || warmPaused) return
        warmPaused = true
        warmPauseExpiryRunnable?.let { mainHandler.removeCallbacks(it) }
        if (connected) {
            client.sendScreenCtrl(op = VwpProtocol.SCTRL_PAUSE)
            client.sendRemoteInput(kind = VwpProtocol.RINPUT_RELEASE_ALL)
        }
        val exp = Runnable {
            if (warmPaused) {
                warmPaused = false
                stopScreenStream()
            }
        }
        warmPauseExpiryRunnable = exp
        mainHandler.postDelayed(exp, 20_000L)
    }

    fun resumeScreenStreamWarm() {
        if (!warmPaused) return
        warmPaused = false
        warmPauseExpiryRunnable?.let { mainHandler.removeCallbacks(it) }
        warmPauseExpiryRunnable = null
        if (!wantScreenStream) return
        if (connected && isScreenStreaming) {
            client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
            for (o in observers) o.onScreenStreamChanged()
        } else {
            startScreenStream(screenPreset, activeScreenWinId)
        }
    }

    fun stopScreenStream() {
        warmPaused = false
        warmPauseExpiryRunnable?.let { mainHandler.removeCallbacks(it) }
        warmPauseExpiryRunnable = null
        val wasStreaming = isScreenStreaming
        wantScreenStream = false
        isScreenStreaming = false
        cancelStreamWatchdogs()
        screenCompositor.setActive(false)
        hwVideoDecoder.setActive(false)
        closeUdpClient()
        releaseLowLatencyWifiLock()
        desktopAudio.setEnabled(false)
        desktopAudioEnabled = false
        if (pcMicBridgeEnabled) {
            pcMicBridgeEnabled = false
            pcMicSender.stop()
        }
        if (connected && wasStreaming) {
            client.sendScreenCtrl(op = VwpProtocol.SCTRL_STOP)
            client.sendRemoteInput(kind = VwpProtocol.RINPUT_RELEASE_ALL)
        }
        for (o in observers) o.onScreenStreamChanged()
    }

    fun setScreenCodecChoice(choice: ScreenCodecChoice) {
        updateLiveStreamConfig(liveStreamConfig, choice)
    }

    fun updateLiveStreamConfig(nextCfg: LiveStreamConfig, nextCodec: ScreenCodecChoice = screenCodecChoice) {
        val norm = nextCfg.normalized()
        val codecChanged = nextCodec != screenCodecChoice
        liveStreamConfig = norm
        screenCodecChoice = nextCodec
        saveStreamSettings(norm, nextCodec)
        hwVideoDecoder.setTargetFps(norm.targetFps)
        hwVideoDecoder.setFramePacingMode(norm.framePacingMode)
        udpClient?.setNetProfile(norm.netProfile.enableArq, norm.netProfile.graceMs)
        if (connected && isScreenStreaming) {
            if (codecChanged) {
                sendMediaSetupLocked()
            }
            val (cw, ch) = if (norm.matchDeviceAspect) clientLandscapeViewportPx() else Pair(0, 0)
            client.sendScreenCtrl(
                op = VwpProtocol.SCTRL_CONFIG,
                targetFps = norm.targetFps,
                quality = norm.jpegQuality,
                flags = streamCtrlFlags(norm),
                maxDim = norm.resCap.maxDim,
                winId = activeScreenWinId,
                minBitrateKbps = norm.minBitrateKbps,
                maxBitrateKbps = norm.maxBitrateKbps,
                clientW = cw,
                clientH = ch,
                netProfile = norm.netProfile.wireId,
                displayMode = norm.displayMode.wireId,
            )
            client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
        }
        for (o in observers) o.onScreenStreamChanged()
    }

    fun toggleDesktopAudio(): Boolean {
        val next = !desktopAudioEnabled
        if (next && !supportsDesktopAudio) {
            for (o in observers) o.onToast("Desktop audio not available on host")
            return false
        }
        desktopAudioEnabled = next
        desktopAudio.setEnabled(next)
        if (connected && isScreenStreaming) {
            sendMediaSetupLocked()
        }
        for (o in observers) o.onScreenStreamChanged()
        return next
    }

    fun sendClipboardToDesktop(): Boolean {
        if (!connected) return false
        val text = try {
            val cm = appContext.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
            cm?.primaryClip?.getItemAt(0)?.coerceToText(appContext)?.toString().orEmpty()
        } catch (_: Throwable) {
            ""
        }
        if (text.isEmpty()) {
            for (o in observers) o.onToast("Android clipboard is empty")
            return false
        }
        val ok = client.sendClipboard(VwpProtocol.CLIP_SET_HOST, text)
        if (ok) {
            for (o in observers) o.onToast("Sent clipboard to PC")
        }
        return ok
    }

    fun requestDesktopClipboard(): Boolean {
        if (!connected) return false
        return client.sendClipboard(VwpProtocol.CLIP_GET_HOST)
    }

    fun updateScreenPreset(preset: ScreenPreset) {
        screenPreset = preset
        val nextCfg = when (preset) {
            ScreenPreset.AUTO -> LiveStreamConfig(StreamResCap.NATIVE, 60, true, 3.0f, 14.0f)
            ScreenPreset.ULTRA_LOW -> LiveStreamConfig(StreamResCap.HD, 60, true, 1.5f, 5.0f)
            ScreenPreset.SHARP -> LiveStreamConfig(StreamResCap.NATIVE, 60, false, 18.0f, 24.0f)
        }
        updateLiveStreamConfig(nextCfg, screenCodecChoice)
    }

    fun selectScreenWindow(winId: Long) {
        activeScreenWinId = winId
        if (connected && isScreenStreaming) {
            client.sendScreenCtrl(
                op = VwpProtocol.SCTRL_SELECT_WINDOW,
                targetFps = screenPreset.targetFps,
                quality = screenPreset.quality,
                flags = if (screenPreset.autoQuality) 1 else 0,
                maxDim = screenPreset.maxDim,
                winId = winId,
            )
        }
        for (o in observers) o.onScreenStreamChanged()
    }

    fun requestScreenWindows(): Boolean {
        if (!connected) return false
        return client.sendScreenCtrl(op = VwpProtocol.SCTRL_LIST_WINDOWS)
    }

    fun requestScreenKeyframe(): Boolean {
        if (!connected || !isScreenStreaming) return false
        return client.sendScreenCtrl(op = VwpProtocol.SCTRL_KEYFRAME)
    }

    fun udpTelemetry(): dev.rosie.android.net.UdpMediaTelemetry =
        udpClient?.telemetry() ?: dev.rosie.android.net.UdpMediaTelemetry()

    private val padDeviceIds = IntArray(GamepadMapper.MAX_PADS) { -1 }

    fun registerGamepadDevice(padId: Int, inputDeviceId: Int) {
        if (padId in padDeviceIds.indices) {
            padDeviceIds[padId] = inputDeviceId
        }
    }

    fun sendGameKey(hidUsage: Int, pressed: Boolean): Boolean {
        if (!connected) return false
        val udp = udpClient
        return udp != null && udp.isReady && udp.sendGameKey(hidUsage, pressed)
    }

    fun sendGameRelMouse(dx: Int, dy: Int, wheelX: Int, wheelY: Int, buttonsMask: Int): Boolean {
        if (!connected) return false
        val udp = udpClient
        return udp != null && udp.isReady && udp.sendGameRelMouse(dx, dy, wheelX, wheelY, buttonsMask)
    }

    fun sendGamepadReport(st: GamepadState): Boolean {
        if (!connected) return false
        val udp = udpClient
        return udp != null && udp.isReady && udp.sendGamepadReport(
            padId = st.padId,
            padKind = st.padKind,
            buttons = st.buttons,
            lx = st.lx,
            ly = st.ly,
            rx = st.rx,
            ry = st.ry,
            lt = st.lt,
            rt = st.rt,
        )
    }

    private fun triggerGamepadRumble(padId: Int, lowFreq: Int, highFreq: Int, durationMs: Int) {
        runCatching {
            val amp = GamepadMapper.rumbleAmplitudeU8(lowFreq, highFreq)
            val dur = durationMs.coerceIn(0, 5000).toLong()
            val devId = if (padId in padDeviceIds.indices) padDeviceIds[padId] else -1
            if (Build.VERSION.SDK_INT >= 31 && devId >= 0) {
                val dev = InputDevice.getDevice(devId)
                val vm = dev?.vibratorManager
                if (vm != null && vm.vibratorIds.isNotEmpty()) {
                    if (amp <= 0 || dur <= 0L) {
                        vm.cancel()
                    } else {
                        val ids = vm.vibratorIds
                        val parallel = CombinedVibration.startParallel()
                        val loAmp = GamepadMapper.rumbleAmplitudeU8(lowFreq, 0).coerceAtLeast(1)
                        val hiAmp = GamepadMapper.rumbleAmplitudeU8(0, highFreq).coerceAtLeast(1)
                        for (i in ids.indices) {
                            val motorAmp = if (i == 0) loAmp else hiAmp
                            parallel.addVibrator(ids[i], VibrationEffect.createOneShot(dur, motorAmp))
                        }
                        vm.vibrate(parallel.combine())
                    }
                    return
                }
            }
            // Fallback to tablet/phone haptic motor so even touch/non-vibrating controllers feel rumble!
            if (Build.VERSION.SDK_INT >= 31) {
                val vm = appContext.getSystemService(Context.VIBRATOR_MANAGER_SERVICE) as? VibratorManager ?: return
                if (amp <= 0 || dur <= 0L) {
                    vm.cancel()
                } else {
                    vm.vibrate(CombinedVibration.createParallel(VibrationEffect.createOneShot(dur, amp)))
                }
            } else {
                @Suppress("DEPRECATION")
                val vib = appContext.getSystemService(Context.VIBRATOR_SERVICE) as? Vibrator ?: return
                if (amp <= 0 || dur <= 0L) {
                    vib.cancel()
                } else {
                    vib.vibrate(VibrationEffect.createOneShot(dur, amp))
                }
            }
        }
    }

    fun sendRemoteMove(xNorm: Int, yNorm: Int): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady && udp.sendPointerMove(VwpProtocol.RINPUT_MOVE, 0, x, y)) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_MOVE,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemotePointerDown(xNorm: Int, yNorm: Int, button: Int = 1): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_POINTER_DOWN, button = button, xNorm = x, yNorm = y)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_POINTER_DOWN,
            button = button,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemotePointerUp(xNorm: Int, yNorm: Int, button: Int = 1): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_POINTER_UP, button = button, xNorm = x, yNorm = y)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_POINTER_UP,
            button = button,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemoteClick(xNorm: Int, yNorm: Int, button: Int = 1): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_CLICK, button = button, xNorm = x, yNorm = y)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_CLICK,
            button = button,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemoteDoubleClick(xNorm: Int, yNorm: Int): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_DBLCLICK, button = 1, xNorm = x, yNorm = y)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_DBLCLICK,
            button = 1,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemoteRightClick(xNorm: Int, yNorm: Int): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_RIGHTCLICK, button = 3, xNorm = x, yNorm = y)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_RIGHTCLICK,
            button = 3,
            xNorm = x,
            yNorm = y,
        ) > 0
    }

    fun sendRemoteDrag(x1Norm: Int, y1Norm: Int, x2Norm: Int, y2Norm: Int, button: Int = 1): Boolean =
        connected && client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_DRAG,
            button = button,
            xNorm = x1Norm.coerceIn(0, 10000),
            yNorm = y1Norm.coerceIn(0, 10000),
            x2Norm = x2Norm.coerceIn(0, 10000),
            y2Norm = y2Norm.coerceIn(0, 10000),
        ) > 0

    fun sendRemoteScroll(xNorm: Int, yNorm: Int, dx: Int, dy: Int): Boolean {
        if (!connected) return false
        val x = xNorm.coerceIn(0, 10000)
        val y = yNorm.coerceIn(0, 10000)
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_SCROLL, xNorm = x, yNorm = y, dx = dx, dy = dy)
        ) {
            return true
        }
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_SCROLL,
            xNorm = x,
            yNorm = y,
            dx = dx,
            dy = dy,
        ) > 0
    }

    fun sendRemoteTypeText(text: String): Boolean {
        if (!connected || text.isEmpty()) return false
        val udp = udpClient
        if (udp != null && udp.isReady && text.length <= 64 &&
            udp.sendReliableInput(VwpProtocol.RINPUT_TYPE_UTF8, text = text)
        ) {
            return true
        }
        return client.sendRemoteInput(kind = VwpProtocol.RINPUT_TYPE_UTF8, text = text) > 0
    }

    fun sendRemoteKeyCombo(combo: String): Boolean {
        val c = combo.trim()
        if (!connected || c.isEmpty()) return false
        val udp = udpClient
        if (udp != null && udp.isReady &&
            udp.sendReliableInput(VwpProtocol.RINPUT_KEY_COMBO, text = c)
        ) {
            return true
        }
        return client.sendRemoteInput(kind = VwpProtocol.RINPUT_KEY_COMBO, text = c) > 0
    }

    fun focusDesktopWindow(winId: Long, titleHint: String = ""): Boolean {
        if (!connected) return false
        return client.sendRemoteInput(
            kind = VwpProtocol.RINPUT_FOCUS_WIN,
            winId = winId,
            text = titleHint,
        ) > 0
    }

    fun clearAgentStepLog() {
        agentStepLog = emptyList()
        for (o in observers) o.onAgentSnapChanged(agentSnap)
    }

    // ---------- Agent, Approval, Vault, Server Controls ----------

    fun sendAgentCommand(cmd: String, arg: String = ""): Boolean =
        sendCompanionOp("agent|${sanitizeArg(cmd)}|${sanitizeArg(arg)}")

    fun submitApproval(approved: Boolean, code: String) {
        val req = pendingApproval ?: return
        client.sendApprovalResp(req.reqId, approved, if (approved) code.trim() else "")
        pendingApproval = null
        setMascot(if (approved) MascotState.SENT else MascotState.CANCELLED, if (approved) "Approved" else "Denied")
        for (o in observers) o.onApprovalRequested(null)
    }

    fun queryVault(query: String): Boolean {
        val q = query.trim()
        pendingVaultQuery = q
        if (!connected) {
            for (o in observers) o.onVaultUpdated(false, "Desktop server offline")
            return false
        }
        val id = client.sendVaultQuery(q.ifEmpty { "*" })
        if (id > 0) pendingRpc[id] = RpcKind.VAULT_SEARCH
        return id > 0
    }

    fun refreshHistory(): Boolean {
        if (!connected) return false
        return client.requestHistory(0L, 45)
    }

    fun triggerPanicLock() {
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
        updateConfig { it.copy(incognito = true) }
        if (connected) {
            updateServerSetting("panic_lock", "1")
            sendAgentCommand("stop", "panic-lock")
            client.sendChatReq(VwpProtocol.CHAT_OP_END, "", cfg.lang)
        }
        setMascot(MascotState.ALERT, "Panic lock active")
        for (o in observers) o.onToast("Panic lock active")
    }

    fun stopActiveTurn() {
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) {
            stopMicCapture(cancel = true)
        }
        if (chatInFlight) {
            chatInFlight = false
            val partial = streamingMarkdownText.ifBlank { streamingReplyText }.trim()
            clearStreamingReply()
            if (partial.isNotEmpty()) {
                chatStore.appendMessage(ChatSessionStore.Role.ASSISTANT, partial)
                for (o in observers) o.onChatUpdated()
            }
        }
        streamedTtsSentLen = 0
        streamedTtsActive = false
        setMascot(MascotState.IDLE, defaultIdleWhisper())
    }

    fun addProviderTemplate(templateId: String, name: String, apiKey: String) {
        if (!connected) return
        val id = client.sendVaultQuery("@op:provider_template|${cleanPipe(templateId)}|${cleanPipe(name)}|${cleanPipe(apiKey)}")
        if (id > 0) pendingRpc[id] = RpcKind.OP
    }

    fun saveProvider(
        id: String,
        name: String,
        driver: String,
        baseUrl: String,
        apiKey: String,
        privacyZone: String,
        allowVaultToCloud: Boolean,
    ) {
        if (!connected) return
        val rid = client.sendVaultQuery(
            "@op:provider_save|${cleanPipe(id)}|${cleanPipe(name)}|${cleanPipe(driver)}|" +
                "${cleanPipe(baseUrl)}|${cleanPipe(apiKey)}|${cleanPipe(privacyZone)}|${if (allowVaultToCloud) "1" else "0"}",
        )
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun fetchProviderModels(providerId: String) {
        if (!connected) return
        pendingFetchProviderId = providerId
        val rid = client.sendVaultQuery("@op:provider_fetch|${cleanPipe(providerId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.PROVIDER_FETCH
    }

    fun saveModelSpec(id: String, displayName: String, providerId: String, wireModelId: String) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:model_save|${cleanPipe(id)}|${cleanPipe(displayName)}|${cleanPipe(providerId)}|${cleanPipe(wireModelId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun rebindModelProvider(modelId: String, newProviderId: String) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:model_rebind|${cleanPipe(modelId)}|${cleanPipe(newProviderId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun updateModelControl(modelId: String, key: String, value: String) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:model_ctrl|${cleanPipe(modelId)}|${cleanPipe(key)}|${cleanPipe(value)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun probeModel(modelId: String, testVision: Boolean = false) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:model_probe|${cleanPipe(modelId)}|${if (testVision) "1" else "0"}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun deleteModelSpec(modelId: String) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:model_delete|${cleanPipe(modelId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun deleteProvider(providerId: String) {
        if (!connected) return
        val rid = client.sendVaultQuery("@op:provider_delete|${cleanPipe(providerId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    fun setRoleBinding(role: String, primaryModelId: String, fallbackIds: List<String> = emptyList(), overrideThinking: String = "inherit") {
        if (!connected) return
        val fb = fallbackIds.joinToString(",") { cleanPipe(it) }
        val rid = client.sendVaultQuery("@op:bind_set|${cleanPipe(role)}|${cleanPipe(primaryModelId)}|$fb|${cleanPipe(overrideThinking)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.OP
    }

    // ---------- Full Meeting Assistant & Meeting Vault RPCs ----------

    fun startMeeting(mode: String = "dual"): Boolean = sendCompanionOp("mtg_start|${cleanPipe(mode)}")
    fun pauseMeeting(): Boolean = sendCompanionOp("mtg_pause")
    fun stopMeeting(templateName: String = ""): Boolean = sendCompanionOp("mtg_stop|${cleanPipe(templateName)}")
    fun cancelMeeting(): Boolean = sendCompanionOp("mtg_cancel")
    fun addMeetingNote(text: String): Boolean = sendCompanionOp("mtg_note|${cleanPipe(text)}")
    fun triggerMeetingBookmark(): Boolean = sendCompanionOp("mtg_bookmark")
    fun askLiveMeeting(question: String, recentMs: Long = 0L): Boolean =
        sendCompanionOp("mtg_ask|$recentMs|${cleanPipe(question)}")
    fun setMeetingSubtitles(mode: String): Boolean = sendCompanionOp("mtg_subtitles|${cleanPipe(mode)}")
    fun renameLiveMeetingSpeaker(oldName: String, newName: String): Boolean =
        sendCompanionOp("mtg_rename_speaker|${cleanPipe(oldName)}|${cleanPipe(newName)}")

    fun loadMeetingDetail(meetingId: String): Boolean {
        if (!connected) return false
        val rid = client.sendVaultQuery("@op:mtg_get|${cleanPipe(meetingId)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.MEETING_GET
        return rid > 0
    }

    fun toggleMeetingAction(meetingId: String, actionIdx: Int): Boolean =
        sendCompanionOp("mtg_action_toggle|${cleanPipe(meetingId)}|$actionIdx")

    fun askSavedMeeting(meetingId: String, question: String): Boolean {
        if (!connected) return false
        val rid = client.sendVaultQuery("@op:mtg_vault_ask|${cleanPipe(meetingId)}|${cleanPipe(question)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.MEETING_ASK
        return rid > 0
    }

    fun resummarizeMeeting(meetingId: String, templateName: String): Boolean =
        sendCompanionOp("mtg_vault_resummarize|${cleanPipe(meetingId)}|${cleanPipe(templateName)}")

    fun renameSavedMeetingSpeaker(meetingId: String, oldName: String, newName: String): Boolean =
        sendCompanionOp("mtg_vault_rename_speaker|${cleanPipe(meetingId)}|${cleanPipe(oldName)}|${cleanPipe(newName)}")

    fun exportMeeting(meetingId: String, format: String): Boolean {
        if (!connected) return false
        val rid = client.sendVaultQuery("@op:mtg_export|${cleanPipe(meetingId)}|${cleanPipe(format)}")
        if (rid > 0) pendingRpc[rid] = RpcKind.MEETING_EXPORT
        return rid > 0
    }

    fun deleteMeeting(meetingId: String): Boolean =
        sendCompanionOp("mtg_delete|${cleanPipe(meetingId)}")

    private fun cleanPipe(s: String): String = s.replace("|", "").replace("\n", " ").trim()

    fun syncLanguageToServer(lang: String) {
        updateConfig { it.copy(lang = lang) }
        if (connected) {
            client.sendLangSet(lang)
            updateServerSetting("lang", lang)
        }
    }

    fun shutdown() {
        stopScreenStream()
        screenCompositor.close()
        hwVideoDecoder.close()
        desktopAudio.close()
        stopMicCapture(cancel = true)
        ttsPlayer.release()
        vaultTransfer.shutdown()
        client.close()
        parseExecutor.shutdownNow()
    }
}
