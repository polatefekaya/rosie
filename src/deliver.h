/* Shared transcript post-processing & Wayland paste/clipboard-restore delivery pipeline.
 *
 * Used by BOTH the built-in Whisper ASR engine (in-process, zero subprocess spawn)
 * and the CLI (`rosie postprocess`, `rosie paste-last`, `rosie pause`, `rosie history`).
 */
#ifndef ROSIE_DELIVER_H
#define ROSIE_DELIVER_H

#include "config.h"
#include "state.h"

#include <stdbool.h>

/* Run the full Rosie post-processing pipeline on raw ASR text:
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

/* Same pipeline as vox_deliver_process_transcript(), with `already_cleaned` flag for
 * single-pass multimodal ASR engines (e.g. Gemma 4 Audio) that already cleaned the dictation
 * directly from audio — still runs pause buffering, voice commands, snippets, Voice Edit, and history!
 */
char *vox_deliver_process_transcript_ex(
    const VoxConfig *cfg,
    const VoxPaths  *paths,
    const char      *transcript,
    bool             already_cleaned,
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

#endif /* ROSIE_DELIVER_H */
