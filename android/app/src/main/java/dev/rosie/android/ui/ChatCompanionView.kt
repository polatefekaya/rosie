package dev.rosie.android.ui

import android.animation.ValueAnimator
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.text.style.RelativeSizeSpan
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.animation.DecelerateInterpolator
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieStatusDot
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.mascot.MascotAudioFrame
import dev.rosie.android.mascot.MascotState
import dev.rosie.android.mascot.RosieMascotView
import dev.rosie.android.net.VwpProtocol

/**
 * Living Mascot-First Chat Surface:
 *  - Wild-Rose mascot is the breathing, audio-reactive soul of the experience (smooth spring
 *    morph between open 132dp hero voice canvas and 64dp living presence during conversation)
 *  - Live expressive voice preview (`MSG_PREVIEW`) animates spoken words directly under the rose
 *  - Live token-by-token streaming prose (`MSG_DELTA`) updates in-place with zero list rebuilds
 *  - Inline horizontal thread strip — ZERO bottom-sheet spam!
 *  - Strictly phone-local (`desktopMic = false`): desktop HUD and speakers stay 100% silent
 */
class ChatCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val requestMicPermission: () -> Unit,
    private val hasMicPermission: () -> Boolean,
    private val onOpenSettings: () -> Unit,
) : LinearLayout(context) {

    val mascotView: RosieMascotView

    private val threadStripRow: LinearLayout
    private val heroWrap: LinearLayout
    private val whisperRow: LinearLayout
    private val whisperLabel: TextView
    private val stopSpeechBtn: TextView
    private val livePreviewLabel: TextView
    private val scrollView: ScrollView
    private val messageList: LinearLayout
    private val streamingWrap: LinearLayout
    private val streamingBody: TextView
    private val composerInput: EditText
    private val micBtn: TextView
    private val sendBtn: TextView

    private var renderedWindowId: String = ""
    private var renderedMessageCount: Int = -1
    private var lastCompactMode: Boolean? = null
    private var sizeAnimator: ValueAnimator? = null

    init {
        orientation = LinearLayout.VERTICAL
        clipChildren = false
        clipToPadding = false
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)

        // Quiet inline horizontal thread switcher (zero bottom-sheet popup!)
        val threadScroll = HorizontalScrollView(context).apply {
            isHorizontalScrollBarEnabled = false
            overScrollMode = OVER_SCROLL_NEVER
            setPadding(g, RosieTokens.dp(context, 4f), g, RosieTokens.dp(context, 4f))
            clipToPadding = false
        }
        threadStripRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
        }
        threadScroll.addView(threadStripRow)
        addView(threadScroll)

        // Living Wild-Rose Centerpiece (generous breathing room, zero clipping!)
        heroWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            clipChildren = false
            clipToPadding = false
            setPadding(g, RosieTokens.dp(context, 12f), g, RosieTokens.dp(context, 8f))
        }
        mascotView = RosieMascotView(context).apply {
            radiusFraction = 0.36f
            haloAlpha = 0.34f
            onMascotTap = {
                if (hub.ttsPlayer.isSpeaking) {
                    hub.ttsPlayer.stop()
                } else {
                    toggleVoiceCapture()
                }
            }
        }
        val initialSz = RosieTokens.dp(context, 132f)
        heroWrap.addView(mascotView, LayoutParams(initialSz, initialSz))

        whisperRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            setPadding(0, RosieTokens.dp(context, 2f), 0, 0)
        }
        whisperLabel = TextView(context).apply {
            text = hub.defaultIdleWhisper()
            textSize = RosieTokens.Type.SUBTITLE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_MUTED)
            gravity = Gravity.CENTER
            setOnClickListener {
                if (!hub.connected && !hub.cfg.isConfigured) onOpenSettings()
            }
        }
        stopSpeechBtn = TextView(context).apply {
            text = "Stop"
            textSize = RosieTokens.Type.CAPTION_SP
            typeface = RosieTokens.Type.MEDIUM
            setTextColor(RosieTokens.CORAL)
            setPadding(RosieTokens.dp(context, 10f), RosieTokens.dp(context, 2f), RosieTokens.dp(context, 6f), RosieTokens.dp(context, 2f))
            background = RosieComponents.borderlessRipple(context)
            visibility = GONE
            setOnClickListener { hub.ttsPlayer.stop() }
        }
        whisperRow.addView(whisperLabel)
        whisperRow.addView(stopSpeechBtn)
        heroWrap.addView(whisperRow)

        // Live expressive kinetic caption strip directly below the Wild-Rose mascot!
        livePreviewLabel = TextView(context).apply {
            textSize = 15f
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            gravity = Gravity.CENTER
            setLineSpacing(0f, 1.32f)
            setPadding(RosieTokens.dp(context, 8f), RosieTokens.dp(context, 8f), RosieTokens.dp(context, 8f), RosieTokens.dp(context, 4f))
            visibility = GONE
        }
        heroWrap.addView(livePreviewLabel)
        addView(heroWrap)

        // Borderless conversation stream directly on obsidian canvas
        scrollView = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            isFillViewport = true
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        val streamWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 20f))
        }
        messageList = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
        }

        // Dedicated in-place streaming reply view (updates smoothly token-by-token without rebuild!)
        streamingWrap = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, RosieTokens.dp(context, 16f), RosieTokens.dp(context, 8f), RosieTokens.dp(context, 6f))
            visibility = GONE
        }
        val streamAuthor = TextView(context).apply {
            tag = "stream_author"
            text = "Rosie"
            textSize = RosieTokens.Type.CAPTION_SP
            typeface = RosieTokens.Type.MEDIUM
            setPadding(0, 0, 0, RosieTokens.dp(context, 4f))
        }
        streamingBody = TextView(context).apply {
            textSize = RosieTokens.Type.PROSE_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            setLineSpacing(0f, 1.40f)
        }
        streamingWrap.addView(streamAuthor)
        streamingWrap.addView(streamingBody)

        streamWrap.addView(messageList)
        streamWrap.addView(streamingWrap)
        scrollView.addView(streamWrap)
        addView(scrollView)

        // Single hairline separating stream from composer
        addView(RosieComponents.hairline(context))

        // Edge-to-edge borderless composer (safe height, zero clipping!)
        val composer = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            minimumHeight = RosieTokens.dp(context, 56f)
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

    fun updateConnectionHint() {
        if (hub.micTarget == RosieSessionHub.MicTarget.NONE && !hub.ttsPlayer.isSpeaking && hub.streamingReplyText.isEmpty()) {
            whisperLabel.text = hub.defaultIdleWhisper()
        }
    }

    fun updateMascot(state: MascotState, whisper: String) {
        mascotView.setState(state)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        whisperLabel.text = whisper
        stopSpeechBtn.visibility = if (hub.ttsPlayer.isSpeaking) VISIBLE else GONE
        refreshMicControl()
    }

    fun renderLivePreview(msg: VwpProtocol.PreviewMsg?) {
        if (msg == null || msg.words.isEmpty() || hub.micTarget == RosieSessionHub.MicTarget.REMOTE_DICTATE) {
            livePreviewLabel.visibility = GONE
            livePreviewLabel.text = ""
            return
        }
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val ssb = SpannableStringBuilder()
        val committed = msg.committedWords.coerceIn(0, msg.words.size)
        for ((idx, w) in msg.words.withIndex()) {
            if (idx > 0) ssb.append(' ')
            val start = ssb.length
            ssb.append(w.text)
            val end = ssb.length
            val isActive = idx >= committed
            val color = if (isActive) accent else RosieTokens.INK_PRIMARY
            ssb.setSpan(ForegroundColorSpan(color), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            // Subtle loudness-reactive expressive word sizing (mirrors Linux desktop caption.c!)
            val loudNorm = w.loudness.coerceIn(0f, 1f)
            val scale = 0.96f + loudNorm * 0.14f
            ssb.setSpan(RelativeSizeSpan(scale), start, end, Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
        }
        livePreviewLabel.text = ssb
        if (livePreviewLabel.visibility != VISIBLE) {
            livePreviewLabel.alpha = 0f
            livePreviewLabel.visibility = VISIBLE
            livePreviewLabel.animate().alpha(1f).setDuration(140L).start()
        }
    }

    fun renderStreamingReply(partialText: String) {
        if (partialText.isBlank()) {
            streamingWrap.visibility = GONE
            streamingBody.text = ""
            return
        }
        if (streamingWrap.visibility != VISIBLE) {
            animateMascotCompact(compact = true)
            streamingWrap.alpha = 0f
            streamingWrap.visibility = VISIBLE
            streamingWrap.animate().alpha(1f).setDuration(150L).start()
        }
        streamingBody.text = partialText
        scrollView.post { scrollView.fullScroll(FOCUS_DOWN) }
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        mascotView.setTheme(hub.cfg.palette)
        mascotView.setPersonalityName(hub.cfg.mascotPersonality)
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        streamingWrap.findViewWithTag<TextView>("stream_author")?.setTextColor(accent)
        sendBtn.setTextColor(RosieTokens.INK_ON_ACCENT)
        sendBtn.background = GradientDrawable().apply {
            setColor(accent)
            shape = GradientDrawable.OVAL
        }
        refreshMicControl()
        renderThreadStrip()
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

    private fun animateMascotCompact(compact: Boolean) {
        if (lastCompactMode == compact) return
        lastCompactMode = compact
        val targetPx = RosieTokens.dp(context, if (compact) 64f else 132f)
        val startPx = mascotView.layoutParams.width.takeIf { it > 0 } ?: targetPx
        sizeAnimator?.cancel()
        if (startPx == targetPx) {
            mascotView.layoutParams = LayoutParams(targetPx, targetPx)
        } else {
            sizeAnimator = ValueAnimator.ofInt(startPx, targetPx).apply {
                duration = 260L
                interpolator = DecelerateInterpolator(2.2f)
                addUpdateListener { va ->
                    val sz = va.animatedValue as Int
                    val lp = mascotView.layoutParams
                    lp.width = sz
                    lp.height = sz
                    mascotView.layoutParams = lp
                }
                start()
            }
        }
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        heroWrap.setPadding(
            g,
            RosieTokens.dp(context, if (compact) 4f else 22f),
            g,
            RosieTokens.dp(context, if (compact) 6f else 10f),
        )
    }

    private fun renderThreadStrip() {
        threadStripRow.removeAllViews()
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val active = hub.chatStore.activeWindow()
        val windows = hub.chatStore.listWindows()

        for (win in windows) {
            val selected = win.id == active.id
            val pill = LinearLayout(context).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                setPadding(
                    RosieTokens.dp(context, 4f),
                    RosieTokens.dp(context, 6f),
                    RosieTokens.dp(context, 14f),
                    RosieTokens.dp(context, 6f),
                )
                background = RosieComponents.borderlessRipple(context)
                setOnClickListener {
                    if (!selected) {
                        hub.chatStore.selectWindow(win.id)
                        renderMessages(forceRebuild = true)
                    }
                }
                setOnLongClickListener {
                    if (windows.size > 1) {
                        hub.chatStore.deleteWindow(win.id)
                        renderMessages(forceRebuild = true)
                        Toast.makeText(context, "Removed thread", Toast.LENGTH_SHORT).show()
                    } else if (win.messages.isNotEmpty()) {
                        hub.chatStore.clearWindow(win.id)
                        renderMessages(forceRebuild = true)
                        Toast.makeText(context, "Cleared thread", Toast.LENGTH_SHORT).show()
                    }
                    true
                }
            }
            if (win.incognito) {
                pill.addView(RosieStatusDot(context).apply {
                    setColor(RosieTokens.INCOGNITO)
                    (layoutParams as LayoutParams).rightMargin = RosieTokens.dp(context, 5f)
                })
            }
            pill.addView(TextView(context).apply {
                text = win.title.take(18)
                textSize = 13.5f
                typeface = if (selected) RosieTokens.Type.MEDIUM else RosieTokens.Type.REGULAR
                setTextColor(if (selected) accent else RosieTokens.INK_MUTED)
            })
            threadStripRow.addView(pill)
        }

        // Inline + New thread & Incognito toggle (zero modal sheets!)
        threadStripRow.addView(RosieComponents.textAction(context, "+ New", RosieTokens.INK_SECONDARY) {
            hub.chatStore.createWindow(incognito = hub.cfg.incognito)
            renderMessages(forceRebuild = true)
        })
        if (active.messages.isNotEmpty()) {
            threadStripRow.addView(RosieComponents.textAction(context, "Clear", RosieTokens.INK_MUTED) {
                hub.chatStore.clearWindow(active.id)
                renderMessages(forceRebuild = true)
            })
        }
    }

    fun renderMessages(forceRebuild: Boolean = false) {
        val active = hub.chatStore.activeWindow()
        mascotView.setPrivacyHalo(hub.currentPrivacyHalo())
        renderThreadStrip()
        animateMascotCompact(compact = active.messages.isNotEmpty() || hub.streamingReplyText.isNotEmpty())

        val canAppendOnly = !forceRebuild &&
            renderedWindowId == active.id &&
            renderedMessageCount > 0 &&
            active.messages.size >= renderedMessageCount

        if (canAppendOnly) {
            for (i in renderedMessageCount until active.messages.size) {
                val row = buildMessageRow(active.messages[i], i > 0)
                row.alpha = 0f
                messageList.addView(row)
                row.animate().alpha(1f).setDuration(180L).start()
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
            setPadding(0, RosieTokens.dp(context, 12f), 0, RosieTokens.dp(context, 8f))
        }
        val prompts = listOf(
            "What notes do I have in my vault?",
            "Check my desktop system status",
            "Summarize my recent dictations",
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
                if (isUser) RosieTokens.dp(context, 40f) else 0,
                top,
                if (isUser) 0 else RosieTokens.dp(context, 8f),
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
                setPadding(RosieTokens.dp(context, 10f), RosieTokens.dp(context, 2f), 0, RosieTokens.dp(context, 2f))
                background = RosieComponents.borderlessRipple(context)
                setOnClickListener { hub.replayReply(msg.text) }
            })
            row.addView(header)

            row.addView(TextView(context).apply {
                text = msg.text
                textSize = RosieTokens.Type.PROSE_SP
                typeface = RosieTokens.Type.REGULAR
                setTextColor(RosieTokens.INK_PRIMARY)
                setLineSpacing(0f, 1.40f)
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
                    typeface = Typeface.create("sans-serif-medium", Typeface.NORMAL)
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
}
