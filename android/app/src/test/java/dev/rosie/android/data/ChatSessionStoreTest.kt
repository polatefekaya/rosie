package dev.rosie.android.data

import dev.rosie.android.net.VwpProtocol
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test

class ChatSessionStoreTest {

    @Test
    fun multiWindowCreateSwitchRenameDeleteAndPersist() {
        val backing = InMemoryBacking()
        val store = ChatSessionStore(backing)
        val first = store.activeWindow()
        assertEquals("Rosie", first.title)

        // Appending first user message auto-titles default window
        store.appendMessage(ChatSessionStore.Role.USER, "Plan my studio desk setup")
        store.appendMessage(ChatSessionStore.Role.ASSISTANT, "<think>internal</think>**Sure**, let's organize `desk`.")
        assertEquals("Plan my studio desk setup", store.activeWindow().title)
        assertEquals("Sure, let's organize desk.", store.activeWindow().messages[1].text)

        // Create second window & rename
        val second = store.createWindow("Work")
        assertEquals(2, store.listWindows().size)
        assertEquals(second.id, store.activeWindow().id)
        assertTrue(store.renameWindow(second.id, "Architecture"))
        assertEquals("Architecture", store.activeWindow().title)

        // Create incognito window — MUST NOT persist to backing
        val incog = store.createWindow("Secret", incognito = true)
        store.appendMessage(ChatSessionStore.Role.USER, "Private thought")
        assertEquals(3, store.listWindows().size)

        // Reload fresh instance from same backing
        val reloaded = ChatSessionStore(backing)
        assertEquals(2, reloaded.listWindows().size)
        assertFalse(reloaded.listWindows().any { it.id == incog.id })

        // Deleting all windows always recreates a clean default window
        for (w in reloaded.listWindows()) reloaded.deleteWindow(w.id)
        assertEquals(1, reloaded.listWindows().size)
    }

    @Test
    fun vaultParserAndCompanionStoresWorkCleanly() {
        val docs = VaultCacheStore.parseVaultResults(
            "[owner/notes/road.md] Launch timeline ready.\nNext step is QA.\n\n[everyone/wifi.txt] Guest SSID: Studio5G"
        )
        assertEquals(2, docs.size)
        assertEquals("road.md", docs[0].title)
        assertEquals("Private", docs[0].scope)
        assertEquals("wifi.txt", docs[1].title)
        assertEquals("Shared", docs[1].scope)

        val smartHome = SmartHomeStore(InMemoryBacking())
        val initial = smartHome.list().first()
        val toggled = smartHome.toggleDevice(initial.id)!!
        assertEquals(!initial.isOn, toggled.first.isOn)
        assertTrue(toggled.second.contains(initial.name))

        val profiles = VoiceProfileStore(InMemoryBacking())
        profiles.updateActiveSpeaker(VwpProtocol.SpeakerCtxMsg("Polat", VwpProtocol.ROLE_OWNER, VwpProtocol.HALO_OWNER, false, "tr"))
        assertEquals("Polat", profiles.activeSpeaker.speakerName)
        assertTrue(profiles.list().any { it.name == "Polat" })

        val workflows = WorkflowStore(InMemoryBacking())
        val added = workflows.upsert(WorkflowStore.WorkflowItem("", "Night Shutdown", "good night", "Lock door and turn off lights"))
        assertTrue(workflows.buildGoal(added, dryRun = true).startsWith("Dry run workflow"))
    }
}
