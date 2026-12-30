package dev.rosie.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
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
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.data.VaultFileItem
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieMarkdownText
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSegmentedPill
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

private enum class VaultFilter(val label: String) {
    ALL("All"),
    PRIVATE("Private"),
    SHARED("Shared"),
    MEMORY("Memory"),
    TRASH("Trash"),
    DICTATIONS("Dictations"),
}

/**
 * Server-Centric Drop-Vault & Dictation History Workspace.
 *
 * Files live strictly on the Rosie server (zero permanent device sync). Clients browse live
 * SQLite-indexed metadata, upload chunked SHA-256 verified files (with offline outbox retry),
 * inspect extracted Markdown + TOC outlines, link files to meetings, or download originals on demand.
 */
@Composable
fun VaultScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onPickFile: (scope: String) -> Unit = {},
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    var query by rememberSaveable { mutableStateOf("") }
    var filter by rememberSaveable { mutableStateOf(VaultFilter.ALL) }
    var actionTarget by remember { mutableStateOf<VaultFileItem?>(null) }
    var showAddMemory by remember { mutableStateOf(false) }

    val activeFiles = remember(state.vaultFiles, filter, query) {
        val base = when (filter) {
            VaultFilter.ALL -> state.vaultFiles
            VaultFilter.PRIVATE -> state.vaultFiles.filter { it.isPrivate }
            VaultFilter.SHARED -> state.vaultFiles.filter { !it.isPrivate }
            VaultFilter.MEMORY, VaultFilter.TRASH, VaultFilter.DICTATIONS -> emptyList()
        }
        val q = query.trim()
        if (q.isEmpty()) base
        else base.filter {
            it.title.contains(q, ignoreCase = true) ||
                it.relPath.contains(q, ignoreCase = true) ||
                it.mime.contains(q, ignoreCase = true)
        }
    }

    val subtitleText = buildList {
        if (state.vaultFiles.isNotEmpty()) add("${state.vaultFiles.size} on server")
        if (state.pendingUploads.isNotEmpty()) add("${state.pendingUploads.size} uploading")
        if (state.vaultTrash.isNotEmpty()) add("${state.vaultTrash.size} in trash")
    }.joinToString(" · ").ifBlank { state.vaultStatus.ifBlank { null } }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Drop-Vault",
            subtitle = subtitleText,
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.PLUS,
                    contentDescription = if (filter == VaultFilter.MEMORY) "Add memory fact" else "Upload file to Rosie",
                    tint = c.accent,
                    onClick = {
                        if (filter == VaultFilter.MEMORY) {
                            showAddMemory = true
                        } else {
                            val scope = if (filter == VaultFilter.SHARED) "shared" else "private"
                            onPickFile(scope)
                        }
                    },
                )
                RosieIconCircleButton(
                    icon = RosieIconId.REFRESH,
                    contentDescription = "Reconcile & refresh vault",
                    onClick = {
                        controller.hub.reconcileVault()
                        controller.hub.refreshHistory()
                    },
                )
            },
        )

        // Search Capsule
        Surface(
            shape = CircleShape,
            color = c.composer,
            modifier = Modifier
                .widthIn(max = RosieDimens.MaxReadingWidth)
                .fillMaxWidth()
                .padding(horizontal = RosieDimens.Gutter, vertical = 6.dp),
        ) {
            Row(
                modifier = Modifier.padding(horizontal = 16.dp, vertical = 11.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RosieIcon(id = RosieIconId.SEARCH, tint = c.inkMuted, size = 18.dp)
                Spacer(Modifier.width(10.dp))
                Box(modifier = Modifier.weight(1f)) {
                    if (query.isEmpty()) {
                        Text(text = "Search files, meetings, memory & chats…", style = RosieType.RowTitle, color = c.inkMuted)
                    }
                    BasicTextField(
                        value = query,
                        onValueChange = {
                            query = it
                            if (it.isBlank()) controller.clearUnifiedSearch()
                        },
                        singleLine = true,
                        textStyle = RosieType.RowTitle.copy(color = c.inkPrimary),
                        cursorBrush = SolidColor(c.accent),
                        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
                        keyboardActions = KeyboardActions(onSearch = {
                            controller.runUnifiedSearch(query)
                            controller.hub.queryVault(query)
                        }),
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
            }
        }

        // Horizontally scrollable filter chips
        Row(
            modifier = Modifier
                .widthIn(max = RosieDimens.MaxReadingWidth)
                .fillMaxWidth()
                .horizontalScroll(rememberScrollState())
                .padding(horizontal = RosieDimens.Gutter, vertical = 8.dp),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            VaultFilter.entries.forEach { f ->
                val countSuffix = when (f) {
                    VaultFilter.MEMORY -> if (state.memories.isNotEmpty()) " (${state.memories.size})" else ""
                    VaultFilter.TRASH -> if (state.vaultTrash.isNotEmpty()) " (${state.vaultTrash.size})" else ""
                    else -> ""
                }
                RosieChip(
                    text = "${f.label}$countSuffix",
                    selected = filter == f,
                    onClick = { filter = f },
                )
            }
        }

        when (filter) {
            VaultFilter.DICTATIONS -> {
                if (state.history.isEmpty()) {
                    RosieEmptyState(
                        icon = RosieIconId.MIC,
                        title = "No recent dictations",
                        subtitle = "Your recent voice dictations from desktop and phone will appear here.",
                    )
                } else {
                    LazyColumn(
                        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                        modifier = Modifier
                            .widthIn(max = RosieDimens.MaxReadingWidth)
                            .fillMaxSize(),
                    ) {
                        item(key = "hist_group") {
                            RosieGroupedSection(title = "Recent dictations") {
                                state.history.forEachIndexed { idx, item ->
                                    if (idx > 0) RosieRowDivider()
                                    RosieSettingsRow(
                                        title = item.text.replace('\n', ' '),
                                        subtitle = item.profile.ifBlank { null },
                                        trailing = {
                                            RosieIconCircleButton(
                                                icon = RosieIconId.COPY,
                                                contentDescription = "Copy dictation",
                                                size = 34.dp,
                                                iconSize = 15.dp,
                                                onClick = {
                                                    clipboard.setText(AnnotatedString(item.text))
                                                    controller.showToast("Copied")
                                                },
                                            )
                                        },
                                        onClick = {
                                            clipboard.setText(AnnotatedString(item.text))
                                            controller.showToast("Copied")
                                        },
                                    )
                                }
                            }
                        }
                    }
                }
            }

            VaultFilter.MEMORY -> {
                if (state.memories.isEmpty() && state.kgEdges.isEmpty() && state.episodes.isEmpty()) {
                    RosieEmptyState(
                        icon = RosieIconId.BRAIN,
                        title = "No saved memories yet",
                        subtitle = "Durable personal facts, automatic knowledge links, and meeting episodes stored in rosie.sqlite appear here.",
                        actionText = "Add memory",
                        onAction = { showAddMemory = true },
                    )
                } else {
                    LazyColumn(
                        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                        verticalArrangement = Arrangement.spacedBy(16.dp),
                        modifier = Modifier
                            .widthIn(max = RosieDimens.MaxReadingWidth)
                            .fillMaxSize(),
                    ) {
                        if (state.memories.isNotEmpty()) {
                            item(key = "memory_facts") {
                                RosieGroupedSection(
                                    title = "Personal memory (${state.memories.size})",
                                    footer = "Stored in rosie.sqlite with per-speaker RBAC. Private facts never leak to guests.",
                                ) {
                                    state.memories.forEachIndexed { idx, mem ->
                                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                        RosieSettingsRow(
                                            title = mem.value,
                                            subtitle = "${mem.key} · ${mem.category} · ${if (mem.isPrivate) "Private" else "Shared"}",
                                            leadingIcon = RosieIconId.BRAIN,
                                            leadingTint = if (mem.isPrivate) c.accent else c.sage,
                                            trailing = {
                                                RosieIconCircleButton(
                                                    icon = RosieIconId.TRASH,
                                                    contentDescription = "Forget memory",
                                                    tint = c.coral,
                                                    size = 34.dp,
                                                    iconSize = 15.dp,
                                                    onClick = {
                                                        controller.hub.forgetMemoryFact(mem.id.toString())
                                                        controller.showToast("Forgot memory")
                                                    },
                                                )
                                            },
                                        )
                                    }
                                }
                            }
                        }

                        if (state.kgEdges.isNotEmpty()) {
                            item(key = "memory_kg") {
                                RosieGroupedSection(
                                    title = "Knowledge graph (${state.kgEdges.size})",
                                    footer = "Structured entities and relationships distilled automatically from chats and meetings.",
                                ) {
                                    state.kgEdges.forEachIndexed { idx, edge ->
                                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                        val relPretty = edge.rel.replace('_', ' ')
                                        val srcLabel = edge.sourceKind.ifBlank { "memory" }
                                        RosieSettingsRow(
                                            title = "${edge.src} $relPretty ${edge.dst}",
                                            subtitle = "${edge.srcKind} -> ${edge.dstKind} · $srcLabel",
                                            leadingIcon = RosieIconId.WORKFLOW,
                                            leadingTint = c.sage,
                                            trailing = {
                                                RosieIconCircleButton(
                                                    icon = RosieIconId.TRASH,
                                                    contentDescription = "Forget relationship",
                                                    tint = c.coral,
                                                    size = 34.dp,
                                                    iconSize = 15.dp,
                                                    onClick = {
                                                        controller.hub.forgetKgEdge(edge.id)
                                                        controller.showToast("Removed graph link")
                                                    },
                                                )
                                            },
                                        )
                                    }
                                }
                            }
                        }

                        if (state.episodes.isNotEmpty()) {
                            item(key = "memory_episodes") {
                                RosieGroupedSection(
                                    title = "Recent episodes (${state.episodes.size})",
                                    footer = "Episodic timeline captured from completed meetings and key turns.",
                                ) {
                                    state.episodes.forEachIndexed { idx, ep ->
                                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                        RosieSettingsRow(
                                            title = ep.summary,
                                            subtitle = ep.sourceKind.replaceFirstChar { it.uppercase() },
                                            leadingIcon = if (ep.sourceKind == "meeting") RosieIconId.MEETINGS else RosieIconId.COMPOSE,
                                            leadingTint = c.inkSecondary,
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }

            VaultFilter.TRASH -> {
                if (state.vaultTrash.isEmpty()) {
                    RosieEmptyState(
                        icon = RosieIconId.TRASH,
                        title = "Trash is empty",
                        subtitle = "Deleted vault files stay recoverable here until you restore or permanently purge them.",
                    )
                } else {
                    LazyColumn(
                        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                        modifier = Modifier
                            .widthIn(max = RosieDimens.MaxReadingWidth)
                            .fillMaxSize(),
                    ) {
                        item(key = "vault_trash") {
                            RosieGroupedSection(
                                title = "Recoverable trash (${state.vaultTrash.size})",
                                footer = "Restore puts a file back into your server vault and re-indexes it immediately.",
                            ) {
                                state.vaultTrash.forEachIndexed { idx, f ->
                                    if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                    RosieSettingsRow(
                                        title = f.title,
                                        subtitle = "${f.formattedSize()} · ${if (f.isPrivate) "Private" else "Shared"}",
                                        leadingIcon = RosieIconId.TRASH,
                                        leadingTint = c.inkMuted,
                                        trailing = {
                                            Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                                RosieSecondaryButton(
                                                    text = "Restore",
                                                    onClick = {
                                                        controller.hub.restoreVaultFile(f.fileId)
                                                        controller.showToast("Restored ${f.title}")
                                                    },
                                                )
                                                RosieIconCircleButton(
                                                    icon = RosieIconId.CLOSE,
                                                    contentDescription = "Purge permanently",
                                                    tint = c.coral,
                                                    size = 34.dp,
                                                    iconSize = 15.dp,
                                                    onClick = {
                                                        controller.hub.purgeVaultFile(f.fileId)
                                                        controller.showToast("Purged ${f.title}")
                                                    },
                                                )
                                            }
                                        },
                                    )
                                }
                            }
                        }
                    }
                }
            }

            else -> {
                if (activeFiles.isEmpty() && state.pendingUploads.isEmpty() &&
                    state.vaultDocs.isEmpty() && state.unifiedHits.isEmpty()
                ) {
                    RosieEmptyState(
                        icon = RosieIconId.VAULT,
                        title = if (state.connected) "Drop-Vault is empty" else "Desktop offline",
                        subtitle = if (state.connected) {
                            "Tap + to upload PDFs, Office docs, Markdown, or notes directly to your Rosie server — nothing is synced to this device."
                        } else {
                            "Connect to your desktop server to browse your server-hosted Drop-Vault. Files you share offline queue safely until reconnect."
                        },
                        actionText = "Upload file",
                        onAction = { onPickFile(if (filter == VaultFilter.SHARED) "shared" else "private") },
                    )
                } else {
                    LazyColumn(
                        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 8.dp),
                        verticalArrangement = Arrangement.spacedBy(16.dp),
                        modifier = Modifier
                            .widthIn(max = RosieDimens.MaxReadingWidth)
                            .fillMaxSize(),
                    ) {
                        // Unified Cross-Everything SQLite FTS5 Search Hits
                        if (query.isNotBlank() && state.unifiedHits.isNotEmpty()) {
                            item(key = "unified_hits") {
                                RosieGroupedSection(
                                    title = "Unified search (${state.unifiedHits.size})",
                                    footer = "Matched across Drop-Vault files, Meetings, Memory, Chats, and Dictations in rosie.sqlite.",
                                ) {
                                    state.unifiedHits.forEachIndexed { idx, hit ->
                                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                        val kindIcon = when (hit.kind) {
                                            "meeting" -> RosieIconId.MEETINGS
                                            "memory" -> RosieIconId.BRAIN
                                            "chat" -> RosieIconId.COMPOSE
                                            "history" -> RosieIconId.MIC
                                            else -> RosieIconId.VAULT
                                        }
                                        val kindLabel = when (hit.kind) {
                                            "meeting" -> "Meeting"
                                            "memory" -> "Memory"
                                            "chat" -> "Chat"
                                            "history" -> "Dictation"
                                            else -> "File"
                                        }
                                        RosieSettingsRow(
                                            title = hit.title.ifBlank { hit.snippet.take(48) },
                                            subtitle = hit.snippet,
                                            value = kindLabel,
                                            leadingIcon = kindIcon,
                                            leadingTint = if (hit.kind == "meeting") c.sage else c.accent,
                                            showChevron = hit.kind == "file" || hit.kind == "meeting",
                                            onClick = {
                                                when (hit.kind) {
                                                    "file" -> controller.openVaultFile(hit.id)
                                                    "meeting" -> controller.openMeetingDetail(hit.id)
                                                    else -> {
                                                        clipboard.setText(AnnotatedString(hit.snippet))
                                                        controller.showToast("Copied $kindLabel snippet")
                                                    }
                                                }
                                            },
                                        )
                                    }
                                }
                            }
                        }

                        // Pending Client Outbox Uploads (Resumable & Offline-Safe)
                        if (state.pendingUploads.isNotEmpty()) {
                            item(key = "pending_uploads") {
                                RosieGroupedSection(
                                    title = "Upload queue (${state.pendingUploads.size})",
                                    footer = "Resumes automatically from the exact byte offset if Wi-Fi drops.",
                                ) {
                                    state.pendingUploads.forEachIndexed { idx, up ->
                                        if (idx > 0) RosieRowDivider()
                                        val pct = (up.progress * 100f).toInt()
                                        val sub = when (up.state) {
                                            "UPLOADING" -> "Uploading · $pct%"
                                            "FAILED" -> up.error.ifBlank { "Upload failed — tap retry" }
                                            else -> "Queued for server (${up.scope})"
                                        }
                                        RosieSettingsRow(
                                            title = up.fileName,
                                            subtitle = sub,
                                            leadingIcon = RosieIconId.SHARE,
                                            leadingTint = if (up.state == "FAILED") c.coral else c.accent,
                                            trailing = {
                                                Row(horizontalArrangement = Arrangement.spacedBy(6.dp)) {
                                                    if (up.state == "FAILED") {
                                                        RosieIconCircleButton(
                                                            icon = RosieIconId.REFRESH,
                                                            contentDescription = "Retry upload",
                                                            size = 34.dp,
                                                            iconSize = 15.dp,
                                                            onClick = { controller.hub.retryPendingUploads() },
                                                        )
                                                    }
                                                    RosieIconCircleButton(
                                                        icon = RosieIconId.CLOSE,
                                                        contentDescription = "Cancel upload",
                                                        size = 34.dp,
                                                        iconSize = 15.dp,
                                                        onClick = { controller.hub.cancelPendingUpload(up.uploadId) },
                                                    )
                                                }
                                            },
                                        )
                                    }
                                }
                            }
                        }

                        // Primary Server-Indexed Vault Files
                        if (activeFiles.isNotEmpty()) {
                            item(key = "server_files") {
                                RosieGroupedSection(title = "Server vault (${activeFiles.size})") {
                                    activeFiles.forEachIndexed { idx, file ->
                                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                                        val meta = buildList {
                                            add(file.formattedSize())
                                            add(file.statusLabel())
                                            if (file.encrypted) add("Encrypted")
                                            if (file.linkCount > 0) add("${file.linkCount} linked")
                                        }.joinToString(" · ")
                                        val statusTint = when (file.indexState) {
                                            5 -> c.coral
                                            1, 2, 3 -> if (file.isPrivate) c.accent else c.sage
                                            else -> c.inkSecondary
                                        }
                                        RosieSettingsRow(
                                            title = file.title,
                                            subtitle = meta,
                                            value = if (file.isPrivate) "Private" else "Shared",
                                            leadingIcon = if (file.encrypted) RosieIconId.LOCK else RosieIconId.VAULT,
                                            leadingTint = statusTint,
                                            trailing = {
                                                RosieIconCircleButton(
                                                    icon = RosieIconId.MORE_HORIZ,
                                                    contentDescription = "File actions",
                                                    size = 34.dp,
                                                    iconSize = 16.dp,
                                                    onClick = { actionTarget = file },
                                                )
                                            },
                                            onClick = { controller.openVaultFile(file.fileId) },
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

    // Add Durable Personal Memory Modal (zero-border RosieModalDialog)
    if (showAddMemory) {
        var memKey by remember { mutableStateOf("") }
        var memVal by remember { mutableStateOf("") }
        var memScopeIdx by remember { mutableStateOf(0) }
        RosieModalDialog(
            title = "Add memory",
            subtitle = "Stored durably in rosie.sqlite",
            onDismiss = { showAddMemory = false },
            footer = {
                RosieSecondaryButton(text = "Cancel", onClick = { showAddMemory = false })
                RosiePrimaryButton(
                    text = "Save",
                    enabled = memVal.trim().isNotEmpty(),
                    onClick = {
                        val v = memVal.trim()
                        val k = memKey.trim().ifEmpty { v.take(32) }
                        val sc = if (memScopeIdx == 1) "shared" else "private"
                        controller.hub.addMemoryFact(sc, k, v, "fact")
                        controller.showToast("Memory saved")
                        showAddMemory = false
                    },
                )
            },
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(12.dp)) {
                RosieSegmentedPill(
                    labels = listOf("Private", "Shared"),
                    selectedIndex = memScopeIdx,
                    fillWidth = true,
                    onSelect = { memScopeIdx = it },
                )
                RosieTextField(
                    value = memKey,
                    onValueChange = { memKey = it },
                    label = "Topic / key (optional)",
                    placeholder = "e.g. preferred_editor",
                )
                RosieTextField(
                    value = memVal,
                    onValueChange = { memVal = it },
                    label = "Fact",
                    placeholder = "e.g. I use Neovim with C17 on Arch Linux",
                    singleLine = false,
                )
            }
        }
    }

    // File Quick Actions Modal (zero-border RosieModalDialog)
    val target = actionTarget
    if (target != null) {
        RosieModalDialog(
            title = target.title,
            subtitle = "${target.relPath} · ${target.formattedSize()} · ${target.statusLabel()}",
            onDismiss = { actionTarget = null },
            footer = {
                RosieSecondaryButton(text = "Close", onClick = { actionTarget = null })
            },
        ) {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                if (target.indexState == 5 && target.indexError.isNotBlank()) {
                    Text(
                        text = "Last indexing error: ${target.indexError}",
                        style = RosieType.Caption,
                        color = c.coral,
                    )
                }
                RosiePrimaryButton(
                    text = "Open reader",
                    icon = RosieIconId.VAULT,
                    onClick = {
                        val id = target.fileId
                        actionTarget = null
                        controller.openVaultFile(id)
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
                RosieSecondaryButton(
                    text = "Ask Rosie about this",
                    icon = RosieIconId.COMPOSE,
                    onClick = {
                        val f = target
                        actionTarget = null
                        controller.attachVaultFileToChat(f)
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
                RosieSecondaryButton(
                    text = "Download original",
                    icon = RosieIconId.SHARE,
                    onClick = {
                        val f = target
                        actionTarget = null
                        controller.showToast("Downloading ${f.title}…")
                        controller.hub.downloadVaultFile(f.fileId, f.title, f.relPath, f.mime)
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
                if (target.indexState == 5 || target.indexState == 0) {
                    RosieSecondaryButton(
                        text = "Retry indexing",
                        icon = RosieIconId.REFRESH,
                        onClick = {
                            val f = target
                            actionTarget = null
                            controller.hub.retryVaultFile(f.fileId)
                            controller.showToast("Retrying index for ${f.title}")
                        },
                        modifier = Modifier.fillMaxWidth(),
                    )
                }
                RosieSecondaryButton(
                    text = "Move to trash",
                    icon = RosieIconId.TRASH,
                    tint = c.coral,
                    onClick = {
                        val f = target
                        actionTarget = null
                        controller.hub.trashVaultFile(f.fileId)
                        controller.showToast("Moved ${f.title} to trash")
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }
    }
}

/**
 * Full-Screen Server-Rendered Drop-Vault Reader with Collapsible Outline (TOC),
 * Linked Meetings, On-Demand Original Download, and 1-Tap `Ask Rosie about this`.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun VaultReaderScreen(
    docKey: String,
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    val reader = state.activeVaultReader?.takeIf { it.fileId == docKey }
    val legacyDoc = remember(state.vaultDocs, docKey) {
        state.vaultDocs.firstOrNull {
            it.path.equals(docKey, true) || it.title.equals(docKey, true)
        }
    }
    var showOutline by rememberSaveable(docKey) { mutableStateOf(false) }

    val displayTitle = reader?.title ?: legacyDoc?.title ?: docKey
    val displaySub = reader?.relPath ?: legacyDoc?.path?.ifBlank { legacyDoc.scope }
    val displayScope = when {
        reader != null -> if (reader.scope.equals("shared", true)) "Shared" else "Private"
        legacyDoc != null -> legacyDoc.scope
        else -> "Private"
    }
    val displayMarkdown = when {
        reader != null && state.activeVaultSectionId > 0L ->
            state.activeVaultSectionText ?: "Loading section…"
        reader != null -> reader.markdown.ifBlank { "_No extracted text available for this file type._" }
        legacyDoc != null -> legacyDoc.fullText
        else -> ""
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
            title = displayTitle,
            subtitle = displaySub,
            onBack = onBack,
            actions = {
                if (reader != null) {
                    RosieIconCircleButton(
                        icon = RosieIconId.SHARE,
                        contentDescription = "Download original",
                        onClick = {
                            controller.showToast("Downloading ${reader.title}…")
                            controller.hub.downloadVaultFile(
                                reader.fileId,
                                reader.title,
                                reader.relPath,
                                reader.mime,
                            )
                        },
                    )
                }
                if (displayMarkdown.isNotBlank()) {
                    RosieIconCircleButton(
                        icon = RosieIconId.COPY,
                        contentDescription = "Copy text",
                        onClick = {
                            clipboard.setText(AnnotatedString(displayMarkdown))
                            controller.showToast("Copied")
                        },
                    )
                }
            },
        )

        if (reader == null && legacyDoc == null) {
            RosieEmptyState(
                icon = RosieIconId.VAULT,
                title = if (state.isLoadingVaultReader) "Loading document…" else "Document unavailable",
                subtitle = if (state.isLoadingVaultReader) {
                    "Fetching extracted text and section outline from your Rosie server."
                } else {
                    "Connect to your desktop server to read this document."
                },
                actionText = if (!state.isLoadingVaultReader && state.connected) "Retry" else null,
                onAction = { controller.hub.readVaultFile(docKey) },
            )
        } else {
            Column(
                modifier = Modifier
                    .weight(1f)
                    .widthIn(max = RosieDimens.MaxReadingWidth)
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState())
                    .padding(horizontal = RosieDimens.ProseGutter, vertical = 14.dp),
            ) {
                FlowRow(
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    RosieBadge(
                        text = displayScope,
                        tint = if (displayScope == "Private") c.accent else c.sage,
                        background = if (displayScope == "Private") c.accentSoft else c.sage.copy(alpha = 0.14f),
                    )
                    if (reader != null && reader.encrypted) {
                        RosieBadge(text = "AES-256-GCM", tint = c.amber, background = c.amber.copy(alpha = 0.14f))
                    }
                    if (reader != null && reader.sections.isNotEmpty()) {
                        RosieChip(
                            text = if (showOutline) "Hide outline (${reader.sections.size})" else "Outline (${reader.sections.size})",
                            selected = showOutline,
                            onClick = { showOutline = !showOutline },
                        )
                    }
                    if (reader != null && state.activeVaultSectionId > 0L) {
                        RosieChip(
                            text = "Full document",
                            selected = false,
                            onClick = { controller.selectVaultSection(reader.fileId, 0L) },
                        )
                    }
                }

                // Collapsible Document TOC Outline (PageIndex-style section navigation)
                if (reader != null && showOutline && reader.sections.isNotEmpty()) {
                    Spacer(Modifier.height(12.dp))
                    RosieGroupedSection(title = "Table of contents") {
                        reader.sections.forEachIndexed { idx, sec ->
                            if (idx > 0) RosieRowDivider()
                            val selected = state.activeVaultSectionId == sec.id
                            val indent = ((sec.level - 1).coerceIn(0, 3) * 14).dp
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(10.dp))
                                    .background(if (selected) c.accentSoft else androidx.compose.ui.graphics.Color.Transparent)
                                    .clickable {
                                        controller.selectVaultSection(reader.fileId, sec.id)
                                        showOutline = false
                                    }
                                    .padding(start = 16.dp + indent, end = 16.dp, top = 11.dp, bottom = 11.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(
                                    text = sec.title.ifBlank { "Section ${sec.ord + 1}" },
                                    style = RosieType.RowTitle,
                                    color = if (selected) c.accent else c.inkPrimary,
                                    maxLines = 1,
                                    overflow = TextOverflow.Ellipsis,
                                    modifier = Modifier.weight(1f),
                                )
                                if (sec.page > 0) {
                                    Text(
                                        text = "p.${sec.page}",
                                        style = RosieType.Caption,
                                        color = c.inkMuted,
                                    )
                                }
                            }
                        }
                    }
                }

                // Linked Meetings Chips
                val linkedMeetings = reader?.links?.filter { it.kind == "meeting" }.orEmpty()
                if (linkedMeetings.isNotEmpty()) {
                    Spacer(Modifier.height(12.dp))
                    Text(text = "Linked meetings", style = RosieType.Caption, color = c.inkSecondary)
                    Spacer(Modifier.height(6.dp))
                    FlowRow(
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        linkedMeetings.forEach { link ->
                            val title = state.meetings.firstOrNull { it.id == link.id }?.title ?: link.id
                            RosieChip(
                                text = title.take(30),
                                selected = false,
                                onClick = { controller.openMeetingDetail(link.id) },
                            )
                        }
                    }
                }

                Spacer(Modifier.height(16.dp))
                RosieMarkdownText(markdown = displayMarkdown)
            }

            Row(
                modifier = Modifier
                    .widthIn(max = RosieDimens.MaxReadingWidth)
                    .fillMaxWidth()
                    .padding(horizontal = 16.dp, vertical = 12.dp),
                horizontalArrangement = Arrangement.spacedBy(10.dp),
            ) {
                RosieSecondaryButton(
                    text = "Copy",
                    icon = RosieIconId.COPY,
                    onClick = {
                        clipboard.setText(AnnotatedString(displayMarkdown))
                        controller.showToast("Copied")
                    },
                )
                RosiePrimaryButton(
                    text = "Ask Rosie about this",
                    icon = RosieIconId.COMPOSE,
                    onClick = {
                        if (reader != null) {
                            controller.attachVaultDoc(
                                dev.rosie.android.data.VaultCacheStore.VaultDoc(
                                    title = reader.title,
                                    scope = displayScope,
                                    path = reader.relPath,
                                    excerpt = "",
                                    fullText = displayMarkdown,
                                ),
                            )
                        } else if (legacyDoc != null) {
                            controller.attachVaultDoc(legacyDoc)
                        }
                    },
                    modifier = Modifier.weight(1f),
                )
            }
        }
    }
}
