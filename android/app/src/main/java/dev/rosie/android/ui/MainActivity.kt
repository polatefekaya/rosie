package dev.rosie.android.ui

import android.Manifest
import android.app.Activity
import android.app.Dialog
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import dev.rosie.android.design.RosieAuraBackdrop
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieNavBar
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.RosiePairUri
import dev.rosie.android.net.VwpProtocol
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.SupervisorJob
import kotlinx.coroutines.cancel
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import kotlin.math.max

/**
 * Rosie Android Companion App Shell:
 *  - Pure edge-to-edge smoked-obsidian canvas (`#08090D`) with zero top header clutter
 *    (connection host, status, and RTT ms live cleanly in Settings!)
 *  - Proper `WindowInsetsCompat` (`systemBars | ime`) handling so nothing clips at the status bar,
 *    navigation bar, or behind the soft keyboard!
 *  - 4 cohesive borderless workspaces: `Chat` · `Control` · `Spaces` · `Settings`
 */
class MainActivity : AppCompatActivity() {

    enum class Tab(val label: String, val key: String) {
        CHAT("Chat", "chat"),
        CONTROL("Control", "agent"),
        SPACES("Spaces", "spaces"),
        SETTINGS("Settings", "settings"),
    }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var hub: RosieSessionHub

    private lateinit var auraBackdrop: RosieAuraBackdrop
    private lateinit var mainColumn: LinearLayout
    private lateinit var contentFrame: FrameLayout
    private lateinit var navBar: RosieNavBar

    private lateinit var chatView: ChatCompanionView
    private lateinit var controlView: AgentStudioView
    private lateinit var spacesView: SpacesView
    private lateinit var settingsView: SettingsCompanionView

    private var activeTab: Tab = Tab.CHAT
    private var approvalSheet: Dialog? = null

    private val qrLauncher = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { res ->
        if (res.resultCode == Activity.RESULT_OK) {
            applyPairingString(res.data?.getStringExtra(QrScanActivity.EXTRA_URI))
        }
    }

    private val permLauncher = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) {
        settingsView.refresh()
    }

    private val hubObserver = object : RosieSessionHub.Observer {
        override fun onConnectionChanged(
            connected: Boolean,
            hello: VwpProtocol.HelloMsg?,
            rttMs: Double,
            error: String?,
        ) {
            chatView.updateConnectionHint()
            settingsView.refresh()
        }

        override fun onConfigChanged(cfg: RosieConfigData) {
            applyThemeAcrossViews()
        }

        override fun onChatUpdated() {
            chatView.renderMessages()
        }

        override fun onStreamingReplyUpdated(partialText: String) {
            chatView.renderStreamingReply(partialText)
        }

        override fun onPreviewUpdated(msg: VwpProtocol.PreviewMsg?) {
            chatView.renderLivePreview(msg)
            controlView.renderLivePreview(msg)
        }

        override fun onMascotStateChanged(state: MascotState, whisper: String) {
            chatView.updateMascot(state, whisper)
            controlView.onMascotUpdate(state, whisper)
        }

        override fun onAudioFrame(frame: MascotAudioFrame) {
            when (activeTab) {
                Tab.CHAT -> chatView.feedAudio(frame)
                Tab.CONTROL -> controlView.feedAudio(frame)
                Tab.SPACES -> spacesView.feedAudio(frame)
                Tab.SETTINGS -> Unit
            }
        }

        override fun onAgentSnapChanged(snap: VwpProtocol.AgentSnapMsg) {
            controlView.renderAgentSnap(snap)
        }

        override fun onApprovalRequested(req: VwpProtocol.ApprovalReqMsg?) {
            controlView.renderApproval(req)
            if (req != null) showGlobalApprovalSheet(req) else dismissApprovalSheet()
        }

        override fun onVaultUpdated(ok: Boolean, status: String) {
            spacesView.vaultView.onVaultResult(ok, status)
        }

        override fun onHistoryUpdated() {
            spacesView.vaultView.render()
        }

        override fun onSpeakerUpdated(ctx: VwpProtocol.SpeakerCtxMsg) {
            spacesView.homeProfilesView.render()
        }

        override fun onServerSyncUpdated() {
            controlView.renderAgentSnap(hub.agentSnap)
            controlView.renderWorkflows()
            spacesView.render()
            settingsView.refresh()
        }

        override fun onRemoteDictationResult(text: String) {
            controlView.onRemoteDictationResult(text)
            Toast.makeText(this@MainActivity, "Typed on desktop", Toast.LENGTH_SHORT).show()
        }

        override fun onToast(message: String) {
            Toast.makeText(this@MainActivity, message, Toast.LENGTH_SHORT).show()
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        // True edge-to-edge obsidian window with light-on-dark system bar icons
        WindowCompat.setDecorFitsSystemWindows(window, false)
        window.statusBarColor = Color.TRANSPARENT
        window.navigationBarColor = Color.TRANSPARENT
        WindowCompat.getInsetsController(window, window.decorView)?.apply {
            isAppearanceLightStatusBars = false
            isAppearanceLightNavigationBars = false
        }

        hub = RosieSessionHub(this)
        hub.addObserver(hubObserver)
        RosiePalettes.setCustomColors(hub.cfg.customColor0, hub.cfg.customColor1, hub.cfg.customColor2)

        val root = buildShell()
        setContentView(root)
        applySafeInsets(root)

        handleIncomingIntent(intent)
        applyThemeAcrossViews()
        hub.start()
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
    }

    override fun onResume() {
        super.onResume()
        hub.reloadConfig(reconnectIfNeeded = false)
        if (hub.connected) hub.syncFromServer()
        auraBackdrop.setActive(true)
        setActiveTabAnim(true)
        chatView.updateConnectionHint()
        settingsView.refresh()
    }

    override fun onPause() {
        auraBackdrop.setActive(false)
        setActiveTabAnim(false)
        super.onPause()
    }

    override fun onDestroy() {
        dismissApprovalSheet()
        hub.removeObserver(hubObserver)
        hub.shutdown()
        scope.cancel()
        super.onDestroy()
    }

    private fun applySafeInsets(root: View) {
        ViewCompat.setOnApplyWindowInsetsListener(root) { _, insets ->
            val sys = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            val ime = insets.getInsets(WindowInsetsCompat.Type.ime())
            val imeOpen = ime.bottom > sys.bottom + RosieTokens.dp(this, 48f)

            val topPad = sys.top + RosieTokens.dp(this, 4f)
            val bottomPad = max(sys.bottom, ime.bottom)
            mainColumn.setPadding(sys.left, topPad, sys.right, bottomPad)

            // Hide bottom nav while soft keyboard is raised so composers sit flush with zero clipping!
            navBar.visibility = if (imeOpen) View.GONE else View.VISIBLE
            insets
        }
        ViewCompat.requestApplyInsets(root)
    }

    private fun handleIncomingIntent(intent: Intent?) {
        if (intent == null) return
        val uriStr = intent.dataString
        if (!uriStr.isNullOrBlank() && uriStr.startsWith("rosie://", ignoreCase = true)) {
            applyPairingString(uriStr)
        }
        val targetTab = intent.getStringExtra(EXTRA_OPEN_TAB)
        if (!targetTab.isNullOrBlank()) {
            val found = when (targetTab.lowercase()) {
                "vault", "home", "spaces" -> Tab.SPACES
                "agent", "control", "dictate" -> Tab.CONTROL
                "settings" -> Tab.SETTINGS
                else -> Tab.CHAT
            }
            selectTab(found)
        }
        if (intent.getBooleanExtra(EXTRA_START_VOICE, false)) {
            selectTab(Tab.CHAT)
            contentFrame.postDelayed({ chatView.toggleVoiceCapture() }, 200L)
        }
    }

    private fun buildShell(): View {
        val frame = FrameLayout(this).apply {
            setBackgroundColor(RosieTokens.CANVAS)
            clipChildren = false
            clipToPadding = false
        }

        auraBackdrop = RosieAuraBackdrop(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
        }
        frame.addView(auraBackdrop)

        val maxColW = minOf(resources.displayMetrics.widthPixels, RosieTokens.dp(this, 560f))
        mainColumn = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            clipChildren = false
            clipToPadding = false
            layoutParams = FrameLayout.LayoutParams(
                maxColW,
                ViewGroup.LayoutParams.MATCH_PARENT,
                Gravity.CENTER_HORIZONTAL,
            )
        }

        // Full-bleed Workspace Content Container (zero redundant "Rosie" / "XXms" top header!)
        contentFrame = FrameLayout(this).apply {
            clipChildren = false
            clipToPadding = false
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }

        val hasMic: () -> Boolean = {
            ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        }
        val reqMic: () -> Unit = {
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }

        chatView = ChatCompanionView(
            context = this,
            hub = hub,
            requestMicPermission = reqMic,
            hasMicPermission = hasMic,
            onOpenSettings = { selectTab(Tab.SETTINGS) },
        )
        controlView = AgentStudioView(this, hub, hasMic, reqMic)
        spacesView = SpacesView(this, hub, hasMic, reqMic) { prompt ->
            selectTab(Tab.CHAT)
            hub.sendChatMessage(prompt)
        }
        settingsView = SettingsCompanionView(
            context = this,
            hub = hub,
            onScanQr = { launchQrScanner() },
            onPasteLink = { applyPairingString(it) },
            onRequestMic = reqMic,
            onRunDiagnostics = { runProbe() },
        )

        contentFrame.addView(chatView)
        contentFrame.addView(controlView)
        contentFrame.addView(spacesView)
        contentFrame.addView(settingsView)
        mainColumn.addView(contentFrame)

        // Quiet hairline bottom navigation bar
        navBar = RosieNavBar(this, Tab.entries.map { it.label }) { idx ->
            selectTab(Tab.entries[idx])
        }
        mainColumn.addView(navBar)

        frame.addView(mainColumn)
        selectTab(Tab.CHAT)
        return frame
    }

    private fun selectTab(tab: Tab) {
        activeTab = tab
        chatView.visibility = if (tab == Tab.CHAT) View.VISIBLE else View.GONE
        controlView.visibility = if (tab == Tab.CONTROL) View.VISIBLE else View.GONE
        spacesView.visibility = if (tab == Tab.SPACES) View.VISIBLE else View.GONE
        settingsView.visibility = if (tab == Tab.SETTINGS) View.VISIBLE else View.GONE

        navBar.select(tab.ordinal, animate = true)
        setActiveTabAnim(true)
        if (hub.connected && (tab == Tab.CONTROL || tab == Tab.SPACES)) {
            hub.syncFromServer()
        }
        if (tab == Tab.SPACES) spacesView.render()
        if (tab == Tab.SETTINGS) settingsView.refresh()
    }

    private fun setActiveTabAnim(resumed: Boolean) {
        chatView.mascotView.setActive(resumed && activeTab == Tab.CHAT)
        controlView.setSurfaceActive(resumed && activeTab == Tab.CONTROL)
        settingsView.previewMascot.setActive(resumed && activeTab == Tab.SETTINGS)
    }

    private fun applyThemeAcrossViews() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        auraBackdrop.setTheme(hub.cfg.palette, hub.cfg.glowIntensity)
        navBar.setAccentColor(accent)
        chatView.refreshTheme()
        controlView.refreshTheme()
        spacesView.refreshTheme()
        settingsView.refresh()
    }

    private fun launchQrScanner() {
        qrLauncher.launch(Intent(this, QrScanActivity::class.java))
    }

    private fun applyPairingString(raw: String?) {
        val parsed = RosiePairUri.parse(raw)
        if (parsed == null) {
            Toast.makeText(this, "Invalid pairing link", Toast.LENGTH_SHORT).show()
            return
        }
        hub.updateConfig(reconnect = true) {
            it.copy(host = parsed.host, port = parsed.port, token = parsed.token, certPin = parsed.certPin)
        }
        Toast.makeText(this, "Paired with ${parsed.host}:${parsed.port}", Toast.LENGTH_SHORT).show()
        runProbe()
    }

    private fun runProbe() {
        val cfg = hub.cfg
        if (!cfg.isConfigured) {
            Toast.makeText(this, "Enter host and token first", Toast.LENGTH_SHORT).show()
            return
        }
        scope.launch {
            val res = withContext(Dispatchers.IO) { RosieClient.probe(cfg) }
            if (res.ok) {
                Toast.makeText(this@MainActivity, "Connected (${res.rttMs.toInt()} ms)", Toast.LENGTH_SHORT).show()
                hub.client.connect(cfg)
            } else {
                Toast.makeText(this@MainActivity, res.error ?: "Connection failed", Toast.LENGTH_LONG).show()
            }
            settingsView.refresh()
        }
    }

    private fun showGlobalApprovalSheet(req: VwpProtocol.ApprovalReqMsg) {
        dismissApprovalSheet()
        approvalSheet = RosieComponents.showBottomSheet(
            this,
            title = "Tier-2 approval",
            subtitle = req.action,
            cancelable = false,
        ) { body, dismiss ->
            if (req.target.isNotBlank() || req.detail.isNotBlank()) {
                body.addView(TextView(this).apply {
                    text = listOf(req.target, req.detail).filter { it.isNotBlank() }.joinToString("\n")
                    textSize = RosieTokens.Type.SUBTITLE_SP
                    setTextColor(RosieTokens.INK_SECONDARY)
                    setLineSpacing(0f, 1.35f)
                    setPadding(0, 0, 0, RosieTokens.dp(this@MainActivity, 14f))
                })
            }
            val codeWrap = RosieComponents.underlineInput(
                this,
                hintText = "Confirmation code",
                initial = req.tier2Code,
                accentColor = RosieTokens.AMBER,
            )
            body.addView(codeWrap)
            val row = LinearLayout(this).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(this@MainActivity, 18f), 0, 0)
            }
            row.addView(RosieComponents.textAction(this, "Deny", RosieTokens.CORAL) {
                hub.submitApproval(false, "")
                dismiss()
            })
            row.addView(RosieComponents.accentButton(this, "Approve", RosieTokens.SAGE, solid = true) {
                hub.submitApproval(true, RosieComponents.extractInput(codeWrap).text.toString())
                dismiss()
            })
            body.addView(row)
        }
    }

    private fun dismissApprovalSheet() {
        try {
            approvalSheet?.dismiss()
        } catch (_: Throwable) {
        }
        approvalSheet = null
    }

    companion object {
        const val EXTRA_OPEN_TAB = "rosie_open_tab"
        const val EXTRA_START_VOICE = "rosie_start_voice"
    }
}
