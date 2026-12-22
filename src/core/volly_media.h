/* Platform-agnostic Media Auto-Pause / Resume contract (pure C17 header).
 *
 * Unlike blind media-key toggles (which accidentally START paused videos!), each OS
 * backend inspects WHICH players are actively playing right now, pauses ONLY those,
 * and resumes ONLY the exact players Volly paused once dictation ends:
 *   - Linux   : src/media/media_mpris.c (native D-Bus MPRIS2 — zero subprocesses)
 *   - Windows : src/win32/win_media.c   (WinRT SMTC GlobalSystemMediaTransportControls)
 *   - macOS   : src/macos/mac_media.m   (MediaRemote / NowPlaying)
 */
#ifndef VOLLY_CORE_MEDIA_H
#define VOLLY_CORE_MEDIA_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pause every currently-playing media player and remember which ones Volly paused.
 * Safe to call repeatedly; if already holding paused players, does not overwrite the list.
 * Returns number of players paused.
 */
int volly_media_pause_if_playing(void);

/* Resume ONLY the players that Volly itself paused (and are still paused).
 * Clears internal tracked state after resuming.
 */
void volly_media_resume_paused(void);

/* Discard any tracked player state without resuming (call on daemon shutdown). */
void volly_media_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_MEDIA_H */
