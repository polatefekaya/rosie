package dev.rosie.android.ui.components

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.defaultMinSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.ComposerMode
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

private enum class ComposerAction { VOICE_LIVE, SEND, STOP }

/**
 * Floating Zero-Border Living Obsidian Capsule Composer.
 *
 *  - ZERO borders or outline rings!
 *  - Right voice slot hosts a big, naked (`44dp`, zero background disc!) Living Wild Rose mascot
 *  - Morphs smoothly into a crisp Send `↑` when typing, or a borderless flowing-palette Stop while busy
 */
@Composable
fun RosieComposer(
    text: String,
    onTextChange: (String) -> Unit,
    onSend: () -> Unit,
    onVoiceLive: () -> Unit,
    onQuickMic: () -> Unit,
    onStop: () -> Unit,
    onToolsClick: () -> Unit,
    modifier: Modifier = Modifier,
    mode: ComposerMode = ComposerMode.CHAT,
    onModeChange: ((ComposerMode) -> Unit)? = null,
    showModePill: Boolean = false,
    incognito: Boolean = false,
    isBusy: Boolean = false,
    isMicListening: Boolean = false,
    attachedDocTitle: String? = null,
    onClearAttachment: (() -> Unit)? = null,
    paletteName: String = "rose",
    customRevision: Int = 0,
    mascotState: MascotState = MascotState.IDLE,
    mascotPersonality: String = "playful",
    mascotColorMode: String = "theme",
    privacyHalo: Int = VwpProtocol.HALO_OWNER,
    audioBus: MascotAudioBus? = null,
    isScreenActive: Boolean = true,
) {
    val c = LocalRosieColors.current
    val hasText = text.trim().isNotEmpty()
    val action = when {
        isBusy -> ComposerAction.STOP
        hasText -> ComposerAction.SEND
        else -> ComposerAction.VOICE_LIVE
    }
    val placeholder = when {
        mode == ComposerMode.TASK -> "Describe a desktop task"
        incognito -> "Ask Rosie off the record"
        else -> "Ask Rosie"
    }

    Column(
        modifier = modifier
            .fillMaxWidth()
            .padding(horizontal = 14.dp, vertical = 10.dp),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        if (showModePill && onModeChange != null) {
            RosieSegmentedPill(
                labels = listOf("Chat", "Task"),
                selectedIndex = if (mode == ComposerMode.TASK) 1 else 0,
                onSelect = { onModeChange(if (it == 1) ComposerMode.TASK else ComposerMode.CHAT) },
            )
            Spacer(Modifier.height(10.dp))
        }

        RosieLivingSurface(
            paletteName = paletteName,
            customRevision = customRevision,
            cornerRadius = RosieDimens.RadiusComposer,
            baseColor = Color(0xFF15161D),
            tintStrength = when {
                isMicListening -> 0.16f
                isBusy -> 0.12f
                hasText -> 0.08f
                else -> 0.06f
            },
            animateFlow = isScreenActive,
            modifier = Modifier.fillMaxWidth(),
        ) {
            Column(modifier = Modifier.padding(start = 8.dp, end = 8.dp, top = 5.dp, bottom = 5.dp)) {
                if (!attachedDocTitle.isNullOrBlank()) {
                    Row(
                        modifier = Modifier
                            .padding(start = 8.dp, top = 4.dp, bottom = 4.dp)
                            .clip(CircleShape)
                            .background(c.elevated)
                            .padding(horizontal = 10.dp, vertical = 5.dp),
                        verticalAlignment = Alignment.CenterVertically,
                    ) {
                        RosieIcon(id = RosieIconId.VAULT, tint = c.accent, size = 14.dp)
                        Spacer(Modifier.width(6.dp))
                        Text(
                            text = attachedDocTitle,
                            style = RosieType.Caption,
                            color = c.inkPrimary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                            modifier = Modifier.weight(1f, fill = false),
                        )
                        if (onClearAttachment != null) {
                            Spacer(Modifier.width(6.dp))
                            RosieIcon(
                                id = RosieIconId.CLOSE,
                                contentDescription = "Remove note",
                                tint = c.inkSecondary,
                                size = 14.dp,
                                modifier = Modifier.clickable { onClearAttachment() },
                            )
                        }
                    }
                }

                Row(
                    modifier = Modifier
                        .fillMaxWidth()
                        .defaultMinSize(minHeight = 46.dp),
                    verticalAlignment = Alignment.Bottom,
                ) {
                    // Left `+` Tools button (uniform 46dp height for exact vertical centering)
                    Box(
                        modifier = Modifier
                            .size(46.dp)
                            .clip(CircleShape)
                            .clickable(onClick = onToolsClick),
                        contentAlignment = Alignment.Center,
                    ) {
                        RosieIcon(
                            id = RosieIconId.PLUS,
                            contentDescription = "Tools",
                            tint = c.inkSecondary,
                            size = 20.dp,
                        )
                    }

                    // Multi-line text input
                    Box(
                        modifier = Modifier
                            .weight(1f)
                            .padding(horizontal = 6.dp, vertical = 12.dp),
                        contentAlignment = Alignment.CenterStart,
                    ) {
                        if (text.isEmpty()) {
                            Text(
                                text = placeholder,
                                style = RosieType.Prose,
                                color = c.inkMuted,
                                maxLines = 1,
                                overflow = TextOverflow.Ellipsis,
                            )
                        }
                        BasicTextField(
                            value = text,
                            onValueChange = onTextChange,
                            maxLines = 5,
                            textStyle = RosieType.Prose.copy(color = c.inkPrimary),
                            cursorBrush = SolidColor(c.accent),
                            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                            keyboardActions = KeyboardActions(onSend = { if (hasText && !isBusy) onSend() }),
                            modifier = Modifier.fillMaxWidth(),
                        )
                    }

                    // Quick inline Mic button (uniform 46dp height so icon is mathematically centered!)
                    Box(
                        modifier = Modifier
                            .size(width = 42.dp, height = 46.dp)
                            .clip(CircleShape)
                            .background(if (isMicListening) c.accentSoft else Color.Transparent)
                            .clickable(onClick = onQuickMic),
                        contentAlignment = Alignment.Center,
                    ) {
                        RosieIcon(
                            id = RosieIconId.MIC,
                            contentDescription = "Speak",
                            tint = if (isMicListening) c.accent else c.inkSecondary,
                            size = 19.dp,
                        )
                    }

                    Spacer(Modifier.width(2.dp))

                    // Right Action: Big Naked Living Wild Rose (NO bg circle!) <-> Send ↑ <-> Flowing Stop
                    AnimatedContent(
                        targetState = action,
                        transitionSpec = {
                            (scaleIn(initialScale = 0.82f, animationSpec = tween(160)) + fadeIn(tween(140))) togetherWith
                                (scaleOut(targetScale = 0.82f, animationSpec = tween(120)) + fadeOut(tween(100)))
                        },
                        label = "composerAction",
                    ) { act ->
                        when (act) {
                            ComposerAction.VOICE_LIVE -> {
                                Box(
                                    modifier = Modifier.size(46.dp),
                                    contentAlignment = Alignment.Center,
                                ) {
                                    RosieMascotHost(
                                        state = mascotState,
                                        paletteName = paletteName,
                                        personality = mascotPersonality,
                                        colorMode = mascotColorMode,
                                        privacyHalo = privacyHalo,
                                        drawHalo = false,
                                        radiusFraction = 0.46f,
                                        active = isScreenActive,
                                        audioBus = audioBus,
                                        listenToAudio = true,
                                        onTap = onVoiceLive,
                                        modifier = Modifier.size(44.dp),
                                    )
                                }
                            }

                            ComposerAction.SEND -> {
                                Surface(
                                    onClick = onSend,
                                    shape = CircleShape,
                                    color = c.inkPrimary,
                                    modifier = Modifier.size(44.dp),
                                ) {
                                    Box(contentAlignment = Alignment.Center) {
                                        RosieIcon(
                                            id = RosieIconId.ARROW_UP,
                                            contentDescription = "Send",
                                            tint = Color(0xFF07080B),
                                            size = 20.dp,
                                        )
                                    }
                                }
                            }

                            ComposerAction.STOP -> {
                                RosiePaletteFlowSurface(
                                    paletteName = paletteName,
                                    customRevision = customRevision,
                                    cornerRadius = 999.dp,
                                    animateFlow = isScreenActive,
                                    modifier = Modifier
                                        .size(44.dp)
                                        .clickable(onClick = onStop),
                                ) {
                                    Box(
                                        modifier = Modifier.matchParentSize(),
                                        contentAlignment = Alignment.Center,
                                    ) {
                                        RosieIcon(
                                            id = RosieIconId.STOP,
                                            contentDescription = "Stop",
                                            tint = Color.White,
                                            size = 15.dp,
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
