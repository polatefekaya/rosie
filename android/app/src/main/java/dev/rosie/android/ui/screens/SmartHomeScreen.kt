package dev.rosie.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.data.SmartHomeStore
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieSwitch
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.components.RosieToggleRow
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieType

/**
 * Smart Home workspace — room-grouped real devices across simultaneous MQTT & Home Assistant bridges.
 */
@Composable
fun SmartHomeScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var showAddDialog by remember { mutableStateOf(false) }
    var inspectDevice by remember { mutableStateOf<SmartHomeStore.Device?>(null) }

    val rooms = remember(state.iotDevices) {
        state.iotDevices.groupBy { it.room.ifBlank { "Home" } }
    }
    val bridgeSummary = buildList {
        if (state.iotBridge.mqttEnabled) add("MQTT")
        if (state.iotBridge.haEnabled) add("Home Assistant")
    }.joinToString(" + ").ifBlank { "Bridges not configured" }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Smart Home",
            subtitle = bridgeSummary,
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.PLUG,
                    contentDescription = "Configure bridges",
                    onClick = { controller.push(RosieRoute.SmartHomeBridges) },
                )
                RosieIconCircleButton(
                    icon = RosieIconId.PLUS,
                    contentDescription = "Add device",
                    onClick = { showAddDialog = true },
                )
            },
        )

        if (state.iotDevices.isEmpty()) {
            RosieEmptyState(
                icon = RosieIconId.SMART_HOME,
                title = "No smart devices yet",
                subtitle = "Configure MQTT or Home Assistant bridges, discover entities, or add a device manually.",
                actionText = "Configure bridges",
                onAction = { controller.push(RosieRoute.SmartHomeBridges) },
            )
        } else {
            LazyColumn(
                contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
                verticalArrangement = Arrangement.spacedBy(16.dp),
                modifier = Modifier
                    .widthIn(max = RosieDimens.MaxSettingsWidth)
                    .fillMaxSize(),
            ) {
                rooms.forEach { (roomName, devices) ->
                    item(key = "room_$roomName") {
                        RosieGroupedSection(title = roomName) {
                            devices.forEachIndexed { idx, dev ->
                                if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                val icon = when (dev.kind) {
                                    SmartHomeStore.Kind.LIGHT -> RosieIconId.LIGHTBULB
                                    SmartHomeStore.Kind.LOCK -> if (dev.locked) RosieIconId.LOCK else RosieIconId.UNLOCK
                                    SmartHomeStore.Kind.CLIMATE -> RosieIconId.THERMOMETER
                                    SmartHomeStore.Kind.ALARM -> RosieIconId.SHIELD
                                    else -> RosieIconId.SWITCH_DEV
                                }
                                val sub = buildList {
                                    add(dev.backend.badge)
                                    if (dev.detail.isNotBlank()) add(dev.detail)
                                }.joinToString(" · ")
                                RosieSettingsRow(
                                    title = dev.name,
                                    subtitle = sub,
                                    leadingIcon = icon,
                                    leadingTint = if (dev.isOn) c.accent else c.inkSecondary,
                                    onClick = { inspectDevice = dev },
                                    trailing = {
                                        RosieSwitch(
                                            checked = dev.isOn,
                                            onCheckedChange = {
                                                controller.hub.toggleSmartDevice(dev.id.ifBlank { dev.name })
                                            },
                                        )
                                    },
                                )
                            }
                        }
                    }
                }
            }
        }
    }

    if (showAddDialog) {
        AddDeviceDialog(
            onDismiss = { showAddDialog = false },
            onAdd = { name, room, kind, endpoint ->
                controller.hub.addSmartDevice(name, room, kind, endpoint)
                showAddDialog = false
            },
        )
    }

    val dev = inspectDevice
    if (dev != null) {
        val ep = dev.mqttTopic.ifBlank { dev.haEntity }
        RosieModalDialog(
            title = dev.name,
            subtitle = "${dev.room} · ${dev.kind.label} · ${dev.backend.badge}",
            onDismiss = { inspectDevice = null },
            footer = {
                RosieSecondaryButton(
                    text = "Remove",
                    tint = c.coral,
                    onClick = {
                        controller.hub.removeSmartDevice(dev.id.ifBlank { dev.name })
                        inspectDevice = null
                    },
                )
                Spacer(Modifier.weight(1f))
                RosiePrimaryButton(
                    text = if (dev.isOn) "Turn off" else "Turn on",
                    onClick = {
                        controller.hub.toggleSmartDevice(dev.id.ifBlank { dev.name })
                        inspectDevice = null
                    },
                )
            },
        ) {
            if (ep.isNotBlank()) {
                Text(text = ep, style = RosieType.MonoCaption, color = c.inkMuted)
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun AddDeviceDialog(
    onDismiss: () -> Unit,
    onAdd: (name: String, room: String, kind: SmartHomeStore.Kind, endpoint: String) -> Unit,
) {
    var name by remember { mutableStateOf("") }
    var room by remember { mutableStateOf("Living Room") }
    var endpoint by remember { mutableStateOf("") }
    var kind by remember { mutableStateOf(SmartHomeStore.Kind.LIGHT) }

    RosieModalDialog(
        title = "Add device",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Add",
                enabled = name.trim().isNotEmpty(),
                onClick = { onAdd(name.trim(), room.trim().ifBlank { "Home" }, kind, endpoint.trim()) },
            )
        },
    ) {
        RosieTextField(value = name, onValueChange = { name = it }, label = "Name", placeholder = "Desk lamp")
        RosieTextField(value = room, onValueChange = { room = it }, label = "Room", placeholder = "Office")
        RosieTextField(
            value = endpoint,
            onValueChange = { endpoint = it },
            label = "MQTT topic or HA entity ID",
            placeholder = "light.desk_lamp",
        )
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(6.dp),
            verticalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            SmartHomeStore.Kind.entries.forEach { k ->
                RosieChip(text = k.label, selected = kind == k, onClick = { kind = k })
            }
        }
    }
}

/**
 * Dedicated Smart Home Bridges Screen — independent simultaneous MQTT & Home Assistant configuration.
 */
@Composable
fun SmartHomeBridgesScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val b = state.iotBridge
    var mqttEnabled by remember(b) { mutableStateOf(b.mqttEnabled) }
    var mqttHost by remember(b) { mutableStateOf(b.mqttHost) }
    var mqttPort by remember(b) { mutableStateOf(b.mqttPort.toString()) }
    var haEnabled by remember(b) { mutableStateOf(b.haEnabled) }
    var haUrl by remember(b) { mutableStateOf(b.haUrl) }
    var haToken by remember(b) { mutableStateOf("") }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Smart Home bridges",
            subtitle = "MQTT and Home Assistant can run simultaneously",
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
            RosieGroupedSection(title = "MQTT broker") {
                RosieToggleRow(
                    title = "Enable MQTT",
                    checked = mqttEnabled,
                    onCheckedChange = { mqttEnabled = it },
                )
                RosieRowDivider()
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    RosieTextField(
                        value = mqttHost,
                        onValueChange = { mqttHost = it },
                        label = "Broker host",
                        placeholder = "192.168.1.50",
                    )
                    RosieTextField(
                        value = mqttPort,
                        onValueChange = { mqttPort = it },
                        label = "Port",
                        placeholder = "1883",
                        keyboardType = KeyboardType.Number,
                    )
                }
            }

            RosieGroupedSection(title = "Home Assistant") {
                RosieToggleRow(
                    title = "Enable Home Assistant",
                    checked = haEnabled,
                    onCheckedChange = { haEnabled = it },
                )
                RosieRowDivider()
                Column(
                    modifier = Modifier.padding(16.dp),
                    verticalArrangement = Arrangement.spacedBy(12.dp),
                ) {
                    RosieTextField(
                        value = haUrl,
                        onValueChange = { haUrl = it },
                        label = "Base URL",
                        placeholder = "http://homeassistant.local:8123",
                    )
                    RosieTextField(
                        value = haToken,
                        onValueChange = { haToken = it },
                        label = "Long-lived access token",
                        placeholder = if (b.hasHaToken) "Saved on desktop (leave blank to keep)" else "Paste token",
                        isPassword = true,
                    )
                }
            }

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                RosieSecondaryButton(
                    text = "Discover devices",
                    icon = RosieIconId.REFRESH,
                    onClick = {
                        controller.hub.discoverSmartDevices()
                        controller.showToast("Discovering devices…")
                    },
                    modifier = Modifier.weight(1f),
                )
                RosiePrimaryButton(
                    text = "Save bridges",
                    onClick = {
                        controller.hub.saveSmartBridges(
                            mqttEnabled = mqttEnabled,
                            mqttHost = mqttHost,
                            mqttPort = mqttPort.toIntOrNull() ?: 1883,
                            haEnabled = haEnabled,
                            haUrl = haUrl,
                            haToken = haToken,
                        )
                        controller.showToast("Bridges saved")
                    },
                    modifier = Modifier.weight(1f),
                )
            }
        }
    }
}
