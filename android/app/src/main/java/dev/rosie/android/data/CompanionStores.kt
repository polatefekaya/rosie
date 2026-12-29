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

data class CompanionSyncBundle(
    val agentSnap: VwpProtocol.AgentSnapMsg,
    val workflows: List<WorkflowStore.WorkflowItem>,
    val iotBridge: SmartHomeStore.BridgeConfig,
    val iotDevices: List<SmartHomeStore.Device>,
    val profiles: List<VoiceProfileStore.VoiceProfile>,
    val activeSpeaker: String,
    val settings: ServerSettingsSnap,
    val vaultOverview: String,
    val modelRegistry: ModelRegistrySnap = ModelRegistrySnap(),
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

        return CompanionSyncBundle(
            agentSnap = agentSnap,
            workflows = workflows,
            iotBridge = bridge,
            iotDevices = devices,
            profiles = profiles,
            activeSpeaker = RosieJson.str(root, "activeSpeaker"),
            settings = settings,
            vaultOverview = RosieJson.str(root, "vaultOverview"),
            modelRegistry = modelRegistry,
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
