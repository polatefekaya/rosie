package dev.rosie.android.ui

import android.Manifest
import android.app.Activity
import android.app.Dialog
import android.content.Intent
import android.content.pm.PackageManager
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
import dev.rosie.android.design.RosieAuraBackdrop
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieNavBar
import dev.rosie.android.design.RosieStatusDot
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

/**
 * Rosie Android Companion App Shell:
 *  - Pure smoked-obsidian canvas (`#08090D`) with ultra-lightweight downsampled `RosieAuraBackdrop`
 *  - Minimal borderless header (`Rosie` + quiet glowing status dot & label)
 *  - 4 cohesive borderless workspaces: `Chat` · `Control` · `Spaces` · `Settings`
 *  - Smoked-obsidian bottom-sheet Tier-2 security approval whenever desktop requests elevation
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
    private lateinit var statusDot: RosieStatusDot
    private lateinit var statusText: TextView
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
            refreshHeaderStatus()
            settingsView.refresh()
        }

        override fun onConfigChanged(cfg: RosieConfigData) {
            applyThemeAcrossViews()
        }

        override fun onChatUpdated() {
            chatView.renderMessages()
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
            refreshHeaderStatus()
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
        hub = RosieSessionHub(this)
        hub.addObserver(hubObserver)
        RosiePalettes.setCustomColors(hub.cfg.customColor0, hub.cfg.customColor1, hub.cfg.customColor2)

        setContentView(buildShell())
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
        auraBackdrop.setActive(true)
        setActiveTabAnim(true)
        refreshHeaderStatus()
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
        }

        auraBackdrop = RosieAuraBackdrop(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
        }
        frame.addView(auraBackdrop)

        val maxColW = minOf(resources.displayMetrics.widthPixels, RosieTokens.dp(this, 560f))
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = FrameLayout.LayoutParams(
                maxColW,
                ViewGroup.LayoutParams.MATCH_PARENT,
                Gravity.CENTER_HORIZONTAL,
            )
        }

        val g = RosieTokens.dp(this, RosieTokens.Space.GUTTER)

        // Quiet borderless header
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(this@MainActivity, 14f), g, RosieTokens.dp(this@MainActivity, 10f))
        }
        header.addView(TextView(this).apply {
            text = "Rosie"
            textSize = RosieTokens.Type.DISPLAY_SP
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_PRIMARY)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })

        val statusTouch = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieTokens.dp(this@MainActivity, 8f), RosieTokens.dp(this@MainActivity, 6f), 0, RosieTokens.dp(this@MainActivity, 6f))
            background = RosieComponents.borderlessRipple(this@MainActivity)
            setOnClickListener {
                if (!hub.cfg.isConfigured || !hub.connected) {
                    selectTab(Tab.SETTINGS)
                } else {
                    hub.client.ping()
                }
            }
        }
        statusDot = RosieStatusDot(this).apply {
            (layoutParams as LinearLayout.LayoutParams).rightMargin = RosieTokens.dp(this@MainActivity, 6f)
        }
        statusText = TextView(this).apply {
            text = "Not paired"
            textSize = 13f
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_SECONDARY)
        }
        statusTouch.addView(statusDot)
        statusTouch.addView(statusText)
        header.addView(statusTouch)
        column.addView(header)

        // Workspace Content Container
        contentFrame = FrameLayout(this).apply {
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }

        val hasMic: () -> Boolean = {
            ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        }
        val reqMic: () -> Unit = {
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }

        chatView = ChatCompanionView(this, hub, reqMic, hasMic)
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
        column.addView(contentFrame)

        // Borderless hairline bottom navigation bar (zero floating dock box!)
        navBar = RosieNavBar(this, Tab.entries.map { it.label }) { idx ->
            selectTab(Tab.entries[idx])
        }
        column.addView(navBar)

        frame.addView(column)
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
        refreshHeaderStatus()
    }

    private fun refreshHeaderStatus() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        when {
            hub.connected -> {
                val rtt = if (hub.rttMs > 0.0) " · ${hub.rttMs.toInt()} ms" else ""
                val inc = if (hub.cfg.incognito) "Incognito" else "Online$rtt"
                val col = if (hub.cfg.incognito) RosieTokens.INCOGNITO else RosieTokens.SAGE
                statusDot.setColor(col)
                statusText.text = inc
                statusText.setTextColor(col)
            }
            hub.gameModePaused -> {
                statusDot.setColor(RosieTokens.AMBER)
                statusText.text = "Game mode"
                statusText.setTextColor(RosieTokens.AMBER)
            }
            !hub.cfg.isConfigured -> {
                statusDot.setColor(accent)
                statusText.text = "Pair desktop"
                statusText.setTextColor(accent)
            }
            else -> {
                statusDot.setColor(RosieTokens.CORAL)
                statusText.text = "Offline"
                statusText.setTextColor(RosieTokens.CORAL)
            }
        }
    }

    private fun launchQrScanner() {
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            qrLauncher.launch(Intent(this, QrScanActivity::class.java))
        } else {
            permLauncher.launch(arrayOf(Manifest.permission.CAMERA))
        }
    }

    private fun applyPairingString(raw: String?) {
        val parsed = RosiePairUri.parse(raw)
        if (parsed == null) {
            Toast.makeText(this, "Invalid rosie:// pairing link", Toast.LENGTH_SHORT).show()
            return
        }
        hub.prefs.applyPairUri(parsed)
        hub.reloadConfig(reconnectIfNeeded = true)
        runProbe()
    }

    private fun runProbe() {
        val snap = hub.cfg
        statusText.text = "Connecting…"
        scope.launch {
            val res = withContext(Dispatchers.IO) { RosieClient.probe(snap, 3500L) }
            if (res.ok) {
                Toast.makeText(
                    this@MainActivity,
                    "Connected · ${res.serverModel} · ${res.rttMs.toInt()} ms",
                    Toast.LENGTH_SHORT,
                ).show()
                hub.client.connect(snap)
            } else {
                Toast.makeText(this@MainActivity, res.error.ifBlank { "Connection failed" }, Toast.LENGTH_SHORT).show()
                refreshHeaderStatus()
                settingsView.refresh()
            }
        }
    }

    private fun showGlobalApprovalSheet(req: VwpProtocol.ApprovalReqMsg) {
        dismissApprovalSheet()
        val detail = listOf(req.target, req.detail).filter { it.isNotBlank() }.joinToString("\n")
        approvalSheet = RosieComponents.showBottomSheet(
            ctx = this,
            title = "Tier-2 approval required",
            subtitle = req.action,
            cancelable = false,
        ) { body, dismiss ->
            if (detail.isNotBlank()) {
                body.addView(TextView(this).apply {
                    text = detail
                    textSize = RosieTokens.Type.SUBTITLE_SP
                    setTextColor(RosieTokens.INK_SECONDARY)
                    setPadding(0, 0, 0, RosieTokens.dp(this@MainActivity, 12f))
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
        approvalSheet?.dismiss()
        approvalSheet = null
    }

    companion object {
        const val EXTRA_OPEN_TAB = "rosie_open_tab"
        const val EXTRA_START_VOICE = "rosie_start_voice"
    }
}
