package dev.rosie.android.ui

import android.app.AlertDialog
import android.content.ClipData
import android.content.ClipboardManager
import android.content.Context
import android.graphics.Color
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.view.inputmethod.EditorInfo
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import dev.rosie.android.data.VaultCacheStore
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Personal Drop-Vault & Synced Dictation History workspace.
 * Queries desktop Drop-Vault over `VWP_MSG_VAULT_QUERY`/`RESP` and dictation history over `VWP_MSG_HIST_REQ`/`DATA`.
 */
class VaultCompanionView(
    context: Context,
    private val hub: RosieSessionHub,
    private val onSendToChat: (String) -> Unit,
) : LinearLayout(context) {

    private var showingHistory = false
    private var scopeFilter = "All" // "All" | "Private" | "Shared"
    private var statusMessage = "Search your personal Drop-Vault"

    private val tabDocsBtn: TextView
    private val tabHistBtn: TextView
    private val searchBarWrap: LinearLayout
    private val searchInput: EditText
    private val searchBtn: TextView
    private val scopeRow: LinearLayout
    private val scopeChips = ArrayList<TextView>(3)
    private val statusLine: TextView
    private val listContainer: LinearLayout
    private val timeFmt = SimpleDateFormat("HH:mm · MMM d", Locale.getDefault())

    init {
        orientation = VERTICAL
        layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT)
        setPadding(
            RosieUiKit.dp(context, 16f),
            RosieUiKit.dp(context, 8f),
            RosieUiKit.dp(context, 16f),
            0,
        )

        // 1. Segmented Switcher: Documents | History
        val segRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            setPadding(RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 20f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 12f)
            }
        }
        tabDocsBtn = makeSegTab("Documents") {
            showingHistory = false
            render()
        }
        tabHistBtn = makeSegTab("History") {
            showingHistory = true
            hub.refreshHistory()
            render()
        }
        segRow.addView(tabDocsBtn)
        segRow.addView(tabHistBtn)
        addView(segRow)

        // 2. Drop-Vault Search Bar
        searchBarWrap = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 4f))
            background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_ELEVATED, 20f)
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 10f)
            }
        }
        searchInput = EditText(context).apply {
            hint = "Search vault documents"
            setHintTextColor(RosieUiKit.TEXT_MUTED)
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            textSize = 14f
            isSingleLine = true
            background = null
            imeOptions = EditorInfo.IME_ACTION_SEARCH
            layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            setOnEditorActionListener { _, actionId, _ ->
                if (actionId == EditorInfo.IME_ACTION_SEARCH) {
                    runSearch()
                    true
                } else {
                    false
                }
            }
        }
        searchBtn = RosieUiKit.actionPill(context, "Search", RosiePalettes.accentColor(hub.cfg.palette), filled = true) {
            runSearch()
        }
        searchBarWrap.addView(searchInput)
        searchBarWrap.addView(searchBtn)
        addView(searchBarWrap)

        // 3. Scope Filter Row (All · Private · Shared)
        scopeRow = LinearLayout(context).apply {
            orientation = HORIZONTAL
            gravity = Gravity.START
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                bottomMargin = RosieUiKit.dp(context, 8f)
            }
        }
        for (sc in arrayOf("All", "Private", "Shared")) {
            val chip = TextView(context).apply {
                text = sc
                textSize = 12f
                typeface = RosieUiKit.FONT_MEDIUM
                setPadding(RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 6f))
                layoutParams = LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    marginEnd = RosieUiKit.dp(context, 8f)
                }
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener {
                    scopeFilter = sc
                    render()
                }
            }
            scopeChips.add(chip)
            scopeRow.addView(chip)
        }
        addView(scopeRow)

        statusLine = TextView(context).apply {
            text = statusMessage
            textSize = 12.5f
            setTextColor(RosieUiKit.TEXT_MUTED)
            setPadding(RosieUiKit.dp(context, 2f), 0, 0, RosieUiKit.dp(context, 8f))
        }
        addView(statusLine)

        // 4. Scrollable Content Area
        val scroll = ScrollView(context).apply {
            isFillViewport = true
            isVerticalScrollBarEnabled = false
            layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f)
        }
        listContainer = LinearLayout(context).apply {
            orientation = VERTICAL
            setPadding(0, 0, 0, RosieUiKit.dp(context, 24f))
        }
        scroll.addView(listContainer)
        addView(scroll)

        render()
    }

    private fun makeSegTab(label: String, onClick: () -> Unit): TextView = TextView(context).apply {
        text = label
        textSize = 13.5f
        gravity = Gravity.CENTER
        typeface = RosieUiKit.FONT_MEDIUM
        setPadding(0, RosieUiKit.dp(context, 8f), 0, RosieUiKit.dp(context, 8f))
        layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
        setOnClickListener { onClick() }
    }

    private fun runSearch() {
        val q = searchInput.text.toString().trim()
        statusMessage = if (q.isEmpty()) "Listing vault…" else "Searching \"$q\"…"
        statusLine.text = statusMessage
        hub.queryVault(q)
    }

    fun onVaultResult(ok: Boolean, status: String) {
        statusMessage = status
        render()
    }

    fun refreshTheme() {
        render()
    }

    fun render() {
        val accent = RosiePalettes.accentColor(hub.cfg.palette)
        searchBtn.background = RosieUiKit.pillBg(context, accent, 18f)

        tabDocsBtn.setTextColor(if (!showingHistory) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
        tabDocsBtn.background = if (!showingHistory) RosieUiKit.pillBg(context, accent, 16f) else null
        tabHistBtn.setTextColor(if (showingHistory) Color.rgb(12, 14, 20) else RosieUiKit.TEXT_SECONDARY)
        tabHistBtn.background = if (showingHistory) RosieUiKit.pillBg(context, accent, 16f) else null

        searchBarWrap.visibility = if (showingHistory) View.GONE else View.VISIBLE
        scopeRow.visibility = if (showingHistory) View.GONE else View.VISIBLE

        val scopes = arrayOf("All", "Private", "Shared")
        for (i in scopes.indices) {
            val sel = scopeFilter == scopes[i]
            scopeChips[i].setTextColor(if (sel) accent else RosieUiKit.TEXT_MUTED)
            scopeChips[i].background = RosieUiKit.glassBg(
                context,
                fillColor = if (sel) RosieUiKit.tintedFill(accent, 34) else RosieUiKit.SURFACE_SUBTLE,
                radiusDp = 14f,
                strokeColor = if (sel) RosieUiKit.tintedFill(accent, 95) else RosieUiKit.STROKE_HAIRLINE,
            )
        }

        listContainer.removeAllViews()
        if (showingHistory) {
            renderHistoryList(accent)
        } else {
            renderVaultDocs(accent)
        }
    }

    private fun renderVaultDocs(accent: Int) {
        val docs = hub.vaultStore.documents.filter {
            scopeFilter == "All" || it.scope.equals(scopeFilter, ignoreCase = true)
        }
        statusLine.text = if (docs.isEmpty()) statusMessage else "${docs.size} document${if (docs.size == 1) "" else "s"}"

        if (docs.isEmpty()) {
            listContainer.addView(TextView(context).apply {
                text = if (hub.connected) "Tap Search to query desktop Drop-Vault." else "Connect to desktop server to browse your vault."
                textSize = 13.5f
                setTextColor(RosieUiKit.TEXT_MUTED)
                setPadding(RosieUiKit.dp(context, 4f), RosieUiKit.dp(context, 18f), 0, 0)
            })
            return
        }

        for (doc in docs) {
            val card = LinearLayout(context).apply {
                orientation = VERTICAL
                setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f))
                background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
                layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    bottomMargin = RosieUiKit.dp(context, 10f)
                }
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener { showDocumentSheet(doc) }
            }

            val head = LinearLayout(context).apply {
                orientation = HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            head.addView(TextView(context).apply {
                text = doc.title
                textSize = 14.5f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(RosieUiKit.TEXT_PRIMARY)
                layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            })
            head.addView(TextView(context).apply {
                text = doc.scope
                textSize = 11.5f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(if (doc.scope == "Shared") RosieUiKit.COLOR_SAGE else accent)
            })
            card.addView(head)

            if (doc.excerpt.isNotBlank()) {
                card.addView(TextView(context).apply {
                    text = doc.excerpt
                    textSize = 13f
                    maxLines = 3
                    setTextColor(RosieUiKit.TEXT_SECONDARY)
                    setPadding(0, RosieUiKit.dp(context, 5f), 0, 0)
                })
            }
            listContainer.addView(card)
        }
    }

    private fun renderHistoryList(accent: Int) {
        val items = hub.vaultStore.history
        statusLine.text = if (items.isEmpty()) "No synced dictations yet" else "${items.size} recent dictations"
        if (items.isEmpty()) {
            listContainer.addView(RosieUiKit.actionPill(context, "Sync History", accent) {
                hub.refreshHistory()
            }.apply {
                layoutParams = LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    topMargin = RosieUiKit.dp(context, 10f)
                }
            })
            return
        }

        for (item in items) {
            val card = LinearLayout(context).apply {
                orientation = VERTICAL
                setPadding(RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 12f))
                background = RosieUiKit.glassBg(context, RosieUiKit.SURFACE_GLASS, 18f)
                layoutParams = LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                    bottomMargin = RosieUiKit.dp(context, 10f)
                }
                RosieUiKit.attachSpringTouch(this)
                setOnClickListener {
                    copyText(item.text)
                }
            }
            val meta = LinearLayout(context).apply {
                orientation = HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
            }
            meta.addView(TextView(context).apply {
                text = item.profile.ifBlank { "prose" }.uppercase()
                textSize = 11f
                typeface = RosieUiKit.FONT_MEDIUM
                setTextColor(accent)
                layoutParams = LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            })
            if (item.ts > 0L) {
                meta.addView(TextView(context).apply {
                    text = timeFmt.format(Date(item.ts * 1000L))
                    textSize = 11.5f
                    setTextColor(RosieUiKit.TEXT_MUTED)
                })
            }
            card.addView(meta)
            card.addView(TextView(context).apply {
                text = item.text
                textSize = 14f
                setTextColor(RosieUiKit.TEXT_PRIMARY)
                setPadding(0, RosieUiKit.dp(context, 5f), 0, 0)
            })
            listContainer.addView(card)
        }
    }

    private fun showDocumentSheet(doc: VaultCacheStore.VaultDoc) {
        val body = TextView(context).apply {
            text = doc.fullText
            textSize = 14f
            setTextColor(RosieUiKit.TEXT_PRIMARY)
            setPadding(RosieUiKit.dp(context, 20f), RosieUiKit.dp(context, 14f), RosieUiKit.dp(context, 20f), RosieUiKit.dp(context, 14f))
        }
        val scroll = ScrollView(context).apply { addView(body) }
        AlertDialog.Builder(context)
            .setTitle(doc.title)
            .setView(scroll)
            .setPositiveButton("Ask Rosie") { _, _ ->
                onSendToChat("Summarize '${doc.title}': ${doc.fullText.take(400)}")
            }
            .setNeutralButton("Copy") { _, _ -> copyText(doc.fullText) }
            .setNegativeButton("Close", null)
            .show()
    }

    private fun copyText(text: String) {
        val cm = context.getSystemService(Context.CLIPBOARD_SERVICE) as? ClipboardManager
        cm?.setPrimaryClip(ClipData.newPlainText("Rosie", text))
    }
}
