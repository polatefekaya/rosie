/* Native 144 Hz Borderless Meeting Vault & Frosted Reader Overlay (Surface B).
 *
 * Seamlessly paired with `Ctrl+Alt+H` History Picker via `Tab` (Dictations <-> Meetings)
 * and directly launchable via `rosie meeting pick`.
 */
#ifndef ROSIE_MEETING_VAULT_H
#define ROSIE_MEETING_VAULT_H

#include "config.h"

#include <stdbool.h>

typedef enum {
    VOX_VAULT_CLOSED = 0,
    VOX_VAULT_COPIED,           /* User copied summary / actions to clipboard */
    VOX_VAULT_SWITCH_DICTATIONS,/* User pressed Tab to switch to Dictations History Picker */
} VoxVaultResult;

/* Open the 144 Hz Wayland Meeting Vault overlay.
 * If `copied_text_out` is non-NULL and result == VOX_VAULT_COPIED, receives heap char* (g_free()).
 */
VoxVaultResult vox_meeting_vault_open(const VoxConfig *cfg, char **copied_text_out);

#endif /* ROSIE_MEETING_VAULT_H */
