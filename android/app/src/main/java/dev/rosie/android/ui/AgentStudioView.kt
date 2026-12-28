package dev.rosie.android.ui

import android.content.Context
import android.graphics.drawable.GradientDrawable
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
 *  - `Agent`: real desktop agent mirror + Pause/Resume/Stop + inline run/steer (`@op:agent|...`)
 *  - `Workflows`: 100% real desktop workflows synced from `@sync:all` with inline expandable
 *    actions (`Run` · `Dry run` · `Delete` — zero bottom-sheet spam!)
 *  - `Dictate`: explicit opt-in Remote Dictate to Desktop (`desktopMic = true`) with live
 *    voice preview and hands-free auto-stop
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

    // Workflows (inline expandable — zero bottom-sheet spam)
    private val workflowsList: LinearLayout
    private var expandedWorkflowId: String? = null

    // Remote Dictate
    private val dictateStatusLabel: TextView
    private val dictatePreviewLabel: TextView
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
            setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 28f))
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

        val hero = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(g, RosieTokens.dp(context, 10f), g, RosieTokens.dp(context, 14f))
        }
        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.30f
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
        hero.addView(mascotView, LayoutParams(RosieTokens.dp(context, 88f), RosieTokens.dp(context, 88f)))
        hero.addView(agentStateText)
        hero.addView(agentGoalText)
        hero.addView(agentMetaText)
        agentPane.addView(hero)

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
            setPadding(0, RosieTokens.dp(context, 6f), 0, RosieTokens.dp(context, 28f))
        }
        workflowsPane.addView(
            RosieComponents.sectionHeader(
                context,
                title = "Desktop workflows",
                actionLabel = "+ New",
                accentColor = RosiePalettes.accentColor(hub.cfg.palette),
                topPaddingDp = 14f,
            ) { openNewWorkflowSheet() },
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
            setPadding(g, RosieTokens.dp(context, 22f), g, RosieTokens.dp(context, 28f))
        }
        dictateMascot = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.34f
            onMascotTap = { toggleRemoteDictate() }
        }
        dictateStatusLabel = TextView(context).apply {
            text = "Dictate directly into your desktop cursor"
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_SECONDARY)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 10f), 0, RosieTokens.dp(context, 8f))
        }
        dictatePreviewLabel = TextView(context).apply {
            textSize = 15f
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            gravity = Gravity.CENTER
            setLineSpacing(0f, 1.32f)
            setPadding(0, RosieTokens.dp(context, 4f), 0, RosieTokens.dp(context, 14f))
            visibility = GONE
        }
        dictateActionBtn = RosieComponents.accentButton(
            context,
            label = "Start desktop dictation",
            accentColor = RosiePalettes.accentColor(hub.cfg.palette),
            solid = true,
        ) { toggleRemoteDictate() }
        dictatePane.addView(dictateMascot, LayoutParams(RosieTokens.dp(context, 128f), RosieTokens.dp(context, 128f)))
        dictatePane.addView(dictateStatusLabel)
        dictatePane.addView(dictatePreviewLabel)
        dictatePane.addView(dictateActionBtn)

        dictatePane.addView(View(context).apply {
            layoutParams = LayoutParams(1, RosieTokens.dp(context, 24f))
        })
        dictatePane.addView(RosieComponents.hairline(context))

        dictateLastText = TextView(context).apply {
            text = "Spoken text here types directly into your active desktop window without entering phone chat."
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
        if (idx == 1 && hub.connected) hub.syncFromServer()
    }

    fun feedAudio(frame: MascotAudioFrame) {
        if (activeSegment == 2) dictateMascot.feedAudio(frame)
    }

    fun renderLivePreview(msg: VwpProtocol.PreviewMsg?) {
        if (msg == null || msg.words.isEmpty() || hub.micTarget != RosieSessionHub.MicTarget.REMOTE_DICTATE) {
            dictatePreviewLabel.visibility = GONE
            dictatePreviewLabel.text = ""
            return
        }
        dictatePreviewLabel.text = msg.words.joinToString(" ") { it.text }
        dictatePreviewLabel.visibility = VISIBLE
    }

    fun onMascotUpdate(state: MascotState, whisper: String) {
        if (hub.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE || activeSegment == 2) {
            dictateMascot.setState(state)
            refreshDictateUi(whisper)
        }
    }

    fun onRemoteDictationResult(text: String) {
        dictatePreviewLabel.visibility = GONE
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
        dictateActionBtn.background = GradientDrawable().apply {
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
        runBtn.background = GradientDrawable().apply {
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
            val codeWrap = RosieComponents.underlineInput(context, "Confirmation code", req.tier2Code, RosieTokens.AMBER)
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
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        val items = hub.workflowStore.list()
        if (items.isEmpty()) {
            workflowsList.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 22f), g, 0)
                text = if (!hub.connected) {
                    "Connect to your desktop server to load saved workflows."
                } else {
                    "No desktop workflows saved yet. Tap + New to create one."
                }
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
                setLineSpacing(0f, 1.35f)
            })
            return
        }
        for ((i, wf) in items.withIndex()) {
            if (i > 0) workflowsList.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val expanded = expandedWorkflowId == wf.id
            val sub = buildString {
                if (wf.description.isNotBlank()) append(wf.description)
                else append("${wf.stepsCount} step${if (wf.stepsCount == 1) "" else "s"}")
                if (wf.lastStatus.isNotBlank()) append(" · ${wf.lastStatus}")
            }
            val r = RosieRow(
                context,
                title = wf.name,
                subtitle = sub,
                trailingText = wf.schedule.ifBlank { "Manual" },
            ).apply {
                setOnClickListener {
                    expandedWorkflowId = if (expanded) null else wf.id
                    renderWorkflows()
                }
            }
            workflowsList.addView(r)

            // Smooth inline expandable action bar (ZERO bottom-sheet popup per row!)
            if (expanded) {
                val actions = LinearLayout(context).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.START
                    setPadding(g, 0, g, RosieTokens.dp(context, 12f))
                }
                actions.addView(RosieComponents.textAction(context, "Run", accent) {
                    if (hub.runWorkflow(wf.id, dryRun = false)) {
                        Toast.makeText(context, "Running ${wf.name}", Toast.LENGTH_SHORT).show()
                    }
                })
                actions.addView(RosieComponents.textAction(context, "Dry run", RosieTokens.INK_SECONDARY) {
                    if (hub.runWorkflow(wf.id, dryRun = true)) {
                        Toast.makeText(context, "Dry run started", Toast.LENGTH_SHORT).show()
                    }
                })
                actions.addView(RosieComponents.textAction(context, "Stop", RosieTokens.AMBER) {
                    hub.stopWorkflow(wf.id)
                })
                actions.addView(RosieComponents.textAction(context, "Delete", RosieTokens.CORAL) {
                    expandedWorkflowId = null
                    hub.deleteWorkflow(wf.id)
                })
                workflowsList.addView(actions)
            }
        }
    }

    private fun openNewWorkflowSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        RosieComponents.showBottomSheet(context, "New desktop workflow", "Saved directly to desktop Rosie") { body, dismiss ->
            val nameWrap = RosieComponents.underlineInput(context, "Workflow name", "", accent)
            val descWrap = RosieComponents.underlineInput(context, "Description or goal", "", accent, singleLine = false)
            val schedWrap = RosieComponents.underlineInput(context, "Schedule (optional, e.g. daily 09:00)", "", accent)
            body.addView(nameWrap)
            body.addView(descWrap)
            body.addView(schedWrap)

            val btns = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 18f), 0, 0)
            }
            btns.addView(RosieComponents.textAction(context, "Cancel", RosieTokens.INK_SECONDARY) { dismiss() })
            btns.addView(RosieComponents.accentButton(context, "Save", accent, solid = true) {
                val nm = RosieComponents.extractInput(nameWrap).text.toString().trim()
                val desc = RosieComponents.extractInput(descWrap).text.toString().trim()
                val sched = RosieComponents.extractInput(schedWrap).text.toString().trim()
                if (nm.isNotEmpty()) {
                    hub.saveWorkflow(nm, desc, sched)
                    dismiss()
                }
            })
            body.addView(btns)
        }
    }
}
