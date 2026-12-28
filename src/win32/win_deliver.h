/* Native Windows active-window profiler, clipboard manager, and SendInput text injector. */
#ifndef ROSIE_WIN_DELIVER_H
#define ROSIE_WIN_DELIVER_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Classify the currently focused Windows app into "code", "terminal", "chat", or "prose". */
const char *rosie_win_active_app_profile(void);

/* Retrieve UTF-8 title of the currently focused window for domain-term disambiguation. */
bool rosie_win_active_window_title(char *out, size_t cap);

/* Return true if the currently focused Windows app/window is sensitive (Auto-Hush). */
bool rosie_win_is_sensitive_foreground(char *reason_out, size_t reason_cap);

/* Copy UTF-8 text to the Windows clipboard without pasting (e.g., Shift+Enter / Ctrl+C in History Picker). */
bool rosie_win_copy_text(const char *utf8_text);

/* Paste UTF-8 text into the active window via clipboard + Ctrl+V (or Ctrl+Shift+V in terminals),
 * optionally pressing Enter (`auto_submit`) and restoring the user's previous clipboard contents.
 */
bool rosie_win_paste_text(const char *utf8_text, bool restore_clipboard, bool auto_submit);

/* Paste UTF-8 text with explicit Auto-Hush flag (sets Clipboard History/Cloud/Monitor exclusion
 * formats and scrubs clipboard promptly when hushed). */
bool rosie_win_paste_text_ex(const char *utf8_text, bool restore_clipboard, bool auto_submit, bool hushed);

/* Press Return cleanly via SendInput (used for standalone "Send it" voice commands). */
void rosie_win_send_return(void);

/* Capture currently highlighted text via Ctrl+C (preserving previous clipboard). Caller frees with free(). */
char *rosie_win_capture_selection(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN_DELIVER_H */
