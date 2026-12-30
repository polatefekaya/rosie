package dev.rosie.android.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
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
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import androidx.lifecycle.LifecycleOwner
import dev.rosie.android.core.DesktopTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieSessionHub
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.LiveScreenMiniPip
import dev.rosie.android.ui.components.LiveScreenWorkspace
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieMascotHost
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieResponsiveFrame
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSegmentedPill
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

private val AGENT_QUICK_PROMPTS = listOf(
    "Summarize the active window",
    "Organize my open browser tabs",
    "Check terminal output for errors",
)

/**
 * Unified Next-Gen Desktop Control Workspace:
 *  - `Live Screen` tab: low-latency VWP1.3 live desktop monitor with Direct Touch, Trackpad,
 *    Pinch-to-Zoom, Window Picker, Shortcut Strip, Remote Keyboard, and Immersive Fullscreen.
 *  - `Agent` tab: autonomous desktop agent with toggleable Live PiP watch mode, real-time Step
 *    Activity Feed, Tier-2 approval review, Pause/Resume/Stop, and text/voice Run & Steer.
 *  - `Lapel Mic` tab: explicit opt-in wireless dictation straight into the active desktop window.
 *
 * Strictly 0% idle desktop CPU: live screen streaming automatically stops the instant you leave
 * Live Screen / PiP or background the app.
 */
@Composable
fun DesktopControlScreen(
    state: RosieUiState,
    controller: RosieAppController,
    initialTab: DesktopTab,
    isScreenActive: Boolean,
    onBack: () -> Unit,
    onRequestMicAndRun: (() -> Unit) -> Unit,
) {
    val c = LocalRosieColors.current
    val lifecycleOwner = LocalContext.current as? LifecycleOwner

    var tab by rememberSaveable(initialTab) { mutableStateOf(initialTab) }
    var agentPipEnabled by rememberSaveable { mutableStateOf(false) }
    var appInForeground by remember { mutableStateOf(true) }

    DisposableEffect(lifecycleOwner) {
        if (lifecycleOwner == null) return@DisposableEffect onDispose {}
        val obs = LifecycleEventObserver { _, event ->
            when (event) {
                Lifecycle.Event.ON_RESUME -> appInForeground = true
                Lifecycle.Event.ON_PAUSE, Lifecycle.Event.ON_STOP -> appInForeground = false
                else -> Unit
            }
        }
        lifecycleOwner.lifecycle.addObserver(obs)
        onDispose { lifecycleOwner.lifecycle.removeObserver(obs) }
    }

    val shouldStream = isScreenActive && appInForeground && state.connected &&
        (tab == DesktopTab.LIVE_SCREEN || (tab == DesktopTab.AGENT && agentPipEnabled))

    DisposableEffect(shouldStream, state.connected) {
        if (shouldStream) {
            controller.hub.startScreenStream()
        } else {
            controller.hub.stopScreenStream()
        }
        onDispose {
            controller.hub.stopScreenStream()
        }
    }

    val maxContentWidth = if (tab == DesktopTab.LIVE_SCREEN) 1180.dp else RosieDimens.MaxReadingWidth

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding()
            .imePadding(),
    ) {
        RosieSubScreenTopBar(
            title = "Desktop Control",
            subtitle = if (state.connected) "${state.cfg.host} · ${state.rttMs.toInt()} ms" else "Desktop offline",
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.WORKFLOW,
                    contentDescription = "Workflows",
                    onClick = { controller.push(RosieRoute.Workflows) },
                )
            },
        )

        RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth) {
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = RosieDimens.Gutter, vertical = 6.dp),
                contentAlignment = Alignment.Center,
            ) {
                RosieSegmentedPill(
                    labels = listOf("Live Screen", "Agent", "Lapel Mic"),
                    selectedIndex = when (tab) {
                        DesktopTab.LIVE_SCREEN -> 0
                        DesktopTab.AGENT -> 1
                        DesktopTab.LAPEL_MIC -> 2
                    },
                    onSelect = { idx ->
                        tab = when (idx) {
                            0 -> DesktopTab.LIVE_SCREEN
                            1 -> DesktopTab.AGENT
                            else -> DesktopTab.LAPEL_MIC
                        }
                    },
                    fillWidth = true,
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }

        RosieResponsiveFrame(maxWidth = maxContentWidth, modifier = Modifier.weight(1f)) {
            val reduceMotion = LocalRosieReduceMotion.current
            AnimatedContent(
                targetState = tab,
                transitionSpec = {
                    val dur = if (reduceMotion) 70 else 190
                    fadeIn(tween(dur)) togetherWith fadeOut(tween((dur - 30).coerceAtLeast(40)))
                },
                label = "desktopTab",
            ) { activeTab ->
                when (activeTab) {
                    DesktopTab.LIVE_SCREEN -> LiveScreenWorkspace(
                        state = state,
                        controller = controller,
                        isScreenActive = isScreenActive && appInForeground,
                        onRequestMicAndRun = onRequestMicAndRun,
                        modifier = Modifier.fillMaxSize(),
                    )

                    DesktopTab.AGENT -> AgentControlBody(
                        state = state,
                        controller = controller,
                        isScreenActive = isScreenActive,
                        pipEnabled = agentPipEnabled,
                        onTogglePip = { agentPipEnabled = !agentPipEnabled },
                        onExpandLive = { tab = DesktopTab.LIVE_SCREEN },
                        onRequestMicAndRun = onRequestMicAndRun,
                        modifier = Modifier.fillMaxSize(),
                    )

                    DesktopTab.LAPEL_MIC -> LapelMicBody(
                        state = state,
                        controller = controller,
                        isScreenActive = isScreenActive,
                        onRequestMicAndRun = onRequestMicAndRun,
                        modifier = Modifier.fillMaxSize(),
                    )
                }
            }
        }
    }
}

@Composable
private fun AgentControlBody(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    pipEnabled: Boolean,
    onTogglePip: () -> Unit,
    onExpandLive: () -> Unit,
    onRequestMicAndRun: (() -> Unit) -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val snap = state.agentSnap
    var prompt by rememberSaveable { mutableStateOf("") }
    var approvalCode by remember(state.pendingApproval?.reqId) {
        mutableStateOf(state.pendingApproval?.tier2Code.orEmpty())
    }

    val agentMascotState = when (snap.state) {
        VwpProtocol.AGENT_RUNNING, VwpProtocol.AGENT_WATCHING -> MascotState.POLISHING
        VwpProtocol.AGENT_PAUSED -> MascotState.PAUSED
        VwpProtocol.AGENT_CONFIRMING, VwpProtocol.AGENT_ASKING, VwpProtocol.AGENT_FAILED -> MascotState.ALERT
        VwpProtocol.AGENT_DONE -> MascotState.SENT
        else -> MascotState.IDLE
    }
    val stateLabel = VwpProtocol.agentStateName(snap.state)
    val stateTint = when (snap.state) {
        VwpProtocol.AGENT_RUNNING, VwpProtocol.AGENT_WATCHING -> c.sage
        VwpProtocol.AGENT_PAUSED, VwpProtocol.AGENT_CONFIRMING, VwpProtocol.AGENT_ASKING -> c.amber
        VwpProtocol.AGENT_FAILED -> c.coral
        else -> c.inkSecondary
    }

    Column(modifier = modifier.fillMaxWidth()) {
        Column(
            modifier = Modifier
                .weight(1f)
                .fillMaxWidth()
                .verticalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
            verticalArrangement = Arrangement.spacedBy(14.dp),
        ) {
            // Optional Live PiP Monitor so you can watch Rosie work in real time
            AnimatedVisibility(visible = pipEnabled && state.connected) {
                LiveScreenMiniPip(
                    compositor = controller.hub.screenCompositor,
                    hwDecoder = controller.hub.hwVideoDecoder,
                    negotiatedCodec = state.negotiatedScreenCodec,
                    isUdpActive = state.isUdpMediaActive,
                    rttMs = state.rttMs,
                    onExpand = onExpandLive,
                )
            }

            // Live Agent Status Card
            RosieGroupedSection {
                Column(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(18.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    if (!pipEnabled) {
                        RosieMascotHost(
                            state = agentMascotState,
                            paletteName = state.cfg.palette,
                            personality = state.cfg.mascotPersonality,
                            colorMode = state.cfg.mascotColorMode,
                            privacyHalo = if (state.pendingApproval != null) VwpProtocol.HALO_APPROVAL else state.privacyHalo,
                            drawHalo = false,
                            radiusFraction = 0.41f,
                            active = isScreenActive,
                            modifier = Modifier.size(84.dp),
                        )
                        Spacer(Modifier.height(10.dp))
                    }
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RosieBadge(text = stateLabel, tint = stateTint, background = stateTint.copy(alpha = 0.14f))
                        if (snap.maxSteps > 0) {
                            RosieBadge(text = "Step ${snap.step}/${snap.maxSteps}")
                        }
                        if (snap.channel.isNotBlank()) {
                            RosieBadge(text = snap.channel)
                        }
                    }
                    if (snap.statusLine.isNotBlank()) {
                        Spacer(Modifier.height(10.dp))
                        Text(
                            text = snap.statusLine,
                            style = RosieType.RowTitle,
                            color = c.inkPrimary,
                            textAlign = TextAlign.Center,
                        )
                    }
                    if (snap.promptText.isNotBlank()) {
                        Spacer(Modifier.height(6.dp))
                        Text(
                            text = snap.promptText,
                            style = RosieType.Subtitle,
                            color = c.inkSecondary,
                            textAlign = TextAlign.Center,
                        )
                    } else if (!state.isAgentActive) {
                        Spacer(Modifier.height(6.dp))
                        Text(
                            text = "Describe a desktop or browser task below to let Rosie handle it.",
                            style = RosieType.Subtitle,
                            color = c.inkSecondary,
                            textAlign = TextAlign.Center,
                        )
                    }

                    Spacer(Modifier.height(14.dp))
                    Row(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        if (state.connected) {
                            RosieChip(
                                text = if (pipEnabled) "Hide Live View" else "Watch Live",
                                icon = RosieIconId.EYE,
                                selected = pipEnabled,
                                onClick = onTogglePip,
                            )
                        }
                        if (state.isAgentActive) {
                            val isPaused = snap.state == VwpProtocol.AGENT_PAUSED
                            RosieSecondaryButton(
                                text = if (isPaused) "Resume" else "Pause",
                                icon = if (isPaused) RosieIconId.PLAY else RosieIconId.PAUSE,
                                onClick = {
                                    controller.hub.sendAgentCommand(if (isPaused) "resume" else "pause")
                                },
                            )
                            RosieSecondaryButton(
                                text = "Stop",
                                icon = RosieIconId.STOP,
                                tint = c.coral,
                                onClick = { controller.hub.sendAgentCommand("stop") },
                            )
                        }
                    }
                }
            }

            // Quick Task Starters when Idle
            if (!state.isAgentActive && state.connected) {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .horizontalScroll(rememberScrollState()),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    AGENT_QUICK_PROMPTS.forEach { preset ->
                        RosieChip(
                            text = preset,
                            selected = false,
                            onClick = { prompt = preset },
                        )
                    }
                }
            }

            // Inline Tier-2 Approval Card (when pending)
            val req = state.pendingApproval
            if (req != null) {
                RosieGroupedSection(title = "Tier-2 approval required") {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Text(text = req.action, style = RosieType.RowTitleMedium, color = c.amber)
                        val info = listOf(req.target, req.detail).filter { it.isNotBlank() }.joinToString("\n")
                        if (info.isNotBlank()) {
                            Text(text = info, style = RosieType.Subtitle, color = c.inkSecondary)
                        }
                        RosieTextField(
                            value = approvalCode,
                            onValueChange = { approvalCode = it },
                            label = "Confirmation code",
                            placeholder = "Code",
                        )
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.spacedBy(10.dp, Alignment.End),
                        ) {
                            RosieSecondaryButton(
                                text = "Deny",
                                tint = c.coral,
                                onClick = { controller.hub.submitApproval(false, "") },
                            )
                            RosiePrimaryButton(
                                text = "Approve",
                                containerColor = c.sage,
                                onClick = { controller.hub.submitApproval(true, approvalCode) },
                            )
                        }
                    }
                }
            }

            // Real-Time Step Activity Feed
            if (state.agentStepLog.isNotEmpty()) {
                RosieGroupedSection(title = "Activity feed") {
                    Column(
                        modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        state.agentStepLog.asReversed().take(10).forEach { entry ->
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.Top,
                                horizontalArrangement = Arrangement.spacedBy(10.dp),
                            ) {
                                Surface(
                                    shape = RoundedCornerShape(8.dp),
                                    color = c.composer,
                                ) {
                                    Text(
                                        text = if (entry.step > 0) "#${entry.step}" else "•",
                                        style = RosieType.MonoCaption,
                                        color = c.accent,
                                        modifier = Modifier.padding(horizontal = 7.dp, vertical = 3.dp),
                                    )
                                }
                                Column(modifier = Modifier.weight(1f)) {
                                    Text(
                                        text = entry.summary,
                                        style = RosieType.Subtitle,
                                        color = c.inkPrimary,
                                        maxLines = 2,
                                        overflow = TextOverflow.Ellipsis,
                                    )
                                    if (entry.channel.isNotBlank()) {
                                        Text(
                                            text = "${VwpProtocol.agentStateName(entry.state)} · ${entry.channel}",
                                            style = RosieType.Caption,
                                            color = c.inkMuted,
                                        )
                                    }
                                }
                            }
                        }
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.End,
                        ) {
                            RosieChip(
                                text = "Clear log",
                                selected = false,
                                onClick = { controller.hub.clearAgentStepLog() },
                            )
                        }
                    }
                }
            }

            if (snap.lastNotice.isNotBlank()) {
                RosieGroupedSection(title = "Latest update") {
                    Text(
                        text = snap.lastNotice,
                        style = RosieType.Subtitle,
                        color = c.inkSecondary,
                        modifier = Modifier.padding(16.dp),
                    )
                }
            }
        }

        // Run / Steer Capsule at Bottom (with Voice Steer shortcut!)
        Surface(
            shape = RoundedCornerShape(RosieDimens.RadiusComposer),
            color = c.composer,
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 14.dp, vertical = 10.dp),
        ) {
            Row(
                modifier = Modifier.padding(start = 16.dp, end = 6.dp, top = 6.dp, bottom = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Box(modifier = Modifier.weight(1f)) {
                    if (prompt.isEmpty()) {
                        Text(
                            text = if (state.isAgentActive) "Steer the active task…" else "Start a desktop task…",
                            style = RosieType.Prose,
                            color = c.inkMuted,
                        )
                    }
                    BasicTextField(
                        value = prompt,
                        onValueChange = { prompt = it },
                        maxLines = 3,
                        textStyle = RosieType.Prose.copy(color = c.inkPrimary),
                        cursorBrush = SolidColor(c.accent),
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
                Spacer(Modifier.width(6.dp))
                RosieIconCircleButton(
                    icon = RosieIconId.MIC,
                    contentDescription = "Voice command",
                    containerColor = c.elevated,
                    size = 38.dp,
                    iconSize = 18.dp,
                    onClick = {
                        onRequestMicAndRun {
                            controller.push(RosieRoute.VoiceLive)
                        }
                    },
                )
                Spacer(Modifier.width(6.dp))
                Surface(
                    onClick = {
                        val p = prompt.trim()
                        if (p.isNotEmpty()) {
                            controller.hub.sendAgentCommand(if (state.isAgentActive) "steer" else "run", p)
                            prompt = ""
                        }
                    },
                    enabled = prompt.trim().isNotEmpty() && state.connected,
                    shape = CircleShape,
                    color = if (prompt.trim().isNotEmpty() && state.connected) c.accent else c.elevated,
                    modifier = Modifier.size(40.dp),
                ) {
                    Box(contentAlignment = Alignment.Center) {
                        RosieIcon(
                            id = RosieIconId.ARROW_UP,
                            tint = if (prompt.trim().isNotEmpty() && state.connected) c.inkOnAccent else c.inkMuted,
                            size = 20.dp,
                        )
                    }
                }
            }
        }
    }
}

@Composable
private fun LapelMicBody(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onRequestMicAndRun: (() -> Unit) -> Unit,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    val isDictating = state.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE
    val preview = state.livePreview?.words?.joinToString(" ") { it.text }?.trim().orEmpty()

    Column(
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 24.dp, vertical = 16.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Spacer(Modifier.weight(0.6f))

        RosieMascotHost(
            state = if (isDictating) MascotState.LISTENING else state.mascotState,
            paletteName = state.cfg.palette,
            personality = state.cfg.mascotPersonality,
            colorMode = state.cfg.mascotColorMode,
            privacyHalo = state.privacyHalo,
            drawHalo = false,
            radiusFraction = 0.41f,
            active = isScreenActive,
            audioBus = controller.audioBus,
            listenToAudio = true,
            onTap = {
                onRequestMicAndRun {
                    controller.hub.startRemoteDictate()
                    controller.refresh()
                }
            },
            modifier = Modifier.size(144.dp),
        )

        Spacer(Modifier.height(14.dp))
        Text(
            text = if (isDictating) "Dictating to desktop" else "Wireless lapel mic",
            style = RosieType.ScreenTitle,
            color = c.inkPrimary,
        )
        Spacer(Modifier.height(6.dp))
        Text(
            text = if (isDictating) {
                "Speak naturally — your words will be typed directly into your focused desktop window."
            } else {
                "Tap Rosie to speak into your phone and type cleanly on your computer."
            },
            style = RosieType.Subtitle,
            color = c.inkSecondary,
            textAlign = TextAlign.Center,
        )

        Spacer(Modifier.height(22.dp))

        if (preview.isNotBlank()) {
            RosieGroupedSection(title = "Live preview") {
                Text(
                    text = preview,
                    style = RosieType.Prose,
                    color = c.inkPrimary,
                    modifier = Modifier.padding(16.dp),
                )
            }
        } else if (state.lastRemoteDictation.isNotBlank()) {
            RosieGroupedSection(title = "Last typed on desktop") {
                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .padding(16.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(10.dp),
                ) {
                    Text(
                        text = state.lastRemoteDictation,
                        style = RosieType.Prose,
                        color = c.inkSecondary,
                        modifier = Modifier.weight(1f),
                    )
                    RosieIconCircleButton(
                        icon = RosieIconId.COPY,
                        contentDescription = "Copy text",
                        containerColor = c.elevated,
                        size = 34.dp,
                        iconSize = 16.dp,
                        onClick = {
                            clipboard.setText(AnnotatedString(state.lastRemoteDictation))
                            controller.showToast("Copied")
                        },
                    )
                }
            }
        }

        Spacer(Modifier.weight(1f))

        RosiePrimaryButton(
            text = if (isDictating) "Finish & type on desktop" else "Start desktop dictation",
            icon = if (isDictating) RosieIconId.STOP else RosieIconId.MIC,
            enabled = state.connected,
            onClick = {
                onRequestMicAndRun {
                    controller.hub.startRemoteDictate()
                    controller.refresh()
                }
            },
            modifier = Modifier
                .fillMaxWidth()
                .padding(bottom = 14.dp),
        )
    }
}
