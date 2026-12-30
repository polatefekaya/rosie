package dev.rosie.android.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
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
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextDecoration
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.MeetingTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieBottomEdgeGlow
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieMarkdownText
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
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType
import kotlinx.coroutines.delay

private fun formatDurationMs(ms: Long): String {
    val totalSec = (ms / 1000L).coerceAtLeast(0L)
    val h = totalSec / 3600L
    val m = (totalSec % 3600L) / 60L
    val s = totalSec % 60L
    return if (h > 0L) String.format("%d:%02d:%02d", h, m, s) else String.format("%02d:%02d", m, s)
}

/**
 * Full 1:1 Desktop Meeting Assistant Suite (`Live` · `Vault` · `Tasks`).
 *
 * Mirrors every desktop Rosie Meeting feature cleanly over VWP1.2:
 *  - Live recording (`Both`, `System Audio`, `Subtitles`), Pause/Resume, Finish with Template, Cancel
 *  - Live Subtitles (`Off`, `Original`, `Translate`)
 *  - Granola-style Quick Notes, 0-VRAM Vision Bookmarks, "What did I miss?" & Mid-Call Q&A, Speaker Rename
 *  - Searchable Meeting Vault + Cross-Meeting Interactive Action Items (`[ ] <-> [x]`)
 */
@Composable
fun MeetingsScreen(
    state: RosieUiState,
    controller: RosieAppController,
    initialTab: MeetingTab,
    isScreenActive: Boolean,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var tab by rememberSaveable(initialTab) { mutableStateOf(initialTab) }

    // Light 3-second polling ONLY while a meeting is actively recording on desktop and screen is visible
    LaunchedEffect(isScreenActive, state.meetingLive.active, state.connected) {
        while (isScreenActive && state.meetingLive.active && state.connected) {
            delay(3000L)
            controller.hub.syncFromServer()
        }
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas),
    ) {
        RosieBottomEdgeGlow(
            paletteName = state.cfg.palette,
            intensity = state.cfg.glowIntensity,
            active = isScreenActive && tab == MeetingTab.LIVE && state.meetingLive.active,
            customRevision = state.customColorRevision,
            peakScale = 0.28f,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .fillMaxWidth()
                .height(220.dp),
        )

        Column(
            modifier = Modifier
                .fillMaxSize()
                .statusBarsPadding()
                .navigationBarsPadding()
                .imePadding(),
        ) {
            RosieSubScreenTopBar(
                title = "Meetings",
                subtitle = when {
                    state.meetingLive.active -> "Live · ${formatDurationMs(state.meetingLive.elapsedMs)}"
                    state.meetings.isNotEmpty() -> "${state.meetings.size} saved in Vault"
                    else -> null
                },
                onBack = onBack,
                actions = {
                    RosieIconCircleButton(
                        icon = RosieIconId.REFRESH,
                        contentDescription = "Refresh meetings",
                        onClick = { controller.hub.syncFromServer() },
                    )
                },
            )

            RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth) {
                Box(modifier = Modifier.padding(horizontal = RosieDimens.Gutter, vertical = 6.dp)) {
                    val openTaskCount = state.meetingTasks.count { !it.done }
                    RosieSegmentedPill(
                        labels = listOf(
                            if (state.meetingLive.active) "Live ●" else "Live",
                            "Vault (${state.meetings.size})",
                            if (openTaskCount > 0) "Tasks ($openTaskCount)" else "Tasks",
                        ),
                        selectedIndex = tab.ordinal,
                        onSelect = { tab = MeetingTab.entries[it] },
                        fillWidth = true,
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }

            Box(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth(),
            ) {
                val reduceMotion = LocalRosieReduceMotion.current
                AnimatedContent(
                    targetState = tab,
                    transitionSpec = {
                        val dur = if (reduceMotion) 70 else 190
                        fadeIn(tween(dur)) togetherWith fadeOut(tween(dur - 30))
                    },
                    label = "meetingsTab",
                ) { activeTab ->
                    when (activeTab) {
                        MeetingTab.LIVE -> MeetingLiveTab(
                            state = state,
                            controller = controller,
                            isScreenActive = isScreenActive,
                        )
                        MeetingTab.VAULT -> MeetingVaultTab(
                            state = state,
                            controller = controller,
                        )
                        MeetingTab.TASKS -> MeetingTasksTab(
                            state = state,
                            controller = controller,
                        )
                    }
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun MeetingLiveTab(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
) {
    val c = LocalRosieColors.current
    val live = state.meetingLive
    var captureMode by rememberSaveable { mutableStateOf("dual") }
    var quickNote by rememberSaveable { mutableStateOf("") }
    var askPrompt by rememberSaveable { mutableStateOf("") }
    var showStopDialog by remember { mutableStateOf(false) }
    var showRenameSpeaker by remember { mutableStateOf(false) }

    val mascotState = when {
        !live.active -> MascotState.IDLE
        live.paused -> MascotState.PAUSED
        live.summarizing || live.asking || live.bookmarking -> MascotState.POLISHING
        else -> MascotState.LISTENING
    }

    RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth, modifier = Modifier.fillMaxSize()) {
        Column(
            modifier = Modifier
                .fillMaxSize()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 14.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
            verticalArrangement = Arrangement.spacedBy(18.dp),
        ) {
            // Hero Living Wild Rose centerpiece
            Spacer(Modifier.height(4.dp))
            RosieMascotHost(
                state = mascotState,
                paletteName = state.cfg.palette,
                personality = state.cfg.mascotPersonality,
                colorMode = state.cfg.mascotColorMode,
                privacyHalo = state.privacyHalo,
                drawHalo = false,
                radiusFraction = 0.41f,
                active = isScreenActive,
                onTap = {
                    if (live.active) controller.hub.pauseMeeting()
                    else if (state.connected) controller.hub.startMeeting(captureMode)
                },
                modifier = Modifier.size(if (live.active) 138.dp else 124.dp),
            )

            if (!live.active) {
                Text(
                    text = if (live.summarizing) "Summarizing meeting…" else "Ready to capture",
                    style = RosieType.Display,
                    color = c.inkPrimary,
                )
                Text(
                    text = "Local speaker diarization, live subtitles, Granola notes, Vision Bookmarks, and structured Obsidian summaries.",
                    style = RosieType.Subtitle,
                    color = c.inkSecondary,
                    textAlign = TextAlign.Center,
                    modifier = Modifier.padding(horizontal = 16.dp),
                )

                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp, Alignment.CenterHorizontally),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    listOf(
                        "dual" to "Mic + System",
                        "system" to "System audio",
                        "subtitles" to "Subtitles only",
                    ).forEach { (key, label) ->
                        RosieChip(
                            text = label,
                            selected = captureMode == key,
                            onClick = { captureMode = key },
                        )
                    }
                }

                RosiePrimaryButton(
                    text = if (captureMode == "subtitles") "Start live subtitles" else "Start desktop meeting",
                    icon = RosieIconId.PLAY,
                    enabled = state.connected && !live.summarizing,
                    onClick = {
                        controller.hub.startMeeting(captureMode)
                        controller.showToast("Starting meeting on desktop…")
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
            } else {
                // Active Live Meeting Controls & Telemetry
                Column(horizontalAlignment = Alignment.CenterHorizontally) {
                    Text(
                        text = formatDurationMs(live.elapsedMs),
                        style = RosieType.Display.copy(fontFeatureSettings = "tnum"),
                        color = c.inkPrimary,
                    )
                    Spacer(Modifier.height(4.dp))
                    Text(
                        text = live.flashMsg.ifBlank {
                            "${live.segments} segments · ${live.notes} notes · ${live.bookmarks} bookmarks"
                        },
                        style = RosieType.Subtitle,
                        color = if (live.paused) c.amber else c.inkSecondary,
                    )
                }

                Row(
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    RosieSecondaryButton(
                        text = if (live.paused) "Resume" else "Pause",
                        icon = if (live.paused) RosieIconId.PLAY else RosieIconId.PAUSE,
                        onClick = { controller.hub.pauseMeeting() },
                    )
                    RosiePrimaryButton(
                        text = "Finish & summarize",
                        icon = RosieIconId.CHECK,
                        onClick = { showStopDialog = true },
                    )
                    RosieIconCircleButton(
                        icon = RosieIconId.CLOSE,
                        contentDescription = "Cancel meeting",
                        tint = c.coral,
                        onClick = {
                            controller.hub.cancelMeeting()
                            controller.showToast("Meeting discarded")
                        },
                    )
                }

                // Live Subtitles Mode & Live Caption
                RosieGroupedSection(title = "Live subtitles") {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(12.dp),
                    ) {
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            listOf("off" to "Off", "original" to "Original", "translate" to "Translate").forEach { (k, label) ->
                                RosieChip(
                                    text = label,
                                    selected = live.subtitleMode.equals(k, true),
                                    onClick = { controller.hub.setMeetingSubtitles(k) },
                                )
                            }
                        }
                        val subLine = live.subtitleText.ifBlank { live.lastTranscript }
                        if (subLine.isNotBlank()) {
                            Text(
                                text = if (live.subtitleSpeaker.isNotBlank()) "${live.subtitleSpeaker}: $subLine" else subLine,
                                style = RosieType.Prose,
                                color = c.inkPrimary,
                            )
                        }
                    }
                }

                // Live Superpowers: Vision Bookmark, What did I miss?, Rename Speaker
                RosieGroupedSection(title = "Live superpowers") {
                    FlowRow(
                        modifier = Modifier.padding(14.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieSecondaryButton(
                            text = if (live.bookmarking) "Bookmarking…" else "Vision bookmark",
                            icon = RosieIconId.BOOKMARK,
                            onClick = {
                                controller.hub.triggerMeetingBookmark()
                                controller.showToast("Capturing slide bookmark…")
                            },
                        )
                        RosieSecondaryButton(
                            text = "What did I miss?",
                            icon = RosieIconId.BRAIN,
                            onClick = {
                                controller.hub.askLiveMeeting("Summarize what I just missed in 3 short bullets.", 120_000L)
                                controller.showToast("Checking last 2 minutes…")
                            },
                        )
                        RosieSecondaryButton(
                            text = "Rename speaker",
                            icon = RosieIconId.EDIT,
                            onClick = { showRenameSpeaker = true },
                        )
                    }
                }

                // Granola-style Quick Note
                RosieGroupedSection(title = "Quick note") {
                    Row(
                        modifier = Modifier.padding(12.dp),
                        verticalAlignment = Alignment.CenterVertically,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieTextField(
                            value = quickNote,
                            onValueChange = { quickNote = it },
                            placeholder = "Jot a priority note (woven into summary)…",
                            modifier = Modifier.weight(1f),
                        )
                        RosiePrimaryButton(
                            text = "Add",
                            enabled = quickNote.trim().isNotEmpty(),
                            onClick = {
                                controller.hub.addMeetingNote(quickNote.trim())
                                quickNote = ""
                                controller.showToast("Note pinned")
                            },
                        )
                    }
                }

                // Mid-Call Q&A
                RosieGroupedSection(title = "Ask this meeting") {
                    Column(
                        modifier = Modifier.padding(12.dp),
                        verticalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Row(
                            verticalAlignment = Alignment.CenterVertically,
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            RosieTextField(
                                value = askPrompt,
                                onValueChange = { askPrompt = it },
                                placeholder = "Ask anything about the live transcript…",
                                modifier = Modifier.weight(1f),
                            )
                            RosiePrimaryButton(
                                text = "Ask",
                                enabled = askPrompt.trim().isNotEmpty() && !live.asking,
                                onClick = {
                                    controller.hub.askLiveMeeting(askPrompt.trim(), 0L)
                                    askPrompt = ""
                                },
                            )
                        }
                        if (live.lastAnswer.isNotBlank()) {
                            if (live.lastQuestion.isNotBlank()) {
                                Text(text = live.lastQuestion, style = RosieType.Caption, color = c.inkSecondary)
                            }
                            RosieMarkdownText(markdown = live.lastAnswer)
                        }
                    }
                }
            }
        }
    }

    if (showStopDialog) {
        TemplatePickerDialog(
            title = "Finish & summarize with template",
            templates = state.meetingTemplates,
            includeRaw = true,
            onDismiss = { showStopDialog = false },
            onPick = { tpl ->
                controller.hub.stopMeeting(tpl)
                controller.showToast("Finishing & summarizing…")
                showStopDialog = false
            },
        )
    }

    if (showRenameSpeaker) {
        RenameSpeakerDialog(
            onDismiss = { showRenameSpeaker = false },
            onConfirm = { oldName, newName ->
                controller.hub.renameLiveMeetingSpeaker(oldName, newName)
                controller.showToast("Renamed $oldName -> $newName")
                showRenameSpeaker = false
            },
        )
    }
}

@Composable
private fun MeetingVaultTab(
    state: RosieUiState,
    controller: RosieAppController,
) {
    val c = LocalRosieColors.current
    var query by rememberSaveable { mutableStateOf("") }
    val filtered = remember(state.meetings, query) {
        val q = query.trim()
        if (q.isEmpty()) state.meetings
        else state.meetings.filter {
            it.title.contains(q, true) || it.summaryPreview.contains(q, true) || it.template.contains(q, true)
        }
    }

    RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth, modifier = Modifier.fillMaxSize()) {
        Column(modifier = Modifier.fillMaxSize()) {
            // Borderless tonal search capsule
            Surface(
                shape = CircleShape,
                color = c.composer,
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = RosieDimens.Gutter, vertical = 8.dp),
            ) {
                Row(
                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 11.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    RosieIcon(id = RosieIconId.SEARCH, tint = c.inkMuted, size = 18.dp)
                    Spacer(Modifier.width(10.dp))
                    Box(modifier = Modifier.weight(1f)) {
                        if (query.isEmpty()) {
                            Text(text = "Search saved meetings…", style = RosieType.RowTitle, color = c.inkMuted)
                        }
                        BasicTextField(
                            value = query,
                            onValueChange = { query = it },
                            singleLine = true,
                            textStyle = RosieType.RowTitle.copy(color = c.inkPrimary),
                            cursorBrush = SolidColor(c.accent),
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }
                }
            }

            if (filtered.isEmpty()) {
                RosieEmptyState(
                    icon = RosieIconId.MEETINGS,
                    title = if (state.connected) "No meetings in Vault yet" else "Desktop offline",
                    subtitle = if (state.connected) {
                        "Start a meeting from the Live tab or desktop Rosie to build your searchable local Meeting Vault."
                    } else {
                        "Connect to your desktop server to browse your Meeting Vault."
                    },
                )
            } else {
                LazyColumn(
                    contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                    modifier = Modifier.fillMaxSize(),
                ) {
                    item(key = "mtg_vault_list") {
                        RosieGroupedSection(title = "Saved meetings (${filtered.size})") {
                            filtered.forEachIndexed { idx, m ->
                                if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                val sub = buildList {
                                    add(formatDurationMs(m.durationMs))
                                    add(m.template)
                                    if (m.openTasks > 0) add("${m.openTasks} open tasks")
                                    else if (m.segments > 0) add("${m.segments} turns")
                                }.joinToString(" · ")
                                RosieSettingsRow(
                                    title = m.title,
                                    subtitle = m.summaryPreview.ifBlank { sub },
                                    value = formatDurationMs(m.durationMs),
                                    leadingIcon = RosieIconId.MEETINGS,
                                    leadingTint = c.accent,
                                    showChevron = true,
                                    onClick = { controller.openMeetingDetail(m.id) },
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun MeetingTasksTab(
    state: RosieUiState,
    controller: RosieAppController,
) {
    val c = LocalRosieColors.current
    var showCompleted by rememberSaveable { mutableStateOf(false) }
    val tasks = remember(state.meetingTasks, showCompleted) {
        if (showCompleted) state.meetingTasks else state.meetingTasks.filter { !it.done }
    }

    RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth, modifier = Modifier.fillMaxSize()) {
        Column(modifier = Modifier.fillMaxSize()) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
            ) {
                RosieChip(text = "Open", selected = !showCompleted, onClick = { showCompleted = false })
                RosieChip(text = "All tasks", selected = showCompleted, onClick = { showCompleted = true })
            }

            if (tasks.isEmpty()) {
                RosieEmptyState(
                    icon = RosieIconId.CHECK_BOX,
                    title = if (showCompleted) "No action items yet" else "All caught up",
                    subtitle = "Action items extracted from your meeting summaries sync here automatically.",
                )
            } else {
                LazyColumn(
                    contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                    modifier = Modifier.fillMaxSize(),
                ) {
                    item(key = "all_tasks_group") {
                        RosieGroupedSection(title = "Action items (${tasks.size})") {
                            tasks.forEachIndexed { idx, task ->
                                if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .clickable { controller.toggleMeetingTask(task.meetingId, task.actionIdx) }
                                        .padding(horizontal = 16.dp, vertical = 13.dp),
                                    verticalAlignment = Alignment.Top,
                                ) {
                                    RosieIcon(
                                        id = if (task.done) RosieIconId.CHECK_BOX else RosieIconId.BOX_EMPTY,
                                        tint = if (task.done) c.sage else c.inkSecondary,
                                        size = 20.dp,
                                    )
                                    Spacer(Modifier.width(14.dp))
                                    Column(modifier = Modifier.weight(1f)) {
                                        Text(
                                            text = task.text,
                                            style = RosieType.RowTitle.copy(
                                                textDecoration = if (task.done) TextDecoration.LineThrough else TextDecoration.None,
                                            ),
                                            color = if (task.done) c.inkMuted else c.inkPrimary,
                                        )
                                        val meta = listOf(task.owner, task.meetingTitle).filter { it.isNotBlank() }.joinToString(" · ")
                                        if (meta.isNotBlank()) {
                                            Spacer(Modifier.height(2.dp))
                                            Text(
                                                text = meta,
                                                style = RosieType.Caption,
                                                color = c.inkSecondary,
                                                maxLines = 1,
                                                overflow = TextOverflow.Ellipsis,
                                            )
                                        }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

/**
 * Full-Screen Meeting Vault Detail Screen:
 * Structured Summary, Interactive Action Items, Ask This Meeting, Re-summarize, Export (MD/SRT/VTT/Slack/JSON),
 * Granola Notes, Vision Bookmarks, Mid-Call Q&As, and Diarized Transcript + Speaker Rename.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun MeetingDetailScreen(
    meetingId: String,
    state: RosieUiState,
    controller: RosieAppController,
    onUploadAndLink: () -> Unit = {},
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    val detail = state.activeMeetingDetail?.takeIf { it.id == meetingId }

    var askInput by rememberSaveable(meetingId) { mutableStateOf("") }
    var showResummarize by remember { mutableStateOf(false) }
    var showExport by remember { mutableStateOf(false) }
    var showRenameSpeaker by remember { mutableStateOf(false) }
    var showDeleteConfirm by remember { mutableStateOf(false) }
    var showLinkPicker by remember { mutableStateOf(false) }

    LaunchedEffect(state.meetingExportedText) {
        val txt = state.meetingExportedText
        if (!txt.isNullOrBlank()) {
            clipboard.setText(AnnotatedString(txt))
            controller.showToast("Copied ${state.meetingExportFormat.uppercase()} export")
            controller.clearMeetingExport()
        }
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding()
            .imePadding(),
    ) {
        RosieSubScreenTopBar(
            title = detail?.title ?: meetingId,
            subtitle = detail?.let { "${formatDurationMs(it.durationMs)} · ${it.template}" },
            onBack = onBack,
            actions = {
                if (detail != null) {
                    RosieIconCircleButton(
                        icon = RosieIconId.SHARE,
                        contentDescription = "Export meeting",
                        onClick = { showExport = true },
                    )
                    RosieIconCircleButton(
                        icon = RosieIconId.TRASH,
                        contentDescription = "Delete meeting",
                        tint = c.coral,
                        onClick = { showDeleteConfirm = true },
                    )
                }
            },
        )

        if (detail == null) {
            RosieEmptyState(
                icon = RosieIconId.MEETINGS,
                title = if (state.isLoadingMeetingDetail) "Loading meeting…" else "Meeting unavailable",
                subtitle = if (state.isLoadingMeetingDetail) {
                    "Fetching summary, action items, and transcript from desktop."
                } else {
                    "Connect to your desktop server to load this meeting."
                },
                actionText = if (!state.isLoadingMeetingDetail && state.connected) "Retry" else null,
                onAction = { controller.reloadActiveMeetingDetail(meetingId) },
            )
        } else {
            RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth, modifier = Modifier.weight(1f)) {
                Column(
                    modifier = Modifier
                        .fillMaxSize()
                        .verticalScroll(rememberScrollState())
                        .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
                    verticalArrangement = Arrangement.spacedBy(18.dp),
                ) {
                    // Quick actions bar
                    FlowRow(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieSecondaryButton(
                            text = "Re-summarize",
                            icon = RosieIconId.REFRESH,
                            onClick = { showResummarize = true },
                        )
                        RosieSecondaryButton(
                            text = "Rename speaker",
                            icon = RosieIconId.EDIT,
                            onClick = { showRenameSpeaker = true },
                        )
                        RosieSecondaryButton(
                            text = "Export",
                            icon = RosieIconId.SHARE,
                            onClick = { showExport = true },
                        )
                    }

                    // Summary
                    if (detail.summaryMd.isNotBlank()) {
                        RosieGroupedSection(title = "Summary") {
                            Box(modifier = Modifier.padding(18.dp)) {
                                RosieMarkdownText(markdown = detail.summaryMd)
                            }
                        }
                    }

                    // Interactive Action Items
                    if (detail.tasks.isNotEmpty()) {
                        RosieGroupedSection(title = "Action items (${detail.tasks.count { !it.done }} open)") {
                            detail.tasks.forEachIndexed { idx, task ->
                                if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                Row(
                                    modifier = Modifier
                                        .fillMaxWidth()
                                        .clickable { controller.toggleMeetingTask(detail.id, task.actionIdx) }
                                        .padding(horizontal = 16.dp, vertical = 13.dp),
                                    verticalAlignment = Alignment.Top,
                                ) {
                                    RosieIcon(
                                        id = if (task.done) RosieIconId.CHECK_BOX else RosieIconId.BOX_EMPTY,
                                        tint = if (task.done) c.sage else c.inkSecondary,
                                        size = 20.dp,
                                    )
                                    Spacer(Modifier.width(14.dp))
                                    Column(modifier = Modifier.weight(1f)) {
                                        Text(
                                            text = task.text,
                                            style = RosieType.RowTitle.copy(
                                                textDecoration = if (task.done) TextDecoration.LineThrough else TextDecoration.None,
                                            ),
                                            color = if (task.done) c.inkMuted else c.inkPrimary,
                                        )
                                        if (task.owner.isNotBlank()) {
                                            Text(text = task.owner, style = RosieType.Caption, color = c.inkSecondary)
                                        }
                                    }
                                }
                            }
                        }
                    }

                    // Ask Rosie about this meeting
                    RosieGroupedSection(title = "Ask about this meeting") {
                        Column(
                            modifier = Modifier.padding(14.dp),
                            verticalArrangement = Arrangement.spacedBy(10.dp),
                        ) {
                            Row(
                                verticalAlignment = Alignment.CenterVertically,
                                horizontalArrangement = Arrangement.spacedBy(8.dp),
                            ) {
                                RosieTextField(
                                    value = askInput,
                                    onValueChange = { askInput = it },
                                    placeholder = "What did we decide about…",
                                    modifier = Modifier.weight(1f),
                                )
                                RosiePrimaryButton(
                                    text = if (state.isAskingMeeting) "…" else "Ask",
                                    enabled = askInput.trim().isNotEmpty() && !state.isAskingMeeting,
                                    onClick = {
                                        controller.askSavedMeeting(detail.id, askInput.trim())
                                        askInput = ""
                                    },
                                )
                            }
                            if (state.meetingAskAnswer.isNotBlank()) {
                                RosieMarkdownText(markdown = state.meetingAskAnswer)
                            }
                        }
                    }

                    // Linked Drop-Vault Files (automatically included in Meeting Q&A context!)
                    RosieGroupedSection(
                        title = "Linked files (${detail.linkedFiles.size})",
                        footer = "Files linked here stay on your Rosie server and automatically enrich Meeting Q&A.",
                    ) {
                        detail.linkedFiles.forEachIndexed { idx, lf ->
                            if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                            val szText = when {
                                lf.sizeBytes < 1024L -> "${lf.sizeBytes} B"
                                lf.sizeBytes < 1024L * 1024L -> String.format("%.1f KB", lf.sizeBytes / 1024.0)
                                else -> String.format("%.1f MB", lf.sizeBytes / (1024.0 * 1024.0))
                            }
                            RosieSettingsRow(
                                title = lf.title,
                                subtitle = "${lf.relPath} · $szText",
                                leadingIcon = RosieIconId.VAULT,
                                leadingTint = c.accent,
                                trailing = {
                                    RosieIconCircleButton(
                                        icon = RosieIconId.CLOSE,
                                        contentDescription = "Unlink file",
                                        size = 32.dp,
                                        iconSize = 14.dp,
                                        onClick = { controller.unlinkFileFromMeeting(detail.id, lf.fileId) },
                                    )
                                },
                                onClick = { controller.openVaultFile(lf.fileId) },
                            )
                        }
                        if (detail.linkedFiles.isNotEmpty()) RosieRowDivider()
                        Row(
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 14.dp, vertical = 12.dp),
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            RosieSecondaryButton(
                                text = "Link vault file",
                                icon = RosieIconId.LINK,
                                onClick = { showLinkPicker = true },
                                modifier = Modifier.weight(1f),
                            )
                            RosieSecondaryButton(
                                text = "Upload & link",
                                icon = RosieIconId.PLUS,
                                onClick = onUploadAndLink,
                                modifier = Modifier.weight(1f),
                            )
                        }
                    }

                    // Quick Notes
                    if (detail.notes.isNotEmpty()) {
                        RosieGroupedSection(title = "Quick notes (${detail.notes.size})") {
                            detail.notes.forEachIndexed { idx, n ->
                                if (idx > 0) RosieRowDivider()
                                RosieSettingsRow(
                                    title = n.text,
                                    value = formatDurationMs(n.offsetMs),
                                    leadingIcon = RosieIconId.NOTE,
                                )
                            }
                        }
                    }

                    // Vision Bookmarks
                    if (detail.bookmarks.isNotEmpty()) {
                        RosieGroupedSection(title = "Vision bookmarks (${detail.bookmarks.size})") {
                            detail.bookmarks.forEachIndexed { idx, b ->
                                if (idx > 0) RosieRowDivider()
                                RosieSettingsRow(
                                    title = b.caption.ifBlank { "Slide bookmark" },
                                    value = formatDurationMs(b.offsetMs),
                                    leadingIcon = RosieIconId.BOOKMARK,
                                    leadingTint = c.accent,
                                )
                            }
                        }
                    }

                    // Saved Q&As
                    if (detail.qas.isNotEmpty()) {
                        RosieGroupedSection(title = "Mid-call Q&A (${detail.qas.size})") {
                            detail.qas.forEachIndexed { idx, qa ->
                                if (idx > 0) RosieRowDivider()
                                Column(
                                    modifier = Modifier.padding(16.dp),
                                    verticalArrangement = Arrangement.spacedBy(6.dp),
                                ) {
                                    Text(text = qa.question, style = RosieType.RowTitleMedium, color = c.inkPrimary)
                                    Text(text = qa.answer, style = RosieType.Subtitle, color = c.inkSecondary)
                                }
                            }
                        }
                    }

                    // Diarized Transcript
                    if (detail.segments.isNotEmpty()) {
                        RosieGroupedSection(title = "Transcript (${detail.segments.size} turns)") {
                            detail.segments.forEachIndexed { idx, seg ->
                                if (idx > 0) RosieRowDivider()
                                Column(
                                    modifier = Modifier.padding(horizontal = 16.dp, vertical = 12.dp),
                                    verticalArrangement = Arrangement.spacedBy(4.dp),
                                ) {
                                    Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement = Arrangement.SpaceBetween,
                                    ) {
                                        Text(
                                            text = seg.speaker,
                                            style = RosieType.Caption,
                                            color = if (seg.speaker.equals("You", true)) c.accent else c.sage,
                                        )
                                        Text(
                                            text = formatDurationMs(seg.offsetMs),
                                            style = RosieType.MonoCaption,
                                            color = c.inkMuted,
                                        )
                                    }
                                    Text(text = seg.text, style = RosieType.Prose, color = c.inkPrimary)
                                }
                            }
                        }
                    }
                    Spacer(Modifier.height(16.dp))
                }
            }
        }
    }

    if (showLinkPicker && detail != null) {
        val alreadyLinked = remember(detail.linkedFiles) { detail.linkedFiles.map { it.fileId }.toSet() }
        val candidates = remember(state.vaultFiles, alreadyLinked) {
            state.vaultFiles.filter { it.fileId !in alreadyLinked }
        }
        RosieModalDialog(
            title = "Link Drop-Vault file",
            subtitle = "Attach an existing server file to ${detail.title}",
            onDismiss = { showLinkPicker = false },
            footer = {
                RosieSecondaryButton(text = "Cancel", onClick = { showLinkPicker = false })
                RosiePrimaryButton(
                    text = "Upload new",
                    icon = RosieIconId.PLUS,
                    onClick = {
                        showLinkPicker = false
                        onUploadAndLink()
                    },
                )
            },
        ) {
            if (candidates.isEmpty()) {
                Text(
                    text = "No unlinked files in your Drop-Vault yet. Upload a new file to link it directly.",
                    style = RosieType.Subtitle,
                    color = c.inkSecondary,
                )
            } else {
                Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                    candidates.take(12).forEach { vf ->
                        RosieSettingsRow(
                            title = vf.title,
                            subtitle = "${vf.formattedSize()} · ${vf.statusLabel()}",
                            leadingIcon = RosieIconId.VAULT,
                            leadingTint = if (vf.isPrivate) c.accent else c.sage,
                            onClick = {
                                controller.linkFileToMeeting(detail.id, vf.fileId)
                                showLinkPicker = false
                            },
                        )
                    }
                }
            }
        }
    }

    if (showResummarize && detail != null) {
        TemplatePickerDialog(
            title = "Re-summarize meeting",
            templates = state.meetingTemplates,
            includeRaw = false,
            onDismiss = { showResummarize = false },
            onPick = { tpl ->
                controller.hub.resummarizeMeeting(detail.id, tpl)
                controller.showToast("Re-summarizing with $tpl…")
                showResummarize = false
            },
        )
    }

    if (showExport && detail != null) {
        RosieModalDialog(
            title = "Export meeting",
            subtitle = "Copies formatted output straight to your clipboard",
            onDismiss = { showExport = false },
        ) {
            listOf(
                "md" to "Obsidian Markdown (.md)",
                "slack" to "Slack / Discord summary",
                "srt" to "SubRip subtitles (.srt)",
                "vtt" to "WebVTT subtitles (.vtt)",
                "json" to "Structured JSON",
            ).forEach { (fmt, label) ->
                RosieSettingsRow(
                    title = label,
                    showChevron = true,
                    onClick = {
                        controller.hub.exportMeeting(detail.id, fmt)
                        showExport = false
                    },
                )
            }
        }
    }

    if (showRenameSpeaker && detail != null) {
        RenameSpeakerDialog(
            onDismiss = { showRenameSpeaker = false },
            onConfirm = { oldName, newName ->
                controller.hub.renameSavedMeetingSpeaker(detail.id, oldName, newName)
                controller.reloadActiveMeetingDetail(detail.id)
                controller.showToast("Renamed $oldName -> $newName")
                showRenameSpeaker = false
            },
        )
    }

    if (showDeleteConfirm && detail != null) {
        RosieModalDialog(
            title = "Delete meeting?",
            titleColor = c.coral,
            onDismiss = { showDeleteConfirm = false },
            footer = {
                RosieSecondaryButton(text = "Cancel", onClick = { showDeleteConfirm = false })
                RosiePrimaryButton(
                    text = "Delete",
                    containerColor = c.coral,
                    contentColor = androidx.compose.ui.graphics.Color.White,
                    onClick = {
                        controller.hub.deleteMeeting(detail.id)
                        showDeleteConfirm = false
                        onBack()
                    },
                )
            },
        ) {
            Text(
                text = "This permanently removes \"${detail.title}\", its transcript, and any archived audio or bookmarks on desktop.",
                style = RosieType.Subtitle,
                color = c.inkSecondary,
            )
        }
    }
}

@Composable
private fun TemplatePickerDialog(
    title: String,
    templates: List<dev.rosie.android.data.MeetingTemplateItem>,
    includeRaw: Boolean,
    onDismiss: () -> Unit,
    onPick: (String) -> Unit,
) {
    val items = remember(templates, includeRaw) {
        val base = templates.ifEmpty {
            listOf(
                dev.rosie.android.data.MeetingTemplateItem("general", "General"),
                dev.rosie.android.data.MeetingTemplateItem("engineering", "Engineering"),
                dev.rosie.android.data.MeetingTemplateItem("standup", "Daily Standup"),
                dev.rosie.android.data.MeetingTemplateItem("lecture", "Lecture / Talk"),
            )
        }
        if (includeRaw) base + dev.rosie.android.data.MeetingTemplateItem("raw", "Transcript only (skip AI summary)") else base
    }
    RosieModalDialog(title = title, onDismiss = onDismiss) {
        items.forEach { tpl ->
            RosieSettingsRow(
                title = tpl.label,
                showChevron = true,
                onClick = { onPick(tpl.id) },
            )
        }
    }
}

@Composable
private fun RenameSpeakerDialog(
    onDismiss: () -> Unit,
    onConfirm: (oldName: String, newName: String) -> Unit,
) {
    var oldName by remember { mutableStateOf("Speaker 1") }
    var newName by remember { mutableStateOf("") }

    RosieModalDialog(
        title = "Rename speaker",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Rename",
                enabled = oldName.trim().isNotEmpty() && newName.trim().isNotEmpty(),
                onClick = { onConfirm(oldName.trim(), newName.trim()) },
            )
        },
    ) {
        RosieTextField(value = oldName, onValueChange = { oldName = it }, label = "Current label", placeholder = "Speaker 1")
        RosieTextField(value = newName, onValueChange = { newName = it }, label = "New name", placeholder = "Alex")
    }
}
