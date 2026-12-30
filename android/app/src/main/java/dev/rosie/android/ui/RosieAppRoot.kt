package dev.rosie.android.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.ContentTransform
import androidx.compose.animation.core.CubicBezierEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.slideOutVertically
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.material3.DrawerValue
import androidx.compose.material3.ModalNavigationDrawer
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.material3.rememberDrawerState
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieNavStack
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSegmentedPill
import dev.rosie.android.ui.components.Tier2ApprovalDialog
import java.io.File
import dev.rosie.android.ui.screens.AppearanceScreen
import dev.rosie.android.ui.screens.ChatScreen
import dev.rosie.android.ui.screens.DesktopControlScreen
import dev.rosie.android.ui.screens.KeyboardSettingsScreen
import dev.rosie.android.ui.screens.MeetingDetailScreen
import dev.rosie.android.ui.screens.MeetingsScreen
import dev.rosie.android.ui.screens.ModelStudioScreen
import dev.rosie.android.ui.screens.PrivacySettingsScreen
import dev.rosie.android.ui.screens.ProfileDetailScreen
import dev.rosie.android.ui.screens.ProfilesScreen
import dev.rosie.android.ui.screens.RosieDrawerContent
import dev.rosie.android.ui.screens.ServerSettingsScreen
import dev.rosie.android.ui.screens.SettingsHubScreen
import dev.rosie.android.ui.screens.SmartHomeBridgesScreen
import dev.rosie.android.ui.screens.SmartHomeScreen
import dev.rosie.android.ui.screens.VaultReaderScreen
import dev.rosie.android.ui.screens.VaultScreen
import dev.rosie.android.ui.screens.VoiceLiveScreen
import dev.rosie.android.ui.screens.VoiceSettingsScreen
import dev.rosie.android.ui.screens.WorkflowsScreen
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieTheme
import dev.rosie.android.ui.theme.RosieType
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

// Human-paced decelerated cubic bezier: responsive onset, calm unhurried settle, zero cartoon bounce.
private val RosieHumanEase = CubicBezierEasing(0.22f, 1f, 0.36f, 1f)

/**
 * Root Jetpack Compose shell for Rosie Companion App.
 *
 * Human-paced page transitions (Push / Pop / seamless Voice Live cross-blend), OS-synced
 * Reduce Motion support, borderless Pure Obsidian theme, slide-over drawer, and Tier-2 modal.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun RosieAppRoot(
    controller: RosieAppController,
    hasMicPermission: () -> Boolean,
    onRequestMicAndRun: (() -> Unit) -> Unit,
    onScanQr: () -> Unit,
    onPasteLink: (String) -> Unit,
    onRunProbe: () -> Unit,
    onPickVaultFile: (scope: String, linkMeetingId: String) -> Unit = { _, _ -> },
    onOpenDownloadedFile: (file: File, mime: String, title: String) -> Unit = { _, _, _ -> },
) {
    val state = controller.uiState
    val drawerState = rememberDrawerState(initialValue = DrawerValue.Closed)
    val scope = rememberCoroutineScope()

    LaunchedEffect(state.toastSeq) {
        if (state.toastMessage != null) {
            delay(2400L)
            controller.clearToast()
        }
    }

    LaunchedEffect(state.downloadedFileEvent?.seq) {
        val ev = state.downloadedFileEvent ?: return@LaunchedEffect
        onOpenDownloadedFile(ev.file, ev.mime, ev.title)
        controller.clearDownloadedFileEvent()
    }

    BackHandler(enabled = drawerState.isOpen || state.nav.canPop) {
        if (drawerState.isOpen) {
            scope.launch { drawerState.close() }
        } else {
            controller.pop()
        }
    }

    RosieTheme(
        paletteName = state.cfg.palette,
        customRevision = state.customColorRevision,
        motionMode = state.cfg.motionMode,
    ) {
        val c = LocalRosieColors.current
        val reduceMotion = LocalRosieReduceMotion.current

        ModalNavigationDrawer(
            drawerState = drawerState,
            gesturesEnabled = state.nav.current == RosieRoute.ChatHome,
            scrimColor = c.scrim,
            drawerContent = {
                RosieDrawerContent(
                    state = state,
                    controller = controller,
                    isDrawerOpen = drawerState.isOpen,
                    onCloseDrawer = { scope.launch { drawerState.close() } },
                )
            },
        ) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(c.canvas),
            ) {
                val drawerClosed = drawerState.isClosed

                AnimatedContent(
                    targetState = state.nav,
                    contentKey = { it.current },
                    transitionSpec = {
                        rosieRouteTransition(
                            from = initialState,
                            to = targetState,
                            reduceMotion = reduceMotion,
                        )
                    },
                    label = "rosieRouteNav",
                ) { navSnapshot ->
                    val route = navSnapshot.current
                    val isTopRoute = route == state.nav.current

                    when (route) {
                        RosieRoute.ChatHome -> ChatScreen(
                            state = state,
                            controller = controller,
                            isScreenActive = isTopRoute && drawerClosed,
                            onOpenDrawer = { scope.launch { drawerState.open() } },
                            onRequestMicAndRun = onRequestMicAndRun,
                        )

                        RosieRoute.VoiceLive -> VoiceLiveScreen(
                            state = state,
                            controller = controller,
                            isScreenActive = isTopRoute,
                            onClose = { controller.pop() },
                        )

                        is RosieRoute.DesktopControl -> DesktopControlScreen(
                            state = state,
                            controller = controller,
                            initialTab = route.initialTab,
                            isScreenActive = isTopRoute,
                            onBack = { controller.pop() },
                            onRequestMicAndRun = onRequestMicAndRun,
                        )

                        is RosieRoute.Meetings -> MeetingsScreen(
                            state = state,
                            controller = controller,
                            initialTab = route.initialTab,
                            isScreenActive = isTopRoute,
                            onBack = { controller.pop() },
                        )

                        is RosieRoute.MeetingDetail -> MeetingDetailScreen(
                            meetingId = route.meetingId,
                            state = state,
                            controller = controller,
                            onUploadAndLink = { onPickVaultFile("private", route.meetingId) },
                            onBack = { controller.pop() },
                        )

                        RosieRoute.Workflows -> WorkflowsScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.Vault -> VaultScreen(
                            state = state,
                            controller = controller,
                            onPickFile = { targetScope -> onPickVaultFile(targetScope, "") },
                            onBack = { controller.pop() },
                        )

                        is RosieRoute.VaultReader -> VaultReaderScreen(
                            docKey = route.docKey,
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SmartHome -> SmartHomeScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SmartHomeBridges -> SmartHomeBridgesScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.Profiles -> ProfilesScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        is RosieRoute.ProfileDetail -> ProfileDetailScreen(
                            profileName = route.profileName,
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsHub -> SettingsHubScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsServer -> ServerSettingsScreen(
                            state = state,
                            controller = controller,
                            onScanQr = onScanQr,
                            onPasteLink = onPasteLink,
                            onRunProbe = onRunProbe,
                            onBack = { controller.pop() },
                        )

                        is RosieRoute.SettingsModelStudio -> ModelStudioScreen(
                            state = state,
                            controller = controller,
                            initialTab = route.initialTab,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsAppearance -> AppearanceScreen(
                            state = state,
                            controller = controller,
                            isScreenActive = isTopRoute,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsVoice -> VoiceSettingsScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsKeyboard -> KeyboardSettingsScreen(
                            state = state,
                            controller = controller,
                            hasMicPermission = hasMicPermission(),
                            onRequestMic = { onRequestMicAndRun {} },
                            onBack = { controller.pop() },
                        )

                        RosieRoute.SettingsPrivacy -> PrivacySettingsScreen(
                            state = state,
                            controller = controller,
                            onBack = { controller.pop() },
                        )
                    }
                }

                // Quiet borderless toast pill with gentle fade + rise
                val toast = state.toastMessage
                AnimatedVisibility(
                    visible = !toast.isNullOrBlank(),
                    enter = if (reduceMotion) fadeIn(tween(80)) else {
                        fadeIn(tween(180, easing = RosieHumanEase)) +
                            slideInVertically(tween(200, easing = RosieHumanEase)) { it / 2 }
                    },
                    exit = if (reduceMotion) fadeOut(tween(70)) else {
                        fadeOut(tween(180, easing = RosieHumanEase)) +
                            slideOutVertically(tween(180, easing = RosieHumanEase)) { it / 2 }
                    },
                    modifier = Modifier
                        .align(Alignment.BottomCenter)
                        .navigationBarsPadding()
                        .padding(bottom = 86.dp, start = 24.dp, end = 24.dp),
                ) {
                    Surface(
                        shape = CircleShape,
                        color = c.elevated,
                        shadowElevation = 10.dp,
                    ) {
                        Text(
                            text = toast.orEmpty(),
                            style = RosieType.Subtitle,
                            color = c.inkPrimary,
                            modifier = Modifier.padding(horizontal = 18.dp, vertical = 10.dp),
                        )
                    }
                }
            }
        }

        val req = state.pendingApproval
        if (req != null && state.nav.current !is RosieRoute.DesktopControl) {
            Tier2ApprovalDialog(
                req = req,
                onDeny = { controller.hub.submitApproval(false, "") },
                onApprove = { code -> controller.hub.submitApproval(true, code) },
            )
        }

        if (state.pendingShares.isNotEmpty()) {
            var shareScopeIdx by remember(state.pendingShares) { mutableStateOf(0) }
            var selectedMeetingId by remember(state.pendingShares) { mutableStateOf("") }
            val namesSummary = if (state.pendingShares.size == 1) {
                state.pendingShares.first().displayName
            } else {
                "${state.pendingShares.size} files (${state.pendingShares.first().displayName}…)"
            }
            RosieModalDialog(
                title = "Drop to Rosie",
                subtitle = namesSummary,
                onDismiss = { controller.dismissPendingShares() },
                footer = {
                    RosieSecondaryButton(text = "Cancel", onClick = { controller.dismissPendingShares() })
                    RosiePrimaryButton(
                        text = "Send to server",
                        onClick = {
                            val chosenScope = if (shareScopeIdx == 1) "shared" else "private"
                            controller.confirmPendingShares(chosenScope, selectedMeetingId)
                        },
                    )
                },
            ) {
                Column(verticalArrangement = Arrangement.spacedBy(14.dp)) {
                    Text(text = "Vault visibility", style = RosieType.Caption, color = c.inkSecondary)
                    RosieSegmentedPill(
                        labels = listOf("Private", "Shared"),
                        selectedIndex = shareScopeIdx,
                        fillWidth = true,
                        onSelect = { shareScopeIdx = it },
                    )
                    if (state.meetings.isNotEmpty()) {
                        Text(
                            text = "Link to meeting (optional)",
                            style = RosieType.Caption,
                            color = c.inkSecondary,
                        )
                        FlowRow(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            RosieChip(
                                text = "None",
                                selected = selectedMeetingId.isBlank(),
                                onClick = { selectedMeetingId = "" },
                            )
                            state.meetings.take(5).forEach { m ->
                                RosieChip(
                                    text = m.title.take(28),
                                    selected = selectedMeetingId == m.id,
                                    onClick = { selectedMeetingId = m.id },
                                )
                            }
                        }
                    }
                    Text(
                        text = "Uploaded directly to your Rosie server over PQ-E2EE. Nothing is synced back to this device.",
                        style = RosieType.Caption,
                        color = c.inkMuted,
                    )
                }
            }
        }
    }
}

private fun rosieRouteTransition(
    from: RosieNavStack,
    to: RosieNavStack,
    reduceMotion: Boolean,
): ContentTransform {
    if (reduceMotion) {
        return fadeIn(tween(90)) togetherWith fadeOut(tween(70))
    }

    val fromRoute = from.current
    val toRoute = to.current

    // 1) Entering Voice Live: organic upward bloom & cross-blend over Chat
    if (toRoute == RosieRoute.VoiceLive) {
        val enter = fadeIn(tween(340, easing = RosieHumanEase)) +
            scaleIn(initialScale = 0.965f, animationSpec = tween(360, easing = RosieHumanEase)) +
            slideInVertically(tween(340, easing = RosieHumanEase)) { it / 26 }
        val exit = fadeOut(tween(260, easing = RosieHumanEase)) +
            scaleOut(targetScale = 0.985f, animationSpec = tween(280, easing = RosieHumanEase))
        return ContentTransform(enter, exit, targetContentZIndex = 2f)
    }

    // 2) Exiting Voice Live: smooth dissolving blend back to Chat (never vanishes abruptly!)
    if (fromRoute == RosieRoute.VoiceLive) {
        val enter = fadeIn(tween(300, easing = RosieHumanEase)) +
            scaleIn(initialScale = 0.985f, animationSpec = tween(320, easing = RosieHumanEase))
        val exit = fadeOut(tween(300, easing = RosieHumanEase)) +
            scaleOut(targetScale = 0.965f, animationSpec = tween(300, easing = RosieHumanEase)) +
            slideOutVertically(tween(300, easing = RosieHumanEase)) { it / 28 }
        return ContentTransform(enter, exit, targetContentZIndex = 0f)
    }

    // 3) Forward Stack Push (subtle short horizontal glide + depth recede)
    if (to.entries.size > from.entries.size) {
        val enter = fadeIn(tween(260, easing = RosieHumanEase)) +
            slideInHorizontally(tween(280, easing = RosieHumanEase)) { (it * 0.055f).toInt() }
        val exit = fadeOut(tween(210, easing = RosieHumanEase)) +
            slideOutHorizontally(tween(240, easing = RosieHumanEase)) { -(it * 0.025f).toInt() } +
            scaleOut(targetScale = 0.988f, animationSpec = tween(240, easing = RosieHumanEase))
        return ContentTransform(enter, exit, targetContentZIndex = 1f)
    }

    // 4) Backward Stack Pop (gentle return glide)
    if (to.entries.size < from.entries.size) {
        val enter = fadeIn(tween(250, easing = RosieHumanEase)) +
            slideInHorizontally(tween(260, easing = RosieHumanEase)) { -(it * 0.03f).toInt() } +
            scaleIn(initialScale = 0.988f, animationSpec = tween(260, easing = RosieHumanEase))
        val exit = fadeOut(tween(210, easing = RosieHumanEase)) +
            slideOutHorizontally(tween(230, easing = RosieHumanEase)) { (it * 0.055f).toInt() }
        return ContentTransform(enter, exit, targetContentZIndex = 0f)
    }

    // 5) Same-depth workspace switch: calm human cross-dissolve
    val enter = fadeIn(tween(220, easing = RosieHumanEase)) +
        scaleIn(initialScale = 0.99f, animationSpec = tween(220, easing = RosieHumanEase))
    val exit = fadeOut(tween(180, easing = RosieHumanEase))
    return enter togetherWith exit
}
