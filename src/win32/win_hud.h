/* Native Windows Borderless Per-Pixel-Alpha Ambient-Glow HUD (UpdateLayeredWindow + volly_glow.c). */
#ifndef VOLLY_WIN_HUD_H
#define VOLLY_WIN_HUD_H

#include "core/volly_config.h"
#include "core/volly_glow.h"

#include <stdbool.h>
#include <windows.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct VollyWinHud VollyWinHud;

VollyWinHud *volly_win_hud_create(HINSTANCE hinst, const VollyConfig *cfg);
void         volly_win_hud_destroy(VollyWinHud *hud);

void volly_win_hud_set_mode(VollyWinHud *hud, VollyGlowMode mode, bool edit_mode);
void volly_win_hud_set_level(VollyWinHud *hud, float voice_level);
void volly_win_hud_set_caption(VollyWinHud *hud, const char *utf8_text);
void volly_win_hud_set_stage(VollyWinHud *hud, const char *utf8_stage);
void volly_win_hud_show_lang_badge(VollyWinHud *hud, const char *lang_code, const VollyConfig *cfg);
void volly_win_hud_reload_config(VollyWinHud *hud, const VollyConfig *cfg);

/* Force-render one deterministic frame at `anim_time` and save a 32-bit BGRA BMP (for visual verification). */
bool volly_win_hud_render_snapshot_bmp(VollyWinHud *hud, double anim_time, const char *bmp_path);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_HUD_H */
