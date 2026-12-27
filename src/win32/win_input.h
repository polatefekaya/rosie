/* Native Windows 10/11 Virtual Input Backend (`RosieCuInputBackend` via Win32 `SendInput`).
 *
 * Implements the exact portable `RosieCuInputBackend` vtable on Windows:
 *   - Multi-monitor / high-DPI safe absolute pointer coordinates (`MOUSEEVENTF_VIRTUALDESK`)
 *   - Left / middle / right click, double-click, hover (`button == 0`), smooth drag + modifier
 *   - Vertical & horizontal scroll wheel (`MOUSEEVENTF_WHEEL` / `MOUSEEVENTF_HWHEEL`)
 *   - Full Unicode UTF-8 -> UTF-16 typing (`KEYEVENTF_UNICODE`, surrogate-pair safe)
 *   - Arbitrary key combos (`Ctrl+Shift+V`, `Alt+Tab`, `Win+D`, `F5`) via `rosie_platform_parse_key_combo`
 */
#ifndef ROSIE_WIN32_INPUT_H
#define ROSIE_WIN32_INPUT_H

#include "core/rosie_cu_exec.h"

#ifdef __cplusplus
extern "C" {
#endif

const RosieCuInputBackend *rosie_win_input_backend(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_INPUT_H */
