/* Pure C17 Unified Language-Agnostic LLM Intent Engine (`src/core/rosie_intent.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux (Wayland + X11), Windows, and macOS.
 *
 * Single Responsibility (SRP) + Open-Closed Principle (OCP):
 *   Provides ONE table-driven LLM prompt generator and `<think>`-safe JSON intent parser
 *   reused across all interactive voice modes (Workflow Studio, Agent Mid-Flight Steer,
 *   Meeting commands, Voice Edit, Settings, Skills). Adding a new language or mode requires
 *   ZERO regex tables and ZERO duplicate JSON parsing.
 */
#ifndef ROSIE_CORE_INTENT_H
#define ROSIE_CORE_INTENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    int         id;      /* Caller-defined enum value (e.g. ROSIE_WFB_PICK_CLICK, ROSIE_STEER_ADD_PHASE) */
    const char *name;    /* Canonical JSON action string (e.g. "pick_click", "add") */
    const char *aliases; /* Optional '|'-separated aliases (e.g. "click|tap", "add_phase|append") */
    const char *rule;    /* Compact 1-line behavioral rule rendered into the LLM system prompt */
} RosieIntentActionSpec;

typedef struct {
    const char                  *role_line;    /* System role summary */
    const char                  *action_key;   /* Primary JSON key ("action" or "intent", default "action") */
    const char                  *extra_fields; /* Optional extra JSON template snippet (e.g. ",\"var\":\"\"") */
    const RosieIntentActionSpec *actions;
    size_t                       n_actions;
    int                          default_id;   /* Fallback action id if unknown (<0 => reject unknown) */
    bool                         include_say;  /* Ask model for natural spoken `say` in user's language */
} RosieIntentSchema;

typedef struct {
    int     action_id;
    char    action_name[32];
    char    arg[256];
    char    var_name[48];
    char    title[64];
    char    cond[96]; /* optional condition field (`if_contains`) */
    char    say[256]; /* optional spoken reply in user's language */
    bool    flag_native;
    bool    flag_submit;
    int32_t num_ms;
    int32_t num_delta;
} RosieIntentResult;

/* Build a deterministic, language-agnostic system prompt from a declarative `RosieIntentSchema`. */
size_t rosie_intent_build_system_prompt(const RosieIntentSchema *schema, char *out, size_t cap);

/* Build a structured user turn prompt combining live mode context, spoken language, and utterance. */
size_t rosie_intent_build_user_prompt(const char *context_block,
                                      const char *lang,
                                      const char *utterance,
                                      char       *out,
                                      size_t      cap);

/* Parse a raw LLM response (tolerating `<think>...</think>` blocks and markdown fences) against
 * `schema` into a typed `RosieIntentResult`. Returns false on invalid/unmatched JSON. */
bool rosie_intent_parse_json(const RosieIntentSchema *schema,
                             const char              *raw_llm,
                             RosieIntentResult       *out);

/* Built-in reusable schema for Meeting voice commands (works in ANY language). */
typedef enum {
    ROSIE_MEET_INTENT_NONE = 0,
    ROSIE_MEET_INTENT_BOOKMARK,
    ROSIE_MEET_INTENT_NOTE,
    ROSIE_MEET_INTENT_ASK,
    ROSIE_MEET_INTENT_SUMMARIZE,
    ROSIE_MEET_INTENT_PAUSE,
    ROSIE_MEET_INTENT_RESUME,
    ROSIE_MEET_INTENT_STOP,
    ROSIE_MEET_INTENT_CHAT
} RosieMeetingIntentKind;

const RosieIntentSchema *rosie_intent_meeting_schema(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_INTENT_H */
