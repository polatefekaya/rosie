/* GTK4 + gtk4-layer-shell 9-position floating overlay HUD (0% idle CPU). */
#ifndef VOXGLOW_HUD_H
#define VOXGLOW_HUD_H

#include <stdbool.h>

typedef struct {
    const char *config_path;
    const char *position_override;
    const char *palette_override;
    bool        preview_mode;
} VoxHudOptions;

/* Launch the GTK4 overlay daemon (or visual preview showcase). Returns process exit code. */
int vox_hud_run(const VoxHudOptions *opts);

#endif /* VOXGLOW_HUD_H */
