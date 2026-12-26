/* Pure C17 Multilingual Whisper Hallucination Guard (zero GLib).
 *
 * Strips well-known Whisper subtitle/YouTube outro artifacts (Turkish, English, German,
 * French, Spanish, Russian) from the tail of transcripts and rejects phantom silence tokens
 * on short clips while leaving real human speech untouched.
 */
#ifndef ROSIE_CORE_HALLUCINATION_H
#define ROSIE_CORE_HALLUCINATION_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strip known Whisper hallucination tails (and short-clip silence phantoms when short_clip=true).
 * Returns a newly allocated trimmed string (caller frees with free()), or NULL if empty.
 */
char *rosie_strip_whisper_hallucinations(const char *text, bool short_clip);

/* True when an ASR transcript is a verbatim/near-verbatim prompt-leakage echo of the focused
 * OS window title (e.g. a quoted browser tab headline spilled instead of short spoken audio).
 */
bool rosie_is_window_title_echo(const char *transcript, const char *window_title);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_HALLUCINATION_H */
