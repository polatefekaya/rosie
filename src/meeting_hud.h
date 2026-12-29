/* Native 144 Hz Wayland GTK4 Layer-Shell Meeting HUD (Surface A):
 *   1. Ambient Corner Anchor (top-right, click-through when collapsed, dual-track glow)
 *   2. Single-Hotkey Frosted Action Strip (Ctrl+Alt+M: Bookmark, Note, Ask, Subtitles, Pause, Finish)
 *   3. Inline Quick Note / Mid-Call Q&A / Template Picker overlay
 *   4. Borderless Live System-Audio Subtitle & Translation Ribbon (bottom-center, click-through)
 *   5. Optional Non-Intrusive Call Nudge Toast
 */
#ifndef ROSIE_MEETING_HUD_H
#define ROSIE_MEETING_HUD_H

#include "config.h"
#include "meeting.h"
#include "theme.h"

#include <gtk/gtk.h>
#include <stdbool.h>

typedef struct VoxMeetingHud VoxMeetingHud;

VoxMeetingHud *vox_meeting_hud_new(
    GtkApplication   *app,
    VoxMeetingEngine *engine,
    const VoxConfig  *cfg,
    const VoxTheme   *theme
);

void vox_meeting_hud_free(VoxMeetingHud *hud);
void vox_meeting_hud_reload_theme(VoxMeetingHud *hud, const VoxConfig *cfg, const VoxTheme *theme);

/* External command triggers (called from daemon control loop / CLI `rosie meeting ...`) */
void vox_meeting_hud_toggle_hub(VoxMeetingHud *hud);
void vox_meeting_hud_open_from_hub(VoxMeetingHud *hud);
void vox_meeting_hud_open_note(VoxMeetingHud *hud);
void vox_meeting_hud_open_ask(VoxMeetingHud *hud);
void vox_meeting_hud_open_finish(VoxMeetingHud *hud);
void vox_meeting_hud_open_file_picker(VoxMeetingHud *hud);
void vox_meeting_hud_show_call_nudge(VoxMeetingHud *hud, const char *app_name);

/* Optional callback invoked when the user dismisses a Call Nudge so the daemon records
 * a per-call cooldown and never nags again during the same call session. */
typedef void (*VoxMeetingNudgeDismissCb)(const char *app_name, void *userdata);
void vox_meeting_hud_set_nudge_dismiss_cb(VoxMeetingHud *hud, VoxMeetingNudgeDismissCb cb, void *userdata);

/* Step 144 Hz springs & visibility (called from daemon frame tick or own timer). */
void vox_meeting_hud_tick(VoxMeetingHud *hud);

/* Temporarily make Meeting HUD transparent during vision capture. */
bool vox_meeting_hud_set_capture_veil(VoxMeetingHud *hud, bool veiled);

#endif /* ROSIE_MEETING_HUD_H */
