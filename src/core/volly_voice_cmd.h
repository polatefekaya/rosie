/* Pure C17 Opt-in Hands-Free Voice Commands (zero GLib).
 *
 * Matches short exact standalone utterances ("switch language", "türkçe", "cancel dictation",
 * "send it", "gönder") and optional trailing send cues ("... send it", "... gönder bunu")
 * without ever hijacking normal conversational sentences.
 */
#ifndef VOLLY_CORE_VOICE_CMD_H
#define VOLLY_CORE_VOICE_CMD_H

#include "volly_config.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    VOLLY_VCMD_NONE = 0,
    VOLLY_VCMD_LANG_TOGGLE,
    VOLLY_VCMD_LANG_PRIMARY,
    VOLLY_VCMD_LANG_SECONDARY,
    VOLLY_VCMD_CANCEL,
    VOLLY_VCMD_SEND_ONLY,     /* exact standalone "send it" / "gönder": press Enter without pasting */
    VOLLY_VCMD_SEND_TRAILING, /* trailing send cue: stripped_text holds text to paste + Enter */
    VOLLY_VCMD_REMEMBER_WORD, /* "remember word <X>" / "kelime ekle <X>": stripped_text holds <X> */
} VollyVoiceCmdKind;

typedef struct {
    VollyVoiceCmdKind kind;
    char             *stripped_text; /* owned by caller (free()) when kind == VOLLY_VCMD_SEND_TRAILING */
} VollyVoiceCmdResult;

/* Human-readable display name for ISO-639-1 language codes ("en" -> "English", "tr" -> "Türkçe"). */
const char *volly_language_display_name(const char *code);

/* Inspect a raw/hallucination-cleaned transcript for an enabled voice command. */
VollyVoiceCmdResult volly_voice_cmd_match(const VollyConfig *cfg, const char *text);

/* Release any heap string inside result. */
void volly_voice_cmd_clear(VollyVoiceCmdResult *res);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_VOICE_CMD_H */
