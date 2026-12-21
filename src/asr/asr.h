/* Pluggable ASR daemon interface (Dependency Inversion Principle in C17).
 *
 * The active implementation is selected at compile time in build.conf (ASR_BACKEND).
 * Core HUD and CLI modules talk only to this small vtable.
 */
#ifndef VOXGLOW_ASR_H
#define VOXGLOW_ASR_H

#include "state.h"

#include <stdbool.h>

typedef enum {
    VOX_ASR_IDLE = 0,
    VOX_ASR_RECORDING,
    VOX_ASR_TRANSCRIBING,
    VOX_ASR_STOPPED,
} VoxAsrState;

typedef struct {
    const char *name;
    VoxAsrState (*get_state)(const VoxPaths *paths);
    bool        (*start_recording)(void);
    bool        (*stop_recording)(void);
    bool        (*toggle_recording)(void);
    bool        (*cancel_recording)(void);
    int         (*max_duration_secs)(void);
    bool        (*set_language)(const VoxPaths *paths, const char *lang);
    bool        (*check_health)(char *detail_out, size_t detail_cap);
} VoxAsrBackend;

/* Provided by whichever src/asr/asr_<ASR_BACKEND>.c is compiled in. */
const VoxAsrBackend *vox_asr_backend(void);

/* Parse a textual state string ("idle", "recording", "transcribing", "stopped"). */
VoxAsrState vox_asr_parse_state(const char *s);

#endif /* VOXGLOW_ASR_H */
