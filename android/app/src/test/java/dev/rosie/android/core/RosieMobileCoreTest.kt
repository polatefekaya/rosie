package dev.rosie.android.core

import dev.rosie.android.data.ChatSessionStore
import dev.rosie.android.data.InMemoryBacking
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

/**
 * Pure-JVM unit tests for Rosie Mobile's portable core:
 *  - `RosieNavStack` navigation & workspace reducer
 *  - `RosieMarkdown` reasoning trace extraction & editorial block/inline parser
 *  - `RosieIconId` geometric path catalog integrity
 *  - `ChatSessionStore` pinning, search, incognito isolation, and rich markdown persistence
 */
class RosieMobileCoreTest {

    @Test
    fun navStack_pushOpenWorkspacePopAndRoot() {
        var stack = RosieNavStack()
        assertEquals(RosieRoute.ChatHome, stack.current)
        assertFalse(stack.canPop)

        stack = stack.push(RosieRoute.SettingsHub)
        stack = stack.push(RosieRoute.SettingsModelStudio(ModelStudioTab.MODELS))
        assertEquals(3, stack.entries.size)
        assertTrue(stack.canPop)

        // Opening another top-level workspace collapses cleanly right above ChatHome
        stack = stack.openWorkspace(RosieRoute.Vault)
        assertEquals(listOf(RosieRoute.ChatHome, RosieRoute.Vault), stack.entries)

        stack = stack.push(RosieRoute.VaultReader("owner/notes.md"))
        assertEquals(3, stack.entries.size)
        stack = stack.pop()
        assertEquals(RosieRoute.Vault, stack.current)
        stack = stack.popToRoot()
        assertEquals(RosieRoute.ChatHome, stack.current)
        assertFalse(stack.canPop)
    }

    @Test
    fun markdown_extractsClosedAndStreamingThinkBlocks() {
        val closed = RosieMarkdown.extractThinking("<think>Step 1\nStep 2</think>\n\nHello **Rosie**.")
        assertEquals("Step 1\nStep 2", closed.thinkingTrace)
        assertEquals("Hello **Rosie**.", closed.visibleMarkdown)

        val streaming = RosieMarkdown.extractThinking("<think>Reasoning in progress without closing tag")
        assertEquals("Reasoning in progress without closing tag", streaming.thinkingTrace)
        assertEquals("", streaming.visibleMarkdown)
    }

    @Test
    fun markdown_parsesHeadingsListsCodeQuotesAndVaultCitations() {
        val sample = """
            ## Summary
            Check **this** *note* with `code` in [owner/runbook.md §2].

            - First bullet
              - Nested bullet
            1. Step one

            > Quiet quote

            ```kotlin
            val x = 42
            ```
        """.trimIndent()

        val blocks = RosieMarkdown.parseBlocks(sample)
        assertTrue(blocks.any { it is MdBlock.Heading && it.level == 2 })
        assertTrue(blocks.any { it is MdBlock.BulletItem && it.indent == 0 })
        assertTrue(blocks.any { it is MdBlock.BulletItem && it.indent == 1 })
        assertTrue(blocks.any { it is MdBlock.NumberedItem && it.number == "1" })
        assertTrue(blocks.any { it is MdBlock.BlockQuote })
        val code = blocks.filterIsInstance<MdBlock.CodeBlock>().first()
        assertEquals("kotlin", code.language)
        assertEquals("val x = 42", code.code)

        val para = blocks.filterIsInstance<MdBlock.Paragraph>().first()
        assertTrue(para.inlines.any { it is MdInline.Bold && it.text == "this" })
        assertTrue(para.inlines.any { it is MdInline.Italic && it.text == "note" })
        assertTrue(para.inlines.any { it is MdInline.Code && it.text == "code" })
        val cite = para.inlines.filterIsInstance<MdInline.VaultCitation>().first()
        assertEquals("owner/runbook.md", cite.pathHint)
    }

    @Test
    fun icons_everySpecHasNonEmptySvgPaths() {
        for (icon in RosieIconId.entries) {
            assertTrue("Icon ${icon.name} missing svgPaths", icon.svgPaths.isNotEmpty())
            for (path in icon.svgPaths) {
                assertTrue("Icon ${icon.name} has blank path", path.isNotBlank())
            }
            // Verify Compose PathParser + ImageVector.Builder parses every single icon cleanly
            val vec = dev.rosie.android.ui.theme.RosieIcons.vector(icon)
            assertTrue("Icon ${icon.name} produced empty vector", vec.root.size > 0)
        }
    }

    @Test
    fun chatStore_pinSearchRichMarkdownAndIncognitoIsolation() {
        val backing = InMemoryBacking()
        val store = ChatSessionStore(backing)
        val first = store.activeWindow()
        store.appendMessage(ChatSessionStore.Role.USER, "Organize desk")
        store.appendMessage(
            ChatSessionStore.Role.ASSISTANT,
            "<think>Plan cleanly</think>\n## Plan\n- Clear **cables**",
        )
        val second = store.createWindow("Kernel benchmarks", incognito = false)
        store.appendMessage(ChatSessionStore.Role.USER, "Compare sched_ext latencies")

        // Pin first thread -> appears above newer unpinned second thread
        assertTrue(store.togglePin(first.id))
        val ordered = store.listWindows()
        assertEquals(first.id, ordered.first().id)
        assertTrue(ordered.first().pinned)

        // Search matches title and message text
        assertEquals(1, store.searchWindows("sched_ext").size)
        assertEquals(second.id, store.searchWindows("sched_ext").first().id)

        // Incognito thread never persists to backing
        store.createWindow("Secret", incognito = true)
        store.appendMessage(ChatSessionStore.Role.USER, "Top secret query")

        val reloaded = ChatSessionStore(backing)
        assertFalse(reloaded.listWindows().any { it.title == "Secret" })
        val restoredFirst = reloaded.listWindows().first { it.id == first.id }
        assertTrue(restoredFirst.pinned)
        val assistantMsg = restoredFirst.messages[1]
        assertEquals("Plan cleanly", assistantMsg.thinking)
        assertTrue(assistantMsg.markdown.contains("## Plan"))
        assertTrue(assistantMsg.markdown.contains("**cables**"))
    }

    @Test
    fun chatStore_loadsLegacyV1FormatCleanlyOnAppUpdate() {
        val backing = InMemoryBacking()
        backing.putString(
            "rosie_chat_windows_v1",
            "ACTIVE|w_old_1\n" +
                "WIN|w_old_1|Old chat|1700000000000|1700000005000\n" +
                "MSG|w_old_1|m_1|USER|1700000001000||Hello Rosie\n" +
                "MSG|w_old_1|m_2|ASSISTANT|1700000002000||Hi there!\n",
        )
        val store = ChatSessionStore(backing)
        val win = store.activeWindow()
        assertEquals("w_old_1", win.id)
        assertEquals("Old chat", win.title)
        assertFalse(win.pinned)
        assertEquals(2, win.messages.size)
        assertEquals("Hi there!", win.messages[1].text)
        assertEquals("Hi there!", win.messages[1].markdown)
    }

    @Test
    fun companionSync_parsesFullMeetingSuiteAndDetail() {
        val syncJson = """
            {
              "agent":{"state":0},
              "workflows":[],
              "iot":{"enabled":false,"devices":[]},
              "profiles":[],
              "activeSpeaker":"Polat",
              "settings":{"lang":"en"},
              "vaultOverview":"",
              "meetingLive":{"active":true,"paused":false,"elapsedMs":125000,"segments":12,"notes":2,"bookmarks":1,"subtitleMode":"translate","subtitleText":"Testing live subtitles"},
              "meetingTemplates":[{"id":"general","label":"General"},{"id":"engineering","label":"Engineering"}],
              "meetings":[{"id":"2026-12-29_10-00-00","title":"Architecture Review","durationMs":1800000,"template":"engineering","segments":45,"openTasks":2,"totalTasks":3,"summaryPreview":"Agreed on C17 core."}],
              "meetingTasks":[{"meetingId":"2026-12-29_10-00-00","meetingTitle":"Architecture Review","actionIdx":0,"owner":"Polat","text":"Ship Meeting Suite","done":false}]
            }
        """.trimIndent()
        val bundle = dev.rosie.android.data.CompanionSyncParser.parse(syncJson)
        assertTrue(bundle != null)
        assertTrue(bundle!!.meetingLive.active)
        assertEquals(125000L, bundle.meetingLive.elapsedMs)
        assertEquals("translate", bundle.meetingLive.subtitleMode)
        assertEquals(2, bundle.meetingTemplates.size)
        assertEquals(1, bundle.meetings.size)
        assertEquals("Architecture Review", bundle.meetings[0].title)
        assertEquals(1, bundle.meetingTasks.size)
        assertFalse(bundle.meetingTasks[0].done)

        val detailJson = """
            {"ok":true,"id":"2026-12-29_10-00-00","title":"Architecture Review","durationMs":1800000,"template":"engineering",
             "summaryMd":"## Decisions\n- Keep pure C17 core",
             "tasks":[{"actionIdx":0,"owner":"Polat","text":"Ship Meeting Suite","done":false}],
             "notes":[{"offsetMs":60000,"text":"Check tablet FPS"}],
             "bookmarks":[{"offsetMs":120000,"caption":"Slide 3 architecture"}],
             "qas":[{"offsetMs":180000,"question":"What did I miss?","answer":"Agreed on 120 Hz Canvas."}],
             "segments":[{"offsetMs":5000,"speaker":"You","text":"Let's make it smooth."}]}
        """.trimIndent()
        val detail = dev.rosie.android.data.CompanionSyncParser.parseMeetingDetail(detailJson)
        assertTrue(detail != null)
        assertEquals(1, detail!!.tasks.size)
        assertEquals(1, detail.notes.size)
        assertEquals(1, detail.bookmarks.size)
        assertEquals(1, detail.qas.size)
        assertEquals(1, detail.segments.size)
    }

    @Test
    fun companionSync_parsesServerCentricVaultFilesReaderLinkedFilesAndAgentPrompt() {
        val syncJson = """
            {
              "agent":{"state":0},
              "workflows":[],
              "iot":{"enabled":false,"devices":[]},
              "profiles":[{"name":"Polat","role":"owner","lang":"tr","voice":"M1","samples":5,"agentPrompt":"Be crisp and assume C17 Linux context."}],
              "activeSpeaker":"Polat",
              "settings":{"lang":"tr","vaultEncryptDefault":true},
              "vaultOverview":"",
              "vaultFiles":[
                {"file_id":"vf_1","scope":"private","rel_path":"specs/arch.md","title":"arch.md","mime":"text/markdown","size_bytes":2048,"encrypted":false,"index_state":1,"section_count":4,"link_count":1}
              ],
              "vaultTrash":[
                {"file_id":"vf_old","scope":"shared","rel_path":"old.txt","title":"old.txt","mime":"text/plain","size_bytes":512,"encrypted":false,"index_state":1,"deleted_at":1798570000}
              ]
            }
        """.trimIndent()

        val bundle = dev.rosie.android.data.CompanionSyncParser.parse(syncJson)!!
        assertEquals(1, bundle.profiles.size)
        assertEquals("Be crisp and assume C17 Linux context.", bundle.profiles[0].agentPrompt)
        assertTrue(bundle.settings.vaultEncryptDefault)
        assertEquals(1, bundle.vaultFiles.size)
        assertEquals("vf_1", bundle.vaultFiles[0].fileId)
        assertEquals("Indexed", bundle.vaultFiles[0].statusLabel())
        assertEquals("2.0 KB", bundle.vaultFiles[0].formattedSize())
        assertEquals(1, bundle.vaultTrash.size)
        assertTrue(bundle.vaultTrash[0].isTrashed)

        val readerJson = """
            {"file_id":"vf_1","title":"arch.md","rel_path":"specs/arch.md","mime":"text/markdown","scope":"private",
             "size_bytes":2048,"encrypted":false,"index_state":1,"markdown":"# Core\nHello",
             "sections":[{"id":11,"parent_ord":-1,"ord":0,"level":1,"page":1,"chars":120,"title":"Core"}],
             "links":[{"kind":"meeting","id":"2026-12-29_10-00-00","relation":"references"}]}
        """.trimIndent()
        val reader = dev.rosie.android.data.CompanionSyncParser.parseVaultReader(readerJson)!!
        assertEquals("vf_1", reader.fileId)
        assertEquals(1, reader.sections.size)
        assertEquals("Core", reader.sections[0].title)
        assertEquals(1, reader.links.size)
        assertEquals("2026-12-29_10-00-00", reader.links[0].id)

        val secText = dev.rosie.android.data.CompanionSyncParser.parseVaultSectionText("""{"ok":true,"text":"Section body"}""")
        assertEquals("Section body", secText)

        val detailWithLinks = dev.rosie.android.data.CompanionSyncParser.parseMeetingDetail(
            """{"ok":true,"id":"m1","title":"Standup","summaryMd":"","tasks":[],"notes":[],"bookmarks":[],"qas":[],"segments":[],
                "linkedFiles":[{"file_id":"vf_1","title":"arch.md","rel_path":"specs/arch.md","mime":"text/markdown","size_bytes":2048,"index_state":1}]}""",
        )!!
        assertEquals(1, detailWithLinks.linkedFiles.size)
        assertEquals("vf_1", detailWithLinks.linkedFiles[0].fileId)

        val dbBundleJson = """
            {
              "agent":{"state":0},
              "workflows":[],
              "iot":{"enabled":false,"devices":[]},
              "profiles":[],
              "activeSpeaker":"Polat",
              "settings":{"lang":"en"},
              "vaultOverview":"",
              "dbStats":{"schemaVersion":3,"healthy":true,"vaultFiles":5,"meetings":3,"openTasks":2,"chatSessions":4,"chatMessages":22,"memoryFacts":7,"kgEdges":6,"historyEntries":19,"speakerProfiles":2,"iotDevices":4,"workflowRuns":8},
              "memories":[{"id":12,"scope":"private","category":"preference","key":"editor","value":"Neovim C17","pinned":true,"updated_s":1798570000}],
              "kgEdges":[{"id":41,"src_kind":"person","src":"Polat","rel":"uses","dst_kind":"tool","dst":"Arch Linux","source_kind":"chat","source_id":"s1","confidence":0.85,"updated_s":1798570001}],
              "episodes":[{"id":7,"source_kind":"meeting","source_id":"m1","summary":"Meeting 'SQLite Kickoff': Move all stores","created_s":1798570002}]
            }
        """.trimIndent()
        val dbBundle = dev.rosie.android.data.CompanionSyncParser.parse(dbBundleJson)!!
        assertEquals(3, dbBundle.dbStats.schemaVersion)
        assertTrue(dbBundle.dbStats.healthy)
        assertEquals(5, dbBundle.dbStats.vaultFiles)
        assertEquals(7, dbBundle.dbStats.memoryFacts)
        assertEquals(1, dbBundle.memories.size)
        assertEquals("Neovim C17", dbBundle.memories[0].value)
        assertEquals(1, dbBundle.kgEdges.size)
        assertEquals("uses", dbBundle.kgEdges[0].rel)
        assertEquals("Arch Linux", dbBundle.kgEdges[0].dst)
        assertEquals(1, dbBundle.episodes.size)
        assertEquals("meeting", dbBundle.episodes[0].sourceKind)

        val uHits = dev.rosie.android.data.CompanionSyncParser.parseUnifiedSearch(
            """{"ok":true,"hits":[{"kind":"meeting","id":"m1","title":"SQLite Kickoff","snippet":"Move all stores","scope":"private","ts":1700000000},{"kind":"memory","id":"12","title":"editor","snippet":"Neovim C17","scope":"private","ts":1700000001}]}""",
        )
        assertEquals(2, uHits.size)
        assertEquals("meeting", uHits[0].kind)
        assertEquals("memory", uHits[1].kind)
    }
}
