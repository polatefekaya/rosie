/* Native GTK4 + gtk4-layer-shell frosted-obsidian History Picker UI for volly.
 *
 * Replaces external dmenu/rofi/fuzzel popups with volly's own borderless dark-glass
 * aesthetic + 3-color ambient glow, working identically across Hyprland, Sway, and Niri.
 */
#ifndef VOLLY_PICKER_H
#define VOLLY_PICKER_H

#include "config.h"
#include "state.h"

#include <stdbool.h>

/* Open the native frosted-glass interactive history picker overlay.
 * Returns a heap-allocated copy of the chosen dictation text (caller frees with g_free()),
 * or NULL if the user pressed Escape / cancelled.
 * Sets *copy_only_out = true if the user confirmed with Shift+Enter or Ctrl+C.
 */
char *vox_picker_select(
    const VoxConfig *cfg,
    const GPtrArray *entries,
    bool            *copy_only_out
);

#endif /* VOLLY_PICKER_H */
