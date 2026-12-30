package dev.rosie.android.ui.screens

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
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
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.navigationBarsPadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.statusBarsPadding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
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
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import dev.rosie.android.core.ModelStudioTab
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.data.ModelControlItem
import dev.rosie.android.data.ModelProviderItem
import dev.rosie.android.data.ModelSpecItem
import dev.rosie.android.data.RoleBindingItem
import dev.rosie.android.ui.RosieAppController
import dev.rosie.android.ui.RosieUiState
import dev.rosie.android.ui.components.RosieBadge
import dev.rosie.android.ui.components.RosieChip
import dev.rosie.android.ui.components.RosieContinuousSlider
import dev.rosie.android.ui.components.RosieDetentSlider
import dev.rosie.android.ui.components.RosieEmptyState
import dev.rosie.android.ui.components.RosieGroupedSection
import dev.rosie.android.ui.components.RosieIconCircleButton
import dev.rosie.android.ui.components.RosieModalDialog
import dev.rosie.android.ui.components.RosiePrimaryButton
import dev.rosie.android.ui.components.RosieRowDivider
import dev.rosie.android.ui.components.RosieSecondaryButton
import dev.rosie.android.ui.components.RosieSegmentedPill
import dev.rosie.android.ui.components.RosieSettingsRow
import dev.rosie.android.ui.components.RosieSubScreenTopBar
import dev.rosie.android.ui.components.RosieSwitch
import dev.rosie.android.ui.components.RosieTextField
import dev.rosie.android.ui.components.RosieToggleRow
import dev.rosie.android.ui.components.thinkingOverrideLabel
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.LocalRosieReduceMotion
import dev.rosie.android.ui.theme.RosieDimens
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType

private val ROLE_META = listOf(
    Triple("chat", "Chat", "Everyday phone & desktop conversation"),
    Triple("agent", "Desktop Agent", "Autonomous multi-step desktop & browser planner"),
    Triple("vision", "Vision", "Screen grounding & visual inspection"),
    Triple("escalate", "Escalate", "Hard reasoning fallback when local model stalls"),
    Triple("dictation", "Dictation Polish", "Fast cleanup for spoken prose"),
    Triple("meeting", "Meeting Notes", "Long-form transcript summaries"),
)

private val PROVIDER_TEMPLATES = listOf(
    "openai" to "OpenAI",
    "anthropic" to "Anthropic",
    "gemini" to "Gemini",
    "openrouter" to "OpenRouter",
    "groq" to "Groq",
    "ollama" to "Ollama",
    "lmstudio" to "LM Studio",
    "vllm" to "vLLM",
)

/**
 * Full M84 Universal Model & Provider Studio.
 *
 * Parity with desktop Rosie:
 *  - Bindings tab: all 6 role bindings + fallback chains + thinking override
 *  - Models tab: capability badges (NO "Text" button!), live Probe, Rebind Provider, Add Custom,
 *    and declarative Basic + Advanced Controls editor from desktop `rosie_model_build_controls()`
 *  - Providers tab: quick-start templates, full Edit (`saveProvider`), Privacy Zone,
 *    `Allow Vault to Cloud`, and live `Fetch /models` discovery with 1-tap registration!
 */
@Composable
fun ModelStudioScreen(
    state: RosieUiState,
    controller: RosieAppController,
    initialTab: ModelStudioTab,
    onBack: () -> Unit,
) {
    val c = LocalRosieColors.current
    var tab by rememberSaveable(initialTab) { mutableStateOf(initialTab) }

    var editingRole by remember { mutableStateOf<String?>(null) }
    var editingModelControls by remember { mutableStateOf<ModelSpecItem?>(null) }
    var rebindingModel by remember { mutableStateOf<ModelSpecItem?>(null) }
    var showAddModelDialog by remember { mutableStateOf(false) }
    var editingProvider by remember { mutableStateOf<ModelProviderItem?>(null) }
    var addingTemplate by remember { mutableStateOf<Pair<String, String>?>(null) }

    Column(
        modifier = Modifier
            .fillMaxSize()
            .background(c.canvas)
            .statusBarsPadding()
            .navigationBarsPadding(),
        horizontalAlignment = Alignment.CenterHorizontally,
    ) {
        RosieSubScreenTopBar(
            title = "Model Studio",
            subtitle = "${state.modelRegistry.models.size} models · ${state.modelRegistry.providers.size} providers",
            onBack = onBack,
            actions = {
                RosieIconCircleButton(
                    icon = RosieIconId.REFRESH,
                    contentDescription = "Sync registry",
                    onClick = { controller.hub.syncFromServer() },
                )
                if (tab == ModelStudioTab.MODELS) {
                    RosieIconCircleButton(
                        icon = RosieIconId.PLUS,
                        contentDescription = "Add custom model",
                        onClick = { showAddModelDialog = true },
                    )
                }
            },
        )

        Box(
            modifier = Modifier
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth()
                .padding(horizontal = RosieDimens.Gutter, vertical = 6.dp),
        ) {
            RosieSegmentedPill(
                labels = listOf("Bindings", "Models", "Providers"),
                selectedIndex = tab.ordinal,
                onSelect = { tab = ModelStudioTab.entries[it] },
                fillWidth = true,
                modifier = Modifier.fillMaxWidth(),
            )
        }

        Box(
            modifier = Modifier
                .weight(1f)
                .widthIn(max = RosieDimens.MaxSettingsWidth)
                .fillMaxWidth(),
        ) {
            val reduceMotion = LocalRosieReduceMotion.current
            AnimatedContent(
                targetState = tab,
                transitionSpec = {
                    val dur = if (reduceMotion) 70 else 190
                    fadeIn(tween(dur)) togetherWith fadeOut(tween(dur - 30))
                },
                label = "modelStudioTab",
            ) { activeTab ->
                when (activeTab) {
                    ModelStudioTab.BINDINGS -> BindingsTab(
                        state = state,
                        onEditRole = { editingRole = it },
                    )
                    ModelStudioTab.MODELS -> ModelsTab(
                        state = state,
                        controller = controller,
                        onOpenControls = { editingModelControls = it },
                        onRebind = { rebindingModel = it },
                        onAddModel = { showAddModelDialog = true },
                    )
                    ModelStudioTab.PROVIDERS -> ProvidersTab(
                        state = state,
                        onEditProvider = { editingProvider = it },
                        onPickTemplate = { addingTemplate = it },
                    )
                }
            }
        }
    }

    // ---- Role Binding Editor Dialog ----
    val roleKey = editingRole
    if (roleKey != null) {
        val currentBinding = state.modelRegistry.bindings[roleKey] ?: RoleBindingItem(roleKey, "", emptyList(), -1)
        RoleBindingDialog(
            roleKey = roleKey,
            current = currentBinding,
            models = state.modelRegistry.models,
            onDismiss = { editingRole = null },
            onSave = { primaryId, fallbacks, thinkingKey ->
                controller.hub.setRoleBinding(roleKey, primaryId, fallbacks, thinkingKey)
                controller.showToast("Updated $roleKey binding")
                editingRole = null
            },
        )
    }

    // ---- Model Controls Dialog (Basic + Advanced Controls) ----
    val ctrlModel = editingModelControls
    if (ctrlModel != null) {
        // Re-fetch latest snapshot of this model so live control changes reflect cleanly
        val latest = state.modelRegistry.models.firstOrNull { it.id == ctrlModel.id } ?: ctrlModel
        ModelControlsDialog(
            model = latest,
            onDismiss = { editingModelControls = null },
            onUpdateControl = { key, value ->
                controller.hub.updateModelControl(latest.id, key, value)
            },
        )
    }

    // ---- Rebind Provider Dialog ----
    val rbModel = rebindingModel
    if (rbModel != null) {
        RosieModalDialog(
            title = "Rebind ${rbModel.displayName}",
            subtitle = "Choose which provider serves this model",
            onDismiss = { rebindingModel = null },
        ) {
            state.modelRegistry.providers.forEach { p ->
                RosieSettingsRow(
                    title = p.name,
                    subtitle = p.baseUrl,
                    value = if (p.id == rbModel.providerId) "Current" else null,
                    onClick = {
                        controller.hub.rebindModelProvider(rbModel.id, p.id)
                        controller.showToast("Rebound to ${p.name}")
                        rebindingModel = null
                    },
                )
            }
        }
    }

    // ---- Add Custom Model Dialog ----
    if (showAddModelDialog) {
        AddCustomModelDialog(
            providers = state.modelRegistry.providers,
            onDismiss = { showAddModelDialog = false },
            onSave = { id, displayName, providerId, wireModelId ->
                controller.hub.saveModelSpec(id, displayName, providerId, wireModelId)
                controller.showToast("Saved model $displayName")
                showAddModelDialog = false
            },
        )
    }

    // ---- Provider Template Quick-Add Dialog ----
    val tpl = addingTemplate
    if (tpl != null) {
        AddProviderTemplateDialog(
            templateId = tpl.first,
            defaultName = tpl.second,
            onDismiss = { addingTemplate = null },
            onAdd = { name, apiKey ->
                controller.hub.addProviderTemplate(tpl.first, name, apiKey)
                controller.showToast("Added $name")
                addingTemplate = null
            },
        )
    }

    // ---- Provider Editor + Live /models Fetch Dialog ----
    val prov = editingProvider
    if (prov != null) {
        val latestProv = state.modelRegistry.providers.firstOrNull { it.id == prov.id } ?: prov
        ProviderEditorDialog(
            provider = latestProv,
            state = state,
            controller = controller,
            onDismiss = {
                controller.clearFetchedModels()
                editingProvider = null
            },
        )
    }
}

@Composable
private fun BindingsTab(
    state: RosieUiState,
    onEditRole: (String) -> Unit,
) {
    val modelsById = remember(state.modelRegistry.models) {
        state.modelRegistry.models.associateBy { it.id }
    }
    if (!state.connected && state.modelRegistry.bindings.isEmpty()) {
        RosieEmptyState(
            icon = RosieIconId.BRAIN,
            title = "Desktop offline",
            subtitle = "Connect to your desktop server to configure role bindings and fallback chains.",
        )
        return
    }
    LazyColumn(
        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
        modifier = Modifier.fillMaxSize(),
    ) {
        item(key = "role_bindings") {
            RosieGroupedSection(
                title = "Task role bindings",
                footer = "Each capability picks a primary model, optional automatic fallbacks, and an optional thinking override.",
            ) {
                ROLE_META.forEachIndexed { idx, (key, title, desc) ->
                    if (idx > 0) RosieRowDivider()
                    val bind = state.modelRegistry.bindings[key]
                    val primaryName = bind?.primaryModelId?.let { modelsById[it]?.displayName ?: it }
                        ?.ifBlank { "Unassigned" } ?: "Unassigned"
                    val sub = buildList {
                        add(desc)
                        if (bind != null && bind.fallbackIds.isNotEmpty()) {
                            add("${bind.fallbackIds.size} fallback${if (bind.fallbackIds.size == 1) "" else "s"}")
                        }
                        if (bind != null && bind.overrideThinking >= 0) {
                            add("Thinking: ${thinkingOverrideLabel(bind.overrideThinking)}")
                        }
                    }.joinToString(" · ")
                    RosieSettingsRow(
                        title = title,
                        subtitle = sub,
                        value = primaryName,
                        showChevron = true,
                        onClick = { onEditRole(key) },
                    )
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ModelsTab(
    state: RosieUiState,
    controller: RosieAppController,
    onOpenControls: (ModelSpecItem) -> Unit,
    onRebind: (ModelSpecItem) -> Unit,
    onAddModel: () -> Unit,
) {
    val c = LocalRosieColors.current
    val providersById = remember(state.modelRegistry.providers) {
        state.modelRegistry.providers.associateBy { it.id }
    }
    if (state.modelRegistry.models.isEmpty()) {
        RosieEmptyState(
            icon = RosieIconId.SLIDERS,
            title = "No models registered",
            subtitle = "Add a provider and fetch its models, or register a custom model ID.",
            actionText = "Add custom model",
            onAction = onAddModel,
        )
        return
    }
    LazyColumn(
        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(14.dp),
        modifier = Modifier.fillMaxSize(),
    ) {
        state.modelRegistry.models.forEach { m ->
            item(key = "model_${m.id}") {
                RosieGroupedSection {
                    Column(
                        modifier = Modifier.padding(16.dp),
                        verticalArrangement = Arrangement.spacedBy(10.dp),
                    ) {
                        Row(
                            modifier = Modifier.fillMaxWidth(),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Column(modifier = Modifier.weight(1f)) {
                                Text(
                                    text = m.displayName.ifBlank { m.id },
                                    style = RosieType.RowTitleMedium,
                                    color = c.inkPrimary,
                                )
                                val provName = providersById[m.providerId]?.name ?: m.providerId
                                Text(
                                    text = "$provName · ${m.modelId}",
                                    style = RosieType.MonoCaption,
                                    color = c.inkSecondary,
                                )
                            }
                            if (m.probed) {
                                RosieBadge(
                                    text = if (m.lastProbeOk) "${m.lastTtftMs} ms" else "Probe failed",
                                    tint = if (m.lastProbeOk) c.sage else c.coral,
                                    background = if (m.lastProbeOk) c.sage.copy(alpha = 0.14f) else c.coral.copy(alpha = 0.14f),
                                )
                            }
                        }

                        // Capability badges — intentionally NO redundant "Text" badge
                        FlowRow(
                            horizontalArrangement = Arrangement.spacedBy(6.dp),
                            verticalArrangement = Arrangement.spacedBy(6.dp),
                        ) {
                            if (m.family.isNotBlank()) RosieBadge(text = m.family)
                            if (m.hasVision) RosieBadge(text = "Vision", tint = c.accent, background = c.accentSoft)
                            if (m.hasThinking) RosieBadge(text = "Thinking · ${m.thinkingMode}")
                        }

                        if (m.lastProbeNote.isNotBlank()) {
                            Text(text = m.lastProbeNote, style = RosieType.Caption, color = c.inkMuted)
                        }

                        FlowRow(
                            horizontalArrangement = Arrangement.spacedBy(8.dp),
                            verticalArrangement = Arrangement.spacedBy(8.dp),
                        ) {
                            if (m.controls.isNotEmpty()) {
                                RosieSecondaryButton(
                                    text = "Controls (${m.controls.size})",
                                    icon = RosieIconId.SLIDERS,
                                    onClick = { onOpenControls(m) },
                                )
                            }
                            RosieSecondaryButton(
                                text = "Probe",
                                icon = RosieIconId.REFRESH,
                                onClick = {
                                    controller.hub.probeModel(m.id, testVision = false)
                                    controller.showToast("Probing ${m.displayName}…")
                                },
                            )
                            if (m.hasVision) {
                                RosieSecondaryButton(
                                    text = "Vision probe",
                                    onClick = {
                                        controller.hub.probeModel(m.id, testVision = true)
                                        controller.showToast("Probing vision…")
                                    },
                                )
                            }
                            RosieSecondaryButton(
                                text = "Rebind",
                                onClick = { onRebind(m) },
                            )
                            if (!m.builtin) {
                                RosieSecondaryButton(
                                    text = "Delete",
                                    tint = c.coral,
                                    onClick = { controller.hub.deleteModelSpec(m.id) },
                                )
                            }
                        }
                    }
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ProvidersTab(
    state: RosieUiState,
    onEditProvider: (ModelProviderItem) -> Unit,
    onPickTemplate: (Pair<String, String>) -> Unit,
) {
    val c = LocalRosieColors.current
    LazyColumn(
        contentPadding = PaddingValues(horizontal = RosieDimens.Gutter, vertical = 10.dp),
        verticalArrangement = Arrangement.spacedBy(18.dp),
        modifier = Modifier.fillMaxSize(),
    ) {
        item(key = "prov_templates") {
            RosieGroupedSection(title = "Quick-add provider") {
                FlowRow(
                    modifier = Modifier.padding(14.dp),
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                    verticalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    PROVIDER_TEMPLATES.forEach { tpl ->
                        RosieChip(
                            text = "+ ${tpl.second}",
                            selected = false,
                            onClick = { onPickTemplate(tpl) },
                        )
                    }
                }
            }
        }

        if (state.modelRegistry.providers.isEmpty()) {
            item(key = "prov_empty") {
                RosieEmptyState(
                    icon = RosieIconId.PLUG,
                    title = "No providers synced",
                    subtitle = "Tap a quick-add template above or connect your desktop server.",
                )
            }
        } else {
            item(key = "prov_list") {
                RosieGroupedSection(title = "Configured providers (${state.modelRegistry.providers.size})") {
                    state.modelRegistry.providers.forEachIndexed { idx, p ->
                        if (idx > 0) RosieRowDivider(startIndent = 50.dp)
                        val sub = buildList {
                            add(p.driver)
                            add(p.privacyZone)
                            if (p.hasApiKey) add("Key saved")
                            if (p.allowVaultToCloud) add("Vault allowed")
                        }.joinToString(" · ")
                        RosieSettingsRow(
                            title = p.name.ifBlank { p.id },
                            subtitle = sub,
                            leadingIcon = RosieIconId.PLUG,
                            leadingTint = if (p.privacyZone.equals("local", true)) c.sage else c.inkSecondary,
                            showChevron = true,
                            onClick = { onEditProvider(p) },
                        )
                    }
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun RoleBindingDialog(
    roleKey: String,
    current: RoleBindingItem,
    models: List<ModelSpecItem>,
    onDismiss: () -> Unit,
    onSave: (primaryId: String, fallbacks: List<String>, thinkingKey: String) -> Unit,
) {
    val c = LocalRosieColors.current
    var primaryId by remember(current) { mutableStateOf(current.primaryModelId) }
    var fallbacks by remember(current) { mutableStateOf(current.fallbackIds) }
    var thinkingKey by remember(current) {
        mutableStateOf(
            when (current.overrideThinking) {
                0 -> "off"
                1 -> "auto"
                2 -> "low"
                3 -> "medium"
                4 -> "high"
                else -> "inherit"
            },
        )
    }

    val thinkingKeys = listOf("inherit", "off", "auto", "low", "medium", "high")
    val thinkingLabels = listOf("Default", "Off", "Auto", "Low", "Med", "High")
    val thinkingIdx = thinkingKeys.indexOf(thinkingKey).coerceAtLeast(0)

    RosieModalDialog(
        title = "Configure ${ROLE_META.firstOrNull { it.first == roleKey }?.second ?: roleKey}",
        subtitle = ROLE_META.firstOrNull { it.first == roleKey }?.third,
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Save binding",
                enabled = primaryId.isNotBlank(),
                onClick = { onSave(primaryId, fallbacks, thinkingKey) },
            )
        },
    ) {
        Text(text = "Primary model", style = RosieType.Caption, color = c.inkSecondary)
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            models.forEach { m ->
                RosieChip(
                    text = m.displayName.ifBlank { m.id },
                    selected = primaryId == m.id,
                    onClick = {
                        primaryId = m.id
                        fallbacks = fallbacks.filterNot { it == m.id }
                    },
                )
            }
        }

        Text(text = "Automatic fallbacks (tap to toggle)", style = RosieType.Caption, color = c.inkSecondary)
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            models.filter { it.id != primaryId }.forEach { m ->
                val active = fallbacks.contains(m.id)
                RosieChip(
                    text = m.displayName.ifBlank { m.id },
                    selected = active,
                    onClick = {
                        fallbacks = if (active) fallbacks - m.id else fallbacks + m.id
                    },
                )
            }
        }

        RosieDetentSlider(
            label = "Thinking override",
            options = thinkingKeys,
            displayLabels = thinkingLabels,
            selectedIndex = thinkingIdx,
            onSelectIndex = { thinkingKey = thinkingKeys[it] },
        )
    }
}

@Composable
private fun ModelControlsDialog(
    model: ModelSpecItem,
    onDismiss: () -> Unit,
    onUpdateControl: (key: String, value: String) -> Unit,
) {
    val c = LocalRosieColors.current
    val basicControls = remember(model.controls) { model.controls.filter { it.tier == 0 } }
    val advancedControls = remember(model.controls) { model.controls.filter { it.tier != 0 } }
    var showAdvanced by remember { mutableStateOf(false) }

    RosieModalDialog(
        title = "${model.displayName} controls",
        subtitle = model.modelId,
        onDismiss = onDismiss,
        maxWidth = 540.dp,
        footer = {
            RosiePrimaryButton(text = "Done", onClick = onDismiss)
        },
    ) {
        basicControls.forEach { ctrl ->
            ModelControlRow(ctrl = ctrl, onCommit = { onUpdateControl(ctrl.key, it) })
        }

        if (advancedControls.isNotEmpty()) {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .clickable { showAdvanced = !showAdvanced }
                    .padding(vertical = 6.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text = "Advanced controls (${advancedControls.size})",
                    style = RosieType.SectionHeader,
                    color = c.accent,
                    modifier = Modifier.weight(1f),
                )
                RosieIcon(
                    id = if (showAdvanced) RosieIconId.CHEVRON_DOWN else RosieIconId.CHEVRON_RIGHT,
                    tint = c.accent,
                    size = 16.dp,
                )
            }
            if (showAdvanced) {
                advancedControls.forEach { ctrl ->
                    ModelControlRow(ctrl = ctrl, onCommit = { onUpdateControl(ctrl.key, it) })
                }
            }
        }
    }
}

private val ORDINAL_LEVEL_TOKENS = setOf(
    "off", "none", "auto", "default", "inherit",
    "minimal", "low", "med", "medium", "high", "xhigh", "max",
)

private val ORDINAL_SLIDER_KEYS = setOf(
    "thinking", "thinking_level", "reasoning_effort", "effort",
    "image_edge", "max_image_edge", "image_detail", "detail",
)

private fun isOrdinalSliderEnum(ctrl: ModelControlItem): Boolean {
    if (ctrl.options.size !in 3..6) return false
    // Strictly numeric stepped scales (e.g. 768|1024|1280|1568|1920|2560)
    if (ctrl.options.all { it.toDoubleOrNull() != null }) return true
    val k = ctrl.key.lowercase()
    // Explicitly reject categorical protocols/styles/modes/formats/providers
    if (k.contains("protocol") || k.contains("style") || k.contains("mode") ||
        k.contains("format") || k.contains("provider") || k.contains("type")
    ) return false
    if (k !in ORDINAL_SLIDER_KEYS) return false
    return ctrl.options.all { it.lowercase() in ORDINAL_LEVEL_TOKENS }
}

private fun prettyControlOption(raw: String): String = when (raw.lowercase()) {
    "auto" -> "Auto"
    "none" -> "None"
    "off" -> "Off"
    "low" -> "Low"
    "medium", "med" -> "Medium"
    "high" -> "High"
    "openai_effort", "openai" -> "OpenAI"
    "qwen_enable", "qwen" -> "Qwen"
    "anthropic" -> "Anthropic"
    "gemini" -> "Gemini"
    "deepseek" -> "DeepSeek"
    "ollama" -> "Ollama"
    else -> raw.split('_', '-').filter { it.isNotBlank() }
        .joinToString(" ") { w -> w.replaceFirstChar { it.uppercase() } }
}

private fun boundedFloatRange(key: String): Pair<ClosedFloatingPointRange<Float>, Int>? = when (key.lowercase()) {
    "temperature", "temp" -> (0f..2f) to 20
    "top_p" -> (0.10f..1.0f) to 18
    "min_p" -> (0f..0.50f) to 10
    "repeat_penalty", "repetition_penalty" -> (1.0f..1.50f) to 10
    "frequency_penalty", "presence_penalty" -> (-2.0f..2.0f) to 16
    else -> null
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun ModelControlRow(
    ctrl: ModelControlItem,
    onCommit: (String) -> Unit,
) {
    val c = LocalRosieColors.current
    Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
        when (ctrl.widget) {
            0 -> {
                val checked = ctrl.value == "1" || ctrl.value.equals("true", true)
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    Column(modifier = Modifier.weight(1f)) {
                        Text(text = ctrl.label, style = RosieType.RowTitle, color = c.inkPrimary)
                        if (ctrl.hint.isNotBlank()) {
                            Text(text = ctrl.hint, style = RosieType.Caption, color = c.inkMuted)
                        }
                    }
                    Spacer(Modifier.width(10.dp))
                    RosieSwitch(
                        checked = checked,
                        onCheckedChange = { onCommit(if (it) "1" else "0") },
                    )
                }
            }
            1 -> {
                val pretty = ctrl.options.map { opt ->
                    if (opt.all { it.isDigit() }) opt else prettyControlOption(opt)
                }
                val curIdx = ctrl.options.indexOfFirst { it.equals(ctrl.value, true) }.coerceAtLeast(0)
                if (isOrdinalSliderEnum(ctrl)) {
                    val badge = if (ctrl.key.lowercase().contains("edge") && ctrl.options[curIdx].all { it.isDigit() }) {
                        "${ctrl.options[curIdx]} px"
                    } else pretty[curIdx]
                    RosieDetentSlider(
                        label = ctrl.label,
                        subtitle = ctrl.hint.ifBlank { null },
                        options = ctrl.options,
                        displayLabels = pretty,
                        selectedIndex = curIdx,
                        valueBadge = badge,
                        onSelectIndex = { idx -> onCommit(ctrl.options[idx]) },
                    )
                } else {
                    Column(verticalArrangement = Arrangement.spacedBy(8.dp)) {
                        Column(verticalArrangement = Arrangement.spacedBy(2.dp)) {
                            Text(text = ctrl.label, style = RosieType.RowTitle, color = c.inkPrimary)
                            if (ctrl.hint.isNotBlank()) {
                                Text(text = ctrl.hint, style = RosieType.Caption, color = c.inkMuted)
                            }
                        }
                        if (ctrl.options.size in 2..4 && pretty.all { it.length <= 12 }) {
                            RosieSegmentedPill(
                                labels = pretty,
                                selectedIndex = curIdx,
                                fillWidth = true,
                                onSelect = { idx -> onCommit(ctrl.options[idx]) },
                            )
                        } else {
                            // Clean multi-row segmented selector tray (e.g. Think Protocol: Auto / OpenAI / Qwen / Anthropic / Gemini / None)
                            val cols = if (ctrl.options.size == 4) 2 else 3
                            val rows = ctrl.options.indices.chunked(cols)
                            Column(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .clip(RoundedCornerShape(16.dp))
                                    .background(Color(0xFF151721))
                                    .padding(4.dp),
                                verticalArrangement = Arrangement.spacedBy(4.dp),
                            ) {
                                rows.forEach { rowIndices ->
                                    Row(
                                        modifier = Modifier.fillMaxWidth(),
                                        horizontalArrangement = Arrangement.spacedBy(4.dp),
                                    ) {
                                        rowIndices.forEach { idx ->
                                            val selected = idx == curIdx
                                            Box(
                                                modifier = Modifier
                                                    .weight(1f)
                                                    .height(36.dp)
                                                    .clip(RoundedCornerShape(12.dp))
                                                    .background(if (selected) c.accentSoft else Color.Transparent)
                                                    .clickable { onCommit(ctrl.options[idx]) },
                                                contentAlignment = Alignment.Center,
                                            ) {
                                                Text(
                                                    text = pretty[idx],
                                                    style = RosieType.Caption,
                                                    color = if (selected) c.inkPrimary else c.inkSecondary,
                                                    maxLines = 1,
                                                    overflow = TextOverflow.Ellipsis,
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
            2 -> {
                // Float controls: bounded ranges (temperature, top_p, repeat_penalty) get a tactile GPU slider!
                val spec = boundedFloatRange(ctrl.key)
                if (spec != null) {
                    val (range, ticks) = spec
                    val initial = ctrl.value.replace(',', '.').toFloatOrNull()?.coerceIn(range.start, range.endInclusive)
                        ?: ((range.start + range.endInclusive) * 0.5f)
                    var liveVal by remember(ctrl.key, ctrl.value) { mutableStateOf(initial) }
                    RosieContinuousSlider(
                        label = ctrl.label,
                        valueText = String.format(java.util.Locale.US, "%.2f", liveVal),
                        value = liveVal,
                        range = range,
                        hapticTicks = ticks,
                        onValueChange = { liveVal = it },
                        onValueChangeFinished = { finalV ->
                            onCommit(String.format(java.util.Locale.US, "%.2f", finalV))
                        },
                    )
                } else {
                    var text by remember(ctrl.key, ctrl.value) { mutableStateOf(ctrl.value) }
                    Row(
                        modifier = Modifier.fillMaxWidth(),
                        verticalAlignment = Alignment.Bottom,
                        horizontalArrangement = Arrangement.spacedBy(8.dp),
                    ) {
                        RosieTextField(
                            value = text,
                            onValueChange = { text = it },
                            label = ctrl.label,
                            placeholder = ctrl.hint,
                            keyboardType = KeyboardType.Decimal,
                            modifier = Modifier.weight(1f),
                        )
                        RosieSecondaryButton(text = "Set", onClick = { onCommit(text.trim()) })
                    }
                }
            }
            else -> {
                var text by remember(ctrl.key, ctrl.value) { mutableStateOf(ctrl.value) }
                Row(
                    modifier = Modifier.fillMaxWidth(),
                    verticalAlignment = Alignment.Bottom,
                    horizontalArrangement = Arrangement.spacedBy(8.dp),
                ) {
                    RosieTextField(
                        value = text,
                        onValueChange = { text = it },
                        label = ctrl.label,
                        placeholder = ctrl.hint,
                        singleLine = ctrl.widget != 5,
                        keyboardType = if (ctrl.widget == 3) KeyboardType.Number else KeyboardType.Text,
                        modifier = Modifier.weight(1f),
                    )
                    RosieSecondaryButton(text = "Set", onClick = { onCommit(text.trim()) })
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun AddCustomModelDialog(
    providers: List<ModelProviderItem>,
    onDismiss: () -> Unit,
    onSave: (id: String, displayName: String, providerId: String, wireModelId: String) -> Unit,
) {
    val c = LocalRosieColors.current
    var displayName by remember { mutableStateOf("") }
    var wireModelId by remember { mutableStateOf("") }
    var providerId by remember { mutableStateOf(providers.firstOrNull()?.id ?: "") }

    RosieModalDialog(
        title = "Add custom model",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Save",
                enabled = wireModelId.trim().isNotEmpty() && providerId.isNotBlank(),
                onClick = {
                    val label = displayName.trim().ifBlank { wireModelId.trim() }
                    val slug = label.lowercase().replace(Regex("[^a-z0-9]+"), "-").trim('-').ifBlank { "custom-model" }
                    onSave(slug, label, providerId, wireModelId.trim())
                },
            )
        },
    ) {
        RosieTextField(value = displayName, onValueChange = { displayName = it }, label = "Display name", placeholder = "Qwen3 14B")
        RosieTextField(value = wireModelId, onValueChange = { wireModelId = it }, label = "Wire model ID", placeholder = "qwen3:14b")
        Text(text = "Provider", style = RosieType.Caption, color = c.inkSecondary)
        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            providers.forEach { p ->
                RosieChip(text = p.name, selected = providerId == p.id, onClick = { providerId = p.id })
            }
        }
    }
}

@Composable
private fun AddProviderTemplateDialog(
    templateId: String,
    defaultName: String,
    onDismiss: () -> Unit,
    onAdd: (name: String, apiKey: String) -> Unit,
) {
    @Suppress("UNUSED_VARIABLE")
    val tid = templateId
    var name by remember(defaultName) { mutableStateOf(defaultName) }
    var apiKey by remember { mutableStateOf("") }

    RosieModalDialog(
        title = "Add $defaultName",
        onDismiss = onDismiss,
        footer = {
            RosieSecondaryButton(text = "Cancel", onClick = onDismiss)
            RosiePrimaryButton(
                text = "Add",
                enabled = name.trim().isNotEmpty(),
                onClick = { onAdd(name.trim(), apiKey.trim()) },
            )
        },
    ) {
        RosieTextField(value = name, onValueChange = { name = it }, label = "Provider label")
        RosieTextField(
            value = apiKey,
            onValueChange = { apiKey = it },
            label = "API key (optional for local servers)",
            isPassword = true,
        )
    }
}

@Composable
private fun ProviderEditorDialog(
    provider: ModelProviderItem,
    state: RosieUiState,
    controller: RosieAppController,
    onDismiss: () -> Unit,
) {
    val c = LocalRosieColors.current
    var name by remember(provider) { mutableStateOf(provider.name) }
    var baseUrl by remember(provider) { mutableStateOf(provider.baseUrl) }
    var apiKey by remember(provider) { mutableStateOf("") }
    var privacyZone by remember(provider) { mutableStateOf(provider.privacyZone) }
    var allowVault by remember(provider) { mutableStateOf(provider.allowVaultToCloud) }

    val discovered = if (state.fetchedModelsProviderId == provider.id) state.fetchedModels else emptyList()

    RosieModalDialog(
        title = provider.name.ifBlank { provider.id },
        subtitle = provider.driver,
        onDismiss = onDismiss,
        maxWidth = 540.dp,
        footer = {
            if (!provider.builtin) {
                RosieSecondaryButton(
                    text = "Delete",
                    tint = c.coral,
                    onClick = {
                        controller.hub.deleteProvider(provider.id)
                        onDismiss()
                    },
                )
                Spacer(Modifier.weight(1f))
            }
            RosiePrimaryButton(
                text = "Save provider",
                onClick = {
                    controller.hub.saveProvider(
                        id = provider.id,
                        name = name.trim().ifBlank { provider.name },
                        driver = provider.driver,
                        baseUrl = baseUrl.trim(),
                        apiKey = apiKey.trim().ifEmpty { "__KEEP__" },
                        privacyZone = privacyZone,
                        allowVaultToCloud = allowVault,
                    )
                    controller.showToast("Provider saved")
                    onDismiss()
                },
            )
        },
    ) {
        RosieTextField(value = name, onValueChange = { name = it }, label = "Name")
        RosieTextField(value = baseUrl, onValueChange = { baseUrl = it }, label = "Base URL", placeholder = "https://…")
        RosieTextField(
            value = apiKey,
            onValueChange = { apiKey = it },
            label = "API key",
            placeholder = if (provider.hasApiKey) "${provider.apiKeyMasked} (leave blank to keep)" else "Paste API key",
            isPassword = true,
        )

        Text(text = "Privacy zone", style = RosieType.Caption, color = c.inkSecondary)
        Row(horizontalArrangement = Arrangement.spacedBy(8.dp)) {
            listOf("local" to "Local", "lan" to "LAN", "cloud" to "Cloud").forEach { (k, label) ->
                RosieChip(text = label, selected = privacyZone.equals(k, true), onClick = { privacyZone = k })
            }
        }

        RosieToggleRow(
            title = "Allow Drop-Vault to cloud",
            subtitle = "Permit sending private Vault excerpts to this provider",
            checked = allowVault,
            onCheckedChange = { allowVault = it },
        )

        RosieSecondaryButton(
            text = if (state.isFetchingProviderModels && state.fetchedModelsProviderId == provider.id) {
                "Fetching /models…"
            } else {
                "Fetch /models from provider"
            },
            icon = RosieIconId.REFRESH,
            onClick = { controller.fetchModelsForProvider(provider.id) },
            modifier = Modifier.fillMaxWidth(),
        )

        if (discovered.isNotEmpty()) {
            Text(
                text = "Discovered models (${discovered.size}) — tap to register",
                style = RosieType.Caption,
                color = c.sage,
            )
            Column(verticalArrangement = Arrangement.spacedBy(6.dp)) {
                discovered.take(12).forEach { dm ->
                    Surface(
                        onClick = {
                            val slug = "${provider.id}-${dm.id}".lowercase()
                                .replace(Regex("[^a-z0-9]+"), "-")
                                .trim('-')
                                .take(48)
                            controller.hub.saveModelSpec(slug, dm.name, provider.id, dm.id)
                            controller.showToast("Registered ${dm.name}")
                        },
                        shape = RoundedCornerShape(14.dp),
                        color = c.composer,
                        modifier = Modifier.fillMaxWidth(),
                    ) {
                        Row(
                            modifier = Modifier.padding(horizontal = 14.dp, vertical = 11.dp),
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            Text(
                                text = dm.name,
                                style = RosieType.Subtitle,
                                color = c.inkPrimary,
                                modifier = Modifier.weight(1f),
                            )
                            RosieIcon(id = RosieIconId.PLUS, tint = c.accent, size = 16.dp)
                        }
                    }
                }
            }
        }
    }
}
