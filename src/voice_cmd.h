/* Compatibility bridge to pure-C17 core/volly_voice_cmd.h. */
#ifndef VOLLY_VOICE_CMD_H
#define VOLLY_VOICE_CMD_H

#include "core/volly_voice_cmd.h"

#define VOX_VCMD_NONE           VOLLY_VCMD_NONE
#define VOX_VCMD_LANG_TOGGLE    VOLLY_VCMD_LANG_TOGGLE
#define VOX_VCMD_LANG_PRIMARY   VOLLY_VCMD_LANG_PRIMARY
#define VOX_VCMD_LANG_SECONDARY VOLLY_VCMD_LANG_SECONDARY
#define VOX_VCMD_CANCEL         VOLLY_VCMD_CANCEL
#define VOX_VCMD_SEND_ONLY      VOLLY_VCMD_SEND_ONLY
#define VOX_VCMD_SEND_TRAILING  VOLLY_VCMD_SEND_TRAILING

typedef VollyVoiceCmdKind   VoxVoiceCmdKind;
typedef VollyVoiceCmdResult VoxVoiceCmdResult;

#define vox_voice_cmd_match volly_voice_cmd_match
#define vox_voice_cmd_clear volly_voice_cmd_clear

#endif /* VOLLY_VOICE_CMD_H */
