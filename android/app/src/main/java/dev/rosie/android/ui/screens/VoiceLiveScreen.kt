package dev.rosie.android.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieSessionHub
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBottomEdgeGlow
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieMascotHost
import dev.rosie.android.ui.components.RosiePaletteFlowSurface
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

/**
 * Full-Screen Living Voice Mode:
 *  - Razor-crisp halo-free 180dp 5-band Goertzel Wild Rose
 *  - Bottom GPU fluid frequency silk horizon reacting in real time to BOTH your voice AND Rosie's TTS!
 *  - ZERO borders/rings on controls — sleek borderless flowing-palette center mic/stop button
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun VoiceLiveScreen(
    state: RosieUiState,
    controller: RosieAppController,
    isScreenActive: Boolean,
    onClose: () -> Unit,
) {
    val c = LocalRosieColors.current
    val reduceMotion = LocalRosieReduceMotion.current
    val isListening = state.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT

    LaunchedEffect(Unit) {
        if (state.connected && state.micTarget == RosieSessionHub.MicTarget.NONE && !state.isChatInFlight) {
            controller.hub.startVoiceChatCapture()
            controller.refresh()
        }
    }

    val statusText = when {
        !state.connected -> "Offline"
        isListening -> "Listening"
        state.isChatInFlight -> "Thinking"
        state.isTtsSpeaking -> "Speaking"
        else -> "Tap to speak"
    }

    Box(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas),
    ) {
        // Calm Dual-Stream Stacked 5-Band Frequency-Shining Silk Horizon
        // User voice swells & shines Stream A (left/low-mid); Rosie TTS swells & shines Stream B (right/mid-high)
        val speakerBias = when {
            isListening -> -1f
            state.isTtsSpeaking -> 1f
            else -> 0f
        }
        RosieBottomEdgeGlow(
            paletteName = state.cfg.palette,
            intensity = state.cfg.glowIntensity,
            active = isScreenActive,
            customRevision = state.customColorRevision,
            peakScale = if (isListening || state.isTtsSpeaking) 0.40f else 0.24f,
            audioBus = controller.audioBus,
            speakerBias = speakerBias,
            modifier = Modifier
                .align(Alignment.BottomCenter)
                .fillMaxWidth()
                .height(310.dp),
        )

        Column(
            modifier = Modifier
                .fillMaxSize()
                .statusBarsPadding()
                .navigationBarsPadding()
                .padding(horizontal = 20.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
                horizontalArrangement = Arrangement.SpaceBetween,
            ) {
                RosieIconCircleButton(
                    icon = RosieIconId.BACK,
                    contentDescription = "Back to chat",
                    onClick = onClose,
                )
                RosieIconCircleButton(
                    icon = if (state.cfg.ttsEnabled) RosieIconId.VOLUME_ON else RosieIconId.VOLUME_OFF,
                    contentDescription = "Toggle phone voice",
                    tint = if (state.cfg.ttsEnabled) c.inkPrimary else c.inkMuted,
                    onClick = {
                        controller.hub.updateConfig { it.copy(ttsEnabled = !it.ttsEnabled) }
                        if (!controller.hub.cfg.ttsEnabled) controller.hub.ttsPlayer.stop()
                    },
                )
            }

            Spacer(Modifier.weight(0.75f))

            RosieMascotHost(
                state = state.mascotState,
                paletteName = state.cfg.palette,
                personality = state.cfg.mascotPersonality,
                colorMode = state.cfg.mascotColorMode,
                privacyHalo = state.privacyHalo,
                drawHalo = false,
                radiusFraction = 0.42f,
                active = isScreenActive,
                audioBus = controller.audioBus,
                listenToAudio = true,
                onTap = {
                    if (state.isTtsSpeaking) {
                        controller.hub.ttsPlayer.stop()
                        controller.hub.startVoiceChatCapture()
                    } else if (isListening) {
                        controller.hub.stopMicCapture(cancel = false)
                    } else {
                        controller.hub.startVoiceChatCapture()
                    }
                    controller.refresh()
                },
                modifier = Modifier.size(180.dp),
            )

            Spacer(Modifier.height(14.dp))

            AnimatedContent(
                targetState = statusText,
                transitionSpec = {
                    if (reduceMotion) fadeIn(tween(80)) togetherWith fadeOut(tween(60))
                    else fadeIn(tween(220)) togetherWith fadeOut(tween(180))
                },
                label = "liveStatusText",
            ) { txt ->
                Text(
                    text = txt,
                    style = RosieType.Subtitle,
                    color = c.inkSecondary,
                )
            }

            Spacer(Modifier.height(22.dp))

            Box(
                modifier = Modifier
                    .widthIn(max = RosieDimens.MaxReadingWidth)
                    .fillMaxWidth()
                    .weight(1f)
                    .verticalScroll(rememberScrollState()),
                contentAlignment = Alignment.TopCenter,
            ) {
                val preview = state.livePreview
                val reply = state.streamingMarkdown.ifBlank {
                    state.activeWindow.messages.lastOrNull { it.role == ChatSessionStore.Role.ASSISTANT }?.text.orEmpty()
                }
                if (preview != null && preview.words.isNotEmpty()) {
                    FlowRow(
                        horizontalArrangement = Arrangement.spacedBy(6.dp, Alignment.CenterHorizontally),
                        verticalArrangement = Arrangement.spacedBy(4.dp),
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        preview.words.forEach { w ->
                            val boost = w.loudness.coerceIn(0f, 1f)
                            val sp = (18f + boost * 4.5f).sp
                            Text(
                                text = w.text,
                                style = RosieType.Prose.copy(fontSize = sp, lineHeight = 27.sp),
                                color = c.inkPrimary.copy(alpha = 0.75f + 0.25f * boost),
                            )
                        }
                    }
                } else if (reply.isNotBlank()) {
                    Text(
                        text = reply,
                        style = RosieType.Prose.copy(fontSize = 17.sp, lineHeight = 25.sp),
                        color = c.inkPrimary.copy(alpha = 0.94f),
                        textAlign = TextAlign.Center,
                        modifier = Modifier.padding(horizontal = 12.dp),
                    )
                }
            }

            // Borderless High-Contrast Thumb Controls
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(bottom = 28.dp, top = 12.dp),
                horizontalArrangement = Arrangement.spacedBy(22.dp, Alignment.CenterHorizontally),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RosieIconCircleButton(
                    icon = RosieIconId.KEYBOARD,
                    contentDescription = "Switch to keyboard",
                    containerColor = Color(0xFF171820),
                    tint = c.inkPrimary,
                    size = 54.dp,
                    iconSize = 21.dp,
                    onClick = onClose,
                )

                // Centerpiece Borderless Living GPU Flow Button (ZERO outline ring!)
                val centerInteraction = remember { MutableInteractionSource() }
                val onCenterClick = {
                    if (isListening) {
                        controller.hub.stopMicCapture(cancel = false)
                    } else {
                        controller.hub.ttsPlayer.stop()
                        controller.hub.startVoiceChatCapture()
                    }
                    controller.refresh()
                }
                AnimatedContent(
                    targetState = isListening,
                    transitionSpec = {
                        if (reduceMotion) {
                            fadeIn(tween(80)) togetherWith fadeOut(tween(60))
                        } else {
                            (fadeIn(tween(240)) + scaleIn(initialScale = 0.90f, animationSpec = tween(240))) togetherWith
                                (fadeOut(tween(190)) + scaleOut(targetScale = 0.90f, animationSpec = tween(190)))
                        }
                    },
                    label = "liveCenterBtn",
                ) { listeningNow ->
                    if (listeningNow) {
                        RosiePaletteFlowSurface(
                            paletteName = state.cfg.palette,
                            customRevision = state.customColorRevision,
                            cornerRadius = 999.dp,
                            animateFlow = isScreenActive && !reduceMotion,
                            boost = 0.2f,
                            modifier = Modifier
                                .size(66.dp)
                                .clickable(
                                    interactionSource = centerInteraction,
                                    indication = null,
                                    onClick = onCenterClick,
                                ),
                        ) {
                            Box(modifier = Modifier.matchParentSize(), contentAlignment = Alignment.Center) {
                                RosieIcon(
                                    id = RosieIconId.STOP,
                                    contentDescription = "Finish speaking",
                                    tint = Color.White,
                                    size = 19.dp,
                                )
                            }
                        }
                    } else {
                        Box(
                            modifier = Modifier
                                .size(66.dp)
                                .clip(CircleShape)
                                .background(Color(0xFF1A1C24))
                                .clickable(
                                    interactionSource = centerInteraction,
                                    indication = null,
                                    onClick = onCenterClick,
                                ),
                            contentAlignment = Alignment.Center,
                        ) {
                            RosieIcon(
                                id = RosieIconId.MIC,
                                contentDescription = "Speak",
                                tint = c.inkPrimary,
                                size = 25.dp,
                            )
                        }
                    }
                }

                RosieIconCircleButton(
                    icon = RosieIconId.CLOSE,
                    contentDescription = "End live voice",
                    size = 54.dp,
                    iconSize = 21.dp,
                    containerColor = Color(0xFF1E1418),
                    tint = Color(0xFFFF7A86),
                    onClick = {
                        controller.stopActiveTurn()
                        onClose()
                    },
                )
            }
        }
    }
}
