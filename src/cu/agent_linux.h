/* Native Linux Live Hybrid Agent Controller (`src/cu/agent_linux.{h,c}`).
 *
 * Bridges the pure-C17 `RosieAgent` core to real Linux desktop subsystems:
 *   - Window Manager : Hyprland (`hyprctl clients -j` / `focuswindow`), Sway/Niri fallback
 *   - Accessibility  : Live `AT-SPI2` focused-window tree (`a11y_atspi.c`)
 *   - Perception     : Zero-copy Wayland Vulkan Retina (`retina_wayland.c`) + `rosie_cu_tiles`
 *                      perceptual diff loop guard + `grim` fallback
 *   - Visual Fallback: Pure-C17 `rosie_cu_ground_run()` via resident Gemma 4 vision (0 extra VRAM)
 *   - Input          : Zero-root `zwlr_virtual_pointer_v1` + `wtype` (`input_wayland.c`)
 *   - Notifications  : Native D-Bus actionable notifications (`Approve` / `Deny` / `Stop`)
 *   - Runtime IPC    : Atomic `agent_state` + `agent_status.json` for CLI & voice routing
 */
#ifndef ROSIE_CU_AGENT_LINUX_H
#define ROSIE_CU_AGENT_LINUX_H

#include "config.h"
#include "core/rosie_agent.h"
#include "state.h"

#include <stdbool.h>

typedef struct RosieLinuxAgent RosieLinuxAgent;
typedef void (*RosieLinuxAgentUiCb)(const RosieAgentSnapshot *snap, void *userdata);

RosieLinuxAgent *rosie_linux_agent_new(const VoxConfig *cfg,
                                       const VoxPaths  *paths,
                                       RosieLinuxAgentUiCb on_ui_snap,
                                       void *userdata);
void             rosie_linux_agent_free(RosieLinuxAgent *la);

void rosie_linux_agent_update_config(RosieLinuxAgent *la, const VoxConfig *cfg);

/* Mission & live controls (thread-safe, callable from HUD, CLI IPC, D-Bus, or voice). */
bool            rosie_linux_agent_start(RosieLinuxAgent *la, const char *goal);
bool            rosie_linux_agent_skill_save(RosieLinuxAgent *la, const char *hint);
bool            rosie_linux_agent_skill_refine(RosieLinuxAgent *la, const char *query);
void            rosie_linux_agent_stop(RosieLinuxAgent *la);
void            rosie_linux_agent_pause(RosieLinuxAgent *la);
void            rosie_linux_agent_resume(RosieLinuxAgent *la);
bool            rosie_linux_agent_approve(RosieLinuxAgent *la);
bool            rosie_linux_agent_deny(RosieLinuxAgent *la);
bool            rosie_linux_agent_reply(RosieLinuxAgent *la, const char *text);
void            rosie_linux_agent_get_snapshot(RosieLinuxAgent *la, RosieAgentSnapshot *out);
RosieAgentState rosie_linux_agent_get_state(RosieLinuxAgent *la);

#endif /* ROSIE_CU_AGENT_LINUX_H */
