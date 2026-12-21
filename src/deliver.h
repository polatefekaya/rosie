/* Shared transcript post-processing & Wayland paste/clipboard-restore delivery pipeline.
 *
 * Used by BOTH the built-in Whisper ASR engine (in-process, zero subprocess spawn)
 * and the CLI (`volly postprocess`, `volly paste-last`, `volly pause`, `volly history`).
 */
#ifndef VOLLY_DELIVER_H
#define VOLLY_DELIVER_H

#include "config.h"
#include "state.h"

#include <stdbool.h>

/* Run the full Volly post-processing pipeline on raw ASR text:
 *   hallucination guard -> pause buffer -> opt-in voice commands -> Voice Edit / snippets / LLM SSE -> history.
 *
 * Returns newly allocated final text (caller frees with g_free), or NULL if output should be
 * suppressed (e.g. paused segment, empty hallucination, or standalone voice command).
 * If auto_submit_out is non-NULL, sets *auto_submit_out = true when Enter should be pressed after paste.
 */
char *vox_deliver_process_transcript(
    const VoxConfig *cfg,
    const VoxPaths  *paths,
    const char      *raw_transcript,
    bool            *auto_submit_out
);

/* Copy `text` to Wayland clipboard (wl-copy), paste into focused window (wtype Ctrl+V or
 * Ctrl+Shift+V for terminals), optionally press Return (`auto_submit`), and optionally save &
 * restore the user's previous clipboard contents (`restore_clipboard`).
 */
bool vox_deliver_paste_wayland(const char *text, bool restore_clipboard, bool auto_submit);

/* Copy text to Wayland clipboard only (no paste). */
bool vox_deliver_copy_wayland(const char *text);

/* Press the Return key cleanly via wtype (used for standalone "Send it" / "Gönder" voice commands). */
void vox_deliver_send_return(void);

/* Read current Wayland selection (primary first, clipboard fallback). Caller frees with g_free(). */
char *vox_deliver_read_selection(void);

#endif /* VOLLY_DELIVER_H */
