package dev.rosie.android.ui.components

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInHorizontally
import androidx.compose.animation.slideOutHorizontally
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.TransformOrigin
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Popup
import androidx.compose.ui.window.PopupProperties
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.data.ModelSpecItem
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosiePalette
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType
import kotlinx.coroutines.launch

/**
 * Custom Zero-Border GPU-Animated Floating Menus & Dialogs.
 *
 *  - ZERO borders, ZERO outlines, ZERO stroked rings!
 *  - Backed by `RosieLivingSurface` (deep volumetric smoked-obsidian silk flow + fingertip GPU spotlight)
 *  - Active items use a clean tinted highlight pill + quiet accent dot on the right (NO checkmark clutter!)
 *  - Critically damped spring scale & glide from the exact anchor corner
 */

@Composable
fun RosiePopoverMenu(
    expanded: Boolean,
    onDismiss: () -> Unit,
    paletteName: String = LocalRosiePalette.current.name,
    customRevision: Int = LocalRosiePalette.current.customRevision,
    alignment: Alignment = Alignment.TopStart,
    offsetYDp: Int = 46,
    pivot: TransformOrigin = TransformOrigin(0f, 0f),
    modifier: Modifier = Modifier,
    content: @Composable () -> Unit,
) {
    if (!expanded) return
    val density = LocalDensity.current
    val yPx = with(density) { offsetYDp.dp.roundToPx() }
    val slideStartPx = with(density) { if (pivot.pivotFractionY > 0.5f) 14.dp.toPx() else -14.dp.toPx() }

    val scale = remember { Animatable(0.86f) }
    val alpha = remember { Animatable(0f) }
    val transY = remember { Animatable(slideStartPx) }

    LaunchedEffect(Unit) {
        launch {
            scale.animateTo(1f, animationSpec = spring(dampingRatio = 0.78f, stiffness = 560f))
        }
        launch {
            transY.animateTo(0f, animationSpec = spring(dampingRatio = 0.82f, stiffness = 540f))
        }
        launch {
            alpha.animateTo(1f, animationSpec = tween(durationMillis = 130))
        }
    }

    Popup(
        alignment = alignment,
        offset = IntOffset(0, yPx),
        onDismissRequest = onDismiss,
        properties = PopupProperties(focusable = true),
    ) {
        Box(
            modifier = modifier
                .padding(horizontal = 4.dp, vertical = 4.dp)
                .graphicsLayer {
                    scaleX = scale.value
                    scaleY = scale.value
                    translationY = transY.value
                    this.alpha = alpha.value
                    transformOrigin = pivot
                }
                .shadow(
                    elevation = 24.dp,
                    shape = RoundedCornerShape(22.dp),
                    ambientColor = Color.Black,
                    spotColor = Color.Black,
                ),
        ) {
            RosieLivingSurface(
                paletteName = paletteName,
                customRevision = customRevision,
                cornerRadius = 22.dp,
                baseColor = Color(0xFF13141B),
                tintStrength = 0.09f,
                animateFlow = true,
                modifier = Modifier.widthIn(min = 252.dp, max = 316.dp),
            ) {
                Column(modifier = Modifier.padding(vertical = 8.dp, horizontal = 8.dp)) {
                    content()
                }
            }
        }
    }
}

@Composable
fun RosiePopoverItem(
    title: String,
    onClick: () -> Unit,
    subtitle: String? = null,
    leadingIcon: RosieIconId? = null,
    selected: Boolean = false,
    showChevron: Boolean = false,
    tint: Color = LocalRosieColors.current.inkPrimary,
    trailingText: String? = null,
) {
    val c = LocalRosieColors.current
    Row(
        modifier = Modifier
            .fillMaxWidth()
            .clip(RoundedCornerShape(14.dp))
            .background(if (selected) c.accentSoft else Color.Transparent)
            .clickable(onClick = onClick)
            .padding(horizontal = 14.dp, vertical = 12.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (leadingIcon != null) {
            RosieIcon(
                id = leadingIcon,
                tint = when {
                    selected -> c.accent
                    tint != c.inkPrimary -> tint
                    else -> c.inkSecondary
                },
                size = 18.dp,
            )
            Spacer(Modifier.width(12.dp))
        }

        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = title,
                style = if (selected) RosieType.RowTitleMedium else RosieType.RowTitle,
                color = if (selected) c.inkPrimary else tint,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (!subtitle.isNullOrBlank()) {
                Text(
                    text = subtitle,
                    style = RosieType.Caption,
                    color = if (selected) c.inkSecondary else c.inkMuted,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }

        if (!selected) {
            if (!trailingText.isNullOrBlank()) {
                Spacer(Modifier.width(8.dp))
                Text(text = trailingText, style = RosieType.Caption, color = c.inkSecondary)
            }
            if (showChevron) {
                Spacer(Modifier.width(6.dp))
                RosieIcon(id = RosieIconId.CHEVRON_RIGHT, tint = c.inkMuted, size = 16.dp)
            }
        }
    }
}

private val THINKING_LEVELS = listOf(
    "inherit" to "Model default",
    "off" to "Off",
    "auto" to "Auto",
    "low" to "Low",
    "medium" to "Medium",
    "high" to "High",
)

fun thinkingOverrideLabel(code: Int): String = when (code) {
    0 -> "Off"
    1 -> "Auto"
    2 -> "Low"
    3 -> "Medium"
    4 -> "High"
    else -> "Default"
}

@Composable
fun ModelPickerPopover(
    expanded: Boolean,
    onDismiss: () -> Unit,
    models: List<ModelSpecItem>,
    activeModelId: String,
    activeThinkingCode: Int,
    onSelectModel: (String) -> Unit,
    onSelectThinking: (String) -> Unit,
    onOpenModelStudio: () -> Unit,
    paletteName: String = "rose",
    customRevision: Int = 0,
) {
    val c = LocalRosieColors.current
    var showThinkingSub by remember(expanded) { mutableStateOf(false) }

    RosiePopoverMenu(
        expanded = expanded,
        onDismiss = onDismiss,
        paletteName = paletteName,
        customRevision = customRevision,
        alignment = Alignment.TopStart,
        offsetYDp = 44,
        pivot = TransformOrigin(0.08f, 0f),
    ) {
        AnimatedContent(
            targetState = showThinkingSub,
            transitionSpec = {
                if (targetState) {
                    (slideInHorizontally { it / 3 } + fadeIn(tween(150))) togetherWith
                        (slideOutHorizontally { -it / 3 } + fadeOut(tween(110)))
                } else {
                    (slideInHorizontally { -it / 3 } + fadeIn(tween(150))) togetherWith
                        (slideOutHorizontally { it / 3 } + fadeOut(tween(110)))
                }
            },
            label = "modelMenuSub",
        ) { inThinking ->
            Column {
                if (!inThinking) {
                    if (models.isEmpty()) {
                        RosiePopoverItem(
                            title = "No models synced yet",
                            subtitle = "Connect desktop or open Model Studio",
                            onClick = {
                                onDismiss()
                                onOpenModelStudio()
                            },
                        )
                    } else {
                        models.take(8).forEach { m ->
                            val capsSummary = buildList {
                                if (m.family.isNotBlank()) add(m.family)
                                if (m.hasVision) add("Vision")
                                if (m.hasThinking) add("Thinking")
                            }.joinToString(" · ")
                            RosiePopoverItem(
                                title = m.displayName.ifBlank { m.id },
                                subtitle = capsSummary.ifBlank { m.modelId },
                                selected = m.id == activeModelId,
                                onClick = {
                                    onSelectModel(m.id)
                                    onDismiss()
                                },
                            )
                        }
                    }
                    HorizontalDivider(
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                        thickness = 0.5.dp,
                        color = c.hairline,
                    )
                    RosiePopoverItem(
                        title = "Thinking level",
                        leadingIcon = RosieIconId.BRAIN,
                        trailingText = thinkingOverrideLabel(activeThinkingCode),
                        showChevron = true,
                        onClick = { showThinkingSub = true },
                    )
                    RosiePopoverItem(
                        title = "Model Studio",
                        leadingIcon = RosieIconId.SLIDERS,
                        showChevron = true,
                        onClick = {
                            onDismiss()
                            onOpenModelStudio()
                        },
                    )
                } else {
                    RosiePopoverItem(
                        title = "Back to models",
                        leadingIcon = RosieIconId.BACK,
                        onClick = { showThinkingSub = false },
                    )
                    HorizontalDivider(
                        modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
                        thickness = 0.5.dp,
                        color = c.hairline,
                    )
                    val activeKey = when (activeThinkingCode) {
                        0 -> "off"
                        1 -> "auto"
                        2 -> "low"
                        3 -> "medium"
                        4 -> "high"
                        else -> "inherit"
                    }
                    THINKING_LEVELS.forEach { (key, label) ->
                        RosiePopoverItem(
                            title = label,
                            selected = key == activeKey,
                            onClick = {
                                onSelectThinking(key)
                                onDismiss()
                            },
                        )
                    }
                }
            }
        }
    }
}

@Composable
fun ComposerToolsPopover(
    expanded: Boolean,
    onDismiss: () -> Unit,
    incognito: Boolean,
    thinkingLabel: String,
    onOpenLiveDesktop: () -> Unit,
    onAttachVaultNote: () -> Unit,
    onDictateToDesktop: () -> Unit,
    onRunWorkflow: () -> Unit,
    onCycleThinking: () -> Unit,
    onToggleIncognito: () -> Unit,
    paletteName: String = "rose",
    customRevision: Int = 0,
) {
    val c = LocalRosieColors.current
    RosiePopoverMenu(
        expanded = expanded,
        onDismiss = onDismiss,
        paletteName = paletteName,
        customRevision = customRevision,
        alignment = Alignment.BottomStart,
        offsetYDp = -74,
        pivot = TransformOrigin(0.08f, 1f),
    ) {
        RosiePopoverItem(
            title = "Live desktop screen",
            subtitle = "View & control monitor",
            leadingIcon = RosieIconId.DESKTOP,
            onClick = {
                onDismiss()
                onOpenLiveDesktop()
            },
        )
        RosiePopoverItem(
            title = "Attach Drop-Vault note",
            leadingIcon = RosieIconId.VAULT,
            onClick = {
                onDismiss()
                onAttachVaultNote()
            },
        )
        RosiePopoverItem(
            title = "Dictate to desktop",
            subtitle = "Wireless lapel mic",
            leadingIcon = RosieIconId.MIC,
            onClick = {
                onDismiss()
                onDictateToDesktop()
            },
        )
        RosiePopoverItem(
            title = "Run workflow",
            leadingIcon = RosieIconId.WORKFLOW,
            onClick = {
                onDismiss()
                onRunWorkflow()
            },
        )
        HorizontalDivider(
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
            thickness = 0.5.dp,
            color = c.hairline,
        )
        RosiePopoverItem(
            title = "Thinking level",
            leadingIcon = RosieIconId.BRAIN,
            trailingText = thinkingLabel,
            onClick = {
                onDismiss()
                onCycleThinking()
            },
        )
        RosiePopoverItem(
            title = if (incognito) "Exit incognito" else "Incognito chat",
            leadingIcon = RosieIconId.INCOGNITO,
            tint = if (incognito) c.incognito else c.inkPrimary,
            selected = incognito,
            onClick = {
                onDismiss()
                onToggleIncognito()
            },
        )
    }
}

@Composable
fun ThreadOverflowPopover(
    expanded: Boolean,
    onDismiss: () -> Unit,
    pinned: Boolean,
    onTogglePin: () -> Unit,
    onRename: () -> Unit,
    onCopyAll: () -> Unit,
    onClear: () -> Unit,
    onDelete: () -> Unit,
    paletteName: String = "rose",
    customRevision: Int = 0,
) {
    val c = LocalRosieColors.current
    RosiePopoverMenu(
        expanded = expanded,
        onDismiss = onDismiss,
        paletteName = paletteName,
        customRevision = customRevision,
        alignment = Alignment.TopEnd,
        offsetYDp = 46,
        pivot = TransformOrigin(0.92f, 0f),
    ) {
        RosiePopoverItem(
            title = if (pinned) "Unpin" else "Pin",
            leadingIcon = RosieIconId.PIN,
            onClick = {
                onDismiss()
                onTogglePin()
            },
        )
        RosiePopoverItem(
            title = "Rename",
            leadingIcon = RosieIconId.EDIT,
            onClick = {
                onDismiss()
                onRename()
            },
        )
        RosiePopoverItem(
            title = "Copy conversation",
            leadingIcon = RosieIconId.COPY,
            onClick = {
                onDismiss()
                onCopyAll()
            },
        )
        RosiePopoverItem(
            title = "Clear messages",
            leadingIcon = RosieIconId.REFRESH,
            onClick = {
                onDismiss()
                onClear()
            },
        )
        HorizontalDivider(
            modifier = Modifier.padding(horizontal = 10.dp, vertical = 6.dp),
            thickness = 0.5.dp,
            color = c.hairline,
        )
        RosiePopoverItem(
            title = "Delete",
            leadingIcon = RosieIconId.TRASH,
            tint = c.coral,
            onClick = {
                onDismiss()
                onDelete()
            },
        )
    }
}

@Composable
fun RenameThreadDialog(
    initialTitle: String,
    onDismiss: () -> Unit,
    onConfirm: (String) -> Unit,
    paletteName: String = "rose",
) {
    @Suppress("UNUSED_VARIABLE")
    val ignored = paletteName
    var text by remember(initialTitle) { mutableStateOf(initialTitle) }
    RosieModalDialog(
        title = "Rename chat",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Save",
                enabled = text.trim().isNotEmpty(),
                onClick = { onConfirm(text.trim()) },
            )
        },
    ) {
        RosieTextField(
            value = text,
            onValueChange = { text = it },
            placeholder = "Chat title",
        )
    }
}

@Composable
fun Tier2ApprovalDialog(
    req: VwpProtocol.ApprovalReqMsg,
    onDeny: () -> Unit,
    onApprove: (String) -> Unit,
    paletteName: String = "rose",
) {
    @Suppress("UNUSED_VARIABLE")
    val ignored = paletteName
    val c = LocalRosieColors.current
    var code by remember(req.reqId) { mutableStateOf(req.tier2Code) }
    RosieModalDialog(
        title = "Tier-2 approval required",
        subtitle = req.action,
        titleColor = c.amber,
        dismissible = false,
        onDismiss = {},
        footer = {
            RosieSecondaryButton(text = "Deny", tint = c.coral, onClick = onDeny)
            RosiePrimaryButton(
                text = "Approve",
                containerColor = c.sage,
                onClick = { onApprove(code) },
            )
        },
    ) {
        val info = listOf(req.target, req.detail).filter { it.isNotBlank() }.joinToString("\n")
        if (info.isNotBlank()) {
            Text(text = info, style = RosieType.Subtitle, color = c.inkSecondary)
        }
        RosieTextField(
            value = code,
            onValueChange = { code = it },
            label = "Confirmation code",
            placeholder = "Enter code",
        )
    }
}
