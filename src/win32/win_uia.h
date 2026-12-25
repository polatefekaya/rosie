/* Native Windows UI Automation (IUIAutomation COM) Actionable Accessibility Bridge.
 *
 * Implements the exact portable `RosieCuA11yBackend` vtable on Windows 10/11 across
 * Win32, WPF, WinUI 3, UWP, Qt, Electron, and Chromium apps:
 *   - `snapshot_focused`: walks active HWND UIA ControlView tree into `RosieSceneGraph`
 *   - `invoke_action`   : background-safe `InvokePattern` / `TogglePattern` / `SelectionItemPattern`
 *   - `set_text`        : direct background `ValuePattern::SetValue` without stealing focus/cursor
 */
#ifndef ROSIE_WIN32_UIA_H
#define ROSIE_WIN32_UIA_H

#include "core/rosie_cu_scene.h"

#ifdef __cplusplus
extern "C" {
#endif

const RosieCuA11yBackend *rosie_win_uia_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_UIA_H */
