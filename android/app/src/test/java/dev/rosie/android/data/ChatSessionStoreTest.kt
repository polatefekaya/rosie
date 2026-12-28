package dev.rosie.android.data

import dev.rosie.android.net.VwpProtocol
import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNotNull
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
    fun storesHaveZeroFakeHardcodedSeedDataBeforeServerSync() {
        // Strict real-data invariant: no fake lamps, no fake Morning Brief, no fake You profile!
        val smartHome = SmartHomeStore(InMemoryBacking())
        assertTrue("SmartHomeStore must start empty with zero fake devices", smartHome.list().isEmpty())
        assertFalse(smartHome.hasSynced)

        val workflows = WorkflowStore(InMemoryBacking())
        assertTrue("WorkflowStore must start empty with zero fake workflows", workflows.list().isEmpty())
        assertFalse(workflows.hasSynced)

        val profiles = VoiceProfileStore(InMemoryBacking())
        assertTrue("VoiceProfileStore must start empty with zero fake profiles", profiles.list().isEmpty())
        assertFalse(profiles.hasSynced)
    }

    @Test
    fun companionSyncParserHydratesAllStoresFromRealServerJson() {
        val serverJson = """
            {
              "agent":{"state":1,"stateName":"running","step":2,"maxSteps":12,"channel":"bridge","statusLine":"Checking docs","promptText":"","lastNotice":"OK"},
              "workflows":[{"slug":"daily-digest","name":"Daily Digest","description":"Summarize vault","lane":"browser_bg","schedule":"daily 09:00","enabled":true,"stepsCount":4}],
              "iot":{
                "enabled":true,"mqttEnabled":true,"haEnabled":true,"mqttHost":"192.168.1.50","mqttPort":1883,"haUrl":"http://ha.local:8123","hasHaToken":true,"defaultRoom":"Office",
                "devices":[
                  {"id":"office_lamp","name":"Office Lamp","room":"Office","kind":"light","stateOn":true,"stateStr":"on","mqttTopic":"zigbee/office_lamp/set","haEntity":""},
                  {"id":"front_lock","name":"Front Lock","room":"Entry","kind":"lock","stateOn":false,"stateStr":"locked","mqttTopic":"","haEntity":"lock.front_door"}
                ]
              },
              "profiles":[
                {"name":"Polat","role":"owner","samples":20,"lang":"tr","voice":"F2","backend":"onnx"}
              ],
              "activeSpeaker":"Polat",
              "settings":{"lang":"en","secondaryLang":"tr","palette":"rose","ttsVoice":"F1","ttsSpeedX100":108,"incognito":false,"locked":false,"wakeEnabled":true},
              "vaultOverview":"[owner/neaslator-runbook.md] Emergency rollback checklist for neaslator."
            }
        """.trimIndent()

        val bundle = CompanionSyncParser.parse(serverJson)
        assertNotNull(bundle)
        bundle!!

        assertEquals(VwpProtocol.AGENT_RUNNING, bundle.agentSnap.state)
        assertEquals(2, bundle.agentSnap.step)
        assertEquals("Checking docs", bundle.agentSnap.statusLine)

        val wfStore = WorkflowStore(InMemoryBacking())
        wfStore.syncFromServer(bundle.workflows)
        assertTrue(wfStore.hasSynced)
        assertEquals(1, wfStore.list().size)
        assertEquals("daily-digest", wfStore.list()[0].id)
        assertEquals(4, wfStore.list()[0].stepsCount)

        val iotStore = SmartHomeStore(InMemoryBacking())
        iotStore.syncFromServer(bundle.iotBridge, bundle.iotDevices)
        assertTrue(iotStore.bridge.mqttEnabled && iotStore.bridge.haEnabled)
        assertEquals(2, iotStore.list().size)
        assertEquals(SmartHomeStore.Backend.MQTT, iotStore.list()[0].backend)
        assertEquals(SmartHomeStore.Backend.HA, iotStore.list()[1].backend)
        assertTrue(iotStore.list()[1].locked)

        val spkStore = VoiceProfileStore(InMemoryBacking())
        spkStore.syncFromServer(bundle.profiles, bundle.activeSpeaker)
        assertEquals(1, spkStore.list().size)
        assertEquals("Polat", spkStore.list()[0].name)
        assertEquals(VwpProtocol.ROLE_OWNER, spkStore.list()[0].role)
        assertEquals(20, spkStore.list()[0].enrolledSamples)
        assertEquals("Polat", spkStore.activeSpeaker.speakerName)

        val docs = VaultCacheStore.parseVaultResults(bundle.vaultOverview)
        assertEquals(1, docs.size)
        assertEquals("neaslator-runbook.md", docs[0].title)
        assertEquals("Private", docs[0].scope)
    }

    @Test
    fun silenceVadDetectsSpeechOnsetAndAutoStopsCleanly() {
        val vad = VoiceSilenceVad(silenceStopMs = 1200L, speechOnsetMs = 120L, maxTurnMs = 30_000L)

        // 600 ms of quiet ambient room noise -> must NOT fire speech or auto-stop
        for (i in 0 until 20) {
            assertFalse(vad.feedRms(0.006, 30L))
        }
        assertFalse(vad.speechDetected)

        // 300 ms of clear speech -> detects onset, does NOT stop yet
        for (i in 0 until 10) {
            assertFalse(vad.feedRms(0.085, 30L))
        }
        assertTrue(vad.speechDetected)

        // 900 ms brief natural breath pause -> still listening
        for (i in 0 until 30) {
            assertFalse(vad.feedRms(0.005, 30L))
        }

        // User speaks another word -> resets silence timer
        assertFalse(vad.feedRms(0.075, 60L))

        // Trailing silence reaches 1200 ms -> fires auto-stop!
        var triggered = false
        for (i in 0 until 45) {
            if (vad.feedRms(0.004, 30L)) {
                triggered = true
                break
            }
        }
        assertTrue("VAD must auto-stop after 1200 ms of trailing silence", triggered)
    }

    @Test
    fun vaultParserHandlesMultiBlockAndEmptyResponses() {
        assertTrue(VaultCacheStore.parseVaultResults("No matching documents in your Drop-Vault.").isEmpty())
        val docs = VaultCacheStore.parseVaultResults(
            "[owner/notes/road.md] Launch timeline ready.\nNext step is QA.\n\n[everyone/wifi.txt] Guest SSID: Studio5G"
        )
        assertEquals(2, docs.size)
        assertEquals("road.md", docs[0].title)
        assertEquals("Private", docs[0].scope)
        assertEquals("wifi.txt", docs[1].title)
        assertEquals("Shared", docs[1].scope)
    }
}
