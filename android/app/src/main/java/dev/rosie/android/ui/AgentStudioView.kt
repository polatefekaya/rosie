package dev.rosie.android.ui

import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import dev.rosie.android.data.WorkflowStore
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieRow
import dev.rosie.android.design.RosieSegmentedBar
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Borderless Desktop Control Surface:
 *  - Segmented cleanly into `Agent` · `Workflows` · `Dictate` (zero card-in-card clutter!)
 *  - `Agent`: live Wild-Rose desktop mirror, steer/launch input, Pause / Resume / Stop, Tier-2 review
 *  - `Workflows`: clean hairline-separated list + bottom-sheet editor & run actions
 *  - `Dictate`: explicit opt-in **Remote Dictate to Desktop** (`VWP_FLAG_DESKTOP_MIC = true`),
 *    strictly separated from phone chat so desktop only receives typed dictation when chosen here!
 */
class AgentStudioView(
    context: Context,
    private val hub: RosieSessionHub,
    private val hasMicPermission: () -> Boolean,
    private val requestMicPermission: () -> Unit,
) : LinearLayout(context) {

    val mascotView: RosieMascotView
    val dictateMascot: RosieMascotView

    private val segBar: RosieSegmentedBar
    private val agentPane: LinearLayout
    private val workflowsPane: LinearLayout
    private val dictatePane: LinearLayout

    // Agent live controls
    private val approvalBanner: LinearLayout
    private val approvalSummary: TextView
    private val agentStateText: TextView
    private val agentGoalText: TextView
    private val agentMetaText: TextView
    private val taskInputWrap: LinearLayout
    private val pauseBtn: TextView
    private val resumeBtn: TextView
    private val stopBtn: TextView
    private val runBtn: TextView

    // Workflows
    private val workflowsList: LinearLayout

    // Remote Dictate
    private val dictateStatusLabel: TextView
    private val dictateActionBtn: TextView
    private val dictateLastText: TextView

    private var activeSegment: Int = 0
    private var parentActive: Boolean = false

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)

        segBar = RosieSegmentedBar(context, listOf("Agent", "Workflows", "Dictate")) { idx ->
            switchSegment(idx)
        }
        addView(segBar)

        val scroll = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            isFillViewport = true
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        val stack = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
        }

        // ==================== 1. AGENT PANE ====================
        agentPane = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 24f))
        }

        approvalBanner = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(context, 10f), g, RosieTokens.dp(context, 10f))
            visibility = GONE
        }
        approvalSummary = TextView(context).apply {
            textSize = 14f
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.AMBER)
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        approvalBanner.addView(approvalSummary)
        approvalBanner.addView(RosieComponents.textAction(context, "Review", RosieTokens.AMBER) {
            hub.pendingApproval?.let { openApprovalSheet(it) }
        })
        agentPane.addView(approvalBanner)

        // Live Wild-Rose desktop mirror in open obsidian space
        val hero = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(g, RosieTokens.dp(context, 12f), g, RosieTokens.dp(context, 14f))
        }
        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.28f
        }
        agentStateText = TextView(context).apply {
            text = "Idle"
            textSize = RosieTokens.Type.TITLE_SP
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_PRIMARY)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 2f))
        }
        agentGoalText = TextView(context).apply {
            text = "No active desktop task"
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_SECONDARY)
            gravity = Gravity.CENTER
        }
        agentMetaText = TextView(context).apply {
            text = ""
            textSize = RosieTokens.Type.CAPTION_SP
            typeface = RosieTokens.Type.MONO
            setTextColor(RosieTokens.INK_MUTED)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 4f), 0, 0)
            visibility = GONE
        }
        hero.addView(mascotView, LayoutParams(RosieTokens.dp(context, 84f), RosieTokens.dp(context, 84f)))
        hero.addView(agentStateText)
        hero.addView(agentGoalText)
        hero.addView(agentMetaText)
        agentPane.addView(hero)

        // Quiet inline transport actions
        val controlsRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 16f))
        }
        pauseBtn = RosieComponents.textAction(context, "Pause", RosieTokens.INK_SECONDARY) {
            hub.sendAgentCommand("pause")
        }
        resumeBtn = RosieComponents.textAction(context, "Resume", RosieTokens.SAGE) {
            hub.sendAgentCommand("resume")
        }
        stopBtn = RosieComponents.textAction(context, "Stop", RosieTokens.CORAL) {
            hub.sendAgentCommand("stop")
        }
        controlsRow.addView(pauseBtn)
        controlsRow.addView(resumeBtn)
        controlsRow.addView(stopBtn)
        agentPane.addView(controlsRow)
        agentPane.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        // Direct task / steer composer
        agentPane.addView(RosieComponents.sectionHeader(context, "Run or steer on desktop"))
        val inputArea = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, 0, g, RosieTokens.dp(context, 12f))
        }
        taskInputWrap = RosieComponents.underlineInput(
            context,
            hintText = "Describe a desktop goal or steering note",
            accentColor = RosiePalettes.accentColor(hub.cfg.palette),
            singleLine = false,
        )
        inputArea.addView(taskInputWrap)
        val submitRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.END
            setPadding(0, RosieTokens.dp(context, 12f), 0, 0)
        }
        runBtn = RosieComponents.accentButton(
            context,
            label = "Run on desktop",
            accentColor = RosiePalettes.accentColor(hub.cfg.palette),
            solid = true,
        ) {
            val edit = RosieComponents.extractInput(taskInputWrap)
            val txt = edit.text.toString().trim()
            if (txt.isEmpty()) return@accentButton
            val busy = hub.agentSnap.state == VwpProtocol.AGENT_RUNNING || hub.agentSnap.state == VwpProtocol.AGENT_PAUSED
            val cmd = if (busy) "steer" else "run"
            if (hub.sendAgentCommand(cmd, txt)) {
                edit.setText("")
                mascotView.jiggle(0.65)
                Toast.makeText(context, if (busy) "Steered desktop agent" else "Started on desktop", Toast.LENGTH_SHORT).show()
            }
        }
        submitRow.addView(runBtn)
        inputArea.addView(submitRow)
        agentPane.addView(inputArea)

        // ==================== 2. WORKFLOWS PANE ====================
        workflowsPane = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            visibility = GONE
            setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 24f))
        }
        workflowsPane.addView(
            RosieComponents.sectionHeader(
                context,
                title = "Saved workflows",
                actionLabel = "New",
                accentColor = RosiePalettes.accentColor(hub.cfg.palette),
                topPaddingDp = 14f,
            ) { openWorkflowEditor(null) },
        )
        workflowsList = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
        }
        workflowsPane.addView(workflowsList)

        // ==================== 3. EXPLICIT REMOTE DICTATE PANE ====================
        dictatePane = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            visibility = GONE
            setPadding(g, RosieTokens.dp(context, 26f), g, RosieTokens.dp(context, 24f))
        }
        dictateMascot = RosieMascotView(context).apply {
            radiusFraction = 0.38f
            haloAlpha = 0.34f
            onMascotTap = { toggleRemoteDictate() }
        }
        dictateStatusLabel = TextView(context).apply {
            text = "Dictate directly into your desktop cursor"
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_SECONDARY)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 10f), 0, RosieTokens.dp(context, 18f))
        }
        dictateActionBtn = RosieComponents.accentButton(
            context,
            label = "Start desktop dictation",
            accentColor = RosiePalettes.accentColor(hub.cfg.palette),
            solid = true,
        ) { toggleRemoteDictate() }
        dictatePane.addView(dictateMascot, LayoutParams(RosieTokens.dp(context, 124f), RosieTokens.dp(context, 124f)))
        dictatePane.addView(dictateStatusLabel)
        dictatePane.addView(dictateActionBtn)

        dictatePane.addView(View(context).apply {
            layoutParams = LayoutParams(1, RosieTokens.dp(context, 26f))
        })
        dictatePane.addView(RosieComponents.hairline(context))

        dictateLastText = TextView(context).apply {
            text = "Spoken text here types straight into your active desktop window without entering phone chat."
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_MUTED)
            gravity = Gravity.CENTER
            setLineSpacing(0f, 1.35f)
            setPadding(0, RosieTokens.dp(context, 16f), 0, 0)
        }
        dictatePane.addView(dictateLastText)

        stack.addView(agentPane)
        stack.addView(workflowsPane)
        stack.addView(dictatePane)
        scroll.addView(stack)
        addView(scroll)

        refreshTheme()
        renderAgentSnap(hub.agentSnap)
        renderWorkflows()
    }

    fun setSurfaceActive(active: Boolean) {
        parentActive = active
        syncMascotActivity()
    }

    private fun syncMascotActivity() {
        mascotView.setActive(parentActive && activeSegment == 0)
        dictateMascot.setActive(parentActive && activeSegment == 2)
    }

    private fun switchSegment(idx: Int) {
        activeSegment = idx
        agentPane.visibility = if (idx == 0) VISIBLE else GONE
        workflowsPane.visibility = if (idx == 1) VISIBLE else GONE
        dictatePane.visibility = if (idx == 2) VISIBLE else GONE
        syncMascotActivity()
    }

    fun feedAudio(frame: MascotAudioFrame) {
        if (activeSegment == 2) dictateMascot.feedAudio(frame)
    }

    fun onMascotUpdate(state: MascotState, whisper: String) {
        if (hub.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE || activeSegment == 2) {
            dictateMascot.setState(state)
            refreshDictateUi(whisper)
        }
    }

    fun onRemoteDictationResult(text: String) {
        dictateLastText.text = "Typed on desktop:\n\"$text\""
        dictateLastText.setTextColor(RosieTokens.INK_PRIMARY)
        refreshDictateUi("Typed on desktop")
    }

    private fun toggleRemoteDictate() {
        if (!hasMicPermission()) {
            requestMicPermission()
            return
        }
        if (hub.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE) {
            hub.stopMicCapture(cancel = false)
        } else {
            dictateMascot.triggerWake()
            hub.startRemoteDictate()
        }
        refreshDictateUi(null)
    }

    private fun refreshDictateUi(overrideHint: String?) {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val live = hub.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE
        dictateActionBtn.text = if (live) "Stop & type on desktop" else "Start desktop dictation"
        dictateActionBtn.background = android.graphics.drawable.GradientDrawable().apply {
            setColor(if (live) RosieTokens.CORAL else accent)
            cornerRadius = RosieTokens.dpf(context, 20f)
        }
        dictateStatusLabel.text = overrideHint ?: if (live) "Listening — typing to desktop" else "Dictate directly into your desktop cursor"
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        segBar.setAccentColor(accent)
        mascotView.setTheme(hub.cfg.palette)
        mascotView.setPersonalityName(hub.cfg.mascotPersonality)
        dictateMascot.setTheme(hub.cfg.palette)
        dictateMascot.setPersonalityName(hub.cfg.mascotPersonality)
        runBtn.background = android.graphics.drawable.GradientDrawable().apply {
            setColor(accent)
            cornerRadius = RosieTokens.dpf(context, 20f)
        }
        refreshDictateUi(null)
        renderWorkflows()
    }

    fun renderAgentSnap(snap: VwpProtocol.AgentSnapMsg) {
        val stateName = VwpProtocol.agentStateName(snap.state)
        agentStateText.text = stateName
        agentGoalText.text = snap.statusLine.ifBlank { "No active desktop task" }
        val meta = buildString {
            if (snap.step > 0) append("Step ${snap.step}/${snap.maxSteps.coerceAtLeast(snap.step)}")
            if (snap.channel.isNotBlank()) {
                if (isNotEmpty()) append(" · ")
                append(snap.channel)
            }
        }
        agentMetaText.text = meta
        agentMetaText.visibility = if (meta.isEmpty()) GONE else VISIBLE

        val busy = snap.state == VwpProtocol.AGENT_RUNNING || snap.state == VwpProtocol.AGENT_PAUSED
        runBtn.text = if (busy) "Steer agent" else "Run on desktop"
        pauseBtn.visibility = if (snap.state == VwpProtocol.AGENT_RUNNING) VISIBLE else GONE
        resumeBtn.visibility = if (snap.state == VwpProtocol.AGENT_PAUSED) VISIBLE else GONE
        stopBtn.visibility = if (busy || snap.state == VwpProtocol.AGENT_CONFIRMING) VISIBLE else GONE

        val mState = when (snap.state) {
            VwpProtocol.AGENT_RUNNING -> MascotState.POLISHING
            VwpProtocol.AGENT_PAUSED -> MascotState.PAUSED
            VwpProtocol.AGENT_CONFIRMING, VwpProtocol.AGENT_FAILED -> MascotState.ALERT
            VwpProtocol.AGENT_DONE -> MascotState.SENT
            else -> MascotState.IDLE
        }
        mascotView.setState(mState)
    }

    fun renderApproval(req: VwpProtocol.ApprovalReqMsg?) {
        if (req == null) {
            approvalBanner.visibility = GONE
            return
        }
        approvalSummary.text = "Approval needed · ${req.action}"
        approvalBanner.visibility = VISIBLE
    }

    private fun openApprovalSheet(req: VwpProtocol.ApprovalReqMsg) {
        RosieComponents.showBottomSheet(context, "Tier-2 approval", req.action) { body, dismiss ->
            if (req.target.isNotBlank() || req.detail.isNotBlank()) {
                body.addView(TextView(context).apply {
                    text = listOf(req.target, req.detail).filter { it.isNotBlank() }.joinToString("\n")
                    textSize = RosieTokens.Type.SUBTITLE_SP
                    setTextColor(RosieTokens.INK_SECONDARY)
                    setPadding(0, 0, 0, RosieTokens.dp(context, 12f))
                })
            }
            val codeWrap = RosieComponents.underlineInput(
                context,
                hintText = "Confirmation code",
                initial = req.tier2Code,
                accentColor = RosieTokens.AMBER,
            )
            body.addView(codeWrap)
            val row = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            row.addView(RosieComponents.textAction(context, "Deny", RosieTokens.CORAL) {
                hub.submitApproval(false, "")
                dismiss()
            })
            row.addView(RosieComponents.accentButton(context, "Approve", RosieTokens.SAGE, solid = true) {
                hub.submitApproval(true, RosieComponents.extractInput(codeWrap).text.toString())
                dismiss()
            })
            body.addView(row)
        }
    }

    fun renderWorkflows() {
        workflowsList.removeAllViews()
        val items = hub.workflowStore.list()
        if (items.isEmpty()) {
            workflowsList.addView(TextView(context).apply {
                val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
                setPadding(g, RosieTokens.dp(context, 24f), g, 0)
                text = "No workflows saved yet."
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
            })
            return
        }
        for ((i, wf) in items.withIndex()) {
            if (i > 0) workflowsList.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val r = RosieRow(
                context,
                title = wf.name,
                subtitle = wf.steps,
                trailingText = wf.schedule,
                showChevron = true,
            ).apply {
                setOnClickListener { openWorkflowActions(wf) }
            }
            workflowsList.addView(r)
        }
    }

    private fun openWorkflowActions(wf: WorkflowStore.WorkflowItem) {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, wf.name, wf.schedule) { body, dismiss ->
            body.addView(TextView(context).apply {
                text = wf.steps
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_SECONDARY)
                setLineSpacing(0f, 1.32f)
                setPadding(0, 0, 0, RosieTokens.dp(context, 14f))
            })
            body.addView(RosieComponents.hairline(context))
            body.addView(RosieRow(context, "Run on desktop", "Execute live via Rosie server").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                titleView.setTextColor(accent)
                setOnClickListener {
                    if (hub.sendAgentCommand("run", hub.workflowStore.buildGoal(wf, dryRun = false))) {
                        hub.workflowStore.markStatus(wf.id, "Running")
                        renderWorkflows()
                        Toast.makeText(context, "Started ${wf.name}", Toast.LENGTH_SHORT).show()
                    }
                    dismiss()
                }
            })
            body.addView(RosieComponents.hairline(context))
            body.addView(RosieRow(context, "Dry run", "Preview steps without clicking").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    if (hub.sendAgentCommand("run", hub.workflowStore.buildGoal(wf, dryRun = true))) {
                        hub.workflowStore.markStatus(wf.id, "Dry run")
                        renderWorkflows()
                    }
                    dismiss()
                }
            })
            body.addView(RosieComponents.hairline(context))
            body.addView(RosieRow(context, "Edit workflow").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                setOnClickListener {
                    dismiss()
                    openWorkflowEditor(wf)
                }
            })
            body.addView(RosieComponents.hairline(context))
            body.addView(RosieRow(context, "Delete").apply {
                setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                titleView.setTextColor(RosieTokens.CORAL)
                setOnClickListener {
                    hub.workflowStore.delete(wf.id)
                    renderWorkflows()
                    dismiss()
                }
            })
        }
    }

    private fun openWorkflowEditor(existing: WorkflowStore.WorkflowItem?) {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(
            context,
            title = if (existing == null) "New workflow" else "Edit workflow",
        ) { body, dismiss ->
            val nameWrap = RosieComponents.underlineInput(context, "Name", existing?.name ?: "", accent)
            val stepsWrap = RosieComponents.underlineInput(context, "Steps to run", existing?.steps ?: "", accent, singleLine = false)
            val schedWrap = RosieComponents.underlineInput(context, "Schedule (e.g. Manual or 08:00 Daily)", existing?.schedule ?: "Manual", accent)
            body.addView(nameWrap)
            body.addView(stepsWrap)
            body.addView(schedWrap)
            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Save", accent, solid = true) {
                val nm = RosieComponents.extractInput(nameWrap).text.toString().trim()
                val st = RosieComponents.extractInput(stepsWrap).text.toString().trim()
                val sc = RosieComponents.extractInput(schedWrap).text.toString().trim().ifEmpty { "Manual" }
                if (nm.isNotEmpty() && st.isNotEmpty()) {
                    hub.workflowStore.upsert(
                        WorkflowStore.WorkflowItem(
                            id = existing?.id ?: "",
                            name = nm,
                            trigger = existing?.trigger ?: nm,
                            steps = st,
                            schedule = sc,
                        ),
                    )
                    renderWorkflows()
                    dismiss()
                }
            })
            body.addView(btns)
        }
    }
}
