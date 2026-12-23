package dev.rosie.android.net

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets

/**
 * Pure-Kotlin mirror of Rosie Wire Protocol v1 (`src/core/rosie_vwp.h`).
 * Zero JSON on the wire — fixed 8-byte little-endian header + packed binary payloads.
 */
object VwpProtocol {
    const val VERSION: Int = 1
    const val HDR_SIZE: Int = 8

    // Codec IDs
    const val CODEC_PCM16: Int = 1
    const val CODEC_OPUS: Int = 2

    // Capabilities bitmask (HELLO)
    const val CAP_PCM16: Int = 1 shl 0
    const val CAP_OPUS: Int = 1 shl 1
    const val CAP_EDIT: Int = 1 shl 2
    const val CAP_HIST: Int = 1 shl 3

    // Header flags
    const val FLAG_EDIT: Int = 1 shl 0
    const val FLAG_SUBMIT_ARMED: Int = 1 shl 1
    const val FLAG_TRAILING_SPACE: Int = 1 shl 2
    const val FLAG_TRAILING_SEND: Int = 1 shl 3
    const val FLAG_PAUSED: Int = 1 shl 4
    const val FLAG_DESKTOP_MIC: Int = 1 shl 5
    const val FLAG_SUBMIT: Int = 1 shl 0 // FINAL

    // Message types
    const val MSG_AUTH: Int = 0x01
    const val MSG_HELLO: Int = 0x02
    const val MSG_START: Int = 0x03
    const val MSG_AUDIO: Int = 0x04
    const val MSG_STOP: Int = 0x05
    const val MSG_CANCEL: Int = 0x06
    const val MSG_PREVIEW: Int = 0x07
    const val MSG_STAGE: Int = 0x08
    const val MSG_DELTA: Int = 0x09
    const val MSG_FINAL: Int = 0x0A
    const val MSG_LANG: Int = 0x0B
    const val MSG_HIST_REQ: Int = 0x0C
    const val MSG_HIST_DATA: Int = 0x0D
    const val MSG_PING: Int = 0x0E
    const val MSG_PONG: Int = 0x0F
    const val MSG_ERROR: Int = 0x10

    // Auth statuses
    const val AUTH_OK: Int = 0
    const val AUTH_BAD_TOKEN: Int = 1
    const val AUTH_BUSY: Int = 2
    const val AUTH_GAME_PAUSED: Int = 3

    // Pipeline actions (mirrors RosiePipelineAction)
    const val PIPE_EMPTY: Int = 0
    const val PIPE_BUFFERED: Int = 1
    const val PIPE_CANCEL: Int = 2
    const val PIPE_LANG_SWITCH: Int = 3
    const val PIPE_SEND_ONLY: Int = 4
    const val PIPE_DELIVER: Int = 5

    // Stage IDs
    const val STAGE_IDLE: Int = 0
    const val STAGE_LISTENING: Int = 1
    const val STAGE_TRANSCRIBING: Int = 2
    const val STAGE_POLISHING: Int = 3
    const val STAGE_DONE: Int = 4
    const val STAGE_PAUSED: Int = 5
    const val STAGE_ERROR: Int = 6

    // Lang ops
    const val LANG_TOGGLE: Int = 0
    const val LANG_SET: Int = 1
    const val LANG_SYNC: Int = 2

    // Cleanup modes (mirrors RosieCleanupMode)
    const val CLEANUP_FAITHFUL: Int = 0
    const val CLEANUP_MINIMAL: Int = 1
    const val CLEANUP_OFF: Int = 2
    const val CLEANUP_POLISHED: Int = 3

    data class Header(val version: Int, val type: Int, val flags: Int, val seq: Int)

    data class HelloMsg(
        val status: Int,
        val caps: Int,
        val cleanupMode: Int,
        val model: String,
        val primaryLang: String,
        val secondaryLang: String,
        val activeLang: String,
    )

    data class StartParams(
        val codec: Int,
        val cleanupMode: Int,
        val previewEnabled: Boolean,
        val commandsEnabled: Boolean,
        val sampleRate: Int = 16000,
        val lang: String = "en",
        val appProfile: String = "prose",
        val editSelection: String? = null,
        val cursorContext: String? = null,
        val desktopMic: Boolean = false,
        val submitArmed: Boolean = false,
        val trailingSpace: Boolean = true,
        val trailingSend: Boolean = true,
    )

    data class PreviewWord(val loudness: Float, val text: String)
    data class PreviewMsg(val committedWords: Int, val words: List<PreviewWord>)
    data class StageMsg(val stage: Int, val levelU8: Int, val detail: String)
    data class FinalMsg(
        val action: Int,
        val autoSubmit: Boolean,
        val historyTag: String,
        val nextLang: String,
        val finalText: String,
        val pasteText: String,
        val desktopDelivered: Boolean = false,
    )
    data class LangMsg(val op: Int, val lang: String)
    data class HistItem(val ts: Long, val profile: String, val text: String)
    data class PongMsg(val clientUs: Long, val serverWallMs: Long)
    data class ErrorMsg(val code: Int, val message: String)

    private fun utf8(s: String?): ByteArray = (s ?: "").toByteArray(StandardCharsets.UTF_8)

    private fun alloc(type: Int, flags: Int, seq: Int, payloadSize: Int): ByteBuffer {
        val bb = ByteBuffer.allocate(HDR_SIZE + payloadSize).order(ByteOrder.LITTLE_ENDIAN)
        bb.put(VERSION.toByte())
        bb.put(type.toByte())
        bb.putShort(flags.toShort())
        bb.putInt(seq)
        return bb
    }

    fun encodeAuth(seq: Int, token: String, deviceName: String): ByteArray {
        val tb = utf8(token)
        val db = utf8(deviceName)
        val bb = alloc(MSG_AUTH, 0, seq, 2 + tb.size + 2 + db.size)
        bb.putShort(tb.size.toShort()).put(tb)
        bb.putShort(db.size.toShort()).put(db)
        return bb.array()
    }

    fun encodeStart(seq: Int, p: StartParams): ByteArray {
        val lb = utf8(p.lang).take(255).toByteArray()
        val pb = utf8(p.appProfile).take(255).toByteArray()
        val eb = utf8(p.editSelection)
        val cb = utf8(p.cursorContext).take(190).toByteArray()
        var flags = 0
        if (!p.editSelection.isNullOrEmpty()) flags = flags or FLAG_EDIT
        if (p.desktopMic) flags = flags or FLAG_DESKTOP_MIC
        if (p.submitArmed) flags = flags or FLAG_SUBMIT_ARMED
        if (p.trailingSpace) flags = flags or FLAG_TRAILING_SPACE
        if (p.trailingSend) flags = flags or FLAG_TRAILING_SEND

        val extraCursor = if (cb.isNotEmpty()) (2 + cb.size) else 0
        val bb = alloc(MSG_START, flags, seq, 6 + 1 + lb.size + 1 + pb.size + 4 + eb.size + extraCursor)
        bb.put(p.codec.toByte())
        bb.put(p.cleanupMode.toByte())
        bb.put((if (p.previewEnabled) 1 else 0).toByte())
        bb.put((if (p.commandsEnabled) 1 else 0).toByte())
        bb.putShort(p.sampleRate.toShort())
        bb.put(lb.size.toByte()).put(lb)
        bb.put(pb.size.toByte()).put(pb)
        bb.putInt(eb.size).put(eb)
        if (cb.isNotEmpty()) {
            bb.putShort(cb.size.toShort()).put(cb)
        }
        return bb.array()
    }

    fun encodeAudio(seq: Int, payload: ByteArray, length: Int = payload.size): ByteArray {
        val bb = alloc(MSG_AUDIO, 0, seq, length)
        bb.put(payload, 0, length)
        return bb.array()
    }

    fun encodeStop(seq: Int, submitArmed: Boolean = false, isPaused: Boolean = false): ByteArray {
        var flags = 0
        if (submitArmed) flags = flags or FLAG_SUBMIT_ARMED
        if (isPaused) flags = flags or FLAG_PAUSED
        return alloc(MSG_STOP, flags, seq, 0).array()
    }

    fun encodeCancel(seq: Int): ByteArray = alloc(MSG_CANCEL, 0, seq, 0).array()

    fun encodeLang(seq: Int, op: Int, lang: String = ""): ByteArray {
        val lb = utf8(lang).take(255).toByteArray()
        val bb = alloc(MSG_LANG, 0, seq, 1 + 1 + lb.size)
        bb.put(op.toByte())
        bb.put(lb.size.toByte()).put(lb)
        return bb.array()
    }

    fun encodeHistReq(seq: Int, sinceTs: Long = 0L, limit: Int = 30): ByteArray {
        val bb = alloc(MSG_HIST_REQ, 0, seq, 10)
        bb.putLong(sinceTs)
        bb.putShort(limit.coerceIn(1, 200).toShort())
        return bb.array()
    }

    fun encodePing(seq: Int, clientUs: Long): ByteArray {
        val bb = alloc(MSG_PING, 0, seq, 8)
        bb.putLong(clientUs)
        return bb.array()
    }

    // ---------- Decoders (bounds-checked, never throw on malformed frames) ----------

    fun decodeHeader(frame: ByteArray): Header? {
        if (frame.size < HDR_SIZE) return null
        val bb = ByteBuffer.wrap(frame, 0, HDR_SIZE).order(ByteOrder.LITTLE_ENDIAN)
        val ver = bb.get().toInt() and 0xFF
        val type = bb.get().toInt() and 0xFF
        val flags = bb.short.toInt() and 0xFFFF
        val seq = bb.int
        if (ver != VERSION) return null
        return Header(ver, type, flags, seq)
    }

    private fun readStrU8(bb: ByteBuffer): String? {
        if (bb.remaining() < 1) return null
        val n = bb.get().toInt() and 0xFF
        if (bb.remaining() < n) return null
        val b = ByteArray(n)
        bb.get(b)
        return String(b, StandardCharsets.UTF_8)
    }

    private fun readStrU16(bb: ByteBuffer): String? {
        if (bb.remaining() < 2) return null
        val n = bb.short.toInt() and 0xFFFF
        if (bb.remaining() < n) return null
        val b = ByteArray(n)
        bb.get(b)
        return String(b, StandardCharsets.UTF_8)
    }

    private fun readStrU32(bb: ByteBuffer): String? {
        if (bb.remaining() < 4) return null
        val n = bb.int
        if (n < 0 || bb.remaining() < n) return null
        val b = ByteArray(n)
        bb.get(b)
        return String(b, StandardCharsets.UTF_8)
    }

    private fun payloadBuf(frame: ByteArray): ByteBuffer =
        ByteBuffer.wrap(frame, HDR_SIZE, frame.size - HDR_SIZE).order(ByteOrder.LITTLE_ENDIAN)

    fun decodeHello(frame: ByteArray): HelloMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 4) return null
        val status = bb.get().toInt() and 0xFF
        val caps = bb.get().toInt() and 0xFF
        val cleanup = bb.get().toInt() and 0xFF
        bb.get() // reserved
        val model = readStrU16(bb) ?: return null
        val prim = readStrU8(bb) ?: return null
        val sec = readStrU8(bb) ?: return null
        val active = readStrU8(bb) ?: return null
        return HelloMsg(status, caps, cleanup, model, prim, sec, active)
    }

    fun decodePreview(frame: ByteArray): PreviewMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 4) return null
        val committed = bb.short.toInt() and 0xFFFF
        val count = bb.short.toInt() and 0xFFFF
        if (count > 2048) return null
        val list = ArrayList<PreviewWord>(count)
        for (i in 0 until count) {
            if (bb.remaining() < 1) return null
            val loud = (bb.get().toInt() and 0xFF) / 255.0f
            val txt = readStrU16(bb) ?: return null
            list.add(PreviewWord(loud, txt))
        }
        return PreviewMsg(committed, list)
    }

    fun decodeStage(frame: ByteArray): StageMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 2) return null
        val stage = bb.get().toInt() and 0xFF
        val level = bb.get().toInt() and 0xFF
        val detail = readStrU16(bb) ?: return null
        return StageMsg(stage, level, detail)
    }

    fun decodeDelta(frame: ByteArray): String {
        if (frame.size <= HDR_SIZE) return ""
        return String(frame, HDR_SIZE, frame.size - HDR_SIZE, StandardCharsets.UTF_8)
    }

    fun decodeFinal(flags: Int, frame: ByteArray): FinalMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 1) return null
        val action = bb.get().toInt() and 0xFF
        val tag = readStrU8(bb) ?: return null
        val lang = readStrU8(bb) ?: return null
        val finalText = readStrU32(bb) ?: return null
        val pasteText = readStrU32(bb) ?: return null
        return FinalMsg(
            action,
            (flags and FLAG_SUBMIT) != 0,
            tag,
            lang,
            finalText,
            pasteText,
            desktopDelivered = (flags and FLAG_DESKTOP_MIC) != 0,
        )
    }

    fun decodeLang(frame: ByteArray): LangMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 1) return null
        val op = bb.get().toInt() and 0xFF
        val lang = readStrU8(bb) ?: return null
        return LangMsg(op, lang)
    }

    fun decodeHistData(frame: ByteArray): List<HistItem>? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 2) return null
        val count = bb.short.toInt() and 0xFFFF
        if (count > 1000) return null
        val items = ArrayList<HistItem>(count)
        for (i in 0 until count) {
            if (bb.remaining() < 8) return null
            val ts = bb.long
            val profile = readStrU8(bb) ?: return null
            val text = readStrU32(bb) ?: return null
            items.add(HistItem(ts, profile, text))
        }
        return items
    }

    fun decodePong(frame: ByteArray): PongMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 16) return null
        return PongMsg(bb.long, bb.long)
    }

    fun decodeError(frame: ByteArray): ErrorMsg? {
        val bb = payloadBuf(frame)
        if (bb.remaining() < 2) return null
        val code = bb.short.toInt() and 0xFFFF
        val msg = readStrU16(bb) ?: return null
        return ErrorMsg(code, msg)
    }
}
