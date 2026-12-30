package dev.rosie.android.ui.components

import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ColumnScope
import androidx.compose.foundation.layout.PaddingValues
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.offset
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.composed
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.Dp
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import kotlinx.coroutines.launch
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosiePalette
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

/**
 * Unified Zero-Border GPU-Kinetic Component Library for Rosie Mobile (Applied Across EVERY Screen).
 *
 * Every component automatically inherits `LocalRosiePalette` and renders:
 *  - ZERO borders, ZERO outlines, ZERO stroked rings
 *  - Living volumetric smoked-obsidian GPU silk surfaces (`RosieLivingSurface`) on grouped containers & tracks
 *  - Flowing 3-color GPU palette silk (`RosiePaletteFlowSurface`) on primary buttons & active switches
 *  - Spring-physics sliding indicator on `RosieSegmentedPill` and tactile press-scale on every button/chip
 */

private fun Modifier.tactilePress(
    interactionSource: MutableInteractionSource,
    pressedScale: Float = 0.96f,
): Modifier = composed {
    val reduceMotion = LocalRosieReduceMotion.current
    val pressed by interactionSource.collectIsPressedAsState()
    val scale by animateFloatAsState(
        targetValue = if (pressed && !reduceMotion) pressedScale else 1f,
        animationSpec = if (reduceMotion) tween(40) else spring(dampingRatio = 0.72f, stiffness = 620f),
        label = "pressScale",
    )
    this.graphicsLayer {
        scaleX = scale
        scaleY = scale
    }
}

@Composable
fun RosieResponsiveFrame(
    modifier: Modifier = Modifier,
    maxWidth: Dp = RosieDimens.MaxSettingsWidth,
    content: @Composable () -> Unit,
) {
    Box(
        modifier = modifier.fillMaxWidth(),
        contentAlignment = Alignment.TopCenter,
    ) {
        Box(
            modifier = Modifier
                .widthIn(max = maxWidth)
                .fillMaxWidth(),
        ) {
            content()
        }
    }
}

@Composable
fun RosieIconCircleButton(
    icon: RosieIconId,
    contentDescription: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    tint: Color = LocalRosieColors.current.inkPrimary,
    containerColor: Color = LocalRosieColors.current.container,
    size: Dp = 40.dp,
    iconSize: Dp = 20.dp,
) {
    val interaction = remember { MutableInteractionSource() }
    Surface(
        onClick = onClick,
        interactionSource = interaction,
        shape = CircleShape,
        color = containerColor,
        modifier = modifier
            .size(size)
            .tactilePress(interaction, 0.92f),
    ) {
        Box(contentAlignment = Alignment.Center) {
            RosieIcon(
                id = icon,
                contentDescription = contentDescription,
                tint = tint,
                size = iconSize,
            )
        }
    }
}

@Composable
fun RosieSubScreenTopBar(
    title: String,
    onBack: () -> Unit,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    backIcon: RosieIconId = RosieIconId.BACK,
    actions: @Composable RowScope.() -> Unit = {},
) {
    val c = LocalRosieColors.current
    Row(
        modifier = modifier
            .fillMaxWidth()
            .defaultMinSize(minHeight = RosieDimens.TopBarHeight)
            .padding(horizontal = 14.dp, vertical = 6.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        RosieIconCircleButton(
            icon = backIcon,
            contentDescription = "Back",
            onClick = onBack,
        )
        Spacer(Modifier.width(12.dp))
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = title,
                style = RosieType.RowTitleMedium,
                color = c.inkPrimary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (!subtitle.isNullOrBlank()) {
                Text(
                    text = subtitle,
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                    maxLines = 1,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        Row(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically,
            content = actions,
        )
    }
}

/**
 * Unified GPU-driven grouped container used consistently across Settings, Model Studio,
 * Meetings, Desktop Control, Workflows, Vault, Smart Home, and Voice Profiles.
 */
@Composable
fun RosieGroupedSection(
    modifier: Modifier = Modifier,
    title: String? = null,
    footer: String? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    Column(modifier = modifier.fillMaxWidth()) {
        if (!title.isNullOrBlank()) {
            Text(
                text = title,
                style = RosieType.SectionHeader,
                color = c.inkSecondary,
                modifier = Modifier.padding(start = 10.dp, bottom = 8.dp),
            )
        }
        RosieLivingSurface(
            paletteName = pal.name,
            customRevision = pal.customRevision,
            cornerRadius = RosieDimens.RadiusGroup,
            baseColor = c.container,
            tintStrength = 0.048f,
            animateFlow = true,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(modifier = Modifier.fillMaxWidth(), content = content)
        }
        if (!footer.isNullOrBlank()) {
            Text(
                text = footer,
                style = RosieType.Caption,
                color = c.inkMuted,
                modifier = Modifier.padding(start = 10.dp, top = 8.dp, end = 10.dp),
            )
        }
    }
}

@Composable
fun RosieRowDivider(startIndent: Dp = 16.dp) {
    HorizontalDivider(
        modifier = Modifier.padding(start = startIndent, end = 16.dp),
        thickness = 0.5.dp,
        color = LocalRosieColors.current.hairline,
    )
}

@Composable
fun RosieSettingsRow(
    title: String,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    value: String? = null,
    leadingIcon: RosieIconId? = null,
    leadingTint: Color = LocalRosieColors.current.inkSecondary,
    titleColor: Color = LocalRosieColors.current.inkPrimary,
    statusDotColor: Color? = null,
    showChevron: Boolean = false,
    trailing: (@Composable () -> Unit)? = null,
    onClick: (() -> Unit)? = null,
) {
    val c = LocalRosieColors.current
    val rowMod = if (onClick != null) {
        modifier
            .fillMaxWidth()
            .clickable(onClick = onClick)
    } else {
        modifier.fillMaxWidth()
    }
    Row(
        modifier = rowMod
            .defaultMinSize(minHeight = RosieDimens.RowMinHeight)
            .padding(horizontal = 16.dp, vertical = 13.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (leadingIcon != null) {
            RosieIcon(
                id = leadingIcon,
                tint = leadingTint,
                size = 20.dp,
            )
            Spacer(Modifier.width(14.dp))
        }
        Column(modifier = Modifier.weight(1f)) {
            Text(
                text = title,
                style = RosieType.RowTitle,
                color = titleColor,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (!subtitle.isNullOrBlank()) {
                Spacer(Modifier.height(2.dp))
                Text(
                    text = subtitle,
                    style = RosieType.Subtitle,
                    color = c.inkSecondary,
                    maxLines = 2,
                    overflow = TextOverflow.Ellipsis,
                )
            }
        }
        if (statusDotColor != null) {
            Spacer(Modifier.width(10.dp))
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(statusDotColor),
            )
        }
        if (!value.isNullOrBlank()) {
            Spacer(Modifier.width(10.dp))
            Text(
                text = value,
                style = RosieType.Subtitle,
                color = c.inkSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.widthIn(max = 156.dp),
            )
        }
        if (trailing != null) {
            Spacer(Modifier.width(10.dp))
            trailing()
        } else if (showChevron) {
            Spacer(Modifier.width(6.dp))
            RosieIcon(
                id = RosieIconId.CHEVRON_RIGHT,
                tint = c.inkMuted,
                size = 18.dp,
            )
        }
    }
}

/**
 * Custom Kinetic GPU-Flowing Pill Switch (zero borders, living flowing palette fill when ON,
 * spring thumb glide + squash on press).
 */
@Composable
fun RosieSwitch(
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    activeColor: Color = LocalRosieColors.current.accent,
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()

    val thumbOffset by animateDpAsState(
        targetValue = if (checked) 21.dp else 3.dp,
        animationSpec = spring(dampingRatio = 0.72f, stiffness = 560f),
        label = "switchThumb",
    )
    val thumbWidth by animateDpAsState(
        targetValue = if (pressed) 25.dp else 22.dp,
        animationSpec = spring(dampingRatio = 0.75f, stiffness = 620f),
        label = "switchStretch",
    )
    val offBg by animateColorAsState(
        targetValue = if (checked) activeColor else c.elevated,
        label = "switchBg",
    )

    val usePaletteFlow = checked && activeColor == c.accent
    Box(
        modifier = modifier
            .size(width = 48.dp, height = 28.dp)
            .clip(CircleShape)
            .clickable(
                interactionSource = interaction,
                indication = null,
            ) { onCheckedChange(!checked) },
        contentAlignment = Alignment.CenterStart,
    ) {
        if (usePaletteFlow) {
            RosiePaletteFlowSurface(
                paletteName = pal.name,
                customRevision = pal.customRevision,
                cornerRadius = 999.dp,
                animateFlow = true,
                modifier = Modifier.matchParentSize(),
            ) {}
        } else {
            Box(
                modifier = Modifier
                    .matchParentSize()
                    .background(offBg),
            )
        }
        val adjustedOffset = if (checked && pressed) (thumbOffset - 3.dp).coerceAtLeast(3.dp) else thumbOffset
        Box(
            modifier = Modifier
                .offset(x = adjustedOffset)
                .size(width = thumbWidth, height = 22.dp)
                .clip(CircleShape)
                .background(if (checked) Color(0xFFFFFFFF) else c.inkPrimary.copy(alpha = 0.88f)),
        )
    }
}

@Composable
fun RosieToggleRow(
    title: String,
    checked: Boolean,
    onCheckedChange: (Boolean) -> Unit,
    modifier: Modifier = Modifier,
    subtitle: String? = null,
    leadingIcon: RosieIconId? = null,
    leadingTint: Color = LocalRosieColors.current.inkSecondary,
    activeColor: Color = LocalRosieColors.current.accent,
) {
    RosieSettingsRow(
        title = title,
        subtitle = subtitle,
        leadingIcon = leadingIcon,
        leadingTint = leadingTint,
        modifier = modifier,
        onClick = { onCheckedChange(!checked) },
        trailing = {
            RosieSwitch(
                checked = checked,
                onCheckedChange = onCheckedChange,
                activeColor = activeColor,
            )
        },
    )
}

/**
 * Custom Kinetic GPU-Sliding Segmented Control:
 *  - Living obsidian-silk track (`RosieLivingSurface`, ZERO border!)
 *  - Active indicator physically glides between segments with spring physics!
 */
@Composable
fun RosieSegmentedPill(
    labels: List<String>,
    selectedIndex: Int,
    onSelect: (Int) -> Unit,
    modifier: Modifier = Modifier,
    fillWidth: Boolean = false,
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    val reduceMotion = LocalRosieReduceMotion.current
    val safeIndex = selectedIndex.coerceIn(0, (labels.size - 1).coerceAtLeast(0))
    val animatedIndex by animateFloatAsState(
        targetValue = safeIndex.toFloat(),
        animationSpec = if (reduceMotion) tween(90) else spring(dampingRatio = 0.78f, stiffness = 480f),
        label = "segSlide",
    )

    RosieLivingSurface(
        paletteName = pal.name,
        customRevision = pal.customRevision,
        cornerRadius = 999.dp,
        baseColor = c.container,
        tintStrength = 0.055f,
        animateFlow = !reduceMotion,
        modifier = modifier.height(40.dp),
    ) {
        if (fillWidth && labels.isNotEmpty()) {
            BoxWithConstraints(
                modifier = Modifier
                    .fillMaxWidth()
                    .fillMaxHeight()
                    .padding(3.dp),
            ) {
                val segWidth = maxWidth / labels.size
                // Gliding elevated obsidian-silk pill
                RosieLivingSurface(
                    paletteName = pal.name,
                    customRevision = pal.customRevision,
                    cornerRadius = 999.dp,
                    baseColor = c.elevated,
                    tintStrength = 0.14f,
                    animateFlow = !reduceMotion,
                    modifier = Modifier
                        .offset(x = segWidth * animatedIndex)
                        .width(segWidth)
                        .fillMaxHeight(),
                ) {}

                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .fillMaxHeight(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    labels.forEachIndexed { idx, label ->
                        val selected = idx == safeIndex
                        val fg by animateColorAsState(
                            targetValue = if (selected) c.inkPrimary else c.inkSecondary,
                            label = "segFg",
                        )
                        Box(
                            modifier = Modifier
                                .weight(1f)
                                .fillMaxHeight()
                                .clip(CircleShape)
                                .clickable(
                                    interactionSource = remember { MutableInteractionSource() },
                                    indication = null,
                                ) { onSelect(idx) },
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(
                                text = label,
                                style = if (selected) RosieType.RowTitleMedium.copy(fontSize = 13.5.sp) else RosieType.Subtitle,
                                color = fg,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                    }
                }
            }
        } else if (labels.isNotEmpty()) {
            val itemW = 76.dp
            Box(
                modifier = Modifier
                    .width(itemW * labels.size + 6.dp)
                    .fillMaxHeight()
                    .padding(3.dp),
            ) {
                RosieLivingSurface(
                    paletteName = pal.name,
                    customRevision = pal.customRevision,
                    cornerRadius = 999.dp,
                    baseColor = c.elevated,
                    tintStrength = 0.14f,
                    animateFlow = true,
                    modifier = Modifier
                        .offset(x = itemW * animatedIndex)
                        .width(itemW)
                        .fillMaxHeight(),
                ) {}
                Row(
                    modifier = Modifier.fillMaxHeight(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    labels.forEachIndexed { idx, label ->
                        val selected = idx == safeIndex
                        val fg by animateColorAsState(
                            targetValue = if (selected) c.inkPrimary else c.inkSecondary,
                            label = "segCompactFg",
                        )
                        Box(
                            modifier = Modifier
                                .width(itemW)
                                .fillMaxHeight()
                                .clip(CircleShape)
                                .clickable(
                                    interactionSource = remember { MutableInteractionSource() },
                                    indication = null,
                                ) { onSelect(idx) },
                            contentAlignment = Alignment.Center,
                        ) {
                            Text(
                                text = label,
                                style = if (selected) RosieType.RowTitleMedium.copy(fontSize = 13.5.sp) else RosieType.Subtitle,
                                color = fg,
                                maxLines = 1,
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
fun RosieTextField(
    value: String,
    onValueChange: (String) -> Unit,
    modifier: Modifier = Modifier,
    label: String? = null,
    placeholder: String = "",
    singleLine: Boolean = true,
    maxLines: Int = if (singleLine) 1 else 4,
    isPassword: Boolean = false,
    keyboardType: KeyboardType = KeyboardType.Text,
) {
    val c = LocalRosieColors.current
    Column(modifier = modifier.fillMaxWidth()) {
        if (!label.isNullOrBlank()) {
            Text(
                text = label,
                style = RosieType.Caption,
                color = c.inkSecondary,
                modifier = Modifier.padding(start = 4.dp, bottom = 6.dp),
            )
        }
        Surface(
            shape = RoundedCornerShape(RosieDimens.RadiusInput),
            color = c.composer,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Box(
                modifier = Modifier.padding(horizontal = 14.dp, vertical = 13.dp),
                contentAlignment = Alignment.CenterStart,
            ) {
                if (value.isEmpty() && placeholder.isNotEmpty()) {
                    Text(
                        text = placeholder,
                        style = RosieType.RowTitle,
                        color = c.inkMuted,
                        maxLines = 1,
                        overflow = TextOverflow.Ellipsis,
                    )
                }
                BasicTextField(
                    value = value,
                    onValueChange = onValueChange,
                    singleLine = singleLine,
                    maxLines = maxLines,
                    textStyle = RosieType.RowTitle.copy(color = c.inkPrimary),
                    cursorBrush = SolidColor(c.accent),
                    visualTransformation = if (isPassword) PasswordVisualTransformation() else VisualTransformation.None,
                    keyboardOptions = KeyboardOptions(keyboardType = keyboardType),
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }
    }
}

/**
 * Custom Kinetic GPU-Flowing Primary Button (tactile spring press + flowing 3-color palette silk).
 */
@Composable
fun RosiePrimaryButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    icon: RosieIconId? = null,
    enabled: Boolean = true,
    containerColor: Color = LocalRosieColors.current.accent,
    contentColor: Color = LocalRosieColors.current.inkOnAccent,
    contentPadding: PaddingValues = PaddingValues(horizontal = 20.dp, vertical = 12.dp),
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    val reduceMotion = LocalRosieReduceMotion.current
    val interaction = remember { MutableInteractionSource() }
    val useFlow = enabled && containerColor == c.accent

    Box(
        modifier = modifier
            .defaultMinSize(minHeight = 44.dp)
            .tactilePress(interaction, 0.96f)
            .clip(CircleShape)
            .clickable(
                enabled = enabled,
                interactionSource = interaction,
                indication = null,
                onClick = onClick,
            ),
        contentAlignment = Alignment.Center,
    ) {
        if (useFlow) {
            RosiePaletteFlowSurface(
                paletteName = pal.name,
                customRevision = pal.customRevision,
                cornerRadius = 999.dp,
                animateFlow = !reduceMotion,
                modifier = Modifier.matchParentSize(),
            ) {}
        } else {
            Box(
                modifier = Modifier
                    .matchParentSize()
                    .background(if (enabled) containerColor else containerColor.copy(alpha = 0.30f)),
            )
        }
        val fg = if (useFlow) Color(0xFFFFFFFF) else contentColor
        Row(
            modifier = Modifier.padding(contentPadding),
            horizontalArrangement = Arrangement.Center,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (icon != null) {
                RosieIcon(id = icon, tint = fg, size = 18.dp)
                Spacer(Modifier.width(8.dp))
            }
            Text(
                text = text,
                style = RosieType.RowTitleMedium,
                color = fg,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

@Composable
fun RosieSecondaryButton(
    text: String,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    icon: RosieIconId? = null,
    enabled: Boolean = true,
    tint: Color = LocalRosieColors.current.inkPrimary,
    contentPadding: PaddingValues = PaddingValues(horizontal = 16.dp, vertical = 11.dp),
) {
    val c = LocalRosieColors.current
    val interaction = remember { MutableInteractionSource() }
    Surface(
        onClick = onClick,
        enabled = enabled,
        interactionSource = interaction,
        shape = CircleShape,
        color = c.composer,
        modifier = modifier
            .defaultMinSize(minHeight = 42.dp)
            .tactilePress(interaction, 0.96f),
    ) {
        Row(
            modifier = Modifier.padding(contentPadding),
            horizontalArrangement = Arrangement.Center,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            if (icon != null) {
                RosieIcon(id = icon, tint = tint, size = 17.dp)
                Spacer(Modifier.width(7.dp))
            }
            Text(
                text = text,
                style = RosieType.Subtitle,
                color = if (enabled) tint else c.inkMuted,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

@Composable
fun RosieBadge(
    text: String,
    modifier: Modifier = Modifier,
    tint: Color = LocalRosieColors.current.inkSecondary,
    background: Color = LocalRosieColors.current.composer,
) {
    Box(
        modifier = modifier
            .clip(RoundedCornerShape(RosieDimens.RadiusChip))
            .background(background)
            .padding(horizontal = 9.dp, vertical = 4.dp),
    ) {
        Text(
            text = text,
            style = RosieType.Caption,
            color = tint,
            maxLines = 1,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

@Composable
fun RosieChip(
    text: String,
    selected: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    icon: RosieIconId? = null,
) {
    val c = LocalRosieColors.current
    val interaction = remember { MutableInteractionSource() }
    val bg by animateColorAsState(
        targetValue = if (selected) c.accentSoft else c.composer,
        label = "chipBg",
    )
    Surface(
        onClick = onClick,
        interactionSource = interaction,
        shape = CircleShape,
        color = bg,
        modifier = modifier.tactilePress(interaction, 0.95f),
    ) {
        Row(
            modifier = Modifier.padding(horizontal = 14.dp, vertical = 8.dp),
            verticalAlignment = Alignment.CenterVertically,
            horizontalArrangement = Arrangement.spacedBy(6.dp),
        ) {
            if (icon != null) {
                RosieIcon(
                    id = icon,
                    tint = if (selected) c.accent else c.inkSecondary,
                    size = 15.dp,
                )
            }
            Text(
                text = text,
                style = RosieType.Caption,
                color = if (selected) c.accent else c.inkSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
    }
}

@Composable
fun RosieStatusBanner(
    label: String,
    dotColor: Color,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
    actionLabel: String = "Open",
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    val interaction = remember { MutableInteractionSource() }
    RosieLivingSurface(
        paletteName = pal.name,
        customRevision = pal.customRevision,
        cornerRadius = 999.dp,
        baseColor = c.container,
        tintStrength = 0.08f,
        animateFlow = true,
        modifier = modifier
            .fillMaxWidth()
            .tactilePress(interaction, 0.98f)
            .clickable(interactionSource = interaction, indication = null, onClick = onClick),
    ) {
        Row(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 14.dp, vertical = 10.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Box(
                modifier = Modifier
                    .size(8.dp)
                    .clip(CircleShape)
                    .background(dotColor),
            )
            Spacer(Modifier.width(10.dp))
            Text(
                text = label,
                style = RosieType.Subtitle,
                color = c.inkPrimary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
                modifier = Modifier.weight(1f),
            )
            Spacer(Modifier.width(8.dp))
            Text(
                text = actionLabel,
                style = RosieType.Caption,
                color = dotColor,
            )
        }
    }
}

@Composable
fun RosieEmptyState(
    icon: RosieIconId,
    title: String,
    subtitle: String,
    modifier: Modifier = Modifier,
    actionText: String? = null,
    onAction: (() -> Unit)? = null,
) {
    val c = LocalRosieColors.current
    Column(
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 28.dp, vertical = 56.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        Box(
            modifier = Modifier
                .size(54.dp)
                .clip(CircleShape)
                .background(c.container),
            contentAlignment = Alignment.Center,
        ) {
            RosieIcon(id = icon, tint = c.inkSecondary, size = 24.dp)
        }
        Spacer(Modifier.height(16.dp))
        Text(
            text = title,
            style = RosieType.RowTitleMedium,
            color = c.inkPrimary,
            textAlign = TextAlign.Center,
        )
        Spacer(Modifier.height(6.dp))
        Text(
            text = subtitle,
            style = RosieType.Subtitle,
            color = c.inkSecondary,
            textAlign = TextAlign.Center,
            modifier = Modifier.widthIn(max = 360.dp),
        )
        if (!actionText.isNullOrBlank() && onAction != null) {
            Spacer(Modifier.height(20.dp))
            RosieSecondaryButton(text = actionText, onClick = onAction)
        }
    }
}

/**
 * Unified Zero-Border GPU Kinetic Modal Dialog used across the ENTIRE app.
 *
 * Replaces every legacy flat Material `Dialog { Surface(...) }` box with:
 *  - Spring-physics scale & glide entrance (`0.91f -> 1.0f`, `18dp -> 0dp`)
 *  - Deep living smoked-obsidian silk (`RosieLivingSurface`, ZERO borders)
 *  - Consistent header (title, optional subtitle, circular close button), scrollable body,
 *    and clean right-aligned footer bar
 */
@Composable
fun RosieModalDialog(
    title: String,
    onDismiss: () -> Unit,
    subtitle: String? = null,
    titleColor: Color = LocalRosieColors.current.inkPrimary,
    dismissible: Boolean = true,
    showCloseButton: Boolean = dismissible,
    maxWidth: Dp = 500.dp,
    footer: (@Composable RowScope.() -> Unit)? = null,
    content: @Composable ColumnScope.() -> Unit,
) {
    val c = LocalRosieColors.current
    val pal = LocalRosiePalette.current
    val reduceMotion = LocalRosieReduceMotion.current
    val density = LocalDensity.current
    val startY = if (reduceMotion) 0f else with(density) { 18.dp.toPx() }
    val scale = remember { Animatable(if (reduceMotion) 1f else 0.94f) }
    val alpha = remember { Animatable(0f) }
    val transY = remember { Animatable(startY) }

    LaunchedEffect(Unit) {
        if (reduceMotion) {
            alpha.animateTo(1f, tween(90))
        } else {
            launch { scale.animateTo(1f, spring(dampingRatio = 0.82f, stiffness = 520f)) }
            launch { transY.animateTo(0f, spring(dampingRatio = 0.84f, stiffness = 500f)) }
            launch { alpha.animateTo(1f, tween(160)) }
        }
    }

    Dialog(
        onDismissRequest = { if (dismissible) onDismiss() },
        properties = DialogProperties(
            dismissOnBackPress = dismissible,
            dismissOnClickOutside = dismissible,
            usePlatformDefaultWidth = false,
        ),
    ) {
        Box(
            modifier = Modifier
                .fillMaxWidth()
                .padding(horizontal = 20.dp, vertical = 24.dp),
            contentAlignment = Alignment.Center,
        ) {
            Box(
                modifier = Modifier
                    .widthIn(max = maxWidth)
                    .fillMaxWidth()
                    .graphicsLayer {
                        scaleX = scale.value
                        scaleY = scale.value
                        translationY = transY.value
                        this.alpha = alpha.value
                    }
                    .shadow(
                        elevation = 28.dp,
                        shape = RoundedCornerShape(28.dp),
                        ambientColor = Color.Black,
                        spotColor = Color.Black,
                    ),
            ) {
                RosieLivingSurface(
                    paletteName = pal.name,
                    customRevision = pal.customRevision,
                    cornerRadius = 28.dp,
                    baseColor = Color(0xFF111218),
                    tintStrength = 0.085f,
                    animateFlow = true,
                    modifier = Modifier.fillMaxWidth(),
                ) {
                    Column(
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(22.dp),
                    ) {
                        // Header row
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    text = title,
                                    style = RosieType.ScreenTitle.copy(fontSize = 19.sp, lineHeight = 25.sp),
                                    color = titleColor,
                                    maxLines = 2,
                                    overflow = TextOverflow.Ellipsis,
                                )
                                if (!subtitle.isNullOrBlank()) {
                                    Spacer(Modifier.height(3.dp))
                                    Text(
                                        text = subtitle,
                                        style = RosieType.Subtitle,
                                        color = c.inkSecondary,
                                        maxLines = 2,
                                        overflow = TextOverflow.Ellipsis,
                                    )
                                }
                            }
                            if (showCloseButton) {
                                Spacer(Modifier.width(12.dp))
                                RosieIconCircleButton(
                                    icon = RosieIconId.CLOSE,
                                    contentDescription = "Close",
                                    containerColor = c.composer,
                                    size = 34.dp,
                                    iconSize = 16.dp,
                                    onClick = onDismiss,
                                )
                            }
                        }

                        Spacer(Modifier.height(16.dp))

                        // Scrollable body
                        Column(
                            modifier = Modifier
                                .fillMaxWidth()
                                .heightIn(max = 480.dp)
                                .verticalScroll(rememberScrollState()),
                            verticalArrangement = Arrangement.spacedBy(14.dp),
                            content = content,
                        )

                        if (footer != null) {
                            Spacer(Modifier.height(18.dp))
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                horizontalArrangement = Arrangement.spacedBy(10.dp, Alignment.End),
                                verticalAlignment = Alignment.CenterVertically,
                                content = footer,
                            )
                        }
                    }
                }
            }
        }
    }
}
