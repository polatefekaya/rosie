package dev.volly.android.net

import android.content.Context
import android.content.SharedPreferences

/**
 * Persisted server destination + per-session client preferences.
 * Works identically for any destination (LAN IP, Tailscale hostname, WireGuard IP, or domain).
 */
data class VollyConfigData(
    val host: String = "",
    val port: Int = 7878,
    val token: String = "",
    val certPin: String = "",
    val cleanupMode: Int = VwpProtocol.CLEANUP_POLISHED,
    val codecPref: String = "auto", // "auto" | "pcm16" | "opus"
    val lang: String = "en",
    val previewEnabled: Boolean = true,
    val commandsEnabled: Boolean = true,
    val trailingSend: Boolean = true,
    val trailingSpace: Boolean = true,
    val holdToTalk: Boolean = false,
    val autoListen: Boolean = false,
    val haptics: Boolean = true,
    val palette: String = "gemini", // "gemini" | "aurora" | "sunset" | "crimson" | "custom"
    val glowIntensity: Float = 1.15f,
    val customColor0: Int = 0xFF3D85FF.toInt(),
    val customColor1: Int = 0xFF995CFF.toInt(),
    val customColor2: Int = 0xFF14E0D6.toInt(),
) {
    val isConfigured: Boolean
        get() = host.isNotBlank() && port in 1..65535 && token.isNotBlank()
}

data class ParsedPairUri(
    val host: String,
    val port: Int,
    val token: String,
    val certPin: String,
)

object VollyPairUri {
    /**
     * Parses `volly://<host>:<port>?t=<token>&fp=<sha256_pin>` (tolerates whitespace & surrounding quotes).
     */
    fun parse(raw: String?): ParsedPairUri? {
        if (raw.isNullOrBlank()) return null
        val s = raw.trim().trim('"', '\'').trim()
        if (!s.startsWith("volly://", ignoreCase = true)) return null
        val rest = s.substring(8)
        val qIdx = rest.indexOf('?')
        if (qIdx <= 0) return null

        val hostPort = rest.substring(0, qIdx)
        val query = rest.substring(qIdx + 1)

        val colonIdx = hostPort.lastIndexOf(':')
        val host: String
        val port: Int
        if (colonIdx > 0 && !hostPort.endsWith(']')) {
            host = hostPort.substring(0, colonIdx).trim()
            port = hostPort.substring(colonIdx + 1).toIntOrNull() ?: return null
        } else {
            host = hostPort.trim()
            port = 7878
        }
        if (host.isBlank() || port !in 1..65535) return null

        var token = ""
        var pin = ""
        for (part in query.split('&')) {
            if (part.startsWith("t=")) token = part.substring(2)
            else if (part.startsWith("fp=")) pin = part.substring(3)
        }
        if (token.isBlank()) return null
        return ParsedPairUri(host, port, token, pin)
    }

    fun isLanOrLocalHost(host: String): Boolean {
        val h = host.trim().lowercase()
        if (h.isEmpty() || h == "localhost" || h == "::1" ||
            h.startsWith("127.") || h.startsWith("192.168.") || h.startsWith("10.")) {
            return true
        }
        if (h.startsWith("172.")) {
            val second = h.removePrefix("172.").substringBefore('.').toIntOrNull() ?: -1
            if (second in 16..31) return true
        }
        return false
    }
}

class VollyPrefs(context: Context) {
    private val sp: SharedPreferences =
        context.applicationContext.getSharedPreferences("volly_prefs", Context.MODE_PRIVATE)

    fun load(): VollyConfigData = VollyConfigData(
        host = sp.getString("host", "") ?: "",
        port = sp.getInt("port", 7878),
        token = sp.getString("token", "") ?: "",
        certPin = sp.getString("cert_pin", "") ?: "",
        cleanupMode = sp.getInt("cleanup_mode", VwpProtocol.CLEANUP_POLISHED),
        codecPref = sp.getString("codec_pref", "auto") ?: "auto",
        lang = sp.getString("lang", "en") ?: "en",
        previewEnabled = sp.getBoolean("preview_enabled", true),
        commandsEnabled = sp.getBoolean("commands_enabled", true),
        trailingSend = sp.getBoolean("trailing_send", true),
        trailingSpace = sp.getBoolean("trailing_space", true),
        holdToTalk = sp.getBoolean("hold_to_talk", false),
        autoListen = sp.getBoolean("auto_listen", false),
        haptics = sp.getBoolean("haptics", true),
        palette = sp.getString("palette", "gemini") ?: "gemini",
        glowIntensity = sp.getFloat("glow_intensity", 1.15f),
        customColor0 = sp.getInt("custom_c0", 0xFF3D85FF.toInt()),
        customColor1 = sp.getInt("custom_c1", 0xFF995CFF.toInt()),
        customColor2 = sp.getInt("custom_c2", 0xFF14E0D6.toInt()),
    )

    fun save(cfg: VollyConfigData) {
        sp.edit()
            .putString("host", cfg.host.trim())
            .putInt("port", cfg.port.coerceIn(1, 65535))
            .putString("token", cfg.token.trim())
            .putString("cert_pin", cfg.certPin.trim())
            .putInt("cleanup_mode", cfg.cleanupMode)
            .putString("codec_pref", cfg.codecPref)
            .putString("lang", cfg.lang)
            .putBoolean("preview_enabled", cfg.previewEnabled)
            .putBoolean("commands_enabled", cfg.commandsEnabled)
            .putBoolean("trailing_send", cfg.trailingSend)
            .putBoolean("trailing_space", cfg.trailingSpace)
            .putBoolean("hold_to_talk", cfg.holdToTalk)
            .putBoolean("auto_listen", cfg.autoListen)
            .putBoolean("haptics", cfg.haptics)
            .putString("palette", cfg.palette)
            .putFloat("glow_intensity", cfg.glowIntensity)
            .putInt("custom_c0", cfg.customColor0)
            .putInt("custom_c1", cfg.customColor1)
            .putInt("custom_c2", cfg.customColor2)
            .apply()
    }

    fun applyPairUri(uri: ParsedPairUri): VollyConfigData {
        val updated = load().copy(
            host = uri.host,
            port = uri.port,
            token = uri.token,
            certPin = uri.certPin,
        )
        save(updated)
        return updated
    }

    fun setLang(lang: String) {
        sp.edit().putString("lang", lang).apply()
    }
}
