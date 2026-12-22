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
import android.view.MotionEvent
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
 * Volly Pure Voice Input Panel (InputMethodService) — ZERO QWERTY clutter!
 *
 * Features:
 *  - Smoked-obsidian HUD with 3-color ambient glow, 26-bar spring waveform, & live expressive captions
 *  - Tap-to-toggle OR Hold-to-talk
 *  - Automatic Voice Edit when text is selected in any Android app
 *  - Instant "send it" via performEditorAction(IME_ACTION_SEND) / Enter
 *  - Compact 5-button utility bar: Globe (switch keyboard), Lang (EN/TR), History drawer, Backspace, Send
 */
class VollyImeService : InputMethodService() {

    private val mainHandler = Handler(Looper.getMainLooper())
    private lateinit var prefs: VollyPrefs
    private var cfg: VollyConfigData = VollyConfigData()

    private var client: VollyClient? = null
    private var mic: VollyMicRecorder? = null
    private var hudView: VollyHudView? = null
    private var langBtn: TextView? = null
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
                    langBtn?.text = hello.activeLang.uppercase()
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
                langBtn?.text = lang.uppercase()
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
        // Keep the IME window background transparent so Volly floats cleanly at the bottom
        // with a feathered top fade (NEVER hijacking the screen with an opaque wall!).
        window?.window?.apply {
            setBackgroundDrawable(ColorDrawable(Color.TRANSPARENT))
            navigationBarColor = Color.rgb(8, 11, 16)
        }

        val dp = resources.displayMetrics.density
        val isLandscape = resources.configuration.orientation == android.content.res.Configuration.ORIENTATION_LANDSCAPE
        val hudHeightPx = ((if (isLandscape) 128f else 142f) * dp).toInt()
        val barHeightPx = (44f * dp).toInt()
        val totalPanelHeightPx = hudHeightPx + barHeightPx

        // CRITICAL: WRAP_CONTENT root + fixed-height children guarantees Android's InputMethodService
        // NEVER expands mInputFrame to full-screen!
        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.TRANSPARENT)
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }

        val col = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setBackgroundColor(Color.TRANSPARENT)
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.WRAP_CONTENT,
            )
        }

        // Top + Center: Reactive Smoked-Obsidian Volly Voice HUD (explicit fixed height!)
        val hud = VollyHudView(this, hudHeightPx).apply {
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                hudHeightPx,
            )
            holdToTalk = cfg.holdToTalk
            setLanguage(cfg.lang)
            onPillTap = { toggleRecording() }
            onPillPressDown = { if (!recording && !processing) startRecording() }
            onPillReleaseUp = { if (recording) stopRecording() }
        }
        hudView = hud
        col.addView(hud)

        // Bottom Utility Row — dark obsidian base with centered compact icons (balanced on phones & tablets!)
        val barContainer = FrameLayout(this).apply {
            setBackgroundColor(Color.argb(238, 8, 11, 16))
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                barHeightPx,
            )
        }
        val screenW = resources.displayMetrics.widthPixels
        val barInnerW = minOf(screenW, (360f * dp).toInt())
        val bar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((10f * dp).toInt(), (2f * dp).toInt(), (10f * dp).toInt(), (6f * dp).toInt())
            layoutParams = FrameLayout.LayoutParams(
                barInnerW,
                barHeightPx,
                Gravity.CENTER_HORIZONTAL,
            )
        }

        val globeBtn = makeToolBtn("⌨", dp) { switchBackToOtherKeyboard() }
        val lang = makeToolBtn(cfg.lang.uppercase(), dp) {
            hapticTick()
            client?.sendLangToggle()
        }
        langBtn = lang
        val histBtn = makeToolBtn("↺", dp) { toggleHistoryDrawer() }
        val cfgBtn = makeToolBtn("⚙", dp) { openSettingsApp() }
        val bsBtn = makeToolBtn("⌫", dp) {}
        bsBtn.setOnTouchListener { _, ev ->
            when (ev.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    hapticTick()
                    deleteOneChar()
                    bsRepeating = true
                    mainHandler.postDelayed(bsRepeater, 380L)
                    true
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    bsRepeating = false
                    mainHandler.removeCallbacks(bsRepeater)
                    true
                }
                else -> false
            }
        }
        val sendBtn = makeToolBtn("↵", dp) {
            hapticTick()
            performSubmitAction()
        }

        listOf(globeBtn, lang, histBtn, cfgBtn, bsBtn, sendBtn).forEach { b ->
            bar.addView(b)
        }
        barContainer.addView(bar)
        col.addView(barContainer)
        root.addView(col)

        // Inline History Drawer Overlay (exact panel height — never stretches!)
        val overlay = FrameLayout(this).apply {
            visibility = View.GONE
            setBackgroundColor(Color.argb(246, 9, 12, 18))
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                totalPanelHeightPx,
            )
        }
        val ovCol = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                FrameLayout.LayoutParams.MATCH_PARENT,
            )
        }
        val ovHeader = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding((16f * dp).toInt(), (10f * dp).toInt(), (12f * dp).toInt(), (8f * dp).toInt())
        }
        ovHeader.addView(TextView(this).apply {
            text = "Recent Dictations"
            setTextColor(Color.rgb(232, 240, 250))
            textSize = 14f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        ovHeader.addView(TextView(this).apply {
            text = "✕"
            setTextColor(Color.rgb(160, 175, 195))
            textSize = 16f
            setPadding((12f * dp).toInt(), (4f * dp).toInt(), (12f * dp).toInt(), (4f * dp).toInt())
            setOnClickListener { overlay.visibility = View.GONE }
        })
        ovCol.addView(ovHeader)

        val scroll = ScrollView(this).apply {
            layoutParams = LinearLayout.LayoutParams(
                LinearLayout.LayoutParams.MATCH_PARENT,
                0,
                1f,
            )
        }
        val list = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding((12f * dp).toInt(), 0, (12f * dp).toInt(), (12f * dp).toInt())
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
        langBtn?.text = cfg.lang.uppercase()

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
            hudView?.setConnectionState(false, 0.0, "Reconnecting...")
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
            hudView?.updateLiveLevel(level) // lock-free volatile write; HUD samples on VSync!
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
                    langBtn?.text = msg.nextLang.uppercase()
                }
            }
            VwpProtocol.PIPE_SEND_ONLY -> {
                performSubmitAction()
            }
            VwpProtocol.PIPE_DELIVER -> {
                val toPaste = msg.pasteText.ifEmpty { msg.finalText }
                if (toPaste.isNotEmpty()) {
                    ic?.commitText(toPaste, 1)
                    hapticTick()
                }
                if (msg.autoSubmit) {
                    performSubmitAction()
                }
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
                text = "Loading history from server..."
                setTextColor(Color.rgb(140, 155, 175))
                textSize = 13f
                setPadding(0, (12f * dp).toInt(), 0, (12f * dp).toInt())
            })
            return
        }
        if (items.isEmpty()) {
            list.addView(TextView(this).apply {
                text = "No recent dictations yet."
                setTextColor(Color.rgb(140, 155, 175))
                textSize = 13f
                setPadding(0, (12f * dp).toInt(), 0, (12f * dp).toInt())
            })
            return
        }
        for (item in items) {
            val row = TextView(this).apply {
                text = item.text
                maxLines = 2
                ellipsize = TextUtils.TruncateAt.END
                setTextColor(Color.rgb(232, 240, 250))
                textSize = 14f
                setPadding((10f * dp).toInt(), (11f * dp).toInt(), (10f * dp).toInt(), (11f * dp).toInt())
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.MATCH_PARENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                )
                setOnClickListener {
                    currentInputConnection?.commitText(item.text, 1)
                    hapticTick()
                    historyOverlay?.visibility = View.GONE
                }
            }
            list.addView(row)
            list.addView(View(this).apply {
                setBackgroundColor(Color.argb(18, 255, 255, 255))
                layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 1)
            })
        }
    }

    private fun makeToolBtn(label: String, dp: Float, onClick: () -> Unit): TextView {
        return TextView(this).apply {
            text = label
            gravity = Gravity.CENTER
            textSize = if (label.length <= 2) 16f else 12.5f
            typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
            setTextColor(Color.argb(200, 214, 226, 242))
            background = null
            layoutParams = LinearLayout.LayoutParams(0, (38f * dp).toInt(), 1f).apply {
                marginStart = (2f * dp).toInt()
                marginEnd = (2f * dp).toInt()
            }
            setOnClickListener { onClick() }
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
