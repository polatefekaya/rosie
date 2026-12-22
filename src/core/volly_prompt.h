/* Pure C17 Shared LLM Prompt Builder & Output Sanitizer (DRY across OpenAI & llama.cpp backends). */
#ifndef VOLLY_CORE_PROMPT_H
#define VOLLY_CORE_PROMPT_H

#include "volly_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the strict copy-editor system prompt for dictation cleanup. Caller frees with free(). */
char *volly_llm_build_cleanup_prompt(const VollyConfig *cfg, const char *app_profile);

/* Build the system prompt for Voice Edit (transform highlighted text). Caller frees with free(). */
char *volly_llm_build_edit_prompt(const VollyConfig *cfg, const char *app_profile);

/* Build the single-pass native audio dictation + cleanup system prompt (Gemma 4 Audio).
 * `lang` is the active ISO-639-1 language code ("en", "tr", or NULL/"auto"). Caller frees with free().
 */
char *volly_llm_build_audio_dictation_prompt(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile
);

/* Build the minimal verbatim system prompt for real-time live caption preview (Gemma 4 Audio). */
char *volly_llm_build_audio_preview_prompt(const VollyConfig *cfg, const char *lang);

/* Build the raw verbatim transcription system prompt (used for Voice Edit spoken instructions). */
char *volly_llm_build_audio_raw_prompt(const VollyConfig *cfg, const char *lang);

/* Strip accidental <think>...</think>, <|thought|>...<|end_thought|>, or wrapping <transcript> tags.
 * Returns trimmed heap string (caller frees with free()), or NULL if empty.
 */
char *volly_llm_sanitize_output(const char *content);

/* Deterministic 0 ms safety net for VOLLY_CLEANUP_FAITHFUL: removes any stray standalone
 * hesitation fillers ("um", "uh", "uhh", "umm", "erm", "hımm") that slipped past the LLM,
 * cleaning up leftover double spaces or dangling commas. Caller frees with free().
 */
char *volly_llm_strip_fillers(const char *text);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_PROMPT_H */
