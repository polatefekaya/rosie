/* Platform-agnostic Media Auto-Pause / Resume contract (pure C17 header).
 *
 * Unlike blind media-key toggles (which accidentally START paused videos!), each OS
 * backend inspects WHICH players are actively playing right now, pauses ONLY those,
 * and resumes ONLY the exact players Rosie paused once dictation ends:
 *   - Linux   : src/media/media_mpris.c (native D-Bus MPRIS2 — zero subprocesses)
 *   - Windows : src/win32/win_media.c   (WinRT SMTC GlobalSystemMediaTransportControls)
 *   - macOS   : src/macos/mac_media.m   (MediaRemote / NowPlaying)
 */
#ifndef ROSIE_CORE_MEDIA_H
#define ROSIE_CORE_MEDIA_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pause every currently-playing media player and remember which ones Rosie paused.
 * Safe to call repeatedly; if already holding paused players, does not overwrite the list.
 * Returns number of players paused.
 */
int rosie_media_pause_if_playing(void);

/* Resume ONLY the players that Rosie itself paused (and are still paused).
 * Clears internal tracked state after resuming.
 */
void rosie_media_resume_paused(void);

/* Discard any tracked player state without resuming (call on daemon shutdown). */
void rosie_media_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MEDIA_H */
