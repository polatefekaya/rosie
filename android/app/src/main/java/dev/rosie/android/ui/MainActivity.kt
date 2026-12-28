package dev.rosie.android.ui

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Color
import android.os.Bundle
import android.os.SystemClock
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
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
import kotlin.math.min

/**
 * Rosie Android Companion App Shell:
 *  - Full-bleed animated Linux Cairo ambient wash (`RosieCairoGlow`) on smoked obsidian
 *  - Minimal top header with Wild-Rose brand wordmark + live TLS/RTT connection pill
 *  - 5 clean workspaces: Chat · Agent · Vault · Home · Settings
 *  - Global interactive Tier-2 Security Approval modal whenever desktop requests elevation
 */
class MainActivity : AppCompatActivity() {

    enum class Tab(val label: String, val key: String) {
        CHAT("Chat", "chat"),
        AGENT("Agent", "agent"),
        VAULT("Vault", "vault"),
        HOME("Home", "home"),
        SETTINGS("Settings", "settings"),
    }

    private val scope = CoroutineScope(SupervisorJob() + Dispatchers.Main)
    private lateinit var hub: RosieSessionHub

    private lateinit var glowBackdrop: LiveCairoBackdropView
    private lateinit var statusPill: TextView
    private lateinit var contentFrame: FrameLayout
    private val dockButtons = ArrayList<TextView>(Tab.entries.size)

    private lateinit var chatView: ChatCompanionView
    private lateinit var agentView: AgentStudioView
    private lateinit var vaultView: VaultCompanionView
    private lateinit var homeView: SmartHomeProfilesView
    private lateinit var settingsView: SettingsCompanionView

    private var activeTab: Tab = Tab.CHAT
    private var approvalDialog: AlertDialog? = null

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
        }

        override fun onAudioFrame(frame: MascotAudioFrame) {
            chatView.feedAudio(frame)
            homeView.feedAudio(frame)
        }

        override fun onAgentSnapChanged(snap: VwpProtocol.AgentSnapMsg) {
            agentView.renderAgentSnap(snap)
        }

        override fun onApprovalRequested(req: VwpProtocol.ApprovalReqMsg?) {
            agentView.renderApproval(req)
            if (req != null) showGlobalApprovalModal(req) else dismissApprovalModal()
        }

        override fun onVaultUpdated(ok: Boolean, status: String) {
            vaultView.onVaultResult(ok, status)
        }

        override fun onHistoryUpdated() {
            vaultView.render()
        }

        override fun onSpeakerUpdated(ctx: VwpProtocol.SpeakerCtxMsg) {
            homeView.render()
            refreshHeaderStatus()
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
        glowBackdrop.setActive(true)
        setActiveTabAnim(true)
        refreshHeaderStatus()
        settingsView.refresh()
    }

    override fun onPause() {
        glowBackdrop.setActive(false)
        setActiveTabAnim(false)
        super.onPause()
    }

    override fun onDestroy() {
        dismissApprovalModal()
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
            val found = Tab.entries.firstOrNull { it.key.equals(targetTab, ignoreCase = true) }
            if (found != null) selectTab(found)
        }
        if (intent.getBooleanExtra(EXTRA_START_VOICE, false)) {
            selectTab(Tab.CHAT)
            contentFrame.postDelayed({ chatView.toggleVoiceCapture() }, 220L)
        }
    }

    private fun buildShell(): View {
        val frame = FrameLayout(this).apply {
            setBackgroundColor(RosieUiKit.BG_OBSIDIAN)
        }

        glowBackdrop = LiveCairoBackdropView(this).apply {
            layoutParams = FrameLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.MATCH_PARENT,
            )
        }
        frame.addView(glowBackdrop)

        // Centered responsive column (sleek on both phones and tablets)
        val maxColW = minOf(resources.displayMetrics.widthPixels, RosieUiKit.dp(this, 520f))
        val column = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = FrameLayout.LayoutParams(
                maxColW,
                ViewGroup.LayoutParams.MATCH_PARENT,
                Gravity.CENTER_HORIZONTAL,
            )
        }

        // Minimal Top Header
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(
                RosieUiKit.dp(this@MainActivity, 18f),
                RosieUiKit.dp(this@MainActivity, 14f),
                RosieUiKit.dp(this@MainActivity, 18f),
                RosieUiKit.dp(this@MainActivity, 8f),
            )
        }
        header.addView(TextView(this).apply {
            text = "Rosie"
            textSize = 21f
            letterSpacing = 0.02f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        statusPill = TextView(this).apply {
            text = "Not paired"
            textSize = 12f
            typeface = RosieUiKit.FONT_MEDIUM
            setPadding(
                RosieUiKit.dp(this@MainActivity, 12f),
                RosieUiKit.dp(this@MainActivity, 6f),
                RosieUiKit.dp(this@MainActivity, 12f),
                RosieUiKit.dp(this@MainActivity, 6f),
            )
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener {
                if (!hub.cfg.isConfigured || !hub.connected) {
                    selectTab(Tab.SETTINGS)
                } else {
                    hub.client.ping()
                }
            }
        }
        header.addView(statusPill)
        column.addView(header)

        // Workspace Content Container
        contentFrame = FrameLayout(this).apply {
            layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        chatView = ChatCompanionView(
            context = this,
            hub = hub,
            requestMicPermission = { permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO)) },
            hasMicPermission = {
                ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
            },
        )
        agentView = AgentStudioView(this, hub)
        vaultView = VaultCompanionView(this, hub) { prompt ->
            selectTab(Tab.CHAT)
            hub.sendChatMessage(prompt)
        }
        homeView = SmartHomeProfilesView(
            context = this,
            hub = hub,
            hasMicPermission = {
                ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
            },
            requestMicPermission = { permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO)) },
        )
        settingsView = SettingsCompanionView(
            context = this,
            hub = hub,
            onScanQr = { launchQrScanner() },
            onPasteLink = { applyPairingString(it) },
            onRequestMic = { permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO)) },
            onRunDiagnostics = { runProbe() },
        )

        contentFrame.addView(chatView)
        contentFrame.addView(agentView)
        contentFrame.addView(vaultView)
        contentFrame.addView(homeView)
        contentFrame.addView(settingsView)
        column.addView(contentFrame)

        // Floating Smoked-Obsidian Bottom Navigation Dock
        val dockWrap = FrameLayout(this).apply {
            setPadding(
                RosieUiKit.dp(this@MainActivity, 14f),
                RosieUiKit.dp(this@MainActivity, 6f),
                RosieUiKit.dp(this@MainActivity, 14f),
                RosieUiKit.dp(this@MainActivity, 14f),
            )
        }
        val dock = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(
                RosieUiKit.dp(this@MainActivity, 6f),
                RosieUiKit.dp(this@MainActivity, 6f),
                RosieUiKit.dp(this@MainActivity, 6f),
                RosieUiKit.dp(this@MainActivity, 6f),
            )
            background = RosieUiKit.glassBg(this@MainActivity, RosieUiKit.SURFACE_ELEVATED, 24f)
        }
        dockButtons.clear()
        for (tab in Tab.entries) {
            val btn = TextView(this).apply {
                text = tab.label
                textSize = 12.5f
                gravity = Gravity.CENTER
                typeface = RosieUiKit.FONT_MEDIUM
                setPadding(0, RosieUiKit.dp(this@MainActivity, 9f), 0, RosieUiKit.dp(this@MainActivity, 9f))
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener { selectTab(tab) }
            }
            dockButtons.add(btn)
            dock.addView(btn)
        }
        dockWrap.addView(dock)
        column.addView(dockWrap)

        frame.addView(column)
        selectTab(Tab.CHAT)
        return frame
    }

    private fun selectTab(tab: Tab) {
        activeTab = tab
        chatView.visibility = if (tab == Tab.CHAT) View.VISIBLE else View.GONE
        agentView.visibility = if (tab == Tab.AGENT) View.VISIBLE else View.GONE
        vaultView.visibility = if (tab == Tab.VAULT) View.VISIBLE else View.GONE
        homeView.visibility = if (tab == Tab.HOME) View.VISIBLE else View.GONE
        settingsView.visibility = if (tab == Tab.SETTINGS) View.VISIBLE else View.GONE

        setActiveTabAnim(true)
        if (tab == Tab.VAULT) vaultView.render()
        if (tab == Tab.HOME) homeView.render()
        if (tab == Tab.SETTINGS) settingsView.refresh()
        refreshDockStyles()
    }

    private fun setActiveTabAnim(resumed: Boolean) {
        chatView.mascotView.setActive(resumed && activeTab == Tab.CHAT)
        agentView.mascotView.setActive(resumed && activeTab == Tab.AGENT)
        homeView.enrollMascot.setActive(resumed && activeTab == Tab.HOME)
        settingsView.previewMascot.setActive(resumed && activeTab == Tab.SETTINGS)
    }

    private fun refreshDockStyles() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        for (i in Tab.entries.indices) {
            val sel = Tab.entries[i] == activeTab
            val btn = dockButtons[i]
            btn.setTextColor(if (sel) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
            btn.background = if (sel) RosieUiKit.pillBg(this, accent, 18f) else null
        }
    }

    private fun applyThemeAcrossViews() {
        glowBackdrop.setTheme(hub.cfg.palette, hub.cfg.glowIntensity)
        chatView.refreshTheme()
        agentView.refreshTheme()
        vaultView.refreshTheme()
        homeView.refreshTheme()
        settingsView.refresh()
        refreshDockStyles()
        refreshHeaderStatus()
    }

    private fun refreshHeaderStatus() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        when {
            hub.connected -> {
                val rtt = if (hub.rttMs > 0.0) " · ${hub.rttMs.toInt()}ms" else ""
                val inc = if (hub.cfg.incognito) "Incognito" else "Online$rtt"
                statusPill.text = inc
                val col = if (hub.cfg.incognito) RosieUiKit.COLOR_INCOGNITO else RosieUiKit.COLOR_SAGE
                statusPill.setTextColor(col)
                statusPill.background = RosieUiKit.glassBg(this, RosieUiKit.tintedFill(col, 28), 16f, RosieUiKit.tintedFill(col, 90))
            }
            hub.gameModePaused -> {
                statusPill.text = "Game Mode"
                statusPill.setTextColor(RosieUiKit.COLOR_AMBER)
                statusPill.background = RosieUiKit.glassBg(this, RosieUiKit.tintedFill(RosieUiKit.COLOR_AMBER, 28), 16f, RosieUiKit.tintedFill(RosieUiKit.COLOR_AMBER, 95))
            }
            !hub.cfg.isConfigured -> {
                statusPill.text = "Pair Desktop"
                statusPill.setTextColor(accent)
                statusPill.background = RosieUiKit.glassBg(this, RosieUiKit.tintedFill(accent, 30), 16f, RosieUiKit.tintedFill(accent, 95))
            }
            else -> {
                statusPill.text = "Offline"
                statusPill.setTextColor(RosieUiKit.COLOR_CORAL)
                statusPill.background = RosieUiKit.glassBg(this, RosieUiKit.tintedFill(RosieUiKit.COLOR_CORAL, 26), 16f, RosieUiKit.tintedFill(RosieUiKit.COLOR_CORAL, 90))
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
        statusPill.text = "Connecting…"
        scope.launch {
            val res = withContext(Dispatchers.IO) { RosieClient.probe(snap, 3500L) }
            if (res.ok) {
                Toast.makeText(
                    this@MainActivity,
                    "Connected · ${res.serverModel} · ${res.rttMs.toInt()}ms",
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

    private fun showGlobalApprovalModal(req: VwpProtocol.ApprovalReqMsg) {
        dismissApprovalModal()
        val codeIn = EditText(this).apply {
            hint = "Confirmation code"
            setText(req.tier2Code)
            typeface = RosieUiKit.FONT_MONO
        }
        val msg = buildString {
            append(req.action)
            if (req.target.isNotBlank()) append("\nTarget: ${req.target}")
            if (req.detail.isNotBlank()) append("\n${req.detail}")
        }
        approvalDialog = AlertDialog.Builder(this)
            .setTitle("Tier-2 Approval Required")
            .setMessage(msg)
            .setView(codeIn)
            .setCancelable(false)
            .setPositiveButton("Approve") { _, _ ->
                hub.submitApproval(true, codeIn.text.toString())
            }
            .setNegativeButton("Deny") { _, _ ->
                hub.submitApproval(false, "")
            }
            .show()
    }

    private fun dismissApprovalModal() {
        approvalDialog?.dismiss()
        approvalDialog = null
    }

    /** Full-bleed animated Linux Cairo ambient wash behind the companion shell. */
    private class LiveCairoBackdropView(context: Context) : View(context) {
        private val cairoGlow = RosieCairoGlow()
        private var palette = "rose"
        private var intensity = 1.15f
        private var active = true
        private var animTime = 0f
        private var lastMs = 0L

        fun setTheme(pal: String, glow: Float) {
            palette = pal
            intensity = glow
            invalidate()
        }

        fun setActive(a: Boolean) {
            active = a
            if (a) {
                lastMs = SystemClock.elapsedRealtime()
                postInvalidateOnAnimation()
            }
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return

            val now = SystemClock.elapsedRealtime()
            val dt = if (lastMs > 0L) ((now - lastMs) / 1000f).coerceIn(0.001f, 0.033f) else 0.016f
            lastMs = now
            animTime += dt

            if (intensity > 0.01f) {
                val phase = animTime * 0.14f
                val ox = w * 0.5f
                val rx = min(w * 0.78f, 520f * resources.displayMetrics.density)
                val ry = min(h * 0.48f, 340f * resources.displayMetrics.density)

                cairoGlow.drawUnifiedWash(
                    canvas, palette, false,
                    ox, 0f, rx, ry,
                    phase, min(0.50f, 0.38f * intensity),
                )
                cairoGlow.drawUnifiedWash(
                    canvas, palette, false,
                    ox, 0f, rx * 0.65f, ry * 0.42f,
                    phase * 1.4f + 0.22f, min(0.62f, 0.48f * intensity),
                )
            }

            if (active && intensity > 0.01f) {
                postInvalidateOnAnimation()
            }
        }
    }

    companion object {
        const val EXTRA_OPEN_TAB = "rosie_open_tab"
        const val EXTRA_START_VOICE = "rosie_start_voice"
    }
}
