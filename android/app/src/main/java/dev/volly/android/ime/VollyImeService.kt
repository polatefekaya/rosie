package dev.volly.android.ime

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.Typeface
import android.graphics.drawable.ColorDrawable
import android.inputmethodservice.InputMethodService
import android.os.Handler
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.text.TextUtils
import android.view.Gravity
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.core.content.ContextCompat
import dev.volly.android.net.VollyClient
import dev.volly.android.net.VollyConfigData
import dev.volly.android.net.VollyPrefs
import dev.volly.android.net.VwpProtocol
import dev.volly.android.ui.MainActivity

/**
 * Volly Pure Voice Input Panel (InputMethodService) — ZERO QWERTY clutter, ZERO borders.
 *
 * Uses `Theme_DeviceDefault_InputMethod` + transparent window + exact fixed panel height so it
 * floats cleanly at the bottom of any Android app like Linux Volly's Wayland ambient-glow HUD.
 */
class VollyImeService : InputMethodService() {

    private val mainHandler = Handler(Looper.getMainLooper())
    private lateinit var prefs: VollyPrefs
    private var cfg: VollyConfigData = VollyConfigData()

    private var client: VollyClient? = null
    private var mic: VollyMicRecorder? = null
    private var hudView: VollyHudView? = null
    private var historyOverlay: FrameLayout? = null
    private var historyList: LinearLayout? = null

    private var recording = false
    private var processing = false
    private var activeAppProfile = "prose"
    private var bsRepeating = false

    private val bsRepeater = object : Runnable {
        override fun run() {
            if (!bsRepeating) return
            deleteOneChar()
            mainHandler.postDelayed(this, 65L)
        }
    }

    private val clientListener = object : VollyClient.Listener {
        override fun onStateChanged(
            connected: Boolean,
            hello: VwpProtocol.HelloMsg?,
            rttMs: Double,
            error: String?,
        ) {
            mainHandler.post {
                if (connected && hello != null && hello.activeLang.isNotBlank()) {
                    cfg = cfg.copy(lang = hello.activeLang)
                    prefs.setLang(hello.activeLang)
                    hudView?.setLanguage(hello.activeLang)
                }
                hudView?.setConnectionState(connected, rttMs, error)
            }
        }

        override fun onPreview(msg: VwpProtocol.PreviewMsg) {
            mainHandler.post { hudView?.setPreview(msg) }
        }

        override fun onStage(msg: VwpProtocol.StageMsg) {
            mainHandler.post {
                val label = when (msg.stage) {
                    VwpProtocol.STAGE_TRANSCRIBING -> "Transcribing"
                    VwpProtocol.STAGE_POLISHING -> "Polishing"
                    else -> msg.detail.ifBlank { "Polishing" }
                }
                if (processing) hudView?.setMode(VollyHudView.Mode.PROCESSING, false, label)
            }
        }

        override fun onDelta(partialText: String) {
            mainHandler.post { hudView?.setStreamDelta(partialText) }
        }

        override fun onFinal(msg: VwpProtocol.FinalMsg) {
            mainHandler.post { handleFinalDelivery(msg) }
        }

        override fun onLangSync(lang: String) {
            mainHandler.post {
                cfg = cfg.copy(lang = lang)
                prefs.setLang(lang)
                hudView?.setLanguage(lang)
                hapticTick()
            }
        }

        override fun onHistory(items: List<VwpProtocol.HistItem>) {
            mainHandler.post { populateHistoryDrawer(items) }
        }

        override fun onError(code: Int, message: String) {
            mainHandler.post {
                recording = false
                processing = false
                mic?.stop()
                hudView?.setMode(VollyHudView.Mode.IDLE)
                hudView?.setConnectionState(client?.authenticated == true, client?.rttMs ?: 0.0, message)
            }
        }
    }

    override fun onCreate() {
        // Restore true floating bottom-docked InputMethod window theme (Application uses
        // Theme.AppCompat.NoActionBar for MainActivity, which would otherwise make the IME fullscreen!).
        setTheme(android.R.style.Theme_DeviceDefault_InputMethod)
        super.onCreate()
        prefs = VollyPrefs(this)
        cfg = prefs.load()
        client = VollyClient("volly-android", clientListener)
        if (cfg.isConfigured) client?.connect(cfg)
    }

    override fun onDestroy() {
        mic?.stop()
        client?.close()
        super.onDestroy()
    }

    override fun onEvaluateFullscreenMode(): Boolean = false

    override fun onUpdateExtractingVisibility(ei: EditorInfo?) {
        isExtractViewShown = false
    }

    override fun onCreateInputView(): View {
        window?.window?.setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))

        val dp = resources.displayMetrics.density
        val isLandscape = resources.configuration.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE
        val totalHeightPx = ((if (isLandscape) 168f else 184f) * dp).toInt()

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.TRANSPARENT)
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }

        val hud = VollyHudView(this, totalHeightPx).apply {
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                totalHeightPx,
            )
            holdToTalk = cfg.holdToTalk
            setLanguage(cfg.lang)
            setTheme(cfg.palette, cfg.glowIntensity)
            onPillTap = { toggleRecording() }
            onPillPressDown = { if (!recording && !processing) startRecording() }
            onPillReleaseUp = { if (recording) stopRecording() }
            onActionTap = { act ->
                when (act) {
                    VollyHudView.Action.KEYBOARD -> switchBackToOtherKeyboard()
                    VollyHudView.Action.LANG -> {
                        hapticTick()
                        client?.sendLangToggle()
                    }
                    VollyHudView.Action.HISTORY -> toggleHistoryDrawer()
                    VollyHudView.Action.SETTINGS -> openSettingsApp()
                    VollyHudView.Action.SEND -> {
                        hapticTick()
                        performSubmitAction()
                    }
                    VollyHudView.Action.BACKSPACE -> Unit
                }
            }
            onBackspaceDown = {
                hapticTick()
                deleteOneChar()
                bsRepeating = true
                mainHandler.postDelayed(bsRepeater, 360L)
            }
            onBackspaceUp = {
                bsRepeating = false
                mainHandler.removeCallbacks(bsRepeater)
            }
        }
        hudView = hud
        root.addView(hud)

        // Seamless Smoked-Obsidian History Drawer (borderless, exact panel height)
        val overlay = FrameLayout(this).apply {
            visibility = View.GONE
            setBackgroundColor(Color.argb(244, 8, 11, 16))
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                totalHeightPx,
            )
        }
        val ovCol = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT,
            )
        }
        val maxColW = minOf(resources.displayMetrics.widthPixels, (480f * dp).toInt())
        val ovHeader = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((18f * dp).toInt(), (10f * dp).toInt(), (14f * dp).toInt(), (6f * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(maxColW, ViewGroup.LayoutParams.WRAP_CONTENT)
        }
        ovHeader.addView(TextView(this).apply {
            text = "Recent"
            setTextColor(Color.rgb(236, 242, 252))
            textSize = 14f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        ovHeader.addView(TextView(this).apply {
            text = "Close"
            setTextColor(Color.rgb(156, 172, 194))
            textSize = 13.5f
            setPadding((12f * dp).toInt(), (4f * dp).toInt(), (6f * dp).toInt(), (4f * dp).toInt())
            setOnClickListener { overlay.visibility = View.GONE }
        })
        ovCol.addView(ovHeader)

        val scroll = ScrollView(this).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LinearLayout.LayoutParams(maxColW, 0, 1f)
        }
        val list = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding((14f * dp).toInt(), 0, (14f * dp).toInt(), (10f * dp).toInt())
        }
        historyList = list
        scroll.addView(list)
        ovCol.addView(scroll)
        overlay.addView(ovCol)
        historyOverlay = overlay
        root.addView(overlay)

        return root
    }

    override fun onStartInputView(info: EditorInfo?, restarting: Boolean) {
        super.onStartInputView(info, restarting)
        val latest = prefs.load()
        val hostChanged = latest.host != cfg.host || latest.port != cfg.port ||
            latest.token != cfg.token || latest.certPin != cfg.certPin
        cfg = latest
        activeAppProfile = classifyAppProfile(info)
        hudView?.holdToTalk = cfg.holdToTalk
        hudView?.setLanguage(cfg.lang)
        hudView?.setTheme(cfg.palette, cfg.glowIntensity)

        if (hostChanged || (cfg.isConfigured && client?.authenticated != true)) {
            client?.connect(cfg)
        } else {
            client?.ping()
        }

        val hasSel = !TextUtils.isEmpty(currentInputConnection?.getSelectedText(0))
        hudView?.setEditReady(hasSel)
        hudView?.setConnectionState(client?.authenticated == true, client?.rttMs ?: 0.0, client?.lastError)
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        super.onFinishInputView(finishingInput)
        bsRepeating = false
        mainHandler.removeCallbacks(bsRepeater)
        if (recording) {
            recording = false
            mic?.stop()
            client?.cancelSession()
            hudView?.setMode(VollyHudView.Mode.IDLE)
        }
        historyOverlay?.visibility = View.GONE
    }

    private fun toggleRecording() {
        if (processing) return
        if (recording) stopRecording() else startRecording()
    }

    private fun startRecording() {
        if (!cfg.isConfigured) {
            openSettingsApp()
            return
        }
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            openSettingsApp()
            return
        }
        val cli = client
        if (cli == null || !cli.authenticated) {
            cli?.connect(cfg)
            hudView?.setConnectionState(false, 0.0, "Reconnecting…")
            return
        }

        val selected = currentInputConnection?.getSelectedText(0)?.toString()?.takeIf { it.isNotBlank() }
        val seq = cli.startSession(cfg, activeAppProfile, editSelection = selected)
        if (seq <= 0) {
            hudView?.setConnectionState(false, 0.0, "Not connected")
            return
        }

        val recorder = VollyMicRecorder { samples, count, level ->
            cli.feedPcm(samples, count)
            hudView?.updateLiveLevel(level)
        }
        if (!recorder.start()) {
            cli.cancelSession()
            hudView?.setConnectionState(true, cli.rttMs, "Mic busy")
            return
        }

        mic = recorder
        recording = true
        hapticTick()
        hudView?.setMode(VollyHudView.Mode.RECORDING, isEdit = (selected != null))
    }

    private fun stopRecording() {
        if (!recording) return
        recording = false
        mic?.stop()
        mic = null
        processing = true
        hapticTick()
        hudView?.setMode(VollyHudView.Mode.PROCESSING, false, "Polishing")
        if (client?.stopSession() != true) {
            processing = false
            hudView?.setMode(VollyHudView.Mode.IDLE)
        }
    }

    private fun handleFinalDelivery(msg: VwpProtocol.FinalMsg) {
        processing = false
        val ic = currentInputConnection
        when (msg.action) {
            VwpProtocol.PIPE_LANG_SWITCH -> {
                if (msg.nextLang.isNotBlank()) {
                    cfg = cfg.copy(lang = msg.nextLang)
                    prefs.setLang(msg.nextLang)
                    hudView?.setLanguage(msg.nextLang)
                }
            }
            VwpProtocol.PIPE_SEND_ONLY -> performSubmitAction()
            VwpProtocol.PIPE_DELIVER -> {
                val toPaste = msg.pasteText.ifEmpty { msg.finalText }
                if (toPaste.isNotEmpty()) {
                    ic?.commitText(toPaste, 1)
                    hapticTick()
                }
                if (msg.autoSubmit) performSubmitAction()
            }
        }
        hudView?.setMode(VollyHudView.Mode.IDLE)
    }

    private fun deleteOneChar() {
        val ic = currentInputConnection ?: return
        val sel = ic.getSelectedText(0)
        if (!TextUtils.isEmpty(sel)) {
            ic.commitText("", 1)
        } else {
            ic.deleteSurroundingText(1, 0)
        }
    }

    private fun performSubmitAction() {
        val ic = currentInputConnection ?: return
        val action = currentInputEditorInfo?.imeOptions?.and(EditorInfo.IME_MASK_ACTION) ?: EditorInfo.IME_ACTION_NONE
        val handled = when (action) {
            EditorInfo.IME_ACTION_SEND,
            EditorInfo.IME_ACTION_GO,
            EditorInfo.IME_ACTION_SEARCH,
            EditorInfo.IME_ACTION_DONE -> ic.performEditorAction(action)
            else -> false
        }
        if (!handled) {
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_DOWN, KeyEvent.KEYCODE_ENTER))
            ic.sendKeyEvent(KeyEvent(KeyEvent.ACTION_UP, KeyEvent.KEYCODE_ENTER))
        }
    }

    private fun switchBackToOtherKeyboard() {
        hapticTick()
        if (!switchToPreviousInputMethod()) {
            val imm = getSystemService(INPUT_METHOD_SERVICE) as? InputMethodManager
            imm?.showInputMethodPicker()
        }
    }

    private fun openSettingsApp() {
        val intent = Intent(this, MainActivity::class.java).apply {
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        startActivity(intent)
    }

    private fun toggleHistoryDrawer() {
        val ov = historyOverlay ?: return
        if (ov.visibility == View.VISIBLE) {
            ov.visibility = View.GONE
            return
        }
        ov.visibility = View.VISIBLE
        populateHistoryDrawer(emptyList(), loading = true)
        client?.requestHistory(0L, 20)
    }

    private fun populateHistoryDrawer(items: List<VwpProtocol.HistItem>, loading: Boolean = false) {
        val list = historyList ?: return
        val dp = resources.displayMetrics.density
        list.removeAllViews()
        if (loading) {
            list.addView(TextView(this).apply {
                text = "Loading…"
                setTextColor(Color.rgb(138, 152, 174))
                textSize = 13.5f
                setPadding((4f * dp).toInt(), (10f * dp).toInt(), 0, (10f * dp).toInt())
            })
            return
        }
        if (items.isEmpty()) {
            list.addView(TextView(this).apply {
                text = "No recent dictations"
                setTextColor(Color.rgb(138, 152, 174))
                textSize = 13.5f
                setPadding((4f * dp).toInt(), (10f * dp).toInt(), 0, (10f * dp).toInt())
            })
            return
        }
        for (item in items) {
            list.addView(TextView(this).apply {
                text = item.text
                maxLines = 2
                ellipsize = TextUtils.TruncateAt.END
                setTextColor(Color.rgb(232, 240, 250))
                textSize = 14f
                setPadding((6f * dp).toInt(), (10f * dp).toInt(), (6f * dp).toInt(), (10f * dp).toInt())
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                )
                setOnClickListener {
                    currentInputConnection?.commitText(item.text, 1)
                    hapticTick()
                    historyOverlay?.visibility = View.GONE
                }
            })
        }
    }

    private fun classifyAppProfile(info: EditorInfo?): String {
        val pkg = info?.packageName?.lowercase() ?: return "prose"
        return when {
            pkg.contains("whatsapp") || pkg.contains("telegram") || pkg.contains("discord") ||
                pkg.contains("slack") || pkg.contains("messaging") || pkg.contains("signal") -> "chat"
            pkg.contains("termux") || pkg.contains("ssh") || pkg.contains("terminal") -> "terminal"
            pkg.contains("github") || pkg.contains("code") || pkg.contains("acode") -> "code"
            else -> "prose"
        }
    }

    @Suppress("DEPRECATION")
    private fun hapticTick() {
        if (!cfg.haptics) return
        val vib = getSystemService(VIBRATOR_SERVICE) as? Vibrator ?: return
        vib.vibrate(VibrationEffect.createOneShot(14L, VibrationEffect.DEFAULT_AMPLITUDE))
    }
}
