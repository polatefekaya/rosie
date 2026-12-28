package dev.rosie.android.ui

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.data.PrefsBacking
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.VaultCacheStore
import dev.rosie.android.data.VoiceProfileStore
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
import java.util.concurrent.CopyOnWriteArrayList

/**
 * Central Companion App session coordinator bridging VWP1.2 networking, audio capture/TTS playback,
 * real-time 5-band Wild-Rose spectral analysis, and all local/synced stores.
 *
 * Strict Client/Server Isolation:
 *  - Normal phone chat (`VOICE_CHAT` / `sendChatMessage`) runs 100% headlessly on the desktop
 *    server (`desktopMic = false`, isolated server `remote_chat` session) -> ZERO desktop HUD
 *    popups and ZERO desktop speaker playback!
 *  - Explicit **Remote Dictate to Desktop** (`REMOTE_DICTATE`, `startRemoteDictate()`) sets
 *    `desktopMic = true` ONLY when deliberately triggered from the Control -> Dictate surface,
 *    and NEVER echoes dictated desktop text into the phone's chat stream.
 */
class RosieSessionHub(context: Context) {

    interface Observer {
        fun onConnectionChanged(connected: Boolean, hello: VwpProtocol.HelloMsg?, rttMs: Double, error: String?) {}
        fun onConfigChanged(cfg: RosieConfigData) {}
        fun onChatUpdated() {}
        fun onMascotStateChanged(state: MascotState, whisper: String) {}
        fun onAudioFrame(frame: MascotAudioFrame) {}
        fun onAgentSnapChanged(snap: VwpProtocol.AgentSnapMsg) {}
        fun onApprovalRequested(req: VwpProtocol.ApprovalReqMsg?) {}
        fun onVaultUpdated(ok: Boolean, status: String) {}
        fun onHistoryUpdated() {}
        fun onSpeakerUpdated(ctx: VwpProtocol.SpeakerCtxMsg) {}
        fun onRemoteDictationResult(text: String) {}
        fun onToast(message: String) {}
    }

    enum class MicTarget { NONE, VOICE_CHAT, REMOTE_DICTATE, ENROLL_VOICE }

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
    @Volatile private var useFrameA = true
    @Volatile private var lastAudioBroadcastMs = 0L

    var cfg: RosieConfigData = prefs.load()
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

    var micTarget: MicTarget = MicTarget.NONE
        private set
    private var activeSessionTarget: MicTarget = MicTarget.NONE
    private var enrollProfileId: String? = null
    private var pendingVaultQuery: String = ""
    private var chatInFlight: Boolean = false
    private var mic: RosieMicRecorder? = null

    private fun dispatchAudioFrameThrottled(src: MascotAudioFrame) {
        val now = SystemClock.uptimeMillis()
        if (now - lastAudioBroadcastMs < 22L) return // ~45 Hz cap -> silky smooth, zero UI queue bloat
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
                    client.requestHistory(0L, 40)
                } else if (!connected) {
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

        override fun onFinal(msg: VwpProtocol.FinalMsg) {
            mainHandler.post {
                val target = activeSessionTarget
                activeSessionTarget = MicTarget.NONE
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
                if (reply.isNotEmpty() && cfg.ttsEnabled && lastHello?.hasCap(VwpProtocol.CAP_TTS) != false) {
                    client.sendTtsReq(
                        text = ChatSessionStore.cleanProse(reply),
                        lang = cfg.lang,
                        voice = cfg.ttsVoice,
                        speedX100 = (cfg.ttsSpeed * 100f).toInt().coerceIn(75, 150),
                    )
                } else {
                    setMascot(MascotState.SENT, "Done")
                    mainHandler.postDelayed({
                        if (micTarget == MicTarget.NONE && !chatInFlight && !ttsPlayer.isSpeaking) {
                            setMascot(MascotState.IDLE, defaultIdleWhisper())
                        }
                    }, 850L)
                }
            }
        }

        override fun onChatSnap(msg: VwpProtocol.ChatSnapMsg) {
            mainHandler.post {
                chatSnap = msg
                // Never let desktop chat HUD snapshots override phone client's local session state
            }
        }

        override fun onTtsAudio(msg: VwpProtocol.TtsAudioMsg) {
            if (cfg.ttsEnabled && msg.ok && msg.audioBytes.isNotEmpty()) {
                ttsPlayer.play(msg)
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
            // Ignored when idle/disconnected to prevent desktop mic chatter waking phone orb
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
                if (msg.ok) {
                    val docs = vaultStore.updateVaultResults(pendingVaultQuery, msg.results)
                    val status = if (docs.isEmpty()) "No matching documents" else "${docs.size} result${if (docs.size == 1) "" else "s"}"
                    for (o in observers) o.onVaultUpdated(true, status)
                } else {
                    for (o in observers) o.onVaultUpdated(false, "Vault search unavailable")
                }
            }
        }

        override fun onError(code: Int, message: String) {
            mainHandler.post {
                chatInFlight = false
                activeSessionTarget = MicTarget.NONE
                if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
                setMascot(MascotState.ALERT, message.take(32))
                for (o in observers) o.onToast(message)
            }
        }
    })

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
        !cfg.isConfigured -> "Pair your desktop to begin"
        gameModePaused -> "Game mode active"
        !connected -> "Reconnecting"
        cfg.incognito || chatStore.activeWindow().incognito -> "Incognito"
        else -> "Ready"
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

    // ---------- Headless Phone Chat & Voice-to-Chat (NEVER wakes desktop HUD/speakers) ----------

    fun sendChatMessage(rawText: String) {
        val text = rawText.trim()
        if (text.isEmpty()) return
        ttsPlayer.stop()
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
        client.sendTtsReq(
            text = ChatSessionStore.cleanProse(text),
            lang = cfg.lang,
            voice = cfg.ttsVoice,
            speedX100 = (cfg.ttsSpeed * 100f).toInt().coerceIn(75, 150),
        )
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
        val recorder = RosieMicRecorder { samples, count, _ ->
            client.feedPcm(samples, count)
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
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
        val recorder = RosieMicRecorder { samples, count, _ ->
            client.feedPcm(samples, count)
            RosieMascotMath.analyzePcm16(samples, count, RosieAudioEncoder.SAMPLE_RATE, 1.0, micAudioFrame)
            dispatchAudioFrameThrottled(micAudioFrame)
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

    fun startVoiceEnrollment(profileId: String): Boolean {
        ttsPlayer.stop()
        if (micTarget != MicTarget.NONE) stopMicCapture(cancel = true)
        enrollProfileId = profileId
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
        setMascot(MascotState.LISTENING, "Recording voice sample")
        return true
    }

    fun stopMicCapture(cancel: Boolean = false) {
        val target = micTarget
        micTarget = MicTarget.NONE
        mic?.stop()
        mic = null
        val zero = MascotAudioFrame()
        for (o in observers) o.onAudioFrame(zero)

        when (target) {
            MicTarget.VOICE_CHAT -> {
                if (cancel) {
                    activeSessionTarget = MicTarget.NONE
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
                    client.cancelSession()
                    setMascot(MascotState.CANCELLED, "Cancelled")
                } else {
                    client.stopSession()
                    setMascot(MascotState.POLISHING, "Typing on desktop")
                }
            }
            MicTarget.ENROLL_VOICE -> {
                val pid = enrollProfileId
                enrollProfileId = null
                if (!cancel && pid != null) {
                    val updated = voiceProfileStore.recordSample(pid)
                    if (updated != null && connected) {
                        client.sendChatReq(
                            VwpProtocol.CHAT_OP_TURN,
                            "Enroll voice sample for profile ${updated.name} (${VwpProtocol.roleName(updated.role)}, lang=${updated.lang})",
                            cfg.lang,
                        )
                    }
                    setMascot(MascotState.SENT, "Voice sample saved")
                    for (o in observers) o.onSpeakerUpdated(voiceProfileStore.activeSpeaker)
                } else {
                    setMascot(MascotState.IDLE, defaultIdleWhisper())
                }
            }
            MicTarget.NONE -> Unit
        }
    }

    // ---------- Agent, Approval, Vault, Smart Home, Server Controls ----------

    fun sendAgentCommand(cmd: String, arg: String = ""): Boolean {
        if (!connected) {
            for (o in observers) o.onToast("Desktop server offline")
            return false
        }
        return client.sendAgentCmd(cmd, arg) > 0
    }

    fun submitApproval(approved: Boolean, code: String) {
        val req = pendingApproval ?: return
        client.sendApprovalResp(req.reqId, approved, if (approved) code.trim() else "")
        pendingApproval = null
        setMascot(if (approved) MascotState.SENT else MascotState.CANCELLED, if (approved) "Approved" else "Denied")
        for (o in observers) o.onApprovalRequested(null)
    }

    fun queryVault(query: String): Boolean {
        pendingVaultQuery = query.trim()
        if (!connected) {
            for (o in observers) o.onVaultUpdated(false, "Desktop server offline")
            return false
        }
        return client.sendVaultQuery(pendingVaultQuery) > 0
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
            client.sendAgentCmd("stop", "panic-lock")
            client.sendChatReq(VwpProtocol.CHAT_OP_END, "", cfg.lang)
        }
        setMascot(MascotState.ALERT, "Panic lock active")
        for (o in observers) o.onToast("Panic lock active · Incognito on")
    }

    fun syncLanguageToServer(lang: String) {
        updateConfig { it.copy(lang = lang) }
        if (connected) client.sendLangSet(lang)
    }

    fun shutdown() {
        stopMicCapture(cancel = true)
        ttsPlayer.release()
        client.close()
    }
}
