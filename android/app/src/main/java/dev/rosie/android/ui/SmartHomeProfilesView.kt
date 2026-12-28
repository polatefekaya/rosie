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
import dev.rosie.android.net.VwpProtocol

/**
 * Real-Data Smart Home (simultaneous MQTT + Home Assistant) & Voice Profiles (`speakers.json`).
 *
 *  - ZERO hardcoded fake devices or fake profiles — 100% synced from desktop `@sync:all`!
 *  - Direct 1-tap spring toggles + smooth inline expandable bridge/profile editors (ZERO bottom-sheet spam!).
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

    private var bridgeEditorOpen: Boolean = false
    private var expandedDeviceId: String? = null
    private var expandedProfileName: String? = null

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val scroll = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        }
        contentBox = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, 0, 0, RosieTokens.dp(context, 32f))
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

    fun feedAudio(@Suppress("UNUSED_PARAMETER") frame: MascotAudioFrame) {
        // Reserved for live enrollment audio visualization
    }

    fun refreshTheme() {
        render()
    }

    fun render() {
        contentBox.removeAllViews()
        if (mode == Mode.SMART_HOME) renderSmartHome() else renderProfiles()
    }

    // ==================== SMART HOME (Real Desktop MQTT + HA) ====================

    private fun renderSmartHome() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        val bridge = hub.smartHomeStore.bridge
        val mqttOn = bridge.mqttEnabled && bridge.mqttHost.isNotBlank()
        val haOn = bridge.haEnabled && bridge.haUrl.isNotBlank()

        val brokerStatus = when {
            !hub.connected -> "Connect to desktop to manage bridges"
            mqttOn && haOn -> "MQTT + Home Assistant active"
            mqttOn -> "MQTT active (${bridge.mqttHost})"
            haOn -> "Home Assistant active"
            else -> "Not configured · tap to set up MQTT & Home Assistant"
        }
        val brokerRow = RosieRow(
            context,
            title = "Smart home bridges",
            subtitle = brokerStatus,
            trailingText = if (bridgeEditorOpen) "Close" else "Edit",
        ).apply {
            setDotColor(if (mqttOn || haOn) RosieTokens.SAGE else RosieTokens.INK_MUTED)
            setOnClickListener {
                bridgeEditorOpen = !bridgeEditorOpen
                render()
            }
        }
        contentBox.addView(brokerRow)

        if (bridgeEditorOpen) {
            contentBox.addView(buildInlineBridgeEditor(bridge, accent))
        }
        contentBox.addView(RosieComponents.hairline(context))

        val devices = hub.smartHomeStore.list()
        val rooms = hub.smartHomeStore.rooms()

        contentBox.addView(
            RosieComponents.sectionHeader(
                context,
                title = "Devices (${devices.size})",
                actionLabel = "+ Add",
                accentColor = accent,
                topPaddingDp = 16f,
            ) { openAddDeviceSheet() },
        )

        if (devices.isEmpty()) {
            contentBox.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 14f), g, RosieTokens.dp(context, 8f))
                text = if (!hub.connected) {
                    "Connect to your desktop server to load smart home devices."
                } else {
                    "No smart home devices configured on desktop yet. Configure MQTT or Home Assistant above, or tap + Add."
                }
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
                setLineSpacing(0f, 1.35f)
            })
            return
        }

        for (room in rooms) {
            val roomDevs = devices.filter { it.room == room }
            if (roomDevs.isEmpty()) continue
            contentBox.addView(RosieComponents.sectionHeader(context, room, topPaddingDp = 14f))
            for ((idx, dev) in roomDevs.withIndex()) {
                if (idx > 0) contentBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
                val sub = buildString {
                    append(dev.backend.badge)
                    if (dev.detail.isNotBlank()) append(" · ${dev.detail}")
                }
                val expanded = expandedDeviceId == dev.id
                val r = RosieRow(context, title = dev.name, subtitle = sub)
                if (dev.kind == SmartHomeStore.Kind.LOCK) {
                    r.setDotColor(if (dev.locked) RosieTokens.SAGE else RosieTokens.AMBER)
                    r.setTrailing(if (dev.locked) "Locked" else "Unlocked", if (dev.locked) RosieTokens.SAGE else RosieTokens.AMBER)
                    r.setOnClickListener { hub.toggleSmartDevice(dev.id) }
                } else {
                    val toggle = RosieToggle(context).apply {
                        setAccentColor(accent)
                        setChecked(dev.isOn)
                        onCheckedChanged = { hub.toggleSmartDevice(dev.id) }
                    }
                    r.setAccessory(toggle)
                    r.setOnClickListener {
                        expandedDeviceId = if (expanded) null else dev.id
                        render()
                    }
                }
                contentBox.addView(r)

                if (expanded) {
                    val actions = LinearLayout(context).apply {
                        orientation = LinearLayout.HORIZONTAL
                        gravity = Gravity.START
                        setPadding(g, 0, g, RosieTokens.dp(context, 10f))
                    }
                    actions.addView(RosieComponents.textAction(context, "Toggle", accent) {
                        hub.toggleSmartDevice(dev.id)
                    })
                    actions.addView(RosieComponents.textAction(context, "Remove", RosieTokens.CORAL) {
                        expandedDeviceId = null
                        hub.removeSmartDevice(dev.id)
                    })
                    contentBox.addView(actions)
                }
            }
        }
    }

    private fun buildInlineBridgeEditor(bridge: SmartHomeStore.BridgeConfig, accent: Int): LinearLayout {
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        return LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 16f))

            var mqttEn = bridge.mqttEnabled
            var haEn = bridge.haEnabled

            val mqttToggle = RosieToggle(context).apply {
                setAccentColor(accent)
                setChecked(mqttEn)
                onCheckedChanged = { mqttEn = it }
            }
            addView(RosieRow(context, "Enable MQTT", "Local broker alongside Home Assistant").apply {
                setPadding(0, RosieTokens.dp(context, 8f), 0, RosieTokens.dp(context, 8f))
                setAccessory(mqttToggle)
                setOnClickListener { mqttToggle.performClick() }
            })
            val mqttWrap = RosieComponents.underlineInput(context, "MQTT host (e.g. 192.168.1.20)", bridge.mqttHost, accent)
            val portWrap = RosieComponents.underlineInput(context, "MQTT port", bridge.mqttPort.toString(), accent)
            addView(mqttWrap)
            addView(portWrap)

            val haToggle = RosieToggle(context).apply {
                setAccentColor(accent)
                setChecked(haEn)
                onCheckedChanged = { haEn = it }
            }
            addView(RosieRow(context, "Enable Home Assistant", "REST & WebSocket bridge").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 8f))
                setAccessory(haToggle)
                setOnClickListener { haToggle.performClick() }
            })
            val haUrlWrap = RosieComponents.underlineInput(context, "Home Assistant URL", bridge.haUrl, accent)
            val haTokWrap = RosieComponents.underlineInput(
                context,
                if (bridge.hasHaToken) "Access token (saved on desktop — leave blank to keep)" else "Home Assistant access token",
                "",
                accent,
            )
            addView(haUrlWrap)
            addView(haTokWrap)

            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 14f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Discover", RosieTokens.SAGE) {
                if (hub.discoverSmartDevices()) {
                    Toast.makeText(context, "Discovering devices on desktop…", Toast.LENGTH_SHORT).show()
                }
            })
            btns.addView(RosieComponents.accentButton(context, "Save to desktop", accent, solid = true) {
                val mh = RosieComponents.extractInput(mqttWrap).text.toString().trim()
                val mp = RosieComponents.extractInput(portWrap).text.toString().trim().toIntOrNull() ?: 1883
                val hu = RosieComponents.extractInput(haUrlWrap).text.toString().trim()
                val ht = RosieComponents.extractInput(haTokWrap).text.toString().trim()
                if (hub.saveSmartBridges(mqttEn || mh.isNotBlank(), mh, mp, haEn || hu.isNotBlank(), hu, ht)) {
                    bridgeEditorOpen = false
                    Toast.makeText(context, "Saved smart home bridges", Toast.LENGTH_SHORT).show()
                    render()
                }
            })
            addView(btns)
        }
    }

    private fun openAddDeviceSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, "Add smart device", "Saved to desktop iot.json") { body, dismiss ->
            val nameWrap = RosieComponents.underlineInput(context, "Device name", "", accent)
            val roomWrap = RosieComponents.underlineInput(context, "Room (e.g. Office)", "Office", accent)
            val endpointWrap = RosieComponents.underlineInput(context, "HA entity ID or MQTT topic (optional)", "", accent)
            body.addView(nameWrap)
            body.addView(roomWrap)
            body.addView(endpointWrap)

            var chosenKind = SmartHomeStore.Kind.LIGHT
            val kindRow = RosieRow(context, "Device type", trailingText = chosenKind.label).apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    val vals = listOf(
                        SmartHomeStore.Kind.LIGHT,
                        SmartHomeStore.Kind.SWITCH,
                        SmartHomeStore.Kind.CLIMATE,
                        SmartHomeStore.Kind.LOCK,
                        SmartHomeStore.Kind.MEDIA,
                    )
                    chosenKind = vals[(vals.indexOf(chosenKind) + 1) % vals.size]
                    setTrailing(chosenKind.label, accent)
                }
            }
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
                val ep = RosieComponents.extractInput(endpointWrap).text.toString().trim()
                if (nm.isNotEmpty()) {
                    hub.addSmartDevice(nm, rm, chosenKind, ep)
                    dismiss()
                }
            })
            body.addView(btns)
        }
    }

    // ==================== VOICE PROFILES (Real Desktop speakers.json) ====================

    private fun renderProfiles() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        val spk = hub.voiceProfileStore.activeSpeaker

        if (spk.speakerName.isNotBlank()) {
            contentBox.addView(RosieComponents.sectionHeader(context, "Active speaker", topPaddingDp = 12f))
            val spkSub = buildString {
                append(VwpProtocol.roleName(spk.role))
                append(" · ")
                append(RosieTokens.languageLabel(spk.lang))
                if (spk.isCoSpeaker) append(" · Co-presence active")
            }
            val haloCol = when (spk.halo) {
                VwpProtocol.HALO_OWNER -> RosieTokens.SAGE
                VwpProtocol.HALO_TRUSTED -> accent
                VwpProtocol.HALO_INCOGNITO -> RosieTokens.INCOGNITO
                else -> RosieTokens.AMBER
            }
            contentBox.addView(RosieRow(context, title = spk.speakerName, subtitle = spkSub).apply {
                setDotColor(haloCol)
                setTrailing(VwpProtocol.haloName(spk.halo), haloCol)
            })
            contentBox.addView(RosieComponents.hairline(context))
        }

        val profiles = hub.voiceProfileStore.list()
        contentBox.addView(RosieComponents.sectionHeader(context, "Enrolled voice profiles (${profiles.size})", topPaddingDp = 16f))

        if (profiles.isEmpty()) {
            contentBox.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 16f), g, 0)
                text = if (!hub.connected) {
                    "Connect to your desktop server to view enrolled voice profiles."
                } else {
                    "No voice profiles enrolled on desktop yet."
                }
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
                setLineSpacing(0f, 1.35f)
            })
            return
        }

        val roles = listOf("owner", "trusted", "contact")
        val langs = listOf("en", "tr", "de", "fr", "es")
        val voices = listOf("F1", "F2", "F3", "M1", "M2")

        for ((i, prof) in profiles.withIndex()) {
            if (i > 0) contentBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val expanded = expandedProfileName == prof.name
            val sub = "${VwpProtocol.roleName(prof.role)} · ${RosieTokens.languageLabel(prof.lang)} · ${prof.enrolledSamples} sample${if (prof.enrolledSamples == 1) "" else "s"}"
            val r = RosieRow(
                context,
                title = prof.name,
                subtitle = sub,
                trailingText = prof.voiceStyle,
            ).apply {
                setOnClickListener {
                    expandedProfileName = if (expanded) null else prof.name
                    render()
                }
            }
            contentBox.addView(r)

            // Smooth inline profile controls (ZERO bottom-sheet spam!)
            if (expanded) {
                val panel = LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    setPadding(g, RosieTokens.dp(context, 2f), g, RosieTokens.dp(context, 14f))
                }
                val renameWrap = RosieComponents.underlineInput(context, "Display name", prof.name, accent)
                panel.addView(renameWrap)

                val rowBtns = LinearLayout(context).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.START
                    setPadding(0, RosieTokens.dp(context, 10f), 0, 0)
                }
                rowBtns.addView(RosieComponents.textAction(context, "Save name", accent) {
                    val nextName = RosieComponents.extractInput(renameWrap).text.toString().trim()
                    if (nextName.isNotEmpty() && nextName != prof.name) {
                        expandedProfileName = nextName
                        hub.renameProfile(prof.name, nextName)
                    }
                })
                rowBtns.addView(RosieComponents.textAction(context, "Role: ${VwpProtocol.roleName(prof.role)}", RosieTokens.INK_SECONDARY) {
                    val cur = VwpProtocol.roleName(prof.role).lowercase()
                    val next = roles[(roles.indexOf(cur).coerceAtLeast(0) + 1) % roles.size]
                    hub.setProfileRole(prof.name, next)
                })
                rowBtns.addView(RosieComponents.textAction(context, "Lang: ${prof.lang}", RosieTokens.INK_SECONDARY) {
                    val next = langs[(langs.indexOf(prof.lang.lowercase()).coerceAtLeast(0) + 1) % langs.size]
                    hub.setProfilePrefs(prof.name, next, prof.voiceStyle)
                })
                rowBtns.addView(RosieComponents.textAction(context, "Voice: ${prof.voiceStyle}", RosieTokens.INK_SECONDARY) {
                    val next = voices[(voices.indexOf(prof.voiceStyle).coerceAtLeast(0) + 1) % voices.size]
                    hub.setProfilePrefs(prof.name, prof.lang, next)
                })
                panel.addView(rowBtns)

                if (profiles.size > 1 && prof.role != VwpProtocol.ROLE_OWNER) {
                    panel.addView(RosieComponents.textAction(context, "Delete profile", RosieTokens.CORAL) {
                        expandedProfileName = null
                        hub.deleteProfile(prof.name)
                    })
                }
                contentBox.addView(panel)
            }
        }
    }
}
