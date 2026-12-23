/* Native Windows 144 Hz GPU Ambient-Glow Dictation HUD (DirectComposition + Direct2D + DirectWrite). */
#ifndef ROSIE_WIN_HUD_H
#define ROSIE_WIN_HUD_H

#include "core/rosie_config.h"
#include "core/rosie_glow.h"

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
} RosieWinCaptionWord;

typedef struct RosieWinHud RosieWinHud;

RosieWinHud *rosie_win_hud_create(HINSTANCE hinst, const RosieConfig *cfg);
void         rosie_win_hud_destroy(RosieWinHud *hud);

void rosie_win_hud_set_mode(RosieWinHud *hud, RosieGlowMode mode, bool edit_mode);
void rosie_win_hud_set_level(RosieWinHud *hud, float voice_level);
void rosie_win_hud_set_caption(RosieWinHud *hud, const char *utf8_text);
void rosie_win_hud_set_kinetic_caption(
    RosieWinHud               *hud,
    const RosieWinCaptionWord *words,
    size_t                     count,
    RosieExpressiveMode        expr_mode
);
void rosie_win_hud_set_stage(RosieWinHud *hud, const char *utf8_stage);
void rosie_win_hud_show_lang_badge(
    RosieWinHud       *hud,
    const char        *from_code,
    const char        *to_code,
    const RosieConfig *cfg
);
void rosie_win_hud_reload_config(RosieWinHud *hud, const RosieConfig *cfg);

/* Hardware-VSync animation pump called from WinMain (returns true while animating). */
bool rosie_win_hud_is_animating(const RosieWinHud *hud);
bool rosie_win_hud_tick(RosieWinHud *hud);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_HUD_H */
