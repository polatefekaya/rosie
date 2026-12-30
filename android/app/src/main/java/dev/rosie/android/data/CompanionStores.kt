package dev.rosie.android.data

import dev.rosie.android.net.VwpProtocol
import kotlin.math.max
import kotlin.math.sqrt

/**
 * Pure-JVM, zero-dependency, real-data companion stores synchronized live with desktop Rosie
 * via `VWP_MSG_VAULT_QUERY("@sync:all")` and `@op:*` mutations.
 *
 * Invariant: ZERO fake or hardcoded seed items exist anywhere here. When the desktop has zero
 * smart home devices or zero workflows, the stores honestly stay empty until real items exist.
 */

// ==================== Pure-JVM Minimal JSON Reader (Unit-Testable Without Android) ====================

object RosieJson {

    fun parseObject(src: String): Map<String, Any?>? {
        val p = Parser(src)
        p.skipWs()
        return p.readObject()
    }

    fun str(obj: Map<String, Any?>?, key: String, fallback: String = ""): String =
        (obj?.get(key) as? String) ?: fallback

    fun bool(obj: Map<String, Any?>?, key: String, fallback: Boolean = false): Boolean =
        (obj?.get(key) as? Boolean) ?: fallback

    fun int(obj: Map<String, Any?>?, key: String, fallback: Int = 0): Int =
        (obj?.get(key) as? Number)?.toInt() ?: fallback

    fun long(obj: Map<String, Any?>?, key: String, fallback: Long = 0L): Long =
        (obj?.get(key) as? Number)?.toLong() ?: fallback

    @Suppress("UNCHECKED_CAST")
    fun obj(obj: Map<String, Any?>?, key: String): Map<String, Any?>? =
        obj?.get(key) as? Map<String, Any?>

    @Suppress("UNCHECKED_CAST")
    fun arr(obj: Map<String, Any?>?, key: String): List<Map<String, Any?>> {
        val list = obj?.get(key) as? List<*> ?: return emptyList()
        return list.mapNotNull { it as? Map<String, Any?> }
    }

    private class Parser(private val s: String) {
        var pos = 0

        fun skipWs() {
            while (pos < s.length && s[pos].isWhitespace()) pos++
        }

        fun readValue(): Any? {
            skipWs()
            if (pos >= s.length) return null
            return when (s[pos]) {
                '{' -> readObject()
                '[' -> readArray()
                '"' -> readString()
                't' -> if (s.startsWith("true", pos)) { pos += 4; true } else null
                'f' -> if (s.startsWith("false", pos)) { pos += 5; false } else null
                'n' -> if (s.startsWith("null", pos)) { pos += 4; null } else null
                else -> readNumber()
            }
        }

        fun readObject(): Map<String, Any?>? {
            skipWs()
            if (pos >= s.length || s[pos] != '{') return null
            pos++
            val map = LinkedHashMap<String, Any?>()
            skipWs()
            if (pos < s.length && s[pos] == '}') {
                pos++
                return map
            }
            while (pos < s.length) {
                skipWs()
                val k = readString() ?: break
                skipWs()
                if (pos >= s.length || s[pos] != ':') break
                pos++
                val v = readValue()
                map[k] = v
                skipWs()
                if (pos < s.length && s[pos] == ',') {
                    pos++
                } else if (pos < s.length && s[pos] == '}') {
                    pos++
                    return map
                } else {
                    break
                }
            }
            return map
        }

        private fun readArray(): List<Any?>? {
            skipWs()
            if (pos >= s.length || s[pos] != '[') return null
            pos++
            val list = ArrayList<Any?>()
            skipWs()
            if (pos < s.length && s[pos] == ']') {
                pos++
                return list
            }
            while (pos < s.length) {
                list.add(readValue())
                skipWs()
                if (pos < s.length && s[pos] == ',') {
                    pos++
                } else if (pos < s.length && s[pos] == ']') {
                    pos++
                    return list
                } else {
                    break
                }
            }
            return list
        }

        private fun readString(): String? {
            skipWs()
            if (pos >= s.length || s[pos] != '"') return null
            pos++
            val sb = StringBuilder()
            while (pos < s.length) {
                val c = s[pos++]
                if (c == '"') return sb.toString()
                if (c == '\\' && pos < s.length) {
                    when (val esc = s[pos++]) {
                        '"' -> sb.append('"')
                        '\\' -> sb.append('\\')
                        '/' -> sb.append('/')
                        'b' -> sb.append('\b')
                        'f' -> sb.append('\u000C')
                        'n' -> sb.append('\n')
                        'r' -> sb.append('\r')
                        't' -> sb.append('\t')
                        'u' -> if (pos + 4 <= s.length) {
                            val hex = s.substring(pos, pos + 4)
                            pos += 4
                            hex.toIntOrNull(16)?.let { sb.append(it.toChar()) }
                        }
                        else -> sb.append(esc)
                    }
                } else {
                    sb.append(c)
                }
            }
            return sb.toString()
        }

        private fun readNumber(): Number? {
            val start = pos
            if (pos < s.length && s[pos] == '-') pos++
            while (pos < s.length && (s[pos].isDigit() || s[pos] == '.' || s[pos] == 'e' || s[pos] == 'E' || s[pos] == '+' || s[pos] == '-')) {
                if ((s[pos] == '+' || s[pos] == '-') && pos > start && s[pos - 1] != 'e' && s[pos - 1] != 'E') break
                pos++
            }
            val raw = s.substring(start, pos)
            if (raw.isEmpty()) return null
            return if (raw.contains('.') || raw.contains('e', true)) raw.toDoubleOrNull() else raw.toLongOrNull()
        }
    }
}

// ==================== Hands-Free Silence Auto-Send VAD ====================

/**
 * Pure-JVM energy-gated speech endpoint detector for hands-free voice chat.
 *
 * Tracks ambient mic noise floor, detects speech onset (`>= 140 ms` above threshold), and fires
 * `AUTO_STOP` once trailing silence reaches `silenceStopMs` (~1250 ms) or the hard safety cap.
 */
class VoiceSilenceVad(
    private val silenceStopMs: Long = 1250L,
    private val speechOnsetMs: Long = 140L,
    private val maxTurnMs: Long = 45_000L,
) {
    private var noiseFloor = 0.008
    private var speechMs = 0L
    private var silenceMs = 0L
    private var totalMs = 0L
    var speechDetected: Boolean = false
        private set

    fun reset() {
        noiseFloor = 0.008
        speechMs = 0L
        silenceMs = 0L
        totalMs = 0L
        speechDetected = false
    }

    /** Feed one PCM16 chunk; returns true when the turn should automatically finish & send. */
    fun feed(samples: ShortArray, count: Int, sampleRate: Int = 16000): Boolean {
        if (count <= 0 || sampleRate <= 0) return false
        var sumSq = 0.0
        for (i in 0 until count) {
            val f = samples[i] / 32768.0
            sumSq += f * f
        }
        val rms = sqrt(sumSq / count)
        val chunkMs = ((count * 1000L) / sampleRate).coerceAtLeast(1L)
        return feedRms(rms, chunkMs)
    }

    fun feedRms(rms: Double, chunkMs: Long): Boolean {
        totalMs += chunkMs
        if (totalMs >= maxTurnMs) return true

        val onsetThresh = max(0.020, noiseFloor * 2.6)
        val holdThresh = max(0.015, noiseFloor * 1.9)

        if (!speechDetected) {
            if (rms >= onsetThresh) {
                speechMs += chunkMs
                if (speechMs >= speechOnsetMs) {
                    speechDetected = true
                    silenceMs = 0L
                }
            } else {
                speechMs = (speechMs - chunkMs / 2L).coerceAtLeast(0L)
                // Adapt ambient noise floor slowly while waiting for user to begin speaking
                noiseFloor = (noiseFloor * 0.92 + rms * 0.08).coerceIn(0.003, 0.035)
            }
            return false
        }

        if (rms >= holdThresh) {
            silenceMs = 0L
            return false
        }
        silenceMs += chunkMs
        return silenceMs >= silenceStopMs
    }
}

// ==================== Real Server Settings Snapshot ====================

data class ServerSettingsSnap(
    val lang: String = "en",
    val secondaryLang: String = "tr",
    val palette: String = "rose",
    val ttsVoice: String = "F1",
    val ttsSpeedX100: Int = 108,
    val incognito: Boolean = false,
    val locked: Boolean = false,
    val wakeEnabled: Boolean = true,
    val vaultEncryptDefault: Boolean = false,
)

// ==================== Real Desktop-Synced Workflows Store ====================

class WorkflowStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    data class WorkflowItem(
        val id: String,
        val name: String,
        val description: String,
        val lane: String = "browser_bg",
        val schedule: String = "",
        val enabled: Boolean = true,
        val stepsCount: Int = 0,
        val lastStatus: String = "",
    )

    private val items = ArrayList<WorkflowItem>()
    var hasSynced: Boolean = false
        private set

    fun list(): List<WorkflowItem> = items.toList()

    fun syncFromServer(list: List<WorkflowItem>) {
        items.clear()
        items.addAll(list)
        hasSynced = true
    }

    fun markStatus(id: String, status: String) {
        val idx = items.indexOfFirst { it.id == id }
        if (idx >= 0) items[idx] = items[idx].copy(lastStatus = status)
    }

    fun clearCache() {
        items.clear()
        hasSynced = false
        backing.putString("rosie_workflows_v1", "")
    }
}

// ==================== Real Desktop-Synced Smart Home Store ====================

class SmartHomeStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    enum class Backend(val badge: String) { MQTT("MQTT"), HA("Home Assistant") }
    enum class Kind(val label: String) {
        LIGHT("Light"),
        SWITCH("Switch"),
        LOCK("Lock"),
        CLIMATE("Climate"),
        MEDIA("Media"),
        ALARM("Alarm"),
        SENSOR("Sensor");

        companion object {
            fun fromServer(raw: String): Kind = when (raw.lowercase()) {
                "light" -> LIGHT
                "switch" -> SWITCH
                "lock" -> LOCK
                "climate" -> CLIMATE
                "media" -> MEDIA
                "alarm" -> ALARM
                "sensor" -> SENSOR
                else -> SWITCH
            }
        }
    }

    data class BridgeConfig(
        val enabled: Boolean = false,
        val mqttEnabled: Boolean = false,
        val haEnabled: Boolean = false,
        val mqttHost: String = "",
        val mqttPort: Int = 1883,
        val haUrl: String = "",
        val hasHaToken: Boolean = false,
        val defaultRoom: String = "",
    )

    data class Device(
        val id: String,
        val name: String,
        val room: String,
        val kind: Kind,
        val backend: Backend,
        val isOn: Boolean = false,
        val locked: Boolean = true,
        val detail: String = "",
        val mqttTopic: String = "",
        val haEntity: String = "",
    )

    private val devices = ArrayList<Device>()
    var bridge: BridgeConfig = BridgeConfig()
        private set
    var hasSynced: Boolean = false
        private set

    fun list(): List<Device> = devices.toList()

    fun rooms(): List<String> = devices.map { it.room.ifBlank { "Home" } }.distinct()

    fun syncFromServer(cfg: BridgeConfig, list: List<Device>) {
        bridge = cfg
        devices.clear()
        devices.addAll(list)
        hasSynced = true
    }

    fun clearCache() {
        devices.clear()
        bridge = BridgeConfig()
        hasSynced = false
        backing.putString("rosie_smarthome_v1", "")
    }
}

// ==================== Real Desktop-Synced Voice Profiles Store ====================

class VoiceProfileStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    data class VoiceProfile(
        val id: String,
        val name: String,
        val role: Int = VwpProtocol.ROLE_TRUSTED,
        val lang: String = "en",
        val voiceStyle: String = "F1",
        val enrolledSamples: Int = 0,
        val backend: String = "",
        val agentPrompt: String = "",
    )

    private val profiles = ArrayList<VoiceProfile>()
    var hasSynced: Boolean = false
        private set

    var activeSpeaker: VwpProtocol.SpeakerCtxMsg = VwpProtocol.SpeakerCtxMsg(
        speakerName = "",
        role = VwpProtocol.ROLE_SANDBOX,
        halo = VwpProtocol.HALO_LOCKED,
        isCoSpeaker = false,
        lang = "en",
    )
        private set

    fun list(): List<VoiceProfile> = profiles.toList()

    fun syncFromServer(list: List<VoiceProfile>, activeName: String) {
        profiles.clear()
        profiles.addAll(list)
        hasSynced = true
        if (activeName.isNotBlank()) {
            val matched = list.firstOrNull { it.name.equals(activeName, ignoreCase = true) }
            val role = matched?.role ?: activeSpeaker.role
            val halo = when (role) {
                VwpProtocol.ROLE_OWNER -> VwpProtocol.HALO_OWNER
                VwpProtocol.ROLE_TRUSTED -> VwpProtocol.HALO_TRUSTED
                else -> VwpProtocol.HALO_LOCKED
            }
            activeSpeaker = VwpProtocol.SpeakerCtxMsg(
                speakerName = matched?.name ?: activeName,
                role = role,
                halo = halo,
                isCoSpeaker = false,
                lang = matched?.lang ?: "en",
            )
        }
    }

    fun updateActiveSpeaker(ctx: VwpProtocol.SpeakerCtxMsg) {
        activeSpeaker = ctx
    }

    fun clearCache() {
        profiles.clear()
        hasSynced = false
        backing.putString("rosie_voice_profiles_v1", "")
    }
}

// ==================== Master Server Sync Payload Parser ====================

data class ModelProviderItem(
    val id: String,
    val name: String,
    val driver: String,
    val baseUrl: String,
    val apiKeyMasked: String,
    val hasApiKey: Boolean,
    val privacyZone: String,
    val allowVaultToCloud: Boolean,
    val builtin: Boolean,
)

data class ModelControlItem(
    val key: String,
    val label: String,
    val hint: String,
    val widget: Int, // 0=toggle, 1=enum, 2=float, 3=int, 4=text, 5=json
    val tier: Int,   // 0=basic, 1=advanced
    val value: String,
    val options: List<String>,
)

data class ModelSpecItem(
    val id: String,
    val displayName: String,
    val providerId: String,
    val modelId: String,
    val family: String,
    val effectiveCaps: Int,
    val thinkingMode: String,
    val probed: Boolean,
    val lastProbeOk: Boolean,
    val lastTtftMs: Int,
    val lastProbeNote: String,
    val builtin: Boolean,
    val controls: List<ModelControlItem>,
) {
    val hasVision: Boolean get() = (effectiveCaps and 1) != 0
    val hasThinking: Boolean get() = (effectiveCaps and 32) != 0
}

data class RoleBindingItem(
    val role: String,
    val primaryModelId: String,
    val fallbackIds: List<String>,
    val overrideThinking: Int,
)

data class ModelRegistrySnap(
    val providers: List<ModelProviderItem> = emptyList(),
    val models: List<ModelSpecItem> = emptyList(),
    val bindings: Map<String, RoleBindingItem> = emptyMap(),
)

// ==================== Full Meeting Assistant & Meeting Vault Models ====================

data class MeetingLiveSnap(
    val active: Boolean = false,
    val paused: Boolean = false,
    val summarizing: Boolean = false,
    val asking: Boolean = false,
    val bookmarking: Boolean = false,
    val captureMode: String = "dual",
    val subtitleMode: String = "off",
    val elapsedMs: Long = 0L,
    val segments: Int = 0,
    val notes: Int = 0,
    val bookmarks: Int = 0,
    val meetingId: String = "",
    val title: String = "",
    val subtitleText: String = "",
    val subtitleSpeaker: String = "",
    val lastTranscript: String = "",
    val lastQuestion: String = "",
    val lastAnswer: String = "",
    val flashMsg: String = "",
)

data class MeetingTemplateItem(
    val id: String,
    val label: String,
)

data class MeetingSummaryItem(
    val id: String,
    val title: String,
    val createdTs: Long,
    val durationMs: Long,
    val template: String,
    val segments: Int,
    val notes: Int,
    val bookmarks: Int,
    val openTasks: Int,
    val totalTasks: Int,
    val summaryPreview: String,
)

data class MeetingTaskItem(
    val meetingId: String,
    val meetingTitle: String,
    val actionIdx: Int,
    val owner: String,
    val text: String,
    val done: Boolean,
)

data class MeetingNoteItem(val offsetMs: Long, val text: String)
data class MeetingBookmarkItem(val offsetMs: Long, val caption: String)
data class MeetingQaItem(val offsetMs: Long, val question: String, val answer: String)
data class MeetingSegmentItem(val offsetMs: Long, val speaker: String, val text: String)

data class LinkedFileItem(
    val fileId: String,
    val title: String,
    val relPath: String,
    val mime: String,
    val sizeBytes: Long,
    val indexState: Int,
)

data class VaultFileItem(
    val fileId: String,
    val scope: String, // "private" | "shared"
    val relPath: String,
    val title: String,
    val mime: String,
    val sha256: String = "",
    val indexError: String = "",
    val sizeBytes: Long = 0L,
    val encrypted: Boolean = false,
    val indexState: Int = 0,
    val updatedS: Long = 0L,
    val deletedAt: Long = 0L,
    val sectionCount: Int = 0,
    val linkCount: Int = 0,
) {
    val isTrashed: Boolean get() = deletedAt > 0L
    val isPrivate: Boolean get() = !scope.equals("shared", ignoreCase = true)

    fun statusLabel(): String = when (indexState) {
        1 -> "Indexed"
        2 -> "Indexed · Semantic"
        3 -> "Indexed · Contextual"
        4 -> "Stored"
        5 -> "Needs retry"
        else -> "Indexing…"
    }

    fun formattedSize(): String = when {
        sizeBytes < 1024L -> "$sizeBytes B"
        sizeBytes < 1024L * 1024L -> String.format("%.1f KB", sizeBytes / 1024.0)
        else -> String.format("%.1f MB", sizeBytes / (1024.0 * 1024.0))
    }
}

data class VaultSectionItem(
    val id: Long,
    val parentOrd: Int,
    val ord: Int,
    val level: Int,
    val page: Int,
    val chars: Int,
    val title: String,
)

data class VaultLinkItem(
    val kind: String,
    val id: String,
    val relation: String,
)

data class VaultReaderSnap(
    val fileId: String,
    val title: String,
    val relPath: String,
    val mime: String,
    val scope: String,
    val sizeBytes: Long,
    val encrypted: Boolean,
    val indexState: Int,
    val markdown: String,
    val sections: List<VaultSectionItem>,
    val links: List<VaultLinkItem>,
)

data class DbStatsSnap(
    val schemaVersion: Int = 0,
    val healthy: Boolean = false,
    val vaultFiles: Int = 0,
    val vaultTrash: Int = 0,
    val meetings: Int = 0,
    val openTasks: Int = 0,
    val chatSessions: Int = 0,
    val chatMessages: Int = 0,
    val memoryFacts: Int = 0,
    val kgEdges: Int = 0,
    val historyEntries: Int = 0,
    val speakerProfiles: Int = 0,
    val iotDevices: Int = 0,
    val workflowRuns: Int = 0,
)

data class MemoryFactItem(
    val id: Long,
    val scope: String,
    val category: String,
    val key: String,
    val value: String,
    val pinned: Boolean = false,
    val updatedS: Long = 0L,
) {
    val isPrivate: Boolean get() = !scope.equals("shared", ignoreCase = true)
}

data class KgEdgeItem(
    val id: Long,
    val srcKind: String,
    val src: String,
    val rel: String,
    val dstKind: String,
    val dst: String,
    val sourceKind: String = "",
    val sourceId: String = "",
    val confidence: Float = 1f,
    val updatedS: Long = 0L,
)

data class MemoryEpisodeItem(
    val id: Long,
    val sourceKind: String,
    val sourceId: String,
    val summary: String,
    val createdS: Long = 0L,
)

data class UnifiedSearchHit(
    val kind: String, // "file" | "meeting" | "chat" | "memory" | "history"
    val id: String,
    val title: String,
    val snippet: String,
    val scope: String,
    val ts: Long = 0L,
)

data class MeetingDetailSnap(
    val id: String,
    val title: String,
    val createdTs: Long,
    val durationMs: Long,
    val template: String,
    val summaryMd: String,
    val tasks: List<MeetingTaskItem>,
    val notes: List<MeetingNoteItem>,
    val bookmarks: List<MeetingBookmarkItem>,
    val qas: List<MeetingQaItem>,
    val segments: List<MeetingSegmentItem>,
    val linkedFiles: List<LinkedFileItem> = emptyList(),
)

data class CompanionSyncBundle(
    val agentSnap: VwpProtocol.AgentSnapMsg,
    val workflows: List<WorkflowStore.WorkflowItem>,
    val iotBridge: SmartHomeStore.BridgeConfig,
    val iotDevices: List<SmartHomeStore.Device>,
    val profiles: List<VoiceProfileStore.VoiceProfile>,
    val activeSpeaker: String,
    val settings: ServerSettingsSnap,
    val vaultOverview: String,
    val vaultFiles: List<VaultFileItem> = emptyList(),
    val vaultTrash: List<VaultFileItem> = emptyList(),
    val dbStats: DbStatsSnap = DbStatsSnap(),
    val memories: List<MemoryFactItem> = emptyList(),
    val kgEdges: List<KgEdgeItem> = emptyList(),
    val episodes: List<MemoryEpisodeItem> = emptyList(),
    val modelRegistry: ModelRegistrySnap = ModelRegistrySnap(),
    val meetingLive: MeetingLiveSnap = MeetingLiveSnap(),
    val meetingTemplates: List<MeetingTemplateItem> = emptyList(),
    val meetings: List<MeetingSummaryItem> = emptyList(),
    val meetingTasks: List<MeetingTaskItem> = emptyList(),
)

object CompanionSyncParser {

    private fun parseRole(name: String): Int = when (name.lowercase()) {
        "owner" -> VwpProtocol.ROLE_OWNER
        "trusted" -> VwpProtocol.ROLE_TRUSTED
        "contact" -> VwpProtocol.ROLE_CONTACT
        else -> VwpProtocol.ROLE_SANDBOX
    }

    fun parse(json: String): CompanionSyncBundle? {
        val root = RosieJson.parseObject(json) ?: return null
        if (!root.containsKey("agent") && !root.containsKey("workflows") && !root.containsKey("iot")) {
            return null
        }

        val aObj = RosieJson.obj(root, "agent")
        val agentSnap = VwpProtocol.AgentSnapMsg(
            state = RosieJson.int(aObj, "state", VwpProtocol.AGENT_IDLE),
            phase = 0,
            step = RosieJson.int(aObj, "step", 0),
            maxSteps = RosieJson.int(aObj, "maxSteps", 0),
            channel = RosieJson.str(aObj, "channel"),
            statusLine = RosieJson.str(aObj, "statusLine"),
            promptText = RosieJson.str(aObj, "promptText"),
            lastNotice = RosieJson.str(aObj, "lastNotice"),
        )

        val workflows = RosieJson.arr(root, "workflows").map { w ->
            val slug = RosieJson.str(w, "slug")
            WorkflowStore.WorkflowItem(
                id = slug.ifBlank { RosieJson.str(w, "name") },
                name = RosieJson.str(w, "name").ifBlank { slug },
                description = RosieJson.str(w, "description"),
                lane = RosieJson.str(w, "lane", "browser_bg"),
                schedule = RosieJson.str(w, "schedule"),
                enabled = RosieJson.bool(w, "enabled", true),
                stepsCount = RosieJson.int(w, "stepsCount", 0),
            )
        }

        val iotObj = RosieJson.obj(root, "iot")
        val bridge = SmartHomeStore.BridgeConfig(
            enabled = RosieJson.bool(iotObj, "enabled", false),
            mqttEnabled = RosieJson.bool(iotObj, "mqttEnabled", false),
            haEnabled = RosieJson.bool(iotObj, "haEnabled", false),
            mqttHost = RosieJson.str(iotObj, "mqttHost"),
            mqttPort = RosieJson.int(iotObj, "mqttPort", 1883),
            haUrl = RosieJson.str(iotObj, "haUrl"),
            hasHaToken = RosieJson.bool(iotObj, "hasHaToken", false),
            defaultRoom = RosieJson.str(iotObj, "defaultRoom"),
        )
        val devices = RosieJson.arr(iotObj, "devices").map { d ->
            val kind = SmartHomeStore.Kind.fromServer(RosieJson.str(d, "kind", "switch"))
            val mqttTopic = RosieJson.str(d, "mqttTopic")
            val haEntity = RosieJson.str(d, "haEntity")
            val backend = if (mqttTopic.isNotBlank() && haEntity.isBlank()) {
                SmartHomeStore.Backend.MQTT
            } else {
                SmartHomeStore.Backend.HA
            }
            val stateOn = RosieJson.bool(d, "stateOn", false)
            val stateStr = RosieJson.str(d, "stateStr")
            SmartHomeStore.Device(
                id = RosieJson.str(d, "id"),
                name = RosieJson.str(d, "name"),
                room = RosieJson.str(d, "room", "Home").ifBlank { "Home" },
                kind = kind,
                backend = backend,
                isOn = stateOn,
                locked = if (kind == SmartHomeStore.Kind.LOCK) !stateOn else true,
                detail = stateStr,
                mqttTopic = mqttTopic,
                haEntity = haEntity,
            )
        }

        val profiles = RosieJson.arr(root, "profiles").map { p ->
            val name = RosieJson.str(p, "name")
            VoiceProfileStore.VoiceProfile(
                id = name,
                name = name,
                role = parseRole(RosieJson.str(p, "role", "contact")),
                lang = RosieJson.str(p, "lang", "en").ifBlank { "en" },
                voiceStyle = RosieJson.str(p, "voice", "F1").ifBlank { "F1" },
                enrolledSamples = RosieJson.int(p, "samples", 0),
                backend = RosieJson.str(p, "backend"),
                agentPrompt = RosieJson.str(p, "agentPrompt"),
            )
        }

        val sObj = RosieJson.obj(root, "settings")
        val settings = ServerSettingsSnap(
            lang = RosieJson.str(sObj, "lang", "en").ifBlank { "en" },
            secondaryLang = RosieJson.str(sObj, "secondaryLang", "tr").ifBlank { "tr" },
            palette = RosieJson.str(sObj, "palette", "rose").ifBlank { "rose" },
            ttsVoice = RosieJson.str(sObj, "ttsVoice", "F1").ifBlank { "F1" },
            ttsSpeedX100 = RosieJson.int(sObj, "ttsSpeedX100", 108),
            incognito = RosieJson.bool(sObj, "incognito", false),
            locked = RosieJson.bool(sObj, "locked", false),
            wakeEnabled = RosieJson.bool(sObj, "wakeEnabled", true),
            vaultEncryptDefault = RosieJson.bool(sObj, "vaultEncryptDefault", false),
        )

        val mrObj = RosieJson.obj(root, "modelRegistry")
        val mrProviders = RosieJson.arr(mrObj, "providers").map { p ->
            ModelProviderItem(
                id = RosieJson.str(p, "id"),
                name = RosieJson.str(p, "name"),
                driver = RosieJson.str(p, "driver", "openai_compat"),
                baseUrl = RosieJson.str(p, "base_url"),
                apiKeyMasked = RosieJson.str(p, "api_key_masked"),
                hasApiKey = RosieJson.bool(p, "has_api_key", false),
                privacyZone = RosieJson.str(p, "privacy_zone", "cloud"),
                allowVaultToCloud = RosieJson.bool(p, "allow_vault_to_cloud", false),
                builtin = RosieJson.bool(p, "builtin", false),
            )
        }
        val mrModels = RosieJson.arr(mrObj, "models").map { m ->
            val ctrls = RosieJson.arr(m, "controls").map { c ->
                val optStr = RosieJson.str(c, "options")
                ModelControlItem(
                    key = RosieJson.str(c, "key"),
                    label = RosieJson.str(c, "label"),
                    hint = RosieJson.str(c, "hint"),
                    widget = RosieJson.int(c, "widget", 4),
                    tier = RosieJson.int(c, "tier", 0),
                    value = RosieJson.str(c, "value"),
                    options = if (optStr.isBlank()) emptyList() else optStr.split('|'),
                )
            }
            ModelSpecItem(
                id = RosieJson.str(m, "id"),
                displayName = RosieJson.str(m, "display_name"),
                providerId = RosieJson.str(m, "provider_id"),
                modelId = RosieJson.str(m, "model_id"),
                family = RosieJson.str(m, "family"),
                effectiveCaps = RosieJson.int(m, "effective_caps", 0),
                thinkingMode = RosieJson.str(m, "thinking_mode", "auto"),
                probed = RosieJson.bool(m, "probed", false),
                lastProbeOk = RosieJson.bool(m, "last_probe_ok", false),
                lastTtftMs = RosieJson.int(m, "last_ttft_ms", 0),
                lastProbeNote = RosieJson.str(m, "last_probe_note"),
                builtin = RosieJson.bool(m, "builtin", false),
                controls = ctrls,
            )
        }
        val bObj = RosieJson.obj(mrObj, "bindings")
        val mrBindings = LinkedHashMap<String, RoleBindingItem>()
        for (roleName in listOf("chat", "agent", "vision", "escalate", "dictation", "meeting")) {
            val rObj = RosieJson.obj(bObj, roleName) ?: continue
            val rawFb = (rObj["fallback_ids"] as? List<*>)?.mapNotNull { it as? String } ?: emptyList()
            mrBindings[roleName] = RoleBindingItem(
                role = roleName,
                primaryModelId = RosieJson.str(rObj, "primary_model_id"),
                fallbackIds = rawFb,
                overrideThinking = RosieJson.int(rObj, "override_thinking", -1),
            )
        }
        val modelRegistry = ModelRegistrySnap(mrProviders, mrModels, mrBindings)

        val mlObj = RosieJson.obj(root, "meetingLive")
        val meetingLive = MeetingLiveSnap(
            active = RosieJson.bool(mlObj, "active", false),
            paused = RosieJson.bool(mlObj, "paused", false),
            summarizing = RosieJson.bool(mlObj, "summarizing", false),
            asking = RosieJson.bool(mlObj, "asking", false),
            bookmarking = RosieJson.bool(mlObj, "bookmarking", false),
            captureMode = RosieJson.str(mlObj, "captureMode", "dual"),
            subtitleMode = RosieJson.str(mlObj, "subtitleMode", "off"),
            elapsedMs = RosieJson.long(mlObj, "elapsedMs", 0L),
            segments = RosieJson.int(mlObj, "segments", 0),
            notes = RosieJson.int(mlObj, "notes", 0),
            bookmarks = RosieJson.int(mlObj, "bookmarks", 0),
            meetingId = RosieJson.str(mlObj, "meetingId"),
            title = RosieJson.str(mlObj, "title"),
            subtitleText = RosieJson.str(mlObj, "subtitleText"),
            subtitleSpeaker = RosieJson.str(mlObj, "subtitleSpeaker"),
            lastTranscript = RosieJson.str(mlObj, "lastTranscript"),
            lastQuestion = RosieJson.str(mlObj, "lastQuestion"),
            lastAnswer = RosieJson.str(mlObj, "lastAnswer"),
            flashMsg = RosieJson.str(mlObj, "flashMsg"),
        )
        val meetingTemplates = RosieJson.arr(root, "meetingTemplates").map { t ->
            MeetingTemplateItem(
                id = RosieJson.str(t, "id"),
                label = RosieJson.str(t, "label").ifBlank { RosieJson.str(t, "id") },
            )
        }.filter { it.id.isNotBlank() }
        val meetings = RosieJson.arr(root, "meetings").map { m ->
            MeetingSummaryItem(
                id = RosieJson.str(m, "id"),
                title = RosieJson.str(m, "title").ifBlank { RosieJson.str(m, "id") },
                createdTs = RosieJson.long(m, "createdTs", 0L),
                durationMs = RosieJson.long(m, "durationMs", 0L),
                template = RosieJson.str(m, "template", "general"),
                segments = RosieJson.int(m, "segments", 0),
                notes = RosieJson.int(m, "notes", 0),
                bookmarks = RosieJson.int(m, "bookmarks", 0),
                openTasks = RosieJson.int(m, "openTasks", 0),
                totalTasks = RosieJson.int(m, "totalTasks", 0),
                summaryPreview = RosieJson.str(m, "summaryPreview"),
            )
        }.filter { it.id.isNotBlank() }
        val meetingTasks = RosieJson.arr(root, "meetingTasks").map { k ->
            MeetingTaskItem(
                meetingId = RosieJson.str(k, "meetingId"),
                meetingTitle = RosieJson.str(k, "meetingTitle"),
                actionIdx = RosieJson.int(k, "actionIdx", 0),
                owner = RosieJson.str(k, "owner"),
                text = RosieJson.str(k, "text"),
                done = RosieJson.bool(k, "done", false),
            )
        }.filter { it.text.isNotBlank() }

        val vaultFiles = parseVaultFileArray(root, "vaultFiles")
        val vaultTrash = parseVaultFileArray(root, "vaultTrash")
        val dbObj = RosieJson.obj(root, "dbStats")
        val dbStats = DbStatsSnap(
            schemaVersion = RosieJson.int(dbObj, "schemaVersion", 0),
            healthy = RosieJson.bool(dbObj, "healthy", false),
            vaultFiles = RosieJson.int(dbObj, "vaultFiles", vaultFiles.size),
            vaultTrash = RosieJson.int(dbObj, "vaultTrash", vaultTrash.size),
            meetings = RosieJson.int(dbObj, "meetings", meetings.size),
            openTasks = RosieJson.int(dbObj, "openTasks", 0),
            chatSessions = RosieJson.int(dbObj, "chatSessions", 0),
            chatMessages = RosieJson.int(dbObj, "chatMessages", 0),
            memoryFacts = RosieJson.int(dbObj, "memoryFacts", 0),
            kgEdges = RosieJson.int(dbObj, "kgEdges", 0),
            historyEntries = RosieJson.int(dbObj, "historyEntries", 0),
            speakerProfiles = RosieJson.int(dbObj, "speakerProfiles", profiles.size),
            iotDevices = RosieJson.int(dbObj, "iotDevices", devices.size),
            workflowRuns = RosieJson.int(dbObj, "workflowRuns", 0),
        )
        val memories = RosieJson.arr(root, "memories").map { m ->
            MemoryFactItem(
                id = RosieJson.long(m, "id", 0L),
                scope = RosieJson.str(m, "scope", "private"),
                category = RosieJson.str(m, "category", "fact"),
                key = RosieJson.str(m, "key"),
                value = RosieJson.str(m, "value"),
                pinned = RosieJson.bool(m, "pinned", false),
                updatedS = RosieJson.long(m, "updated_s", 0L),
            )
        }.filter { it.value.isNotBlank() }
        val kgEdges = RosieJson.arr(root, "kgEdges").map { e ->
            KgEdgeItem(
                id = RosieJson.long(e, "id", 0L),
                srcKind = RosieJson.str(e, "src_kind", "entity"),
                src = RosieJson.str(e, "src"),
                rel = RosieJson.str(e, "rel"),
                dstKind = RosieJson.str(e, "dst_kind", "entity"),
                dst = RosieJson.str(e, "dst"),
                sourceKind = RosieJson.str(e, "source_kind"),
                sourceId = RosieJson.str(e, "source_id"),
                confidence = ((e["confidence"] as? Number)?.toFloat()) ?: 1f,
                updatedS = RosieJson.long(e, "updated_s", 0L),
            )
        }.filter { it.src.isNotBlank() && it.dst.isNotBlank() }
        val episodes = RosieJson.arr(root, "episodes").map { ep ->
            MemoryEpisodeItem(
                id = RosieJson.long(ep, "id", 0L),
                sourceKind = RosieJson.str(ep, "source_kind"),
                sourceId = RosieJson.str(ep, "source_id"),
                summary = RosieJson.str(ep, "summary"),
                createdS = RosieJson.long(ep, "created_s", 0L),
            )
        }.filter { it.summary.isNotBlank() }

        return CompanionSyncBundle(
            agentSnap = agentSnap,
            workflows = workflows,
            iotBridge = bridge,
            iotDevices = devices,
            profiles = profiles,
            activeSpeaker = RosieJson.str(root, "activeSpeaker"),
            settings = settings,
            vaultOverview = RosieJson.str(root, "vaultOverview"),
            vaultFiles = vaultFiles,
            vaultTrash = vaultTrash,
            dbStats = dbStats,
            memories = memories,
            kgEdges = kgEdges,
            episodes = episodes,
            modelRegistry = modelRegistry,
            meetingLive = meetingLive,
            meetingTemplates = meetingTemplates,
            meetings = meetings,
            meetingTasks = meetingTasks,
        )
    }

    fun parseUnifiedSearch(json: String): List<UnifiedSearchHit> {
        val root = RosieJson.parseObject(json) ?: return emptyList()
        return RosieJson.arr(root, "hits").map { h ->
            UnifiedSearchHit(
                kind = RosieJson.str(h, "kind"),
                id = RosieJson.str(h, "id"),
                title = RosieJson.str(h, "title"),
                snippet = RosieJson.str(h, "snippet"),
                scope = RosieJson.str(h, "scope", "private"),
                ts = RosieJson.long(h, "ts", 0L),
            )
        }.filter { it.kind.isNotBlank() && it.id.isNotBlank() }
    }

    private fun parseVaultFileArray(root: Map<String, Any?>, key: String): List<VaultFileItem> =
        RosieJson.arr(root, key).map { f ->
            VaultFileItem(
                fileId = RosieJson.str(f, "file_id"),
                scope = RosieJson.str(f, "scope", "private"),
                relPath = RosieJson.str(f, "rel_path"),
                title = RosieJson.str(f, "title").ifBlank { RosieJson.str(f, "rel_path") },
                mime = RosieJson.str(f, "mime", "application/octet-stream"),
                sha256 = RosieJson.str(f, "sha256"),
                indexError = RosieJson.str(f, "index_error"),
                sizeBytes = RosieJson.long(f, "size_bytes", 0L),
                encrypted = RosieJson.bool(f, "encrypted", false),
                indexState = RosieJson.int(f, "index_state", 0),
                updatedS = RosieJson.long(f, "updated_s", 0L),
                deletedAt = RosieJson.long(f, "deleted_at", 0L),
                sectionCount = RosieJson.int(f, "section_count", 0),
                linkCount = RosieJson.int(f, "link_count", 0),
            )
        }.filter { it.fileId.isNotBlank() }

    fun parseVaultReader(json: String): VaultReaderSnap? {
        val root = RosieJson.parseObject(json) ?: return null
        val fileId = RosieJson.str(root, "file_id")
        if (fileId.isBlank()) return null
        val sections = RosieJson.arr(root, "sections").map { s ->
            VaultSectionItem(
                id = RosieJson.long(s, "id", 0L),
                parentOrd = RosieJson.int(s, "parent_ord", -1),
                ord = RosieJson.int(s, "ord", 0),
                level = RosieJson.int(s, "level", 1),
                page = RosieJson.int(s, "page", 0),
                chars = RosieJson.int(s, "chars", 0),
                title = RosieJson.str(s, "title"),
            )
        }
        val links = RosieJson.arr(root, "links").map { l ->
            VaultLinkItem(
                kind = RosieJson.str(l, "kind"),
                id = RosieJson.str(l, "id"),
                relation = RosieJson.str(l, "relation"),
            )
        }.filter { it.id.isNotBlank() }
        return VaultReaderSnap(
            fileId = fileId,
            title = RosieJson.str(root, "title").ifBlank { RosieJson.str(root, "rel_path") },
            relPath = RosieJson.str(root, "rel_path"),
            mime = RosieJson.str(root, "mime", "application/octet-stream"),
            scope = RosieJson.str(root, "scope", "private"),
            sizeBytes = RosieJson.long(root, "size_bytes", 0L),
            encrypted = RosieJson.bool(root, "encrypted", false),
            indexState = RosieJson.int(root, "index_state", 0),
            markdown = RosieJson.str(root, "markdown"),
            sections = sections,
            links = links,
        )
    }

    fun parseVaultSectionText(json: String): String? {
        val root = RosieJson.parseObject(json) ?: return null
        if (!RosieJson.bool(root, "ok", false)) return null
        return RosieJson.str(root, "text")
    }

    fun parseMeetingDetail(json: String): MeetingDetailSnap? {
        val root = RosieJson.parseObject(json) ?: return null
        if (!RosieJson.bool(root, "ok", false)) return null
        val id = RosieJson.str(root, "id")
        if (id.isBlank()) return null
        val title = RosieJson.str(root, "title").ifBlank { id }
        val tasks = RosieJson.arr(root, "tasks").map { k ->
            MeetingTaskItem(
                meetingId = id,
                meetingTitle = title,
                actionIdx = RosieJson.int(k, "actionIdx", 0),
                owner = RosieJson.str(k, "owner"),
                text = RosieJson.str(k, "text"),
                done = RosieJson.bool(k, "done", false),
            )
        }
        val notes = RosieJson.arr(root, "notes").map { n ->
            MeetingNoteItem(RosieJson.long(n, "offsetMs", 0L), RosieJson.str(n, "text"))
        }
        val bookmarks = RosieJson.arr(root, "bookmarks").map { b ->
            MeetingBookmarkItem(RosieJson.long(b, "offsetMs", 0L), RosieJson.str(b, "caption"))
        }
        val qas = RosieJson.arr(root, "qas").map { q ->
            MeetingQaItem(RosieJson.long(q, "offsetMs", 0L), RosieJson.str(q, "question"), RosieJson.str(q, "answer"))
        }
        val segments = RosieJson.arr(root, "segments").map { s ->
            MeetingSegmentItem(
                offsetMs = RosieJson.long(s, "offsetMs", 0L),
                speaker = RosieJson.str(s, "speaker", "Speaker"),
                text = RosieJson.str(s, "text"),
            )
        }
        val linkedFiles = RosieJson.arr(root, "linkedFiles").map { f ->
            LinkedFileItem(
                fileId = RosieJson.str(f, "file_id"),
                title = RosieJson.str(f, "title").ifBlank { RosieJson.str(f, "rel_path") },
                relPath = RosieJson.str(f, "rel_path"),
                mime = RosieJson.str(f, "mime", "application/octet-stream"),
                sizeBytes = RosieJson.long(f, "size_bytes", 0L),
                indexState = RosieJson.int(f, "index_state", 0),
            )
        }.filter { it.fileId.isNotBlank() }
        return MeetingDetailSnap(
            id = id,
            title = title,
            createdTs = RosieJson.long(root, "createdTs", 0L),
            durationMs = RosieJson.long(root, "durationMs", 0L),
            template = RosieJson.str(root, "template", "general"),
            summaryMd = RosieJson.str(root, "summaryMd"),
            tasks = tasks,
            notes = notes,
            bookmarks = bookmarks,
            qas = qas,
            segments = segments,
            linkedFiles = linkedFiles,
        )
    }
}

// ==================== Real Drop-Vault & History Cache Store ====================

class VaultCacheStore {
    data class VaultDoc(
        val title: String,
        val scope: String, // "Private" | "Shared"
        val path: String,
        val excerpt: String,
        val fullText: String,
    )

    var documents: List<VaultDoc> = emptyList()
        private set
    var history: List<VwpProtocol.HistItem> = emptyList()
        private set
    var lastQuery: String = ""
        private set

    fun updateVaultResults(query: String, rawResults: String): List<VaultDoc> {
        lastQuery = query
        documents = parseVaultResults(rawResults)
        return documents
    }

    fun updateHistory(items: List<VwpProtocol.HistItem>) {
        history = items
    }

    companion object {
        fun parseVaultResults(raw: String): List<VaultDoc> {
            val trimmed = raw.trim()
            if (trimmed.isEmpty() ||
                trimmed.startsWith("No matching documents", ignoreCase = true) ||
                trimmed.startsWith("Your Drop-Vault is empty", ignoreCase = true)
            ) {
                return emptyList()
            }

            // Support structured lines starting with "- " or "[path]" as well as blank-line blocks
            val blocks = if (trimmed.contains("\n\n")) {
                trimmed.split(Regex("\n\\s*\n")).filter { it.isNotBlank() }
            } else {
                val lines = trimmed.lines().filter { it.isNotBlank() }
                if (lines.count { it.trimStart().startsWith("- ") || it.trimStart().startsWith("[") } >= 2) {
                    lines.filter { it.trimStart().startsWith("- ") || it.trimStart().startsWith("[") }
                } else {
                    listOf(trimmed)
                }
            }

            val out = ArrayList<VaultDoc>(blocks.size)
            for ((idx, block) in blocks.withIndex()) {
                val lines = block.lines().map { it.trim().removePrefix("- ").trim() }.filter { it.isNotEmpty() }
                if (lines.isEmpty()) continue
                val first = lines.first()
                if (first.startsWith("PERSONAL_VAULT", ignoreCase = true) ||
                    first.startsWith("RETRIEVED_VAULT", ignoreCase = true) ||
                    first.startsWith("Available vault files", ignoreCase = true)
                ) {
                    if (lines.size == 1) continue
                }
                val scope = if (block.contains("everyone", ignoreCase = true) ||
                    block.contains("shared", ignoreCase = true)
                ) "Shared" else "Private"

                val title: String
                val path: String
                val body: String
                when {
                    first.startsWith("[") && first.contains("]") -> {
                        val end = first.indexOf(']')
                        path = first.substring(1, end).trim()
                        title = path.substringAfterLast('/').ifBlank { "Note ${idx + 1}" }
                        val restFirst = first.substring(end + 1).trim().removePrefix(":").trim()
                        body = (listOf(restFirst) + lines.drop(1)).filter { it.isNotBlank() }.joinToString("\n")
                    }
                    first.contains(':') && first.indexOf(':') in 3..72 -> {
                        val c = first.indexOf(':')
                        path = first.substring(0, c).trim()
                        title = path.substringAfterLast('/').ifBlank { "Note ${idx + 1}" }
                        val restFirst = first.substring(c + 1).trim()
                        body = (listOf(restFirst) + lines.drop(1)).filter { it.isNotBlank() }.joinToString("\n")
                    }
                    else -> {
                        path = ""
                        title = first.take(54)
                        body = lines.joinToString("\n")
                    }
                }
                val cleanBody = body.ifBlank { first }
                val excerpt = cleanBody.replace('\n', ' ').trim().let {
                    if (it.length > 150) it.take(147) + "…" else it
                }
                out.add(VaultDoc(title = title, scope = scope, path = path, excerpt = excerpt, fullText = cleanBody))
            }
            return out
        }
    }
}
