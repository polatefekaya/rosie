package dev.rosie.android.ui

import android.net.Uri
import androidx.compose.runtime.Immutable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import dev.rosie.android.core.AgentStepEntry
import dev.rosie.android.core.ComposerMode
import dev.rosie.android.core.DesktopTab
import dev.rosie.android.core.LiveStreamConfig
import dev.rosie.android.core.RemotePointerMode
import dev.rosie.android.core.RosieNavStack
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.core.ScreenCodecChoice
import dev.rosie.android.core.ScreenPreset
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.data.DbStatsSnap
import dev.rosie.android.data.KgEdgeItem
import dev.rosie.android.data.MeetingDetailSnap
import dev.rosie.android.data.MeetingLiveSnap
import dev.rosie.android.data.MeetingSummaryItem
import dev.rosie.android.data.MeetingTaskItem
import dev.rosie.android.data.MeetingTemplateItem
import dev.rosie.android.data.MemoryEpisodeItem
import dev.rosie.android.data.MemoryFactItem
import dev.rosie.android.data.ModelRegistrySnap
import dev.rosie.android.data.ModelSpecItem
import dev.rosie.android.data.ServerSettingsSnap
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.UnifiedSearchHit
import dev.rosie.android.data.VaultCacheStore
import dev.rosie.android.data.VaultFileItem
import dev.rosie.android.data.VaultReaderSnap
import dev.rosie.android.data.VaultTransferManager
import dev.rosie.android.data.VoiceProfileStore
import dev.rosie.android.data.WorkflowStore
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.components.MascotAudioBus
import java.io.File

@Immutable
data class PendingShareItem(
    val uri: Uri,
    val displayName: String,
)

@Immutable
data class DownloadedFileEvent(
    val file: File,
    val mime: String,
    val title: String,
    val seq: Long,
)

/**
 * Immutable UI snapshot consumed by Compose screens.
 *
 * Notice: 45 Hz `MascotAudioFrame` updates intentionally bypass this snapshot and flow directly
 * through `MascotAudioBus` -> `RosieMascotView` for 0% Compose overhead during speech.
 */
@Immutable
data class RosieUiState(
    val nav: RosieNavStack = RosieNavStack(),
    val cfg: RosieConfigData = RosieConfigData(),
    val customColorRevision: Int = 0,
    val connected: Boolean = false,
    val hello: VwpProtocol.HelloMsg? = null,
    val rttMs: Double = 0.0,
    val lastError: String? = null,
    val gameModePaused: Boolean = false,
    val mascotState: MascotState = MascotState.IDLE,
    val mascotWhisper: String = "Ready",
    val privacyHalo: Int = VwpProtocol.HALO_OWNER,
    val micTarget: RosieSessionHub.MicTarget = RosieSessionHub.MicTarget.NONE,
    val enrollingProfile: String? = null,
    val enrollSecondsLeft: Int = 0,
    val enrollStepIndex: Int = 0,
    val enrollTotalSteps: Int = 4,
    val enrollPromptTitle: String = "",
    val enrollPromptText: String = "",
    val enrollWaitingRetry: Boolean = false,
    val isChatInFlight: Boolean = false,
    val isTtsSpeaking: Boolean = false,
    val streamingMarkdown: String = "",
    val livePreview: VwpProtocol.PreviewMsg? = null,
    val windows: List<ChatSessionStore.Window> = emptyList(),
    val activeWindow: ChatSessionStore.Window = ChatSessionStore.Window("init", "Rosie", 0L, 0L),
    val composerMode: ComposerMode = ComposerMode.CHAT,
    val attachedVaultDoc: VaultCacheStore.VaultDoc? = null,
    val agentSnap: VwpProtocol.AgentSnapMsg = VwpProtocol.AgentSnapMsg(),
    val agentStepLog: List<AgentStepEntry> = emptyList(),
    val screenWindows: List<VwpProtocol.ScreenWindowItem> = emptyList(),
    val activeScreenWinId: Long = 0L,
    val isScreenStreaming: Boolean = false,
    val screenPreset: ScreenPreset = ScreenPreset.AUTO,
    val liveStreamConfig: LiveStreamConfig = LiveStreamConfig(),
    val pointerMode: RemotePointerMode = RemotePointerMode.TRACKPAD,
    val screenCodecChoice: ScreenCodecChoice = ScreenCodecChoice.AUTO,
    val negotiatedScreenCodec: Int = VwpProtocol.SCODEC_JPEG,
    val isUdpMediaActive: Boolean = false,
    val isDirectLanUdp: Boolean = false,
    val udpTransportTier: dev.rosie.android.core.UdpPathTier = dev.rosie.android.core.UdpPathTier.WAN,
    val desktopAudioEnabled: Boolean = false,
    val pcMicBridgeEnabled: Boolean = false,
    val supportsLiveScreen: Boolean = false,
    val supportsRemoteInput: Boolean = false,
    val supportsUdpMedia: Boolean = false,
    val supportsDesktopAudio: Boolean = false,
    val supportsClipboard: Boolean = false,
    val pendingApproval: VwpProtocol.ApprovalReqMsg? = null,
    val lastRemoteDictation: String = "",
    val workflows: List<WorkflowStore.WorkflowItem> = emptyList(),
    val vaultDocs: List<VaultCacheStore.VaultDoc> = emptyList(),
    val vaultFiles: List<VaultFileItem> = emptyList(),
    val vaultTrash: List<VaultFileItem> = emptyList(),
    val dbStats: DbStatsSnap = DbStatsSnap(),
    val memories: List<MemoryFactItem> = emptyList(),
    val kgEdges: List<KgEdgeItem> = emptyList(),
    val episodes: List<MemoryEpisodeItem> = emptyList(),
    val unifiedHits: List<UnifiedSearchHit> = emptyList(),
    val isUnifiedSearching: Boolean = false,
    val pendingUploads: List<VaultTransferManager.PendingUploadSnap> = emptyList(),
    val activeVaultReader: VaultReaderSnap? = null,
    val isLoadingVaultReader: Boolean = false,
    val activeVaultSectionId: Long = 0L,
    val activeVaultSectionText: String? = null,
    val pendingShares: List<PendingShareItem> = emptyList(),
    val downloadedFileEvent: DownloadedFileEvent? = null,
    val vaultStatus: String = "",
    val history: List<VwpProtocol.HistItem> = emptyList(),
    val iotBridge: SmartHomeStore.BridgeConfig = SmartHomeStore.BridgeConfig(),
    val iotDevices: List<SmartHomeStore.Device> = emptyList(),
    val profiles: List<VoiceProfileStore.VoiceProfile> = emptyList(),
    val activeSpeaker: VwpProtocol.SpeakerCtxMsg = VwpProtocol.SpeakerCtxMsg(),
    val serverSettings: ServerSettingsSnap = ServerSettingsSnap(),
    val modelRegistry: ModelRegistrySnap = ModelRegistrySnap(),
    val meetingLive: MeetingLiveSnap = MeetingLiveSnap(),
    val meetingTemplates: List<MeetingTemplateItem> = emptyList(),
    val meetings: List<MeetingSummaryItem> = emptyList(),
    val meetingTasks: List<MeetingTaskItem> = emptyList(),
    val activeMeetingDetail: MeetingDetailSnap? = null,
    val isLoadingMeetingDetail: Boolean = false,
    val meetingAskAnswer: String = "",
    val isAskingMeeting: Boolean = false,
    val meetingExportedText: String? = null,
    val meetingExportFormat: String = "",
    val fetchedModelsProviderId: String = "",
    val fetchedModels: List<RosieSessionHub.DiscoveredModel> = emptyList(),
    val fetchedModelsError: String = "",
    val isFetchingProviderModels: Boolean = false,
    val toastMessage: String? = null,
    val toastSeq: Long = 0L,
) {
    val activeChatModel: ModelSpecItem?
        get() {
            val primaryId = modelRegistry.bindings["chat"]?.primaryModelId ?: return modelRegistry.models.firstOrNull()
            return modelRegistry.models.firstOrNull { it.id == primaryId } ?: modelRegistry.models.firstOrNull()
        }

    val activeChatThinkingCode: Int
        get() = modelRegistry.bindings["chat"]?.overrideThinking ?: -1

    val isAgentActive: Boolean
        get() = agentSnap.state == VwpProtocol.AGENT_RUNNING ||
            agentSnap.state == VwpProtocol.AGENT_WATCHING ||
            agentSnap.state == VwpProtocol.AGENT_PAUSED ||
            agentSnap.state == VwpProtocol.AGENT_CONFIRMING ||
            agentSnap.state == VwpProtocol.AGENT_ASKING
}

/**
 * Clean state controller bridging `RosieSessionHub` to Jetpack Compose with strict
 * unidirectional data flow and zero View-layer leaks.
 */
class RosieAppController(val hub: RosieSessionHub) {

    val audioBus = MascotAudioBus()

    // IMPORTANT: Declare and initialize all backing fields BEFORE `uiState` / `buildSnapshot()`
    // so JVM field initialization order never passes uninitialized `null` references into `RosieUiState`.
    private var navStack = RosieNavStack()
    private var composerMode = ComposerMode.CHAT
    private var attachedVaultDoc: VaultCacheStore.VaultDoc? = null
    private var vaultStatusText = ""
    private var fetchedProviderId = ""
    private var fetchedModels: List<RosieSessionHub.DiscoveredModel> = emptyList()
    private var fetchedModelsError = ""
    private var isFetchingModels = false
    private var activeMeetingDetail: MeetingDetailSnap? = null
    private var isLoadingMeetingDetail = false
    private var meetingAskAnswer = ""
    private var isAskingMeeting = false
    private var meetingExportedText: String? = null
    private var meetingExportFormat = ""
    private var activeVaultReader: VaultReaderSnap? = null
    private var isLoadingVaultReader = false
    private var activeVaultSectionId = 0L
    private var activeVaultSectionText: String? = null
    private var unifiedHits: List<UnifiedSearchHit> = emptyList()
    private var isUnifiedSearching = false
    private var pendingShares: List<PendingShareItem> = emptyList()
    private var downloadedFileEvent: DownloadedFileEvent? = null
    private var downloadSeq = 0L
    private var toastMsg: String? = null
    private var toastSeq = 0L

    var uiState by mutableStateOf(RosieUiState())
        private set

    private val observer = object : RosieSessionHub.Observer {
        override fun onConnectionChanged(
            connected: Boolean,
            hello: VwpProtocol.HelloMsg?,
            rttMs: Double,
            error: String?,
        ) = refresh()

        override fun onConfigChanged(cfg: RosieConfigData) = refresh()
        override fun onChatUpdated() = refresh()
        override fun onStreamingReplyUpdated(partialText: String) = refresh()
        override fun onPreviewUpdated(msg: VwpProtocol.PreviewMsg?) = refresh()
        override fun onMascotStateChanged(state: MascotState, whisper: String) = refresh()

        override fun onAudioFrame(frame: MascotAudioFrame) {
            // Direct zero-recomposition path straight into the active Canvas mascot
            audioBus.dispatch(frame)
        }

        override fun onAgentSnapChanged(snap: VwpProtocol.AgentSnapMsg) = refresh()
        override fun onApprovalRequested(req: VwpProtocol.ApprovalReqMsg?) = refresh()

        override fun onVaultUpdated(ok: Boolean, status: String) {
            vaultStatusText = status
            refresh()
        }

        override fun onHistoryUpdated() = refresh()
        override fun onSpeakerUpdated(ctx: VwpProtocol.SpeakerCtxMsg) = refresh()
        override fun onServerSyncUpdated() = refresh()

        override fun onRemoteDictationResult(text: String) {
            showToast("Typed on desktop")
            refresh()
        }

        override fun onProviderModelsFetched(
            providerId: String,
            models: List<RosieSessionHub.DiscoveredModel>,
            error: String,
        ) {
            isFetchingModels = false
            fetchedProviderId = providerId
            fetchedModels = models
            fetchedModelsError = error
            if (error.isNotBlank()) showToast(error)
            refresh()
        }

        override fun onMeetingDetailLoaded(detail: MeetingDetailSnap?) {
            isLoadingMeetingDetail = false
            activeMeetingDetail = detail
            refresh()
        }

        override fun onMeetingAskAnswer(answer: String) {
            isAskingMeeting = false
            meetingAskAnswer = answer
            refresh()
        }

        override fun onMeetingExportReady(format: String, content: String) {
            meetingExportFormat = format
            meetingExportedText = content
            refresh()
        }

        override fun onVaultReaderLoaded(reader: VaultReaderSnap?) {
            isLoadingVaultReader = false
            activeVaultReader = reader
            activeVaultSectionId = 0L
            activeVaultSectionText = null
            refresh()
        }

        override fun onVaultSectionLoaded(sectionId: Long, text: String?) {
            if (activeVaultSectionId == sectionId) {
                activeVaultSectionText = text
                refresh()
            }
        }

        override fun onPendingUploadsChanged() = refresh()

        override fun onVaultDownloadReady(file: File, mime: String, title: String) {
            downloadSeq++
            downloadedFileEvent = DownloadedFileEvent(file, mime, title, downloadSeq)
            refresh()
        }

        override fun onUnifiedSearchResults(hits: List<UnifiedSearchHit>) {
            isUnifiedSearching = false
            unifiedHits = hits
            refresh()
        }

        override fun onScreenStreamChanged() = refresh()

        override fun onToast(message: String) {
            showToast(message)
        }
    }

    init {
        hub.addObserver(observer)
        refresh()
    }

    fun dispose() {
        hub.removeObserver(observer)
    }

    fun refresh() {
        uiState = buildSnapshot()
    }

    private fun buildSnapshot(): RosieUiState = RosieUiState(
        nav = navStack,
        cfg = hub.cfg,
        customColorRevision = RosiePalettes.customRevision,
        connected = hub.connected,
        hello = hub.lastHello,
        rttMs = hub.rttMs,
        lastError = hub.lastError,
        gameModePaused = hub.gameModePaused,
        mascotState = hub.mascotState,
        mascotWhisper = hub.mascotWhisper,
        privacyHalo = hub.currentPrivacyHalo(),
        micTarget = hub.micTarget,
        enrollingProfile = hub.enrollingProfile,
        enrollSecondsLeft = hub.enrollSecondsLeft,
        enrollStepIndex = hub.enrollStepIndex,
        enrollTotalSteps = hub.enrollTotalSteps,
        enrollPromptTitle = hub.enrollPromptTitle,
        enrollPromptText = hub.enrollPromptText,
        enrollWaitingRetry = hub.enrollWaitingRetry,
        isChatInFlight = hub.isChatInFlight,
        isTtsSpeaking = hub.ttsPlayer.isSpeaking,
        streamingMarkdown = hub.streamingMarkdownText,
        livePreview = hub.livePreview,
        windows = hub.chatStore.listWindows(),
        activeWindow = hub.chatStore.activeWindow(),
        composerMode = composerMode,
        attachedVaultDoc = attachedVaultDoc,
        agentSnap = hub.agentSnap,
        agentStepLog = hub.agentStepLog,
        screenWindows = hub.screenWindows,
        activeScreenWinId = hub.activeScreenWinId,
        isScreenStreaming = hub.isScreenStreaming,
        screenPreset = hub.screenPreset,
        liveStreamConfig = hub.liveStreamConfig,
        pointerMode = hub.pointerMode,
        screenCodecChoice = hub.screenCodecChoice,
        negotiatedScreenCodec = hub.negotiatedScreenCodec,
        isUdpMediaActive = hub.isUdpMediaActive,
        isDirectLanUdp = hub.isDirectLanUdp,
        udpTransportTier = hub.udpTransportTier,
        desktopAudioEnabled = hub.desktopAudioEnabled,
        pcMicBridgeEnabled = hub.pcMicBridgeEnabled,
        supportsLiveScreen = hub.supportsLiveScreen,
        supportsRemoteInput = hub.supportsRemoteInput,
        supportsUdpMedia = hub.supportsUdpMedia,
        supportsDesktopAudio = hub.supportsDesktopAudio,
        supportsClipboard = hub.supportsClipboard,
        pendingApproval = hub.pendingApproval,
        lastRemoteDictation = hub.lastRemoteDictationText,
        workflows = hub.workflowStore.list(),
        vaultDocs = hub.vaultStore.documents,
        vaultFiles = hub.vaultFiles,
        vaultTrash = hub.vaultTrash,
        dbStats = hub.dbStats,
        memories = hub.memories,
        kgEdges = hub.kgEdges,
        episodes = hub.episodes,
        unifiedHits = unifiedHits,
        isUnifiedSearching = isUnifiedSearching,
        pendingUploads = hub.pendingUploads,
        activeVaultReader = activeVaultReader,
        isLoadingVaultReader = isLoadingVaultReader,
        activeVaultSectionId = activeVaultSectionId,
        activeVaultSectionText = activeVaultSectionText,
        pendingShares = pendingShares,
        downloadedFileEvent = downloadedFileEvent,
        vaultStatus = vaultStatusText,
        history = hub.vaultStore.history,
        iotBridge = hub.smartHomeStore.bridge,
        iotDevices = hub.smartHomeStore.list(),
        profiles = hub.voiceProfileStore.list(),
        activeSpeaker = hub.voiceProfileStore.activeSpeaker,
        serverSettings = hub.serverSettings,
        modelRegistry = hub.modelRegistry,
        meetingLive = hub.meetingLive,
        meetingTemplates = hub.meetingTemplates,
        meetings = hub.meetings,
        meetingTasks = hub.meetingTasks,
        activeMeetingDetail = activeMeetingDetail,
        isLoadingMeetingDetail = isLoadingMeetingDetail,
        meetingAskAnswer = meetingAskAnswer,
        isAskingMeeting = isAskingMeeting,
        meetingExportedText = meetingExportedText,
        meetingExportFormat = meetingExportFormat,
        fetchedModelsProviderId = fetchedProviderId,
        fetchedModels = fetchedModels,
        fetchedModelsError = fetchedModelsError,
        isFetchingProviderModels = isFetchingModels,
        toastMessage = toastMsg,
        toastSeq = toastSeq,
    )

    fun showToast(message: String) {
        toastMsg = message
        toastSeq++
        refresh()
    }

    fun clearToast() {
        if (toastMsg != null) {
            toastMsg = null
            refresh()
        }
    }

    // ---------- Navigation ----------

    fun push(route: RosieRoute) {
        navStack = navStack.push(route)
        if (hub.connected && route.needsServerSync()) hub.syncFromServer()
        refresh()
    }

    fun openWorkspace(route: RosieRoute) {
        navStack = navStack.openWorkspace(route)
        if (hub.connected && route.needsServerSync()) hub.syncFromServer()
        refresh()
    }

    fun pop() {
        if (navStack.current == RosieRoute.VoiceLive && hub.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT) {
            hub.stopMicCapture(cancel = false)
        }
        navStack = navStack.pop()
        refresh()
    }

    fun popToRoot() {
        navStack = navStack.popToRoot()
        refresh()
    }

    private fun RosieRoute.needsServerSync(): Boolean = when (this) {
        is RosieRoute.DesktopControl,
        is RosieRoute.Meetings,
        RosieRoute.Workflows,
        RosieRoute.Vault,
        RosieRoute.SmartHome,
        RosieRoute.SmartHomeBridges,
        RosieRoute.Profiles,
        is RosieRoute.SettingsModelStudio -> true
        else -> false
    }

    // ---------- Full Meeting Suite Helpers ----------

    fun openMeetingDetail(meetingId: String) {
        activeMeetingDetail = null
        meetingAskAnswer = ""
        isAskingMeeting = false
        isLoadingMeetingDetail = true
        push(RosieRoute.MeetingDetail(meetingId))
        hub.loadMeetingDetail(meetingId)
    }

    fun reloadActiveMeetingDetail(meetingId: String) {
        isLoadingMeetingDetail = true
        refresh()
        hub.loadMeetingDetail(meetingId)
    }

    fun askSavedMeeting(meetingId: String, question: String) {
        val q = question.trim()
        if (q.isEmpty()) return
        isAskingMeeting = true
        meetingAskAnswer = ""
        refresh()
        hub.askSavedMeeting(meetingId, q)
    }

    fun toggleMeetingTask(meetingId: String, actionIdx: Int) {
        hub.toggleMeetingAction(meetingId, actionIdx)
        if (activeMeetingDetail?.id == meetingId) {
            hub.loadMeetingDetail(meetingId)
        }
    }

    fun clearMeetingExport() {
        meetingExportedText = null
        meetingExportFormat = ""
        refresh()
    }

    // ---------- Server-Centric Drop-Vault & Share Sheet Helpers ----------

    fun openVaultFile(fileId: String) {
        activeVaultReader = null
        activeVaultSectionId = 0L
        activeVaultSectionText = null
        isLoadingVaultReader = true
        push(RosieRoute.VaultReader(fileId))
        hub.readVaultFile(fileId)
    }

    fun selectVaultSection(fileId: String, sectionId: Long) {
        if (sectionId <= 0L) {
            activeVaultSectionId = 0L
            activeVaultSectionText = null
            refresh()
            return
        }
        activeVaultSectionId = sectionId
        activeVaultSectionText = null
        refresh()
        hub.readVaultSection(fileId, sectionId)
    }

    fun attachVaultFileToChat(file: VaultFileItem) {
        attachVaultDoc(
            VaultCacheStore.VaultDoc(
                title = file.title,
                scope = if (file.isPrivate) "Private" else "Shared",
                path = file.relPath,
                excerpt = "",
                fullText = "",
            ),
        )
    }

    fun linkFileToMeeting(meetingId: String, fileId: String) {
        if (hub.linkFileToMeeting(meetingId, fileId)) {
            showToast("Linked file to meeting")
            if (activeMeetingDetail?.id == meetingId) hub.loadMeetingDetail(meetingId)
        }
    }

    fun unlinkFileFromMeeting(meetingId: String, fileId: String) {
        if (hub.unlinkFileFromMeeting(meetingId, fileId)) {
            showToast("Unlinked file")
            if (activeMeetingDetail?.id == meetingId) hub.loadMeetingDetail(meetingId)
        }
    }

    fun setPendingShareUris(uris: List<Uri>) {
        if (uris.isEmpty()) return
        pendingShares = uris.map { u ->
            PendingShareItem(uri = u, displayName = hub.vaultTransfer.resolveDisplayName(u))
        }
        refresh()
    }

    fun confirmPendingShares(scope: String, linkMeetingId: String) {
        val items = pendingShares
        pendingShares = emptyList()
        refresh()
        for (item in items) {
            hub.enqueueVaultUpload(item.uri, scope = scope, linkMeetingId = linkMeetingId)
        }
        showToast(
            if (items.size == 1) "Sending ${items.first().displayName} to Rosie…"
            else "Sending ${items.size} files to Rosie…",
        )
        openWorkspace(RosieRoute.Vault)
    }

    fun dismissPendingShares() {
        if (pendingShares.isNotEmpty()) {
            pendingShares = emptyList()
            refresh()
        }
    }

    fun clearDownloadedFileEvent() {
        if (downloadedFileEvent != null) {
            downloadedFileEvent = null
            refresh()
        }
    }

    fun runUnifiedSearch(query: String) {
        val q = query.trim()
        if (q.isEmpty()) {
            unifiedHits = emptyList()
            isUnifiedSearching = false
            refresh()
            return
        }
        isUnifiedSearching = true
        refresh()
        if (!hub.unifiedSearch(q)) {
            isUnifiedSearching = false
            refresh()
        }
    }

    fun clearUnifiedSearch() {
        if (unifiedHits.isNotEmpty() || isUnifiedSearching) {
            unifiedHits = emptyList()
            isUnifiedSearching = false
            refresh()
        }
    }

    // ---------- Chat & Composer ----------

    fun setComposerMode(mode: ComposerMode) {
        composerMode = mode
        refresh()
    }

    fun attachVaultDoc(doc: VaultCacheStore.VaultDoc) {
        attachedVaultDoc = doc
        composerMode = ComposerMode.CHAT
        navStack = navStack.popToRoot()
        refresh()
    }

    fun clearAttachedVaultDoc() {
        attachedVaultDoc = null
        refresh()
    }

    fun sendComposerMessage(rawText: String) {
        val text = rawText.trim()
        if (text.isEmpty()) return
        if (composerMode == ComposerMode.TASK) {
            if (!hub.connected) {
                showToast("Desktop server offline")
                return
            }
            hub.sendAgentCommand("run", text)
            composerMode = ComposerMode.CHAT
            openWorkspace(RosieRoute.DesktopControl(DesktopTab.AGENT))
            return
        }
        val doc = attachedVaultDoc
        val payload = if (doc != null) {
            attachedVaultDoc = null
            "Regarding Drop-Vault note \"${doc.title}\" (${doc.path.ifBlank { doc.scope }}):\n\n$text"
        } else {
            text
        }
        hub.sendChatMessage(payload)
        refresh()
    }

    fun retryLastMessage() {
        val lastUser = hub.chatStore.activeWindow().messages.lastOrNull { it.role == ChatSessionStore.Role.USER }
            ?: return
        hub.sendChatMessage(lastUser.text)
        refresh()
    }

    fun stopActiveTurn() {
        hub.stopActiveTurn()
        refresh()
    }

    fun startNewChat(incognito: Boolean = false) {
        hub.chatStore.createWindow(title = if (incognito) "Incognito" else "", incognito = incognito)
        navStack = navStack.popToRoot()
        refresh()
    }

    fun selectThread(id: String) {
        hub.chatStore.selectWindow(id)
        navStack = navStack.popToRoot()
        refresh()
    }

    fun togglePinThread(id: String) {
        val pinned = hub.chatStore.togglePin(id)
        showToast(if (pinned) "Pinned chat" else "Unpinned chat")
    }

    fun renameThread(id: String, title: String) {
        if (hub.chatStore.renameWindow(id, title)) refresh()
    }

    fun clearThread(id: String) {
        hub.chatStore.clearWindow(id)
        refresh()
    }

    fun deleteThread(id: String) {
        hub.chatStore.deleteWindow(id)
        refresh()
    }

    fun toggleActiveIncognito() {
        val win = hub.chatStore.activeWindow()
        val next = !win.incognito
        hub.chatStore.setWindowIncognito(win.id, next)
        showToast(if (next) "Incognito chat on" else "Incognito chat off")
        refresh()
    }

    fun openCitation(pathHint: String) {
        val match = hub.vaultStore.documents.firstOrNull {
            it.path.equals(pathHint, ignoreCase = true) ||
                it.title.equals(pathHint, ignoreCase = true) ||
                it.path.endsWith(pathHint, ignoreCase = true)
        }
        if (match != null) {
            push(RosieRoute.VaultReader(match.path.ifBlank { match.title }))
        } else {
            hub.queryVault(pathHint)
            openWorkspace(RosieRoute.Vault)
        }
    }

    // ---------- Model Picker Helpers ----------

    fun selectChatModel(modelId: String) {
        val existing = hub.modelRegistry.bindings["chat"]
        val thinkingKey = when (existing?.overrideThinking) {
            0 -> "off"
            1 -> "auto"
            2 -> "low"
            3 -> "medium"
            4 -> "high"
            else -> "inherit"
        }
        hub.setRoleBinding("chat", modelId, existing?.fallbackIds ?: emptyList(), thinkingKey)
        showToast("Switched chat model")
    }

    fun setChatThinkingOverride(thinkingKey: String) {
        val existing = hub.modelRegistry.bindings["chat"]
        val primary = existing?.primaryModelId?.ifBlank { uiState.activeChatModel?.id ?: "" } ?: ""
        if (primary.isBlank()) {
            showToast("Connect desktop to configure thinking")
            return
        }
        hub.setRoleBinding("chat", primary, existing?.fallbackIds ?: emptyList(), thinkingKey)
        showToast("Thinking: $thinkingKey")
    }

    fun cycleChatThinking() {
        val next = when (uiState.activeChatThinkingCode) {
            -1 -> "low"
            2 -> "medium"
            3 -> "high"
            4 -> "off"
            0 -> "auto"
            else -> "inherit"
        }
        setChatThinkingOverride(next)
    }

    fun fetchModelsForProvider(providerId: String) {
        isFetchingModels = true
        fetchedProviderId = providerId
        fetchedModels = emptyList()
        fetchedModelsError = ""
        refresh()
        hub.fetchProviderModels(providerId)
    }

    fun clearFetchedModels() {
        isFetchingModels = false
        fetchedProviderId = ""
        fetchedModels = emptyList()
        fetchedModelsError = ""
        refresh()
    }
}
