package dev.rosie.android.ui.screens

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.asPaddingValues
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.navigationBars
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBars
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.itemsIndexed
import androidx.compose.foundation.lazy.rememberLazyListState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.derivedStateOf
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.DesktopTab
import dev.rosie.android.core.MeetingTab
import dev.rosie.android.core.ModelStudioTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieSessionHub
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.ComposerToolsPopover
import dev.rosie.android.ui.components.ModelPickerPopover
import dev.rosie.android.ui.components.RenameThreadDialog
import dev.rosie.android.ui.components.RosieBottomEdgeGlow
import dev.rosie.android.ui.components.RosieComposer
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieMarkdownText
import dev.rosie.android.ui.components.RosieMascotHost
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieResponsiveFrame
import dev.rosie.android.ui.components.RosieStatusBanner
import dev.rosie.android.ui.components.ThreadOverflowPopover
import dev.rosie.android.ui.components.thinkingOverrideLabel
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Full-Bleed Chat Home & Active Conversation Screen (Phone + Tablet).
 *
 * Key visual polish:
 *  - Messages flow CONTINUOUSLY under the floating top bar and floating bottom composer with
 *    silky vertical obsidian edge-fade scrims (zero abrupt top/bottom hard-clipping!)
 *  - Rosie's Living Wild Rose sits directly inside the composer's right Voice action circle
 *    (keeping the top bar whisper-clean!) and blooms as the crisp halo-free centerpiece on Empty State
 *  - Custom GPU-rendered spring-animated floating menus (`ModelPickerPopover`, `ComposerToolsPopover`, `ThreadOverflowPopover`)
 */
@Composable
fun ChatScreen(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onOpenDrawer: () -> Unit,
    onRequestMicAndRun: (() -> Unit) -> Unit,
) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    val scope = rememberCoroutineScope()

    var draft by rememberSaveable { mutableStateOf("") }
    var showModelMenu by remember { mutableStateOf(false) }
    var showToolsMenu by remember { mutableStateOf(false) }
    var showOverflowMenu by remember { mutableStateOf(false) }
    var showRenameDialog by remember { mutableStateOf(false) }

    val win = state.activeWindow
    val isEmptyThread = win.messages.isEmpty() && !state.isChatInFlight && state.streamingMarkdown.isBlank()
    val isIncognito = state.cfg.incognito || win.incognito
    val isBusy = state.isChatInFlight || state.isTtsSpeaking
    val isQuickMicListening = state.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT
    val hasBanner = state.pendingApproval != null || state.meetingLive.active || state.isAgentActive

    val listState = rememberLazyListState()
    val showScrollDown by remember {
        derivedStateOf {
            if (isEmptyThread) false
            else {
                val lastVisible = listState.layoutInfo.visibleItemsInfo.lastOrNull()?.index ?: 0
                val total = listState.layoutInfo.totalItemsCount
                total > 0 && lastVisible < total - 2
            }
        }
    }

    LaunchedEffect(win.id, win.messages.size, state.streamingMarkdown.isNotEmpty()) {
        if (!isEmptyThread) {
            val target = listState.layoutInfo.totalItemsCount - 1
            if (target >= 0) {
                listState.animateScrollToItem(target)
            }
        }
    }

    val statusTop = WindowInsets.statusBars.asPaddingValues().calculateTopPadding()
    val navBottom = WindowInsets.navigationBars.asPaddingValues().calculateBottomPadding()

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .imePadding(),
    ) {
        // 1) Pure-GPU Fluid Silk Edge Horizon ONLY on Empty State — blends out smoothly when chatting begins!
        RosieBottomEdgeGlow(
            paletteName = state.cfg.palette,
            intensity = state.cfg.glowIntensity,
            active = isScreenActive && isEmptyThread,
            customRevision = state.customColorRevision,
            peakScale = 0.24f,
            audioBus = controller.audioBus,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .fillMaxWidth()
                .height(230.dp),
        )

        // 2) Full-Bleed Content Layer — flows seamlessly underneath floating Top Bar & Composer!
        Box(
            modifier = Modifier.fillMaxSize(),
            contentAlignment = Alignment.TopCenter,
        ) {
            if (isEmptyThread) {
                RosieResponsiveFrame(
                    maxWidth = RosieDimens.MaxReadingWidth,
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(top = statusTop + 62.dp, bottom = navBottom + 130.dp),
                ) {
                    ChatEmptyHero(
                        state = state,
                        controller = controller,
                        isIncognito = isIncognito,
                        isScreenActive = isScreenActive,
                        onSuggestionClick = { text -> draft = text },
                        onStartVoiceLive = {
                            onRequestMicAndRun { controller.push(RosieRoute.VoiceLive) }
                        },
                    )
                }
            } else {
                LazyColumn(
                    state = listState,
                    contentPadding = PaddingValues(
                        start = RosieDimens.ProseGutter,
                        end = RosieDimens.ProseGutter,
                        top = statusTop + (if (hasBanner) 120.dp else 72.dp),
                        bottom = navBottom + 104.dp,
                    ),
                    verticalArrangement = Arrangement.spacedBy(24.dp),
                    modifier = Modifier
                        .widthIn(max = RosieDimens.MaxReadingWidth)
                        .fillMaxSize(),
                ) {
                    itemsIndexed(win.messages, key = { _, m -> m.id }) { idx, msg ->
                        val isLastAssistant = msg.role == ChatSessionStore.Role.ASSISTANT &&
                            idx == win.messages.lastIndex && !state.isChatInFlight
                        if (msg.role == ChatSessionStore.Role.USER) {
                            UserMessageBubble(text = msg.text)
                        } else {
                            AssistantMessageBlock(
                                msg = msg,
                                isLast = isLastAssistant,
                                onCopy = { clipboard.setText(AnnotatedString(msg.text)) },
                                onListen = { controller.hub.replayReply(msg.text) },
                                onRetry = { controller.retryLastMessage() },
                                onOpenTask = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.AGENT)) },
                                onCitationClick = { controller.openCitation(it) },
                            )
                        }
                    }

                    if (state.isChatInFlight || state.streamingMarkdown.isNotBlank()) {
                        item(key = "streaming_turn") {
                            StreamingAssistantBlock(
                                state = state,
                                controller = controller,
                                isScreenActive = isScreenActive,
                            )
                        }
                    }
                }
            }
        }

        // 3) Smooth Top Edge Fade Scrim (messages melt softly beneath Top Bar — ZERO hard clipping!)
        if (!isEmptyThread) {
            Box(
                modifier = Modifier
                    .align(Alignment.TopCenter)
                    .fillMaxWidth()
                    .height(statusTop + (if (hasBanner) 124.dp else 82.dp))
                    .background(
                        Brush.verticalGradient(
                            0.0f to c.canvas,
                            0.55f to c.canvas.copy(alpha = 0.88f),
                            1.0f to Color.Transparent,
                        ),
                    ),
            )
            // Smooth Bottom Edge Fade Scrim (messages flow & melt softly beneath floating Composer!)
            Box(
                modifier = Modifier
                    .align(Alignment.BottomCenter)
                    .fillMaxWidth()
                    .height(navBottom + 112.dp)
                    .background(
                        Brush.verticalGradient(
                            0.0f to Color.Transparent,
                            0.42f to c.canvas.copy(alpha = 0.82f),
                            1.0f to c.canvas,
                        ),
                    ),
            )
        }

        // 4) Floating Top Bar Overlay (clean Gemini silhouette — NO mascot clutter in header!)
        Column(
            modifier = Modifier
                .align(Alignment.TopCenter)
                .fillMaxWidth()
                .statusBarsPadding(),
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .defaultMinSize(minHeight = RosieDimens.TopBarHeight)
                    .padding(horizontal = 14.dp, vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RosieIconCircleButton(
                    icon = RosieIconId.MENU,
                    contentDescription = "Menu",
                    onClick = onOpenDrawer,
                )

                Spacer(Modifier.width(10.dp))

                Box(modifier = Modifier.weight(1f)) {
                    val modelName = state.activeChatModel?.displayName?.ifBlank { "Rosie" } ?: "Rosie"
                    val thinkingTag = if (state.activeChatThinkingCode >= 0) {
                        thinkingOverrideLabel(state.activeChatThinkingCode)
                    } else ""
                    Row(
                        modifier = Modifier
                            .clip(CircleShape)
                            .clickable { showModelMenu = true }
                            .padding(horizontal = 8.dp, vertical = 8.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        Text(
                            text = modelName,
                            style = RosieType.RowTitleMedium,
                            color = c.inkPrimary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.widthIn(max = 180.dp),
                        )
                        if (thinkingTag.isNotEmpty()) {
                            Spacer(Modifier.width(5.dp))
                            Text(
                                text = thinkingTag,
                                style = RosieType.RowTitle,
                                color = c.inkSecondary,
                                maxLines = 1,
                            )
                        }
                        Spacer(Modifier.width(3.dp))
                        RosieIcon(id = RosieIconId.CHEVRON_DOWN, tint = c.inkSecondary, size = 16.dp)
                    }

                    ModelPickerPopover(
                        expanded = showModelMenu,
                        onDismiss = { showModelMenu = false },
                        models = state.modelRegistry.models,
                        activeModelId = state.activeChatModel?.id ?: "",
                        activeThinkingCode = state.activeChatThinkingCode,
                        onSelectModel = { controller.selectChatModel(it) },
                        onSelectThinking = { controller.setChatThinkingOverride(it) },
                        onOpenModelStudio = { controller.push(RosieRoute.SettingsModelStudio(ModelStudioTab.BINDINGS)) },
                        paletteName = state.cfg.palette,
                        customRevision = state.customColorRevision,
                    )
                }

                if (isEmptyThread) {
                    RosieIconCircleButton(
                        icon = RosieIconId.INCOGNITO,
                        contentDescription = "Toggle incognito",
                        tint = if (isIncognito) c.incognito else c.inkSecondary,
                        containerColor = if (isIncognito) c.incognito.copy(alpha = 0.16f) else c.container,
                        onClick = { controller.toggleActiveIncognito() },
                    )
                } else {
                    RosieIconCircleButton(
                        icon = RosieIconId.COMPOSE,
                        contentDescription = "New chat",
                        onClick = { controller.startNewChat(incognito = false) },
                    )
                    Spacer(Modifier.width(8.dp))
                    Box {
                        RosieIconCircleButton(
                            icon = RosieIconId.MORE_HORIZ,
                            contentDescription = "Thread actions",
                            onClick = { showOverflowMenu = true },
                        )
                        ThreadOverflowPopover(
                            expanded = showOverflowMenu,
                            onDismiss = { showOverflowMenu = false },
                            pinned = win.pinned,
                            onTogglePin = { controller.togglePinThread(win.id) },
                            onRename = { showRenameDialog = true },
                            onCopyAll = {
                                val dump = win.messages.joinToString("\n\n") { m ->
                                    val who = if (m.role == ChatSessionStore.Role.USER) "You" else "Rosie"
                                    "$who: ${m.text}"
                                }
                                clipboard.setText(AnnotatedString(dump))
                                controller.showToast("Conversation copied")
                            },
                            onClear = { controller.clearThread(win.id) },
                            onDelete = { controller.deleteThread(win.id) },
                            paletteName = state.cfg.palette,
                            customRevision = state.customColorRevision,
                        )
                    }
                }
            }

            if (hasBanner) {
                RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth) {
                    Column(modifier = Modifier.padding(horizontal = 14.dp)) {
                        if (state.pendingApproval != null) {
                            RosieStatusBanner(
                                label = "Approval needed: ${state.pendingApproval.action}",
                                dotColor = c.amber,
                                actionLabel = "Review",
                                onClick = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.AGENT)) },
                                modifier = Modifier.padding(vertical = 4.dp),
                            )
                        } else if (state.meetingLive.active) {
                            RosieStatusBanner(
                                label = "Meeting live · ${state.meetingLive.segments} segments",
                                dotColor = c.accentPrimaryRaw,
                                actionLabel = "Open",
                                onClick = { controller.openWorkspace(RosieRoute.Meetings(MeetingTab.LIVE)) },
                                modifier = Modifier.padding(vertical = 4.dp),
                            )
                        } else if (state.isAgentActive) {
                            val stepLabel = if (state.agentSnap.maxSteps > 0) {
                                "Step ${state.agentSnap.step}/${state.agentSnap.maxSteps}"
                            } else "Running"
                            RosieStatusBanner(
                                label = "Desktop task · ${state.agentSnap.statusLine.ifBlank { stepLabel }}",
                                dotColor = c.sage,
                                actionLabel = "Inspect",
                                onClick = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.AGENT)) },
                                modifier = Modifier.padding(vertical = 4.dp),
                            )
                        }
                    }
                }
            }
        }

        // 5) Floating Bottom Composer Overlay + Scroll-to-Bottom Pill
        Column(
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .fillMaxWidth()
                .navigationBarsPadding(),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            AnimatedVisibility(
                visible = showScrollDown,
                enter = fadeIn(),
                exit = fadeOut(),
            ) {
                Box(modifier = Modifier.padding(bottom = 8.dp)) {
                    RosieIconCircleButton(
                        icon = RosieIconId.ARROW_DOWN,
                        contentDescription = "Scroll to bottom",
                        containerColor = c.elevated,
                        size = 38.dp,
                        onClick = {
                            scope.launch {
                                val last = listState.layoutInfo.totalItemsCount - 1
                                if (last >= 0) listState.animateScrollToItem(last)
                            }
                        },
                    )
                }
            }

            RosieResponsiveFrame(maxWidth = RosieDimens.MaxReadingWidth) {
                Column {
                    val previewText = state.livePreview?.words?.joinToString(" ") { it.text }?.trim().orEmpty()
                    AnimatedVisibility(visible = isQuickMicListening || previewText.isNotBlank()) {
                        Surface(
                            shape = RoundedCornerShape(16.dp),
                            color = c.container,
                            modifier = Modifier
                                .fillMaxWidth()
                                .padding(horizontal = 16.dp, vertical = 4.dp),
                        ) {
                            Row(
                                modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                RosieIcon(id = RosieIconId.MIC, tint = c.accent, size = 16.dp)
                                Spacer(Modifier.width(10.dp))
                                Text(
                                    text = previewText.ifBlank { "Listening…" },
                                    style = RosieType.Subtitle,
                                    color = c.inkPrimary,
                                    maxLines = 2,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.weight(1f),
                                )
                            }
                        }
                    }

                    Box {
                        RosieComposer(
                            text = draft,
                            onTextChange = { draft = it },
                            onSend = {
                                val toSend = draft
                                draft = ""
                                controller.sendComposerMessage(toSend)
                            },
                            onVoiceLive = {
                                onRequestMicAndRun { controller.push(RosieRoute.VoiceLive) }
                            },
                            onQuickMic = {
                                onRequestMicAndRun {
                                    controller.hub.startVoiceChatCapture()
                                    controller.refresh()
                                }
                            },
                            onStop = { controller.stopActiveTurn() },
                            onToolsClick = { showToolsMenu = true },
                            mode = state.composerMode,
                            onModeChange = { controller.setComposerMode(it) },
                            showModePill = isEmptyThread,
                            incognito = isIncognito,
                            isBusy = isBusy,
                            isMicListening = isQuickMicListening,
                            attachedDocTitle = state.attachedVaultDoc?.title,
                            onClearAttachment = { controller.clearAttachedVaultDoc() },
                            paletteName = state.cfg.palette,
                            customRevision = state.customColorRevision,
                            mascotState = state.mascotState,
                            mascotPersonality = state.cfg.mascotPersonality,
                            mascotColorMode = state.cfg.mascotColorMode,
                            privacyHalo = state.privacyHalo,
                            audioBus = controller.audioBus,
                            isScreenActive = isScreenActive,
                        )

                        ComposerToolsPopover(
                            expanded = showToolsMenu,
                            onDismiss = { showToolsMenu = false },
                            incognito = isIncognito,
                            thinkingLabel = thinkingOverrideLabel(state.activeChatThinkingCode),
                            onOpenLiveDesktop = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.LIVE_SCREEN)) },
                            onAttachVaultNote = { controller.openWorkspace(RosieRoute.Vault) },
                            onDictateToDesktop = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.LAPEL_MIC)) },
                            onRunWorkflow = { controller.openWorkspace(RosieRoute.Workflows) },
                            onCycleThinking = { controller.cycleChatThinking() },
                            onToggleIncognito = { controller.toggleActiveIncognito() },
                            paletteName = state.cfg.palette,
                            customRevision = state.customColorRevision,
                        )
                    }
                }
            }
        }
    }

    if (showRenameDialog) {
        RenameThreadDialog(
            initialTitle = win.title,
            onDismiss = { showRenameDialog = false },
            onConfirm = { newTitle ->
                controller.renameThread(win.id, newTitle)
                showRenameDialog = false
            },
            paletteName = state.cfg.palette,
        )
    }
}

@Composable
private fun ChatEmptyHero(
    state: RosieUiState,
    controller: RosieAppController,
    isIncognito: Boolean,
    isScreenActive: Boolean,
    onSuggestionClick: (String) -> Unit,
    onStartVoiceLive: () -> Unit,
) {
    val c = LocalRosieColors.current
    val headline = when {
        !state.cfg.isConfigured -> "Connect to your desktop"
        isIncognito -> "Off the record"
        else -> "What's on your mind?"
    }
    val subline = when {
        !state.cfg.isConfigured -> "Pair once via QR code or link to unlock private local chat, Meetings, Drop-Vault, and desktop tasks."
        !state.connected -> "Desktop offline · reconnecting"
        isIncognito -> "Nothing in this chat is saved to disk"
        else -> null
    }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .padding(horizontal = 24.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Spacer(Modifier.weight(1.05f))

        // Crisp halo-free living Wild Rose centerpiece
        RosieMascotHost(
            state = state.mascotState,
            paletteName = state.cfg.palette,
            personality = state.cfg.mascotPersonality,
            colorMode = state.cfg.mascotColorMode,
            privacyHalo = state.privacyHalo,
            drawHalo = false,
            radiusFraction = 0.40f,
            active = isScreenActive,
            audioBus = controller.audioBus,
            listenToAudio = true,
            onTap = onStartVoiceLive,
            modifier = Modifier.size(132.dp),
        )

        Spacer(Modifier.height(14.dp))

        Text(
            text = headline,
            style = RosieType.Display,
            color = c.inkPrimary,
            textAlign = TextAlign.Center,
        )

        if (!subline.isNullOrBlank()) {
            Spacer(Modifier.height(8.dp))
            Text(
                text = subline,
                style = RosieType.Subtitle,
                color = if (isIncognito) c.incognito else c.inkSecondary,
                textAlign = TextAlign.Center,
                modifier = Modifier.widthIn(max = 380.dp),
            )
        }

        if (!state.cfg.isConfigured) {
            Spacer(Modifier.height(22.dp))
            RosiePrimaryButton(
                text = "Pair desktop",
                icon = RosieIconId.QR_CODE,
                onClick = { controller.push(RosieRoute.SettingsServer) },
            )
        }

        Spacer(Modifier.weight(1.0f))

        if (state.cfg.isConfigured) {
            Column(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(bottom = 8.dp),
                verticalArrangement = Arrangement.spacedBy(2.dp),
            ) {
                QuietSuggestionRow(
                    icon = RosieIconId.DESKTOP,
                    text = "View & control my live desktop",
                    onClick = { controller.openWorkspace(RosieRoute.DesktopControl(DesktopTab.LIVE_SCREEN)) },
                )
                QuietSuggestionRow(
                    icon = RosieIconId.MEETINGS,
                    text = "Start a live desktop meeting & summary",
                    onClick = { controller.openWorkspace(RosieRoute.Meetings(MeetingTab.LIVE)) },
                )
                QuietSuggestionRow(
                    icon = RosieIconId.VAULT,
                    text = "Summarize my latest Drop-Vault notes",
                    onClick = { onSuggestionClick("Summarize my latest Drop-Vault notes") },
                )
            }
        }
    }
}

@Composable
private fun QuietSuggestionRow(
    icon: RosieIconId,
    text: String,
    onClick: () -> Unit,
) {
    val c = LocalRosieColors.current
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(12.dp))
            .clickable(onClick = onClick)
            .padding(horizontal = 6.dp, vertical = 11.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RosieIcon(id = icon, tint = c.inkSecondary, size = 18.dp)
        Spacer(Modifier.width(14.dp))
        Text(
            text = text,
            style = RosieType.RowTitle,
            color = c.inkSecondary,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
private fun UserMessageBubble(text: String) {
    val c = LocalRosieColors.current
    Row(
        modifier = Modifier.fillMaxWidth(),
        horizontalArrangement = Arrangement.End,
    ) {
        Surface(
            shape = RoundedCornerShape(
                topStart = RosieDimens.RadiusBubble,
                topEnd = RosieDimens.RadiusBubble,
                bottomStart = RosieDimens.RadiusBubble,
                bottomEnd = 6.dp,
            ),
            color = c.composer,
            modifier = Modifier.widthIn(max = 420.dp),
        ) {
            Text(
                text = text,
                style = RosieType.Prose,
                color = c.inkPrimary,
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 11.dp),
            )
        }
    }
}

@Composable
private fun AssistantMessageBlock(
    msg: ChatSessionStore.Message,
    isLast: Boolean,
    onCopy: () -> Unit,
    onListen: () -> Unit,
    onRetry: () -> Unit,
    onOpenTask: () -> Unit,
    onCitationClick: (String) -> Unit,
) {
    val c = LocalRosieColors.current
    var copied by remember { mutableStateOf(false) }

    LaunchedEffect(copied) {
        if (copied) {
            delay(1300L)
            copied = false
        }
    }

    Column(modifier = Modifier.fillMaxWidth()) {
        RosieMarkdownText(
            markdown = msg.markdown.ifBlank { msg.text },
            thinkingTrace = msg.thinking,
            onCitationClick = onCitationClick,
        )

        if (msg.taskTag.isNotBlank()) {
            Spacer(Modifier.height(10.dp))
            Surface(
                onClick = onOpenTask,
                shape = CircleShape,
                color = c.container,
            ) {
                Row(
                    modifier = Modifier.padding(horizontal = 13.dp, vertical = 8.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    RosieIcon(id = RosieIconId.DESKTOP, tint = c.accent, size = 15.dp)
                    Spacer(Modifier.width(7.dp))
                    Text(
                        text = msg.taskTag,
                        style = RosieType.Caption,
                        color = c.inkPrimary,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                        modifier = Modifier.widthIn(max = 260.dp),
                    )
                    Spacer(Modifier.width(4.dp))
                    RosieIcon(id = RosieIconId.CHEVRON_RIGHT, tint = c.inkMuted, size = 14.dp)
                }
            }
        }

        Spacer(Modifier.height(8.dp))
        Row(
            horizontalArrangement = Arrangement.spacedBy(4.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            MessageActionIcon(
                icon = if (copied) RosieIconId.CHECK else RosieIconId.COPY,
                contentDescription = "Copy",
                tint = if (copied) c.sage else c.inkMuted,
                onClick = {
                    onCopy()
                    copied = true
                },
            )
            MessageActionIcon(
                icon = RosieIconId.VOLUME_ON,
                contentDescription = "Listen",
                tint = c.inkMuted,
                onClick = onListen,
            )
            if (isLast) {
                MessageActionIcon(
                    icon = RosieIconId.REFRESH,
                    contentDescription = "Retry",
                    tint = c.inkMuted,
                    onClick = onRetry,
                )
            }
        }
    }
}

@Composable
private fun MessageActionIcon(
    icon: RosieIconId,
    contentDescription: String,
    tint: Color,
    onClick: () -> Unit,
) {
    Box(
        modifier = Modifier
            .size(34.dp)
            .clip(CircleShape)
            .clickable(onClick = onClick),
        contentAlignment = Alignment.Center,
    ) {
        RosieIcon(id = icon, contentDescription = contentDescription, tint = tint, size = 16.dp)
    }
}

@Composable
private fun StreamingAssistantBlock(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
) {
    val c = LocalRosieColors.current
    Column(modifier = Modifier.fillMaxWidth()) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            RosieMascotHost(
                state = if (state.streamingMarkdown.isBlank()) MascotState.POLISHING else state.mascotState,
                paletteName = state.cfg.palette,
                personality = state.cfg.mascotPersonality,
                colorMode = state.cfg.mascotColorMode,
                privacyHalo = state.privacyHalo,
                drawHalo = false,
                radiusFraction = 0.42f,
                active = isScreenActive,
                audioBus = controller.audioBus,
                listenToAudio = true,
                modifier = Modifier.size(28.dp),
            )
            Spacer(Modifier.width(8.dp))
            Text(
                text = if (state.streamingMarkdown.isBlank()) "Thinking…" else "Rosie",
                style = RosieType.Caption,
                color = c.inkSecondary,
            )
        }
        if (state.streamingMarkdown.isNotBlank()) {
            Spacer(Modifier.height(8.dp))
            RosieMarkdownText(
                markdown = state.streamingMarkdown,
                isStreaming = true,
                onCitationClick = { controller.openCitation(it) },
            )
        }
    }
}
