/* Pure C17 Hybrid OS Agent Core (`RosieAgent`) — ZERO GLib / ZERO GTK / ZERO Wayland.
 *
 * Portable across Linux, Windows, and macOS via one narrow `RosieAgentHost` vtable.
 * Turns local `Gemma 4 E4B` into a fast, drift-free, 3-tier-safe hybrid desktop agent:
 *   - Hybrid Channel Priority: Window Focus / URL / Safe Shell / AT-SPI2 A11y / Keyboard
 *     first, falling back to Tool-Cortex pure-pixel visual grounding ONLY when needed!
 *   - Deterministic Perceptual Loop Guard: tracks screen tile-diff changes after every step
 *     and breaks no-op loops automatically before a 4B model can spin on a dead button.
 *   - 3-Tier Strict Safety:
 *       Tier 1 (Autonomous)   : read-only inspect, focus, scroll, watch, notify, safe click/type
 *       Tier 2 (User Confirm) : mutating shell, app launch, destructive click labels -> HUD + D-Bus
 *       Tier 3 (Hard Blocked) : Bank-1 canonicalizer blocks destructive payloads unconditionally
 *   - Live Follow & Mid-Flight Voice Steering: emits compact snapshots to the unified Rosie
 *     Dock HUD and accepts mid-flight replies/steers without restarting the mission.
 */
#ifndef ROSIE_CORE_AGENT_H
#define ROSIE_CORE_AGENT_H

#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_scene.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_AGENT_MAX_STEPS       24
#define ROSIE_AGENT_TRAIL_CAP        6

typedef enum {
    ROSIE_AGENT_IDLE = 0,
    ROSIE_AGENT_RUNNING,
    ROSIE_AGENT_WATCHING,
    ROSIE_AGENT_PAUSED,
    ROSIE_AGENT_CONFIRMING, /* waiting for Tier-2 Approve / Deny */
    ROSIE_AGENT_ASKING,     /* waiting for user reply to ASK */
    ROSIE_AGENT_DONE,
    ROSIE_AGENT_STOPPED,
    ROSIE_AGENT_FAILED
} RosieAgentState;

typedef enum {
    ROSIE_AG_NONE = 0,
    ROSIE_AG_WORKSPACE,     /* switch OS workspace: "1".."10" | "next" | "prev" */
    ROSIE_AG_FOCUS_WIN,
    ROSIE_AG_OPEN_APP,
    ROSIE_AG_OPEN_URL,
    ROSIE_AG_CLICK_A11Y,
    ROSIE_AG_FIND_CLICK,    /* pure-pixel Tool-Cortex visual fallback */
    ROSIE_AG_TYPE,
    ROSIE_AG_KEY,
    ROSIE_AG_SCROLL,
    ROSIE_AG_SHELL,
    ROSIE_AG_WATCH,         /* observe screen/tile activity until change or timeout */
    ROSIE_AG_NOTIFY,        /* non-blocking progress ping to HUD + OS notification */
    ROSIE_AG_ASK,           /* pause & ask user a question (voice or keyboard reply) */
    ROSIE_AG_DONE,
    ROSIE_AG_ABORT
} RosieAgentActionKind;

typedef enum {
    ROSIE_TIER_1_AUTO = 1,
    ROSIE_TIER_2_CONFIRM = 2,
    ROSIE_TIER_3_BLOCKED = 3
} RosieSafetyTier;

typedef struct {
    RosieAgentActionKind kind;
    uint32_t             a11y_id;     /* 1-based index into current SceneGraph list */
    int32_t              scroll_dy;   /* >0 down, <0 up */
    uint32_t             watch_secs;
    bool                 submit;      /* for TYPE: press Return immediately after typing */
    char                 arg1[256];   /* window/app/url/visual_query/text/key/cmd/msg */
    char                 arg2[256];   /* optional secondary text (e.g. TYPE id "text") */
    char                 thought[160];/* brief 1-line user-visible rationale */
} RosieAgentAction;

typedef struct {
    uint32_t step_num;
    char     channel[16];    /* "WM", "A11y", "Vision", "Key", "Shell", "Watch", "Ask" */
    char     summary[128];   /* human-readable step trail line */
    char     outcome[48];    /* "ok", "no-op", "denied", "blocked", "done" */
    bool     ok;
} RosieAgentTrailItem;

/* Immutable UI snapshot copied safely from the worker thread to the 144 Hz HUD. */
typedef struct {
    RosieAgentState     state;
    uint32_t            step;
    uint32_t            max_steps;
    char                goal[256];
    char                active_app[64];
    char                channel[16];
    char                status_line[220];   /* current action / thought / summary */
    char                prompt_text[220];   /* ASK question or Tier-2 confirm description */
    char                last_notice[200];   /* latest NOTIFY / update message */
    uint32_t            trail_count;
    RosieAgentTrailItem trail[ROSIE_AGENT_TRAIL_CAP];
    uint32_t            a11y_hits;
    uint32_t            vision_hits;
    uint32_t            shell_hits;
    uint32_t            wm_hits;
    uint64_t            updated_us;
} RosieAgentSnapshot;

/* Platform-agnostic Host Vtable implemented by Linux (`agent_linux.c`) / Windows / Tests. */
typedef struct {
    const char *name;

    /* Compact multi-line list of currently open desktop windows. */
    bool (*list_windows)(void *ctx, char *out, size_t cap);
    bool (*switch_workspace)(void *ctx, const char *spec);
    bool (*focus_window)(void *ctx, const char *query);
    bool (*open_app)(void *ctx, const char *app_cmd);
    bool (*open_url)(void *ctx, const char *url);
    bool (*read_clipboard)(void *ctx, char *out, size_t cap);
    bool (*run_shell)(void *ctx, const char *cmd, char *out, size_t cap, int *exit_code_out);

    /* Capture live focused-window A11y scene + perceptual tile delta since last capture. */
    bool (*capture_scene)(void *ctx, RosieSceneGraph *scene_out, uint32_t *changed_tiles_out);

    /* Pure-pixel visual grounding fallback (Tool-Cortex) when A11y lacks the target. */
    bool (*visual_ground)(void *ctx, const char *visual_query, int32_t *x_out, int32_t *y_out);

    /* Pointer + keyboard execution backend (`input_wayland.c` on Linux). */
    const RosieCuInputBackend *input;

    /* Local/remote Gemma 4 E4B decision step (stateless compact prompt -> 1 action). */
    bool (*decide_next)(void *ctx, const char *sys_prompt, const char *user_prompt,
                        char *raw_out, size_t raw_cap);

    /* Native OS notification (D-Bus / WinRT Toast) for NOTIFY / ASK / CONFIRM / DONE. */
    void (*notify_user)(void *ctx, const char *title, const char *body,
                        bool urgent, bool with_confirm_buttons);

    /* Called whenever agent state/step advances (triggers HUD update & state file sync). */
    void (*on_snapshot)(void *ctx, const RosieAgentSnapshot *snap);

    /* Optional sleep hook (defaults to `rosie_sleep_ms`; tests can pass a 0-ms stub). */
    void (*sleep_ms)(void *ctx, uint32_t ms);
} RosieAgentHost;

typedef struct RosieAgent RosieAgent;

RosieAgent *rosie_agent_new(const RosieAgentHost *host, void *host_ctx);
void        rosie_agent_free(RosieAgent *a);

/* Start a new live agent mission (cancels any completed/idle state; returns false if busy). */
bool rosie_agent_start(RosieAgent *a, const char *goal, uint32_t max_steps);

/* Immediate live controls (safe to call from HUD thread, CLI IPC, D-Bus, or voice thread). */
void rosie_agent_stop(RosieAgent *a);
void rosie_agent_pause(RosieAgent *a);
void rosie_agent_resume(RosieAgent *a);
bool rosie_agent_approve(RosieAgent *a);
bool rosie_agent_deny(RosieAgent *a);

/* Answer an active ASK prompt OR inject live mid-flight steering while RUNNING/WATCHING! */
bool rosie_agent_reply(RosieAgent *a, const char *text);

/* Thread-safe copy of the latest agent HUD snapshot. */
void            rosie_agent_get_snapshot(RosieAgent *a, RosieAgentSnapshot *out);
RosieAgentState rosie_agent_get_state(RosieAgent *a);
const char     *rosie_agent_state_name(RosieAgentState st);

/* Pure deterministic helpers (unit-tested directly in `tests/test_core.c`!): */
bool            rosie_agent_parse_action(const char *raw, RosieAgentAction *out);
RosieSafetyTier rosie_agent_classify_safety(const RosieCuMemory *mem,
                                            const RosieAgentAction *act,
                                            const RosieSceneGraph *scene,
                                            char *reason_out, size_t reason_cap);
bool            rosie_agent_is_readonly_shell(const char *cmd);
bool            rosie_agent_is_destructive_shell(const char *cmd);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_AGENT_H */
