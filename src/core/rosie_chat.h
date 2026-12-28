/* Pure C17 First-Class Continuous Voice Chat & Background Task Handoff Core (`RosieChatSession`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO model lock-in.
 * Powers both local desktop chat (`VoxChatHud`) and remote thin-client / multi-device chat (`VWP1`):
 *   - Explicit `RosieChatPhase` state machine + immutable `RosieChatSnapshot` for 144 Hz UI & wire sync
 *   - Rolling 16-turn memory ring with strict prompt token-budgeting & evicted-turn memory preservation
 *   - Hardened model-agnostic reply parser (strips `<think>` blocks, handles fenced JSON, escaped quotes,
 *     alias keys, markdown speech scrubbing, and graceful plain-text fallback)
 *   - Seamless background task handoff (`task`), mid-flight steering (`steer`), and pointer co-pilot (`look_cursor`)
 */
#ifndef ROSIE_CORE_CHAT_H
#define ROSIE_CORE_CHAT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_CHAT_MAX_TURNS     16
#define ROSIE_CHAT_RECENT_CAP    4
#define ROSIE_CHAT_TURN_TEXT_CAP 1024

typedef enum {
    ROSIE_CHAT_ROLE_USER = 0,
    ROSIE_CHAT_ROLE_ASSISTANT,
    ROSIE_CHAT_ROLE_TASK_RESULT
} RosieChatRole;

typedef enum {
    ROSIE_CHAT_PHASE_IDLE = 0,
    ROSIE_CHAT_PHASE_LISTENING,
    ROSIE_CHAT_PHASE_THINKING,
    ROSIE_CHAT_PHASE_LOOKING,
    ROSIE_CHAT_PHASE_SPEAKING,
    ROSIE_CHAT_PHASE_ENDING
} RosieChatPhase;

typedef struct {
    RosieChatRole role;
    char          text[ROSIE_CHAT_TURN_TEXT_CAP];
    int64_t       ts_us;
} RosieChatTurn;

typedef struct {
    bool           active;
    RosieChatPhase phase;
    uint32_t       seq;
    uint32_t       turn_count;
    bool           task_running;
    bool           streaming;
    char           last_user[220];
    char           last_rosie[1024];
    char           active_task[180];
    char           lang[16];
    uint32_t       recent_count;
    RosieChatTurn  recent[ROSIE_CHAT_RECENT_CAP];
    int64_t        updated_us;
} RosieChatSnapshot;

typedef struct {
    bool           active;
    RosieChatPhase phase;
    uint32_t       seq;
    RosieChatTurn  turns[ROSIE_CHAT_MAX_TURNS];
    uint32_t       turn_count;
    char           folded_context[384]; /* compact memory of older evicted turns */
    char           active_task[180];
    bool           task_running;
    char           streaming_say[1024]; /* live in-flight streaming spoken text (not yet committed) */
    char           last_lang[16];
    int64_t        last_activity_us;
} RosieChatSession;

/* Parsed model reply from a single chat turn (model-agnostic JSON with plain-text fallback). */
typedef struct {
    char say[900];         /* spoken response for Rosie TTS (natural speech, adaptive depth) */
    char task[384];        /* optional desktop task to launch in background ("" if none) */
    char steer[256];       /* optional mid-flight steering / queue-op argument */
    char queue_op[24];     /* optional natural queue op: ""|"add"|"replan"|"skip"|"retry"|"pause"|"resume"|"approve"|"stop"|"resume_queue" */
    char remember[220];    /* optional durable fact to persist in cross-session user memory */
    char forget[128];      /* optional keyword to forget from cross-session user memory */
    char micro_tool[32];   /* optional 0-step instant tool: ""|"time"|"media_toggle"|"media_next"|"media_prev"|"clipboard_read" */
    char workflow_op[256]; /* optional workflow studio/control op: "create:<name>"|"run:<name>"|"dry_run:<name>"|"resume:<name>"|"stop:<name>"|"list" */
    char privacy_op[32];   /* optional privacy control op: ""|"incognito_on"|"incognito_off"|"lock"|"status" */
    char profile_op[96];   /* optional speaker profile op: ""|"whoami"|"list"|"set_voice:<id>"|"set_lang:<code|auto>" */
    char vault_op[256];    /* optional Drop-Vault op: ""|"search:<query>"|"open_private"|"open_shared" */
    char os_op[128];       /* optional OS deep-link/folder op: ""|"deeplink:<id>"|"known_dir:<kind>" */
    char iot_op[160];      /* optional smart-home op: ""|"<device_name>|<turn_on|turn_off|toggle|lock|unlock>" */
    bool look_cursor;      /* true if model wants a live cursor-ROI visual inspection */
    bool end_chat;         /* true if user wants to end continuous chat mode */
    size_t streamed_spoken_len; /* bytes of `say` already enqueued to streaming TTS during generation */
} RosieChatReply;

/* Lifecycle & state transitions */
void        rosie_chat_init(RosieChatSession *s);
void        rosie_chat_start(RosieChatSession *s, const char *lang);
void        rosie_chat_resume_or_start(RosieChatSession *s, const char *lang, uint32_t max_age_secs);
void        rosie_chat_end(RosieChatSession *s);
bool        rosie_chat_is_active(const RosieChatSession *s);
void        rosie_chat_set_phase(RosieChatSession *s, RosieChatPhase phase);
void        rosie_chat_set_task_status(RosieChatSession *s, bool running, const char *status_line);
const char *rosie_chat_phase_name(RosieChatPhase phase);

/* True when an active chat session has had zero activity for >= `idle_timeout_secs`. */
bool rosie_chat_is_stale(const RosieChatSession *s, int64_t now_us, uint32_t idle_timeout_secs);

/* Produce an immutable UI / wire snapshot from the current session state. */
void rosie_chat_get_snapshot(const RosieChatSession *s, RosieChatSnapshot *out);

/* Update the live streaming caption preview during LLM generation (cleared on commit/phase reset). */
void rosie_chat_set_streaming_preview(RosieChatSession *s, const char *partial_say);

/* Append a turn to the rolling memory ring (folds evicted turn into compact context). */
void rosie_chat_append(RosieChatSession *s, RosieChatRole role, const char *text);

/* Record a completed or notable background agent task result into chat context. */
void rosie_chat_record_task_result(RosieChatSession *s, const char *goal, const char *result);

/* Model-agnostic system prompt for continuous voice chat + background task handoff. */
const char *rosie_chat_system_prompt(void);

/* Build full token-budgeted user prompt containing rolling history, active background task
 * status, optional live desktop context, optional durable USER_MEMORY, optional live
 * ROSIE_SELF_STATE block (speaker/role, privacy state, enrolled profiles, smart-home devices),
 * optional live screen/cursor visual description, and the latest spoken utterance.
 */
void rosie_chat_build_prompt_ctx_ex(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *user_memory,
    const char             *self_ctx_opt,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
);

/* Backwards-compatible wrapper without ROSIE_SELF_STATE context. */
void rosie_chat_build_prompt_ctx(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *user_memory,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
);

/* Backwards-compatible wrapper with desktop context (no persistent user memory). */
void rosie_chat_build_prompt_ex(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *desktop_context,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
);

/* Backwards-compatible wrapper for callers without live desktop context. */
void rosie_chat_build_prompt(
    const RosieChatSession *s,
    const char             *user_utterance,
    const char             *active_task_status,
    const char             *visual_context,
    char                   *out,
    size_t                  out_cap
);

/* Scrub `<think>...</think>`, markdown asterisks/backticks/bullets, and stray whitespace so text
 * is 100% clean for neural TTS speech and floating optical typography.
 */
void rosie_chat_sanitize_speech(const char *raw, char *out, size_t out_cap);

/* Parse model output (strict JSON preferred; strips `<think>` blocks, handles fenced JSON,
 * alias keys, and gracefully falls back to clean plain spoken text for ANY local/remote model).
 */
bool rosie_chat_parse_reply(const char *raw_output, RosieChatReply *out);

/* Incrementally extract live readable spoken text from a partial streaming LLM output
 * (`{"intent":"reply","arg":"","say":"...`) without flashing JSON syntax or `<think>` blocks.
 * Returns true once at least 1 spoken character is ready for real-time HUD streaming.
 */
bool rosie_chat_extract_streaming_say(const char *partial_raw, char *out, size_t out_cap);

/* True when a partial streaming chat reply is safe to speak aloud sentence-by-sentence
 * (returns false for `"intent":"look"` / `"intent":"tool"` where `say` will be replaced!). */
bool rosie_chat_stream_can_speak_early(const char *partial_raw);

/* Pop the next complete sentence from `full_say` starting at `spoken_offset` (respecting decimals
 * like "10.98" and abbreviations like "Dr."/"vs."). Returns the new byte offset if a complete
 * sentence was copied into `sent_out`, or 0 if no complete sentence boundary is ready yet. */
size_t rosie_chat_stream_pop_sentence(const char *full_say, size_t spoken_offset,
                                      char *sent_out, size_t sent_cap);

/* True if a Pass-2 chat reply (after VISUAL_CONTEXT was already supplied) erroneously tried to
 * re-trigger look_cursor or spoke filler like "Let me take a look" instead of answering. */
bool rosie_chat_reply_is_look_filler(const RosieChatReply *r);

/* Deterministic, edge-case-safe classifier for standalone 0-step instant micro-tools
 * (media_toggle/media_next/media_prev/time/clipboard_read). Rejects multi-step or ambiguous
 * utterances so complex requests always flow to the LLM/Agent cleanly. */
bool rosie_chat_detect_micro_tool(const char *utterance, char *tool_out, size_t tool_cap);

/* Guard against hallucinated `queue_op` values (e.g. model emitting `"resume_queue"` on a casual
 * greeting like `"How are you?"`). Returns true ONLY when the user's spoken utterance explicitly
 * expresses intent matching `queue_op` (and for live ops, when a task is active or paused). */
bool rosie_chat_user_allows_queue_op(const char *utterance, const char *queue_op, bool task_active_or_paused);

/* Returns true when an orphan `steer` payload (emitted while no background agent is running)
 * represents a concrete action command (e.g. "switch to workspace 2") that should be promoted
 * to a new agent task instead of silently dropped, and false for pure control verbs ("pause"). */
bool rosie_chat_should_promote_orphan_steer(const char *steer);

/* Distill raw atomic agent substeps ("Switching tab to...", "Contract...", "Read page (1023 chars)")
 * into a calm, human-friendly high-level activity label for the Chat/Agent HUDs (zero internal jargon). */
void rosie_chat_summarize_activity(const char *raw_status, bool task_running, char *out, size_t cap);

/* UTF-8-safe balanced multi-line word wrapper for floating optical HUD captions.
 * Writes up to `max_lines` NUL-terminated lines into `lines_flat` (each slot `line_stride` bytes),
 * appending a clean UTF-8 ellipsis ("…") if text overflows the final line. Returns line count. */
int rosie_chat_wrap_caption(const char *text, int max_lines, size_t max_chars_per_line,
                            char *lines_flat, size_t line_stride);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CHAT_H */
