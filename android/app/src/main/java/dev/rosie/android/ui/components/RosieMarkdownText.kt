package dev.rosie.android.ui.components

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.IntrinsicSize
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.selection.SelectionContainer
import androidx.compose.material3.HorizontalDivider
import androidx.compose.material3.Surface
import androidx.compose.material3.Text
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.platform.LocalClipboardManager
import androidx.compose.ui.text.AnnotatedString
import androidx.compose.ui.text.LinkAnnotation
import androidx.compose.ui.text.SpanStyle
import androidx.compose.ui.text.TextLinkStyles
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.buildAnnotatedString
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontStyle
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.text.withLink
import androidx.compose.ui.text.withStyle
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import dev.rosie.android.core.MdBlock
import dev.rosie.android.core.MdInline
import dev.rosie.android.core.RosieIconId
import dev.rosie.android.core.RosieMarkdown
import dev.rosie.android.ui.theme.LocalRosieColors
import dev.rosie.android.ui.theme.RosieIcon
import dev.rosie.android.ui.theme.RosieType
import kotlinx.coroutines.delay

/**
 * Editorial Jetpack Compose Markdown & Reasoning renderer for Rosie's assistant replies.
 *
 * Mirrors the calm, full-width reading experience of Gemini & ChatGPT:
 *  - Collapsible "Thought" disclosure for `<think>` reasoning traces
 *  - Crisp headings, hanging-indent bullet & numbered lists, blockquotes
 *  - Syntax-styled horizontal-scroll code blocks with 1-tap Copy feedback
 *  - Interactive `[note.md §2]` Drop-Vault citation links
 */
@Composable
fun RosieMarkdownText(
    markdown: String,
    modifier: Modifier = Modifier,
    thinkingTrace: String = "",
    isStreaming: Boolean = false,
    onCitationClick: ((pathHint: String) -> Unit)? = null,
) {
    val c = LocalRosieColors.current
    val parsed = remember(markdown, thinkingTrace) {
        val extracted = RosieMarkdown.extractThinking(markdown)
        val mergedTrace = thinkingTrace.ifBlank { extracted.thinkingTrace }
        val blocks = RosieMarkdown.parseBlocks(extracted.visibleMarkdown)
        Triple(mergedTrace, blocks, extracted.visibleMarkdown)
    }
    val trace = parsed.first
    val blocks = parsed.second
    var showThought by remember { mutableStateOf(false) }

    Column(
        modifier = modifier.fillMaxWidth(),
        verticalArrangement = Arrangement.spacedBy(10.dp),
    ) {
        if (trace.isNotBlank()) {
            Column {
                Row(
                    modifier = Modifier
                        .clip(RoundedCornerShape(10.dp))
                        .clickable { showThought = !showThought }
                        .padding(vertical = 4.dp, horizontal = 2.dp),
                    verticalAlignment = Alignment.CenterVertically,
                ) {
                    RosieIcon(
                        id = RosieIconId.BRAIN,
                        tint = c.inkMuted,
                        size = 15.dp,
                    )
                    Spacer(Modifier.width(6.dp))
                    Text(
                        text = if (isStreaming && blocks.isEmpty()) "Thinking…" else "Thought",
                        style = RosieType.Caption,
                        color = c.inkSecondary,
                    )
                    Spacer(Modifier.width(4.dp))
                    RosieIcon(
                        id = if (showThought) RosieIconId.CHEVRON_DOWN else RosieIconId.CHEVRON_RIGHT,
                        tint = c.inkMuted,
                        size = 14.dp,
                    )
                }
                AnimatedVisibility(visible = showThought) {
                    Row(
                        modifier = Modifier
                            .fillMaxWidth()
                            .height(IntrinsicSize.Min)
                            .padding(top = 6.dp, bottom = 4.dp),
                    ) {
                        Box(
                            modifier = Modifier
                                .width(2.dp)
                                .fillMaxHeight()
                                .background(c.hairlineStrong),
                        )
                        Spacer(Modifier.width(12.dp))
                        Text(
                            text = trace,
                            style = RosieType.Subtitle.copy(lineHeight = 20.sp),
                            color = c.inkMuted,
                        )
                    }
                }
            }
        }

        SelectionContainer {
            Column(verticalArrangement = Arrangement.spacedBy(10.dp)) {
                blocks.forEach { block ->
                    when (block) {
                        is MdBlock.Heading -> {
                            val style = when (block.level) {
                                1 -> RosieType.ScreenTitle.copy(fontSize = 19.sp, lineHeight = 26.sp)
                                2 -> RosieType.RowTitleMedium.copy(fontSize = 17.sp, lineHeight = 24.sp)
                                else -> RosieType.RowTitleMedium.copy(fontSize = 15.5.sp, lineHeight = 22.sp)
                            }
                            InlineMdText(
                                inlines = block.inlines,
                                style = style,
                                onCitationClick = onCitationClick,
                                modifier = Modifier.padding(top = 4.dp),
                            )
                        }

                        is MdBlock.Paragraph -> {
                            InlineMdText(
                                inlines = block.inlines,
                                style = RosieType.Prose,
                                onCitationClick = onCitationClick,
                            )
                        }

                        is MdBlock.BulletItem -> {
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .padding(start = (block.indent * 14).dp),
                                verticalAlignment = Alignment.Top,
                            ) {
                                Text(
                                    text = if (block.indent > 0) "◦" else "•",
                                    style = RosieType.Prose,
                                    color = c.inkSecondary,
                                    modifier = Modifier.width(18.dp),
                                )
                                InlineMdText(
                                    inlines = block.inlines,
                                    style = RosieType.Prose,
                                    onCitationClick = onCitationClick,
                                    modifier = Modifier.weight(1f),
                                )
                            }
                        }

                        is MdBlock.NumberedItem -> {
                            Row(
                                modifier = Modifier.fillMaxWidth(),
                                verticalAlignment = Alignment.Top,
                            ) {
                                Text(
                                    text = "${block.number}.",
                                    style = RosieType.Prose.copy(fontFeatureSettings = "tnum"),
                                    color = c.inkSecondary,
                                    modifier = Modifier.width(24.dp),
                                )
                                InlineMdText(
                                    inlines = block.inlines,
                                    style = RosieType.Prose,
                                    onCitationClick = onCitationClick,
                                    modifier = Modifier.weight(1f),
                                )
                            }
                        }

                        is MdBlock.BlockQuote -> {
                            Row(
                                modifier = Modifier
                                    .fillMaxWidth()
                                    .height(IntrinsicSize.Min),
                            ) {
                                Box(
                                    modifier = Modifier
                                        .width(2.5.dp)
                                        .fillMaxHeight()
                                        .clip(RoundedCornerShape(2.dp))
                                        .background(c.accent.copy(alpha = 0.6f)),
                                )
                                Spacer(Modifier.width(12.dp))
                                InlineMdText(
                                    inlines = block.inlines,
                                    style = RosieType.Prose.copy(color = c.inkSecondary),
                                    onCitationClick = onCitationClick,
                                    modifier = Modifier.weight(1f),
                                )
                            }
                        }

                        is MdBlock.CodeBlock -> {
                            CodeBlockCard(language = block.language, code = block.code)
                        }

                        MdBlock.Divider -> {
                            HorizontalDivider(
                                modifier = Modifier.padding(vertical = 4.dp),
                                thickness = 0.75.dp,
                                color = c.hairline,
                            )
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun InlineMdText(
    inlines: List<MdInline>,
    style: TextStyle,
    onCitationClick: ((String) -> Unit)?,
    modifier: Modifier = Modifier,
) {
    val c = LocalRosieColors.current
    val annotated = remember(inlines, c) {
        buildAnnotatedString {
            for (inline in inlines) {
                when (inline) {
                    is MdInline.Plain -> append(inline.text)
                    is MdInline.Bold -> withStyle(SpanStyle(fontWeight = FontWeight.SemiBold, color = c.inkPrimary)) {
                        append(inline.text)
                    }
                    is MdInline.Italic -> withStyle(SpanStyle(fontStyle = FontStyle.Italic)) {
                        append(inline.text)
                    }
                    is MdInline.Code -> withStyle(
                        SpanStyle(
                            fontFamily = FontFamily.Monospace,
                            fontSize = 13.5.sp,
                            background = c.composer,
                            color = c.inkPrimary,
                        ),
                    ) {
                        append(" ${inline.text} ")
                    }
                    is MdInline.VaultCitation -> {
                        val linkStyle = TextLinkStyles(
                            style = SpanStyle(
                                color = c.accent,
                                fontWeight = FontWeight.Medium,
                                background = c.accentSoft,
                                fontSize = 13.sp,
                            ),
                        )
                        withLink(
                            LinkAnnotation.Clickable(
                                tag = inline.pathHint,
                                styles = linkStyle,
                            ) {
                                onCitationClick?.invoke(inline.pathHint)
                            },
                        ) {
                            append(" ${inline.label} ")
                        }
                    }
                }
            }
        }
    }
    Text(
        text = annotated,
        style = style,
        color = if (style.color == androidx.compose.ui.graphics.Color.Unspecified) c.inkPrimary else style.color,
        modifier = modifier,
    )
}

@Composable
private fun CodeBlockCard(language: String, code: String) {
    val c = LocalRosieColors.current
    val clipboard = LocalClipboardManager.current
    var copied by remember { mutableStateOf(false) }

    LaunchedEffect(copied) {
        if (copied) {
            delay(1400L)
            copied = false
        }
    }

    Surface(
        shape = RoundedCornerShape(16.dp),
        color = c.container,
        modifier = Modifier.fillMaxWidth(),
    ) {
        Column {
            Row(
                modifier = Modifier
                    .fillMaxWidth()
                    .background(c.composer)
                    .padding(horizontal = 14.dp, vertical = 8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Text(
                    text = language.ifBlank { "code" },
                    style = RosieType.Caption,
                    color = c.inkSecondary,
                    modifier = Modifier.weight(1f),
                )
                Row(
                    modifier = Modifier
                        .clip(RoundedCornerShape(8.dp))
                        .clickable {
                            clipboard.setText(AnnotatedString(code))
                            copied = true
                        }
                        .padding(horizontal = 6.dp, vertical = 3.dp),
                    verticalAlignment = Alignment.CenterVertically,
                    horizontalArrangement = Arrangement.spacedBy(5.dp),
                ) {
                    RosieIcon(
                        id = if (copied) RosieIconId.CHECK else RosieIconId.COPY,
                        tint = if (copied) c.sage else c.inkSecondary,
                        size = 14.dp,
                    )
                    Text(
                        text = if (copied) "Copied" else "Copy",
                        style = RosieType.Caption,
                        color = if (copied) c.sage else c.inkSecondary,
                    )
                }
            }
            Box(
                modifier = Modifier
                    .fillMaxWidth()
                    .horizontalScroll(rememberScrollState())
                    .padding(horizontal = 14.dp, vertical = 12.dp),
            ) {
                Text(
                    text = code,
                    style = RosieType.Mono,
                    color = c.inkPrimary,
                )
            }
        }
    }
}
