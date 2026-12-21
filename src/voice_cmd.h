/* Optional hands-free voice commands ([commands] in config.toml, opt-in).
 *
 * Matches short exact standalone utterances (e.g. "switch language", "türkçe", "cancel dictation")
 * and optional trailing send cues (e.g. "... send it", "... gönder bunu") without ever hijacking
 * normal conversational sentences.
 */
#ifndef VOLLY_VOICE_CMD_H
#define VOLLY_VOICE_CMD_H

#include "config.h"

typedef enum {
    VOX_VCMD_NONE = 0,
    VOX_VCMD_LANG_TOGGLE,
    VOX_VCMD_LANG_PRIMARY,
    VOX_VCMD_LANG_SECONDARY,
    VOX_VCMD_CANCEL,
    VOX_VCMD_SEND_ONLY,     /* exact standalone "send it" / "gönder": press Enter without pasting text */
    VOX_VCMD_SEND_TRAILING, /* matched trailing send cue; stripped_text holds text to paste + Enter */
} VoxVoiceCmdKind;

typedef struct {
    VoxVoiceCmdKind kind;
    char           *stripped_text; /* owned by caller (g_free) when kind == VOX_VCMD_SEND_TRAILING */
} VoxVoiceCmdResult;

/* Inspect a raw/hallucination-cleaned transcript for an enabled voice command. */
VoxVoiceCmdResult vox_voice_cmd_match(const VoxConfig *cfg, const char *text);

/* Release any heap string inside result. */
void vox_voice_cmd_clear(VoxVoiceCmdResult *res);

#endif /* VOLLY_VOICE_CMD_H */
