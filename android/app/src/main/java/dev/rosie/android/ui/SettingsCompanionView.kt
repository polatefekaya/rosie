package dev.rosie.android.ui

import android.Manifest
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.provider.Settings
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.InputMethodManager
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.SeekBar
import android.widget.TextView
import androidx.core.content.ContextCompat
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieRow
import dev.rosie.android.design.RosieToggle
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Borderless Settings Command Center — calm twin of Linux Rosie Settings (`src/settings.c`).
 *
 * Houses ALL server connection status, host, port, and live RTT `ms` cleanly out of the main
 * canvas, plus Appearance, Voice & TTS (with 1-tap Test Phone Voice + Hands-Free Auto-Send VAD),
 * synced Desktop Server settings, and Keyboard IME controls.
 */
class SettingsCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val onScanQr: () -> Unit,
    private val onPasteLink: (String) -> Unit,
    private val onRequestMic: () -> Unit,
    private val onRunDiagnostics: () -> Unit,
) : LinearLayout(context) {

    val previewMascot: RosieMascotView

    // Connection rows
    private val serverRow: RosieRow

    // Appearance controls
    private val previewMoodLabel: TextView
    private val swatchViews = ArrayList<View>(RosiePalettes.NAMES.size)
    private val swatchLabels = ArrayList<TextView>(RosiePalettes.NAMES.size)
    private val customSlidersWrap: LinearLayout
    private val hueSlider: SeekBar
    private val satSlider: SeekBar
    private val glowSlider: SeekBar
    private val personalityRow: RosieRow

    // Voice & speech
    private val ttsToggle: RosieToggle
    private val autoSendToggle: RosieToggle
    private val ttsSpeedRow: RosieRow
    private val ttsVoiceRow: RosieRow
    private val langRow: RosieRow

    // Privacy & desktop server
    private val incognitoToggle: RosieToggle
    private val wakeToggle: RosieToggle

    // Pluggable Models, Providers & Role Bindings (synced live from desktop)
    private val modelsContainer: LinearLayout
    private var expandedModelId: String? = null
    private var addProvOpen = false
    private var addModelOpen = false

    // Keyboard IME
    private val micPermRow: RosieRow
    private val holdTalkToggle: RosieToggle
    private val autoListenToggle: RosieToggle
    private val hapticsToggle: RosieToggle
    private val cleanupRow: RosieRow

    private var previewStateIdx = 0
    private val previewStates = arrayOf(
        MascotState.IDLE,
        MascotState.LISTENING,
        MascotState.POLISHING,
        MascotState.SENT,
    )

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)

        val scroll = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        }
        val list = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, RosieTokens.dp(context, 4f), 0, RosieTokens.dp(context, 40f))
        }

        // ==================== 1. DESKTOP CONNECTION (Status & RTT ms live HERE!) ====================
        list.addView(RosieComponents.sectionHeader(context, "Desktop server", topPaddingDp = 12f))
        serverRow = RosieRow(context, "Connection", "Not paired", showChevron = true).apply {
            setOnClickListener {
                if (hub.cfg.isConfigured) onRunDiagnostics() else openManualConnectionSheet()
            }
        }
        list.addView(serverRow)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Scan pairing QR code", "Instant TLS 1.3 pairing", showChevron = true).apply {
            setOnClickListener { onScanQr() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Paste pairing link", "Enter a rosie:// URI", showChevron = true).apply {
            setOnClickListener { openPasteUriSheet() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Edit server address", "Host, port, token, TLS pin", showChevron = true).apply {
            setOnClickListener { openManualConnectionSheet() }
        })

        // ==================== 2. APPEARANCE & MASCOT ====================
        list.addView(RosieComponents.sectionHeader(context, "Appearance", topPaddingDp = 24f))

        val previewBox = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 12f))
        }
        previewMascot = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.32f
            onMascotTap = {
                previewStateIdx = (previewStateIdx + 1) % previewStates.size
                val st = previewStates[previewStateIdx]
                setState(st)
                if (st == MascotState.LISTENING) feedLevel(0.62f, 0.78f, 0.55f) else clearAudio()
                previewMoodLabel.text = "${RosiePalettes.labelFor(hub.cfg.palette)} · ${RosieTokens.sentenceCase(st.name)}"
            }
        }
        previewMoodLabel = TextView(context).apply {
            text = "Rose · Idle"
            textSize = RosieTokens.Type.CAPTION_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_MUTED)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 4f), 0, 0)
        }
        previewBox.addView(previewMascot, LayoutParams(RosieTokens.dp(context, 88f), RosieTokens.dp(context, 88f)))
        previewBox.addView(previewMoodLabel)
        list.addView(previewBox)

        val swatchRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 14f))
        }
        swatchViews.clear()
        swatchLabels.clear()
        for (i in RosiePalettes.NAMES.indices) {
            val palKey = RosiePalettes.NAMES[i]
            val palLbl = RosiePalettes.LABELS[i]
            val col = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER_HORIZONTAL
                layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener {
                    hub.updateConfig { it.copy(palette = palKey) }
                    refresh()
                }
            }
            val circle = View(context).apply {
                val sz = RosieTokens.dp(context, 28f)
                layoutParams = LayoutParams(sz, sz)
            }
            val lbl = TextView(context).apply {
                text = palLbl
                textSize = 11.5f
                typeface = RosieTokens.Type.REGULAR
                gravity = Gravity.CENTER
                setPadding(0, RosieTokens.dp(context, 6f), 0, 0)
            }
            swatchViews.add(circle)
            swatchLabels.add(lbl)
            col.addView(circle)
            col.addView(lbl)
            swatchRow.addView(col)
        }
        list.addView(swatchRow)

        customSlidersWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, 0, g, RosieTokens.dp(context, 10f))
            visibility = GONE
        }
        hueSlider = SeekBar(context).apply { max = 360 }
        satSlider = SeekBar(context).apply { max = 100 }
        val hslListener = object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                if (!fromUser) return
                applyCustomHsl(hueSlider.progress.toFloat(), satSlider.progress / 100f)
            }
            override fun onStartTrackingTouch(sb: SeekBar?) {}
            override fun onStopTrackingTouch(sb: SeekBar?) {}
        }
        hueSlider.setOnSeekBarChangeListener(hslListener)
        satSlider.setOnSeekBarChangeListener(hslListener)
        customSlidersWrap.addView(sliderLabel("Custom hue"))
        customSlidersWrap.addView(hueSlider)
        customSlidersWrap.addView(sliderLabel("Saturation"))
        customSlidersWrap.addView(satSlider)
        list.addView(customSlidersWrap)

        val glowWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 10f))
        }
        glowWrap.addView(sliderLabel("Ambient glow"))
        glowSlider = SeekBar(context).apply {
            max = 150
            setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
                override fun onProgressChanged(sb: SeekBar?, p: Int, fromUser: Boolean) {
                    if (fromUser) hub.updateConfig { it.copy(glowIntensity = p / 100f) }
                }
                override fun onStartTrackingTouch(sb: SeekBar?) {}
                override fun onStopTrackingTouch(sb: SeekBar?) {}
            })
        }
        glowWrap.addView(glowSlider)
        list.addView(glowWrap)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        personalityRow = RosieRow(context, "Mascot personality", "Motion energy & expression").apply {
            setOnClickListener {
                val next = if (hub.cfg.mascotPersonality.equals("calm", ignoreCase = true)) "playful" else "calm"
                hub.updateConfig { it.copy(mascotPersonality = next) }
                refresh()
            }
        }
        list.addView(personalityRow)

        // ==================== 3. VOICE & SPEECH ====================
        list.addView(RosieComponents.sectionHeader(context, "Voice & speech", topPaddingDp = 24f))

        ttsToggle = RosieToggle(context).apply {
            onCheckedChanged = { on ->
                hub.updateConfig { it.copy(ttsEnabled = on) }
                if (!on) hub.ttsPlayer.stop()
            }
        }
        list.addView(RosieRow(context, "Spoken replies on phone", "Play Supertonic audio privately on phone").apply {
            setAccessory(ttsToggle)
            setOnClickListener { ttsToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Test phone voice", "Play a quick sample from your desktop server").apply {
            setTrailing("Play", RosiePalettes.accentColor(hub.cfg.palette))
            setOnClickListener { hub.testVoiceOnPhone() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        autoSendToggle = RosieToggle(context).apply {
            onCheckedChanged = { on ->
                hub.updateConfig { it.copy(autoSendVoice = on) }
            }
        }
        list.addView(RosieRow(context, "Hands-free auto-send", "Automatically send when you pause speaking").apply {
            setAccessory(autoSendToggle)
            setOnClickListener { autoSendToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        ttsVoiceRow = RosieRow(context, "Voice style", "Supertonic speaker voice").apply {
            setOnClickListener {
                val voices = listOf("F1", "F2", "F3", "M1", "M2")
                val next = voices[(voices.indexOf(hub.cfg.ttsVoice).coerceAtLeast(0) + 1) % voices.size]
                hub.updateConfig { it.copy(ttsVoice = next) }
                if (hub.connected) hub.updateServerSetting("tts_voice", next)
                refresh()
            }
        }
        list.addView(ttsVoiceRow)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        ttsSpeedRow = RosieRow(context, "Speech pace", "Playback tempo").apply {
            setOnClickListener {
                val speeds = listOf(0.95f, 1.05f, 1.15f, 1.25f)
                val idx = speeds.indexOfFirst { kotlin.math.abs(it - hub.cfg.ttsSpeed) < 0.04f }
                val next = speeds[(idx + 1) % speeds.size]
                hub.updateConfig { it.copy(ttsSpeed = next) }
                if (hub.connected) hub.updateServerSetting("tts_speed", String.format(java.util.Locale.US, "%.2f", next))
                refresh()
            }
        }
        list.addView(ttsSpeedRow)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        langRow = RosieRow(context, "Spoken language", "Synced across phone and desktop").apply {
            setOnClickListener {
                val langs = listOf("en", "tr", "de", "fr", "es")
                val next = langs[(langs.indexOf(hub.cfg.lang.lowercase()).coerceAtLeast(0) + 1) % langs.size]
                hub.syncLanguageToServer(next)
                refresh()
            }
        }
        list.addView(langRow)

        // ==================== 4. PRIVACY & DESKTOP SERVER ====================
        list.addView(RosieComponents.sectionHeader(context, "Privacy & server", topPaddingDp = 24f))

        incognitoToggle = RosieToggle(context).apply {
            setAccentColor(RosieTokens.INCOGNITO)
            onCheckedChanged = { on ->
                hub.updateConfig { it.copy(incognito = on) }
                if (hub.connected) hub.updateServerSetting("incognito", if (on) "1" else "0")
                refresh()
            }
        }
        list.addView(RosieRow(context, "Incognito mode", "Keep turns off disk & pause memory").apply {
            setAccessory(incognitoToggle)
            setOnClickListener { incognitoToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        wakeToggle = RosieToggle(context).apply {
            onCheckedChanged = { on ->
                if (hub.connected) hub.updateServerSetting("wake_enabled", if (on) "1" else "0")
            }
        }
        list.addView(RosieRow(context, "Desktop wake word", "Listen for \"Hey Rosie\" on desktop").apply {
            setAccessory(wakeToggle)
            setOnClickListener { wakeToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Panic lock", "Stop active desktop tasks & lock session").apply {
            titleView.setTextColor(RosieTokens.CORAL)
            setOnClickListener { openPanicConfirmSheet() }
        })

        // ==================== 4b. MODELS, PROVIDERS & BINDINGS ====================
        list.addView(RosieComponents.sectionHeader(context, "Models & providers", topPaddingDp = 24f))
        modelsContainer = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
        }
        list.addView(modelsContainer)

        // ==================== 5. KEYBOARD IME ====================
        list.addView(RosieComponents.sectionHeader(context, "Rosie keyboard", topPaddingDp = 24f))

        micPermRow = RosieRow(context, "Microphone permission", "Required for voice chat & keyboard").apply {
            setOnClickListener { onRequestMic() }
        }
        list.addView(micPermRow)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Enable Rosie Keyboard", "Open Android keyboard settings", showChevron = true).apply {
            setOnClickListener {
                runCatching {
                    context.startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
                }
            }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        list.addView(RosieRow(context, "Switch active keyboard", "Open Android input picker", showChevron = true).apply {
            setOnClickListener {
                val imm = context.getSystemService(Context.INPUT_METHOD_SERVICE) as? InputMethodManager
                imm?.showInputMethodPicker()
            }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        cleanupRow = RosieRow(context, "Dictation polish", "Text cleanup level").apply {
            setOnClickListener {
                val next = (hub.cfg.cleanupMode + 1) % 4
                hub.updateConfig { it.copy(cleanupMode = next) }
                refresh()
            }
        }
        list.addView(cleanupRow)
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        holdTalkToggle = RosieToggle(context).apply {
            onCheckedChanged = { on -> hub.updateConfig { it.copy(holdToTalk = on) } }
        }
        list.addView(RosieRow(context, "Hold to talk", "Press and hold keyboard orb to dictate").apply {
            setAccessory(holdTalkToggle)
            setOnClickListener { holdTalkToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        autoListenToggle = RosieToggle(context).apply {
            onCheckedChanged = { on -> hub.updateConfig { it.copy(autoListen = on) } }
        }
        list.addView(RosieRow(context, "Auto-listen on keyboard open", "Start dictating immediately").apply {
            setAccessory(autoListenToggle)
            setOnClickListener { autoListenToggle.performClick() }
        })
        list.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        hapticsToggle = RosieToggle(context).apply {
            onCheckedChanged = { on -> hub.updateConfig { it.copy(haptics = on) } }
        }
        list.addView(RosieRow(context, "Tactile haptics", "Subtle click feedback on orb press").apply {
            setAccessory(hapticsToggle)
            setOnClickListener { hapticsToggle.performClick() }
        })

        scroll.addView(list)
        addView(scroll)
        refresh()
    }

    private fun rebuildModelsSection(accent: Int) {
        modelsContainer.removeAllViews()
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        val reg = hub.modelRegistry
        if (!hub.connected && reg.models.isEmpty()) {
            modelsContainer.addView(RosieRow(context, "Offline", "Connect to desktop to manage providers & models"))
            return
        }

        // 1. Role Bindings (tap any role to cycle compatible models cleanly)
        val roleMeta = listOf(
            "chat" to "Chat brain",
            "agent" to "Agent planner",
            "vision" to "Vision & grounder",
            "escalate" to "Stuck escalation",
            "dictation" to "Dictation cleanup",
            "meeting" to "Meetings",
        )
        for ((roleKey, roleLabel) in roleMeta) {
            val cur = reg.bindings[roleKey]
            val compatible = if (roleKey == "vision") reg.models.filter { it.hasVision } else reg.models
            val curModel = reg.models.firstOrNull { it.id == cur?.primaryModelId }
            val sub = if (cur?.fallbackIds?.isNotEmpty() == true) {
                "Fallback: ${cur.fallbackIds.first()}"
            } else {
                "Tap to switch model"
            }
            modelsContainer.addView(RosieRow(context, roleLabel, sub).apply {
                setTrailing(curModel?.displayName ?: "None", accent)
                setOnClickListener {
                    if (compatible.isEmpty()) return@setOnClickListener
                    val idx = compatible.indexOfFirst { it.id == cur?.primaryModelId }
                    val next = compatible[(idx + 1) % compatible.size]
                    val fb = if (next.providerId != "local") {
                        listOf(if (roleKey == "vision") "local-vision" else "local-brain")
                    } else emptyList()
                    hub.setRoleBinding(roleKey, next.id, fb)
                }
            })
            modelsContainer.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
        }

        // 2. Registered Models (inline expandable adaptive controls — ZERO "Text" capability button!)
        for (m in reg.models) {
            val provName = reg.providers.firstOrNull { it.id == m.providerId }?.name ?: m.providerId
            val tags = buildString {
                append(provName)
                if (m.hasVision) append(" · Vision")
                if (m.hasThinking) append(" · Thinking")
                if (m.probed && m.lastProbeOk && m.lastTtftMs > 0) append(" · ${m.lastTtftMs}ms")
            }
            val expanded = expandedModelId == m.id
            modelsContainer.addView(RosieRow(context, m.displayName, tags, showChevron = true).apply {
                setTrailing(if (expanded) "Hide" else "Tune", accent)
                setOnClickListener {
                    expandedModelId = if (expanded) null else m.id
                    rebuildModelsSection(accent)
                }
            })
            if (expanded) {
                val panel = LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 10f))
                }
                for (ctrl in m.controls.filter { it.tier == 0 }) {
                    val row = RosieRow(context, ctrl.label, ctrl.hint).apply {
                        setTrailing(ctrl.value.ifBlank { "default" }, accent)
                        setOnClickListener {
                            if (ctrl.widget == 0) {
                                val nv = if (ctrl.value.equals("true", true)) "false" else "true"
                                hub.updateModelControl(m.id, ctrl.key, nv)
                            } else if (ctrl.widget == 1 && ctrl.options.isNotEmpty()) {
                                val ci = ctrl.options.indexOfFirst { it.equals(ctrl.value, true) }.coerceAtLeast(0)
                                val nv = ctrl.options[(ci + 1) % ctrl.options.size]
                                hub.updateModelControl(m.id, ctrl.key, nv)
                            }
                        }
                    }
                    panel.addView(row)
                }
                val actionLine = LinearLayout(context).apply {
                    orientation = LinearLayout.HORIZONTAL
                    setPadding(0, RosieTokens.dp(context, 6f), 0, 0)
                }
                actionLine.addView(RosieComponents.textAction(context, "Probe", accent) {
                    hub.probeModel(m.id, testVision = m.hasVision)
                })
                if (!m.builtin && reg.providers.size > 1) {
                    actionLine.addView(RosieComponents.textAction(context, "Switch provider", RosieTokens.INK_SECONDARY) {
                        val pi = reg.providers.indexOfFirst { it.id == m.providerId }.coerceAtLeast(0)
                        val np = reg.providers[(pi + 1) % reg.providers.size]
                        hub.rebindModelProvider(m.id, np.id)
                    })
                    actionLine.addView(RosieComponents.textAction(context, "Remove", RosieTokens.CORAL) {
                        hub.deleteModelSpec(m.id)
                        expandedModelId = null
                    })
                }
                panel.addView(actionLine)
                modelsContainer.addView(panel)
            }
            modelsContainer.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
        }

        // 3. Inline Add Provider / Add Model actions (clean borderless forms)
        modelsContainer.addView(RosieRow(context, "Add external provider", "Cerebras, Groq, xAI, OpenRouter, Anthropic, Gemini").apply {
            setTrailing(if (addProvOpen) "Close" else "Add", accent)
            setOnClickListener {
                addProvOpen = !addProvOpen
                rebuildModelsSection(accent)
            }
        })
        if (addProvOpen) {
            val form = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 12f))
            }
            var selectedTpl = "cerebras"
            val nameWrap = RosieComponents.underlineInput(context, "Provider name (e.g. My Cerebras)", "", accent)
            val keyWrap = RosieComponents.underlineInput(context, "API token or env:CEREBRAS_API_KEY", "", accent)
            val nameIn = RosieComponents.extractInput(nameWrap)
            val keyIn = RosieComponents.extractInput(keyWrap)
            val tplRow = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
            for (tpl in listOf("cerebras", "groq", "xai", "openrouter", "gemini")) {
                tplRow.addView(RosieComponents.textAction(context, RosieTokens.sentenceCase(tpl), accent) {
                    selectedTpl = tpl
                    nameIn.setText(RosieTokens.sentenceCase(tpl))
                })
            }
            form.addView(tplRow)
            form.addView(nameWrap)
            form.addView(keyWrap)
            form.addView(RosieComponents.textAction(context, "Save provider", accent) {
                val nm = nameIn.text?.toString()?.trim().orEmpty().ifBlank { RosieTokens.sentenceCase(selectedTpl) }
                val ky = keyIn.text?.toString()?.trim().orEmpty()
                hub.addProviderTemplate(selectedTpl, nm, ky)
                addProvOpen = false
                rebuildModelsSection(accent)
            })
            modelsContainer.addView(form)
        }
        modelsContainer.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        modelsContainer.addView(RosieRow(context, "Add custom model", "Bind any API model ID to a provider").apply {
            setTrailing(if (addModelOpen) "Close" else "Add", accent)
            setOnClickListener {
                addModelOpen = !addModelOpen
                rebuildModelsSection(accent)
            }
        })
        if (addModelOpen) {
            val form = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 12f))
            }
            val nonLocal = reg.providers.firstOrNull { !it.builtin } ?: reg.providers.firstOrNull()
            var pickedProv = nonLocal?.id ?: "local"
            val aliasWrap = RosieComponents.underlineInput(context, "Friendly name (e.g. Fast Qwen 235B)", "", accent)
            val wireWrap = RosieComponents.underlineInput(context, "Wire model ID (e.g. qwen-3-235b-a22b-instruct-2507)", "", accent)
            val aliasIn = RosieComponents.extractInput(aliasWrap)
            val wireIn = RosieComponents.extractInput(wireWrap)
            val provRow = LinearLayout(context).apply { orientation = LinearLayout.HORIZONTAL }
            for (p in reg.providers.take(4)) {
                provRow.addView(RosieComponents.textAction(context, p.name, accent) {
                    pickedProv = p.id
                })
            }
            form.addView(provRow)
            form.addView(aliasWrap)
            form.addView(wireWrap)
            form.addView(RosieComponents.textAction(context, "Save model", accent) {
                val wire = wireIn.text?.toString()?.trim().orEmpty()
                if (wire.isNotBlank()) {
                    val alias = aliasIn.text?.toString()?.trim().orEmpty().ifBlank { wire }
                    hub.saveModelSpec("", alias, pickedProv, wire)
                    addModelOpen = false
                    rebuildModelsSection(accent)
                }
            })
            modelsContainer.addView(form)
        }
    }

    private fun sliderLabel(text: String): TextView = TextView(context).apply {
        this.text = text
        textSize = RosieTokens.Type.SUBTITLE_SP
        typeface = RosieTokens.Type.REGULAR
        setTextColor(RosieTokens.INK_SECONDARY)
        setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 2f))
    }

    private fun applyCustomHsl(hueDeg: Float, sat: Float) {
        val s = sat.coerceIn(0.25f, 1f)
        val c0 = Color.HSVToColor(floatArrayOf(hueDeg % 360f, s, 0.92f))
        val c1 = Color.HSVToColor(floatArrayOf((hueDeg + 28f) % 360f, (s * 0.95f).coerceIn(0.2f, 1f), 0.78f))
        val c2 = Color.HSVToColor(floatArrayOf((hueDeg + 340f) % 360f, (s * 0.75f).coerceIn(0.18f, 1f), 0.98f))
        hub.updateConfig {
            it.copy(
                palette = "custom",
                customColor0 = c0,
                customColor1 = c1,
                customColor2 = c2,
            )
        }
        refresh()
    }

    fun refresh() {
        val cfg = hub.cfg
        val accent = RosiePalettes.accentColor(cfg.palette)

        when {
            hub.connected -> {
                val rtt = if (hub.rttMs > 0.0) "${hub.rttMs.toInt()} ms" else "Connected"
                serverRow.setTitle(cfg.host)
                serverRow.setSubtitle("TLS 1.3 · Port ${cfg.port}")
                serverRow.setDotColor(RosieTokens.SAGE)
                serverRow.setTrailing(rtt, RosieTokens.SAGE)
            }
            cfg.isConfigured -> {
                serverRow.setTitle(cfg.host)
                serverRow.setSubtitle(hub.lastError?.take(48) ?: "Tap to probe connection")
                serverRow.setDotColor(RosieTokens.CORAL)
                serverRow.setTrailing("Offline", RosieTokens.CORAL)
            }
            else -> {
                serverRow.setTitle("Not paired")
                serverRow.setSubtitle("Scan QR or paste a rosie:// link below")
                serverRow.setDotColor(RosieTokens.INK_MUTED)
                serverRow.setTrailing("Pair", accent)
            }
        }

        previewMascot.setTheme(cfg.palette)
        previewMascot.setPersonalityName(cfg.mascotPersonality)
        previewMascot.setPrivacyHalo(hub.currentPrivacyHalo())
        previewMoodLabel.text = "${RosiePalettes.labelFor(cfg.palette)} · ${RosieTokens.sentenceCase(previewStates[previewStateIdx].name)}"

        for (i in RosiePalettes.NAMES.indices) {
            val key = RosiePalettes.NAMES[i]
            val selected = cfg.palette.equals(key, ignoreCase = true)
            val fill = RosiePalettes.primaryMascotColor(key)
            swatchViews[i].background = GradientDrawable().apply {
                shape = GradientDrawable.OVAL
                setColor(fill)
                if (selected) {
                    setStroke(RosieTokens.dp(context, 2.2f), RosieTokens.INK_PRIMARY)
                }
            }
            swatchLabels[i].setTextColor(if (selected) RosieTokens.INK_PRIMARY else RosieTokens.INK_MUTED)
            swatchLabels[i].typeface = if (selected) RosieTokens.Type.MEDIUM else RosieTokens.Type.REGULAR
        }

        customSlidersWrap.visibility = if (cfg.palette.equals("custom", ignoreCase = true)) VISIBLE else GONE
        val hsv = FloatArray(3)
        Color.colorToHSV(cfg.customColor0, hsv)
        hueSlider.progress = hsv[0].toInt().coerceIn(0, 360)
        satSlider.progress = (hsv[1] * 100f).toInt().coerceIn(0, 100)
        glowSlider.progress = (cfg.glowIntensity * 100f).toInt().coerceIn(0, 150)

        personalityRow.setTrailing(RosieTokens.sentenceCase(cfg.mascotPersonality), accent)

        ttsToggle.setAccentColor(accent)
        ttsToggle.setChecked(cfg.ttsEnabled)
        autoSendToggle.setAccentColor(accent)
        autoSendToggle.setChecked(cfg.autoSendVoice)
        ttsVoiceRow.setTrailing(cfg.ttsVoice, accent)
        ttsSpeedRow.setTrailing(String.format(java.util.Locale.US, "%.2fx", cfg.ttsSpeed), accent)
        langRow.setTrailing(RosieTokens.languageLabel(cfg.lang), accent)

        incognitoToggle.setChecked(cfg.incognito)
        wakeToggle.setAccentColor(accent)
        wakeToggle.setChecked(hub.serverSettings.wakeEnabled)
        rebuildModelsSection(accent)

        val hasMic = ContextCompat.checkSelfPermission(context, Manifest.permission.RECORD_AUDIO) == PackageManager.PERMISSION_GRANTED
        micPermRow.setDotColor(if (hasMic) RosieTokens.SAGE else RosieTokens.AMBER)
        micPermRow.setTrailing(if (hasMic) "Granted" else "Grant", if (hasMic) RosieTokens.SAGE else RosieTokens.AMBER)

        val cleanupName = when (cfg.cleanupMode) {
            VwpProtocol.CLEANUP_OFF -> "Raw"
            VwpProtocol.CLEANUP_MINIMAL -> "Minimal"
            VwpProtocol.CLEANUP_FAITHFUL -> "Faithful"
            else -> "Polished"
        }
        cleanupRow.setTrailing(cleanupName, accent)

        holdTalkToggle.setAccentColor(accent)
        holdTalkToggle.setChecked(cfg.holdToTalk)
        autoListenToggle.setAccentColor(accent)
        autoListenToggle.setChecked(cfg.autoListen)
        hapticsToggle.setAccentColor(accent)
        hapticsToggle.setChecked(cfg.haptics)
    }

    private fun openPasteUriSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, "Paste pairing link", "Paste a rosie:// URI from desktop Settings") { body, dismiss ->
            val uriWrap = RosieComponents.underlineInput(context, "rosie://host:7878?t=…&fp=…", "", accent)
            body.addView(uriWrap)
            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Connect", accent, solid = true) {
                val raw = RosieComponents.extractInput(uriWrap).text.toString().trim()
                if (raw.isNotEmpty()) {
                    dismiss()
                    onPasteLink(raw)
                }
            })
            body.addView(btns)
        }
    }

    private fun openManualConnectionSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, "Server connection", "LAN IP, Tailscale host, or domain") { body, dismiss ->
            val hostWrap = RosieComponents.underlineInput(context, "Host", hub.cfg.host, accent)
            val portWrap = RosieComponents.underlineInput(context, "Port", hub.cfg.port.toString(), accent)
            val tokWrap = RosieComponents.underlineInput(context, "Auth token", hub.cfg.token, accent)
            val pinWrap = RosieComponents.underlineInput(context, "TLS SHA-256 pin (optional)", hub.cfg.certPin, accent)
            body.addView(hostWrap)
            body.addView(portWrap)
            body.addView(tokWrap)
            body.addView(pinWrap)
            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Save & connect", accent, solid = true) {
                val h = RosieComponents.extractInput(hostWrap).text.toString().trim()
                val p = RosieComponents.extractInput(portWrap).text.toString().trim().toIntOrNull() ?: 7878
                val t = RosieComponents.extractInput(tokWrap).text.toString().trim()
                val fp = RosieComponents.extractInput(pinWrap).text.toString().trim()
                hub.updateConfig(reconnect = true) { it.copy(host = h, port = p, token = t, certPin = fp) }
                dismiss()
                onRunDiagnostics()
            })
            body.addView(btns)
        }
    }

    private fun openPanicConfirmSheet() {
        RosieComponents.showBottomSheet(
            context,
            title = "Engage panic lock?",
            subtitle = "Stops active desktop tasks, enables incognito mode, and locks the session.",
        ) { body, dismiss ->
            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 8f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Lock now", RosieTokens.CORAL, solid = true) {
                hub.triggerPanicLock()
                dismiss()
                refresh()
            })
            body.addView(btns)
        }
    }
}
