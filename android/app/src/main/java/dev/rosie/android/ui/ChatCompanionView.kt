package dev.rosie.android.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieRow
import dev.rosie.android.design.RosieStatusDot
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.design.RosieToggle
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView

/**
 * Borderless, cardless, mascot-first Chat surface.
 *
 *  - Living Wild-Rose mascot breathing directly on obsidian canvas (expands in empty state,
 *    gracefully compacts to a quiet live header presence once conversation begins)
 *  - Zero bubbles-in-cards or nested gray containers: user messages float cleanly right-aligned,
 *    Rosie replies render as calm editorial prose directly on obsidian with 1-tap TTS replay
 *  - Incremental DOM diffing (only appends newly arrived messages unless thread switches/clears)
 *  - Voice-to-chat strictly phone-local (`desktopMic = false`) — desktop NEVER wakes or repeats!
 */
class ChatCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val requestMicPermission: () -> Unit,
    private val hasMicPermission: () -> Boolean,
) : LinearLayout(context) {

    val mascotView: RosieMascotView

    private val threadTitleBtn: TextView
    private val incognitoDot: RosieStatusDot
    private val heroWrap: LinearLayout
    private val whisperLabel: TextView
    private val scrollView: ScrollView
    private val messageList: LinearLayout
    private val composerInput: EditText
    private val micBtn: TextView
    private val sendBtn: TextView

    private var renderedWindowId: String = ""
    private var renderedMessageCount: Int = -1
    private var lastCompactMode: Boolean? = null

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)

        // Quiet borderless thread selector bar
        val topStrip = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 6f))
        }
        incognitoDot = RosieStatusDot(context).apply {
            setColor(RosieTokens.INCOGNITO)
            visibility = GONE
            (layoutParams as LayoutParams).rightMargin = RosieTokens.dp(context, 6f)
        }
        threadTitleBtn = TextView(context).apply {
            text = "Rosie  ▾"
            textSize = 14f
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.INK_SECONDARY)
            setPadding(0, RosieTokens.dp(context, 6f), RosieTokens.dp(context, 10f), RosieTokens.dp(context, 6f))
            background = RosieComponents.borderlessRipple(context)
            setOnClickListener { openThreadsSheet() }
        }
        topStrip.addView(incognitoDot)
        topStrip.addView(threadTitleBtn)
        topStrip.addView(View(context).apply {
            layoutParams = LayoutParams(0, 1, 1f)
        })
        topStrip.addView(RosieComponents.textAction(context, "New", RosieTokens.INK_SECONDARY) {
            hub.chatStore.createWindow(incognito = hub.cfg.incognito)
            renderMessages(forceRebuild = true)
        })
        addView(topStrip)

        // Adaptive Wild-Rose living centerpiece (free in negative space — ZERO card backdrop!)
        heroWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 8f))
        }
        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.38f
            haloAlpha = 0.32f
            onMascotTap = { toggleVoiceCapture() }
        }
        whisperLabel = TextView(context).apply {
            text = hub.defaultIdleWhisper()
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_MUTED)
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 2f), 0, RosieTokens.dp(context, 2f))
        }
        heroWrap.addView(mascotView, LayoutParams(RosieTokens.dp(context, 116f), RosieTokens.dp(context, 116f)))
        heroWrap.addView(whisperLabel)
        addView(heroWrap)

        // Borderless conversation stream directly on obsidian canvas
        scrollView = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            isFillViewport = true
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        messageList = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, RosieTokens.dp(context, 8f), g, RosieTokens.dp(context, 18f))
        }
        scrollView.addView(messageList)
        addView(scrollView)

        // Single hairline separating stream from composer
        addView(RosieComponents.hairline(context))

        // Edge-to-edge borderless bottom composer (zero box-in-box!)
        val composer = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(context, 8f), RosieTokens.dp(context, 14f), RosieTokens.dp(context, 10f))
        }
        composerInput = EditText(context).apply {
            hint = "Message Rosie"
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            setHintTextColor(RosieTokens.INK_MUTED)
            background = null
            maxLines = 4
            imeOptions = EditorInfo.IME_ACTION_SEND
            setPadding(0, RosieTokens.dp(context, 8f), RosieTokens.dp(context, 10f), RosieTokens.dp(context, 8f))
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEND) {
                    submitText()
                    true
                } else false
            }
        }
        micBtn = TextView(context).apply {
            text = "Voice"
            textSize = 13.5f
            typeface = RosieTokens.Type.MEDIUM
            gravity = Gravity.CENTER
            setPadding(RosieTokens.dp(context, 12f), RosieTokens.dp(context, 9f), RosieTokens.dp(context, 12f), RosieTokens.dp(context, 9f))
            background = RosieComponents.borderlessRipple(context)
            setOnClickListener { toggleVoiceCapture() }
        }
        sendBtn = TextView(context).apply {
            text = "↑"
            textSize = 18f
            typeface = RosieTokens.Type.MEDIUM
            gravity = Gravity.CENTER
            val sz = RosieTokens.dp(context, 38f)
            layoutParams = LayoutParams(sz, sz).apply {
                leftMargin = RosieTokens.dp(context, 6f)
            }
            RosieComponents.attachPressScale(this)
            setOnClickListener { submitText() }
        }
        composer.addView(composerInput)
        composer.addView(micBtn)
        composer.addView(sendBtn)
        addView(composer)

        refreshTheme()
        renderMessages(forceRebuild = true)
    }

    fun toggleVoiceCapture() {
        if (!hasMicPermission()) {
            requestMicPermission()
            return
        }
        if (hub.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT) {
            hub.stopMicCapture(cancel = false)
        } else {
            mascotView.triggerWake()
            hub.startVoiceChatCapture()
        }
        refreshMicControl()
    }

    fun feedAudio(frame: MascotAudioFrame) {
        mascotView.feedAudio(frame)
    }

    fun updateMascot(state: MascotState, whisper: String) {
        mascotView.setState(state)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        whisperLabel.text = whisper
        refreshMicControl()
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        mascotView.setTheme(hub.cfg.palette)
        mascotView.setPersonalityName(hub.cfg.mascotPersonality)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        sendBtn.setTextColor(RosieTokens.INK_ON_ACCENT)
        sendBtn.background = GradientDrawable().apply {
            setColor(accent)
            shape = GradientDrawable.OVAL
        }
        refreshMicControl()
        renderMessages(forceRebuild = true)
    }

    private fun refreshMicControl() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val listening = hub.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT
        micBtn.text = if (listening) "Send" else "Voice"
        micBtn.setTextColor(if (listening) accent else RosieTokens.INK_SECONDARY)
    }

    private fun submitText() {
        val txt = composerInput.text.toString().trim()
        if (txt.isEmpty()) return
        composerInput.setText("")
        mascotView.jiggle(0.55)
        hub.sendChatMessage(txt)
    }

    fun renderMessages(forceRebuild: Boolean = false) {
        val active = hub.chatStore.activeWindow()
        val incog = active.incognito || hub.cfg.incognito
        threadTitleBtn.text = "${active.title}  ▾"
        incognitoDot.visibility = if (incog) VISIBLE else GONE
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())

        val compact = active.messages.isNotEmpty()
        if (lastCompactMode != compact) {
            lastCompactMode = compact
            val sz = RosieTokens.dp(context, if (compact) 54f else 120f)
            mascotView.layoutParams = LayoutParams(sz, sz)
            val topPad = RosieTokens.dp(context, if (compact) 2f else 22f)
            val botPad = RosieTokens.dp(context, if (compact) 6f else 12f)
            heroWrap.setPadding(
                RosieTokens.dp(context, RosieTokens.Space.GUTTER),
                topPad,
                RosieTokens.dp(context, RosieTokens.Space.GUTTER),
                botPad,
            )
            mascotView.requestLayout()
        }

        val canAppendOnly = !forceRebuild &&
            renderedWindowId == active.id &&
            renderedMessageCount > 0 &&
            active.messages.size >= renderedMessageCount

        if (canAppendOnly) {
            for (i in renderedMessageCount until active.messages.size) {
                messageList.addView(buildMessageRow(active.messages[i], i > 0))
            }
            renderedMessageCount = active.messages.size
            scrollView.post { scrollView.fullScroll(FOCUS_DOWN) }
            return
        }

        renderedWindowId = active.id
        renderedMessageCount = active.messages.size
        messageList.removeAllViews()

        if (active.messages.isEmpty()) {
            messageList.addView(buildEmptySuggestions())
            return
        }

        for ((idx, msg) in active.messages.withIndex()) {
            messageList.addView(buildMessageRow(msg, idx > 0))
        }
        scrollView.post { scrollView.fullScroll(FOCUS_DOWN) }
    }

    private fun buildEmptySuggestions(): View {
        val box = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, RosieTokens.dp(context, 18f), 0, RosieTokens.dp(context, 8f))
        }
        val prompts = listOf(
            "What's in my notes about today's plan?",
            "Check my system health and memory",
            "Summarize my recent voice dictations",
        )
        for ((i, prompt) in prompts.withIndex()) {
            if (i > 0) box.addView(RosieComponents.hairline(context))
            box.addView(TextView(context).apply {
                text = prompt
                textSize = 14.5f
                typeface = RosieTokens.Type.REGULAR
                setTextColor(RosieTokens.INK_SECONDARY)
                setPadding(0, RosieTokens.dp(context, 14f), 0, RosieTokens.dp(context, 14f))
                background = RosieComponents.borderlessRipple(context)
                setOnClickListener { hub.sendChatMessage(prompt) }
            })
        }
        return box
    }

    private fun buildMessageRow(msg: ChatSessionStore.Message, showTopSpace: Boolean): View {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val isUser = msg.role == ChatSessionStore.Role.USER

        val row = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            val top = RosieTokens.dp(context, if (showTopSpace) 18f else 6f)
            setPadding(
                if (isUser) RosieTokens.dp(context, 44f) else 0,
                top,
                if (isUser) 0 else RosieTokens.dp(context, 10f),
                RosieTokens.dp(context, 4f),
            )
        }

        if (isUser) {
            row.addView(TextView(context).apply {
                text = msg.text
                textSize = RosieTokens.Type.PROSE_SP
                typeface = RosieTokens.Type.REGULAR
                setTextColor(RosieTokens.INK_SECONDARY)
                setLineSpacing(0f, 1.32f)
                gravity = Gravity.END
                layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT)
                setOnLongClickListener {
                    copyText(msg.text)
                    true
                }
            })
        } else {
            val header = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(0, 0, 0, RosieTokens.dp(context, 4f))
            }
            header.addView(TextView(context).apply {
                text = "Rosie"
                textSize = RosieTokens.Type.CAPTION_SP
                typeface = RosieTokens.Type.MEDIUM
                setTextColor(accent)
                layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            })
            header.addView(TextView(context).apply {
                text = "Listen"
                textSize = RosieTokens.Type.CAPTION_SP
                typeface = RosieTokens.Type.MEDIUM
                setTextColor(RosieTokens.INK_MUTED)
                setPadding(RosieTokens.dp(context, 8f), RosieTokens.dp(context, 2f), 0, RosieTokens.dp(context, 2f))
                background = RosieComponents.borderlessRipple(context)
                setOnClickListener { hub.replayReply(msg.text) }
            })
            row.addView(header)

            row.addView(TextView(context).apply {
                text = msg.text
                textSize = RosieTokens.Type.PROSE_SP
                typeface = RosieTokens.Type.REGULAR
                setTextColor(RosieTokens.INK_PRIMARY)
                setLineSpacing(0f, 1.38f)
                setTextIsSelectable(true)
                setOnLongClickListener {
                    copyText(msg.text)
                    true
                }
            })

            if (msg.taskTag.isNotBlank()) {
                row.addView(TextView(context).apply {
                    text = "→ ${msg.taskTag}"
                    textSize = RosieTokens.Type.SUBTITLE_SP
                    typeface = RosieTokens.Type.MEDIUM
                    setTextColor(RosieTokens.SAGE)
                    setPadding(0, RosieTokens.dp(context, 6f), 0, 0)
                })
            }
        }
        return row
    }

    private fun copyText(text: String) {
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager ?: return
        cm.setPrimaryClip(ClipData.newPlainText("Rosie", text))
        Toast.makeText(context, "Copied", Toast.LENGTH_SHORT).show()
    }

    private fun openThreadsSheet() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val active = hub.chatStore.activeWindow()
        RosieComponents.showBottomSheet(context, "Conversations", "Switch, create, or manage threads") { body, dismiss ->
            // Incognito toggle for active window
            val incogToggle = RosieToggle(context).apply {
                setAccentColor(RosieTokens.INCOGNITO)
                setChecked(active.incognito)
                onCheckedChanged = { checked ->
                    hub.chatStore.setWindowIncognito(active.id, checked)
                    renderMessages(forceRebuild = true)
                }
            }
            val incogRow = RosieRow(context, "Incognito thread", "Keep this conversation off disk").apply {
                setPadding(0, RosieTokens.dp(context, 10f), 0, RosieTokens.dp(context, 10f))
                setAccessory(incogToggle)
            }
            body.addView(incogRow)
            body.addView(RosieComponents.hairline(context))

            val windows = hub.chatStore.listWindows()
            for (win in windows) {
                val selected = win.id == active.id
                val sub = buildString {
                    append("${win.messages.size} message${if (win.messages.size == 1) "" else "s"}")
                    if (win.incognito) append(" · Incognito")
                }
                val r = RosieRow(
                    context,
                    title = win.title,
                    subtitle = sub,
                    trailingText = if (selected) "Active" else null,
                ).apply {
                    setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 12f))
                    if (selected) setTrailing("Active", accent)
                    setOnClickListener {
                        hub.chatStore.selectWindow(win.id)
                        renderMessages(forceRebuild = true)
                        dismiss()
                    }
                }
                body.addView(r)
                body.addView(RosieComponents.hairline(context))
            }

            // Bottom inline actions
            val actions = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.END
                setPadding(0, RosieTokens.dp(context, 14f), 0, 0)
            }
            if (active.messages.isNotEmpty()) {
                actions.addView(RosieComponents.textAction(context, "Clear", RosieTokens.INK_SECONDARY) {
                    hub.chatStore.clearWindow(active.id)
                    renderMessages(forceRebuild = true)
                    dismiss()
                })
            }
            if (windows.size > 1) {
                actions.addView(RosieComponents.textAction(context, "Delete", RosieTokens.CORAL) {
                    hub.chatStore.deleteWindow(active.id)
                    renderMessages(forceRebuild = true)
                    dismiss()
                })
            }
            actions.addView(RosieComponents.textAction(context, "New incognito", RosieTokens.INCOGNITO) {
                hub.chatStore.createWindow(incognito = true)
                renderMessages(forceRebuild = true)
                dismiss()
            })
            actions.addView(RosieComponents.textAction(context, "New chat", accent) {
                hub.chatStore.createWindow(incognito = false)
                renderMessages(forceRebuild = true)
                dismiss()
            })
            body.addView(actions)
        }
    }
}
