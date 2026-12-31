package dev.rosie.android.ui.screens

import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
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
import androidx.compose.foundation.layout.widthIn
import androidx.compose.ui.Alignment
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.verticalScroll
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieRoute
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.net.VwpProtocol
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.components.RosieToggleRow
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieType

private fun roleLabel(role: Int): String = when (role) {
    VwpProtocol.ROLE_OWNER -> "Owner"
    VwpProtocol.ROLE_TRUSTED -> "Trusted"
    VwpProtocol.ROLE_CONTACT -> "Contact"
    else -> "Sandbox"
}

@Composable
private fun GuidedEnrollmentCard(
    state: RosieUiState,
    controller: RosieAppController,
) {
    val c = LocalRosieColors.current
    val isRecording = state.micTarget == dev.rosie.android.ui.RosieSessionHub.MicTarget.ENROLL_VOICE
    val isUploading = !isRecording && !state.enrollWaitingRetry && state.enrollSecondsLeft == 0
    val header = when {
        isUploading -> "Saving 40s voiceprint"
        state.enrollWaitingRetry -> "Step ${state.enrollStepIndex + 1}/${state.enrollTotalSteps} · ${state.enrollPromptTitle}"
        isRecording -> "Step ${state.enrollStepIndex + 1}/${state.enrollTotalSteps} · ${state.enrollPromptTitle} · ${state.enrollSecondsLeft}s"
        else -> "Next: Step ${state.enrollStepIndex + 1}/${state.enrollTotalSteps} · ${state.enrollPromptTitle}"
    }
    RosieGroupedSection(title = header) {
        Column(
            modifier = Modifier.padding(16.dp),
            verticalArrangement = Arrangement.spacedBy(12.dp),
        ) {
            if (!isUploading && state.enrollPromptText.isNotBlank()) {
                Text(
                    text = "“${state.enrollPromptText}”",
                    style = RosieType.RowTitle,
                    color = c.inkPrimary,
                )
            }
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                if (state.enrollWaitingRetry) {
                    RosiePrimaryButton(
                        text = "Retry prompt",
                        onClick = { controller.hub.retryEnrollStep() },
                        modifier = Modifier.weight(1f),
                    )
                } else if (isRecording) {
                    RosieSecondaryButton(
                        text = "Retake",
                        icon = RosieIconId.REFRESH,
                        onClick = { controller.hub.retryEnrollStep() },
                        modifier = Modifier.weight(1f),
                    )
                }
                if (!isUploading) {
                    RosieSecondaryButton(
                        text = "Cancel",
                        icon = RosieIconId.STOP,
                        tint = c.coral,
                        onClick = { controller.hub.cancelVoiceEnrollment() },
                        modifier = Modifier.weight(1f),
                    )
                }
            }
        }
    }
}

/**
 * Voice Profiles & Active Speaker RBAC workspace.
 */
@Composable
fun ProfilesScreen(
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val speaker = state.activeSpeaker
    val haloColor = when (speaker.halo) {
        VwpProtocol.HALO_OWNER -> c.sage
        VwpProtocol.HALO_TRUSTED -> c.accent
        VwpProtocol.HALO_INCOGNITO -> c.incognito
        VwpProtocol.HALO_APPROVAL -> c.amber
        else -> c.coral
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
            title = "Voice Profiles",
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.REFRESH,
                    contentDescription = "Refresh profiles",
                    onClick = { controller.hub.syncFromServer() },
                )
            },
        )

        LazyColumn(
            contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
            verticalArrangement = Arrangement.spacedBy(18.dp),
            modifier = Modifier
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxSize(),
        ) {
            item(key = "active_speaker") {
                RosieGroupedSection(title = "Active speaker") {
                    RosieSettingsRow(
                        title = speaker.speakerName.ifBlank { "No speaker verified" },
                        subtitle = "${roleLabel(speaker.role)} · ${RosieTokens.languageLabel(speaker.lang)}",
                        leadingIcon = RosieIconId.SHIELD,
                        leadingTint = haloColor,
                        statusDotColor = haloColor,
                    )
                }
            }

            item(key = "this_device") {
                val enrollTarget = state.profiles.firstOrNull { it.role == VwpProtocol.ROLE_OWNER }?.name
                    ?: state.profiles.firstOrNull()?.name
                    ?: "You"
                if (state.enrollingProfile != null) {
                    GuidedEnrollmentCard(state = state, controller = controller)
                } else {
                    RosieGroupedSection(title = "This device") {
                        RosieSettingsRow(
                            title = "Enroll this mic (40s) · $enrollTarget",
                            leadingIcon = RosieIconId.MIC,
                            leadingTint = c.accent,
                            showChevron = true,
                            onClick = { controller.hub.startVoiceEnrollment(enrollTarget) },
                        )
                        RosieRowDivider(startIndent = 50.dp)
                        RosieToggleRow(
                            title = "Trust this device as Owner",
                            checked = state.cfg.trustDeviceAsOwner,
                            onCheckedChange = { enabled ->
                                controller.hub.updateConfig { it.copy(trustDeviceAsOwner = enabled) }
                            },
                            leadingIcon = RosieIconId.SHIELD,
                            leadingTint = if (state.cfg.trustDeviceAsOwner) c.sage else c.inkSecondary,
                            activeColor = c.sage,
                        )
                    }
                }
            }

            if (state.profiles.isEmpty()) {
                item(key = "profiles_empty") {
                    RosieEmptyState(
                        icon = RosieIconId.PROFILES,
                        title = "No enrolled voice profiles",
                        subtitle = "Enroll this mic above or on desktop Rosie.",
                    )
                }
            } else {
                item(key = "profiles_list") {
                    RosieGroupedSection(title = "Enrolled speakers (${state.profiles.size})") {
                        state.profiles.forEachIndexed { idx, p ->
                            if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                            val sub = buildList {
                                add(roleLabel(p.role))
                                add(RosieTokens.languageLabel(p.lang))
                                add("Voice ${p.voiceStyle}")
                                if (p.enrolledSamples > 0) add("${p.enrolledSamples} samples")
                            }.joinToString(" · ")
                            RosieSettingsRow(
                                title = p.name,
                                subtitle = sub,
                                leadingIcon = RosieIconId.PROFILES,
                                leadingTint = if (p.role == VwpProtocol.ROLE_OWNER) c.sage else c.inkSecondary,
                                showChevron = true,
                                onClick = { controller.push(RosieRoute.ProfileDetail(p.name)) },
                            )
                        }
                    }
                }
            }
        }
    }
}

/**
 * Focused Profile Editor Sub-Screen (Rename, Role, Language, Voice Style, Delete).
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun ProfileDetailScreen(
    profileName: String,
    state: RosieUiState,
    controller: RosieAppController,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    val profile = remember(state.profiles, profileName) {
        state.profiles.firstOrNull { it.name.equals(profileName, true) }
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
            title = profile?.name ?: profileName,
            subtitle = profile?.let { "${roleLabel(it.role)} · ${it.enrolledSamples} samples" },
            onBack = onBack,
        )

        if (profile == null) {
            RosieEmptyState(
                icon = RosieIconId.PROFILES,
                title = "Profile not found",
                subtitle = "This profile may have been renamed or deleted.",
            )
        } else {
            var name by remember(profile) { mutableStateOf(profile.name) }
            var role by remember(profile) {
                mutableStateOf(
                    when (profile.role) {
                        VwpProtocol.ROLE_OWNER -> "owner"
                        VwpProtocol.ROLE_TRUSTED -> "trusted"
                        else -> "contact"
                    },
                )
            }
            var lang by remember(profile) { mutableStateOf(profile.lang) }
            var voice by remember(profile) { mutableStateOf(profile.voiceStyle) }
            var agentPrompt by remember(profile) { mutableStateOf(profile.agentPrompt) }

            Column(
                modifier = Modifier
                    .weight(1f)
                    .widthIn(max = RosieDimens.MaxSettingsWidth)
                    .fillMaxWidth()
                    .verticalScroll(rememberScrollState())
                    .padding(horizontal = RosieDimens.Gutter, vertical = 12.dp),
                verticalArrangement = Arrangement.spacedBy(18.dp),
            ) {
                if (state.enrollingProfile.equals(profile.name, ignoreCase = true)) {
                    GuidedEnrollmentCard(state = state, controller = controller)
                } else {
                    RosieGroupedSection(title = "This device") {
                        RosieSettingsRow(
                            title = "Enroll this mic (40s)",
                            leadingIcon = RosieIconId.MIC,
                            leadingTint = c.accent,
                            showChevron = true,
                            onClick = { controller.hub.startVoiceEnrollment(profile.name) },
                        )
                    }
                }

                RosieGroupedSection(title = "Identity") {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        RosieTextField(value = name, onValueChange = { name = it }, label = "Display name")
                        Text(text = "Access role", style = RosieType.Caption, color = c.inkSecondary)
                        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                            listOf("owner" to "Owner", "trusted" to "Trusted", "contact" to "Contact").forEach { (k, label) ->
                                RosieChip(text = label, selected = role == k, onClick = { role = k })
                            }
                        }
                    }
                }

                RosieGroupedSection(title = "Spoken preferences") {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(14.dp),
                    ) {
                        Text(text = "Preferred language", style = RosieType.Caption, color = c.inkSecondary)
                        FlowRow(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            listOf("en", "tr", "de", "fr", "es", "ja", "ko").forEach { code ->
                                RosieChip(
                                    text = RosieTokens.languageLabel(code),
                                    selected = lang.equals(code, true),
                                    onClick = { lang = code },
                                )
                            }
                        }
                        Text(text = "Voice style", style = RosieType.Caption, color = c.inkSecondary)
                        FlowRow(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            listOf("F1", "F2", "F3", "F4", "F5", "M1", "M2", "M3", "M4", "M5").forEach { v ->
                                RosieChip(text = v, selected = voice.equals(v, true), onClick = { voice = v })
                            }
                        }
                        if (profile.backend.isNotBlank()) {
                            RosieBadge(text = "Backend: ${profile.backend}")
                        }
                    }
                }

                RosieGroupedSection(
                    title = "Agent instructions",
                    footer = "Custom instructions Rosie follows whenever ${profile.name} is speaking (tone, technical jargon, formatting).",
                ) {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieTextField(
                            value = agentPrompt,
                            onValueChange = { agentPrompt = it },
                            placeholder = "e.g. Keep answers crisp, assume C17/Linux context, never summarize code aloud…",
                            singleLine = false,
                        )
                    }
                }

                RosiePrimaryButton(
                    text = "Save profile",
                    onClick = {
                        val trimmed = name.trim()
                        val targetName = if (trimmed.isNotEmpty() && trimmed != profile.name) {
                            controller.hub.renameProfile(profile.name, trimmed)
                            trimmed
                        } else profile.name
                        controller.hub.setProfileRole(targetName, role)
                        controller.hub.setProfilePrefs(targetName, lang, voice)
                        controller.hub.setProfileAgentPrompt(targetName, agentPrompt)
                        controller.showToast("Profile updated")
                        onBack()
                    },
                    modifier = Modifier.fillMaxWidth(),
                )

                Spacer(Modifier.height(6.dp))
                RosieSecondaryButton(
                    text = "Delete profile",
                    icon = RosieIconId.TRASH,
                    tint = c.coral,
                    onClick = {
                        controller.hub.deleteProfile(profile.name)
                        controller.showToast("Profile deleted")
                        onBack()
                    },
                    modifier = Modifier.fillMaxWidth(),
                )
            }
        }
    }
}
