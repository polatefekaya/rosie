/* Native Windows DXGI Desktop Duplication Zero-Copy Capture (`src/win32/win_capture_dxgi.{h,cpp}`).
 *
 * Captures the primary desktop directly into an `ID3D11Texture2D` sitting in GPU VRAM using
 * Windows 10/11 `IDXGIOutputDuplication` (~0.3 ms GPU capture, zero GDI BitBlt stall!), and
 * exports it via the universal `RosieGpuFrame` (`ROSIE_GPU_FRAME_D3D11`) descriptor for
 * zero-copy Media Foundation encoding, with automatic staging fallback if needed.
 */
#ifndef ROSIE_WIN32_CAPTURE_DXGI_H
#define ROSIE_WIN32_CAPTURE_DXGI_H

#include "core/rosie_video_enc.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieWinDxgiCapture RosieWinDxgiCapture;

RosieWinDxgiCapture *rosie_win_dxgi_capture_create(void);
void                 rosie_win_dxgi_capture_destroy(RosieWinDxgiCapture *cap);

/* Target a specific Windows display device (e.g. "\\\\.\\DISPLAY2" for 2nd-monitor Extend mode);
 * pass NULL or "" to restore primary monitor (output 0). */
void rosie_win_dxgi_capture_set_output(RosieWinDxgiCapture *cap, const char *device_name);

/* Acquire latest desktop frame directly as an `ID3D11Texture2D` in GPU VRAM.
 * Caller releases `*out` with `rosie_gpu_frame_release(out)`. */
bool rosie_win_dxgi_capture_grab_gpu(RosieWinDxgiCapture *cap,
                                     RosieGpuFrame       *out,
                                     int32_t             *origin_x_out,
                                     int32_t             *origin_y_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_CAPTURE_DXGI_H */
