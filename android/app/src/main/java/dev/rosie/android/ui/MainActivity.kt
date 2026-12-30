package dev.rosie.android.ui

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.view.MotionEvent
import androidx.activity.SystemBarStyle
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.lifecycle.lifecycleScope
import dev.rosie.android.core.DesktopTab
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosiePairUri
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext
import java.io.File

/**
 * Rosie Android Companion App Entry Activity.
 *
 * Clean edge-to-edge Jetpack Compose shell hosting `RosieAppRoot` while keeping the
 * Android Keyboard IME (`ime/`) completely lean and independent.
 */
class MainActivity : AppCompatActivity() {

    /** Kept for backward compatibility with `RosieImeService` launch intents. */
    enum class Tab(val label: String, val key: String) {
        CHAT("Chat", "chat"),
        CONTROL("Control", "agent"),
        SPACES("Spaces", "spaces"),
        SETTINGS("Settings", "settings"),
    }

    private lateinit var hub: RosieSessionHub
    private lateinit var controller: RosieAppController
    private var pendingMicAction: (() -> Unit)? = null
    private var pendingUploadScope: String = "private"
    private var pendingUploadMeetingId: String = ""

    private val filePickerLauncher = registerForActivityResult(ActivityResultContracts.OpenMultipleDocuments()) { uris ->
        if (uris.isNotEmpty()) {
            val scope = pendingUploadScope
            val mtgId = pendingUploadMeetingId
            pendingUploadScope = "private"
            pendingUploadMeetingId = ""
            for (u in uris) {
                hub.enqueueVaultUpload(u, scope = scope, linkMeetingId = mtgId)
            }
            controller.showToast(
                if (uris.size == 1) "Uploading file to Rosie…"
                else "Uploading ${uris.size} files to Rosie…",
            )
        }
    }

    private val qrLauncher = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { res ->
        if (res.resultCode == Activity.RESULT_OK) {
            applyPairingString(res.data?.getStringExtra(QrScanActivity.EXTRA_URI))
        }
    }

    private val permLauncher = registerForActivityResult(ActivityResultContracts.RequestMultiplePermissions()) { granted ->
        controller.refresh()
        val micOk = granted[Manifest.permission.RECORD_AUDIO] == true || hasMicPermission()
        val next = pendingMicAction
        pendingMicAction = null
        if (micOk) {
            next?.invoke()
        } else if (next != null) {
            controller.showToast("Microphone permission required")
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)

        enableEdgeToEdge(
            statusBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
            navigationBarStyle = SystemBarStyle.dark(Color.TRANSPARENT),
        )
        enableHighRefreshRate()

        hub = RosieSessionHub(this)
        RosiePalettes.setCustomColors(hub.cfg.customColor0, hub.cfg.customColor1, hub.cfg.customColor2)
        controller = RosieAppController(hub)

        handleIncomingIntent(intent)
        hub.start()

        setContent {
            RosieAppRoot(
                controller = controller,
                hasMicPermission = { hasMicPermission() },
                onRequestMicAndRun = { action -> runWithMicPermission(action) },
                onScanQr = { qrLauncher.launch(Intent(this, QrScanActivity::class.java)) },
                onPasteLink = { applyPairingString(it) },
                onRunProbe = { runProbe() },
                onPickVaultFile = { scope, linkMeetingId ->
                    pendingUploadScope = scope
                    pendingUploadMeetingId = linkMeetingId
                    filePickerLauncher.launch(arrayOf("*/*"))
                },
                onOpenDownloadedFile = { file, mime, title ->
                    openDownloadedFile(file, mime, title)
                },
            )
        }
    }

    override fun onNewIntent(intent: Intent) {
        super.onNewIntent(intent)
        handleIncomingIntent(intent)
    }

    override fun onResume() {
        super.onResume()
        hub.reloadConfig(reconnectIfNeeded = false)
        if (hub.connected) hub.syncFromServer()
        controller.refresh()
    }

    override fun dispatchTouchEvent(ev: MotionEvent?): Boolean {
        if (ev != null && ::hub.isInitialized && hub.isScreenStreaming) {
            window?.decorView?.requestUnbufferedDispatch(ev)
        }
        return super.dispatchTouchEvent(ev)
    }

    override fun dispatchGenericMotionEvent(ev: MotionEvent?): Boolean {
        if (ev != null && ::hub.isInitialized && hub.isScreenStreaming) {
            window?.decorView?.requestUnbufferedDispatch(ev)
        }
        return super.dispatchGenericMotionEvent(ev)
    }

    override fun onDestroy() {
        controller.dispose()
        hub.shutdown()
        super.onDestroy()
    }

    private fun enableHighRefreshRate() {
        try {
            val disp = if (android.os.Build.VERSION.SDK_INT >= android.os.Build.VERSION_CODES.R) {
                display
            } else {
                @Suppress("DEPRECATION")
                windowManager.defaultDisplay
            } ?: return
            val cur = disp.mode
            val best = disp.supportedModes
                .filter { it.physicalWidth == cur.physicalWidth && it.physicalHeight == cur.physicalHeight }
                .maxByOrNull { it.refreshRate } ?: return
            val lp = window.attributes
            lp.preferredDisplayModeId = best.modeId
            lp.preferredRefreshRate = best.refreshRate
            window.attributes = lp
        } catch (_: Throwable) {
        }
    }

    private fun hasMicPermission(): Boolean =
        ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED

    private fun runWithMicPermission(action: () -> Unit) {
        if (hasMicPermission()) {
            action()
        } else {
            pendingMicAction = action
            permLauncher.launch(arrayOf(Manifest.permission.RECORD_AUDIO))
        }
    }

    private fun handleIncomingIntent(intent: Intent?) {
        if (intent == null) return
        val uriStr = intent.dataString
        if (!uriStr.isNullOrBlank() && uriStr.startsWith("rosie://", ignoreCase = true)) {
            applyPairingString(uriStr)
        }
        val targetTab = intent.getStringExtra(EXTRA_OPEN_TAB)
        if (!targetTab.isNullOrBlank()) {
            when (targetTab.lowercase()) {
                "vault" -> controller.openWorkspace(RosieRoute.Vault)
                "home", "smarthome" -> controller.openWorkspace(RosieRoute.SmartHome)
                "spaces" -> controller.openWorkspace(RosieRoute.Vault)
                "agent", "control" -> controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.AGENT))
                "dictate" -> controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.LAPEL_MIC))
                "settings" -> controller.openWorkspace(RosieRoute.SettingsHub)
                else -> controller.popToRoot()
            }
        }
        if (intent.getBooleanExtra(EXTRA_START_VOICE, false)) {
            runWithMicPermission {
                controller.push(RosieRoute.VoiceLive)
            }
        }
        // Android Share Sheet ("Share to Rosie"): capture single or multiple shared URIs
        when (intent.action) {
            Intent.ACTION_SEND -> {
                val streamUri: Uri? = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    intent.getParcelableExtra(Intent.EXTRA_STREAM, Uri::class.java)
                } else {
                    @Suppress("DEPRECATION")
                    intent.getParcelableExtra(Intent.EXTRA_STREAM)
                }
                if (streamUri != null) {
                    controller.setPendingShareUris(listOf(streamUri))
                }
            }
            Intent.ACTION_SEND_MULTIPLE -> {
                val list: List<Uri> = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                    intent.getParcelableArrayListExtra(Intent.EXTRA_STREAM, Uri::class.java) ?: emptyList()
                } else {
                    @Suppress("DEPRECATION")
                    intent.getParcelableArrayListExtra<Uri>(Intent.EXTRA_STREAM) ?: emptyList()
                }
                if (list.isNotEmpty()) {
                    controller.setPendingShareUris(list)
                }
            }
        }
    }

    private fun openDownloadedFile(file: File, mime: String, title: String) {
        runCatching {
            val uri = FileProvider.getUriForFile(this, "$packageName.fileprovider", file)
            val viewIntent = Intent(Intent.ACTION_VIEW).apply {
                setDataAndType(uri, mime.ifBlank { "*/*" })
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
            startActivity(Intent.createChooser(viewIntent, title.ifBlank { file.name }))
        }.onFailure {
            controller.showToast("Saved to cache (${file.name})")
        }
    }

    private fun applyPairingString(raw: String?) {
        val parsed = RosiePairUri.parse(raw)
        if (parsed == null) {
            controller.showToast("Invalid pairing link")
            return
        }
        hub.updateConfig(reconnect = true) {
            it.copy(host = parsed.host, port = parsed.port, token = parsed.token, certPin = parsed.certPin)
        }
        controller.showToast("Paired with ${parsed.host}:${parsed.port}")
        runProbe()
    }

    private fun runProbe() {
        val cfg = hub.cfg
        if (!cfg.isConfigured) {
            controller.showToast("Enter host and token first")
            return
        }
        lifecycleScope.launch {
            val res = withContext(Dispatchers.IO) { RosieClient.probe(cfg) }
            if (res.ok) {
                controller.showToast("Connected (${res.rttMs.toInt()} ms)")
                hub.client.connect(cfg)
            } else {
                controller.showToast(res.error ?: "Connection failed")
            }
            controller.refresh()
        }
    }

    companion object {
        const val EXTRA_OPEN_TAB = "rosie_open_tab"
        const val EXTRA_START_VOICE = "rosie_start_voice"
    }
}
