package dev.rosie.android.ime

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.drawable.ColorDrawable
import android.inputmethodservice.InputMethodService
import android.os.Handler
import android.os.Looper
import android.os.VibrationEffect
import android.os.Vibrator
import android.text.TextUtils
import android.view.KeyEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.view.inputmethod.InputMethodManager
import android.widget.FrameLayout
import androidx.core.content.ContextCompat
import dev.rosie.android.net.RosieClient
import dev.rosie.android.net.RosieConfigData
import dev.rosie.android.net.RosiePrefs
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.MainActivity
import dev.rosie.android.ui.RosiePalettes

/**
 * Rosie Pure Voice Input Panel (InputMethodService) — ZERO QWERTY clutter, ZERO borders.
 *
 * Uses `Theme_DeviceDefault_InputMethod` + transparent window + exact fixed panel height so it
 * floats cleanly at the bottom of any Android app like Linux Rosie's Wayland ambient-glow HUD.
 */
class RosieImeService : InputMethodService() {

    private val mainHandler = Handler(Looper.getMainLooper())
    private lateinit var prefs: RosiePrefs
    private var cfg: RosieConfigData = RosieConfigData()

    private var client: RosieClient? = null
    private var mic: RosieMicRecorder? = null
    private var hudView: RosieHudView? = null
    private var historyView: RosieHistoryView? = null

    private var recording = false
    private var processing = false
    private var pendingAutoSubmit = false
    private var activeDesktopMic = false
    private var activeEditSession = false
    private var hasComposingStream = false
    private var activeAppProfile = "prose"
    private var bsRepeating = false
    private val autoListenTask = Runnable {
        if (cfg.autoListen && !recording && !processing && client?.authenticated == true) {
            startRecording()
        }
    }

    private val bsRepeater = object : Runnable {
        override fun run() {
            if (!bsRepeating) return
            deleteOneChar()
            mainHandler.postDelayed(this, 65L)
        }
    }

    private val clientListener = object : RosieClient.Listener {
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
                val label = when {
                    pendingAutoSubmit -> "Sending"
                    msg.stage == VwpProtocol.STAGE_TRANSCRIBING -> "Transcribing"
                    msg.stage == VwpProtocol.STAGE_POLISHING -> "Polishing"
                    else -> msg.detail.ifBlank { "Polishing" }
                }
                if (processing) hudView?.setMode(RosieHudView.Mode.PROCESSING, false, label)
            }
        }

        override fun onDelta(partialText: String) {
            mainHandler.post {
                hudView?.setStreamDelta(partialText)
                // Live composing-text streaming directly into the active Android field (Dictate mode only)
                if (processing && !activeDesktopMic && !activeEditSession && partialText.isNotEmpty()) {
                    currentInputConnection?.setComposingText(partialText, 1)
                    hasComposingStream = true
                }
            }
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
            mainHandler.post { historyView?.setItems(items) }
        }

        override fun onError(code: Int, message: String) {
            mainHandler.post {
                recording = false
                processing = false
                pendingAutoSubmit = false
                if (hasComposingStream) {
                    currentInputConnection?.setComposingText("", 1)
                    hasComposingStream = false
                }
                mic?.stop()
                hudView?.setMode(RosieHudView.Mode.IDLE)
                hudView?.setConnectionState(client?.authenticated == true, client?.rttMs ?: 0.0, message)
            }
        }
    }

    override fun onCreate() {
        setTheme(android.R.style.Theme_DeviceDefault_InputMethod)
        super.onCreate()
        prefs = RosiePrefs(this)
        cfg = prefs.load()
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        client = RosieClient("rosie-android", clientListener)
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
        val totalHeightPx = ((if (isLandscape) 168f else 182f) * dp).toInt()

        val root = FrameLayout(this).apply {
            setBackgroundColor(Color.TRANSPARENT)
            layoutParams = ViewGroup.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }

        val hud = RosieHudView(this, totalHeightPx).apply {
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                totalHeightPx,
            )
            holdToTalk = cfg.holdToTalk
            setLanguage(cfg.lang)
            setTheme(cfg.palette, cfg.glowIntensity, cfg.mascotPersonality)
            setIncognito(cfg.incognito)
            if (cfg.desktopMicDefault) setPillMode(RosieHudView.PillMode.DESKTOP_MIC)
            onPillTap = { toggleRecording() }
            onPillPressDown = { if (!recording && !processing) startRecording() }
            onPillReleaseUp = { if (recording) stopRecording(submitArmed = false) }
            onPillModeChanged = { hapticTick() }
            onIncognitoToggle = {
                hapticTick()
                val next = !cfg.incognito
                cfg = cfg.copy(incognito = next)
                prefs.setIncognito(next)
                setIncognito(next)
            }
            onOpenVoiceChat = {
                hapticTick()
                openCompanionTab(MainActivity.Tab.CHAT.key, startVoice = true)
            }
            onActionTap = { act ->
                when (act) {
                    RosieHudView.Action.KEYBOARD -> switchBackToOtherKeyboard()
                    RosieHudView.Action.LANG -> {
                        hapticTick()
                        client?.sendLangToggle()
                    }
                    RosieHudView.Action.HISTORY -> toggleHistoryDrawer()
                    RosieHudView.Action.SETTINGS -> openSettingsApp()
                    RosieHudView.Action.SEND -> handleSendButton()
                    RosieHudView.Action.BACKSPACE -> Unit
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

        // Floating blurred/faded Linux picker.c-style History Carousel!
        val hist = RosieHistoryView(this, totalHeightPx).apply {
            visibility = View.GONE
            layoutParams = FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT,
                totalHeightPx,
            )
            setTheme(cfg.palette, cfg.glowIntensity)
            onItemSelected = { text ->
                currentInputConnection?.commitText(text, 1)
                hapticTick()
                hudView?.animate()?.alpha(1f)?.setDuration(160L)?.start()
            }
            onDismiss = {
                hudView?.animate()?.alpha(1f)?.setDuration(160L)?.start()
            }
        }
        historyView = hist
        root.addView(hist)

        return root
    }

    override fun onStartInputView(info: EditorInfo?, restarting: Boolean) {
        super.onStartInputView(info, restarting)
        val latest = prefs.load()
        val hostChanged = latest.host != cfg.host || latest.port != cfg.port ||
            latest.token != cfg.token || latest.certPin != cfg.certPin
        cfg = latest
        RosiePalettes.setCustomColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)
        activeAppProfile = classifyAppProfile(info)
        hudView?.holdToTalk = cfg.holdToTalk
        hudView?.setLanguage(cfg.lang)
        hudView?.setTheme(cfg.palette, cfg.glowIntensity, cfg.mascotPersonality)
        hudView?.setIncognito(cfg.incognito)
        historyView?.setTheme(cfg.palette, cfg.glowIntensity)

        if (hostChanged || (cfg.isConfigured && client?.authenticated != true)) {
            client?.connect(cfg)
        } else {
            client?.ping()
        }

        val hasSel = !TextUtils.isEmpty(currentInputConnection?.getSelectedText(0))
        hudView?.setEditReady(hasSel)
        hudView?.setConnectionState(client?.authenticated == true, client?.rttMs ?: 0.0, client?.lastError)

        mainHandler.removeCallbacks(autoListenTask)
        if (cfg.autoListen && !cfg.holdToTalk && cfg.isConfigured) {
            mainHandler.postDelayed(autoListenTask, 140L)
        }
    }

    override fun onFinishInputView(finishingInput: Boolean) {
        super.onFinishInputView(finishingInput)
        mainHandler.removeCallbacks(autoListenTask)
        bsRepeating = false
        mainHandler.removeCallbacks(bsRepeater)
        pendingAutoSubmit = false
        if (hasComposingStream) {
            currentInputConnection?.finishComposingText()
            hasComposingStream = false
        }
        if (recording) {
            recording = false
            mic?.stop()
            client?.cancelSession()
            hudView?.setMode(RosieHudView.Mode.IDLE)
        }
        historyView?.visibility = View.GONE
        hudView?.alpha = 1f
    }

    private fun toggleRecording() {
        if (processing) return
        if (recording) stopRecording(submitArmed = false) else startRecording()
    }

    /**
     * Smart Send button:
     *  - While recording: finishes & transcribes the dictation, delivers it, THEN sends! (NEVER discards!)
     *  - While processing: arms auto-submit right after delivery finishes!
     *  - While idle: sends/submits the current input box immediately!
     */
    private fun handleSendButton() {
        hapticTick()
        when {
            recording -> stopRecording(submitArmed = true)
            processing -> {
                pendingAutoSubmit = true
                hudView?.setMode(RosieHudView.Mode.PROCESSING, false, "Sending")
            }
            else -> performSubmitAction()
        }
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

        pendingAutoSubmit = false
        hasComposingStream = false
        val pillMode = hudView?.getPillMode() ?: RosieHudView.PillMode.DICTATE
        val isDesktopMic = (pillMode == RosieHudView.PillMode.DESKTOP_MIC)
        val selected = if (!isDesktopMic) {
            currentInputConnection?.getSelectedText(0)?.toString()?.takeIf { it.isNotBlank() }
        } else {
            null
        }
        val cursorCtx = if (!isDesktopMic && selected == null) {
            currentInputConnection?.getTextBeforeCursor(160, 0)?.toString()
                ?.replace('\n', ' ')
                ?.takeLast(160)
                ?.takeIf { it.isNotBlank() }
        } else {
            null
        }

        val seq = cli.startSession(
            cfg,
            activeAppProfile,
            editSelection = selected,
            cursorContext = cursorCtx,
            desktopMic = isDesktopMic,
            incognito = cfg.incognito,
        )
        if (seq <= 0) {
            hudView?.setConnectionState(false, 0.0, "Not connected")
            return
        }

        val recorder = RosieMicRecorder { samples, count, level ->
            cli.feedPcm(samples, count)
            hudView?.updateAudioSamples(samples, count, level)
        }
        if (!recorder.start()) {
            cli.cancelSession()
            hudView?.setConnectionState(true, cli.rttMs, "Mic busy")
            return
        }

        mic = recorder
        recording = true
        activeDesktopMic = isDesktopMic
        activeEditSession = (selected != null)
        hapticTick()
        hudView?.setMode(RosieHudView.Mode.RECORDING, isEdit = (selected != null))
    }

    private fun stopRecording(submitArmed: Boolean) {
        if (!recording) return
        recording = false
        mic?.stop()
        mic = null
        processing = true
        pendingAutoSubmit = submitArmed
        hapticTick()
        hudView?.setMode(RosieHudView.Mode.PROCESSING, false, if (submitArmed) "Sending" else "Polishing")
        if (client?.stopSession(submitArmed = submitArmed) != true) {
            processing = false
            pendingAutoSubmit = false
            hudView?.setMode(RosieHudView.Mode.IDLE)
        }
    }

    private fun handleFinalDelivery(msg: VwpProtocol.FinalMsg) {
        processing = false
        val wantSubmit = msg.autoSubmit || pendingAutoSubmit
        pendingAutoSubmit = false
        val ic = currentInputConnection
        var showedDone = false
        if (msg.desktopDelivered) {
            if (hasComposingStream) {
                ic?.setComposingText("", 1)
                hasComposingStream = false
            }
            hapticTick()
            hudView?.setMode(RosieHudView.Mode.DONE, false, if (wantSubmit) "Sent on Desktop" else "Typed on Desktop")
            return
        }
        when (msg.action) {
            VwpProtocol.PIPE_LANG_SWITCH -> {
                if (hasComposingStream) {
                    ic?.setComposingText("", 1)
                    hasComposingStream = false
                }
                if (msg.nextLang.isNotBlank()) {
                    cfg = cfg.copy(lang = msg.nextLang)
                    prefs.setLang(msg.nextLang)
                    hudView?.setLanguage(msg.nextLang)
                }
            }
            VwpProtocol.PIPE_SEND_ONLY -> {
                if (hasComposingStream) {
                    ic?.setComposingText("", 1)
                    hasComposingStream = false
                }
                performSubmitAction()
                hudView?.setMode(RosieHudView.Mode.DONE, false, "Sent")
                showedDone = true
            }
            VwpProtocol.PIPE_DELIVER -> {
                val toPaste = msg.pasteText.ifEmpty { msg.finalText }
                if (toPaste.isNotEmpty()) {
                    ic?.commitText(toPaste, 1)
                    hasComposingStream = false
                    hapticTick()
                } else if (hasComposingStream) {
                    ic?.setComposingText("", 1)
                    hasComposingStream = false
                }
                if (wantSubmit) {
                    mainHandler.postDelayed({ performSubmitAction() }, 35L)
                    hudView?.setMode(RosieHudView.Mode.DONE, false, "Sent")
                    showedDone = true
                }
            }
            else -> {
                if (hasComposingStream) {
                    ic?.setComposingText("", 1)
                    hasComposingStream = false
                }
            }
        }
        if (!showedDone) {
            hudView?.setMode(RosieHudView.Mode.IDLE)
        }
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
        openCompanionTab(MainActivity.Tab.SETTINGS.key, startVoice = false)
    }

    private fun openCompanionTab(tabKey: String, startVoice: Boolean) {
        val intent = Intent(this, MainActivity::class.java).apply {
            addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            putExtra(MainActivity.EXTRA_OPEN_TAB, tabKey)
            putExtra(MainActivity.EXTRA_START_VOICE, startVoice)
        }
        startActivity(intent)
    }

    private fun toggleHistoryDrawer() {
        val hv = historyView ?: return
        hapticTick()
        if (hv.isOpen()) {
            hv.close()
            hudView?.animate()?.alpha(1f)?.setDuration(160L)?.start()
            return
        }
        hudView?.animate()?.alpha(0f)?.setDuration(130L)?.start()
        hv.setTheme(cfg.palette, cfg.glowIntensity)
        hv.openLoading()
        client?.requestHistory(0L, 25)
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
