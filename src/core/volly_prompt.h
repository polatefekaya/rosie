/* Pure C17 Shared LLM Prompt Builder & Output Sanitizer (DRY across OpenAI & llama.cpp backends). */
#ifndef VOLLY_CORE_PROMPT_H
#define VOLLY_CORE_PROMPT_H

#include "volly_config.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Build the strict copy-editor system prompt for dictation cleanup. Caller frees with free(). */
char *volly_llm_build_cleanup_prompt(const VollyConfig *cfg, const char *app_profile);
char *volly_llm_build_cleanup_prompt_ex(const VollyConfig *cfg, const char *app_profile, const char *tone_hint);

/* Build the system prompt for Voice Edit (transform highlighted text). Caller frees with free(). */
char *volly_llm_build_edit_prompt(const VollyConfig *cfg, const char *app_profile);

/* Build the single-pass native audio dictation + cleanup system prompt (Gemma 4 Audio).
 * `lang` is the active ISO-639-1 language code ("en", "tr", or NULL/"auto").
 * Optional `window_title`, `prev_context`, and `tone_hint` (from [apps.<class>]) refine style.
 */
char *volly_llm_build_audio_dictation_prompt_ex(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile,
    const char        *window_title,
    const char        *prev_context
);

char *volly_llm_build_audio_dictation_prompt_styled(
    const VollyConfig *cfg,
    const char        *lang,
    const char        *app_profile,
    const char        *window_title,
    const char        *prev_context,
    const char        *tone_hint,
    bool               has_screen_image
);

/* Build one-pass speech-to-translated-text system prompt (Gemma 4 E4B Audio, 0 extra VRAM). */
char *volly_llm_build_audio_translate_prompt(
    const VollyConfig *cfg,
    const char        *target_lang,
    const char        *app_profile,
    const char        *tone_hint,
    const char        *prev_context
);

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

/* Deterministic 0 ms safety net for VOLLY_CLEANUP_FAITHFUL & VOLLY_CLEANUP_POLISHED:
 * removes stray standalone fillers ("um", "uh", "erm", "hımm"), collapses immediate 1-3 word
 * stutters ("the thing is the thing is", "more more"), and when `strict == true` (Polished mode)
 * strips empty trailing/leading verbal crutches ("so yeah", "and yeah", "kind of thing").
 * Caller frees with free().
 */
char *volly_llm_strip_fillers_ex(const char *text, bool strict);
char *volly_llm_strip_fillers(const char *text);

/* Smart 0 ms chunk seam joiner: joins chunk `a` and chunk `b` with clean spacing and
 * lowercases stray mid-sentence capitals (e.g. "as you can see" + "It is" -> "as you can see it is")
 * when `a` does not end with terminal punctuation (. ? !). Caller frees result with free().
 */
char *volly_join_transcript_chunks(const char *a, const char *b);

/* Stage-2 wake-word phonetic matcher: returns true iff `heard_text` (from Gemma 4 Audio
 * verification of the 2-second wake clip) genuinely contains the configured wake phrase
 * (e.g. "hey_volly" -> "Hey Volly" / "Hey Volley" / "Hey Vally", rejecting YouTube speech!).
 */
bool volly_wake_phrase_matches(const char *wake_model, const char *heard_text);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_PROMPT_H */
