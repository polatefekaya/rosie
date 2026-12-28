/* Native 144 Hz No Man's Sky–inspired Quick-Settings HUD for Rosie (GTK4 + layer-shell).
 *
 * Zero nested cards, zero dialog chrome — one frosted smoked-obsidian category rail blooming
 * out of Rosie's bezel-welded ambient glow, with floating Level 2 option wheel & Level 3
 * live value scrubber (including a real-time PipeWire mic dB meter for Noise Gate tuning!).
 */
#ifndef ROSIE_SETTINGS_H
#define ROSIE_SETTINGS_H

#include "config.h"

#include <stdbool.h>

/* Launch the unified Game-Style Rosie Hub & Quick-Settings HUD:
 *  - `start_in_settings == false`: opens Hub Home (5 pillars + Esc-back from Settings)
 *  - `start_in_settings == true` : opens directly into Settings (`Esc` steps back to Hub Home)
 * Writes changes atomically to `config_path` in real time so the daemon hot-reloads immediately.
 */
int vox_settings_run_ex(const char *config_path, bool start_in_settings);

/* Default entry point: opens Rosie Main Menu Hub (`start_in_settings = false`). */
int vox_settings_run(const char *config_path);

#endif /* ROSIE_SETTINGS_H */
