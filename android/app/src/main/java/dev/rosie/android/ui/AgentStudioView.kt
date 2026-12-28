package dev.rosie.android.ui

import android.app.AlertDialog
import android.content.Context
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import dev.rosie.android.data.WorkflowStore
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Agent & Workflows Studio:
 *  - Live desktop agent monitor (Wild-Rose state orb, calm status summary, Pause/Resume/Steer/Stop)
 *  - Interactive Tier-2 Security Approval banner (`VWP_MSG_APPROVAL_REQ` / `RESP`)
 *  - Workflow Manager (create, edit, run, dry-run, stop, delete)
 */
class AgentStudioView(
    context: Context,
    private val hub: RosieSessionHub,
) : ScrollView(context) {

    val mascotView: RosieMascotView
    private val agentStateText: TextView
    private val agentStatusText: TextView
    private val agentStepText: TextView
    private val pauseResumeBtn: TextView
    private val steerBtn: TextView
    private val stopBtn: TextView
    private val goalInput: EditText
    private val runGoalBtn: TextView

    private val approvalCard: LinearLayout
    private val approvalTitle: TextView
    private val approvalDetail: TextView
    private val approvalCodeInput: EditText
    private val workflowsList: LinearLayout

    init {
        isFillViewport = true
        isVerticalScrollBarEnabled = false
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 8f),
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 24f),
            )
        }

        // 1. Interactive Tier-2 Approval Card (shown whenever server requests approval)
        approvalCard = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            visibility = View.GONE
            setPadding(RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 14f))
            background = RosieUiKit.glassBg(
                context,
                fillColor = RosieUiKit.tintedFill(RosieUiKit.COLOR_AMBER, 32),
                radiusDp = 20f,
                strokeColor = RosieUiKit.tintedFill(RosieUiKit.COLOR_AMBER, 130),
            )
            layoutParams = LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                ViewGroup.LayoutParams.WRAP_CONTENT,
            ).apply { bottomMargin = RosieUiKit.dp(context, 14f) }
        }
        approvalTitle = TextView(context).apply {
            textSize = 14.5f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.COLOR_AMBER)
        }
        approvalDetail = TextView(context).apply {
            textSize = 13f
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            setPadding(0, RosieUiKit.dp(context, 4f), 0, RosieUiKit.dp(context, 10f))
        }
        approvalCodeInput = EditText(context).apply {
            hint = "Confirmation code"
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            typeface = RosieUiKit.FONT_MONO
            textSize = 14f
            isSingleLine = true
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 12f)
        }
        val approvalBtns = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, RosieUiKit.dp(context, 10f), 0, 0)
        }
        approvalBtns.addView(RosieUiKit.actionPill(context, "Approve", RosieUiKit.COLOR_SAGE, filled = true) {
            hub.submitApproval(true, approvalCodeInput.text.toString())
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        })
        approvalBtns.addView(RosieUiKit.actionPill(context, "Deny", RosieUiKit.COLOR_CORAL) {
            hub.submitApproval(false, "")
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        approvalCard.addView(approvalTitle)
        approvalCard.addView(approvalDetail)
        approvalCard.addView(approvalCodeInput)
        approvalCard.addView(approvalBtns)
        root.addView(approvalCard)

        // 2. Live Desktop Agent Monitor Card
        val monitorCard = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 16f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 22f)
        }

        val headerRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.38f
            haloAlpha = 0.28f
            layoutParams = LinearLayout.LayoutParams(RosieUiKit.dp(context, 52f), RosieUiKit.dp(context, 52f)).apply {
                marginEnd = RosieUiKit.dp(context, 12f)
            }
        }
        val titleCol = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        agentStateText = TextView(context).apply {
            text = "Idle"
            textSize = 16f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_PRIMARY)
        }
        agentStatusText = TextView(context).apply {
            text = "Ready for desktop goals"
            textSize = 13f
            setTextColor(RosieUiKit.TEXT_SECONDARY)
            setPadding(0, RosieUiKit.dp(context, 2f), 0, 0)
        }
        titleCol.addView(agentStateText)
        titleCol.addView(agentStatusText)

        agentStepText = TextView(context).apply {
            text = ""
            textSize = 12f
            typeface = RosieUiKit.FONT_MONO
            setTextColor(RosieUiKit.TEXT_MUTED)
        }
        headerRow.addView(mascotView)
        headerRow.addView(titleCol)
        headerRow.addView(agentStepText)
        monitorCard.addView(headerRow)

        // Agent controls: Pause/Resume, Steer, Stop
        val controlsRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(0, RosieUiKit.dp(context, 14f), 0, RosieUiKit.dp(context, 12f))
        }
        pauseResumeBtn = RosieUiKit.actionPill(context, "Pause") {
            val isPaused = hub.agentSnap.state == VwpProtocol.AGENT_PAUSED
            hub.sendAgentCommand(if (isPaused) "resume" else "pause")
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        }
        steerBtn = RosieUiKit.actionPill(context, "Steer") { showSteerDialog() }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginEnd = RosieUiKit.dp(context, 8f)
            }
        }
        stopBtn = RosieUiKit.actionPill(context, "Stop", RosieUiKit.COLOR_CORAL) {
            hub.sendAgentCommand("stop")
        }.apply {
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        controlsRow.addView(pauseResumeBtn)
        controlsRow.addView(steerBtn)
        controlsRow.addView(stopBtn)
        monitorCard.addView(controlsRow)

        // Quick Mission Launcher
        val launchRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 10f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 18f)
        }
        goalInput = EditText(context).apply {
            hint = "Run desktop goal"
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            textSize = 14f
            isSingleLine = true
            background = null
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        }
        runGoalBtn = RosieUiKit.actionPill(context, "Run", RosiePalettes.accentColor(hub.cfg.palette), filled = true) {
            val g = goalInput.text.toString().trim()
            if (g.isNotEmpty()) {
                goalInput.setText("")
                hub.sendAgentCommand("run", g)
            }
        }
        launchRow.addView(goalInput)
        launchRow.addView(runGoalBtn)
        monitorCard.addView(launchRow)
        root.addView(monitorCard)

        // 3. Workflows Section Header + New Button
        val wfHeader = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, RosieUiKit.dp(context, 14f), 0, RosieUiKit.dp(context, 6f))
        }
        wfHeader.addView(TextView(context).apply {
            text = "WORKFLOWS"
            textSize = 11f
            letterSpacing = 0.12f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_MUTED)
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        })
        wfHeader.addView(RosieUiKit.actionPill(context, "+ New") { showWorkflowEditor(null) })
        root.addView(wfHeader)

        workflowsList = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
        }
        root.addView(workflowsList)

        addView(root)
        refreshTheme()
        renderAgentSnap(hub.agentSnap)
        renderApproval(hub.pendingApproval)
        renderWorkflows()
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        mascotView.setTheme(hub.cfg.palette)
        mascotView.setPersonalityName(hub.cfg.mascotPersonality)
        runGoalBtn.background = RosieUiKit.pillBg(context, accent, 18f)
        renderWorkflows()
    }

    fun renderAgentSnap(snap: VwpProtocol.AgentSnapMsg) {
        agentStateText.text = VwpProtocol.agentStateName(snap.state)
        agentStatusText.text = snap.statusLine.ifBlank {
            snap.promptText.ifBlank { snap.lastNotice.ifBlank { "Ready for desktop goals" } }
        }
        agentStepText.text = if (snap.maxSteps > 0 && snap.step > 0) "${snap.step}/${snap.maxSteps}" else ""
        pauseResumeBtn.text = if (snap.state == VwpProtocol.AGENT_PAUSED) "Resume" else "Pause"

        val mState = when (snap.state) {
            VwpProtocol.AGENT_RUNNING, VwpProtocol.AGENT_WATCHING -> MascotState.POLISHING
            VwpProtocol.AGENT_PAUSED -> MascotState.PAUSED
            VwpProtocol.AGENT_CONFIRMING, VwpProtocol.AGENT_FAILED -> MascotState.ALERT
            VwpProtocol.AGENT_ASKING -> MascotState.LISTENING
            VwpProtocol.AGENT_DONE -> MascotState.SENT
            VwpProtocol.AGENT_STOPPED -> MascotState.CANCELLED
            else -> MascotState.IDLE
        }
        mascotView.setState(mState)
    }

    fun renderApproval(req: VwpProtocol.ApprovalReqMsg?) {
        if (req == null) {
            approvalCard.visibility = View.GONE
            return
        }
        approvalCard.visibility = View.VISIBLE
        approvalTitle.text = "Tier-2 Approval · ${req.action}"
        approvalDetail.text = buildString {
            if (req.target.isNotBlank()) append(req.target)
            if (req.detail.isNotBlank()) {
                if (isNotEmpty()) append("\n")
                append(req.detail)
            }
            if (req.tier2Code.isNotBlank()) {
                append("\nCode: ${req.tier2Code}")
            }
        }
        approvalCodeInput.setText(req.tier2Code)
    }

    fun renderWorkflows() {
        workflowsList.removeAllViews()
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        for (wf in hub.workflowStore.list()) {
            val card = LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f))
                background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
                layoutParams = LinearLayout.LayoutParams(
                    ViewGroup.LayoutParams.MATCH_PARENT,
                    ViewGroup.LayoutParams.WRAP_CONTENT,
                ).apply { bottomMargin = RosieUiKit.dp(context, 10f) }
            }

            val top = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            top.addView(TextView(context).apply {
                text = wf.name
                textSize = 15f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(RosieUiKit.TEXT_PRIMARY)
                layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            })
            top.addView(TextView(context).apply {
                text = wf.schedule
                textSize = 12f
                setTextColor(RosieUiKit.TEXT_MUTED)
            })
            card.addView(top)

            card.addView(TextView(context).apply {
                text = wf.steps
                textSize = 13f
                setTextColor(RosieUiKit.TEXT_SECONDARY)
                setPadding(0, RosieUiKit.dp(context, 4f), 0, RosieUiKit.dp(context, 10f))
            })

            val actions = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            actions.addView(RosieUiKit.actionPill(context, "Run", accent) {
                val goal = hub.workflowStore.buildGoal(wf, dryRun = false)
                hub.workflowStore.markStatus(wf.id, "Running")
                hub.sendAgentCommand("run", goal)
                renderWorkflows()
            }.apply {
                layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    marginEnd = RosieUiKit.dp(context, 8f)
                }
            })
            actions.addView(RosieUiKit.actionPill(context, "Dry Run") {
                val goal = hub.workflowStore.buildGoal(wf, dryRun = true)
                hub.workflowStore.markStatus(wf.id, "Dry Run")
                hub.sendAgentCommand("run", goal)
                renderWorkflows()
            }.apply {
                layoutParams = LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    marginEnd = RosieUiKit.dp(context, 8f)
                }
            })
            actions.addView(RosieUiKit.actionPill(context, "Edit") {
                showWorkflowEditor(wf)
            })
            val sp = View(context).apply { layoutParams = LinearLayout.LayoutParams(0, 1, 1f) }
            actions.addView(sp)
            actions.addView(TextView(context).apply {
                text = wf.lastStatus
                textSize = 11.5f
                setTextColor(RosieUiKit.TEXT_MUTED)
            })
            card.addView(actions)
            workflowsList.addView(card)
        }
    }

    private fun showSteerDialog() {
        val edit = EditText(context).apply { hint = "Steering instruction" }
        AlertDialog.Builder(context)
            .setTitle("Steer Agent")
            .setView(edit)
            .setPositiveButton("Send") { _, _ ->
                val s = edit.text.toString().trim()
                if (s.isNotEmpty()) hub.sendAgentCommand("steer", s)
            }
            .setNegativeButton("Cancel", null)
            .show()
    }

    private fun showWorkflowEditor(existing: WorkflowStore.WorkflowItem?) {
        val wrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(RosieUiKit.dp(context, 18f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 18f), 0)
        }
        val nameIn = EditText(context).apply {
            hint = "Name"
            setText(existing?.name ?: "")
        }
        val trigIn = EditText(context).apply {
            hint = "Voice trigger"
            setText(existing?.trigger ?: "")
        }
        val schedIn = EditText(context).apply {
            hint = "Schedule (e.g. Manual, 08:00 Daily)"
            setText(existing?.schedule ?: "Manual")
        }
        val stepsIn = EditText(context).apply {
            hint = "Steps"
            minLines = 2
            setText(existing?.steps ?: "")
        }
        wrap.addView(nameIn)
        wrap.addView(trigIn)
        wrap.addView(schedIn)
        wrap.addView(stepsIn)

        val dlg = AlertDialog.Builder(context)
            .setTitle(if (existing == null) "New Workflow" else "Edit Workflow")
            .setView(wrap)
            .setPositiveButton("Save") { _, _ ->
                val name = nameIn.text.toString().trim()
                val steps = stepsIn.text.toString().trim()
                if (name.isNotEmpty() && steps.isNotEmpty()) {
                    hub.workflowStore.upsert(
                        WorkflowStore.WorkflowItem(
                            id = existing?.id ?: "",
                            name = name,
                            trigger = trigIn.text.toString().trim(),
                            steps = steps,
                            schedule = schedIn.text.toString().trim().ifEmpty { "Manual" },
                        )
                    )
                    renderWorkflows()
                }
            }
            .setNegativeButton("Cancel", null)
        if (existing != null) {
            dlg.setNeutralButton("Delete") { _, _ ->
                hub.workflowStore.delete(existing.id)
                renderWorkflows()
            }
        }
        dlg.show()
    }
}
