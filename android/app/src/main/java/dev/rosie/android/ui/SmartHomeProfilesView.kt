package dev.rosie.android.ui

import android.content.Context
import android.view.Gravity
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.VoiceProfileStore
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieRow
import dev.rosie.android.design.RosieToggle
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Borderless Smart Home (simultaneous MQTT + Home Assistant) & Voice Profiles panes.
 * Zero nested cards, zero uppercase labels — pure hairline-separated `RosieRow` items with
 * spring `RosieToggle` switches and bottom-sheet enrollment/editing.
 */
class SmartHomeProfilesView(
    context: Context,
    private val hub: RosieSessionHub,
    private val hasMicPermission: () -> Boolean,
    private val requestMicPermission: () -> Unit,
) : LinearLayout(context) {

    enum class Mode { SMART_HOME, PROFILES }

    private var mode: Mode = Mode.SMART_HOME
    private val contentBox: LinearLayout
    private var activeSheetMascot: RosieMascotView? = null

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val scroll = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        }
        contentBox = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, 0, 0, RosieTokens.dp(context, 28f))
        }
        scroll.addView(contentBox)
        addView(scroll)

        render()
    }

    fun setMode(m: Mode) {
        if (mode != m) {
            mode = m
            render()
        }
    }

    fun feedAudio(frame: MascotAudioFrame) {
        activeSheetMascot?.feedAudio(frame)
    }

    fun refreshTheme() {
        render()
    }

    fun render() {
        contentBox.removeAllViews()
        if (mode == Mode.SMART_HOME) renderSmartHome() else renderProfiles()
    }

    // ==================== SMART HOME (Simultaneous MQTT + HA) ====================

    private fun renderSmartHome() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val mqttConfigured = hub.cfg.iotMqttHost.isNotBlank()
        val haConfigured = hub.cfg.iotHaUrl.isNotBlank()

        // Broker summary row (tap to configure simultaneous MQTT + Home Assistant)
        val brokerStatus = when {
            mqttConfigured && haConfigured -> "MQTT + Home Assistant active"
            mqttConfigured -> "MQTT connected · Add Home Assistant"
            haConfigured -> "Home Assistant connected · Add MQTT"
            else -> "Configure MQTT and Home Assistant"
        }
        val brokerRow = RosieRow(
            context,
            title = "Smart home bridges",
            subtitle = brokerStatus,
            showChevron = true,
        ).apply {
            setDotColor(if (mqttConfigured || haConfigured) RosieTokens.SAGE else RosieTokens.INK_MUTED)
            setOnClickListener { openBrokerSheet() }
        }
        contentBox.addView(brokerRow)
        contentBox.addView(RosieComponents.hairline(context))

        val devices = hub.smartHomeStore.list()
        val rooms = hub.smartHomeStore.rooms()

        // Quick discover + add header
        contentBox.addView(
            RosieComponents.sectionHeader(
                context,
                title = "Devices (${devices.size})",
                actionLabel = "Add",
                accentColor = accent,
                topPaddingDp = 16f,
            ) { openAddDeviceSheet() },
        )

        if (devices.isEmpty()) {
            val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
            contentBox.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 16f), g, 0)
                text = "No smart home devices added yet."
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
            })
            return
        }

        for (room in rooms) {
            val roomDevs = devices.filter { it.room == room }
            if (roomDevs.isEmpty()) continue
            contentBox.addView(RosieComponents.sectionHeader(context, room, topPaddingDp = 16f))
            for ((idx, dev) in roomDevs.withIndex()) {
                if (idx > 0) contentBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
                val backendName = if (dev.backend == SmartHomeStore.Backend.MQTT) "MQTT" else "Home Assistant"
                val sub = buildString {
                    append(backendName)
                    if (dev.detail.isNotBlank()) append(" · ${dev.detail}")
                }
                val r = RosieRow(context, title = dev.name, subtitle = sub)
                if (dev.kind == SmartHomeStore.Kind.LOCK) {
                    val locked = dev.locked
                    r.setDotColor(if (locked) RosieTokens.SAGE else RosieTokens.AMBER)
                    r.setTrailing(if (locked) "Locked" else "Unlocked", if (locked) RosieTokens.SAGE else RosieTokens.AMBER)
                    r.setOnClickListener { triggerDevice(dev) }
                } else {
                    val toggle = RosieToggle(context).apply {
                        setAccentColor(accent)
                        setChecked(dev.isOn)
                        onCheckedChanged = { triggerDevice(dev) }
                    }
                    r.setAccessory(toggle)
                    r.setOnClickListener { toggle.performClick() }
                }
                r.setOnLongClickListener {
                    openDeviceOptions(dev)
                    true
                }
                contentBox.addView(r)
            }
        }
    }

    private fun triggerDevice(dev: SmartHomeStore.Device) {
        val toggled = hub.smartHomeStore.toggleDevice(dev.id) ?: return
        val (_, cmd) = toggled
        if (hub.connected) {
            hub.client.sendChatReq(VwpProtocol.CHAT_OP_TURN, cmd, hub.cfg.lang)
        } else {
            Toast.makeText(context, "Saved locally · server offline", Toast.LENGTH_SHORT).show()
        }
        render()
    }

    private fun openDeviceOptions(dev: SmartHomeStore.Device) {
        RosieComponents.showBottomSheet(context, dev.name, "${dev.room} · ${dev.kind.label}") { body, dismiss ->
            body.addView(RosieRow(context, "Remove device").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                titleView.setTextColor(RosieTokens.CORAL)
                setOnClickListener {
                    hub.smartHomeStore.removeDevice(dev.id)
                    render()
                    dismiss()
                }
            })
        }
    }

    private fun openAddDeviceSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, "Add smart device") { body, dismiss ->
            val nameWrap = RosieComponents.underlineInput(context, "Device name (e.g. Desk Lamp)", "", accent)
            val roomWrap = RosieComponents.underlineInput(context, "Room (e.g. Studio)", "Studio", accent)
            body.addView(nameWrap)
            body.addView(roomWrap)

            var chosenBackend = SmartHomeStore.Backend.HA
            var chosenKind = SmartHomeStore.Kind.LIGHT

            val backendRow = RosieRow(context, "Bridge", trailingText = "Home Assistant").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    chosenBackend = if (chosenBackend == SmartHomeStore.Backend.HA) {
                        SmartHomeStore.Backend.MQTT
                    } else {
                        SmartHomeStore.Backend.HA
                    }
                    setTrailing(if (chosenBackend == SmartHomeStore.Backend.MQTT) "MQTT" else "Home Assistant", accent)
                }
            }
            val kindRow = RosieRow(context, "Device type", trailingText = "Light").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    val vals = SmartHomeStore.Kind.entries
                    chosenKind = vals[(vals.indexOf(chosenKind) + 1) % vals.size]
                    setTrailing(chosenKind.label, accent)
                }
            }
            body.addView(backendRow)
            body.addView(RosieComponents.hairline(context))
            body.addView(kindRow)

            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Add", accent, solid = true) {
                val nm = RosieComponents.extractInput(nameWrap).text.toString().trim()
                val rm = RosieComponents.extractInput(roomWrap).text.toString().trim()
                if (nm.isNotEmpty()) {
                    hub.smartHomeStore.addDevice(nm, rm, chosenKind, chosenBackend)
                    render()
                    dismiss()
                }
            })
            body.addView(btns)
        }
    }

    private fun openBrokerSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(
            context,
            title = "Smart home bridges",
            subtitle = "Use MQTT and Home Assistant side by side",
        ) { body, dismiss ->
            val mqttWrap = RosieComponents.underlineInput(context, "MQTT broker host (e.g. 192.168.1.20)", hub.cfg.iotMqttHost, accent)
            val portWrap = RosieComponents.underlineInput(context, "MQTT port", hub.cfg.iotMqttPort.toString(), accent)
            val haUrlWrap = RosieComponents.underlineInput(context, "Home Assistant URL (e.g. http://homeassistant.local:8123)", hub.cfg.iotHaUrl, accent)
            val haTokWrap = RosieComponents.underlineInput(context, "Home Assistant access token", hub.cfg.iotHaToken, accent)
            body.addView(mqttWrap)
            body.addView(portWrap)
            body.addView(haUrlWrap)
            body.addView(haTokWrap)

            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Save", accent, solid = true) {
                hub.updateConfig {
                    it.copy(
                        iotMqttHost = RosieComponents.extractInput(mqttWrap).text.toString().trim(),
                        iotMqttPort = RosieComponents.extractInput(portWrap).text.toString().trim().toIntOrNull() ?: 1883,
                        iotHaUrl = RosieComponents.extractInput(haUrlWrap).text.toString().trim(),
                        iotHaToken = RosieComponents.extractInput(haTokWrap).text.toString().trim(),
                    )
                }
                render()
                dismiss()
            })
            body.addView(btns)
        }
    }

    // ==================== VOICE PROFILES ====================

    private fun renderProfiles() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val spk = hub.voiceProfileStore.activeSpeaker
        val spkName = spk.speakerName.ifBlank { "You" }
        val spkSub = buildString {
            append(VwpProtocol.roleName(spk.role))
            append(" · ")
            append(RosieTokens.languageLabel(spk.lang))
            if (spk.isCoSpeaker) append(" · Co-presence active")
        }

        // Active recognized speaker row cleanly inside Profiles (never cluttering Home!)
        contentBox.addView(RosieComponents.sectionHeader(context, "Active voice", topPaddingDp = 12f))
        val activeRow = RosieRow(
            context,
            title = spkName,
            subtitle = spkSub,
            trailingText = VwpProtocol.haloName(spk.halo),
        ).apply {
            val haloCol = when (spk.halo) {
                VwpProtocol.HALO_OWNER -> RosieTokens.SAGE
                VwpProtocol.HALO_TRUSTED -> accent
                VwpProtocol.HALO_INCOGNITO -> RosieTokens.INCOGNITO
                else -> RosieTokens.AMBER
            }
            setDotColor(haloCol)
            setTrailing(VwpProtocol.haloName(spk.halo), haloCol)
        }
        contentBox.addView(activeRow)
        contentBox.addView(RosieComponents.hairline(context))

        contentBox.addView(
            RosieComponents.sectionHeader(
                context,
                title = "Voice profiles",
                actionLabel = "Add",
                accentColor = accent,
                topPaddingDp = 18f,
            ) { openProfileEditor(null) },
        )

        val profiles = hub.voiceProfileStore.list()
        for ((i, prof) in profiles.withIndex()) {
            if (i > 0) contentBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val sub = "${VwpProtocol.roleName(prof.role)} · ${RosieTokens.languageLabel(prof.lang)} · ${prof.enrolledSamples} sample${if (prof.enrolledSamples == 1) "" else "s"}"
            val r = RosieRow(
                context,
                title = prof.name,
                subtitle = sub,
                trailingText = prof.voiceStyle,
                showChevron = true,
            ).apply {
                setOnClickListener { openProfileDetailSheet(prof) }
            }
            contentBox.addView(r)
        }
    }

    private fun openProfileDetailSheet(prof: VoiceProfileStore.VoiceProfile) {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val dlg = RosieComponents.showBottomSheet(
            context,
            title = prof.name,
            subtitle = "${VwpProtocol.roleName(prof.role)} · ${RosieTokens.languageLabel(prof.lang)} · ${prof.enrolledSamples} samples",
        ) { body, dismiss ->
            // Living Wild-Rose voice capture orb inside the enrollment sheet
            val orbWrap = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                gravity = Gravity.CENTER_HORIZONTAL
                setPadding(0, RosieTokens.dp(context, 8f), 0, RosieTokens.dp(context, 14f))
            }
            val enrollOrb = RosieMascotView(context).apply {
                setTheme(hub.cfg.palette)
                setPersonalityName(hub.cfg.mascotPersonality)
                radiusFraction = 0.38f
                haloAlpha = 0.30f
            }
            activeSheetMascot = enrollOrb
            val hintTxt = TextView(context).apply {
                text = "Tap below and speak a natural sentence to improve accuracy"
                textSize = RosieTokens.Type.SUBTITLE_SP
                setTextColor(RosieTokens.INK_SECONDARY)
                gravity = Gravity.CENTER
                setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 12f))
            }
            val recBtn = RosieComponents.accentButton(context, "Record voice sample", accent, solid = true) {}
            recBtn.setOnClickListener {
                if (!hasMicPermission()) {
                    requestMicPermission()
                    return@setOnClickListener
                }
                if (hub.micTarget == RosieSessionHub.MicTarget.ENROLL_VOICE) {
                    hub.stopMicCapture(cancel = false)
                    enrollOrb.setState(MascotState.SENT)
                    recBtn.text = "Record voice sample"
                    hintTxt.text = "Voice sample saved"
                    render()
                } else if (hub.startVoiceEnrollment(prof.id)) {
                    enrollOrb.setState(MascotState.LISTENING)
                    recBtn.text = "Stop & save sample"
                    hintTxt.text = "Listening — speak clearly for 3–5 seconds"
                }
            }
            orbWrap.addView(enrollOrb, LayoutParams(RosieTokens.dp(context, 92f), RosieTokens.dp(context, 92f)))
            orbWrap.addView(hintTxt)
            orbWrap.addView(recBtn)
            body.addView(orbWrap)
            body.addView(RosieComponents.hairline(context))

            body.addView(RosieRow(context, "Edit profile").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    dismiss()
                    openProfileEditor(prof)
                }
            })
            if (hub.voiceProfileStore.list().size > 1) {
                body.addView(RosieComponents.hairline(context))
                body.addView(RosieRow(context, "Delete profile").apply {
                    setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                    titleView.setTextColor(RosieTokens.CORAL)
                    setOnClickListener {
                        hub.voiceProfileStore.delete(prof.id)
                        render()
                        dismiss()
                    }
                })
            }
        }
        dlg.setOnDismissListener {
            if (hub.micTarget == RosieSessionHub.MicTarget.ENROLL_VOICE) {
                hub.stopMicCapture(cancel = true)
            }
            activeSheetMascot?.setActive(false)
            activeSheetMascot = null
        }
    }

    private fun openProfileEditor(existing: VoiceProfileStore.VoiceProfile?) {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(
            context,
            title = if (existing == null) "New voice profile" else "Edit profile",
        ) { body, dismiss ->
            val nameWrap = RosieComponents.underlineInput(context, "Name", existing?.name ?: "", accent)
            body.addView(nameWrap)

            var chosenRole = existing?.role ?: VwpProtocol.ROLE_TRUSTED
            var chosenLang = existing?.lang ?: hub.cfg.lang
            var chosenVoice = existing?.voiceStyle ?: "F1"

            val roles = listOf(VwpProtocol.ROLE_OWNER, VwpProtocol.ROLE_TRUSTED, VwpProtocol.ROLE_CONTACT)
            val langs = listOf("en", "tr", "de", "fr", "es")
            val voices = listOf("F1", "F2", "F3", "M1", "M2")

            val roleRow = RosieRow(context, "Access role", trailingText = VwpProtocol.roleName(chosenRole)).apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    chosenRole = roles[(roles.indexOf(chosenRole).coerceAtLeast(0) + 1) % roles.size]
                    setTrailing(VwpProtocol.roleName(chosenRole), accent)
                }
            }
            val langRow = RosieRow(context, "Language", trailingText = RosieTokens.languageLabel(chosenLang)).apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    chosenLang = langs[(langs.indexOf(chosenLang).coerceAtLeast(0) + 1) % langs.size]
                    setTrailing(RosieTokens.languageLabel(chosenLang), accent)
                }
            }
            val voiceRow = RosieRow(context, "Voice style", trailingText = chosenVoice).apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    chosenVoice = voices[(voices.indexOf(chosenVoice).coerceAtLeast(0) + 1) % voices.size]
                    setTrailing(chosenVoice, accent)
                }
            }
            body.addView(roleRow)
            body.addView(RosieComponents.hairline(context))
            body.addView(langRow)
            body.addView(RosieComponents.hairline(context))
            body.addView(voiceRow)

            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Save", accent, solid = true) {
                val nm = RosieComponents.extractInput(nameWrap).text.toString().trim()
                if (nm.isNotEmpty()) {
                    hub.voiceProfileStore.upsert(
                        VoiceProfileStore.VoiceProfile(
                            id = existing?.id ?: "",
                            name = nm,
                            role = chosenRole,
                            lang = chosenLang,
                            voiceStyle = chosenVoice,
                            enrolledSamples = existing?.enrolledSamples ?: 0,
                        ),
                    )
                    render()
                    dismiss()
                }
            })
            body.addView(btns)
        }
    }
}
