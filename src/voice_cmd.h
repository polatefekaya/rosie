/* Compatibility bridge to pure-C17 core/rosie_voice_cmd.h. */
#ifndef ROSIE_VOICE_CMD_H
#define ROSIE_VOICE_CMD_H

#include "core/rosie_voice_cmd.h"

#define VOX_VCMD_NONE           ROSIE_VCMD_NONE
#define VOX_VCMD_LANG_TOGGLE    ROSIE_VCMD_LANG_TOGGLE
#define VOX_VCMD_LANG_PRIMARY   ROSIE_VCMD_LANG_PRIMARY
#define VOX_VCMD_LANG_SECONDARY ROSIE_VCMD_LANG_SECONDARY
#define VOX_VCMD_CANCEL         ROSIE_VCMD_CANCEL
#define VOX_VCMD_SEND_ONLY      ROSIE_VCMD_SEND_ONLY
#define VOX_VCMD_SEND_TRAILING  ROSIE_VCMD_SEND_TRAILING

typedef RosieVoiceCmdKind   VoxVoiceCmdKind;
typedef RosieVoiceCmdResult VoxVoiceCmdResult;

#define vox_voice_cmd_match rosie_voice_cmd_match
#define vox_voice_cmd_clear rosie_voice_cmd_clear

#endif /* ROSIE_VOICE_CMD_H */
