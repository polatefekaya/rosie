/* Pure C17 Opt-in Hands-Free Voice Commands (zero GLib).
 *
 * Matches short exact standalone utterances ("switch language", "türkçe", "cancel dictation",
 * "send it", "gönder") and optional trailing send cues ("... send it", "... gönder bunu")
 * without ever hijacking normal conversational sentences.
 */
#ifndef ROSIE_CORE_VOICE_CMD_H
#define ROSIE_CORE_VOICE_CMD_H

#include "rosie_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_VCMD_NONE = 0,
    ROSIE_VCMD_LANG_TOGGLE,
    ROSIE_VCMD_LANG_PRIMARY,
    ROSIE_VCMD_LANG_SECONDARY,
    ROSIE_VCMD_CANCEL,
    ROSIE_VCMD_SEND_ONLY,     /* exact standalone "send it" / "gönder": press Enter without pasting */
    ROSIE_VCMD_SEND_TRAILING, /* trailing send cue: stripped_text holds text to paste + Enter */
    ROSIE_VCMD_REMEMBER_WORD, /* "remember word <X>" / "kelime ekle <X>": stripped_text holds <X> */
} RosieVoiceCmdKind;

typedef struct {
    RosieVoiceCmdKind kind;
    char             *stripped_text; /* owned by caller (free()) when kind == ROSIE_VCMD_SEND_TRAILING */
} RosieVoiceCmdResult;

/* Human-readable display name for ISO-639-1 language codes ("en" -> "English", "tr" -> "Türkçe"). */
const char *rosie_language_display_name(const char *code);

/* Inspect a raw/hallucination-cleaned transcript for an enabled voice command. */
RosieVoiceCmdResult rosie_voice_cmd_match(const RosieConfig *cfg, const char *text);

/* Release any heap string inside result. */
void rosie_voice_cmd_clear(RosieVoiceCmdResult *res);

/* Live Hybrid Agent voice command router (bilingual EN + TR):
 *   - Idle/Always : "agent <goal>" / "rosie do <goal>" / "ajan <hedef>" / "rosie yap <hedef>"
 *                   "agent hub" / "stop agent" / "pause agent" / "resume agent" / "tell agent <msg>"
 *   - Confirming  : "approve" / "yes" / "onayla" / "evet" -> APPROVE; "deny" / "no" / "hayır" -> DENY
 *   - Asking      : ANY spoken utterance routes directly as REPLY instead of pasting into an app!
 */
typedef enum {
    ROSIE_AVCMD_NONE = 0,
    ROSIE_AVCMD_RUN,
    ROSIE_AVCMD_HUB,
    ROSIE_AVCMD_STOP,
    ROSIE_AVCMD_PAUSE,
    ROSIE_AVCMD_RESUME,
    ROSIE_AVCMD_APPROVE,
    ROSIE_AVCMD_DENY,
    ROSIE_AVCMD_REPLY,
    ROSIE_AVCMD_STEER,
    ROSIE_AVCMD_CHAT_START,
    ROSIE_AVCMD_CHAT_END,
    ROSIE_AVCMD_LOOK_CURSOR,
    ROSIE_AVCMD_SKILL_SAVE,
    ROSIE_AVCMD_SKILL_REFINE,
    ROSIE_AVCMD_SKIP_PHASE,
    ROSIE_AVCMD_RETRY_PHASE,
    ROSIE_AVCMD_RESUME_QUEUE
} RosieAgentVoiceCmd;

RosieAgentVoiceCmd rosie_voice_cmd_match_agent(const char *text,
                                               const char *agent_state,
                                               char *arg_out, size_t arg_cap);

/* True if `text` is a short standalone exit/stop phrase while Voice Chat is active
 * (e.g. "bye", "exit", "stop", "never mind", "kapat", "görüşürüz") — never hijacks
 * normal multi-word conversational sentences! */
bool rosie_voice_cmd_is_chat_exit(const char *text);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_VOICE_CMD_H */
