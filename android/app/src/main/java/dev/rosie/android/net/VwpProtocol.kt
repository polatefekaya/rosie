package dev.rosie.android.net

import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets

/**
 * Pure-Kotlin 1:1 mirror of Rosie Wire Protocol v1.2 (`src/core/rosie_vwp.{h,c}`).
 * Zero JSON on the wire — fixed 8-byte little-endian header + packed binary payloads.
 */
object VwpProtocol {
    const val VERSION: Int = 1
    const val HDR_SIZE: Int = 8
    const val MAX_FRAME_BYTES: Int = 4 * 1024 * 1024

    // Codec IDs
    const val CODEC_PCM16: Int = 1
    const val CODEC_OPUS: Int = 2

    // Capabilities bitmask (HELLO)
    const val CAP_PCM16: Int = 1 shl 0
    const val CAP_OPUS: Int = 1 shl 1
    const val CAP_EDIT: Int = 1 shl 2
    const val CAP_HIST: Int = 1 shl 3
    const val CAP_LLM: Int = 1 shl 4
    const val CAP_TTS: Int = 1 shl 5
    const val CAP_AGENT: Int = 1 shl 6
    const val CAP_CHAT: Int = 1 shl 7

    // Extended capability bitmask in HELLO.extCaps (byte 3, backward-compatible with VWP1.2)
    const val EXT_CAP_SCREEN: Int = 1 shl 0
    const val EXT_CAP_REMOTE_INPUT: Int = 1 shl 1
    const val EXT_CAP_H264: Int = 1 shl 2
    const val EXT_CAP_HEVC: Int = 1 shl 3
    const val EXT_CAP_AV1: Int = 1 shl 4
    const val EXT_CAP_UDP_MEDIA: Int = 1 shl 5
    const val EXT_CAP_DESKTOP_AUDIO: Int = 1 shl 6
    const val EXT_CAP_CLIPBOARD: Int = 1 shl 7

    // Satellite hardware capabilities (SAT_HELLO)
    const val SAT_CAP_MIC: Int = 1 shl 0
    const val SAT_CAP_SPEAKER: Int = 1 shl 1
    const val SAT_CAP_DISPLAY: Int = 1 shl 2
    const val SAT_CAP_WAKE: Int = 1 shl 3

    // Header flags
    const val FLAG_EDIT: Int = 1 shl 0
    const val FLAG_SUBMIT_ARMED: Int = 1 shl 1
    const val FLAG_TRAILING_SPACE: Int = 1 shl 2
    const val FLAG_TRAILING_SEND: Int = 1 shl 3
    const val FLAG_PAUSED: Int = 1 shl 4
    const val FLAG_DESKTOP_MIC: Int = 1 shl 5
    const val FLAG_INCOGNITO: Int = 1 shl 6
    const val FLAG_SUBMIT: Int = 1 shl 0 // FINAL

    // Message types (0x01..0x22)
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
    const val MSG_LLM_REQ: Int = 0x11
    const val MSG_LLM_RESP: Int = 0x12
    const val MSG_TTS_REQ: Int = 0x13
    const val MSG_TTS_AUDIO: Int = 0x14
    const val MSG_AGENT_CMD: Int = 0x15
    const val MSG_AGENT_SNAP: Int = 0x16
    const val MSG_CHAT_REQ: Int = 0x17
    const val MSG_CHAT_RESP: Int = 0x18
    const val MSG_CHAT_SNAP: Int = 0x19
    const val MSG_PQ_INIT: Int = 0x1A
    const val MSG_PQ_ENC: Int = 0x1B
    const val MSG_SAT_HELLO: Int = 0x1C
    const val MSG_SPEAKER_CTX: Int = 0x1D
    const val MSG_ORB_STATE: Int = 0x1E
    const val MSG_APPROVAL_REQ: Int = 0x1F
    const val MSG_APPROVAL_RESP: Int = 0x20
    const val MSG_VAULT_QUERY: Int = 0x21
    const val MSG_VAULT_RESP: Int = 0x22
    const val MSG_VAULT_BLOB_REQ: Int = 0x23
    const val MSG_VAULT_BLOB_RESP: Int = 0x24
    const val MSG_SCREEN_CTRL: Int = 0x25
    const val MSG_SCREEN_FRAME: Int = 0x26
    const val MSG_SCREEN_ACK: Int = 0x27
    const val MSG_REMOTE_INPUT: Int = 0x28
    const val MSG_SCREEN_WINDOWS: Int = 0x29
    const val MSG_MEDIA_SETUP: Int = 0x2A
    const val MSG_SCREEN_AUDIO: Int = 0x2B
    const val MSG_CLIPBOARD: Int = 0x2C
    const val MSG_CURSOR_SHAPE: Int = 0x2D

    // Screen control ops (mirrors VwpScreenCtrlOp)
    const val SCTRL_START: Int = 1
    const val SCTRL_STOP: Int = 2
    const val SCTRL_KEYFRAME: Int = 3
    const val SCTRL_CONFIG: Int = 4
    const val SCTRL_LIST_WINDOWS: Int = 5
    const val SCTRL_SELECT_WINDOW: Int = 6
    const val SCTRL_PAUSE: Int = 7

    const val SCTRL_FLAG_AUTO_QUALITY: Int = 1 shl 0
    const val SCTRL_FLAG_WANT_AUDIO: Int = 1 shl 1
    const val SCTRL_FLAG_WANT_UDP: Int = 1 shl 2
    const val SCTRL_FLAG_NATIVE_RES: Int = 1 shl 3
    const val SCTRL_FLAG_HDR10_P010: Int = 1 shl 4
    const val SCTRL_FLAG_MATCH_ASPECT: Int = 1 shl 5
    const val SCTRL_FLAG_MULTI_SLICE: Int = 1 shl 6
    const val SCTRL_FLAG_CHROMA_444: Int = 1 shl 7

    // Screen frame flags & codecs (mirrors VwpScreenCodec)
    const val SFRAME_FLAG_KEYFRAME: Int = 1 shl 0
    const val SFRAME_FLAG_DELTA: Int = 1 shl 1
    const val SFRAME_FLAG_HAS_CURSOR: Int = 1 shl 2
    const val SFRAME_FLAG_PRIVACY_MASK: Int = 1 shl 3
    const val SCODEC_AUTO: Int = 0
    const val SCODEC_JPEG: Int = 1
    const val SCODEC_H264: Int = 2
    const val SCODEC_HEVC: Int = 3
    const val SCODEC_AV1: Int = 4

    const val SCODEC_BIT_JPEG: Int = 1 shl 0
    const val SCODEC_BIT_H264: Int = 1 shl 1
    const val SCODEC_BIT_HEVC: Int = 1 shl 2
    const val SCODEC_BIT_AV1: Int = 1 shl 3

    const val MSETUP_FLAG_WANT_UDP: Int = 1 shl 0
    const val MSETUP_FLAG_WANT_AUDIO: Int = 1 shl 1
    const val MSETUP_FLAG_CURSOR_PLANE: Int = 1 shl 2
    const val MSETUP_FLAG_IS_REPLY: Int = 1 shl 7

    const val CLIP_SET_HOST: Int = 1
    const val CLIP_GET_HOST: Int = 2
    const val CLIP_HOST_TEXT: Int = 3

    // Direct remote input kinds (mirrors VwpRemoteInputKind)
    const val RINPUT_MOVE: Int = 1
    const val RINPUT_CLICK: Int = 2
    const val RINPUT_DBLCLICK: Int = 3
    const val RINPUT_RIGHTCLICK: Int = 4
    const val RINPUT_DRAG: Int = 5
    const val RINPUT_SCROLL: Int = 6
    const val RINPUT_TYPE_UTF8: Int = 7
    const val RINPUT_KEY_COMBO: Int = 8
    const val RINPUT_FOCUS_WIN: Int = 9
    const val RINPUT_RELEASE_ALL: Int = 10
    const val RINPUT_POINTER_DOWN: Int = 11
    const val RINPUT_POINTER_UP: Int = 12

    const val SCREEN_MAX_WINDOWS: Int = 32

    // Vault binary blob ops (mirrors VwpVaultBlobOp in rosie_vwp.h)
    const val VBLOB_PUT_INIT: Int = 1
    const val VBLOB_PUT_CHUNK: Int = 2
    const val VBLOB_PUT_STATUS: Int = 3
    const val VBLOB_PUT_COMMIT: Int = 4
    const val VBLOB_PUT_ABORT: Int = 5
    const val VBLOB_GET_CHUNK: Int = 6

    // Chat ops & flags
    const val CHAT_OP_START: Int = 1
    const val CHAT_OP_TURN: Int = 2
    const val CHAT_OP_END: Int = 3
    const val CHAT_OP_SYNC: Int = 4
    const val CHAT_RESP_END_CHAT: Int = 1 shl 0
    const val CHAT_RESP_LOOK_CURSOR: Int = 1 shl 1

    // Chat phases (mirrors RosieChatPhase)
    const val CHAT_PHASE_IDLE: Int = 0
    const val CHAT_PHASE_LISTENING: Int = 1
    const val CHAT_PHASE_THINKING: Int = 2
    const val CHAT_PHASE_LOOKING: Int = 3
    const val CHAT_PHASE_SPEAKING: Int = 4
    const val CHAT_PHASE_ENDING: Int = 5

    // Agent states & phases (mirrors RosieAgentState / RosieAgentPhase)
    const val AGENT_IDLE: Int = 0
    const val AGENT_RUNNING: Int = 1
    const val AGENT_WATCHING: Int = 2
    const val AGENT_PAUSED: Int = 3
    const val AGENT_CONFIRMING: Int = 4
    const val AGENT_ASKING: Int = 5
    const val AGENT_DONE: Int = 6
    const val AGENT_STOPPED: Int = 7
    const val AGENT_FAILED: Int = 8

    const val APHASE_IDLE: Int = 0
    const val APHASE_PLANNING: Int = 1
    const val APHASE_THINKING: Int = 2
    const val APHASE_LOOKING: Int = 3
    const val APHASE_ACTING: Int = 4
    const val APHASE_WATCHING: Int = 5
    const val APHASE_ASKING: Int = 6
    const val APHASE_DONE: Int = 7
    const val APHASE_STOPPED: Int = 8
    const val APHASE_FAILED: Int = 9

    // RBAC roles (mirrors RosieRole)
    const val ROLE_SANDBOX: Int = 0
    const val ROLE_CONTACT: Int = 1
    const val ROLE_TRUSTED: Int = 2
    const val ROLE_OWNER: Int = 3

    // Privacy halo (mirrors RosiePrivacyHalo)
    const val HALO_OWNER: Int = 0
    const val HALO_TRUSTED: Int = 1
    const val HALO_INCOGNITO: Int = 2
    const val HALO_APPROVAL: Int = 3
    const val HALO_LOCKED: Int = 4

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

    fun roleName(role: Int): String = when (role) {
        ROLE_OWNER -> "Owner"
        ROLE_TRUSTED -> "Trusted"
        ROLE_CONTACT -> "Contact"
        else -> "Guest"
    }

    fun haloName(halo: Int): String = when (halo) {
        HALO_OWNER -> "Owner"
        HALO_TRUSTED -> "Trusted"
        HALO_INCOGNITO -> "Incognito"
        HALO_APPROVAL -> "Approval"
        HALO_LOCKED -> "Locked"
        else -> "Ready"
    }

    fun agentStateName(state: Int): String = when (state) {
        AGENT_RUNNING -> "Running"
        AGENT_WATCHING -> "Watching"
        AGENT_PAUSED -> "Paused"
        AGENT_CONFIRMING -> "Confirm"
        AGENT_ASKING -> "Asking"
        AGENT_DONE -> "Done"
        AGENT_STOPPED -> "Stopped"
        AGENT_FAILED -> "Needs Attention"
        else -> "Idle"
    }

    data class Header(val version: Int, val type: Int, val flags: Int, val seq: Int)

    data class HelloMsg(
        val status: Int,
        val caps: Int,
        val cleanupMode: Int,
        val model: String,
        val primaryLang: String,
        val secondaryLang: String,
        val activeLang: String,
        val extCaps: Int = 0,
    ) {
        fun hasCap(cap: Int): Boolean = (caps and cap) != 0
        fun hasExtCap(cap: Int): Boolean = (extCaps and cap) != 0
    }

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
        val incognito: Boolean = false,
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

    data class LlmReqMsg(
        val reqId: Int,
        val maxTokens: Int,
        val sysPrompt: String,
        val userPrompt: String,
        val imageBytes: ByteArray = ByteArray(0),
    )

    data class LlmRespMsg(
        val reqId: Int,
        val ok: Boolean,
        val text: String,
    )

    data class TtsReqMsg(
        val reqId: Int,
        val speedX100: Int = 108,
        val lang: String = "en",
        val voice: String = "F1",
        val text: String,
    )

    data class TtsAudioMsg(
        val reqId: Int,
        val ok: Boolean,
        val codec: Int,
        val sampleRate: Int,
        val audioBytes: ByteArray,
    )

    data class AgentCmdMsg(
        val reqId: Int,
        val cmd: String,
        val arg: String = "",
    )

    data class AgentSnapMsg(
        val state: Int = AGENT_IDLE,
        val phase: Int = APHASE_IDLE,
        val step: Int = 0,
        val maxSteps: Int = 0,
        val channel: String = "",
        val statusLine: String = "",
        val promptText: String = "",
        val lastNotice: String = "",
    )

    data class ChatReqMsg(
        val reqId: Int,
        val op: Int,
        val lang: String = "en",
        val text: String = "",
    )

    data class ChatRespMsg(
        val reqId: Int,
        val ok: Boolean,
        val endChat: Boolean = false,
        val lookCursor: Boolean = false,
        val say: String = "",
        val task: String = "",
        val steer: String = "",
    )

    data class ChatSnapMsg(
        val active: Boolean = false,
        val phase: Int = CHAT_PHASE_IDLE,
        val taskRunning: Boolean = false,
        val seq: Int = 0,
        val turnCount: Int = 0,
        val lastUser: String = "",
        val lastRosie: String = "",
        val activeTask: String = "",
    )

    data class SatHelloMsg(
        val room: String,
        val hwClass: String,
        val satCaps: Int,
        val displayW: Int,
        val displayH: Int,
    )

    data class SpeakerCtxMsg(
        val speakerName: String = "",
        val role: Int = ROLE_OWNER,
        val halo: Int = HALO_OWNER,
        val isCoSpeaker: Boolean = false,
        val lang: String = "en",
    )

    data class OrbStateMsg(
        val phase: Int = 0,
        val halo: Int = HALO_OWNER,
        val rmsLoU8: Int = 0,
        val rmsHiU8: Int = 0,
        val caption: String = "",
    )

    data class ApprovalReqMsg(
        val reqId: Int,
        val action: String,
        val target: String,
        val detail: String,
        val tier2Code: String,
    )

    data class ApprovalRespMsg(
        val reqId: Int,
        val approved: Boolean,
        val code: String = "",
    )

    data class VaultQueryMsg(
        val reqId: Int,
        val query: String,
    )

    data class VaultRespMsg(
        val reqId: Int,
        val ok: Boolean,
        val results: String,
    )

    data class VaultBlobReqMsg(
        val reqId: Int,
        val op: Int,
        val offset: Long = 0L,
        val totalSize: Long = 0L,
        val metaJson: String = "",
        val data: ByteArray = ByteArray(0),
    )

    data class VaultBlobRespMsg(
        val reqId: Int,
        val op: Int,
        val ok: Boolean,
        val offset: Long = 0L,
        val totalSize: Long = 0L,
        val metaJson: String = "",
        val data: ByteArray = ByteArray(0),
    )

    data class ScreenCtrlMsg(
        val op: Int,
        val targetFps: Int = 60,
        val quality: Int = 80,
        val flags: Int = SCTRL_FLAG_AUTO_QUALITY,
        val maxDim: Int = 0,
        val winId: Long = 0L,
        val minBitrateKbps: Int = 0,
        val maxBitrateKbps: Int = 0,
        val clientW: Int = 0,
        val clientH: Int = 0,
        val netProfile: Int = 0,
        val displayMode: Int = 0,
    )

    data class ScreenFrameMsg(
        val frameSeq: Int,
        val flags: Int,
        val codec: Int,
        val srcW: Int,
        val srcH: Int,
        val streamW: Int,
        val streamH: Int,
        val rectX: Int,
        val rectY: Int,
        val rectW: Int,
        val rectH: Int,
        val cursorX: Int,
        val cursorY: Int,
        val captureTsUs: Long,
        val encodeUs: Int,
        val data: ByteArray,
    ) {
        val isKeyframe: Boolean get() = (flags and SFRAME_FLAG_KEYFRAME) != 0
        val isDelta: Boolean get() = (flags and SFRAME_FLAG_DELTA) != 0
        val hasCursor: Boolean get() = (flags and SFRAME_FLAG_HAS_CURSOR) != 0
    }

    data class ScreenAckMsg(
        val ackedSeq: Int,
        val decodeUs: Int,
        val suggestedFps: Int = 0,
        val flags: Int = 0,
    )

    data class RemoteInputMsg(
        val reqId: Int,
        val kind: Int,
        val button: Int = 1,
        val xNorm: Int = 0,
        val yNorm: Int = 0,
        val x2Norm: Int = 0,
        val y2Norm: Int = 0,
        val dx: Int = 0,
        val dy: Int = 0,
        val winId: Long = 0L,
        val text: String = "",
    )

    data class ScreenWindowItem(
        val winId: Long,
        val focused: Boolean,
        val x: Int,
        val y: Int,
        val w: Int,
        val h: Int,
        val appId: String,
        val title: String,
    )

    data class MediaSetupMsg(
        val codecMask: Int = SCODEC_BIT_JPEG,
        val codecPref: Int = SCODEC_AUTO,
        val flags: Int = 0,
        val audioCodec: Int = 2,
        val udpPort: Int = 0,
        val udpSessionId: Int = 0,
        val udpKey: ByteArray = ByteArray(32),
        val lanIp: String = "",
        val usbIp: String = "",
    ) {
        val wantUdp: Boolean get() = (flags and MSETUP_FLAG_WANT_UDP) != 0
        val wantAudio: Boolean get() = (flags and MSETUP_FLAG_WANT_AUDIO) != 0
        val cursorPlane: Boolean get() = (flags and MSETUP_FLAG_CURSOR_PLANE) != 0
        val isReply: Boolean get() = (flags and MSETUP_FLAG_IS_REPLY) != 0
    }

    data class CursorShapeMsg(
        val hash: Long,
        val width: Int,
        val height: Int,
        val hotX: Int,
        val hotY: Int,
        val visible: Boolean,
        val rgba: ByteArray,
    )

    data class ScreenAudioMsg(
        val audioSeq: Int,
        val sampleRate: Int,
        val channels: Int,
        val codec: Int,
        val data: ByteArray,
    )

    data class ClipboardMsg(
        val op: Int,
        val text: String = "",
    )

    fun screenCodecName(codec: Int): String = when (codec) {
        SCODEC_AV1 -> "AV1"
        SCODEC_HEVC -> "H.265"
        SCODEC_H264 -> "H.264"
        SCODEC_JPEG -> "JPEG"
        else -> "Auto"
    }

    private fun utf8(s: String?): ByteArray = (s ?: "").toByteArray(StandardCharsets.UTF_8)

    private fun utf8Max(s: String?, maxBytes: Int): ByteArray {
        val raw = utf8(s)
        return if (raw.size <= maxBytes) raw else raw.copyOf(maxBytes)
    }

    private fun alloc(type: Int, flags: Int, seq: Int, payloadSize: Int): ByteBuffer {
        val bb = ByteBuffer.allocate(HDR_SIZE + payloadSize).order(ByteOrder.LITTLE_ENDIAN)
        bb.put(VERSION.toByte())
        bb.put(type.toByte())
        bb.putShort(flags.toShort())
        bb.putInt(seq)
        return bb
    }

    // ---------- Encoders ----------

    fun encodeAuth(seq: Int, token: String, deviceName: String): ByteArray {
        val tb = utf8Max(token, 65535)
        val db = utf8Max(deviceName, 65535)
        val bb = alloc(MSG_AUTH, 0, seq, 2 + tb.size + 2 + db.size)
        bb.putShort(tb.size.toShort()).put(tb)
        bb.putShort(db.size.toShort()).put(db)
        return bb.array()
    }

    fun encodeHello(seq: Int, m: HelloMsg): ByteArray {
        val mb = utf8Max(m.model, 65535)
        val pb = utf8Max(m.primaryLang, 255)
        val sb = utf8Max(m.secondaryLang, 255)
        val ab = utf8Max(m.activeLang, 255)
        val bb = alloc(MSG_HELLO, 0, seq, 4 + 2 + mb.size + 1 + pb.size + 1 + sb.size + 1 + ab.size)
        bb.put(m.status.toByte())
        bb.put(m.caps.toByte())
        bb.put(m.cleanupMode.toByte())
        bb.put(0.toByte())
        bb.putShort(mb.size.toShort()).put(mb)
        bb.put(pb.size.toByte()).put(pb)
        bb.put(sb.size.toByte()).put(sb)
        bb.put(ab.size.toByte()).put(ab)
        return bb.array()
    }

    fun encodeStart(seq: Int, p: StartParams): ByteArray {
        val lb = utf8Max(p.lang, 255)
        val pb = utf8Max(p.appProfile, 255)
        val eb = utf8(p.editSelection)
        val cb = utf8Max(p.cursorContext, 190)
        var flags = 0
        if (!p.editSelection.isNullOrEmpty()) flags = flags or FLAG_EDIT
        if (p.desktopMic) flags = flags or FLAG_DESKTOP_MIC
        if (p.submitArmed) flags = flags or FLAG_SUBMIT_ARMED
        if (p.trailingSpace) flags = flags or FLAG_TRAILING_SPACE
        if (p.trailingSend) flags = flags or FLAG_TRAILING_SEND
        if (p.incognito) flags = flags or FLAG_INCOGNITO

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
        val lb = utf8Max(lang, 255)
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

    fun encodeLlmReq(seq: Int, m: LlmReqMsg): ByteArray {
        val sb = utf8(m.sysPrompt)
        val ub = utf8(m.userPrompt)
        val ib = m.imageBytes
        val bb = alloc(MSG_LLM_REQ, 0, seq, 4 + 2 + 4 + sb.size + 4 + ub.size + 4 + ib.size)
        bb.putInt(m.reqId)
        bb.putShort(m.maxTokens.toShort())
        bb.putInt(sb.size).put(sb)
        bb.putInt(ub.size).put(ub)
        bb.putInt(ib.size)
        if (ib.isNotEmpty()) bb.put(ib)
        return bb.array()
    }

    fun encodeLlmResp(seq: Int, reqId: Int, ok: Boolean, text: String): ByteArray {
        val tb = utf8(text)
        val bb = alloc(MSG_LLM_RESP, 0, seq, 4 + 1 + 4 + tb.size)
        bb.putInt(reqId)
        bb.put((if (ok) 1 else 0).toByte())
        bb.putInt(tb.size).put(tb)
        return bb.array()
    }

    fun encodeTtsReq(seq: Int, m: TtsReqMsg): ByteArray {
        val lb = utf8Max(m.lang, 255)
        val vb = utf8Max(m.voice, 255)
        val tb = utf8(m.text)
        val speed = if (m.speedX100 > 0) m.speedX100 else 100
        val bb = alloc(MSG_TTS_REQ, 0, seq, 4 + 2 + 1 + lb.size + 1 + vb.size + 4 + tb.size)
        bb.putInt(m.reqId)
        bb.putShort(speed.toShort())
        bb.put(lb.size.toByte()).put(lb)
        bb.put(vb.size.toByte()).put(vb)
        bb.putInt(tb.size).put(tb)
        return bb.array()
    }

    fun encodeTtsAudio(seq: Int, m: TtsAudioMsg): ByteArray {
        val ab = m.audioBytes
        val codec = if (m.codec != 0) m.codec else CODEC_PCM16
        val bb = alloc(MSG_TTS_AUDIO, 0, seq, 4 + 1 + 1 + 4 + 4 + ab.size)
        bb.putInt(m.reqId)
        bb.put((if (m.ok) 1 else 0).toByte())
        bb.put(codec.toByte())
        bb.putInt(m.sampleRate)
        bb.putInt(ab.size)
        if (ab.isNotEmpty()) bb.put(ab)
        return bb.array()
    }

    fun encodeAgentCmd(seq: Int, reqId: Int, cmd: String, arg: String = ""): ByteArray {
        val cb = utf8Max(cmd, 255)
        val ab = utf8(arg)
        val bb = alloc(MSG_AGENT_CMD, 0, seq, 4 + 1 + cb.size + 4 + ab.size)
        bb.putInt(reqId)
        bb.put(cb.size.toByte()).put(cb)
        bb.putInt(ab.size).put(ab)
        return bb.array()
    }

    fun encodeAgentSnap(seq: Int, m: AgentSnapMsg): ByteArray {
        val ch = utf8Max(m.channel, 255)
        val st = utf8Max(m.statusLine, 65535)
        val pr = utf8Max(m.promptText, 65535)
        val nt = utf8Max(m.lastNotice, 65535)
        val bb = alloc(MSG_AGENT_SNAP, 0, seq, 6 + 1 + ch.size + 2 + st.size + 2 + pr.size + 2 + nt.size)
        bb.put(m.state.toByte())
        bb.put(m.phase.toByte())
        bb.putShort(m.step.toShort())
        bb.putShort(m.maxSteps.toShort())
        bb.put(ch.size.toByte()).put(ch)
        bb.putShort(st.size.toShort()).put(st)
        bb.putShort(pr.size.toShort()).put(pr)
        bb.putShort(nt.size.toShort()).put(nt)
        return bb.array()
    }

    fun encodeChatReq(seq: Int, m: ChatReqMsg): ByteArray {
        val lb = utf8Max(m.lang, 255)
        val tb = utf8(m.text)
        val bb = alloc(MSG_CHAT_REQ, 0, seq, 4 + 1 + 1 + lb.size + 4 + tb.size)
        bb.putInt(m.reqId)
        bb.put(m.op.toByte())
        bb.put(lb.size.toByte()).put(lb)
        bb.putInt(tb.size).put(tb)
        return bb.array()
    }

    fun encodeChatResp(seq: Int, m: ChatRespMsg): ByteArray {
        val sayB = utf8(m.say)
        val taskB = utf8Max(m.task, 65535)
        val steerB = utf8Max(m.steer, 65535)
        var flags = 0
        if (m.endChat) flags = flags or CHAT_RESP_END_CHAT
        if (m.lookCursor) flags = flags or CHAT_RESP_LOOK_CURSOR
        val bb = alloc(MSG_CHAT_RESP, 0, seq, 4 + 1 + 1 + 4 + sayB.size + 2 + taskB.size + 2 + steerB.size)
        bb.putInt(m.reqId)
        bb.put((if (m.ok) 1 else 0).toByte())
        bb.put(flags.toByte())
        bb.putInt(sayB.size).put(sayB)
        bb.putShort(taskB.size.toShort()).put(taskB)
        bb.putShort(steerB.size.toShort()).put(steerB)
        return bb.array()
    }

    fun encodeChatSnap(seq: Int, m: ChatSnapMsg): ByteArray {
        val uB = utf8Max(m.lastUser, 65535)
        val rB = utf8Max(m.lastRosie, 65535)
        val tB = utf8Max(m.activeTask, 65535)
        val bb = alloc(MSG_CHAT_SNAP, 0, seq, 9 + 2 + uB.size + 2 + rB.size + 2 + tB.size)
        bb.put((if (m.active) 1 else 0).toByte())
        bb.put(m.phase.toByte())
        bb.put((if (m.taskRunning) 1 else 0).toByte())
        bb.putInt(m.seq)
        bb.putShort(m.turnCount.toShort())
        bb.putShort(uB.size.toShort()).put(uB)
        bb.putShort(rB.size.toShort()).put(rB)
        bb.putShort(tB.size.toShort()).put(tB)
        return bb.array()
    }

    fun encodeSatHello(seq: Int, m: SatHelloMsg): ByteArray {
        val rb = utf8Max(m.room, 255)
        val hb = utf8Max(m.hwClass, 255)
        val bb = alloc(MSG_SAT_HELLO, 0, seq, 1 + rb.size + 1 + hb.size + 8)
        bb.put(rb.size.toByte()).put(rb)
        bb.put(hb.size.toByte()).put(hb)
        bb.putInt(m.satCaps)
        bb.putShort(m.displayW.toShort())
        bb.putShort(m.displayH.toShort())
        return bb.array()
    }

    fun encodeSpeakerCtx(seq: Int, m: SpeakerCtxMsg): ByteArray {
        val nb = utf8Max(m.speakerName, 255)
        val lb = utf8Max(m.lang, 255)
        val bb = alloc(MSG_SPEAKER_CTX, 0, seq, 1 + nb.size + 3 + 1 + lb.size)
        bb.put(nb.size.toByte()).put(nb)
        bb.put(m.role.toByte())
        bb.put(m.halo.toByte())
        bb.put((if (m.isCoSpeaker) 1 else 0).toByte())
        bb.put(lb.size.toByte()).put(lb)
        return bb.array()
    }

    fun encodeOrbState(seq: Int, m: OrbStateMsg): ByteArray {
        val cb = utf8Max(m.caption, 255)
        val bb = alloc(MSG_ORB_STATE, 0, seq, 4 + 1 + cb.size)
        bb.put(m.phase.toByte())
        bb.put(m.halo.toByte())
        bb.put(m.rmsLoU8.toByte())
        bb.put(m.rmsHiU8.toByte())
        bb.put(cb.size.toByte()).put(cb)
        return bb.array()
    }

    fun encodeApprovalReq(seq: Int, m: ApprovalReqMsg): ByteArray {
        val ab = utf8Max(m.action, 255)
        val tb = utf8Max(m.target, 65535)
        val db = utf8Max(m.detail, 65535)
        val cb = utf8Max(m.tier2Code, 255)
        val bb = alloc(MSG_APPROVAL_REQ, 0, seq, 4 + 1 + ab.size + 2 + tb.size + 2 + db.size + 1 + cb.size)
        bb.putInt(m.reqId)
        bb.put(ab.size.toByte()).put(ab)
        bb.putShort(tb.size.toShort()).put(tb)
        bb.putShort(db.size.toShort()).put(db)
        bb.put(cb.size.toByte()).put(cb)
        return bb.array()
    }

    fun encodeApprovalResp(seq: Int, m: ApprovalRespMsg): ByteArray {
        val cb = utf8Max(m.code, 255)
        val bb = alloc(MSG_APPROVAL_RESP, 0, seq, 4 + 1 + 1 + cb.size)
        bb.putInt(m.reqId)
        bb.put((if (m.approved) 1 else 0).toByte())
        bb.put(cb.size.toByte()).put(cb)
        return bb.array()
    }

    fun encodeVaultQuery(seq: Int, m: VaultQueryMsg): ByteArray {
        val qb = utf8Max(m.query, 65535)
        val bb = alloc(MSG_VAULT_QUERY, 0, seq, 4 + 2 + qb.size)
        bb.putInt(m.reqId)
        bb.putShort(qb.size.toShort()).put(qb)
        return bb.array()
    }

    fun encodeVaultResp(seq: Int, m: VaultRespMsg): ByteArray {
        val rb = utf8(m.results)
        val bb = alloc(MSG_VAULT_RESP, 0, seq, 4 + 1 + 4 + rb.size)
        bb.putInt(m.reqId)
        bb.put((if (m.ok) 1 else 0).toByte())
        bb.putInt(rb.size).put(rb)
        return bb.array()
    }

    fun encodeVaultBlobReq(seq: Int, m: VaultBlobReqMsg): ByteArray {
        val mb = utf8Max(m.metaJson, 65535)
        val db = m.data
        val bb = alloc(MSG_VAULT_BLOB_REQ, 0, seq, 4 + 1 + 8 + 8 + 2 + mb.size + 4 + db.size)
        bb.putInt(m.reqId)
        bb.put(m.op.toByte())
        bb.putLong(m.offset)
        bb.putLong(m.totalSize)
        bb.putShort(mb.size.toShort()).put(mb)
        bb.putInt(db.size)
        if (db.isNotEmpty()) bb.put(db)
        return bb.array()
    }

    fun encodeVaultBlobResp(seq: Int, m: VaultBlobRespMsg): ByteArray {
        val mb = utf8Max(m.metaJson, 65535)
        val db = m.data
        val bb = alloc(MSG_VAULT_BLOB_RESP, 0, seq, 4 + 1 + 1 + 8 + 8 + 2 + mb.size + 4 + db.size)
        bb.putInt(m.reqId)
        bb.put(m.op.toByte())
        bb.put((if (m.ok) 1 else 0).toByte())
        bb.putLong(m.offset)
        bb.putLong(m.totalSize)
        bb.putShort(mb.size.toShort()).put(mb)
        bb.putInt(db.size)
        if (db.isNotEmpty()) bb.put(db)
        return bb.array()
    }

    fun encodeScreenCtrl(seq: Int, m: ScreenCtrlMsg): ByteArray {
        val hasProfileOrMode = m.netProfile > 0 || m.displayMode > 0
        val hasClientDim = hasProfileOrMode || m.clientW > 0 || m.clientH > 0
        val hasBitrate = hasClientDim || m.minBitrateKbps > 0 || m.maxBitrateKbps > 0
        val payloadLen = when {
            hasProfileOrMode -> 28
            hasClientDim -> 26
            hasBitrate -> 22
            else -> 14
        }
        val bb = alloc(MSG_SCREEN_CTRL, 0, seq, payloadLen)
        bb.put(m.op.toByte())
        bb.put(m.targetFps.toByte())
        bb.put(m.quality.toByte())
        bb.put(m.flags.toByte())
        bb.putShort(m.maxDim.toShort())
        bb.putLong(m.winId)
        if (hasBitrate) {
            bb.putInt(m.minBitrateKbps.coerceAtLeast(0))
            bb.putInt(m.maxBitrateKbps.coerceAtLeast(0))
        }
        if (hasClientDim) {
            bb.putShort(m.clientW.coerceIn(0, 65535).toShort())
            bb.putShort(m.clientH.coerceIn(0, 65535).toShort())
        }
        if (hasProfileOrMode) {
            bb.put(m.netProfile.coerceIn(0, 255).toByte())
            bb.put(m.displayMode.coerceIn(0, 255).toByte())
        }
        return bb.array()
    }

    fun encodeScreenFrame(seq: Int, m: ScreenFrameMsg): ByteArray {
        val db = m.data
        val bb = alloc(MSG_SCREEN_FRAME, 0, seq, 42 + db.size)
        bb.putInt(m.frameSeq)
        bb.put(m.flags.toByte())
        bb.put(m.codec.toByte())
        bb.putShort(m.srcW.toShort())
        bb.putShort(m.srcH.toShort())
        bb.putShort(m.streamW.toShort())
        bb.putShort(m.streamH.toShort())
        bb.putShort(m.rectX.toShort())
        bb.putShort(m.rectY.toShort())
        bb.putShort(m.rectW.toShort())
        bb.putShort(m.rectH.toShort())
        bb.putShort(m.cursorX.toShort())
        bb.putShort(m.cursorY.toShort())
        bb.putLong(m.captureTsUs)
        bb.putInt(m.encodeUs)
        bb.putInt(db.size)
        if (db.isNotEmpty()) bb.put(db)
        return bb.array()
    }

    fun encodeScreenAck(seq: Int, m: ScreenAckMsg): ByteArray {
        val bb = alloc(MSG_SCREEN_ACK, 0, seq, 10)
        bb.putInt(m.ackedSeq)
        bb.putInt(m.decodeUs)
        bb.put(m.suggestedFps.toByte())
        bb.put(m.flags.toByte())
        return bb.array()
    }

    fun encodeRemoteInput(seq: Int, m: RemoteInputMsg): ByteArray {
        val tb = utf8Max(m.text, 255)
        val bb = alloc(MSG_REMOTE_INPUT, 0, seq, 28 + tb.size)
        bb.putInt(m.reqId)
        bb.put(m.kind.toByte())
        bb.put(m.button.toByte())
        bb.putShort(m.xNorm.coerceIn(0, 10000).toShort())
        bb.putShort(m.yNorm.coerceIn(0, 10000).toShort())
        bb.putShort(m.x2Norm.coerceIn(0, 10000).toShort())
        bb.putShort(m.y2Norm.coerceIn(0, 10000).toShort())
        bb.putShort(m.dx.coerceIn(-32768, 32767).toShort())
        bb.putShort(m.dy.coerceIn(-32768, 32767).toShort())
        bb.putLong(m.winId)
        bb.putShort(tb.size.toShort()).put(tb)
        return bb.array()
    }

    fun encodeScreenWindows(seq: Int, items: List<ScreenWindowItem>): ByteArray {
        val list = items.take(SCREEN_MAX_WINDOWS)
        val encoded = list.map { Pair(utf8Max(it.appId, 63), utf8Max(it.title, 127)) }
        var total = 2
        for (i in list.indices) {
            total += 8 + 1 + 2 + 2 + 2 + 2 + 1 + encoded[i].first.size + 1 + encoded[i].second.size
        }
        val bb = alloc(MSG_SCREEN_WINDOWS, 0, seq, total)
        bb.putShort(list.size.toShort())
        for (i in list.indices) {
            val it = list[i]
            val (ab, tb) = encoded[i]
            bb.putLong(it.winId)
            bb.put((if (it.focused) 1 else 0).toByte())
            bb.putShort(it.x.toShort())
            bb.putShort(it.y.toShort())
            bb.putShort(it.w.toShort())
            bb.putShort(it.h.toShort())
            bb.put(ab.size.toByte()).put(ab)
            bb.put(tb.size.toByte()).put(tb)
        }
        return bb.array()
    }

    fun encodeMediaSetup(seq: Int, m: MediaSetupMsg): ByteArray {
        val key = ByteArray(32)
        if (m.udpKey.isNotEmpty()) {
            System.arraycopy(m.udpKey, 0, key, 0, minOf(m.udpKey.size, 32))
        }
        val lanBytes = if (m.lanIp.isNotBlank()) utf8Max(m.lanIp, 47) else ByteArray(0)
        val usbBytes = if (m.usbIp.isNotBlank()) utf8Max(m.usbIp, 47) else ByteArray(0)
        val hasTail = lanBytes.isNotEmpty() || usbBytes.isNotEmpty()
        val extra = if (hasTail) (1 + lanBytes.size) + (if (usbBytes.isNotEmpty()) 1 + usbBytes.size else 0) else 0
        val bb = alloc(MSG_MEDIA_SETUP, 0, seq, 42 + extra)
        bb.put(m.codecMask.toByte())
        bb.put(m.codecPref.toByte())
        bb.put(m.flags.toByte())
        bb.put(m.audioCodec.toByte())
        bb.putShort(m.udpPort.toShort())
        bb.putInt(m.udpSessionId)
        bb.put(key)
        if (hasTail) {
            bb.put(lanBytes.size.toByte())
            if (lanBytes.isNotEmpty()) bb.put(lanBytes)
            if (usbBytes.isNotEmpty()) {
                bb.put(usbBytes.size.toByte()).put(usbBytes)
            }
        }
        return bb.array()
    }

    fun encodeScreenAudio(seq: Int, m: ScreenAudioMsg): ByteArray {
        val db = m.data
        val bb = alloc(MSG_SCREEN_AUDIO, 0, seq, 12 + db.size)
        bb.putInt(m.audioSeq)
        bb.putShort(m.sampleRate.toShort())
        bb.put(m.channels.toByte())
        bb.put(m.codec.toByte())
        bb.putInt(db.size)
        if (db.isNotEmpty()) bb.put(db)
        return bb.array()
    }

    fun encodeClipboard(seq: Int, m: ClipboardMsg): ByteArray {
        val tb = utf8Max(m.text, 65536)
        val bb = alloc(MSG_CLIPBOARD, 0, seq, 5 + tb.size)
        bb.put(m.op.toByte())
        bb.putInt(tb.size)
        if (tb.isNotEmpty()) bb.put(tb)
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
        if (n < 0 || n > MAX_FRAME_BYTES || bb.remaining() < n) return null
        val b = ByteArray(n)
        bb.get(b)
        return String(b, StandardCharsets.UTF_8)
    }

    private fun readBytesU32(bb: ByteBuffer): ByteArray? {
        if (bb.remaining() < 4) return null
        val n = bb.int
        if (n < 0 || n > MAX_FRAME_BYTES || bb.remaining() < n) return null
        val b = ByteArray(n)
        if (n > 0) bb.get(b)
        return b
    }

    private fun payloadBuf(frame: ByteArray): ByteBuffer? {
        if (frame.size < HDR_SIZE) return null
        return ByteBuffer.wrap(frame, HDR_SIZE, frame.size - HDR_SIZE).order(ByteOrder.LITTLE_ENDIAN)
    }

    fun decodeHello(frame: ByteArray): HelloMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 4) return null
        val status = bb.get().toInt() and 0xFF
        val caps = bb.get().toInt() and 0xFF
        val cleanup = bb.get().toInt() and 0xFF
        val extCaps = bb.get().toInt() and 0xFF
        val model = readStrU16(bb) ?: return null
        val prim = readStrU8(bb) ?: return null
        val sec = readStrU8(bb) ?: return null
        val active = readStrU8(bb) ?: return null
        return HelloMsg(status, caps, cleanup, model, prim, sec, active, extCaps)
    }

    fun decodePreview(frame: ByteArray): PreviewMsg? {
        val bb = payloadBuf(frame) ?: return null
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
        val bb = payloadBuf(frame) ?: return null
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
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 1) return null
        val action = bb.get().toInt() and 0xFF
        val tag = readStrU8(bb) ?: return null
        val lang = readStrU8(bb) ?: return null
        val finalText = readStrU32(bb) ?: return null
        val pasteText = readStrU32(bb) ?: return null
        return FinalMsg(
            action = action,
            autoSubmit = (flags and FLAG_SUBMIT) != 0,
            historyTag = tag,
            nextLang = lang,
            finalText = finalText,
            pasteText = pasteText,
            desktopDelivered = (flags and FLAG_DESKTOP_MIC) != 0,
        )
    }

    fun decodeLang(frame: ByteArray): LangMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 1) return null
        val op = bb.get().toInt() and 0xFF
        val lang = readStrU8(bb) ?: return null
        return LangMsg(op, lang)
    }

    fun decodeHistData(frame: ByteArray): List<HistItem>? {
        val bb = payloadBuf(frame) ?: return null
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
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 16) return null
        return PongMsg(bb.long, bb.long)
    }

    fun decodeError(frame: ByteArray): ErrorMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 2) return null
        val code = bb.short.toInt() and 0xFFFF
        val msg = readStrU16(bb) ?: return null
        return ErrorMsg(code, msg)
    }

    fun decodeLlmReq(frame: ByteArray): LlmReqMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 6) return null
        val reqId = bb.int
        val maxTokens = bb.short.toInt() and 0xFFFF
        val sys = readStrU32(bb) ?: return null
        val usr = readStrU32(bb) ?: return null
        val img = readBytesU32(bb) ?: return null
        return LlmReqMsg(reqId, maxTokens, sys, usr, img)
    }

    fun decodeLlmResp(frame: ByteArray): LlmRespMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 5) return null
        val reqId = bb.int
        val ok = (bb.get().toInt() and 0xFF) != 0
        val text = readStrU32(bb) ?: return null
        return LlmRespMsg(reqId, ok, text)
    }

    fun decodeTtsReq(frame: ByteArray): TtsReqMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 6) return null
        val reqId = bb.int
        val speedX100 = bb.short.toInt() and 0xFFFF
        val lang = readStrU8(bb) ?: return null
        val voice = readStrU8(bb) ?: return null
        val text = readStrU32(bb) ?: return null
        return TtsReqMsg(reqId, speedX100, lang, voice, text)
    }

    fun decodeTtsAudio(frame: ByteArray): TtsAudioMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 10) return null
        val reqId = bb.int
        val ok = (bb.get().toInt() and 0xFF) != 0
        val codec = bb.get().toInt() and 0xFF
        val sampleRate = bb.int
        val audio = readBytesU32(bb) ?: return null
        return TtsAudioMsg(reqId, ok, codec, sampleRate, audio)
    }

    fun decodeAgentCmd(frame: ByteArray): AgentCmdMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 4) return null
        val reqId = bb.int
        val cmd = readStrU8(bb) ?: return null
        val arg = readStrU32(bb) ?: return null
        return AgentCmdMsg(reqId, cmd, arg)
    }

    fun decodeAgentSnap(frame: ByteArray): AgentSnapMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 6) return null
        val state = bb.get().toInt() and 0xFF
        val phase = bb.get().toInt() and 0xFF
        val step = bb.short.toInt() and 0xFFFF
        val maxSteps = bb.short.toInt() and 0xFFFF
        val channel = readStrU8(bb) ?: return null
        val statusLine = readStrU16(bb) ?: return null
        val promptText = readStrU16(bb) ?: return null
        val lastNotice = readStrU16(bb) ?: return null
        return AgentSnapMsg(state, phase, step, maxSteps, channel, statusLine, promptText, lastNotice)
    }

    fun decodeChatReq(frame: ByteArray): ChatReqMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 5) return null
        val reqId = bb.int
        val op = bb.get().toInt() and 0xFF
        val lang = readStrU8(bb) ?: return null
        val text = readStrU32(bb) ?: return null
        return ChatReqMsg(reqId, op, lang, text)
    }

    fun decodeChatResp(frame: ByteArray): ChatRespMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 6) return null
        val reqId = bb.int
        val ok = (bb.get().toInt() and 0xFF) != 0
        val flags = bb.get().toInt() and 0xFF
        val say = readStrU32(bb) ?: return null
        val task = readStrU16(bb) ?: return null
        val steer = readStrU16(bb) ?: return null
        return ChatRespMsg(
            reqId = reqId,
            ok = ok,
            endChat = (flags and CHAT_RESP_END_CHAT) != 0,
            lookCursor = (flags and CHAT_RESP_LOOK_CURSOR) != 0,
            say = say,
            task = task,
            steer = steer,
        )
    }

    fun decodeChatSnap(frame: ByteArray): ChatSnapMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 9) return null
        val active = (bb.get().toInt() and 0xFF) != 0
        val phase = bb.get().toInt() and 0xFF
        val taskRunning = (bb.get().toInt() and 0xFF) != 0
        val seq = bb.int
        val turnCount = bb.short.toInt() and 0xFFFF
        val lastUser = readStrU16(bb) ?: return null
        val lastRosie = readStrU16(bb) ?: return null
        val activeTask = readStrU16(bb) ?: return null
        return ChatSnapMsg(active, phase, taskRunning, seq, turnCount, lastUser, lastRosie, activeTask)
    }

    fun decodeSatHello(frame: ByteArray): SatHelloMsg? {
        val bb = payloadBuf(frame) ?: return null
        val room = readStrU8(bb) ?: return null
        val hw = readStrU8(bb) ?: return null
        if (bb.remaining() < 8) return null
        val caps = bb.int
        val dw = bb.short.toInt() and 0xFFFF
        val dh = bb.short.toInt() and 0xFFFF
        return SatHelloMsg(room, hw, caps, dw, dh)
    }

    fun decodeSpeakerCtx(frame: ByteArray): SpeakerCtxMsg? {
        val bb = payloadBuf(frame) ?: return null
        val name = readStrU8(bb) ?: return null
        if (bb.remaining() < 3) return null
        val role = bb.get().toInt() and 0xFF
        val halo = bb.get().toInt() and 0xFF
        val isCo = (bb.get().toInt() and 0xFF) != 0
        val lang = readStrU8(bb) ?: return null
        return SpeakerCtxMsg(name, role, halo, isCo, lang)
    }

    fun decodeOrbState(frame: ByteArray): OrbStateMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 4) return null
        val phase = bb.get().toInt() and 0xFF
        val halo = bb.get().toInt() and 0xFF
        val lo = bb.get().toInt() and 0xFF
        val hi = bb.get().toInt() and 0xFF
        val caption = readStrU8(bb) ?: return null
        return OrbStateMsg(phase, halo, lo, hi, caption)
    }

    fun decodeApprovalReq(frame: ByteArray): ApprovalReqMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 4) return null
        val reqId = bb.int
        val action = readStrU8(bb) ?: return null
        val target = readStrU16(bb) ?: return null
        val detail = readStrU16(bb) ?: return null
        val code = readStrU8(bb) ?: return null
        return ApprovalReqMsg(reqId, action, target, detail, code)
    }

    fun decodeApprovalResp(frame: ByteArray): ApprovalRespMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 5) return null
        val reqId = bb.int
        val approved = (bb.get().toInt() and 0xFF) != 0
        val code = readStrU8(bb) ?: return null
        return ApprovalRespMsg(reqId, approved, code)
    }

    fun decodeVaultQuery(frame: ByteArray): VaultQueryMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 4) return null
        val reqId = bb.int
        val query = readStrU16(bb) ?: return null
        return VaultQueryMsg(reqId, query)
    }

    fun decodeVaultResp(frame: ByteArray): VaultRespMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 5) return null
        val reqId = bb.int
        val ok = (bb.get().toInt() and 0xFF) != 0
        val results = readStrU32(bb) ?: return null
        return VaultRespMsg(reqId, ok, results)
    }

    fun decodeVaultBlobReq(frame: ByteArray): VaultBlobReqMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 21) return null
        val reqId = bb.int
        val op = bb.get().toInt() and 0xFF
        val offset = bb.long
        val totalSize = bb.long
        val meta = readStrU16(bb) ?: return null
        val data = readBytesU32(bb) ?: return null
        return VaultBlobReqMsg(reqId, op, offset, totalSize, meta, data)
    }

    fun decodeVaultBlobResp(frame: ByteArray): VaultBlobRespMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 22) return null
        val reqId = bb.int
        val op = bb.get().toInt() and 0xFF
        val ok = (bb.get().toInt() and 0xFF) != 0
        val offset = bb.long
        val totalSize = bb.long
        val meta = readStrU16(bb) ?: return null
        val data = readBytesU32(bb) ?: return null
        return VaultBlobRespMsg(reqId, op, ok, offset, totalSize, meta, data)
    }

    fun decodeScreenCtrl(frame: ByteArray): ScreenCtrlMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 14) return null
        val op = bb.get().toInt() and 0xFF
        val fps = bb.get().toInt() and 0xFF
        val qual = bb.get().toInt() and 0xFF
        val flags = bb.get().toInt() and 0xFF
        val maxDim = bb.short.toInt() and 0xFFFF
        val winId = bb.long
        val minBr = if (bb.remaining() >= 8) bb.int else 0
        val maxBr = if (bb.remaining() >= 4) bb.int else 0
        val cw = if (bb.remaining() >= 4) (bb.short.toInt() and 0xFFFF) else 0
        val ch = if (bb.remaining() >= 2) (bb.short.toInt() and 0xFFFF) else 0
        val netProf = if (bb.remaining() >= 2) (bb.get().toInt() and 0xFF) else 0
        val dispMode = if (bb.remaining() >= 1) (bb.get().toInt() and 0xFF) else 0
        return ScreenCtrlMsg(op, fps, qual, flags, maxDim, winId, minBr, maxBr, cw, ch, netProf, dispMode)
    }

    fun decodeScreenFrame(frame: ByteArray): ScreenFrameMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 42) return null
        val fseq = bb.int
        val flags = bb.get().toInt() and 0xFF
        val codec = bb.get().toInt() and 0xFF
        val srcW = bb.short.toInt() and 0xFFFF
        val srcH = bb.short.toInt() and 0xFFFF
        val streamW = bb.short.toInt() and 0xFFFF
        val streamH = bb.short.toInt() and 0xFFFF
        val rectX = bb.short.toInt() and 0xFFFF
        val rectY = bb.short.toInt() and 0xFFFF
        val rectW = bb.short.toInt() and 0xFFFF
        val rectH = bb.short.toInt() and 0xFFFF
        val cursorX = bb.short.toInt() and 0xFFFF
        val cursorY = bb.short.toInt() and 0xFFFF
        val capTs = bb.long
        val encUs = bb.int
        val data = readBytesU32(bb) ?: return null
        return ScreenFrameMsg(
            frameSeq = fseq,
            flags = flags,
            codec = codec,
            srcW = srcW,
            srcH = srcH,
            streamW = streamW,
            streamH = streamH,
            rectX = rectX,
            rectY = rectY,
            rectW = rectW,
            rectH = rectH,
            cursorX = cursorX,
            cursorY = cursorY,
            captureTsUs = capTs,
            encodeUs = encUs,
            data = data,
        )
    }

    fun decodeScreenAck(frame: ByteArray): ScreenAckMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 10) return null
        val ackSeq = bb.int
        val decUs = bb.int
        val fps = bb.get().toInt() and 0xFF
        val flags = bb.get().toInt() and 0xFF
        return ScreenAckMsg(ackSeq, decUs, fps, flags)
    }

    fun decodeRemoteInput(frame: ByteArray): RemoteInputMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 28) return null
        val reqId = bb.int
        val kind = bb.get().toInt() and 0xFF
        val button = bb.get().toInt() and 0xFF
        val xNorm = bb.short.toInt() and 0xFFFF
        val yNorm = bb.short.toInt() and 0xFFFF
        val x2Norm = bb.short.toInt() and 0xFFFF
        val y2Norm = bb.short.toInt() and 0xFFFF
        val dx = bb.short.toInt()
        val dy = bb.short.toInt()
        val winId = bb.long
        val text = readStrU16(bb) ?: return null
        return RemoteInputMsg(reqId, kind, button, xNorm, yNorm, x2Norm, y2Norm, dx, dy, winId, text)
    }

    fun decodeScreenWindows(frame: ByteArray): List<ScreenWindowItem>? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 2) return null
        val count = bb.short.toInt() and 0xFFFF
        if (count > SCREEN_MAX_WINDOWS) return null
        val list = ArrayList<ScreenWindowItem>(count)
        for (i in 0 until count) {
            if (bb.remaining() < 17) return null
            val winId = bb.long
            val focused = (bb.get().toInt() and 0xFF) != 0
            val x = bb.short.toInt()
            val y = bb.short.toInt()
            val w = bb.short.toInt() and 0xFFFF
            val h = bb.short.toInt() and 0xFFFF
            val appId = readStrU8(bb) ?: return null
            val title = readStrU8(bb) ?: return null
            list.add(ScreenWindowItem(winId, focused, x, y, w, h, appId, title))
        }
        return list
    }

    fun decodeMediaSetup(frame: ByteArray): MediaSetupMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 42) return null
        val codecMask = bb.get().toInt() and 0xFF
        val codecPref = bb.get().toInt() and 0xFF
        val flags = bb.get().toInt() and 0xFF
        val audioCodec = bb.get().toInt() and 0xFF
        val udpPort = bb.short.toInt() and 0xFFFF
        val udpSid = bb.int
        val key = ByteArray(32)
        bb.get(key)
        val lanIp = if (bb.hasRemaining()) readStrU8(bb).orEmpty() else ""
        val usbIp = if (bb.hasRemaining()) readStrU8(bb).orEmpty() else ""
        return MediaSetupMsg(
            codecMask = codecMask,
            codecPref = codecPref,
            flags = flags,
            audioCodec = audioCodec,
            udpPort = udpPort,
            udpSessionId = udpSid,
            udpKey = key,
            lanIp = lanIp,
            usbIp = usbIp,
        )
    }

    fun decodeScreenAudio(frame: ByteArray): ScreenAudioMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 12) return null
        val audioSeq = bb.int
        val sampleRate = bb.short.toInt() and 0xFFFF
        val channels = bb.get().toInt() and 0xFF
        val codec = bb.get().toInt() and 0xFF
        val dlen = bb.int
        if (dlen < 0 || dlen > 65536 || bb.remaining() < dlen) return null
        val data = ByteArray(dlen)
        if (dlen > 0) bb.get(data)
        return ScreenAudioMsg(audioSeq, sampleRate, channels, codec, data)
    }

    fun decodeClipboard(frame: ByteArray): ClipboardMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 5) return null
        val op = bb.get().toInt() and 0xFF
        val tlen = bb.int
        if (tlen < 0 || tlen > 65536 || bb.remaining() < tlen) return null
        val b = ByteArray(tlen)
        if (tlen > 0) bb.get(b)
        return ClipboardMsg(op = op, text = String(b, StandardCharsets.UTF_8))
    }

    fun encodeCursorShape(seq: Int, m: CursorShapeMsg): ByteArray? {
        val w = if (m.visible) m.width else 0
        val h = if (m.visible) m.height else 0
        if (w < 0 || h < 0 || w > 64 || h > 64) return null
        if ((w == 0) != (h == 0)) return null
        if (m.visible && (w == 0 || h == 0)) return null
        val pxBytes = w * h * 4
        if (pxBytes > 0 && m.rgba.size < pxBytes) return null
        val bb = alloc(MSG_CURSOR_SHAPE, 0, seq, 18 + pxBytes)
        bb.putLong(m.hash)
        bb.putShort(w.toShort())
        bb.putShort(h.toShort())
        bb.putShort(m.hotX.coerceIn(0, (w - 1).coerceAtLeast(0)).toShort())
        bb.putShort(m.hotY.coerceIn(0, (h - 1).coerceAtLeast(0)).toShort())
        bb.put(if (m.visible) 1 else 0)
        bb.put(0)
        if (pxBytes > 0) bb.put(m.rgba, 0, pxBytes)
        return bb.array()
    }

    fun decodeCursorShape(frame: ByteArray): CursorShapeMsg? {
        val bb = payloadBuf(frame) ?: return null
        if (bb.remaining() < 18) return null
        val hash = bb.long
        val w = bb.short.toInt() and 0xFFFF
        val h = bb.short.toInt() and 0xFFFF
        val hotX = bb.short.toInt()
        val hotY = bb.short.toInt()
        val visU8 = bb.get().toInt() and 0xFF
        bb.get() // reserved
        if (visU8 > 1) return null
        val visible = visU8 == 1
        if (w > 64 || h > 64) return null
        if ((w == 0) != (h == 0)) return null
        if (visible && (w == 0 || h == 0)) return null
        val pxBytes = if (visible) w * h * 4 else 0
        if (bb.remaining() != pxBytes) return null
        val rgba = ByteArray(pxBytes)
        if (pxBytes > 0) bb.get(rgba)
        return CursorShapeMsg(
            hash = hash,
            width = if (visible) w else 0,
            height = if (visible) h else 0,
            hotX = if (visible) hotX.coerceIn(0, (w - 1).coerceAtLeast(0)) else 0,
            hotY = if (visible) hotY.coerceIn(0, (h - 1).coerceAtLeast(0)) else 0,
            visible = visible,
            rgba = rgba,
        )
    }
}
