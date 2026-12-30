package dev.rosie.android.net

/**
 * Pure-JVM 1:1 mirror of `src/core/rosie_fec.{h,c}`:
 * Systematic Cauchy Reed-Solomon `RS(k, m)` over `GF(2^8)` (poly `0x11D`, `k <= 32, m <= 8`).
 * Recovers ANY `m` dropped packets per block (including 4 consecutive Wi-Fi A-MPDU burst drops!)
 * in < 60 microseconds with zero external native libraries.
 */
object RosieFec {
    const val MAX_DATA: Int = 32
    const val MAX_PARITY: Int = 8

    private val gfExp = IntArray(512)
    private val gfLog = IntArray(256)
    private val gfMul = Array(256) { ByteArray(256) }

    init {
        var x = 1
        for (i in 0 until 255) {
            gfExp[i] = x
            gfExp[i + 255] = x
            gfLog[x] = i
            x = x shl 1
            if ((x and 0x100) != 0) x = x xor 0x11D
        }
        gfExp[510] = gfExp[0]
        gfExp[511] = gfExp[1]
        gfLog[0] = 0

        for (a in 1 until 256) {
            val la = gfLog[a]
            val row = gfMul[a]
            for (b in 1 until 256) {
                row[b] = gfExp[la + gfLog[b]].toByte()
            }
        }
    }

    private fun gfInv(a: Int): Int = if (a == 0) 0 else gfExp[255 - gfLog[a and 0xFF]]

    fun cauchyCoef(parityIdx: Int, dataIdx: Int): Int {
        if (parityIdx !in 0 until MAX_PARITY || dataIdx !in 0 until MAX_DATA) return 0
        return gfInv(parityIdx xor (32 + dataIdx))
    }

    private fun mulAddSlice(dst: ByteArray, src: ByteArray, len: Int, coef: Int) {
        val c = coef and 0xFF
        if (c == 0 || len <= 0) return
        if (c == 1) {
            for (i in 0 until len) dst[i] = (dst[i].toInt() xor src[i].toInt()).toByte()
            return
        }
        val tbl = gfMul[c]
        for (i in 0 until len) {
            dst[i] = (dst[i].toInt() xor (tbl[src[i].toInt() and 0xFF].toInt() and 0xFF)).toByte()
        }
    }

    fun encodeParity(data: Array<ByteArray>, k: Int, parityIdx: Int, shardLen: Int): ByteArray? {
        if (k < 2 || k > MAX_DATA || parityIdx !in 0 until MAX_PARITY || shardLen <= 0 || data.size < k) {
            return null
        }
        val out = ByteArray(shardLen)
        for (c in 0 until k) {
            val slice = data[c]
            if (slice.size > shardLen) return null
            val coef = gfInv(parityIdx xor (32 + c))
            mulAddSlice(out, slice, slice.size, coef)
        }
        return out
    }

    /**
     * Reconstruct every missing data shard `0 <= d < k` where `shards[d] == null`.
     * `shards` has length `k + m` (`shards[0..k-1]` data, `shards[k..k+m-1]` parity).
     * Returns true if all missing data shards were recovered into `shards[d]`.
     */
    fun decodeMissingInPlace(
        shards: Array<ByteArray?>,
        k: Int,
        m: Int,
        shardLen: Int,
        lastDataLen: Int,
    ): Boolean {
        if (k < 2 || k > MAX_DATA || m < 1 || m > MAX_PARITY || shardLen <= 0 || shards.size < k + m) {
            return false
        }
        var missingCount = 0
        for (i in 0 until k) if (shards[i] == null) missingCount++
        if (missingCount == 0) return true

        val selIdx = IntArray(k)
        val selPtr = arrayOfNulls<ByteArray>(k)
        var have = 0
        for (i in 0 until k + m) {
            val s = shards[i] ?: continue
            if (s.size > shardLen) continue
            selIdx[have] = i
            selPtr[have] = s
            have++
            if (have == k) break
        }
        if (have < k) return false

        val cols = 2 * k
        val aug = Array(k) { IntArray(cols) }
        for (r in 0 until k) {
            val idx = selIdx[r]
            if (idx < k) {
                aug[r][idx] = 1
            } else {
                val pidx = idx - k
                for (c in 0 until k) {
                    aug[r][c] = gfInv(pidx xor (32 + c))
                }
            }
            aug[r][k + r] = 1
        }

        for (col in 0 until k) {
            var piv = col
            while (piv < k && aug[piv][col] == 0) piv++
            if (piv == k) return false
            if (piv != col) {
                val tmp = aug[col]
                aug[col] = aug[piv]
                aug[piv] = tmp
            }
            val invP = gfInv(aug[col][col])
            if (invP != 1) {
                val mt = gfMul[invP]
                val row = aug[col]
                for (j in 0 until cols) row[j] = mt[row[j] and 0xFF].toInt() and 0xFF
            }
            val pivRow = aug[col]
            for (r in 0 until k) {
                if (r == col) continue
                val factor = aug[r][col]
                if (factor == 0) continue
                val mt = gfMul[factor and 0xFF]
                val row = aug[r]
                for (j in 0 until cols) {
                    row[j] = row[j] xor (mt[pivRow[j] and 0xFF].toInt() and 0xFF)
                }
            }
        }

        for (d in 0 until k) {
            if (shards[d] != null) continue
            val rec = ByteArray(shardLen)
            for (j in 0 until k) {
                val coef = aug[d][k + j]
                val src = selPtr[j] ?: continue
                if (coef != 0) mulAddSlice(rec, src, src.size, coef)
            }
            val exactLen = if (d == k - 1) lastDataLen.coerceIn(1, shardLen) else shardLen
            shards[d] = if (exactLen == shardLen) rec else rec.copyOf(exactLen)
        }
        return true
    }
}
