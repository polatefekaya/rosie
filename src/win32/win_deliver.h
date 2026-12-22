/* Native Windows active-window profiler, clipboard manager, and SendInput text injector. */
#ifndef VOLLY_WIN_DELIVER_H
#define VOLLY_WIN_DELIVER_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Classify the currently focused Windows app into "code", "terminal", "chat", or "prose". */
const char *volly_win_active_app_profile(void);

/* Retrieve UTF-8 title of the currently focused window for domain-term disambiguation. */
bool volly_win_active_window_title(char *out, size_t cap);

/* Copy UTF-8 text to the Windows clipboard without pasting (e.g., Shift+Enter / Ctrl+C in History Picker). */
bool volly_win_copy_text(const char *utf8_text);

/* Paste UTF-8 text into the active window via clipboard + Ctrl+V (or Ctrl+Shift+V in terminals),
 * optionally pressing Enter (`auto_submit`) and restoring the user's previous clipboard contents.
 */
bool volly_win_paste_text(const char *utf8_text, bool restore_clipboard, bool auto_submit);

/* Press Return cleanly via SendInput (used for standalone "Send it" voice commands). */
void volly_win_send_return(void);

/* Capture currently highlighted text via Ctrl+C (preserving previous clipboard). Caller frees with free(). */
char *volly_win_capture_selection(void);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_WIN_DELIVER_H */
