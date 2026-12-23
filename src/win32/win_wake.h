/* Native Windows CPU-only openWakeWord ("Hey Rosie") Voice Activation Engine (strict C17).
 *
 * Dynamically loads `onnxruntime.dll` at runtime (zero hard link dependency) and runs the
 * 3-stage openWakeWord pipeline on 16 kHz mono WASAPI capture (~1-2% CPU, 0% GPU/VRAM):
 *   1. melspectrogram.onnx
 *   2. embedding_model.onnx
 *   3. <wake_model>.onnx (default: hey_rosie.onnx)
 */
#ifndef ROSIE_WIN_WAKE_H
#define ROSIE_WIN_WAKE_H

#include "core/rosie_config.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*RosieWinWakeTriggerFn)(float score, void *userdata);

typedef struct RosieWinWake RosieWinWake;

RosieWinWake *rosie_win_wake_create(void);
bool          rosie_win_wake_start(
    RosieWinWake         *w,
    const RosieConfig    *cfg,
    const char           *mic_device,
    RosieWinWakeTriggerFn on_trigger,
    void                 *userdata
);
void          rosie_win_wake_stop(RosieWinWake *w);
bool          rosie_win_wake_is_running(const RosieWinWake *w);
void          rosie_win_wake_destroy(RosieWinWake *w);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_WAKE_H */
