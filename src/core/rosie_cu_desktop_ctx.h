/* Pure C17 Portable Desktop Context & Planner Frame Geometry Helpers.
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — shared identically by
 * Linux (`agent_linux.c`), Windows (`src/win32/`), and remote thin-client hosts!
 */
#ifndef ROSIE_CORE_CU_DESKTOP_CTX_H
#define ROSIE_CORE_CU_DESKTOP_CTX_H

#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Compute aspect-preserving target dimensions (never distorted square!) for multimodal step planner.
 * Uses `max_edge = 1280` when A11y tree is sparse (<3 nodes) and `1120` otherwise. */
void rosie_cu_planner_frame_dims(int32_t src_w, int32_t src_h, bool sparse_a11y,
                                 int32_t *out_w, int32_t *out_h);

/* True if `app_id` / window class identifies a desktop web browser (Chromium/Firefox/Zen/Brave/etc). */
bool rosie_cu_app_is_browser(const char *app_id);

/* Format live desktop context (`ACTIVE_APP`, `ACTIVE_WINDOW_TITLE`, `OPEN_WINDOWS`, optional
 * `ACTIVE_URL` & `OPEN_TABS`) into a compact prompt block usable by Chat on any OS. */
size_t rosie_cu_format_desktop_context(
    const char             *active_app,
    const char             *active_title,
    const char             *open_windows_list,
    const RosieSceneGraph  *browser_scene_opt,
    char                   *out,
    size_t                  out_cap
);

/* Parse optional modifier/button prefix on a DRAG spec:
 * e.g. "shift+middle:500,400" -> mod_out="shift", button_out=2, target_out="500,400".
 * Plain "500,400" or "volume slider" -> mod_out="", button_out=1, target_out=input. */
void rosie_cu_parse_drag_spec(
    const char *raw_spec,
    char       *mod_out,
    size_t      mod_cap,
    int        *button_out,
    char       *target_out,
    size_t      target_cap
);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_DESKTOP_CTX_H */
