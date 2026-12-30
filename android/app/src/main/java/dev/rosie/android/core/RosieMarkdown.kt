package dev.rosie.android.core

/**
 * Pure-Kotlin, zero-dependency Markdown & Reasoning Parser for Rosie Mobile.
 *
 * Designed for human-craft editorial chat readability (like Gemini & ChatGPT):
 *  - Extracts `<think>...</think>` or `<|thought|>...<|end_thought|>` reasoning blocks cleanly
 *  - Parses headings, paragraphs, bulleted/numbered lists, fenced code blocks, quotes, dividers
 *  - Parses inline **bold**, *italic*, `code`, and Drop-Vault citations (`[file.md §2]`)
 *  - Zero Android dependencies -> 100% JVM unit-testable and portable 1:1 to Swift/iOS.
 */
sealed class MdInline {
    data class Plain(val text: String) : MdInline()
    data class Bold(val text: String) : MdInline()
    data class Italic(val text: String) : MdInline()
    data class Code(val text: String) : MdInline()
    data class VaultCitation(val label: String, val pathHint: String) : MdInline()
}

sealed class MdBlock {
    data class Heading(val level: Int, val inlines: List<MdInline>) : MdBlock()
    data class Paragraph(val inlines: List<MdInline>) : MdBlock()
    data class BulletItem(val inlines: List<MdInline>, val indent: Int = 0) : MdBlock()
    data class NumberedItem(val number: String, val inlines: List<MdInline>) : MdBlock()
    data class CodeBlock(val language: String, val code: String) : MdBlock()
    data class BlockQuote(val inlines: List<MdInline>) : MdBlock()
    data object Divider : MdBlock()
}

data class ParsedAssistantReply(
    val visibleMarkdown: String,
    val thinkingTrace: String,
)

object RosieMarkdown {

    private val THINK_CLOSED = Regex(
        "<think>([\\s\\S]*?)</think>|<\\|thought\\|>([\\s\\S]*?)<\\|end_thought\\|>",
        RegexOption.IGNORE_CASE,
    )
    private val THINK_OPEN = Regex("<think>([\\s\\S]*)$|<\\|thought\\|>([\\s\\S]*)$", RegexOption.IGNORE_CASE)
    private val HEADING_RE = Regex("^(#{1,4})\\s+(.+)$")
    private val NUMBERED_RE = Regex("^(\\d+)[.)]\\s+(.+)$")
    private val BULLET_RE = Regex("^(\\s*)[-*+•]\\s+(.+)$")
    private val DIVIDER_RE = Regex("^\\s*([-*_])\\1{2,}\\s*$")

    /** Splits hidden reasoning traces from visible Markdown without losing formatting. */
    fun extractThinking(raw: String): ParsedAssistantReply {
        if (raw.isEmpty()) return ParsedAssistantReply("", "")
        val traces = ArrayList<String>()
        var visible = THINK_CLOSED.replace(raw) { m ->
            val captured = (m.groups[1]?.value ?: m.groups[2]?.value ?: "").trim()
            if (captured.isNotEmpty()) traces.add(captured)
            ""
        }
        // Handle streaming in-progress <think> tag cleanly so raw thoughts never leak into prose
        val openMatch = THINK_OPEN.find(visible)
        if (openMatch != null) {
            val partial = (openMatch.groups[1]?.value ?: openMatch.groups[2]?.value ?: "").trim()
            if (partial.isNotEmpty()) traces.add(partial)
            visible = visible.substring(0, openMatch.range.first)
        }
        return ParsedAssistantReply(
            visibleMarkdown = visible.trim(),
            thinkingTrace = traces.joinToString("\n\n").trim(),
        )
    }

    /** Parses Markdown text into structured editorial blocks. */
    fun parseBlocks(raw: String): List<MdBlock> {
        val clean = extractThinking(raw).visibleMarkdown
        if (clean.isEmpty()) return emptyList()

        val blocks = ArrayList<MdBlock>()
        val lines = clean.lines()
        val paraBuf = ArrayList<String>()
        var i = 0

        fun flushPara() {
            if (paraBuf.isNotEmpty()) {
                val joined = paraBuf.joinToString("\n").trim()
                if (joined.isNotEmpty()) {
                    blocks.add(MdBlock.Paragraph(parseInlines(joined)))
                }
                paraBuf.clear()
            }
        }

        while (i < lines.size) {
            val line = lines[i]
            val trimmed = line.trim()

            // Fenced code block
            if (trimmed.startsWith("```")) {
                flushPara()
                val lang = trimmed.removePrefix("```").trim()
                val codeLines = ArrayList<String>()
                i++
                while (i < lines.size && !lines[i].trim().startsWith("```")) {
                    codeLines.add(lines[i])
                    i++
                }
                if (i < lines.size) i++ // consume closing fence
                blocks.add(MdBlock.CodeBlock(lang, codeLines.joinToString("\n").trimEnd()))
                continue
            }

            // Blank line ends paragraph
            if (trimmed.isEmpty()) {
                flushPara()
                i++
                continue
            }

            // Horizontal divider
            if (DIVIDER_RE.matches(trimmed)) {
                flushPara()
                blocks.add(MdBlock.Divider)
                i++
                continue
            }

            // Heading
            val hMatch = HEADING_RE.matchEntire(trimmed)
            if (hMatch != null) {
                flushPara()
                val level = hMatch.groupValues[1].length.coerceIn(1, 4)
                blocks.add(MdBlock.Heading(level, parseInlines(hMatch.groupValues[2].trim())))
                i++
                continue
            }

            // Blockquote
            if (trimmed.startsWith(">")) {
                flushPara()
                val quoteLines = ArrayList<String>()
                while (i < lines.size && lines[i].trim().startsWith(">")) {
                    quoteLines.add(lines[i].trim().removePrefix(">").trim())
                    i++
                }
                val qText = quoteLines.joinToString("\n").trim()
                if (qText.isNotEmpty()) {
                    blocks.add(MdBlock.BlockQuote(parseInlines(qText)))
                }
                continue
            }

            // Numbered list item
            val nMatch = NUMBERED_RE.matchEntire(trimmed)
            if (nMatch != null) {
                flushPara()
                blocks.add(MdBlock.NumberedItem(nMatch.groupValues[1], parseInlines(nMatch.groupValues[2].trim())))
                i++
                continue
            }

            // Bulleted list item
            val bMatch = BULLET_RE.matchEntire(line)
            if (bMatch != null) {
                flushPara()
                val indent = (bMatch.groupValues[1].length / 2).coerceIn(0, 2)
                blocks.add(MdBlock.BulletItem(parseInlines(bMatch.groupValues[2].trim()), indent))
                i++
                continue
            }

            paraBuf.add(line)
            i++
        }
        flushPara()
        return blocks
    }

    /** Parses inline bold, italic, inline code, and Rosie Drop-Vault citations `[file.md §1]`. */
    fun parseInlines(text: String): List<MdInline> {
        if (text.isEmpty()) return emptyList()
        val out = ArrayList<MdInline>()
        val plain = StringBuilder()
        var i = 0
        val n = text.length

        fun flushPlain() {
            if (plain.isNotEmpty()) {
                out.add(MdInline.Plain(plain.toString()))
                plain.clear()
            }
        }

        while (i < n) {
            val c = text[i]

            // Inline `code`
            if (c == '`') {
                val end = text.indexOf('`', i + 1)
                if (end > i + 1) {
                    flushPlain()
                    out.add(MdInline.Code(text.substring(i + 1, end)))
                    i = end + 1
                    continue
                }
            }

            // Bold **text** or __text__
            if ((c == '*' && i + 1 < n && text[i + 1] == '*') ||
                (c == '_' && i + 1 < n && text[i + 1] == '_')
            ) {
                val delim = text.substring(i, i + 2)
                val end = text.indexOf(delim, i + 2)
                if (end > i + 2 && !text[i + 2].isWhitespace()) {
                    flushPlain()
                    out.add(MdInline.Bold(text.substring(i + 2, end)))
                    i = end + 2
                    continue
                }
            }

            // Italic *text*
            if (c == '*' && (i + 1 < n && !text[i + 1].isWhitespace() && text[i + 1] != '*')) {
                val end = text.indexOf('*', i + 1)
                if (end > i + 1 && !text[end - 1].isWhitespace()) {
                    flushPlain()
                    out.add(MdInline.Italic(text.substring(i + 1, end)))
                    i = end + 1
                    continue
                }
            }

            // Drop-Vault citation `[note.md §2]` or `[owner/runbook.md]`
            if (c == '[') {
                val end = text.indexOf(']', i + 1)
                if (end in (i + 3)..(i + 72)) {
                    val inside = text.substring(i + 1, end).trim()
                    if (inside.contains('§') ||
                        inside.endsWith(".md", ignoreCase = true) ||
                        inside.endsWith(".txt", ignoreCase = true) ||
                        inside.startsWith("owner/") ||
                        inside.startsWith("everyone/")
                    ) {
                        flushPlain()
                        val pathHint = inside.substringBefore('§').trim()
                        out.add(MdInline.VaultCitation(label = inside, pathHint = pathHint))
                        i = end + 1
                        continue
                    }
                }
            }

            plain.append(c)
            i++
        }
        flushPlain()
        return out
    }
}
