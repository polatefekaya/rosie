package dev.rosie.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.ModalDrawerSheet
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.DesktopTab
import dev.rosie.android.core.MeetingTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.core.ThreadFilter
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieLivingSurface
import dev.rosie.android.ui.components.RosieMascotHost
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

/**
 * Pure-Obsidian Slide-Over Drawer:
 *  - Living 28dp Wild Rose emblem beside "Rosie" + search + close
 *  - 6 quiet workspace items (Meetings, Desktop Control, Workflows, Drop-Vault, Smart Home, Voice Profiles)
 *  - Pinned & recent chat threads with subtle borderless pill highlight
 *  - Pinned footer with Settings gear and primary New Chat button
 */
@Composable
fun RosieDrawerContent(
    state: RosieUiState,
    controller: RosieAppController,
    isDrawerOpen: Boolean,
    onCloseDrawer: () -> Unit,
) {
    val c = LocalRosieColors.current
    var searchOpen by remember { mutableStateOf(false) }
    var searchQuery by remember { mutableStateOf("") }
    var filter by remember { mutableStateOf(ThreadFilter.ALL) }

    val filteredThreads = remember(state.windows, searchQuery, filter) {
        val base = if (searchQuery.isBlank()) {
            state.windows
        } else {
            val q = searchQuery.trim()
            state.windows.filter { w ->
                w.title.contains(q, ignoreCase = true) ||
                    w.messages.any { it.text.contains(q, ignoreCase = true) }
            }
        }
        when (filter) {
            ThreadFilter.ALL -> base
            ThreadFilter.PINNED -> base.filter { it.pinned }
            ThreadFilter.INCOGNITO -> base.filter { it.incognito }
        }
    }

    ModalDrawerSheet(
        drawerContainerColor = c.canvas,
        drawerContentColor = c.inkPrimary,
        modifier = Modifier.width(320.dp),
    ) {
        Column(
            modifier = Modifier
                .fillMaxHeight()
                .statusBarsPadding()
                .navigationBarsPadding(),
        ) {
            // Brand Header with Living Wild Rose Emblem
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 12.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                if (!searchOpen) {
                    Row(
                        modifier = Modifier.weight(1f),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RosieMascotHost(
                            state = state.mascotState,
                            paletteName = state.cfg.palette,
                            personality = state.cfg.mascotPersonality,
                            colorMode = state.cfg.mascotColorMode,
                            privacyHalo = state.privacyHalo,
                            drawHalo = false,
                            radiusFraction = 0.42f,
                            active = isDrawerOpen,
                            modifier = Modifier.size(30.dp),
                        )
                        Spacer(Modifier.width(10.dp))
                        Text(
                            text = "Rosie",
                            style = RosieType.ScreenTitle,
                            color = c.inkPrimary,
                        )
                    }
                    RosieIconCircleButton(
                        icon = RosieIconId.SEARCH,
                        contentDescription = "Search chats",
                        onClick = { searchOpen = true },
                    )
                    Spacer(Modifier.width(8.dp))
                    RosieIconCircleButton(
                        icon = RosieIconId.CLOSE,
                        contentDescription = "Close drawer",
                        onClick = onCloseDrawer,
                    )
                } else {
                    Surface(
                        shape = CircleShape,
                        color = c.composer,
                        modifier = Modifier.weight(1f),
                    ) {
                        Row(
                            modifier = Modifier.padding(horizontal = 14.dp, vertical = 10.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            RosieIcon(id = RosieIconId.SEARCH, tint = c.inkMuted, size = 17.dp)
                            Spacer(Modifier.width(8.dp))
                            Box(modifier = Modifier.weight(1f)) {
                                if (searchQuery.isEmpty()) {
                                    Text(text = "Search chats", style = RosieType.RowTitle, color = c.inkMuted)
                                }
                                BasicTextField(
                                    value = searchQuery,
                                    onValueChange = { searchQuery = it },
                                    singleLine = true,
                                    textStyle = RosieType.RowTitle.copy(color = c.inkPrimary),
                                    cursorBrush = SolidColor(c.accent),
                                    modifier = Modifier.fillMaxWidth(),
                                )
                            }
                            RosieIcon(
                                id = RosieIconId.CLOSE,
                                contentDescription = "Close search",
                                tint = c.inkSecondary,
                                size = 17.dp,
                                modifier = Modifier.clickable {
                                    searchQuery = ""
                                    searchOpen = false
                                },
                            )
                        }
                    }
                }
            }

            LazyColumn(
                modifier = Modifier
                    .weight(1f)
                    .fillMaxWidth()
                    .padding(horizontal = 10.dp),
            ) {
                item(key = "ws_group") {
                    Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                        DrawerWorkspaceItem(
                            icon = RosieIconId.MEETINGS,
                            label = "Meetings",
                            dotColor = if (state.meetingLive.active) c.accentPrimaryRaw else null,
                            count = if (!state.meetingLive.active) state.meetings.size.takeIf { it > 0 } else null,
                            active = state.nav.current is RosieRoute.Meetings || state.nav.current is RosieRoute.MeetingDetail,
                            onClick = {
                                onCloseDrawer()
                                controller.openWorkspace(RosieRoute.Meetings(MeetingTab.LIVE))
                            },
                        )
                        DrawerWorkspaceItem(
                            icon = RosieIconId.DESKTOP,
                            label = "Desktop Control",
                            dotColor = when {
                                state.pendingApproval != null -> c.amber
                                state.isScreenStreaming || state.isAgentActive -> c.sage
                                else -> null
                            },
                            active = state.nav.current is RosieRoute.DesktopControl,
                            onClick = {
                                onCloseDrawer()
                                val targetTab = if (state.pendingApproval != null || state.isAgentActive) {
                                    DesktopTab.AGENT
                                } else {
                                    DesktopTab.LIVE_SCREEN
                                }
                                controller.openWorkspace(RosieRoute.DesktopControl(targetTab))
                            },
                        )
                        DrawerWorkspaceItem(
                            icon = RosieIconId.WORKFLOW,
                            label = "Workflows",
                            count = state.workflows.size.takeIf { it > 0 },
                            active = state.nav.current == RosieRoute.Workflows,
                            onClick = {
                                onCloseDrawer()
                                controller.openWorkspace(RosieRoute.Workflows)
                            },
                        )
                        DrawerWorkspaceItem(
                            icon = RosieIconId.VAULT,
                            label = "Drop-Vault",
                            count = state.vaultDocs.size.takeIf { it > 0 },
                            active = state.nav.current == RosieRoute.Vault || state.nav.current is RosieRoute.VaultReader,
                            onClick = {
                                onCloseDrawer()
                                controller.openWorkspace(RosieRoute.Vault)
                            },
                        )
                        DrawerWorkspaceItem(
                            icon = RosieIconId.SMART_HOME,
                            label = "Smart Home",
                            count = state.iotDevices.size.takeIf { it > 0 },
                            active = state.nav.current == RosieRoute.SmartHome || state.nav.current == RosieRoute.SmartHomeBridges,
                            onClick = {
                                onCloseDrawer()
                                controller.openWorkspace(RosieRoute.SmartHome)
                            },
                        )
                        DrawerWorkspaceItem(
                            icon = RosieIconId.PROFILES,
                            label = "Voice Profiles",
                            active = state.nav.current == RosieRoute.Profiles || state.nav.current is RosieRoute.ProfileDetail,
                            onClick = {
                                onCloseDrawer()
                                controller.openWorkspace(RosieRoute.Profiles)
                            },
                        )
                    }
                }

                item(key = "ws_div") {
                    HorizontalDivider(
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 14.dp),
                        thickness = 0.5.dp,
                        color = c.hairline,
                    )
                }

                item(key = "thread_filters") {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(horizontal = 6.dp, vertical = 4.dp),
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieChip(text = "All", selected = filter == ThreadFilter.ALL, onClick = { filter = ThreadFilter.ALL })
                        RosieChip(text = "Pinned", selected = filter == ThreadFilter.PINNED, onClick = { filter = ThreadFilter.PINNED })
                        RosieChip(text = "Incognito", selected = filter == ThreadFilter.INCOGNITO, onClick = { filter = ThreadFilter.INCOGNITO })
                    }
                    Spacer(Modifier.height(6.dp))
                }

                if (filteredThreads.isEmpty()) {
                    item(key = "threads_empty") {
                        Text(
                            text = if (searchQuery.isNotBlank()) "No matching chats" else "No chats in this view",
                            style = RosieType.Subtitle,
                            color = c.inkMuted,
                            modifier = Modifier.padding(horizontal = 14.dp, vertical = 16.dp),
                        )
                    }
                } else {
                    items(filteredThreads, key = { it.id }) { win ->
                        val isSelected = win.id == state.activeWindow.id && state.nav.current == RosieRoute.ChatHome
                        val rowContent: @Composable () -> Unit = {
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clickable {
                                        onCloseDrawer()
                                        controller.selectThread(win.id)
                                    }
                                    .padding(horizontal = 14.dp, vertical = 12.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                if (win.incognito) {
                                    RosieIcon(id = RosieIconId.INCOGNITO, tint = c.incognito, size = 16.dp)
                                    Spacer(Modifier.width(10.dp))
                                }
                                Text(
                                    text = win.title,
                                    style = if (isSelected) RosieType.RowTitleMedium else RosieType.RowTitle,
                                    color = if (isSelected) c.inkPrimary else c.inkSecondary,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.weight(1f),
                                )
                                if (win.pinned) {
                                    Spacer(Modifier.width(8.dp))
                                    RosieIcon(id = RosieIconId.PIN, tint = c.inkMuted, size = 15.dp)
                                }
                            }
                        }
                        if (isSelected) {
                            RosieLivingSurface(
                                paletteName = state.cfg.palette,
                                customRevision = state.customColorRevision,
                                cornerRadius = 14.dp,
                                baseColor = c.container,
                                tintStrength = 0.11f,
                                animateFlow = isDrawerOpen,
                                modifier = Modifier.fillMaxWidth(),
                            ) { rowContent() }
                        } else {
                            Box(modifier = Modifier.clip(RoundedCornerShape(14.dp))) { rowContent() }
                        }
                    }
                }
            }

            HorizontalDivider(thickness = 0.5.dp, color = c.hairline)
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(horizontal = 14.dp, vertical = 12.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                RosieIconCircleButton(
                    icon = RosieIconId.SETTINGS,
                    contentDescription = "Settings",
                    size = 44.dp,
                    onClick = {
                        onCloseDrawer()
                        controller.openWorkspace(RosieRoute.SettingsHub)
                    },
                )
                RosiePrimaryButton(
                    text = "New chat",
                    icon = RosieIconId.COMPOSE,
                    onClick = {
                        onCloseDrawer()
                        controller.startNewChat(incognito = false)
                    },
                )
            }
        }
    }
}

@Composable
private fun DrawerWorkspaceItem(
    icon: RosieIconId,
    label: String,
    active: Boolean,
    onClick: () -> Unit,
    dotColor: Color? = null,
    count: Int? = null,
) {
    val c = LocalRosieColors.current
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(if (active) c.container else Color.Transparent)
            .clickable(onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RosieIcon(
            id = icon,
            tint = if (active) c.accent else c.inkSecondary,
            size = 20.dp,
        )
        Spacer(Modifier.width(14.dp))
        Text(
            text = label,
            style = if (active) RosieType.RowTitleMedium else RosieType.RowTitle,
            color = if (active) c.inkPrimary else c.inkPrimary.copy(alpha = 0.92f),
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
            modifier = Modifier.weight(1f),
        )
        if (dotColor != null) {
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(dotColor),
            )
        } else if (count != null) {
            Text(
                text = count.toString(),
                style = RosieType.MonoCaption,
                color = c.inkMuted,
            )
        }
    }
}
