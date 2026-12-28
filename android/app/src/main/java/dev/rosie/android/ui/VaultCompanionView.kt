package dev.rosie.android.ui

import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.view.Gravity
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import dev.rosie.android.design.RosieComponents
import dev.rosie.android.design.RosieRow
import dev.rosie.android.design.RosieTokens
import dev.rosie.android.net.VwpProtocol

/**
 * Borderless Real Drop-Vault & Dictation History surface:
 *  - Auto-populated with real owner Drop-Vault documents on connect + live BM25 search
 *  - Smooth inline expandable document reader (Copy / Ask Rosie right inline — ZERO bottom-sheet spam!)
 */
class VaultCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val onAskInChat: (String) -> Unit,
) : LinearLayout(context) {

    private val searchInput: EditText
    private val searchBtn: TextView
    private val statusLine: TextView
    private val scopeButtons = ArrayList<TextView>(4)
    private val listBox: LinearLayout

    private var activeScope: Int = 0 // 0=All, 1=Private, 2=Shared, 3=History
    private var expandedDocKey: String? = null

    init {
        orientation = LinearLayout.VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)

        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)

        val searchRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(context, 10f), g, RosieTokens.dp(context, 8f))
        }
        searchInput = EditText(context).apply {
            hint = "Search Drop-Vault"
            textSize = RosieTokens.Type.BODY_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_PRIMARY)
            setHintTextColor(RosieTokens.INK_MUTED)
            background = null
            isSingleLine = true
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            setPadding(0, RosieTokens.dp(context, 8f), RosieTokens.dp(context, 8f), RosieTokens.dp(context, 8f))
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEARCH) {
                    runSearch()
                    true
                } else false
            }
        }
        searchBtn = RosieComponents.textAction(context, "Search", RosiePalettes.accentColor(hub.cfg.palette)) {
            runSearch()
        }
        searchRow.addView(searchInput)
        searchRow.addView(searchBtn)
        addView(searchRow)
        addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))

        val scopeRow = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(g, RosieTokens.dp(context, 6f), g, RosieTokens.dp(context, 6f))
        }
        val scopes = listOf("All", "Private", "Shared", "History")
        for ((idx, label) in scopes.withIndex()) {
            val tv = TextView(context).apply {
                text = label
                textSize = 13f
                typeface = RosieTokens.Type.MEDIUM
                setPadding(
                    if (idx == 0) 0 else RosieTokens.dp(context, 12f),
                    RosieTokens.dp(context, 6f),
                    RosieTokens.dp(context, 12f),
                    RosieTokens.dp(context, 6f),
                )
                background = RosieComponents.borderlessRipple(context)
                setOnClickListener {
                    activeScope = idx
                    if (idx == 3) hub.refreshHistory()
                    refreshScopeStyles()
                    render()
                }
            }
            scopeButtons.add(tv)
            scopeRow.addView(tv)
        }
        addView(scopeRow)

        statusLine = TextView(context).apply {
            text = "Encrypted Drop-Vault synced from desktop"
            textSize = RosieTokens.Type.CAPTION_SP
            typeface = RosieTokens.Type.REGULAR
            setTextColor(RosieTokens.INK_MUTED)
            setPadding(g, RosieTokens.dp(context, 2f), g, RosieTokens.dp(context, 8f))
        }
        addView(statusLine)

        val scroll = ScrollView(context).apply {
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        listBox = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(0, 0, 0, RosieTokens.dp(context, 28f))
        }
        scroll.addView(listBox)
        addView(scroll)

        refreshTheme()
        render()
    }

    private fun runSearch() {
        val q = searchInput.text.toString().trim()
        statusLine.text = if (q.isEmpty()) "Refreshing vault…" else "Searching…"
        statusLine.setTextColor(RosieTokens.INK_MUTED)
        hub.queryVault(q.ifEmpty { "*" })
    }

    fun onVaultResult(ok: Boolean, status: String) {
        statusLine.text = status
        statusLine.setTextColor(if (ok) RosieTokens.INK_SECONDARY else RosieTokens.CORAL)
        render()
    }

    fun refreshTheme() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        searchBtn.setTextColor(accent)
        refreshScopeStyles()
    }

    private fun refreshScopeStyles() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        for (i in scopeButtons.indices) {
            scopeButtons[i].setTextColor(if (i == activeScope) accent else RosieTokens.INK_MUTED)
        }
    }

    fun render() {
        listBox.removeAllViews()
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        if (activeScope == 3) {
            renderHistoryList(hub.vaultStore.history)
            return
        }
        val docs = hub.vaultStore.documents.filter { doc ->
            when (activeScope) {
                1 -> doc.scope.equals("Private", ignoreCase = true)
                2 -> doc.scope.equals("Shared", ignoreCase = true)
                else -> true
            }
        }
        if (docs.isEmpty()) {
            listBox.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 22f), g, 0)
                text = when {
                    !hub.connected -> "Connect to your desktop server to browse your Drop-Vault."
                    hub.vaultStore.lastQuery.isBlank() -> "Your Drop-Vault is empty. Drop files into your desktop vault or search above."
                    else -> "No matching documents for \"${hub.vaultStore.lastQuery}\"."
                }
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
                setLineSpacing(0f, 1.35f)
            })
            return
        }
        for ((i, doc) in docs.withIndex()) {
            if (i > 0) listBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val key = "${doc.path}|${doc.title}|$i"
            val expanded = expandedDocKey == key
            val r = RosieRow(
                context,
                title = doc.title,
                subtitle = if (expanded) doc.path.ifBlank { doc.scope } else doc.excerpt,
                trailingText = doc.scope,
            ).apply {
                setOnClickListener {
                    expandedDocKey = if (expanded) null else key
                    render()
                }
            }
            listBox.addView(r)

            if (expanded) {
                val detail = LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    setPadding(g, 0, g, RosieTokens.dp(context, 14f))
                }
                detail.addView(TextView(context).apply {
                    text = doc.fullText
                    textSize = RosieTokens.Type.BODY_SP
                    setTextColor(RosieTokens.INK_PRIMARY)
                    setLineSpacing(0f, 1.40f)
                    setTextIsSelectable(true)
                    setPadding(0, 0, 0, RosieTokens.dp(context, 10f))
                })
                val actions = LinearLayout(context).apply {
                    orientation = LinearLayout.HORIZONTAL
                    gravity = Gravity.START
                }
                actions.addView(RosieComponents.textAction(context, "Copy", RosieTokens.INK_SECONDARY) {
                    copyText(doc.fullText)
                })
                actions.addView(RosieComponents.textAction(context, "Ask Rosie", accent) {
                    onAskInChat("Summarize my vault note '${doc.title}': ${doc.excerpt}")
                })
                detail.addView(actions)
                listBox.addView(detail)
            }
        }
    }

    private fun renderHistoryList(items: List<VwpProtocol.HistItem>) {
        val g = RosieTokens.dp(context, RosieTokens.Space.GUTTER)
        if (items.isEmpty()) {
            listBox.addView(TextView(context).apply {
                setPadding(g, RosieTokens.dp(context, 22f), g, 0)
                text = "No recent dictations synced from desktop yet."
                textSize = RosieTokens.Type.BODY_SP
                setTextColor(RosieTokens.INK_MUTED)
            })
            return
        }
        for ((i, item) in items.withIndex()) {
            if (i > 0) listBox.addView(RosieComponents.hairline(context, RosieTokens.Space.GUTTER))
            val profileLabel = RosieTokens.sentenceCase(item.profile.ifBlank { "prose" })
            val r = RosieRow(
                context,
                title = item.text,
                subtitle = profileLabel,
            ).apply {
                setOnClickListener { copyText(item.text) }
                setOnLongClickListener {
                    onAskInChat(item.text)
                    true
                }
            }
            listBox.addView(r)
        }
    }

    private fun copyText(text: String) {
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager ?: return
        cm.setPrimaryClip(ClipData.newPlainText("Rosie", text))
        Toast.makeText(context, "Copied", Toast.LENGTH_SHORT).show()
    }
}
