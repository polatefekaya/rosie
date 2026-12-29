package dev.rosie.android.ui

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.data.CompanionSyncParser
import dev.rosie.android.data.ModelRegistrySnap
import dev.rosie.android.data.PrefsBacking
import dev.rosie.android.data.ServerSettingsSnap
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.VaultCacheStore
import dev.rosie.android.data.VoiceProfileStore
import dev.rosie.android.data.VoiceSilenceVad
import dev.rosie.android.data.WorkflowStore
import dev.rosie.android.ime.RosieMicRecorder
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotMath
import dev.rosie.android.net.RosieAudioEncoder
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.RosiePrefs
import dev.rosie.android.net.RosieTtsPlayer
import dev.rosie.android.net.VwpProtocol
import java.util.concurrent.ConcurrentHashMap
import java.util.concurrent.CopyOnWriteArrayList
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
        fun onToast(message: String) {}
    }

    enum class MicTarget { NONE, VOICE_CHAT, REMOTE_DICTATE, ENROLL_VOICE }
    private enum class RpcKind { SYNC, VAULT_SEARCH, OP }

    val prefs = RosiePrefs(context)
    val chatStore = ChatSessionStore(PrefsBacking(context, "rosie_chat_store"))
    val workflowStore = WorkflowStore(PrefsBacking(context, "rosie_workflow_store"))
    val smartHomeStore = SmartHomeStore(PrefsBacking(context, "rosie_smarthome_store"))
    val voiceProfileStore = VoiceProfileStore(PrefsBacking(context, "rosie_voice_store"))
    val vaultStore = VaultCacheStore()

    private val mainHandler = Handler(Looper.getMainLooper())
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

    /** Live streaming reply text while Qwen 3.5 9B generates tokens on server (`""` when idle). */
    var streamingReplyText: String = ""
        private set
    /** Live expressive preview words while speaking (`null` when not dictating). */
    var livePreview: VwpProtocol.PreviewMsg? = null
        private set

    var micTarget: MicTarget = MicTarget.NONE
        private set
    private var activeSessionTarget: MicTarget = MicTarget.NONE
    private var enrollProfileId: String? = null
    private var pendingVaultQuery: String = ""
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
                    if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                        setMascot(MascotState.IDLE, defaultIdleWhisper())
                    }
                    syncFromServer()
                    client.requestHistory(0L, 45)
                } else if (!connected) {
                    chatInFlight = false
                    clearStreamingReply()
                    clearLivePreview()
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
                    val clean = ChatSessionStore.cleanProse(text)
                    streamingReplyText = clean
                    setMascot(MascotState.POLISHING, "Replying")
                    for (o in observers) o.onStreamingReplyUpdated(clean)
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
            mainHandler.post {
                val kind = pendingRpc.remove(msg.reqId) ?: RpcKind.VAULT_SEARCH
                if (kind == RpcKind.SYNC || kind == RpcKind.OP) {
                    val bundle = CompanionSyncParser.parse(msg.results)
                    if (bundle != null) {
                        applySyncBundle(bundle)
                    }
                    if (!msg.ok && kind == RpcKind.OP) {
                        for (o in observers) o.onToast("Action couldn't complete on desktop")
                    }
                    return@post
                }
                if (msg.ok) {
                    val docs = vaultStore.updateVaultResults(pendingVaultQuery, msg.results)
                    val status = if (docs.isEmpty()) "No matching documents" else "${docs.size} document${if (docs.size == 1) "" else "s"}"
                    for (o in observers) o.onVaultUpdated(true, status)
                } else {
                    for (o in observers) o.onVaultUpdated(false, "Vault search unavailable")
                }
            }
        }

        override fun onError(code: Int, message: String) {
            mainHandler.post {
                chatInFlight = false
                clearStreamingReply()
                clearLivePreview()
                activeSessionTarget = MicTarget.NONE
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
        if (streamingReplyText.isNotEmpty()) {
            streamingReplyText = ""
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
        else -> voiceProfileStore.activeSpeaker.halo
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

    fun updateServerSetting(key: String, value: String): Boolean =
        sendCompanionOp("settings|${sanitizeArg(key)}|${sanitizeArg(value)}")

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
        val seq = client.startSession(
            config = cfg,
            appProfile = "chat",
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
        val seq = client.startSession(
            config = cfg,
            appProfile = "prose",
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

    fun startVoiceEnrollment(profileName: String): Boolean {
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
        enrollProfileId = profileName
        val recorder = RosieMicRecorder { samples, count, _ ->
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
        }
        if (!recorder.start()) {
            enrollProfileId = null
            for (o in observers) o.onToast("Microphone unavailable")
            return false
        }
        mic = recorder
        micTarget = MicTarget.ENROLL_VOICE
        setMascot(MascotState.LISTENING, "Recording sample")
        return true
    }

    fun stopMicCapture(cancel: Boolean = false) {
        val target = micTarget
        micTarget = MicTarget.NONE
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
                enrollProfileId = null
                setMascot(MascotState.IDLE, defaultIdleWhisper())
            }
            MicTarget.NONE -> Unit
        }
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

    fun addProviderTemplate(templateId: String, name: String, apiKey: String) {
        if (!connected) return
        val id = client.sendVaultQuery("@op:provider_template|${cleanPipe(templateId)}|${cleanPipe(name)}|${cleanPipe(apiKey)}")
        if (id > 0) pendingRpc[id] = RpcKind.OP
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

    private fun cleanPipe(s: String): String = s.replace("|", "").replace("\n", " ").trim()

    fun syncLanguageToServer(lang: String) {
        updateConfig { it.copy(lang = lang) }
        if (connected) {
            client.sendLangSet(lang)
            updateServerSetting("lang", lang)
        }
    }

    fun shutdown() {
        stopMicCapture(cancel = true)
        ttsPlayer.release()
        client.close()
    }
}
