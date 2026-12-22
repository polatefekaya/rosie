/* Native Windows CPU-only openWakeWord ("Hey Volly") Voice Activation Engine (strict C17).
 *
 * Dynamically loads `onnxruntime.dll` at runtime (zero hard link dependency) and runs the
 * 3-stage openWakeWord pipeline on 16 kHz mono WASAPI capture (~1-2% CPU, 0% GPU/VRAM):
 *   1. melspectrogram.onnx
 *   2. embedding_model.onnx
 *   3. <wake_model>.onnx (default: hey_volly.onnx)
 */
#ifndef VOLLY_WIN_WAKE_H
#define VOLLY_WIN_WAKE_H

#include "core/volly_config.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*VollyWinWakeTriggerFn)(float score, void *userdata);

typedef struct VollyWinWake VollyWinWake;

VollyWinWake *volly_win_wake_create(void);
bool          volly_win_wake_start(
    VollyWinWake         *w,
    const VollyConfig    *cfg,
    const char           *mic_device,
    VollyWinWakeTriggerFn on_trigger,
    void                 *userdata
);
void          volly_win_wake_stop(VollyWinWake *w);
bool          volly_win_wake_is_running(const VollyWinWake *w);
void          volly_win_wake_destroy(VollyWinWake *w);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_WAKE_H */
