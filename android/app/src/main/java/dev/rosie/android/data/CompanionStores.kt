package dev.rosie.android.data

import dev.rosie.android.net.VwpProtocol

/**
 * Local + remote-synced Workflows manager for Agent Studio.
 * Commands execute through Rosie's VWP1.2 desktop server (`run` / `stop` / chat dispatch).
 */
class WorkflowStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    data class WorkflowItem(
        val id: String,
        val name: String,
        val trigger: String,
        val steps: String,
        val schedule: String = "Manual",
        val enabled: Boolean = true,
        val lastStatus: String = "Ready",
        val lastRunMs: Long = 0L,
    )

    private val items = ArrayList<WorkflowItem>()
    private var seq = 1L

    init {
        load()
        if (items.isEmpty()) {
            items.add(
                WorkflowItem(
                    id = "wf_morning",
                    name = "Morning Brief",
                    trigger = "Hey Rosie, morning brief",
                    steps = "Check calendar, summarize unread notes, turn on desk lamp",
                    schedule = "08:00 Daily",
                )
            )
            items.add(
                WorkflowItem(
                    id = "wf_focus",
                    name = "Deep Work",
                    trigger = "Start focus mode",
                    steps = "Pause media, dim studio lights, mute notifications",
                    schedule = "Manual",
                )
            )
            persist()
        }
    }

    fun list(): List<WorkflowItem> = items.toList()

    fun upsert(item: WorkflowItem): WorkflowItem {
        val resolved = if (item.id.isBlank()) {
            item.copy(id = "wf_${System.currentTimeMillis()}_${seq++}")
        } else {
            item
        }
        val idx = items.indexOfFirst { it.id == resolved.id }
        if (idx >= 0) items[idx] = resolved else items.add(0, resolved)
        persist()
        return resolved
    }

    fun delete(id: String) {
        items.removeAll { it.id == id }
        persist()
    }

    fun markStatus(id: String, status: String) {
        val idx = items.indexOfFirst { it.id == id }
        if (idx >= 0) {
            items[idx] = items[idx].copy(lastStatus = status, lastRunMs = System.currentTimeMillis())
            persist()
        }
    }

    fun buildGoal(item: WorkflowItem, dryRun: Boolean): String {
        val prefix = if (dryRun) "Dry run workflow" else "Run workflow"
        return "$prefix '${item.name}': ${item.steps}"
    }

    private fun persist() {
        val sb = StringBuilder()
        for (w in items) {
            sb.append(RecordCodec.esc(w.id)).append('|')
                .append(RecordCodec.esc(w.name)).append('|')
                .append(RecordCodec.esc(w.trigger)).append('|')
                .append(RecordCodec.esc(w.steps)).append('|')
                .append(RecordCodec.esc(w.schedule)).append('|')
                .append(if (w.enabled) "1" else "0").append('|')
                .append(RecordCodec.esc(w.lastStatus)).append('|')
                .append(w.lastRunMs).append('\n')
        }
        backing.putString(KEY, sb.toString())
    }

    private fun load() {
        val raw = backing.getString(KEY) ?: return
        items.clear()
        for (line in raw.split('\n')) {
            if (line.isBlank()) continue
            val p = line.split('|')
            if (p.size < 8) continue
            items.add(
                WorkflowItem(
                    id = RecordCodec.unesc(p[0]),
                    name = RecordCodec.unesc(p[1]),
                    trigger = RecordCodec.unesc(p[2]),
                    steps = RecordCodec.unesc(p[3]),
                    schedule = RecordCodec.unesc(p[4]),
                    enabled = p[5] == "1",
                    lastStatus = RecordCodec.unesc(p[6]),
                    lastRunMs = p[7].toLongOrNull() ?: 0L,
                )
            )
        }
    }

    companion object {
        private const val KEY = "rosie_workflows_v1"
    }
}

/**
 * Unified simultaneous MQTT + Home Assistant device deck.
 */
class SmartHomeStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    enum class Backend(val badge: String) { MQTT("MQTT"), HA("HA") }
    enum class Kind(val label: String) { LIGHT("Light"), SWITCH("Switch"), LOCK("Lock"), CLIMATE("Climate") }

    data class Device(
        val id: String,
        val name: String,
        val room: String,
        val kind: Kind,
        val backend: Backend,
        val isOn: Boolean = false,
        val locked: Boolean = true,
        val detail: String = "",
    )

    private val devices = ArrayList<Device>()
    private var seq = 1L

    init {
        load()
        if (devices.isEmpty()) {
            devices.addAll(
                listOf(
                    Device("dev_desk_lamp", "Desk Lamp", "Studio", Kind.LIGHT, Backend.MQTT, isOn = true, detail = "Warm 75%"),
                    Device("dev_strip", "Ambient Strip", "Studio", Kind.LIGHT, Backend.HA, isOn = false, detail = "Rose"),
                    Device("dev_living", "Floor Lamp", "Living Room", Kind.LIGHT, Backend.HA, isOn = false),
                    Device("dev_lock", "Front Door", "Entry", Kind.LOCK, Backend.HA, locked = true, detail = "Tier-2"),
                    Device("dev_ac", "Climate", "Bedroom", Kind.CLIMATE, Backend.MQTT, isOn = true, detail = "21°C"),
                )
            )
            persist()
        }
    }

    fun list(): List<Device> = devices.toList()

    fun rooms(): List<String> = devices.map { it.room }.distinct()

    fun toggleDevice(id: String): Pair<Device, String>? {
        val idx = devices.indexOfFirst { it.id == id }
        if (idx < 0) return null
        val d = devices[idx]
        val updated = if (d.kind == Kind.LOCK) {
            d.copy(locked = !d.locked)
        } else {
            d.copy(isOn = !d.isOn)
        }
        devices[idx] = updated
        persist()
        val verb = when {
            updated.kind == Kind.LOCK && updated.locked -> "Lock"
            updated.kind == Kind.LOCK -> "Unlock"
            updated.isOn -> "Turn on"
            else -> "Turn off"
        }
        return updated to "$verb ${updated.name} in ${updated.room} via ${updated.backend.badge}"
    }

    fun addDevice(name: String, room: String, kind: Kind, backend: Backend): Device {
        val dev = Device(
            id = "dev_${System.currentTimeMillis()}_${seq++}",
            name = name.trim(),
            room = room.trim().ifEmpty { "Home" },
            kind = kind,
            backend = backend,
        )
        devices.add(dev)
        persist()
        return dev
    }

    fun removeDevice(id: String) {
        devices.removeAll { it.id == id }
        persist()
    }

    private fun persist() {
        val sb = StringBuilder()
        for (d in devices) {
            sb.append(RecordCodec.esc(d.id)).append('|')
                .append(RecordCodec.esc(d.name)).append('|')
                .append(RecordCodec.esc(d.room)).append('|')
                .append(d.kind.name).append('|')
                .append(d.backend.name).append('|')
                .append(if (d.isOn) "1" else "0").append('|')
                .append(if (d.locked) "1" else "0").append('|')
                .append(RecordCodec.esc(d.detail)).append('\n')
        }
        backing.putString(KEY, sb.toString())
    }

    private fun load() {
        val raw = backing.getString(KEY) ?: return
        devices.clear()
        for (line in raw.split('\n')) {
            if (line.isBlank()) continue
            val p = line.split('|')
            if (p.size < 8) continue
            val kind = try { Kind.valueOf(p[3]) } catch (_: Throwable) { Kind.SWITCH }
            val backend = try { Backend.valueOf(p[4]) } catch (_: Throwable) { Backend.HA }
            devices.add(
                Device(
                    id = RecordCodec.unesc(p[0]),
                    name = RecordCodec.unesc(p[1]),
                    room = RecordCodec.unesc(p[2]),
                    kind = kind,
                    backend = backend,
                    isOn = p[5] == "1",
                    locked = p[6] == "1",
                    detail = RecordCodec.unesc(p[7]),
                )
            )
        }
    }

    companion object {
        private const val KEY = "rosie_smarthome_v1"
    }
}

/**
 * Voice identity profiles & active recognized speaker state (`VWP_MSG_SPEAKER_CTX`).
 */
class VoiceProfileStore(private val backing: KeyValueBacking = InMemoryBacking()) {

    data class VoiceProfile(
        val id: String,
        val name: String,
        val role: Int = VwpProtocol.ROLE_TRUSTED,
        val lang: String = "en",
        val voiceStyle: String = "F1",
        val enrolledSamples: Int = 0,
        val lastSeenMs: Long = 0L,
    )

    private val profiles = ArrayList<VoiceProfile>()
    private var seq = 1L

    var activeSpeaker: VwpProtocol.SpeakerCtxMsg = VwpProtocol.SpeakerCtxMsg(
        speakerName = "You",
        role = VwpProtocol.ROLE_OWNER,
        halo = VwpProtocol.HALO_OWNER,
        isCoSpeaker = false,
        lang = "en",
    )
        private set

    init {
        load()
        if (profiles.isEmpty()) {
            profiles.add(
                VoiceProfile(
                    id = "prof_owner",
                    name = "You",
                    role = VwpProtocol.ROLE_OWNER,
                    lang = "en",
                    voiceStyle = "F1",
                    enrolledSamples = 1,
                )
            )
            persist()
        }
    }

    fun list(): List<VoiceProfile> = profiles.toList()

    fun updateActiveSpeaker(ctx: VwpProtocol.SpeakerCtxMsg) {
        activeSpeaker = ctx
        val name = ctx.speakerName.trim()
        if (name.isNotEmpty()) {
            val idx = profiles.indexOfFirst { it.name.equals(name, ignoreCase = true) }
            val now = System.currentTimeMillis()
            if (idx >= 0) {
                profiles[idx] = profiles[idx].copy(
                    role = ctx.role,
                    lang = ctx.lang.ifBlank { profiles[idx].lang },
                    lastSeenMs = now,
                )
            } else {
                profiles.add(
                    VoiceProfile(
                        id = "prof_${now}_${seq++}",
                        name = name,
                        role = ctx.role,
                        lang = ctx.lang.ifBlank { "en" },
                        lastSeenMs = now,
                    )
                )
            }
            persist()
        }
    }

    fun upsert(profile: VoiceProfile): VoiceProfile {
        val resolved = if (profile.id.isBlank()) {
            profile.copy(id = "prof_${System.currentTimeMillis()}_${seq++}")
        } else {
            profile
        }
        val idx = profiles.indexOfFirst { it.id == resolved.id }
        if (idx >= 0) profiles[idx] = resolved else profiles.add(resolved)
        persist()
        return resolved
    }

    fun recordSample(id: String): VoiceProfile? {
        val idx = profiles.indexOfFirst { it.id == id }
        if (idx < 0) return null
        val updated = profiles[idx].copy(
            enrolledSamples = profiles[idx].enrolledSamples + 1,
            lastSeenMs = System.currentTimeMillis(),
        )
        profiles[idx] = updated
        persist()
        return updated
    }

    fun delete(id: String) {
        if (profiles.size <= 1) return
        profiles.removeAll { it.id == id }
        persist()
    }

    private fun persist() {
        val sb = StringBuilder()
        for (p in profiles) {
            sb.append(RecordCodec.esc(p.id)).append('|')
                .append(RecordCodec.esc(p.name)).append('|')
                .append(p.role).append('|')
                .append(RecordCodec.esc(p.lang)).append('|')
                .append(RecordCodec.esc(p.voiceStyle)).append('|')
                .append(p.enrolledSamples).append('|')
                .append(p.lastSeenMs).append('\n')
        }
        backing.putString(KEY, sb.toString())
    }

    private fun load() {
        val raw = backing.getString(KEY) ?: return
        profiles.clear()
        for (line in raw.split('\n')) {
            if (line.isBlank()) continue
            val p = line.split('|')
            if (p.size < 7) continue
            profiles.add(
                VoiceProfile(
                    id = RecordCodec.unesc(p[0]),
                    name = RecordCodec.unesc(p[1]),
                    role = p[2].toIntOrNull() ?: VwpProtocol.ROLE_TRUSTED,
                    lang = RecordCodec.unesc(p[3]).ifBlank { "en" },
                    voiceStyle = RecordCodec.unesc(p[4]).ifBlank { "F1" },
                    enrolledSamples = p[5].toIntOrNull() ?: 0,
                    lastSeenMs = p[6].toLongOrNull() ?: 0L,
                )
            )
        }
    }

    companion object {
        private const val KEY = "rosie_voice_profiles_v1"
    }
}

/**
 * Parses Drop-Vault query responses (`VWP_MSG_VAULT_RESP`) into clean, browsable document cards
 * and caches synced dictation history (`VWP_MSG_HIST_DATA`).
 */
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
        /**
         * Parses structured or plain-text Drop-Vault server responses into crisp document entries.
         */
        fun parseVaultResults(raw: String): List<VaultDoc> {
            val trimmed = raw.trim()
            if (trimmed.isEmpty()) return emptyList()

            val blocks = trimmed.split(Regex("\n\\s*\n")).filter { it.isNotBlank() }
            val out = ArrayList<VaultDoc>(blocks.size)
            for ((idx, block) in blocks.withIndex()) {
                val lines = block.lines().map { it.trim() }.filter { it.isNotEmpty() }
                if (lines.isEmpty()) continue
                val first = lines.first()
                val scope = if (block.contains("everyone", ignoreCase = true) ||
                    block.contains("shared", ignoreCase = true)
                ) "Shared" else "Private"

                // Extract filename/path if formatted like `[path] excerpt` or `path: excerpt`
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
                    first.contains(":") && first.indexOf(':') < 72 && !first.startsWith("http") -> {
                        val c = first.indexOf(':')
                        path = first.substring(0, c).trim()
                        title = path.substringAfterLast('/').ifBlank { path }
                        val restFirst = first.substring(c + 1).trim()
                        body = (listOf(restFirst) + lines.drop(1)).filter { it.isNotBlank() }.joinToString("\n")
                    }
                    else -> {
                        title = first.take(44)
                        path = ""
                        body = lines.joinToString("\n")
                    }
                }
                val cleanBody = ChatSessionStore.cleanProse(body.ifBlank { block })
                val excerpt = cleanBody.replace('\n', ' ').take(140)
                out.add(VaultDoc(title = title, scope = scope, path = path, excerpt = excerpt, fullText = cleanBody))
            }
            return out
        }
    }
}
