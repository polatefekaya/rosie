package dev.rosie.android.core

/**
 * Pure-Kotlin Universal Wired USB-NCM / RNDIS Classifier & Dynamic Path MTU Discovery (PMTUD)
 * (ZERO Android imports — 1:1 mirror of `src/core/rosie_net_usb.{h,c}` & `src/core/rosie_pmtud.{h,c}`).
 */
enum class UdpPathTier(
    val wireRank: Int,
    val badge: String,
) {
    WAN(0, "TS-UDP"),
    LAN(1, "LAN-UDP"),
    USB(2, "USB-UDP"),
    ;

    companion object {
        fun fromRank(rank: Int): UdpPathTier = entries.firstOrNull { it.wireRank == rank } ?: WAN
    }
}

object UsbNetClassifier {
    fun isUsbInterfaceName(name: String): Boolean {
        val n = name.trim().lowercase()
        if (n.isEmpty()) return false
        if (n.startsWith("lo") || n.startsWith("tun") || n.startsWith("tap") ||
            n.startsWith("wg") || n.startsWith("tailscale") || n.startsWith("utun") ||
            n.startsWith("docker") || n.startsWith("veth") || n.startsWith("virbr") ||
            n.startsWith("br-") || n.startsWith("rmnet") || n.startsWith("wwan") ||
            n.startsWith("wlan") || n.startsWith("wlp")
        ) {
            return false
        }
        if (n.startsWith("usb") || n.startsWith("rndis") || n.startsWith("ncm") || n.startsWith("cdc_")) {
            return true
        }
        if (n.startsWith("enp")) {
            for (i in 3 until n.length - 1) {
                if (n[i] == 'u' && n[i + 1].isDigit()) return true
            }
        }
        return false
    }

    fun isUsbSubnet(ipv4: String): Boolean {
        val parts = ipv4.trim().split('.')
        if (parts.size != 4) return false
        val a = parts[0].toIntOrNull() ?: return false
        val b = parts[1].toIntOrNull() ?: return false
        val c = parts[2].toIntOrNull() ?: return false
        val d = parts[3].toIntOrNull() ?: return false
        if (a !in 0..255 || b !in 0..255 || c !in 0..255 || d !in 0..255) return false
        return (a == 192 && b == 168 && (c == 42 || c == 137)) ||
            (a == 172 && b == 20 && c == 10) ||
            (a == 10 && b == 42)
    }

    fun shouldSwitchPath(
        cur: UdpPathTier,
        cand: UdpPathTier,
        nowMs: Long,
        lastCurMs: Long,
        stickyHoldMs: Long = 3_000L,
    ): Boolean {
        if (cand.wireRank >= cur.wireRank) return true
        val hold = if (stickyHoldMs > 0L) stickyHoldMs else 3_000L
        if (lastCurMs <= 0L || nowMs < lastCurMs) return false
        return (nowMs - lastCurMs) >= hold
    }
}

/**
 * Pure-Kotlin Dynamic Path MTU Discovery state machine probing `[1160, 1280, 1360, 1400]` B chunks
 * (wire sizes `1232, 1352, 1432, 1472` B) to lock maximum fragment-free UDP payload on any ISP/PPPoE/USB!
 */
class PathMtuDiscovery(initialTier: UdpPathTier = UdpPathTier.WAN) {
    var bestChunk: Int = LADDER[0]
        private set
    var converged: Boolean = false
        private set
    var pathTier: UdpPathTier = initialTier
        private set

    private var stepIdx: Int = 1
    private var attemptsOnStep: Int = 0
    private var inflightToken: Int = 0
    private var inflightChunk: Int = 0
    private var lastProbeMs: Long = 0L
    private var convergedMs: Long = 0L

    data class ProbeRequest(val chunkBytes: Int, val token: Int, val confirmedBest: Int)

    fun reset(newTier: UdpPathTier) {
        bestChunk = LADDER[0]
        converged = false
        pathTier = newTier
        stepIdx = 1
        attemptsOnStep = 0
        inflightChunk = 0
        lastProbeMs = 0L
        convergedMs = 0L
    }

    fun onPathChange(newTier: UdpPathTier) {
        if (newTier == pathTier && !converged) return
        reset(newTier)
    }

    fun nextProbe(nowMs: Long): ProbeRequest? {
        if (converged) {
            if (bestChunk >= LADDER.last()) return null
            if (convergedMs > 0L && nowMs >= convergedMs && (nowMs - convergedMs) >= REPROBE_MS) {
                converged = false
                attemptsOnStep = 0
                inflightChunk = 0
            } else {
                return null
            }
        }
        if (stepIdx >= LADDER.size) {
            converged = true
            convergedMs = nowMs
            return null
        }
        if (inflightChunk != 0) {
            if (nowMs >= lastProbeMs && (nowMs - lastProbeMs) < RETRY_MS) {
                return null
            }
            if (attemptsOnStep >= MAX_ATTEMPTS) {
                inflightChunk = 0
                converged = true
                convergedMs = nowMs
                return null
            }
        }
        val cand = LADDER[stepIdx]
        inflightToken = if (inflightToken == Int.MAX_VALUE) 1 else inflightToken + 1
        inflightChunk = cand
        attemptsOnStep++
        lastProbeMs = nowMs
        return ProbeRequest(chunkBytes = cand, token = inflightToken, confirmedBest = bestChunk)
    }

    fun onAck(token: Int, ackedChunk: Int, nowMs: Long): Boolean {
        if (token == 0 || inflightChunk == 0) return false
        if (token != inflightToken || ackedChunk != inflightChunk) return false
        if (ackedChunk !in MIN_CHUNK..MAX_CHUNK) return false
        val improved = ackedChunk > bestChunk
        if (improved) bestChunk = ackedChunk
        inflightChunk = 0
        attemptsOnStep = 0
        stepIdx++
        if (stepIdx >= LADDER.size) {
            converged = true
            convergedMs = nowMs
        }
        return improved
    }

    fun effectiveChunk(profileCap: Int = MAX_CHUNK): Int {
        val b = bestChunk.coerceIn(MIN_CHUNK, MAX_CHUNK)
        return if (profileCap in MIN_CHUNK until b) profileCap else b
    }

    companion object {
        const val MIN_CHUNK: Int = 1160
        const val MAX_CHUNK: Int = 1400
        const val RETRY_MS: Long = 350L
        const val MAX_ATTEMPTS: Int = 2
        const val REPROBE_MS: Long = 30_000L
        val LADDER: IntArray = intArrayOf(1160, 1280, 1360, 1400)
    }
}
