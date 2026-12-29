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

typedef void (*RosieModelStudioCloseCb)(void *userdata);

void rosie_model_studio_open(GtkApplication *app, const VoxConfig *cfg,
                             RosieModelStudioCloseCb on_close, void *on_close_ud);

#endif /* ROSIE_MODEL_STUDIO_H */
