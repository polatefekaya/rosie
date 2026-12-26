/* First-Class 144 Hz Pill-Less Wild Rose Chat HUD (`RosieChatHud`).
 *
 * Pure Rosie visual DNA — zero boxes, zero borders, zero coded prefixes, zero clipped mist:
 *   - 144 Hz Vulkan GPU-upscaled 3-color ambient bezel glow with smooth mood springs
 *   - Living Playful Soul v2 Wild Rose mascot reacting live to mic input, thinking, cursor vision,
 *     and neural TTS speech cadence
 *   - Liquid cross-dissolve floating typography (1..3 balanced centered lines) with receding
 *     optical-DoF previous turn & subtle parallel background-task whisper
 *   - 100% click-through during hands-free voice chat; optional frosted pill text input via
 *     `rosie chat input` / `rosie chat toggle`
 *   - 0.00% idle CPU when closed (frame tick detached completely)
 */
#ifndef ROSIE_CHAT_HUD_H
#define ROSIE_CHAT_HUD_H

#include "config.h"
#include "core/rosie_chat.h"
#include "core/rosie_tts.h"
#include "theme.h"

#include <gtk/gtk.h>
#include <stdbool.h>

typedef struct RosieChatHud RosieChatHud;

typedef void (*RosieChatSubmitCb)(const char *text, void *userdata);
typedef void (*RosieChatCloseCb)(void *userdata);

RosieChatHud *rosie_chat_hud_new(GtkApplication    *app,
                                 const VoxConfig   *cfg,
                                 const VoxTheme    *theme,
                                 RosieChatSubmitCb  on_submit,
                                 RosieChatCloseCb   on_close,
                                 void              *userdata);
void          rosie_chat_hud_free(RosieChatHud *hud);

void rosie_chat_hud_set_tts(RosieChatHud *hud, RosieTts *tts);
void rosie_chat_hud_update_theme(RosieChatHud *hud, const VoxConfig *cfg, const VoxTheme *theme);

/* Called on GTK main thread whenever local or remote chat state advances. */
void rosie_chat_hud_on_snapshot(RosieChatHud *hud, const RosieChatSnapshot *snap);

/* Feed live normalized mic level [0..1] while listening so the Wild Rose petals bloom live. */
void rosie_chat_hud_set_audio_level(RosieChatHud *hud, double level_01);

/* Trigger a joyful celebratory bloom when Rosie hands off a background task mid-chat. */
void rosie_chat_hud_pulse_task_handoff(RosieChatHud *hud);

/* Open/toggle the sleek frosted pill text input bar for typing inside chat mode. */
void rosie_chat_hud_toggle_input(RosieChatHud *hud);

/* Unconditionally dismiss the Chat HUD immediately (used by Esc / `rosie cancel` / `chat-end`). */
void rosie_chat_hud_force_hide(RosieChatHud *hud);

/* Temporarily make the Chat HUD transparent during vision screen capture so Rosie never sees
 * herself and captures 100% unobstructed pixels behind the HUD. Returns true if visible. */
bool rosie_chat_hud_set_capture_veil(RosieChatHud *hud, bool veiled);

bool rosie_chat_hud_is_visible(const RosieChatHud *hud);

#endif /* ROSIE_CHAT_HUD_H */
