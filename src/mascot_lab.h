/* Interactive Side-by-Side Reactive Mascot Lab (`rosie mascot-lab`) for Linux Wayland.
 *
 * Opens a borderless 144 Hz transparent GTK4 + gtk4-layer-shell showcase comparing
 * Concept 1 (Hummingbird "V-Wing") and Concept 2 (Obsidian Sound-Wisp) side by side,
 * driven LIVE by your real PipeWire microphone (or toggleable simulated speech).
 */
#ifndef VOX_MASCOT_LAB_H
#define VOX_MASCOT_LAB_H

/* Launch the interactive side-by-side mascot showcase. Returns process exit code. */
int vox_mascot_lab_run(const char *config_path);

#endif /* VOX_MASCOT_LAB_H */
