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

/* Strip accidental <think>...</think>, <|thought|>...<|end_thought|>, or wrapping <transcript> tags.
 * Returns trimmed heap string (caller frees with free()), or NULL if empty.
 */
char *volly_llm_sanitize_output(const char *content);

#ifdef __cplusplus
}
#endif

#endif /* VOLLY_CORE_PROMPT_H */
