/* Native Windows 144 Hz GPU Ambient-Glow Dictation HUD (DirectComposition + Direct2D + DirectWrite). */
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

/* Hardware-VSync animation pump called from WinMain (returns true while animating). */
bool volly_win_hud_is_animating(const VollyWinHud *hud);
bool volly_win_hud_tick(VollyWinHud *hud);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_HUD_H */
