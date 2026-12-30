package dev.rosie.android.data

import android.content.Context
import dev.rosie.android.core.RosieMarkdown

/**
 * Persistence contract so `ChatSessionStore` works identically on Android (`SharedPreferences`)
 * and in pure JVM JUnit tests (in-memory backing).
 */
interface KeyValueBacking {
    fun getString(key: String): String?
    fun putString(key: String, value: String)
}

class PrefsBacking(context: Context, prefsName: String) : KeyValueBacking {
    private val sp = context.applicationContext.getSharedPreferences(prefsName, Context.MODE_PRIVATE)
    override fun getString(key: String): String? = sp.getString(key, null)
    override fun putString(key: String, value: String) {
        sp.edit().putString(key, value).apply()
    }
}

class InMemoryBacking : KeyValueBacking {
    private val map = LinkedHashMap<String, String>()
    override fun getString(key: String): String? = map[key]
    override fun putString(key: String, value: String) {
        map[key] = value
    }
}

internal object RecordCodec {
    fun esc(s: String): String {
        val sb = StringBuilder(s.length + 8)
        for (ch in s) {
            when (ch) {
                '\\' -> sb.append("\\\\")
                '\n' -> sb.append("\\n")
                '\r' -> sb.append("\\r")
                '\t' -> sb.append("\\t")
                '|' -> sb.append("\\p")
                else -> sb.append(ch)
            }
        }
        return sb.toString()
    }

    fun unesc(s: String): String {
        val sb = StringBuilder(s.length)
        var i = 0
        while (i < s.length) {
            val ch = s[i]
            if (ch == '\\' && i + 1 < s.length) {
                when (s[i + 1]) {
                    '\\' -> sb.append('\\')
                    'n' -> sb.append('\n')
                    'r' -> sb.append('\r')
                    't' -> sb.append('\t')
                    'p' -> sb.append('|')
                    else -> sb.append(s[i + 1])
                }
                i += 2
            } else {
                sb.append(ch)
                i++
            }
        }
        return sb.toString()
    }
}

/**
 * Multi-window chat thread manager with local persistence, pinning, search, incognito isolation,
 * rich Markdown preservation (for editorial rendering), and clean prose extraction (for TTS).
 */
class ChatSessionStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    enum class Role { USER, ASSISTANT, TASK }

    data class Message(
        val id: String,
        val role: Role,
        val text: String,
        val timestampMs: Long,
        val taskTag: String = "",
        val markdown: String = text,
        val thinking: String = "",
    )

    data class Window(
        val id: String,
        val title: String,
        val createdMs: Long,
        val updatedMs: Long,
        val incognito: Boolean = false,
        val pinned: Boolean = false,
        val messages: List<Message> = emptyList(),
    )

    private val windows = ArrayList<Window>()
    private var activeId: String = ""
    private var seq = 1L

    init {
        load()
        if (windows.isEmpty()) {
            val w = createWindow("Rosie", incognito = false)
            activeId = w.id
        }
    }

    fun listWindows(): List<Window> =
        windows.sortedWith(compareByDescending<Window> { it.pinned }.thenByDescending { it.updatedMs })

    fun searchWindows(query: String): List<Window> {
        val q = query.trim()
        if (q.isEmpty()) return listWindows()
        return listWindows().filter { w ->
            w.title.contains(q, ignoreCase = true) ||
                w.messages.any { it.text.contains(q, ignoreCase = true) }
        }
    }

    fun activeWindow(): Window {
        return windows.firstOrNull { it.id == activeId } ?: windows.first().also { activeId = it.id }
    }

    fun selectWindow(id: String): Window {
        val found = windows.firstOrNull { it.id == id }
        if (found != null) {
            activeId = found.id
            persist()
            return found
        }
        return activeWindow()
    }

    fun createWindow(title: String = "", incognito: Boolean = false): Window {
        val now = System.currentTimeMillis()
        val id = "w_${now}_${seq++}"
        val resolvedTitle = title.trim().ifEmpty {
            if (incognito) "Incognito" else "Chat ${windows.size + 1}"
        }
        val win = Window(
            id = id,
            title = resolvedTitle,
            createdMs = now,
            updatedMs = now,
            incognito = incognito,
            pinned = false,
            messages = emptyList(),
        )
        windows.add(0, win)
        activeId = win.id
        persist()
        return win
    }

    fun renameWindow(id: String, newTitle: String): Boolean {
        val clean = newTitle.trim().take(64)
        if (clean.isEmpty()) return false
        val idx = windows.indexOfFirst { it.id == id }
        if (idx < 0) return false
        windows[idx] = windows[idx].copy(title = clean, updatedMs = System.currentTimeMillis())
        persist()
        return true
    }

    fun togglePin(id: String): Boolean {
        val idx = windows.indexOfFirst { it.id == id }
        if (idx < 0) return false
        val next = !windows[idx].pinned
        windows[idx] = windows[idx].copy(pinned = next)
        persist()
        return next
    }

    fun setWindowIncognito(id: String, incognito: Boolean): Window {
        val idx = windows.indexOfFirst { it.id == id }
        if (idx < 0) return activeWindow()
        val updated = windows[idx].copy(incognito = incognito, updatedMs = System.currentTimeMillis())
        windows[idx] = updated
        persist()
        return updated
    }

    fun deleteWindow(id: String): Window {
        val idx = windows.indexOfFirst { it.id == id }
        if (idx >= 0) {
            windows.removeAt(idx)
        }
        if (windows.isEmpty()) {
            return createWindow("Rosie", incognito = false)
        }
        if (activeId == id) {
            activeId = listWindows().first().id
        }
        persist()
        return activeWindow()
    }

    fun clearWindow(id: String): Window {
        val idx = windows.indexOfFirst { it.id == id }
        if (idx < 0) return activeWindow()
        val updated = windows[idx].copy(messages = emptyList(), updatedMs = System.currentTimeMillis())
        windows[idx] = updated
        persist()
        return updated
    }

    fun appendMessage(
        role: Role,
        rawText: String,
        taskTag: String = "",
        windowId: String = activeWindow().id,
    ): Message {
        val parsed = if (role == Role.ASSISTANT) RosieMarkdown.extractThinking(rawText) else null
        val cleanText = if (role == Role.ASSISTANT) cleanProse(rawText) else rawText.trim()
        val richMd = if (role == Role.ASSISTANT) (parsed?.visibleMarkdown?.ifBlank { cleanText } ?: cleanText) else rawText.trim()
        val think = parsed?.thinkingTrace.orEmpty()
        val now = System.currentTimeMillis()
        val msg = Message(
            id = "m_${now}_${seq++}",
            role = role,
            text = cleanText,
            timestampMs = now,
            taskTag = taskTag.trim(),
            markdown = richMd,
            thinking = think,
        )
        val idx = windows.indexOfFirst { it.id == windowId }
        if (idx >= 0) {
            val cur = windows[idx]
            val nextMsgs = (cur.messages + msg).takeLast(120)
            val autoTitle = if (
                role == Role.USER &&
                cur.messages.isEmpty() &&
                (cur.title == "Rosie" || cur.title.startsWith("Chat "))
            ) {
                cleanText.replace('\n', ' ').trim().take(36).ifEmpty { cur.title }
            } else {
                cur.title
            }
            windows[idx] = cur.copy(title = autoTitle, updatedMs = now, messages = nextMsgs)
            persist()
        }
        return msg
    }

    private fun persist() {
        val sb = StringBuilder(2048)
        sb.append("ACTIVE|").append(RecordCodec.esc(activeId)).append('\n')
        for (w in windows) {
            // Incognito threads NEVER touch persistent disk storage
            if (w.incognito) continue
            sb.append("WIN|")
                .append(RecordCodec.esc(w.id)).append('|')
                .append(RecordCodec.esc(w.title)).append('|')
                .append(w.createdMs).append('|')
                .append(w.updatedMs).append('|')
                .append(if (w.pinned) "1" else "0").append('\n')
            for (m in w.messages) {
                sb.append("MSG|")
                    .append(RecordCodec.esc(w.id)).append('|')
                    .append(RecordCodec.esc(m.id)).append('|')
                    .append(m.role.name).append('|')
                    .append(m.timestampMs).append('|')
                    .append(RecordCodec.esc(m.taskTag)).append('|')
                    .append(RecordCodec.esc(m.text)).append('|')
                    .append(RecordCodec.esc(m.markdown)).append('|')
                    .append(RecordCodec.esc(m.thinking)).append('\n')
            }
        }
        backing.putString(KEY_STATE, sb.toString())
    }

    private fun load() {
        val raw = backing.getString(KEY_STATE) ?: return
        val byId = LinkedHashMap<String, Window>()
        val msgsByWin = LinkedHashMap<String, ArrayList<Message>>()
        var savedActive = ""

        for (line in raw.split('\n')) {
            if (line.isBlank()) continue
            val parts = line.split('|')
            when (parts.firstOrNull()) {
                "ACTIVE" -> if (parts.size >= 2) savedActive = RecordCodec.unesc(parts[1])
                "WIN" -> if (parts.size >= 5) {
                    val id = RecordCodec.unesc(parts[1])
                    val title = RecordCodec.unesc(parts[2])
                    val created = parts[3].toLongOrNull() ?: System.currentTimeMillis()
                    val updated = parts[4].toLongOrNull() ?: created
                    val pinned = parts.size >= 6 && parts[5] == "1"
                    byId[id] = Window(id, title, created, updated, incognito = false, pinned = pinned)
                    msgsByWin[id] = ArrayList()
                }
                "MSG" -> if (parts.size >= 7) {
                    val wid = RecordCodec.unesc(parts[1])
                    val mid = RecordCodec.unesc(parts[2])
                    val role = try { Role.valueOf(parts[3]) } catch (_: Throwable) { Role.ASSISTANT }
                    val ts = parts[4].toLongOrNull() ?: 0L
                    val tag = RecordCodec.unesc(parts[5])
                    val txt = RecordCodec.unesc(parts[6])
                    val md = if (parts.size >= 8) RecordCodec.unesc(parts[7]).ifEmpty { txt } else txt
                    val th = if (parts.size >= 9) RecordCodec.unesc(parts[8]) else ""
                    msgsByWin[wid]?.add(Message(mid, role, txt, ts, tag, md, th))
                }
            }
        }

        windows.clear()
        for ((id, win) in byId) {
            windows.add(win.copy(messages = msgsByWin[id]?.toList() ?: emptyList()))
        }
        if (savedActive.isNotEmpty() && windows.any { it.id == savedActive }) {
            activeId = savedActive
        } else if (windows.isNotEmpty()) {
            activeId = windows.first().id
        }
    }

    companion object {
        private const val KEY_STATE = "rosie_chat_windows_v1"

        private val THINK_BLOCK = Regex("<think>[\\s\\S]*?</think>", RegexOption.IGNORE_CASE)
        private val FENCE_LINE = Regex("(?m)^```[a-zA-Z0-9_-]*\\s*$")
        private val HEADING_PREFIX = Regex("(?m)^#{1,6}\\s+")
        private val BOLD_ITALIC = Regex("(\\*\\*|__|\\*|_)(?=\\S)(.+?)(?<=\\S)\\1")
        private val INLINE_CODE = Regex("`([^`]+)`")
        private val BULLET_PREFIX = Regex("(?m)^\\s*[-*+]\\s+")

        /** Scrubs raw markdown syntax and hidden `<think>` traces into calm, speakable prose. */
        fun cleanProse(raw: String): String {
            var s = raw.replace(THINK_BLOCK, "")
            s = s.replace(FENCE_LINE, "")
            s = s.replace(HEADING_PREFIX, "")
            s = s.replace(BOLD_ITALIC, "$2")
            s = s.replace(INLINE_CODE, "$1")
            s = s.replace(BULLET_PREFIX, "• ")
            return s.replace(Regex("\n{3,}"), "\n\n").trim()
        }
    }
}
