/* Native Windows 1:1 Twin of Volly's Linux Interactive History Picker (`Ctrl + Alt + H`).
 *
 * Matches src/picker.c:
 *  - Edge-anchored frosted DWM Acrylic smoked-obsidian search pill (`340x46`)
 *  - Depth-of-field smoothly blurred & scaled history wheel (2-pass separable box blur!)
 *  - Word-prefix search with soft luminous glow aura under matched words (no yellow highlight)
 *  - All 7 screen positions & orientations (reverses upward on bottom, cascades downward on top)
 *  - Enter pastes into previous window; Shift+Enter / Ctrl+C copies only; Esc cancels.
 */
#ifndef VOLLY_WIN_PICKER_H
#define VOLLY_WIN_PICKER_H

#include "core/volly_config.h"
#include "core/volly_history.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Open modal interactive History Picker and return selected UTF-8 text (caller frees with free()),
 * or NULL if cancelled with Esc. Sets `*copy_only_out = true` if Shift+Enter or Ctrl+C was pressed.
 */
char *volly_win_picker_select(
    HINSTANCE          hinst,
    const VollyConfig *cfg,
    const char        *active_lang,
    const VollyVec    *entries,
    bool              *copy_only_out
);

/* Render a deterministic visual verification BMP of the Windows History Picker. */
bool volly_win_picker_render_snapshot_bmp(
    HINSTANCE          hinst,
    const VollyConfig *cfg,
    const char        *active_lang,
    const VollyVec    *entries,
    const char        *query,
    const char        *bmp_path
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_PICKER_H */
