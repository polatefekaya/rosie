/* Native Windows 1:1 Twin of Volly's Linux Ambient-Glow HUD.
 *
 * Implements:
 *  - Real Windows 10/11 DWM Acrylic Frosted Glass Blur on the pill window (two-window sync)
 *  - Full expressive volume-mapped kinetic captions (16..29px S-curve, weight 400..800, multi-line)
 *  - All 7 positions & orientations (bottom/top/left/right/center, captions flip when top-anchored)
 *  - All modes & animations: Recording, Polishing, Voice Edit (gold-rose), Paused, Language Switch
 *    vertical slot-roller (`[ TR ] · Türkçe`), and Warning hairline progress bar.
 */
#ifndef VOLLY_WIN_HUD_H
#define VOLLY_WIN_HUD_H

#include "core/volly_config.h"
#include "core/volly_glow.h"

#include <stdbool.h>
#include <stddef.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *text;
    float       u_start;
    float       u_peak;
    float       u_end;
} VollyWinCaptionWord;

typedef struct VollyWinHud VollyWinHud;

VollyWinHud *volly_win_hud_create(HINSTANCE hinst, const VollyConfig *cfg);
void         volly_win_hud_destroy(VollyWinHud *hud);

void volly_win_hud_set_mode(VollyWinHud *hud, VollyGlowMode mode, bool edit_mode);
void volly_win_hud_set_level(VollyWinHud *hud, float voice_level);
void volly_win_hud_set_caption(VollyWinHud *hud, const char *utf8_text);
void volly_win_hud_set_kinetic_caption(
    VollyWinHud               *hud,
    const VollyWinCaptionWord *words,
    size_t                     count,
    VollyExpressiveMode        expr_mode
);
void volly_win_hud_set_stage(VollyWinHud *hud, const char *utf8_stage);
void volly_win_hud_show_lang_badge(
    VollyWinHud       *hud,
    const char        *from_code,
    const char        *to_code,
    const VollyConfig *cfg
);
void volly_win_hud_reload_config(VollyWinHud *hud, const VollyConfig *cfg);

/* Shared helper: enable native Windows 10/11 DWM Acrylic frosted blur on a rounded pill window. */
void volly_win_enable_acrylic_blur(HWND hwnd, uint32_t abgr_tint);

/* Deterministic offline snapshot renderer (simulates frosted backdrop blur when DWM is absent in Wine). */
bool volly_win_hud_render_snapshot_bmp(
    VollyWinHud *hud,
    double       anim_time,
    int          timer_secs,
    double       lang_progress,
    const char  *bmp_path
);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_HUD_H */
