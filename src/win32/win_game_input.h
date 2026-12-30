/* Native Windows Gaming Input Backend (`src/win32/win_game_input.{h,c}`).
 *
 * Zero-sleep `SendInput` (Set-1 hardware scancodes + raw FPS relative mouse deltas) PLUS
 * zero-link-dependency dynamic runtime `ViGEmClient.dll` loader supporting up to 4 virtual
 * Xbox 360 & DualShock 4 controllers with real bidirectional haptic rumble!
 */
#ifndef ROSIE_WIN32_GAME_INPUT_H
#define ROSIE_WIN32_GAME_INPUT_H

#include "core/rosie_game_input.h"

typedef struct RosieWinGameInput RosieWinGameInput;

RosieWinGameInput           *rosie_win_game_input_new(void);
void                         rosie_win_game_input_free(RosieWinGameInput *gi);
const RosieGameInputBackend *rosie_win_game_input_backend(RosieWinGameInput *gi);

#endif /* ROSIE_WIN32_GAME_INPUT_H */
