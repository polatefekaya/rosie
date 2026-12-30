package dev.rosie.android.ui.screens

import android.content.Intent
import android.graphics.Color as AndroidColor
import android.provider.Settings
import android.view.inputmethod.InputMethodManager
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.ModelStudioTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosiePalettes
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieContinuousSlider
import dev.rosie.android.ui.components.RosieDetentSlider
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieMascotHost
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieResponsiveFrame
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSegmentedPill
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.components.RosieToggleRow
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieType

// ==================== 1. Settings Hub (Gemini / ChatGPT Grouped List) ====================

@Composable
fun SettingsHubScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val serverValue = when {
        state.connected -> "${state.rttMs.toInt()} ms"
        state.cfg.isConfigured -> "Offline"
        else -> "Not paired"
    }
    val bridgeValue = buildList {
        if (state.iotBridge.mqttEnabled) add("MQTT")
        if (state.iotBridge.haEnabled) add("HA")
    }.joinToString(" + ").ifBlank { "Off" }

    val polishLabel = when (state.cfg.cleanupMode) {
        VwpProtocol.CLEANUP_OFF -> "Raw"
        VwpProtocol.CLEANUP_MINIMAL -> "Minimal"
        VwpProtocol.CLEANUP_FAITHFUL -> "Faithful"
        else -> "Polished"
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Settings",
            onBack = onBack,
            backIcon = RosieIconId.CLOSE,
        )

        RosieResponsiveFrame(maxWidth = RosieDimens.MaxSettingsWidth, modifier = Modifier.weight(1f)) {
            LazyColumn(
                contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(20.dp),
                modifier = Modifier.fillMaxSize(),
            ) {
            item(key = "sec_connection") {
                RosieGroupedSection(title = "Connection") {
                    RosieSettingsRow(
                        title = "Desktop server",
                        subtitle = state.cfg.host.ifBlank { "Pair via QR code or rosie:// link" },
                        value = serverValue,
                        leadingIcon = RosieIconId.SERVER,
                        leadingTint = if (state.connected) c.sage else c.inkSecondary,
                        statusDotColor = if (state.connected) c.sage else if (state.cfg.isConfigured) c.coral else c.inkMuted,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsServer) },
                    )
                    RosieRowDivider(startIndent = 50.dp)
                    RosieSettingsRow(
                        title = "Smart Home bridges",
                        subtitle = "MQTT & Home Assistant",
                        value = bridgeValue,
                        leadingIcon = RosieIconId.PLUG,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SmartHomeBridges) },
                    )
                }
            }

            item(key = "sec_intelligence") {
                RosieGroupedSection(title = "Intelligence") {
                    RosieSettingsRow(
                        title = "Model Studio",
                        subtitle = "Role bindings, models, controls & providers",
                        value = state.activeChatModel?.displayName ?: "${state.modelRegistry.models.size} models",
                        leadingIcon = RosieIconId.BRAIN,
                        leadingTint = c.accent,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsModelStudio(ModelStudioTab.BINDINGS)) },
                    )
                }
            }

            item(key = "sec_experience") {
                RosieGroupedSection(title = "Experience") {
                    RosieSettingsRow(
                        title = "Appearance & Mascot",
                        value = RosiePalettes.labelFor(state.cfg.palette),
                        leadingIcon = RosieIconId.PALETTE,
                        leadingTint = c.accentPrimaryRaw,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsAppearance) },
                    )
                    RosieRowDivider(startIndent = 50.dp)
                    RosieSettingsRow(
                        title = "Voice & Speech",
                        value = "${state.cfg.ttsVoice} · ${RosieTokens.languageLabel(state.cfg.lang)}",
                        leadingIcon = RosieIconId.VOICE_WAVES,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsVoice) },
                    )
                    RosieRowDivider(startIndent = 50.dp)
                    RosieSettingsRow(
                        title = "Voice Keyboard IME",
                        value = polishLabel,
                        leadingIcon = RosieIconId.KEYBOARD,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsKeyboard) },
                    )
                    RosieRowDivider(startIndent = 50.dp)
                    RosieToggleRow(
                        title = "Live Stream Debug HUD",
                        subtitle = "Show click-through FPS, Enc/Net/Dec latency, bitrate, FEC & drop telemetry",
                        checked = state.cfg.liveDebugHud,
                        onCheckedChange = { enabled ->
                            controller.hub.updateConfig { it.copy(liveDebugHud = enabled) }
                        },
                    )
                }
            }

            item(key = "sec_privacy") {
                RosieGroupedSection(title = "Privacy & Safety") {
                    RosieSettingsRow(
                        title = "Privacy & Panic Lock",
                        value = if (state.cfg.incognito) "Incognito" else "Standard",
                        leadingIcon = RosieIconId.SHIELD,
                        leadingTint = if (state.cfg.incognito) c.incognito else c.inkSecondary,
                        showChevron = true,
                        onClick = { controller.push(RosieRoute.SettingsPrivacy) },
                    )
                }
            }
            }
        }
    }
}

// ==================== 2. Desktop Server & Pairing Sub-Screen ====================

@Composable
fun ServerSettingsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onScanQr: () -> Unit,
    onPasteLink: (String) -> Unit,
    onRunProbe: () -> Unit,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var host by remember(state.cfg.host) { mutableStateOf(state.cfg.host) }
    var port by remember(state.cfg.port) { mutableStateOf(state.cfg.port.toString()) }
    var token by remember(state.cfg.token) { mutableStateOf(state.cfg.token) }
    var pin by remember(state.cfg.certPin) { mutableStateOf(state.cfg.certPin) }
    var showPasteDialog by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Desktop server",
            subtitle = if (state.connected) "Connected · TLS 1.3 · ${state.rttMs.toInt()} ms" else state.lastError ?: "Not connected",
            onBack = onBack,
        )

        Column(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            if (state.connected) {
                RosieGroupedSection(title = "Active capabilities") {
                    @OptIn(ExperimentalLayoutApi::class)
                    FlowRow(
                        modifier = Modifier.padding(16.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieBadge(text = "TLS 1.3 · PQ-E2EE", tint = c.sage, background = c.sage.copy(alpha = 0.14f))
                        if (state.supportsLiveScreen) {
                            RosieBadge(text = "Live Screen VWP1.4", tint = c.accent, background = c.accentSoft)
                        }
                        if (state.hello?.hasExtCap(VwpProtocol.EXT_CAP_AV1) == true) {
                            RosieBadge(text = "AV1 HW", tint = c.sage, background = c.sage.copy(alpha = 0.14f))
                        }
                        if (state.hello?.hasExtCap(VwpProtocol.EXT_CAP_HEVC) == true) {
                            RosieBadge(text = "H.265 HW", tint = c.sage, background = c.sage.copy(alpha = 0.14f))
                        }
                        if (state.hello?.hasExtCap(VwpProtocol.EXT_CAP_H264) == true) {
                            RosieBadge(text = "H.264 HW")
                        }
                        if (state.supportsUdpMedia) {
                            RosieBadge(text = "AEAD-UDP", tint = c.accent, background = c.accentSoft)
                        }
                        if (state.supportsDesktopAudio) {
                            RosieBadge(text = "Desktop Audio")
                        }
                        if (state.supportsClipboard) {
                            RosieBadge(text = "Clipboard Sync")
                        }
                        if (state.supportsRemoteInput) {
                            RosieBadge(text = "Remote Input", tint = c.accent, background = c.accentSoft)
                        }
                        if (state.hello?.hasCap(VwpProtocol.CAP_AGENT) == true) {
                            RosieBadge(text = "Desktop Agent")
                        }
                        if (state.hello?.hasCap(VwpProtocol.CAP_TTS) == true) {
                            RosieBadge(text = "Neural TTS")
                        }
                    }
                }
            }

            RosieGroupedSection(title = "Quick pair") {
                RosieSettingsRow(
                    title = "Scan desktop QR code",
                    subtitle = "Open Rosie Settings -> Companion App on desktop",
                    leadingIcon = RosieIconId.QR_CODE,
                    leadingTint = c.accent,
                    showChevron = true,
                    onClick = onScanQr,
                )
                RosieRowDivider(startIndent = 50.dp)
                RosieSettingsRow(
                    title = "Paste rosie:// pairing link",
                    subtitle = "Works over LAN, Tailscale, or WireGuard",
                    leadingIcon = RosieIconId.LINK,
                    showChevron = true,
                    onClick = { showPasteDialog = true },
                )
            }

            RosieGroupedSection(title = "Manual connection") {
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    RosieTextField(value = host, onValueChange = { host = it }, label = "Host / Tailscale IP", placeholder = "192.168.1.10")
                    RosieTextField(value = port, onValueChange = { port = it }, label = "Port", placeholder = "7878", keyboardType = KeyboardType.Number)
                    RosieTextField(value = token, onValueChange = { token = it }, label = "Auth token", isPassword = true)
                    RosieTextField(value = pin, onValueChange = { pin = it }, label = "TLS SHA-256 pin (optional)", placeholder = "Hex fingerprint")
                    Spacer(Modifier.height(4.dp))
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        horizontalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        RosieSecondaryButton(
                            text = "Probe",
                            icon = RosieIconId.REFRESH,
                            onClick = onRunProbe,
                            modifier = Modifier.weight(1f),
                        )
                        RosiePrimaryButton(
                            text = "Save & connect",
                            onClick = {
                                controller.hub.updateConfig(reconnect = true) {
                                    it.copy(
                                        host = host.trim(),
                                        port = port.toIntOrNull()?.coerceIn(1, 65535) ?: 7878,
                                        token = token.trim(),
                                        certPin = pin.trim(),
                                    )
                                }
                                onRunProbe()
                            },
                            modifier = Modifier.weight(1.3f),
                        )
                    }
                }
            }

            RosieGroupedSection(title = "Audio transport") {
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    Text(text = "Streaming codec", style = RosieType.Subtitle, color = c.inkSecondary)
                    val codecs = listOf("auto" to "Auto", "pcm16" to "PCM16 (LAN)", "opus" to "Opus (WAN)")
                    Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                        codecs.forEach { (k, label) ->
                            RosieChip(
                                text = label,
                                selected = state.cfg.codecPref.equals(k, true),
                                onClick = { controller.hub.updateConfig { it.copy(codecPref = k) } },
                            )
                        }
                    }
                }
            }
        }
    }

    if (showPasteDialog) {
        var uriText by remember { mutableStateOf("") }
        RosieModalDialog(
            title = "Paste pairing link",
            subtitle = "Works over LAN, Tailscale, or WireGuard",
            onDismiss = { showPasteDialog = false },
            footer = {
                RosieSecondaryButton(text = "Cancel", onClick = { showPasteDialog = false })
                RosiePrimaryButton(
                    text = "Pair",
                    enabled = uriText.trim().startsWith("rosie://", true),
                    onClick = {
                        onPasteLink(uriText.trim())
                        showPasteDialog = false
                    },
                )
            },
        ) {
            RosieTextField(
                value = uriText,
                onValueChange = { uriText = it },
                placeholder = "rosie://host:7878?t=…&fp=…",
                singleLine = false,
            )
        }
    }
}

// ==================== 3. Appearance, Mascot & 3-Color Custom Theme Studio ====================

private val PREVIEW_STATES = listOf(
    MascotState.IDLE to "Idle · breathing",
    MascotState.LISTENING to "Listening · 5-band audio",
    MascotState.POLISHING to "Thinking · petal flow",
    MascotState.SENT to "Done · joyful bounce",
    MascotState.PAUSED to "Paused · drowsy",
    MascotState.ALERT to "Alert · attention",
)

@Composable
fun AppearanceScreen(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var previewIdx by remember { mutableIntStateOf(0) }
    var customSlot by remember { mutableIntStateOf(0) }

    val activeCustomInt = when (customSlot) {
        0 -> state.cfg.customColor0
        1 -> state.cfg.customColor1
        else -> state.cfg.customColor2
    }
    val initialHsv = remember(customSlot, activeCustomInt) {
        FloatArray(3).also { AndroidColor.colorToHSV(activeCustomInt, it) }
    }
    var hue by remember(customSlot, activeCustomInt) { mutableFloatStateOf(initialHsv[0]) }
    var sat by remember(customSlot, activeCustomInt) { mutableFloatStateOf(initialHsv[1]) }
    var value by remember(customSlot, activeCustomInt) { mutableFloatStateOf(initialHsv[2]) }

    fun applyCustomHsv(h: Float, s: Float, v: Float) {
        val rgb = AndroidColor.HSVToColor(floatArrayOf(h.coerceIn(0f, 360f), s.coerceIn(0.12f, 1f), v.coerceIn(0.30f, 1f)))
        controller.hub.updateConfig { cfg ->
            when (customSlot) {
                0 -> cfg.copy(palette = "custom", customColor0 = rgb)
                1 -> cfg.copy(palette = "custom", customColor1 = rgb)
                else -> cfg.copy(palette = "custom", customColor2 = rgb)
            }
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(title = "Appearance & Mascot", onBack = onBack)

        Column(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            // Interactive Wild Rose Hero Stage (borderless on pure obsidian — zero card-box!)
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(vertical = 8.dp, horizontal = 16.dp),
                horizontalAlignment = Alignment.CenterHorizontally,
            ) {
                RosieMascotHost(
                    state = PREVIEW_STATES[previewIdx].first,
                    paletteName = state.cfg.palette,
                    personality = state.cfg.mascotPersonality,
                    colorMode = state.cfg.mascotColorMode,
                    privacyHalo = VwpProtocol.HALO_OWNER,
                    drawHalo = false,
                    radiusFraction = 0.41f,
                    active = isScreenActive,
                    onTap = { previewIdx = (previewIdx + 1) % PREVIEW_STATES.size },
                    modifier = Modifier.size(124.dp),
                )
                Spacer(Modifier.height(8.dp))
                Text(
                    text = PREVIEW_STATES[previewIdx].second,
                    style = RosieType.Subtitle,
                    color = c.inkSecondary,
                )
                Text(
                    text = "Tap Rosie to preview animations",
                    style = RosieType.Caption,
                    color = c.inkMuted,
                )
            }

            // Theme Swatches (borderless tonal pills)
            RosieGroupedSection(title = "Color theme") {
                Column(
                    modifier = Modifier.padding(14.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    RosiePalettes.NAMES.toList().chunked(3).forEach { rowNames ->
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            rowNames.forEach { name ->
                                val selected = state.cfg.palette.equals(name, true)
                                val cols = RosiePalettes.colors(name)
                                Surface(
                                    onClick = { controller.hub.updateConfig { it.copy(palette = name) } },
                                    shape = RoundedCornerShape(14.dp),
                                    color = if (selected) Color(cols[0]).copy(alpha = 0.18f) else c.composer,
                                    modifier = Modifier.weight(1f),
                                ) {
                                    Column(
                                        modifier = Modifier.padding(vertical = 12.dp, horizontal = 8.dp),
                                        horizontalAlignment = Alignment.CenterHorizontally,
                                        verticalArrangement = Arrangement.spacedBy(7.dp),
                                    ) {
                                        Row(horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                                            cols.forEach { colInt ->
                                                Box(
                                                    modifier = Modifier
                                                        .size(12.dp)
                                                        .clip(CircleShape)
                                                        .background(Color(colInt)),
                                                )
                                            }
                                        }
                                        Text(
                                            text = RosiePalettes.labelFor(name),
                                            style = RosieType.Caption,
                                            color = if (selected) c.inkPrimary else c.inkSecondary,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }

            // Full 3-Color Custom Theme Studio (shown when Custom is active)
            if (state.cfg.palette.equals("custom", true)) {
                RosieGroupedSection(
                    title = "Custom 3-color studio",
                    footer = "Customize Start, Mid, and Glow hues — mirrors desktop Rosie's 3-color ambient wash.",
                ) {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            val slots = listOf(
                                Triple(0, "Start", state.cfg.customColor0),
                                Triple(1, "Mid", state.cfg.customColor1),
                                Triple(2, "Glow", state.cfg.customColor2),
                            )
                            slots.forEach { (idx, label, colInt) ->
                                val active = customSlot == idx
                                Row(
                                    modifier = Modifier
                                        .weight(1f)
                                        .clip(RoundedCornerShape(12.dp))
                                        .background(if (active) c.accentSoft else c.composer)
                                        .clickable { customSlot = idx }
                                        .padding(horizontal = 10.dp, vertical = 10.dp),
                                    verticalAlignment = Alignment.CenterVertically,
                                    horizontalArrangement = Arrangement.Center,
                                ) {
                                    Box(
                                        modifier = Modifier
                                            .size(14.dp)
                                            .clip(CircleShape)
                                            .background(Color(colInt)),
                                    )
                                    Spacer(Modifier.width(7.dp))
                                    Text(text = label, style = RosieType.Caption, color = c.inkPrimary)
                                }
                            }
                        }

                        ColorSliderRow("Hue", "${hue.toInt()}°", hue, 0f..360f) {
                            hue = it; applyCustomHsv(hue, sat, value)
                        }
                        ColorSliderRow("Saturation", "${(sat * 100).toInt()}%", sat, 0.12f..1f) {
                            sat = it; applyCustomHsv(hue, sat, value)
                        }
                        ColorSliderRow("Brightness", "${(value * 100).toInt()}%", value, 0.30f..1f) {
                            value = it; applyCustomHsv(hue, sat, value)
                        }
                    }
                }
            }

            // Mascot Style & Ambient Glow
            RosieGroupedSection(title = "Mascot & atmosphere") {
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(14.dp),
                ) {
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.SpaceBetween,
                    ) {
                        Text(text = "Personality", style = RosieType.RowTitle, color = c.inkPrimary)
                        RosieSegmentedPill(
                            labels = listOf("Playful", "Calm"),
                            selectedIndex = if (state.cfg.mascotPersonality.equals("calm", true)) 1 else 0,
                            onSelect = { idx ->
                                controller.hub.updateConfig {
                                    it.copy(mascotPersonality = if (idx == 1) "calm" else "playful")
                                }
                            },
                        )
                    }

                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(text = "Mascot color", style = RosieType.RowTitle, color = c.inkPrimary)
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            listOf("theme" to "Follow theme", "rose" to "Wild Rose", "ink" to "Chalk ink").forEach { (k, label) ->
                                RosieChip(
                                    text = label,
                                    selected = state.cfg.mascotColorMode.equals(k, true),
                                    onClick = { controller.hub.updateConfig { it.copy(mascotColorMode = k) } },
                                )
                            }
                        }
                    }

                    ColorSliderRow(
                        label = "Ambient edge glow",
                        valueText = if (state.cfg.glowIntensity < 0.05f) "Off" else "${(state.cfg.glowIntensity * 100).toInt()}%",
                        value = state.cfg.glowIntensity,
                        range = 0f..1.5f,
                    ) { v ->
                        controller.hub.updateConfig { it.copy(glowIntensity = v) }
                    }

                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Text(text = "Motion & transitions", style = RosieType.RowTitle, color = c.inkPrimary)
                        val motionKeys = listOf("system", "full", "reduced")
                        val motionIdx = motionKeys.indexOf(state.cfg.motionMode.lowercase()).coerceAtLeast(0)
                        RosieSegmentedPill(
                            labels = listOf("System", "Smooth", "Reduced"),
                            selectedIndex = motionIdx,
                            fillWidth = true,
                            onSelect = { idx ->
                                controller.hub.updateConfig { it.copy(motionMode = motionKeys[idx]) }
                            },
                        )
                        Text(
                            text = when (state.cfg.motionMode.lowercase()) {
                                "reduced" -> "Disables page slides and scaling for calm instant transitions."
                                "full" -> "Always enables human-paced page transitions and Live blending."
                                else -> "Follows your Android accessibility “Remove animations” setting."
                            },
                            style = RosieType.Caption,
                            color = c.inkMuted,
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun ColorSliderRow(
    label: String,
    valueText: String,
    value: Float,
    range: ClosedFloatingPointRange<Float>,
    onChange: (Float) -> Unit,
) {
    RosieContinuousSlider(
        label = label,
        valueText = valueText,
        value = value,
        range = range,
        onValueChange = onChange,
    )
}

// ==================== 4. Voice & Speech Sub-Screen ====================

@OptIn(ExperimentalLayoutApi::class)
@Composable
fun VoiceSettingsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(title = "Voice & Speech", onBack = onBack)

        Column(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            RosieGroupedSection(title = "Phone playback") {
                RosieToggleRow(
                    title = "Spoken replies on phone",
                    subtitle = "Play Supertonic TTS replies through your phone speaker or earbuds",
                    checked = state.cfg.ttsEnabled,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(ttsEnabled = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Hands-free auto-send",
                    subtitle = "Automatically send when you finish speaking",
                    checked = state.cfg.autoSendVoice,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(autoSendVoice = on) } },
                )
                RosieRowDivider()
                RosieSettingsRow(
                    title = "Test phone voice",
                    leadingIcon = RosieIconId.VOLUME_ON,
                    leadingTint = c.accent,
                    onClick = { controller.hub.testVoiceOnPhone() },
                )
            }

            RosieGroupedSection(title = "Voice style & pace") {
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(14.dp),
                ) {
                    FlowRow(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        listOf("F1", "F2", "F3", "F4", "F5", "M1", "M2", "M3", "M4", "M5").forEach { v ->
                            RosieChip(
                                text = v,
                                selected = state.cfg.ttsVoice.equals(v, true),
                                onClick = {
                                    controller.hub.updateConfig { it.copy(ttsVoice = v) }
                                    controller.hub.updateServerSetting("tts_voice", v)
                                },
                            )
                        }
                    }
                    ColorSliderRow(
                        label = "Speech pace",
                        valueText = String.format("%.2f×", state.cfg.ttsSpeed),
                        value = state.cfg.ttsSpeed,
                        range = 0.75f..1.50f,
                    ) { spd ->
                        controller.hub.updateConfig { it.copy(ttsSpeed = spd) }
                    }
                }
            }

            RosieGroupedSection(title = "Language & desktop wake") {
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    Text(text = "Spoken language", style = RosieType.Subtitle, color = c.inkSecondary)
                    FlowRow(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        listOf("en", "tr", "de", "fr", "es", "ja", "ko", "auto").forEach { code ->
                            RosieChip(
                                text = RosieTokens.languageLabel(code),
                                selected = state.cfg.lang.equals(code, true),
                                onClick = { controller.hub.syncLanguageToServer(code) },
                            )
                        }
                    }
                }
                RosieRowDivider()
                RosieToggleRow(
                    title = "Desktop \"Hey Rosie\" wake word",
                    subtitle = "Syncs with your desktop daemon",
                    checked = state.serverSettings.wakeEnabled,
                    onCheckedChange = { on ->
                        controller.hub.updateServerSetting("wake", if (on) "1" else "0")
                    },
                )
            }
        }
    }
}

// ==================== 5. Voice Keyboard IME Sub-Screen ====================

@Composable
fun KeyboardSettingsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    hasMicPermission: Boolean,
    onRequestMic: () -> Unit,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val ctx = LocalContext.current

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(title = "Voice Keyboard IME", onBack = onBack)

        Column(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            RosieGroupedSection(title = "Android setup") {
                RosieSettingsRow(
                    title = "Microphone permission",
                    value = if (hasMicPermission) "Granted" else "Required",
                    leadingIcon = RosieIconId.MIC,
                    leadingTint = if (hasMicPermission) c.sage else c.amber,
                    statusDotColor = if (hasMicPermission) c.sage else c.amber,
                    onClick = if (!hasMicPermission) onRequestMic else null,
                )
                RosieRowDivider(startIndent = 50.dp)
                RosieSettingsRow(
                    title = "Enable Rosie Voice Keyboard",
                    subtitle = "Opens Android Input Method settings",
                    leadingIcon = RosieIconId.KEYBOARD,
                    showChevron = true,
                    onClick = {
                        try {
                            ctx.startActivity(Intent(Settings.ACTION_INPUT_METHOD_SETTINGS))
                        } catch (_: Throwable) {
                        }
                    },
                )
                RosieRowDivider(startIndent = 50.dp)
                RosieSettingsRow(
                    title = "Switch active keyboard",
                    leadingIcon = RosieIconId.REFRESH,
                    showChevron = true,
                    onClick = {
                        val imm = ctx.getSystemService(android.content.Context.INPUT_METHOD_SERVICE) as? InputMethodManager
                        imm?.showInputMethodPicker()
                    },
                )
            }

            RosieGroupedSection(title = "Dictation polish") {
                val modes = listOf(
                    VwpProtocol.CLEANUP_OFF,
                    VwpProtocol.CLEANUP_MINIMAL,
                    VwpProtocol.CLEANUP_FAITHFUL,
                    VwpProtocol.CLEANUP_POLISHED,
                )
                val labels = listOf("Raw", "Minimal", "Faithful", "Polished")
                val curIdx = modes.indexOf(state.cfg.cleanupMode).coerceAtLeast(0)
                Box(modifier = Modifier.padding(16.dp)) {
                    RosieDetentSlider(
                        label = "Cleanup level",
                        options = labels,
                        selectedIndex = curIdx,
                        onSelectIndex = { idx ->
                            controller.hub.updateConfig { it.copy(cleanupMode = modes[idx]) }
                        },
                    )
                }
            }

            RosieGroupedSection(title = "Typing behavior") {
                RosieToggleRow(
                    title = "Live preview words",
                    checked = state.cfg.previewEnabled,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(previewEnabled = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Voice editing commands",
                    subtitle = "e.g. \"scratch that\", \"new paragraph\"",
                    checked = state.cfg.commandsEnabled,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(commandsEnabled = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Trailing \"send it\" submits",
                    checked = state.cfg.trailingSend,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(trailingSend = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Insert trailing space",
                    checked = state.cfg.trailingSpace,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(trailingSpace = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Hold-to-talk mode",
                    checked = state.cfg.holdToTalk,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(holdToTalk = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Auto-listen when keyboard opens",
                    checked = state.cfg.autoListen,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(autoListen = on) } },
                )
                RosieRowDivider()
                RosieToggleRow(
                    title = "Tactile haptics",
                    checked = state.cfg.haptics,
                    onCheckedChange = { on -> controller.hub.updateConfig { it.copy(haptics = on) } },
                )
            }
        }
    }
}

// ==================== 6. Privacy & Panic Lock Sub-Screen ====================

@Composable
fun PrivacySettingsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var showPanicConfirm by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(title = "Privacy & Safety", onBack = onBack)

        Column(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            RosieGroupedSection(title = "Session privacy") {
                RosieToggleRow(
                    title = "Incognito mode",
                    subtitle = "No disk persistence, no memory writes, violet privacy halo",
                    leadingIcon = RosieIconId.INCOGNITO,
                    leadingTint = c.incognito,
                    activeColor = c.incognito,
                    checked = state.cfg.incognito,
                    onCheckedChange = { on ->
                        controller.hub.updateConfig { it.copy(incognito = on) }
                        controller.hub.updateServerSetting("incognito", if (on) "1" else "0")
                    },
                )
                RosieRowDivider(startIndent = 50.dp)
                RosieToggleRow(
                    title = "Encrypt new vault files at rest",
                    subtitle = "Off by default so files stay plain on your server disk; turn on for AES-256-GCM encryption",
                    leadingIcon = RosieIconId.LOCK,
                    leadingTint = c.accent,
                    checked = state.serverSettings.vaultEncryptDefault,
                    onCheckedChange = { on ->
                        controller.hub.setVaultEncryptDefault(on)
                        controller.showToast(if (on) "New vault uploads will be encrypted" else "New vault uploads stored plain")
                    },
                )
                RosieRowDivider(startIndent = 50.dp)
                RosieSettingsRow(
                    title = "Voice profiles & speaker RBAC",
                    value = state.activeSpeaker.speakerName.ifBlank { "Manage" },
                    leadingIcon = RosieIconId.PROFILES,
                    showChevron = true,
                    onClick = { controller.push(RosieRoute.Profiles) },
                )
            }

            val dbs = state.dbStats
            RosieGroupedSection(
                title = "Unified SQLite database",
                footer = "All Drop-Vault metadata, Meetings, Chats, Memory, History, Profiles, and Smart Home state live in one ACID WAL database on your Rosie server.",
            ) {
                val dbHealth = when {
                    !state.connected -> "Offline"
                    dbs.healthy -> "Healthy · WAL v${dbs.schemaVersion}"
                    dbs.schemaVersion > 0 -> "Schema v${dbs.schemaVersion}"
                    else -> "Syncing…"
                }
                val dbSummary = "${dbs.vaultFiles} files · ${dbs.meetings} meetings · ${dbs.memoryFacts} memories · ${dbs.chatMessages} msgs · ${dbs.historyEntries} dictations"
                RosieSettingsRow(
                    title = "rosie.sqlite",
                    subtitle = dbSummary,
                    value = dbHealth,
                    leadingIcon = RosieIconId.SERVER,
                    leadingTint = if (state.connected && dbs.healthy) c.sage else c.inkMuted,
                    statusDotColor = if (state.connected && dbs.healthy) c.sage else null,
                    onClick = {
                        controller.hub.reconcileVault()
                        controller.showToast("Database verified & synced")
                    },
                )
            }

            RosieGroupedSection(
                title = "Emergency",
                footer = "Panic Lock immediately stops any running desktop agent, ends active chat sessions, and enables incognito lock.",
            ) {
                RosieSettingsRow(
                    title = "Activate Panic Lock",
                    subtitle = "Immediately halt desktop tasks and lock session",
                    leadingIcon = RosieIconId.LOCK,
                    leadingTint = c.coral,
                    titleColor = c.coral,
                    onClick = { showPanicConfirm = true },
                )
            }
        }
    }

    if (showPanicConfirm) {
        RosieModalDialog(
            title = "Activate Panic Lock?",
            titleColor = c.coral,
            onDismiss = { showPanicConfirm = false },
            footer = {
                RosieSecondaryButton(text = "Cancel", onClick = { showPanicConfirm = false })
                RosiePrimaryButton(
                    text = "Lock now",
                    containerColor = c.coral,
                    contentColor = Color.White,
                    onClick = {
                        controller.hub.triggerPanicLock()
                        showPanicConfirm = false
                    },
                )
            },
        ) {
            Text(
                text = "This stops active desktop agent work, closes live sessions, and switches both phone and desktop to locked incognito mode.",
                style = RosieType.Subtitle,
                color = c.inkSecondary,
            )
        }
    }
}
