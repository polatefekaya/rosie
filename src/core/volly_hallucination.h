/* Pure C17 Multilingual Whisper Hallucination Guard (zero GLib).
 *
 * Strips well-known Whisper subtitle/YouTube outro artifacts (Turkish, English, German,
 * French, Spanish, Russian) from the tail of transcripts and rejects phantom silence tokens
 * on short clips while leaving real human speech untouched.
 */
#ifndef VOLLY_CORE_HALLUCINATION_H
#define VOLLY_CORE_HALLUCINATION_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Strip known Whisper hallucination tails (and short-clip silence phantoms when short_clip=true).
 * Returns a newly allocated trimmed string (caller frees with free()), or NULL if empty.
 */
char *volly_strip_whisper_hallucinations(const char *text, bool short_clip);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_HALLUCINATION_H */
