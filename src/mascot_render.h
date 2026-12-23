/* Pure Cairo architectural monoline renderer for Volly's parametric Wild Rose (zero GTK ownership).
 *
 * Strictly zero AI slop:
 *   - No neon halos, no sparkles, no 3D glossy orbs, no rainbow gradients.
 *   - Pure uniform-stroke geometric monoline craft (optical stroke compensation down to 18 px icons).
 *   - Supports pure Swiss Monochrome OR ultra-restrained Botanical Accent (tiny stamen & active hint).
 */
#ifndef VOX_MASCOT_RENDER_H
#define VOX_MASCOT_RENDER_H

#include "core/volly_mascot.h"
#include "theme.h"

#include <cairo.h>
#include <stdbool.h>

/* Render the parametric Wild Rose (and its continuous ✓ / || / × morphs) at (cx, cy) with `radius`.
 *  - `use_accent == false`: pure high-contrast monochrome chalk ink (`#F4F6FA`).
 *  - `use_accent == true` : chalk-white petals with a subtle desaturated botanical crimson/accent center.
 */
void vox_render_mascot_rose(
    cairo_t               *cr,
    double                 cx,
    double                 cy,
    double                 radius,
    const VollyMascotPose *pose,
    const VoxRgb          *accent_opt,
    bool                   use_accent
);

#endif /* VOX_MASCOT_RENDER_H */
