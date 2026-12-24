/* Pure C17 Continuous Voice Chat & Background Task Handoff Core (`RosieChatSession`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO model lock-in.
 * Enables hands-free "Hey Rosie, chat" conversations where the user can talk naturally,
 * ask about what is under their pointer, AND spin off or steer live desktop agent tasks
 * in the background while keeping the conversation flowing seamlessly.
 */
#ifndef ROSIE_CORE_CHAT_H
#define ROSIE_CORE_CHAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CHAT_MAX_TURNS     12
#define ROSIE_CHAT_TURN_TEXT_CAP 384

typedef enum {
    ROSIE_CHAT_ROLE_USER = 0,
    ROSIE_CHAT_ROLE_ASSISTANT,
    ROSIE_CHAT_ROLE_TASK_RESULT
} RosieChatRole;

typedef struct {
    RosieChatRole role;
    char          text[ROSIE_CHAT_TURN_TEXT_CAP];
    int64_t       ts_us;
} RosieChatTurn;

typedef struct {
    bool          active;
    RosieChatTurn turns[ROSIE_CHAT_MAX_TURNS];
    uint32_t      turn_count;
    char          last_lang[16];
} RosieChatSession;

/* Parsed model reply from a single chat turn (model-agnostic JSON with plain-text fallback). */
typedef struct {
    char say[512];         /* spoken response for Rosie TTS (always concise, natural speech) */
    char task[384];        /* optional desktop task to launch/steer in background ("" if none) */
    char steer[256];       /* optional mid-flight steering note for an already-running task */
    bool look_cursor;      /* true if model wants a live cursor-ROI visual inspection */
    bool end_chat;         /* true if user wants to end continuous chat mode */
} RosieChatReply;

/* Initialize or reset a chat session. */
void rosie_chat_init(RosieChatSession *s);
void rosie_chat_start(RosieChatSession *s, const char *lang);
void rosie_chat_end(RosieChatSession *s);
bool rosie_chat_is_active(const RosieChatSession *s);

/* Append a turn to the rolling memory ring (drops oldest turn past ROSIE_CHAT_MAX_TURNS). */
void rosie_chat_append(RosieChatSession *s, RosieChatRole role, const char *text);

/* Record a completed or notable background agent task result into chat context. */
void rosie_chat_record_task_result(RosieChatSession *s, const char *goal, const char *result);

/* Model-agnostic system prompt for continuous voice chat + background task handoff. */
const char *rosie_chat_system_prompt(void);

/* Build compact user prompt containing rolling conversation history, active background task
 * status (if any), optional live cursor visual description, and the latest spoken utterance.
 */
void rosie_chat_build_prompt(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
);

/* Parse model output (strict JSON preferred; gracefully falls back to plain spoken text so
 * ANY local or remote model works reliably without prompt overfitting!).
 */
bool rosie_chat_parse_reply(const char *raw_output, RosieChatReply *out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CHAT_H */
