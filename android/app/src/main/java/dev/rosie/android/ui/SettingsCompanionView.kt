package dev.rosie.android.ui

import android.Manifest
import android.content.ClipboardManager
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Shader
import android.provider.Settings
import android.text.InputType
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import androidx.core.content.ContextCompat
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol
import kotlin.math.abs
import kotlin.math.max

/**
 * Clean, lean Settings controlling BOTH the Android Companion/IME client AND the remote Rosie desktop server.
 * Features an interactive Wild-Rose Theme & Personality previewer with Custom HSL spectrum editor.
 */
class SettingsCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val onScanQr: () -> Unit,
    private val onPasteLink: (String?) -> Unit,
    private val onRequestMic: () -> Unit,
    private val onRunDiagnostics: () -> Unit,
) : ScrollView(context) {

    val previewMascot: RosieMascotView
    private val previewMoodLabel: TextView
    private val themeChips = ArrayList<TextView>(RosiePalettes.NAMES.size)
    private val customEditor: CustomThemeEditorView

    private val serverStatusVal: TextView
    private val hostInput: EditText
    private val portInput: EditText
    private val connectBtn: TextView

    private val personalityVal: TextView
    private val glowVal: TextView
    private val langSyncVal: TextView
    private val incognitoVal: TextView
    private val desktopMicVal: TextView
    private val gameModeVal: TextView

    private val kbEnableVal: TextView
    private val kbSwitchVal: TextView
    private val micVal: TextView
    private val cleanupVal: TextView
    private val codecVal: TextView
    private val previewVal: TextView
    private val cmdsVal: TextView
    private val inputModeVal: TextView
    private val autoListenVal: TextView
    private val ttsVal: TextView
    private val ttsVoiceVal: TextView
    private val hapticsVal: TextView

    private val cleanupLabels = arrayOf("Faithful", "Minimal", "Off", "Polished")
    private val cleanupOrder = intArrayOf(
        VwpProtocol.CLEANUP_POLISHED,
        VwpProtocol.CLEANUP_FAITHFUL,
        VwpProtocol.CLEANUP_MINIMAL,
        VwpProtocol.CLEANUP_OFF,
    )
    private val codecOrder = arrayOf("auto", "pcm16", "opus")
    private val glowSteps = floatArrayOf(1.15f, 1.45f, 0.75f, 0.0f)
    private val glowNames = arrayOf("Vivid", "Bright", "Soft", "Off")
    private val ttsVoices = arrayOf("F1", "F2", "F3", "M1", "M2")
    private val previewStates = arrayOf(
        MascotState.IDLE,
        MascotState.LISTENING,
        MascotState.POLISHING,
        MascotState.EDITING,
        MascotState.SENT,
    )
    private var previewStateIdx = 0

    init {
        isFillViewport = true
        isVerticalScrollBarEnabled = false
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 6f),
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 28f),
            )
        }

        // 1. Live Wild-Rose Theme & Personality Preview Card
        val heroCard = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 22f)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = RosieUiKit.dp(context, 12f) }
        }

        previewMascot = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.34f
            layoutParams = LinearLayout.LayoutParams(RosieUiKit.dp(context, 88f), RosieUiKit.dp(context, 88f))
            onMascotTap = {
                previewStateIdx = (previewStateIdx + 1) % previewStates.size
                val st = previewStates[previewStateIdx]
                setState(st)
                if (st == MascotState.LISTENING) feedLevel(0.62f, 0.78f, 0.45f) else clearAudio()
                previewMoodLabel.text = "${RosiePalettes.labelFor(hub.cfg.palette)} · ${st.name.lowercase().replaceFirstChar { it.uppercase() }}"
            }
        }
        previewMoodLabel = TextView(context).apply {
            textSize = 12f
            setTextColor(RosieUiKit.TEXT_MUTED)
            setPadding(0, RosieUiKit.dp(context, 2f), 0, RosieUiKit.dp(context, 10f))
        }
        heroCard.addView(previewMascot)
        heroCard.addView(previewMoodLabel)

        // Horizontal Theme Picker (Rose · Gemini · Aurora · Sunset · Crimson · Custom)
        val themeScroll = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            )
        }
        val themeRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        for (i in RosiePalettes.NAMES.indices) {
            val name = RosiePalettes.NAMES[i]
            val chip = TextView(context).apply {
                text = RosiePalettes.LABELS[i]
                textSize = 12.5f
                typeface = RosieUiKit.FONT_MEDIUM
                setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 7f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 7f))
                layoutParams = LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ).apply { marginEnd = RosieUiKit.dp(context, 6f) }
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener {
                    hub.updateConfig({ it.copy(palette = name) })
                    refresh()
                }
            }
            themeChips.add(chip)
            themeRow.addView(chip)
        }
        themeScroll.addView(themeRow)
        heroCard.addView(themeScroll)

        // Custom 3-Color Spectrum Editor (visible only when Custom theme is active)
        customEditor = CustomThemeEditorView(context).apply {
            visibility = View.GONE
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                RosieUiKit.dp(context, 86f),
            ).apply { topMargin = RosieUiKit.dp(context, 10f) }
            onColorsChanged = { c0, c1, c2, commit ->
                RosiePalettes.setCustomColors(c0, c1, c2)
                previewMascot.setTheme("custom")
                if (commit) {
                    hub.updateConfig({ it.copy(customColor0 = c0, customColor1 = c1, customColor2 = c2) })
                }
            }
        }
        heroCard.addView(customEditor)
        root.addView(heroCard)

        // 2. Server & Security Section
        root.addView(RosieUiKit.sectionLabel(context, "Desktop Server"))
        val serverCard = makeGroupCard()

        val pairRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f))
        }
        pairRow.addView(RosieUiKit.actionPill(context, "Scan QR") { onScanQr() }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        })
        pairRow.addView(RosieUiKit.actionPill(context, "Paste Link") {
            val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
            onPasteLink(cm?.primaryClip?.getItemAt(0)?.coerceToText(context)?.toString())
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        })
        pairRow.addView(RosieUiKit.actionPill(context, "Probe") { onRunDiagnostics() }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        serverCard.addView(pairRow)

        val destRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 16f)
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply {
                marginStart = RosieUiKit.dp(context, 12f)
                marginEnd = RosieUiKit.dp(context, 12f)
                bottomMargin = RosieUiKit.dp(context, 6f)
            }
        }
        hostInput = EditText(context).apply {
            hint = "Host / Tailscale"
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            textSize = 13.5f
            isSingleLine = true
            background = null
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        portInput = EditText(context).apply {
            hint = "7878"
            inputType = InputType.TYPE_CLASS_NUMBER
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_SECONDARY)
            textSize = 13.5f
            gravity = Gravity.CENTER
            isSingleLine = true
            background = null
            layoutParams = LinearLayout.LayoutParams(RosieUiKit.dp(context, 52f), ViewGroup.LayoutParams.WRAP_CONTENT)
        }
        connectBtn = RosieUiKit.actionPill(context, "Connect") {
            val h = hostInput.text.toString().trim()
            val p = portInput.text.toString().toIntOrNull()?.coerceIn(1, 65535) ?: 7878
            hub.updateConfig({ it.copy(host = h, port = p) }, reconnect = true)
            onRunDiagnostics()
        }
        destRow.addView(hostInput)
        destRow.addView(portInput)
        destRow.addView(connectBtn)
        serverCard.addView(destRow)

        serverStatusVal = addSettingRow(serverCard, "Status", "Offline") {
            if (hub.cfg.isConfigured) hub.client.connect(hub.cfg)
        }
        langSyncVal = addSettingRow(serverCard, "Server Language", "EN") {
            val next = if (hub.cfg.lang.equals("en", ignoreCase = true)) "tr" else "en"
            hub.syncLanguageToServer(next)
            refresh()
        }
        incognitoVal = addSettingRow(serverCard, "Incognito", "Off") {
            hub.updateConfig({ it.copy(incognito = !it.incognito) })
            refresh()
        }
        desktopMicVal = addSettingRow(serverCard, "Desktop Mic Default", "Off") {
            hub.updateConfig({ it.copy(desktopMicDefault = !it.desktopMicDefault) })
            refresh()
        }
        gameModeVal = addSettingRow(serverCard, "Game Mode", "Ready") {
            hub.client.ping()
        }
        addSettingRow(serverCard, "Panic Lock", "Engage", RosieUiKit.COLOR_CORAL) {
            hub.triggerPanicLock()
            refresh()
        }
        root.addView(serverCard)

        // 3. Appearance & Audio Section
        root.addView(RosieUiKit.sectionLabel(context, "Mascot & Voice"))
        val voiceCard = makeGroupCard()
        personalityVal = addSettingRow(voiceCard, "Personality", "Playful") {
            val next = if (hub.cfg.mascotPersonality.equals("playful", ignoreCase = true)) "calm" else "playful"
            hub.updateConfig({ it.copy(mascotPersonality = next) })
            refresh()
        }
        glowVal = addSettingRow(voiceCard, "Ambient Glow", "Vivid") {
            val idx = glowSteps.indexOfFirst { abs(it - hub.cfg.glowIntensity) < 0.05f }
            val next = glowSteps[(if (idx < 0) 0 else idx + 1) % glowSteps.size]
            hub.updateConfig({ it.copy(glowIntensity = next) })
            refresh()
        }
        ttsVal = addSettingRow(voiceCard, "Spoken Replies", "On") {
            hub.updateConfig({ it.copy(ttsEnabled = !it.ttsEnabled) })
            refresh()
        }
        ttsVoiceVal = addSettingRow(voiceCard, "Voice Style", "F1") {
            val cur = ttsVoices.indexOf(hub.cfg.ttsVoice).coerceAtLeast(0)
            hub.updateConfig({ it.copy(ttsVoice = ttsVoices[(cur + 1) % ttsVoices.size]) })
            refresh()
        }
        root.addView(voiceCard)

        // 4. Phone & Keyboard IME Section
        root.addView(RosieUiKit.sectionLabel(context, "Keyboard IME"))
        val imeCard = makeGroupCard()
        kbEnableVal = addSettingRow(imeCard, "Rosie Keyboard", "Enable") {
            context.startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
        }
        kbSwitchVal = addSettingRow(imeCard, "Active Input", "Switch") {
            (context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager)?.showInputMethodPicker()
        }
        micVal = addSettingRow(imeCard, "Microphone", "Allow") { onRequestMic() }
        cleanupVal = addSettingRow(imeCard, "Cleanup", "Polished") {
            val cur = cleanupOrder.indexOf(hub.cfg.cleanupMode).let { if (it < 0) 0 else it }
            hub.updateConfig({ it.copy(cleanupMode = cleanupOrder[(cur + 1) % cleanupOrder.size]) })
            refresh()
        }
        codecVal = addSettingRow(imeCard, "Audio Codec", "Auto") {
            val cur = codecOrder.indexOf(hub.cfg.codecPref.lowercase()).let { if (it < 0) 0 else it }
            hub.updateConfig({ it.copy(codecPref = codecOrder[(cur + 1) % codecOrder.size]) })
            refresh()
        }
        previewVal = addSettingRow(imeCard, "Live Captions", "On") {
            hub.updateConfig({ it.copy(previewEnabled = !it.previewEnabled) })
            refresh()
        }
        cmdsVal = addSettingRow(imeCard, "Voice Commands", "On") {
            val next = !hub.cfg.commandsEnabled
            hub.updateConfig({ it.copy(commandsEnabled = next, trailingSend = next) })
            refresh()
        }
        inputModeVal = addSettingRow(imeCard, "Mic Trigger", "Tap") {
            hub.updateConfig({ it.copy(holdToTalk = !it.holdToTalk) })
            refresh()
        }
        autoListenVal = addSettingRow(imeCard, "Auto-Listen", "Off") {
            hub.updateConfig({ it.copy(autoListen = !it.autoListen) })
            refresh()
        }
        hapticsVal = addSettingRow(imeCard, "Haptics", "On") {
            hub.updateConfig({ it.copy(haptics = !it.haptics) })
            refresh()
        }
        root.addView(imeCard)

        addView(root)
        refresh()
    }

    private fun makeGroupCard(): LinearLayout = LinearLayout(context).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(0, RosieUiKit.dp(context, 4f), 0, RosieUiKit.dp(context, 4f))
        background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 20f)
    }

    private fun addSettingRow(
        parent: LinearLayout,
        title: String,
        initial: String,
        fixedValColor: Int? = null,
        onClick: () -> Unit,
    ): TextView {
        val row = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f))
            setOnClickListener { onClick() }
        }
        row.addView(TextView(context).apply {
            text = title
            textSize = 14.5f
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        val v = TextView(context).apply {
            text = initial
            textSize = 13.5f
            typeface = RosieUiKit.FONT_MEDIUM
            if (fixedValColor != null) setTextColor(fixedValColor)
        }
        row.addView(v)
        parent.addView(row)
        return v
    }

    fun refresh() {
        val cfg = hub.cfg
        val accent = RosiePalettes.accentColor(cfg.palette)

        if (hostInput.text.toString() != cfg.host) hostInput.setText(cfg.host)
        if (portInput.text.toString() != cfg.port.toString()) portInput.setText(cfg.port.toString())

        previewMascot.setTheme(cfg.palette)
        previewMascot.setPersonalityName(cfg.mascotPersonality)
        previewMoodLabel.text = "${RosiePalettes.labelFor(cfg.palette)} · Tap rose to preview"

        val isCustom = cfg.palette.equals("custom", ignoreCase = true)
        customEditor.visibility = if (isCustom) View.VISIBLE else View.GONE
        if (isCustom) customEditor.setColors(cfg.customColor0, cfg.customColor1, cfg.customColor2)

        for (i in RosiePalettes.NAMES.indices) {
            val sel = cfg.palette.equals(RosiePalettes.NAMES[i], ignoreCase = true)
            themeChips[i].setTextColor(if (sel) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
            themeChips[i].background = if (sel) RosieUiKit.pillBg(context, accent, 16f) else RosieUiKit.glassBg(context, RosieUiKit.SURFACE_SUBTLE, 16f)
        }

        connectBtn.setTextColor(accent)
        serverStatusVal.text = when {
            hub.connected -> {
                val rtt = if (hub.rttMs > 0.0) " · ${hub.rttMs.toInt()}ms" else ""
                val tls = if (hub.client.tlsVersion.isNotBlank()) " · ${hub.client.tlsVersion}" else ""
                "Connected$rtt$tls"
            }
            !cfg.isConfigured -> "Not paired"
            else -> hub.lastError?.take(28) ?: "Offline"
        }
        serverStatusVal.setTextColor(if (hub.connected) RosieUiKit.COLOR_SAGE else RosieUiKit.TEXT_MUTED)

        langSyncVal.text = cfg.lang.uppercase()
        langSyncVal.setTextColor(accent)

        incognitoVal.text = if (cfg.incognito) "On" else "Off"
        incognitoVal.setTextColor(if (cfg.incognito) RosieUiKit.COLOR_INCOGNITO else RosieUiKit.TEXT_MUTED)

        desktopMicVal.text = if (cfg.desktopMicDefault) "On" else "Off"
        desktopMicVal.setTextColor(if (cfg.desktopMicDefault) accent else RosieUiKit.TEXT_MUTED)

        gameModeVal.text = if (hub.gameModePaused) "Paused (Gaming)" else "Active"
        gameModeVal.setTextColor(if (hub.gameModePaused) RosieUiKit.COLOR_AMBER else RosieUiKit.COLOR_SAGE)

        personalityVal.text = if (cfg.mascotPersonality.equals("calm", ignoreCase = true)) "Calm" else "Playful"
        personalityVal.setTextColor(accent)

        val gIdx = glowSteps.indexOfFirst { abs(it - cfg.glowIntensity) < 0.05f }
        glowVal.text = glowNames.getOrElse(if (gIdx < 0) 0 else gIdx) { "Vivid" }
        glowVal.setTextColor(if (cfg.glowIntensity > 0.01f) accent else RosieUiKit.TEXT_MUTED)

        ttsVal.text = if (cfg.ttsEnabled) "On" else "Off"
        ttsVal.setTextColor(if (cfg.ttsEnabled) accent else RosieUiKit.TEXT_MUTED)

        ttsVoiceVal.text = "${cfg.ttsVoice} · ${String.format("%.2fx", cfg.ttsSpeed)}"
        ttsVoiceVal.setTextColor(accent)

        val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
        val kbEnabled = imm?.enabledInputMethodList?.any { it.packageName == context.packageName } == true
        kbEnableVal.text = if (kbEnabled) "Enabled" else "Enable"
        kbEnableVal.setTextColor(if (kbEnabled) RosieUiKit.COLOR_SAGE else accent)

        val defIme = Settings.Secure.getString(context.contentResolver, Settings.Secure.DEFAULT_INPUT_METHOD) ?: ""
        val kbActive = defIme.startsWith("${context.packageName}/")
        kbSwitchVal.text = if (kbActive) "Active" else "Switch"
        kbSwitchVal.setTextColor(if (kbActive) RosieUiKit.COLOR_SAGE else accent)

        val micOk = ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        micVal.text = if (micOk) "Ready" else "Allow"
        micVal.setTextColor(if (micOk) RosieUiKit.COLOR_SAGE else accent)

        cleanupVal.text = cleanupLabels.getOrElse(cfg.cleanupMode) { "Polished" }
        cleanupVal.setTextColor(accent)

        codecVal.text = when (cfg.codecPref.lowercase()) {
            "pcm16" -> "Lossless"
            "opus" -> "Compact"
            else -> "Auto"
        }
        codecVal.setTextColor(accent)

        previewVal.text = if (cfg.previewEnabled) "On" else "Off"
        previewVal.setTextColor(if (cfg.previewEnabled) accent else RosieUiKit.TEXT_MUTED)

        cmdsVal.text = if (cfg.commandsEnabled) "On" else "Off"
        cmdsVal.setTextColor(if (cfg.commandsEnabled) accent else RosieUiKit.TEXT_MUTED)

        inputModeVal.text = if (cfg.holdToTalk) "Hold" else "Tap"
        inputModeVal.setTextColor(accent)

        autoListenVal.text = if (cfg.autoListen) "On" else "Off"
        autoListenVal.setTextColor(if (cfg.autoListen) accent else RosieUiKit.TEXT_MUTED)

        hapticsVal.text = if (cfg.haptics) "On" else "Off"
        hapticsVal.setTextColor(if (cfg.haptics) accent else RosieUiKit.TEXT_MUTED)
    }

    /** Real-time 3-color Custom HSL spectrum editor synced live with Wild-Rose & Cairo wash. */
    private class CustomThemeEditorView(context: Context) : View(context) {
        var onColorsChanged: ((Int, Int, Int, Boolean) -> Unit)? = null

        private val dp = resources.displayMetrics.density
        private val colors = intArrayOf(
            Color.rgb(227, 87, 110),
            Color.rgb(194, 56, 112),
            Color.rgb(245, 128, 148),
        )
        private var selectedIdx = 0
        private var draggingBar = false
        private val hsvTmp = FloatArray(3)
        private val barRect = RectF()
        private val swatchPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val ringPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE
            strokeWidth = 2.0f * dp
            color = Color.argb(235, 248, 251, 255)
        }
        private val barPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private val thumbPaint = Paint(Paint.ANTI_ALIAS_FLAG)
        private var cachedBarW = 0

        fun setColors(c0: Int, c1: Int, c2: Int) {
            colors[0] = c0 or 0xFF000000.toInt()
            colors[1] = c1 or 0xFF000000.toInt()
            colors[2] = c2 or 0xFF000000.toInt()
            invalidate()
        }

        private fun swatchCenterX(i: Int, w: Float): Float = w * 0.5f + (i - 1) * 54f * dp

        private fun applyHueAtX(x: Float, commit: Boolean) {
            val u = ((x - barRect.left) / max(1f, barRect.width())).coerceIn(0f, 1f)
            hsvTmp[0] = u * 359.5f
            hsvTmp[1] = 0.78f
            hsvTmp[2] = 0.96f
            colors[selectedIdx] = Color.HSVToColor(hsvTmp)
            invalidate()
            onColorsChanged?.invoke(colors[0], colors[1], colors[2], commit)
        }

        override fun onTouchEvent(event: MotionEvent): Boolean {
            val x = event.x
            val y = event.y
            when (event.actionMasked) {
                MotionEvent.ACTION_DOWN -> {
                    parent?.requestDisallowInterceptTouchEvent(true)
                    if (y >= barRect.top - 14f * dp) {
                        draggingBar = true
                        applyHueAtX(x, commit = false)
                        return true
                    }
                    val cy = 22f * dp
                    for (i in 0..2) {
                        val dx = x - swatchCenterX(i, width.toFloat())
                        val dy = y - cy
                        if (dx * dx + dy * dy <= (24f * dp) * (24f * dp)) {
                            selectedIdx = i
                            invalidate()
                            return true
                        }
                    }
                }
                MotionEvent.ACTION_MOVE -> if (draggingBar) {
                    applyHueAtX(x, commit = false)
                    return true
                }
                MotionEvent.ACTION_UP, MotionEvent.ACTION_CANCEL -> {
                    parent?.requestDisallowInterceptTouchEvent(false)
                    if (draggingBar) {
                        draggingBar = false
                        applyHueAtX(x, commit = true)
                        return true
                    }
                }
            }
            return super.onTouchEvent(event)
        }

        override fun onDraw(canvas: Canvas) {
            val w = width.toFloat()
            val h = height.toFloat()
            if (w <= 0f || h <= 0f) return

            val cy = 22f * dp
            for (i in 0..2) {
                val cx = swatchCenterX(i, w)
                swatchPaint.color = colors[i]
                canvas.drawCircle(cx, cy, 13.5f * dp, swatchPaint)
                if (i == selectedIdx) canvas.drawCircle(cx, cy, 16.5f * dp, ringPaint)
            }

            val barH = 14f * dp
            val barY = h - 22f * dp
            barRect.set(14f * dp, barY - barH * 0.5f, w - 14f * dp, barY + barH * 0.5f)
            if (cachedBarW != width) {
                cachedBarW = width
                val spectrum = intArrayOf(
                    0xFFFF3B30.toInt(), 0xFFFFCC00.toInt(), 0xFF34C759.toInt(),
                    0xFF00C7BE.toInt(), 0xFF007AFF.toInt(), 0xFFAF52DE.toInt(), 0xFFFF3B30.toInt(),
                )
                barPaint.shader = LinearGradient(barRect.left, 0f, barRect.right, 0f, spectrum, null, Shader.TileMode.CLAMP)
            }
            canvas.drawRoundRect(barRect, barH * 0.5f, barH * 0.5f, barPaint)

            Color.colorToHSV(colors[selectedIdx], hsvTmp)
            val thumbX = barRect.left + (hsvTmp[0] / 360f) * barRect.width()
            thumbPaint.color = colors[selectedIdx]
            canvas.drawCircle(thumbX, barY, 10.5f * dp, thumbPaint)
            canvas.drawCircle(thumbX, barY, 10.5f * dp, ringPaint)
        }
    }
}
