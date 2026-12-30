/* Universal Linux `/dev/uinput` Gaming Input Backend (`src/cu/game_input_linux.{h,c}`).
 *
 * Works across EVERY Linux desktop & compositor (Hyprland, Sway, Niri, River, GNOME, KDE, X11)
 * with zero compositor dependencies: lazy virtual keyboard + raw FPS relative mouse + up to 4
 * Xbox 360 / DualShock 4 gamepads with real kernel `EV_FF` force-feedback rumble!
 */
#ifndef ROSIE_CU_GAME_INPUT_LINUX_H
#define ROSIE_CU_GAME_INPUT_LINUX_H

#include "core/rosie_game_input.h"

typedef struct RosieLinuxGameInput RosieLinuxGameInput;

RosieLinuxGameInput *rosie_linux_game_input_new(void);
void                 rosie_linux_game_input_free(RosieLinuxGameInput *gi);
const RosieGameInputBackend *rosie_linux_game_input_backend(RosieLinuxGameInput *gi);

#endif /* ROSIE_CU_GAME_INPUT_LINUX_H */
