/* Pluggable ASR daemon interface (Dependency Inversion Principle in C17).
 *
 * The active implementation is selected at compile time in build.conf (ASR_BACKEND).
 * Core HUD and CLI modules talk only to this small vtable.
 */
#ifndef ROSIE_ASR_H
#define ROSIE_ASR_H

#include "config.h"
#include "core/rosie_mascot.h"
#include "preview/preview.h"
#include "state.h"

#include <stdbool.h>

typedef enum {
    VOX_ASR_IDLE = 0,
    VOX_ASR_RECORDING,
    VOX_ASR_TRANSCRIBING,
    VOX_ASR_STOPPED,
} VoxAsrState;

/* Direct in-process audio-level callback for built-in ASR (avoids external audio.sock). */
typedef void (*VoxAsrAudioLevelCb)(float lo, float hi, float db, void *userdata);

/* Optional post-delivery dictation PCM callback (fires AFTER text is pasted -> 0 ms latency!).
 * Used by Rosie's Speaker Identity Core to silently learn & adapt the owner's ("You") voiceprint. */
typedef void (*VoxAsrAudioDoneCb)(const float *pcm, size_t n_samples, void *userdata);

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

    /* Optional in-process daemon hooks (non-NULL for ASR_BACKEND=builtin). */
    void       *(*daemon_start)(const VoxConfig *cfg, const VoxPaths *paths,
                                VoxPreviewEngine *preview,
                                VoxAsrAudioLevelCb level_cb, void *level_userdata);
    void        (*daemon_reload)(void *handle, const VoxConfig *cfg);
    void        (*daemon_stop)(void *handle);
    bool        (*daemon_get_mascot_audio)(void *handle, RosieMascotAudioFrame *out);
    void        (*daemon_set_audio_done_cb)(void *handle, VoxAsrAudioDoneCb cb, void *userdata);
} VoxAsrBackend;

/* Provided by whichever src/asr/asr_<ASR_BACKEND>.c is compiled in. */
const VoxAsrBackend *vox_asr_backend(void);

/* Parse a textual state string ("idle", "recording", "transcribing", "stopped"). */
VoxAsrState vox_asr_parse_state(const char *s);

#endif /* ROSIE_ASR_H */
