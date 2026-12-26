/* Unified Rosie Live Agent HUD — built directly on the shared `ui_pill` + `rosie_dock`
 * component used by Quick Settings (`settings.c`) and Meeting Hub (`meeting_hud.c`).
 *
 * ZERO foreign UI:
 *   - Exact 1440x440 Vulkan 144 Hz GPU-upscaled 3-color ambient glow (`vox_dock_snapshot_glow`)
 *   - Exact 46px frosted smoked-obsidian pill (`vox_dock_build_pill_css`, `rosie-hud` blur)
 *   - Click-through while following a running mission (so the agent can click the desktop freely)
 *   - Exclusive focus + macOS Dock rail for Tier-2 Confirm (`Approve / Deny / Stop`),
 *     inline glass reply/steer input for `ASK`, and `rosie agent hub` launcher/controls
 *   - 0.00% idle CPU when hidden (frame tick detached completely!)
 */
#ifndef ROSIE_AGENT_HUD_H
#define ROSIE_AGENT_HUD_H

#include "config.h"
#include "core/rosie_tts.h"
#include "cu/agent_linux.h"
#include "theme.h"

#include <gtk/gtk.h>

typedef struct VoxAgentHud VoxAgentHud;

VoxAgentHud *vox_agent_hud_new(GtkApplication  *app,
                               RosieLinuxAgent *agent,
                               const VoxConfig *cfg,
                               const VoxTheme  *theme);
void         vox_agent_hud_free(VoxAgentHud *hud);

/* Optional: bind Rosie's local TTS engine so the Wild Rose mascot animates live while speaking! */
void vox_agent_hud_set_tts(VoxAgentHud *hud, RosieTts *tts);

void vox_agent_hud_update_theme(VoxAgentHud *hud, const VoxConfig *cfg, const VoxTheme *theme);

/* Called on GTK main thread whenever `RosieAgent` emits a new mission snapshot. */
void vox_agent_hud_on_snapshot(VoxAgentHud *hud, const RosieAgentSnapshot *snap);

/* Open/toggle the interactive Agent Dock Hub (Launch mission when idle, Steer/Pause/Stop when active). */
void vox_agent_hud_toggle_hub(VoxAgentHud *hud);

/* Temporarily make Agent HUD / ripple / guide overlays transparent during vision capture. */
bool vox_agent_hud_set_capture_veil(VoxAgentHud *hud, bool veiled);

#endif /* ROSIE_AGENT_HUD_H */
