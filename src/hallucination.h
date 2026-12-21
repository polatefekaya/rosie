/* Multilingual Whisper hallucination guard (shared by live preview and post-processing).
 *
 * Strips well-known Whisper subtitle/YouTube outro artifacts (Turkish, English, German,
 * French, Spanish, Russian) from the tail of transcripts and rejects phantom silence tokens
 * on short clips while leaving real human speech untouched.
 */
#ifndef VOLLY_HALLUCINATION_H
#define VOLLY_HALLUCINATION_H

#include <stdbool.h>

/* Strip known Whisper hallucination tails (and short-clip silence phantoms when short_clip=true).
 * Returns a newly allocated trimmed string (caller frees with g_free), or NULL if empty.
 */
char *vox_strip_whisper_hallucinations(const char *text, bool short_clip);

#endif /* VOLLY_HALLUCINATION_H */
