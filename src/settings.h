/* Native 144 Hz No Man's Sky–inspired Quick-Settings HUD for Volly (GTK4 + layer-shell).
 *
 * Zero nested cards, zero dialog chrome — one frosted smoked-obsidian category rail blooming
 * out of Volly's bezel-welded ambient glow, with floating Level 2 option wheel & Level 3
 * live value scrubber (including a real-time PipeWire mic dB meter for Noise Gate tuning!).
 */
#ifndef VOLLY_SETTINGS_H
#define VOLLY_SETTINGS_H

#include "config.h"

/* Launch the interactive Quick-Settings HUD; writes changes atomically to `config_path`
 * in real time so the running daemon hot-reloads immediately. Returns 0 on normal exit.
 */
int vox_settings_run(const char *config_path);

#endif /* VOLLY_SETTINGS_H */
