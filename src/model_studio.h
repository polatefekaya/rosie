/* Native GTK4 Model Studio (`src/model_studio.{h,c}`).
 *
 * Clean, borderless 3-tab editor (Bindings · Models · Providers) driven 100% by the
 * portable pure-C17 `RosieModelRegistry` and declarative `rosie_model_build_controls()`.
 * Strictly NEVER displays a "Text" capability button — text is always automatic.
 */
#ifndef ROSIE_MODEL_STUDIO_H
#define ROSIE_MODEL_STUDIO_H

#include "config.h"

#include <gtk/gtk.h>

void rosie_model_studio_open(GtkWindow *parent, const VoxConfig *cfg);

#endif /* ROSIE_MODEL_STUDIO_H */
