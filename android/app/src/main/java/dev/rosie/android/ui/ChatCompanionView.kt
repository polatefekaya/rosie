package dev.rosie.android.ui

import android.app.AlertDialog
import android.content.Context
import android.graphics.Color
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Multi-window Voice & Text Chat workspace centered on the living Wild-Rose mascot.
 * Zero raw markdown clutter, instant window switching, voice-to-chat, and TTS replay.
 */
class ChatCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val requestMicPermission: () -> Unit,
    private val hasMicPermission: () -> Boolean,
) : LinearLayout(context) {

    private val windowPill: TextView
    private val incognitoPill: TextView
    private val newWindowBtn: TextView
    val mascotView: RosieMascotView
    private val whisperLabel: TextView
    private val quickChipsRow: LinearLayout
    private val messagesScroll: ScrollView
    private val messagesContainer: LinearLayout
    private val inputField: EditText
    private val micBtn: TextView
    private val sendBtn: TextView

    private val quickPrompts = listOf(
        "Summarize" to "Summarize my latest notes",
        "Screen" to "Look at my desktop screen and tell me what is open",
        "Home" to "Check my smart home lights",
        "Vault" to "Search my vault for recent items",
    )

    init {
        orientation = VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        // 1. Slim Window Switcher & Incognito Bar
        val topRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 6f))
        }

        windowPill = TextView(context).apply {
            textSize = 13.5f
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 7f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 7f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 18f)
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener { showWindowManagerDialog() }
        }

        newWindowBtn = TextView(context).apply {
            text = "+"
            textSize = 16f
            gravity = Gravity.CENTER
            typeface = RosieUiKit.FONT_MEDIUM
            setTextColor(RosieUiKit.TEXT_SECONDARY)
            setPadding(RosieUiKit.dp(context, 11f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 11f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_SUBTLE, 18f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                marginStart = RosieUiKit.dp(context, 8f)
            }
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener {
                hub.chatStore.createWindow()
                renderMessages()
            }
        }

        val spacer = View(context).apply {
            layoutParams = LayoutParams(0, 1, 1f)
        }

        incognitoPill = TextView(context).apply {
            textSize = 12f
            typeface = RosieUiKit.FONT_MEDIUM
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f))
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener {
                val cur = hub.chatStore.activeWindow()
                val next = !cur.incognito
                hub.chatStore.setWindowIncognito(cur.id, next)
                hub.updateConfig({ it.copy(incognito = next) })
                renderMessages()
            }
        }

        topRow.addView(windowPill)
        topRow.addView(newWindowBtn)
        topRow.addView(spacer)
        topRow.addView(incognitoPill)
        addView(topRow)

        // 2. Interactive Wild-Rose Hero Header (adapts smoothly to empty vs active conversation)
        val heroBox = LinearLayout(context).apply {
            orientation = VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 16f), RosieUiKit.dp(context, 6f))
        }

        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.36f
            layoutParams = LayoutParams(RosieUiKit.dp(context, 108f), RosieUiKit.dp(context, 108f))
            onMascotTap = {
                if (hub.ttsPlayer.isSpeaking) {
                    hub.ttsPlayer.stop()
                } else {
                    toggleVoiceCapture()
                }
            }
        }

        whisperLabel = TextView(context).apply {
            text = hub.mascotWhisper
            textSize = 12.5f
            gravity = Gravity.CENTER
            typeface = RosieUiKit.FONT_REGULAR
            setTextColor(RosieUiKit.TEXT_SECONDARY)
            setPadding(0, RosieUiKit.dp(context, 2f), 0, RosieUiKit.dp(context, 4f))
        }

        heroBox.addView(mascotView)
        heroBox.addView(whisperLabel)
        addView(heroBox)

        // 3. Clean Conversation Stream
        messagesScroll = ScrollView(context).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        messagesContainer = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 6f),
                RosieUiKit.dp(context, 16f),
                RosieUiKit.dp(context, 12f),
            )
        }
        messagesScroll.addView(messagesContainer)
        addView(messagesScroll)

        // 4. Quick Context Chips (visible only on empty window)
        quickChipsRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f))
        }
        for ((label, prompt) in quickPrompts) {
            val chip = TextView(context).apply {
                text = label
                textSize = 12.5f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(RosieUiKit.TEXT_SECONDARY)
                setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f))
                background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_SUBTLE, 16f)
                layoutParams = LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    marginStart = RosieUiKit.dp(context, 4f)
                    marginEnd = RosieUiKit.dp(context, 4f)
                }
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener { hub.sendChatMessage(prompt) }
            }
            quickChipsRow.addView(chip)
        }
        addView(quickChipsRow)

        // 5. Floating Smoked-Obsidian Composer (Mic + Text + Send)
        val composerWrap = FrameLayout(context).apply {
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 10f))
        }
        val composer = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 6f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 26f)
        }

        micBtn = TextView(context).apply {
            text = "Mic"
            textSize = 13f
            gravity = Gravity.CENTER
            typeface = RosieUiKit.FONT_MEDIUM
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 8f))
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener { toggleVoiceCapture() }
        }

        inputField = EditText(context).apply {
            hint = "Message Rosie"
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            textSize = 14.5f
            maxLines = 4
            background = null
            imeOptions = EditorInfo.IME_ACTION_SEND
            setPadding(RosieUiKit.dp(context, 10f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 6f))
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEND) {
                    submitInput()
                    true
                } else {
                    false
                }
            }
        }

        sendBtn = TextView(context).apply {
            text = "Send"
            textSize = 13f
            gravity = Gravity.CENTER
            typeface = RosieUiKit.FONT_MEDIUM
            setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 8f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 8f))
            RosieUiKit.attachSpringTouch(this)
            setOnClickListener { submitInput() }
        }

        composer.addView(micBtn)
        composer.addView(inputField)
        composer.addView(sendBtn)
        composerWrap.addView(composer)
        addView(composerWrap)

        refreshTheme()
        renderMessages()
    }

    fun toggleVoiceCapture() {
        if (hub.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT) {
            hub.stopMicCapture(cancel = false)
            refreshComposerState()
            return
        }
        if (!hasMicPermission()) {
            requestMicPermission()
            return
        }
        hub.startVoiceChatCapture()
        refreshComposerState()
    }

    private fun submitInput() {
        val text = inputField.text.toString().trim()
        if (text.isEmpty()) return
        inputField.setText("")
        hub.sendChatMessage(text)
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        mascotView.setTheme(hub.cfg.palette)
        mascotView.setPersonalityName(hub.cfg.mascotPersonality)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        sendBtn.setTextColor(Color.rgb(12, 14, 20))
        sendBtn.background = RosieUiKit.pillBg(context, accent, 18f)
        refreshComposerState()
        renderMessages()
    }

    fun updateMascot(state: MascotState, whisper: String) {
        mascotView.setState(state)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        whisperLabel.text = whisper
        refreshComposerState()
    }

    fun feedAudio(frame: MascotAudioFrame) {
        mascotView.feedAudio(frame)
    }

    private fun refreshComposerState() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val listening = hub.micTarget == RosieSessionHub.MicTarget.VOICE_CHAT
        micBtn.text = if (listening) "Stop" else "Mic"
        micBtn.setTextColor(if (listening) Color.rgb(12, 14, 20) else accent)
        micBtn.background = if (listening) {
            RosieUiKit.pillBg(context, RosieUiKit.COLOR_CORAL, 18f)
        } else {
            RosieUiKit.pillBg(context, RosieUiKit.tintedFill(accent, 34), 18f)
        }
    }

    fun renderMessages() {
        val win = hub.chatStore.activeWindow()
        val count = hub.chatStore.listWindows().size
        windowPill.text = if (count > 1) "${win.title}  ·  $count" else win.title

        val isIncog = win.incognito || hub.cfg.incognito
        incognitoPill.text = if (isIncog) "Incognito" else "Private"
        incognitoPill.setTextColor(if (isIncog) RosieUiKit.COLOR_INCOGNITO else RosieUiKit.TEXT_MUTED)
        incognitoPill.background = RosieUiKit.glassBg(
            context,
            fillColor = if (isIncog) RosieUiKit.tintedFill(RosieUiKit.COLOR_INCOGNITO, 36) else RosieUiKit.SURFACE_SUBTLE,
            radiusDp = 16f,
            strokeColor = if (isIncog) RosieUiKit.tintedFill(RosieUiKit.COLOR_INCOGNITO, 110) else RosieUiKit.STROKE_HAIRLINE,
        )
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())

        val empty = win.messages.isEmpty()
        quickChipsRow.visibility = if (empty) VISIBLE else GONE
        val heroSize = RosieUiKit.dp(context, if (empty) 128f else 74f)
        if (mascotView.layoutParams.width != heroSize) {
            mascotView.layoutParams = LayoutParams(heroSize, heroSize)
        }

        messagesContainer.removeAllViews()
        val accent = RosiePalettes.accentColor(hub.cfg.palette)

        for (m in win.messages) {
            val isUser = m.role == ChatSessionStore.Role.USER
            val row = LinearLayout(context).apply {
                orientation = VERTICAL
                gravity = if (isUser) Gravity.END else Gravity.START
                layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    bottomMargin = RosieUiKit.dp(context, 10f)
                }
            }

            val bubble = LinearLayout(context).apply {
                orientation = VERTICAL
                setPadding(
                    RosieUiKit.dp(context, 14f),
                    RosieUiKit.dp(context, 10f),
                    RosieUiKit.dp(context, 14f),
                    RosieUiKit.dp(context, 10f),
                )
                background = if (isUser) {
                    RosieUiKit.glassBg(
                        context,
                        fillColor = RosieUiKit.tintedFill(accent, 44),
                        radiusDp = 18f,
                        strokeColor = RosieUiKit.tintedFill(accent, 96),
                    )
                } else {
                    RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
                }
                layoutParams = LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    if (isUser) marginStart = RosieUiKit.dp(context, 44f)
                    else marginEnd = RosieUiKit.dp(context, 32f)
                }
            }

            val body = TextView(context).apply {
                text = m.text
                textSize = 14.5f
                setLineSpacing(RosieUiKit.dpf(context, 2.5f), 1.0f)
                typeface = RosieUiKit.FONT_REGULAR
                setTextColor(RosieUiKit.TEXT_PRIMARY)
            }
            bubble.addView(body)

            if (!isUser && m.taskTag.isNotEmpty()) {
                val badge = TextView(context).apply {
                    text = "Task · ${m.taskTag}"
                    textSize = 11.5f
                    typeface = RosieUiKit.FONT_MEDIUM
                    setTextColor(accent)
                    setPadding(0, RosieUiKit.dp(context, 6f), 0, 0)
                }
                bubble.addView(badge)
            }

            if (!isUser && hub.connected) {
                val speakBtn = TextView(context).apply {
                    text = "Listen"
                    textSize = 11.5f
                    typeface = RosieUiKit.FONT_MEDIUM
                    setTextColor(RosieUiKit.TEXT_MUTED)
                    setPadding(0, RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 8f), 0)
                    setOnClickListener {
                        hub.client.sendTtsReq(
                            text = m.text,
                            lang = hub.cfg.lang,
                            voice = hub.cfg.ttsVoice,
                            speedX100 = (hub.cfg.ttsSpeed * 100f).toInt().coerceIn(75, 150),
                        )
                    }
                }
                bubble.addView(speakBtn)
            }

            row.addView(bubble)
            messagesContainer.addView(row)
        }

        messagesScroll.post { messagesScroll.fullScroll(View.FOCUS_DOWN) }
    }

    private fun showWindowManagerDialog() {
        val wins = hub.chatStore.listWindows()
        val active = hub.chatStore.activeWindow()
        val labels = wins.map { w ->
            val prefix = if (w.id == active.id) "● " else "   "
            val inc = if (w.incognito) " (Incognito)" else ""
            "$prefix${w.title}$inc"
        }.toTypedArray()

        AlertDialog.Builder(context)
            .setTitle("Chat Windows")
            .setItems(labels) { _, which ->
                hub.chatStore.selectWindow(wins[which].id)
                renderMessages()
            }
            .setPositiveButton("New") { _, _ ->
                hub.chatStore.createWindow()
                renderMessages()
            }
            .setNeutralButton("Rename") { _, _ ->
                showRenameWindowDialog(active)
            }
            .setNegativeButton("Delete") { _, _ ->
                hub.chatStore.deleteWindow(active.id)
                renderMessages()
            }
            .show()
    }

    private fun showRenameWindowDialog(win: ChatSessionStore.Window) {
        val edit = EditText(context).apply {
            setText(win.title)
            setSelection(win.title.length)
        }
        AlertDialog.Builder(context)
            .setTitle("Rename Window")
            .setView(edit)
            .setPositiveButton("Save") { _, _ ->
                hub.chatStore.renameWindow(win.id, edit.text.toString())
                renderMessages()
            }
            .setNegativeButton("Cancel", null)
            .show()
    }
}
