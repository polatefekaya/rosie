package dev.rosie.android.ui

import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.data.VoiceProfileStore
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Unified Home & Identity workspace:
 *  - Smart Home: Simultaneous MQTT + Home Assistant device deck grouped by room, discovery, broker/HA config
 *  - Voice Profiles: Active recognized speaker (`VWP_MSG_SPEAKER_CTX`), profile editing, live mic enrollment
 */
class SmartHomeProfilesView(
    context: Context,
    private val hub: RosieSessionHub,
    private val hasMicPermission: () -> Boolean,
    private val requestMicPermission: () -> Unit,
) : LinearLayout(context) {

    private var showingVoices = false
    private var activeEnrollId: String? = null

    private val tabDevicesBtn: TextView
    private val tabVoicesBtn: TextView
    private val contentContainer: LinearLayout
    val enrollMascot: RosieMascotView

    init {
        orientation = VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        setPadding(
            RosieUiKit.dp(context, 16f),
            RosieUiKit.dp(context, 8f),
            RosieUiKit.dp(context, 16f),
            0,
        )

        enrollMascot = RosieMascotView(context).apply {
            radiusFraction = 0.38f
            haloAlpha = 0.30f
            layoutParams = LayoutParams(RosieUiKit.dp(context, 56f), RosieUiKit.dp(context, 56f)).apply {
                marginEnd = RosieUiKit.dp(context, 12f)
            }
        }

        // Segmented Switcher: Smart Home | Voices
        val segRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            setPadding(RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 20f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 12f)
            }
        }
        tabDevicesBtn = makeSegTab("Smart Home") {
            showingVoices = false
            render()
        }
        tabVoicesBtn = makeSegTab("Voice Profiles") {
            showingVoices = true
            render()
        }
        segRow.addView(tabDevicesBtn)
        segRow.addView(tabVoicesBtn)
        addView(segRow)

        val scroll = ScrollView(context).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        contentContainer = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(0, 0, 0, RosieUiKit.dp(context, 24f))
        }
        scroll.addView(contentContainer)
        addView(scroll)

        render()
    }

    private fun makeSegTab(label: String, onClick: () -> Unit): TextView = TextView(context).apply {
        text = label
        textSize = 13.5f
        gravity = Gravity.CENTER
        typeface = RosieUiKit.FONT_MEDIUM
        setPadding(0, RosieUiKit.dp(context, 8f), 0, RosieUiKit.dp(context, 8f))
        layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        setOnClickListener { onClick() }
    }

    fun feedAudio(frame: MascotAudioFrame) {
        enrollMascot.feedAudio(frame)
    }

    fun refreshTheme() {
        enrollMascot.setTheme(hub.cfg.palette)
        enrollMascot.setPersonalityName(hub.cfg.mascotPersonality)
        render()
    }

    fun render() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        tabDevicesBtn.setTextColor(if (!showingVoices) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
        tabDevicesBtn.background = if (!showingVoices) RosieUiKit.pillBg(context, accent, 16f) else null
        tabVoicesBtn.setTextColor(if (showingVoices) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
        tabVoicesBtn.background = if (showingVoices) RosieUiKit.pillBg(context, accent, 16f) else null

        (enrollMascot.parent as? ViewGroup)?.removeView(enrollMascot)
        contentContainer.removeAllViews()

        if (showingVoices) {
            renderVoices(accent)
        } else {
            renderSmartHome(accent)
        }
    }

    private fun renderSmartHome(accent: Int) {
        // Top action strip: Discover | + Device | Brokers
        val bar = LinearLayout(context).apply {
            orientation = HORIZONTAL
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 10f)
            }
        }
        bar.addView(RosieUiKit.actionPill(context, "Discover", accent) {
            hub.sendChatMessage("Discover smart home devices on MQTT and Home Assistant")
        }.apply {
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        })
        bar.addView(RosieUiKit.actionPill(context, "+ Device") { showAddDeviceDialog() }.apply {
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        })
        bar.addView(RosieUiKit.actionPill(context, "Bridges") { showIoTConfigDialog() }.apply {
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        contentContainer.addView(bar)

        // Bridge status whisper (simultaneous MQTT + HA)
        val mqttSummary = if (hub.cfg.iotMqttHost.isNotBlank()) "MQTT ${hub.cfg.iotMqttHost}" else "MQTT auto"
        val haSummary = if (hub.cfg.iotHaUrl.isNotBlank()) "HA linked" else "HA auto"
        contentContainer.addView(TextView(context).apply {
            text = "$mqttSummary  ·  $haSummary"
            textSize = 12f
            setTextColor(RosieUiKit.TEXT_MUTED)
            setPadding(RosieUiKit.dp(context, 4f), 0, 0, RosieUiKit.dp(context, 6f))
        })

        // Room-grouped devices
        val all = hub.smartHomeStore.list()
        val rooms = hub.smartHomeStore.rooms()
        for (room in rooms) {
            contentContainer.addView(RosieUiKit.sectionLabel(context, room))
            for (dev in all.filter { it.room == room }) {
                contentContainer.addView(buildDeviceRow(dev, accent))
            }
        }
    }

    private fun buildDeviceRow(dev: SmartHomeStore.Device, accent: Int): View {
        val row = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 8f)
            }
        }

        val info = LinearLayout(context).apply {
            orientation = VERTICAL
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        info.addView(TextView(context).apply {
            text = dev.name
            textSize = 14.5f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_PRIMARY)
        })
        val sub = buildString {
            append(dev.backend.badge)
            append(" · ")
            append(dev.kind.label)
            if (dev.detail.isNotBlank()) {
                append(" · ")
                append(dev.detail)
            }
        }
        info.addView(TextView(context).apply {
            text = sub
            textSize = 12f
            setTextColor(RosieUiKit.TEXT_MUTED)
            setPadding(0, RosieUiKit.dp(context, 2f), 0, 0)
        })

        val isActive = if (dev.kind == SmartHomeStore.Kind.LOCK) dev.locked else dev.isOn
        val btnText = when {
            dev.kind == SmartHomeStore.Kind.LOCK && dev.locked -> "Locked"
            dev.kind == SmartHomeStore.Kind.LOCK -> "Unlocked"
            dev.isOn -> "On"
            else -> "Off"
        }
        val btnColor = when {
            dev.kind == SmartHomeStore.Kind.LOCK && !dev.locked -> RosieUiKit.COLOR_AMBER
            isActive -> accent
            else -> null
        }

        val toggleBtn = RosieUiKit.actionPill(context, btnText, btnColor, filled = isActive && dev.kind != SmartHomeStore.Kind.LOCK) {
            val res = hub.smartHomeStore.toggleDevice(dev.id)
            if (res != null) {
                hub.sendChatMessage(res.second)
                render()
            }
        }

        row.addView(info)
        row.addView(toggleBtn)
        return row
    }

    private fun renderVoices(accent: Int) {
        val spk = hub.voiceProfileStore.activeSpeaker
        val enrolling = hub.micTarget == RosieSessionHub.MicTarget.ENROLL_VOICE

        // Active Recognized Speaker Card
        val hero = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 14f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 22f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 12f)
            }
        }
        enrollMascot.setState(if (enrolling) MascotState.LISTENING else MascotState.IDLE)
        enrollMascot.setPrivacyHalo(spk.halo)
        hero.addView(enrollMascot)

        val col = LinearLayout(context).apply {
            orientation = VERTICAL
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        col.addView(TextView(context).apply {
            text = spk.speakerName.ifBlank { "You" }
            textSize = 16f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_PRIMARY)
        })
        val coTxt = if (spk.isCoSpeaker) " · Co-speaker" else ""
        col.addView(TextView(context).apply {
            text = "${VwpProtocol.roleName(spk.role)} · ${VwpProtocol.haloName(spk.halo)} · ${spk.lang.uppercase()}$coTxt"
            textSize = 12.5f
            setTextColor(RosieUiKit.TEXT_SECONDARY)
            setPadding(0, RosieUiKit.dp(context, 2f), 0, 0)
        })
        hero.addView(col)
        contentContainer.addView(hero)

        // Header + Add Profile
        val header = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, RosieUiKit.dp(context, 4f), 0, RosieUiKit.dp(context, 8f))
        }
        header.addView(TextView(context).apply {
            text = "PROFILES"
            textSize = 11f
            letterSpacing = 0.12f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_MUTED)
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        header.addView(RosieUiKit.actionPill(context, "+ Add") { showProfileEditor(null) })
        contentContainer.addView(header)

        for (prof in hub.voiceProfileStore.list()) {
            val isRecThis = enrolling && activeEnrollId == prof.id
            val card = LinearLayout(context).apply {
                orientation = HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 12f))
                background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
                layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    bottomMargin = RosieUiKit.dp(context, 8f)
                }
            }
            val info = LinearLayout(context).apply {
                orientation = VERTICAL
                layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
                setOnClickListener { showProfileEditor(prof) }
            }
            info.addView(TextView(context).apply {
                text = prof.name
                textSize = 14.5f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(RosieUiKit.TEXT_PRIMARY)
            })
            info.addView(TextView(context).apply {
                text = "${VwpProtocol.roleName(prof.role)} · ${prof.lang.uppercase()} · ${prof.voiceStyle} · ${prof.enrolledSamples} samples"
                textSize = 12f
                setTextColor(RosieUiKit.TEXT_MUTED)
                setPadding(0, RosieUiKit.dp(context, 2f), 0, 0)
            })

            val enrollBtn = RosieUiKit.actionPill(
                context,
                if (isRecThis) "Save" else "Enroll",
                if (isRecThis) RosieUiKit.COLOR_CORAL else accent,
                filled = isRecThis,
            ) {
                if (isRecThis) {
                    activeEnrollId = null
                    hub.stopMicCapture(cancel = false)
                    render()
                } else {
                    if (!hasMicPermission()) {
                        requestMicPermission()
                    } else {
                        activeEnrollId = prof.id
                        hub.startVoiceEnrollment(prof.id)
                        render()
                    }
                }
            }
            card.addView(info)
            card.addView(enrollBtn)
            contentContainer.addView(card)
        }
    }

    private fun showAddDeviceDialog() {
        val wrap = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(RosieUiKit.dp(context, 18f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 18f), 0)
        }
        val nameIn = EditText(context).apply { hint = "Device name (e.g. Studio Lamp)" }
        val roomIn = EditText(context).apply { hint = "Room (e.g. Studio)" }
        var kind = SmartHomeStore.Kind.LIGHT
        var backend = SmartHomeStore.Backend.HA
        val kindBtn = RosieUiKit.actionPill(context, "Type: Light") {}
        kindBtn.setOnClickListener {
            val all = SmartHomeStore.Kind.entries
            kind = all[(all.indexOf(kind) + 1) % all.size]
            kindBtn.text = "Type: ${kind.label}"
        }
        val backendBtn = RosieUiKit.actionPill(context, "Bridge: HA") {}
        backendBtn.setOnClickListener {
            backend = if (backend == SmartHomeStore.Backend.HA) SmartHomeStore.Backend.MQTT else SmartHomeStore.Backend.HA
            backendBtn.text = "Bridge: ${backend.badge}"
        }
        wrap.addView(nameIn)
        wrap.addView(roomIn)
        wrap.addView(kindBtn.apply {
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = RosieUiKit.dp(context, 8f)
            }
        })
        wrap.addView(backendBtn.apply {
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = RosieUiKit.dp(context, 8f)
            }
        })

        AlertDialog.Builder(context)
            .setTitle("Add Device")
            .setView(wrap)
            .setPositiveButton("Add") { _, _ ->
                val n = nameIn.text.toString().trim()
                if (n.isNotEmpty()) {
                    hub.smartHomeStore.addDevice(n, roomIn.text.toString(), kind, backend)
                    render()
                }
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showIoTConfigDialog() {
        val wrap = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(RosieUiKit.dp(context, 18f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 18f), 0)
        }
        val mqttHost = EditText(context).apply {
            hint = "MQTT Broker Host"
            setText(hub.cfg.iotMqttHost)
        }
        val mqttPort = EditText(context).apply {
            hint = "MQTT Port (1883)"
            inputType = InputType.TYPE_CLASS_NUMBER
            setText(hub.cfg.iotMqttPort.toString())
        }
        val haUrl = EditText(context).apply {
            hint = "Home Assistant URL"
            setText(hub.cfg.iotHaUrl)
        }
        val haTok = EditText(context).apply {
            hint = "Home Assistant Token"
            setText(hub.cfg.iotHaToken)
        }
        wrap.addView(mqttHost)
        wrap.addView(mqttPort)
        wrap.addView(haUrl)
        wrap.addView(haTok)

        AlertDialog.Builder(context)
            .setTitle("Smart Home Bridges")
            .setView(wrap)
            .setPositiveButton("Save") { _, _ ->
                hub.updateConfig({
                    it.copy(
                        iotMqttHost = mqttHost.text.toString().trim(),
                        iotMqttPort = mqttPort.text.toString().toIntOrNull()?.coerceIn(1, 65535) ?: 1883,
                        iotHaUrl = haUrl.text.toString().trim(),
                        iotHaToken = haTok.text.toString().trim(),
                    )
                })
                render()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showProfileEditor(existing: VoiceProfileStore.VoiceProfile?) {
        val wrap = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(RosieUiKit.dp(context, 18f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 18f), 0)
        }
        val nameIn = EditText(context).apply {
            hint = "Name"
            setText(existing?.name ?: "")
        }
        val langIn = EditText(context).apply {
            hint = "Language (en / tr)"
            setText(existing?.lang ?: hub.cfg.lang)
        }
        val voices = arrayOf("F1", "F2", "F3", "M1", "M2")
        var role = existing?.role ?: VwpProtocol.ROLE_TRUSTED
        var voice = existing?.voiceStyle ?: "F1"

        val roleBtn = RosieUiKit.actionPill(context, "Role: ${VwpProtocol.roleName(role)}") {}
        roleBtn.setOnClickListener {
            role = (role + 1) % 4
            roleBtn.text = "Role: ${VwpProtocol.roleName(role)}"
        }
        val voiceBtn = RosieUiKit.actionPill(context, "Voice: $voice") {}
        voiceBtn.setOnClickListener {
            voice = voices[(voices.indexOf(voice).coerceAtLeast(0) + 1) % voices.size]
            voiceBtn.text = "Voice: $voice"
        }

        wrap.addView(nameIn)
        wrap.addView(langIn)
        wrap.addView(roleBtn.apply {
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = RosieUiKit.dp(context, 8f)
            }
        })
        wrap.addView(voiceBtn.apply {
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = RosieUiKit.dp(context, 8f)
            }
        })

        val dlg = AlertDialog.Builder(context)
            .setTitle(if (existing == null) "New Profile" else "Edit Profile")
            .setView(wrap)
            .setPositiveButton("Save") { _, _ ->
                val name = nameIn.text.toString().trim()
                if (name.isNotEmpty()) {
                    hub.voiceProfileStore.upsert(
                        VoiceProfileStore.VoiceProfile(
                            id = existing?.id ?: "",
                            name = name,
                            role = role,
                            lang = langIn.text.toString().trim().ifBlank { "en" },
                            voiceStyle = voice,
                            enrolledSamples = existing?.enrolledSamples ?: 0,
                            lastSeenMs = existing?.lastSeenMs ?: 0L,
                        )
                    )
                    render()
                }
            }
            .setNegativeButton("Cancel", null)
        if (existing != null) {
            dlg.setNeutralButton("Delete") { _, _ ->
                hub.voiceProfileStore.delete(existing.id)
                render()
            }
        }
        dlg.show()
    }
}
