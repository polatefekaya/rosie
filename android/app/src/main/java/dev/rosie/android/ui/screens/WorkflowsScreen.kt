package dev.rosie.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.data.WorkflowStore
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieResponsiveFrame
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieType

/**
 * Desktop Workflows workspace — real YAML automations synced from `~/.config/rosie/workflows/`.
 */
@Composable
fun WorkflowsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var selectedWorkflow by remember { mutableStateOf<WorkflowStore.WorkflowItem?>(null) }
    var showCreateDialog by remember { mutableStateOf(false) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
    ) {
        RosieSubScreenTopBar(
            title = "Workflows",
            subtitle = if (state.workflows.isNotEmpty()) "${state.workflows.size} desktop automations" else null,
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.REFRESH,
                    contentDescription = "Refresh workflows",
                    onClick = { controller.hub.syncFromServer() },
                )
                RosieIconCircleButton(
                    icon = RosieIconId.PLUS,
                    contentDescription = "New workflow",
                    onClick = { showCreateDialog = true },
                )
            },
        )

        if (state.workflows.isEmpty()) {
            RosieEmptyState(
                icon = RosieIconId.WORKFLOW,
                title = if (state.connected) "No desktop workflows yet" else "Desktop offline",
                subtitle = if (state.connected) {
                    "Create a reusable automation here or drop YAML workflows into your desktop Rosie folder."
                } else {
                    "Connect to your desktop server to view and trigger your workflows."
                },
                actionText = if (state.connected) "New workflow" else null,
                onAction = if (state.connected) ({ showCreateDialog = true }) else null,
            )
        } else {
            RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth, modifier = Modifier.weight(1f)) {
                LazyColumn(
                    contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
                    verticalArrangement = Arrangement.spacedBy(14.dp),
                    modifier = Modifier.fillMaxSize(),
                ) {
                item(key = "wf_list") {
                    RosieGroupedSection(title = "Saved automations") {
                        state.workflows.forEachIndexed { idx, wf ->
                            if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                            val meta = buildList {
                                if (wf.description.isNotBlank()) add(wf.description)
                                else {
                                    add(wf.lane.replace('_', ' '))
                                    if (wf.stepsCount > 0) add("${wf.stepsCount} steps")
                                    if (wf.schedule.isNotBlank()) add(wf.schedule)
                                }
                            }.joinToString(" · ")
                            RosieSettingsRow(
                                title = wf.name,
                                subtitle = meta,
                                value = wf.lastStatus.ifBlank { null },
                                leadingIcon = RosieIconId.WORKFLOW,
                                leadingTint = if (wf.lastStatus.equals("Running", true)) c.sage else c.inkSecondary,
                                showChevron = true,
                                onClick = { selectedWorkflow = wf },
                            )
                        }
                    }
                }
            }
            }
        }
    }

    val wf = selectedWorkflow
    if (wf != null) {
        RosieModalDialog(
            title = wf.name,
            subtitle = wf.description.ifBlank { null },
            onDismiss = { selectedWorkflow = null },
            footer = {
                RosieSecondaryButton(
                    text = "Delete",
                    tint = c.coral,
                    onClick = {
                        controller.hub.deleteWorkflow(wf.id)
                        selectedWorkflow = null
                    },
                )
                Spacer(Modifier.weight(1f))
                RosieSecondaryButton(
                    text = "Stop",
                    onClick = {
                        controller.hub.stopWorkflow(wf.id)
                        selectedWorkflow = null
                    },
                )
                RosiePrimaryButton(
                    text = "Run",
                    icon = RosieIconId.PLAY,
                    onClick = {
                        controller.hub.runWorkflow(wf.id, dryRun = false)
                        selectedWorkflow = null
                    },
                )
            },
        ) {
            Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                RosieBadge(text = wf.lane)
                if (wf.stepsCount > 0) RosieBadge(text = "${wf.stepsCount} steps")
                if (wf.schedule.isNotBlank()) RosieBadge(text = wf.schedule)
            }
            RosieSecondaryButton(
                text = "Dry run (preview without side effects)",
                onClick = {
                    controller.hub.runWorkflow(wf.id, dryRun = true)
                    selectedWorkflow = null
                },
                modifier = Modifier.fillMaxWidth(),
            )
        }
    }

    if (showCreateDialog) {
        CreateWorkflowDialog(
            onDismiss = { showCreateDialog = false },
            onSave = { name, desc, schedule, lane ->
                controller.hub.saveWorkflow(name, desc, schedule, lane)
                showCreateDialog = false
            },
        )
    }
}

@Composable
private fun CreateWorkflowDialog(
    onDismiss: () -> Unit,
    onSave: (name: String, description: String, schedule: String, lane: String) -> Unit,
) {
    var name by remember { mutableStateOf("") }
    var description by remember { mutableStateOf("") }
    var schedule by remember { mutableStateOf("") }
    var lane by remember { mutableStateOf("browser_bg") }

    RosieModalDialog(
        title = "New workflow",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Save",
                enabled = name.trim().isNotEmpty(),
                onClick = { onSave(name.trim(), description.trim(), schedule.trim(), lane) },
            )
        },
    ) {
        RosieTextField(value = name, onValueChange = { name = it }, label = "Name", placeholder = "Morning digest")
        RosieTextField(
            value = description,
            onValueChange = { description = it },
            label = "Instructions",
            placeholder = "What should Rosie do?",
            singleLine = false,
        )
        RosieTextField(
            value = schedule,
            onValueChange = { schedule = it },
            label = "Schedule (optional)",
            placeholder = "e.g. daily 08:30",
        )
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            listOf("browser_bg" to "Browser", "desktop" to "Desktop", "api" to "API").forEach { (key, label) ->
                RosieChip(text = label, selected = lane == key, onClick = { lane = key })
            }
        }
    }
}
