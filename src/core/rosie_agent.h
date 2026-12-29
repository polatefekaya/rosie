/* Pure C17 Hybrid OS Agent Core (`RosieAgent`) — ZERO GLib / ZERO GTK / ZERO Wayland.
 *
 * Portable across Linux, Windows, and macOS via one narrow `RosieAgentHost` vtable.
 * Wires Rosie's complete Milestone 13 architecture into one live, drift-free runtime:
 *   - Drop A (Perception, Tracking, Memory & OS Services):
 *       * Real 32-frame Cycle-Filtered `WATCH` (`watch_until_calm`) ignoring spinners/cursors
 *       * `READ_SCREEN` (lossless terminal read OR C17 `PP-OCRv4` + A11y) into Bank-2 Blackboard
 *       * Full 4-Bank `RosieCuMemory` (Bank 1 Safety, Bank 2 Blackboard `REMEMBER`, Bank 3
 *         `WeaveMem` Anchor+Interval Deltas, Bank 4 Causal Episodes + Dead-End Ban)
 *       * Native OS Sleep Inhibit & Persistent `SCHEDULE` (`systemd --user` / Win32 Task Scheduler)
 *   - Drop B (Active Perception Toolbelt + AAPT + CommitJIT):
 *       * `SCROLL_UNTIL` (HashME-tracked smart scroll), `HOVER_PROBE` (tooltip + Icon Atlas)
 *       * Automatic `diff_after_action()` ("What Just Changed" bbox + newly appeared text)
 *       * `AAPT` `< 50 us` pre-compiled milestone policy rules + `CommitJIT` execution verifier
 *   - Drop C (`UI-JIT` Persistent Topological SLAM & Replay):
 *       * Learns verified workflows to `uijit.bin` (CRC32-checked), anti-unifies `$arg0` slots,
 *         replays repeat tasks at 0 LLM calls / 0% drift with single-step Cortex deoptimization.
 */
#ifndef ROSIE_CORE_AGENT_H
#define ROSIE_CORE_AGENT_H

#include "core/rosie_cu_aapt.h"
#include "core/rosie_cu_bridges.h"
#include "core/rosie_cu_exec.h"
#include "core/rosie_cu_ledger.h"
#include "core/rosie_cu_memory.h"
#include "core/rosie_cu_presence.h"
#include "core/rosie_cu_queue.h"
#include "core/rosie_cu_scene.h"
#include "core/rosie_cu_tools.h"
#include "core/rosie_cu_uijit.h"
#include "core/rosie_memory.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_AGENT_MAX_STEPS       80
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

/* Fine-grained visual phase for living Wild Rose mascot choreography (platform-agnostic). */
typedef enum {
    ROSIE_APHASE_IDLE = 0,
    ROSIE_APHASE_PLANNING,
    ROSIE_APHASE_THINKING,
    ROSIE_APHASE_LOOKING,
    ROSIE_APHASE_ACTING,
    ROSIE_APHASE_WATCHING,
    ROSIE_APHASE_ASKING,
    ROSIE_APHASE_DONE,
    ROSIE_APHASE_STOPPED,
    ROSIE_APHASE_FAILED
} RosieAgentPhase;

typedef enum {
    ROSIE_AG_NONE = 0,
    ROSIE_AG_WORKSPACE,     /* switch OS workspace: "1".."10" | "next" | "prev" */
    ROSIE_AG_FOCUS_WIN,
    ROSIE_AG_OPEN_APP,
    ROSIE_AG_OPEN_URL,
    ROSIE_AG_SWITCH_TAB,    /* Switch to existing browser tab by index, title, or URL substring */
    ROSIE_AG_NEW_TAB,       /* Open a new browser tab (optional URL) */
    ROSIE_AG_CLOSE_TAB,     /* Close active browser tab (or matching query) */
    ROSIE_AG_CLICK_A11Y,
    ROSIE_AG_FIND_CLICK,    /* hybrid PP-OCRv4 SOM -> 8B Vision Specialist visual click */
    ROSIE_AG_DOUBLE_CLICK,  /* Double-click element ID or Vision Specialist target */
    ROSIE_AG_RIGHT_CLICK,   /* Right-click element ID or Vision Specialist target */
    ROSIE_AG_DRAG,          /* Smooth pointer drag from arg1 -> arg2 (coords or Vision Specialist!) */
    ROSIE_AG_TYPE,
    ROSIE_AG_KEY,
    ROSIE_AG_SCROLL,
    ROSIE_AG_SCROLL_AT,     /* Move pointer to named pane/coords (A11y/Vision) and scroll that pane */
    ROSIE_AG_SCROLL_UNTIL,  /* HashME-tracked smart scroll until target text appears */
    ROSIE_AG_HOVER_PROBE,   /* tactile tooltip probe + Icon Atlas cache */
    ROSIE_AG_READ_SCREEN,   /* lossless terminal read OR C17 PP-OCRv4 + A11y text read */
    ROSIE_AG_LOOK,          /* resident VLM visual comprehension (0 MB extra VRAM: thumbnails/charts/replies) */
    ROSIE_AG_REMEMBER,      /* store key=arg1, value=arg2 in Bank-2 Active Blackboard */
    ROSIE_AG_SCHEDULE,      /* persistent native OS timer: arg1=when_spec, arg2=goal/cmd */
    ROSIE_AG_SHELL,
    ROSIE_AG_WATCH,         /* 32-frame cycle-filtered calm watcher + WeaveMem delta */
    ROSIE_AG_NOTIFY,        /* non-blocking progress ping to HUD + OS notification */
    ROSIE_AG_ASK,           /* pause & ask user a question (voice or keyboard reply) */
    ROSIE_AG_BACKSTEP,      /* Bank-4 causal rollback: step missed target -> retry cleanly */
    ROSIE_AG_GO_BACK,       /* Browser/UI history back (Bridge v2 `back` -> Alt+Left fallback) */
    ROSIE_AG_WAIT_TEXT,     /* Deterministic DOM/text wait (Bridge v2 `wait` -> MutationObserver) */
    ROSIE_AG_TOOL,          /* Invoke any registered Bridge Registry tool (MCP / PTY / IDE / Watcher) */
    ROSIE_AG_GUIDE,         /* Visually highlight a UI element + speak guidance WITHOUT clicking it */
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
    char                 arg1[512];   /* window/app/url/query/text/key/cmd/mem_key/when/answer */
    char                 arg2[256];   /* optional secondary text (TYPE id text, REMEMBER val, SCHEDULE cmd) */
    char                 thought[160];/* brief 1-line user-visible rationale */
} RosieAgentAction;

typedef struct {
    uint32_t step_num;
    char     channel[16];    /* "WM", "A11y", "Vision", "Term", "OCR", "Tool", "JIT", "Watch", "Shell" */
    char     summary[128];   /* human-readable step trail line */
    char     outcome[48];    /* "ok", "no-op", "denied", "blocked", "settled", "jit", "done" */
    bool     ok;
} RosieAgentTrailItem;

/* Immutable UI snapshot copied safely from the worker thread to the 144 Hz HUD. */
typedef struct {
    RosieAgentState     state;
    RosieAgentPhase     phase;
    uint32_t            step;
    uint32_t            max_steps;
    char                goal[512];
    char                active_app[64];
    char                channel[16];
    char                status_line[512];   /* current action / thought / extracted answer summary */
    char                prompt_text[220];   /* ASK question or Tier-2 confirm description */
    char                last_notice[200];   /* latest NOTIFY / update message */
    int32_t             last_click_x;       /* screen X of latest click (for subtle ripple) */
    int32_t             last_click_y;       /* screen Y of latest click */
    uint32_t            click_seq;          /* increments on every click */
    bool                last_click_os_pointer; /* true ONLY when OS virtual mouse actually moved */
    RosieCuRect         guide_rect;         /* active visual-coach highlight rect (GUIDE action) */
    char                guide_label[96];    /* concise callout shown next to guide_rect */
    uint32_t            guide_duration_ms;  /* auto-fade duration in ms */
    uint32_t            guide_seq;          /* increments on every GUIDE highlight */
    bool                yielded_to_user;    /* true when agent paused because user moved mouse */
    uint32_t            trail_count;
    RosieAgentTrailItem trail[ROSIE_AGENT_TRAIL_CAP];
    uint32_t            a11y_hits;
    uint32_t            vision_hits;
    uint32_t            shell_hits;
    uint32_t            wm_hits;
    uint32_t            jit_hits;
    uint32_t            tool_hits;
    uint32_t            bridge_hits;
    uint32_t            escalate_hits;
    uint32_t            contract_blocks;
    uint32_t            cycle_breaks;
    uint32_t            drift_recoveries;
    uint32_t            ledger_facts;
    uint32_t            phase_idx;            /* 1-based active phase (0 = single-phase / idle) */
    uint32_t            phase_total;          /* total phases in active RosieTaskQueue */
    bool                queue_checkpoint_mode;
    char                phase_title[96];
    uint64_t            updated_us;
} RosieAgentSnapshot;

/* Platform-agnostic Host Vtable implemented by Linux (`agent_linux.c`) / Windows / Tests.
 * All Drop A/B/C extension hooks are optional (NULL-safe) for easy porting and unit mocking. */
typedef struct {
    const char *name;

    /* Core OS & Window Management (Channel 1) */
    bool (*list_windows)(void *ctx, char *out, size_t cap);
    bool (*switch_workspace)(void *ctx, const char *spec);
    bool (*focus_window)(void *ctx, const char *query);
    bool (*open_app)(void *ctx, const char *app_cmd);
    bool (*open_url)(void *ctx, const char *url);
    bool (*read_clipboard)(void *ctx, char *out, size_t cap);
    bool (*run_shell)(void *ctx, const char *cmd, char *out, size_t cap, int *exit_code_out);

    /* Capture live focused-window A11y scene + perceptual tile delta since last capture. */
    bool (*capture_scene)(void *ctx, RosieSceneGraph *scene_out, uint32_t *changed_tiles_out);

    /* Hybrid visual grounding (C17 PP-OCRv4 SOM -> UI-Venus-1.5-8B specialist fallback). */
    bool (*visual_ground)(void *ctx, const char *visual_query, int32_t *x_out, int32_t *y_out);

    /* Optional post-click visual effect verification: returns true if the click visibly mutated the UI;
     * returns false on a dead no-op click and may propose ONE safe runner-up `(retry_x, retry_y)`. */
    bool (*verify_visual_click)(void *ctx, int32_t x, int32_t y,
                                int32_t *retry_x_out, int32_t *retry_y_out);

    /* Universal multimodal visual comprehension (resident VLM, 0 MB extra VRAM):
     * inspects full screen or optional `roi_opt` (e.g. WATCH changed_roi or cursor ROI) and answers `question`.
     */
    bool (*look_screen)(void *ctx, const char *question, const RosieCuRect *roi_opt,
                        char *answer_out, size_t answer_cap);

    /* Optional pointer position query for Pointer-Aware Vision Co-Pilot ("what is this?"). */
    bool (*get_cursor_pos)(void *ctx, int32_t *x_out, int32_t *y_out);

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

    /* ---- Drop A: Lossless Terminal, C17 OCR, Cycle-Filtered Watch & OS Runtime ---- */
    /* Lossless terminal text read (`kitty @ get-text` / `tmux capture-pane`). Optional. */
    bool (*read_terminal)(void *ctx, char *out, size_t cap);
    /* Populate `scene_io` with real C17 `PP-OCRv4` text labels from current screen. Optional. */
    uint32_t (*ocr_scene)(void *ctx, RosieSceneGraph *scene_io);
    /* 32-frame animation-cycle-filtered watch until output settles or `max_secs` elapses. */
    bool (*watch_until_calm)(void *ctx, uint32_t max_secs, RosieWatchCalmResult *res_out,
                             char *delta_summary_out, size_t delta_cap);
    /* Native OS sleep-inhibit toggle while watching long-running CLIs/builds. Optional. */
    void (*inhibit_sleep)(void *ctx, bool enable, const char *reason);
    /* Persistent native OS scheduler (`systemd --user` / Win32 Task Scheduler). Optional. */
    bool (*schedule_task)(void *ctx, const char *job_id, const char *when_spec, const char *cmd);

    /* ---- Drop B: Active Perception Toolbelt (`RosieCuToolbelt`) ---- */
    /* HashME-tracked smart scroll stopping the ms `query` enters viewport or page ends. */
    bool (*scroll_until)(void *ctx, const char *query, int32_t wheel_dy, uint32_t max_steps,
                         RosieScrollUntilResult *res_out);
    /* Tactile hover tooltip probe + persistent Icon Atlas cache. */
    bool (*hover_probe)(void *ctx, const char *app_id, int32_t x, int32_t y,
                        RosieHoverProbeResult *res_out);
    /* 0.1ms "What Just Changed" diff bbox + dirty-ROI micro-OCR of newly appeared text. */
    bool (*diff_after_action)(void *ctx, RosieDiffResult *diff_out,
                              char *new_text_out, size_t new_text_cap);

    /* ---- Drop C: UI-JIT Persistent Topological SLAM Graph Path ---- */
    /* Optional path to persist CRC32-checked `RosieUiJitGraph` (NULL = in-memory only). */
    const char *uijit_path;

    /* ---- Milestone 15: Semantic Markdown Skills Directory (`~/.config/rosie/skills`) ---- */
    const char *skills_dir;

    /* ---- Milestone 19: Persistent Crash-Safe Hierarchical Task Queue Path ---- */
    const char *queue_path;
    bool        task_auto_split;       /* default true when unset? host controls explicit opt-in/out */
    bool        task_checkpoint_mode;  /* true = pause for user approval between phases */

    /* ---- Milestone 17: Universal Local Semantic UI Bridge + Stuck-Only Escalation ---- */
    bool (*bridge_available)(void *ctx);
    bool (*bridge_click)(void *ctx, uint32_t bridge_elem_id, const char *label_hint);
    bool (*bridge_type)(void *ctx, uint32_t bridge_elem_id, const char *text, bool submit);
    bool (*bridge_scroll)(void *ctx, int32_t dy);
    bool (*bridge_navigate)(void *ctx, const char *url);
    bool (*bridge_switch_tab)(void *ctx, const char *query);
    bool (*bridge_new_tab)(void *ctx, const char *url);
    bool (*bridge_close_tab)(void *ctx, const char *query);
    bool (*bridge_read)(void *ctx, char *out, size_t cap);
    bool (*bridge_back)(void *ctx);
    bool (*bridge_wait_text)(void *ctx, const char *needle, int timeout_ms);

    /* Optional stronger planner called ONLY on a single stuck step (`unchanged_streak >= 2`
     * or `backstep_count >= 1` or oscillation cycle / milestone boundary), immediately dropping
     * back to `decide_next` once unstuck. */
    bool (*decide_escalate)(void *ctx, const char *sys_prompt, const char *user_prompt,
                            char *raw_out, size_t raw_cap);

    /* ---- Milestone 20: Universal Multi-Bridge Registry (MCP / PTY / IDE / CDP / Actionable A11y) ---- */
    RosieBridgeRegistry *bridges;
    bool (*a11y_invoke)(void *ctx, const char *label_hint, RosieCuRect rect_hint);
    bool (*a11y_set_text)(void *ctx, const char *label_hint, RosieCuRect rect_hint, const char *text);

    /* ---- Milestone 21: Native Real-Time Desktop Presence (Visual Guide, Human Yield, 5FPS Stream) ---- */
    void (*show_guide)(void *ctx, RosieCuRect rect, const char *label, uint32_t duration_ms);
    bool (*poll_user_takeover)(void *ctx);
    void (*set_llm_busy)(void *ctx, bool busy);
    /* Notify host BEFORE/AFTER moving the OS pointer so Human-Priority Yield never self-pauses on Rosie's own clicks. */
    void (*note_synthetic_pointer)(void *ctx, int32_t x, int32_t y);

    /* ---- Milestone 29: Cross-Session Persistent User Memory (optional, read-only during steps) ---- */
    const RosieUserMemory *user_memory;
    /* Preferred thread-safe callback that formats user_memory under the host's mutex (avoids C-13 race). */
    size_t (*format_user_memory)(void *ctx, char *out, size_t cap);
} RosieAgentHost;

typedef struct RosieAgent RosieAgent;

RosieAgent *rosie_agent_new(const RosieAgentHost *host, void *host_ctx);
void        rosie_agent_free(RosieAgent *a);

/* Start a new live agent mission (cancels any completed/idle state; returns false if busy). */
bool rosie_agent_start(RosieAgent *a, const char *goal, uint32_t max_steps);

/* Milestone 19: Start a hierarchically split managed mission (optional forced split & phase checkpoints). */
bool rosie_agent_start_managed(RosieAgent *a, const char *goal, uint32_t max_steps,
                               bool force_split, bool checkpoint_mode);

/* Resume an interrupted/checkpointed task queue directly from `host.queue_path`! */
bool rosie_agent_resume_queue(RosieAgent *a);

/* Live phase controls for active hierarchical missions (thread-safe). */
bool rosie_agent_skip_phase(RosieAgent *a);
bool rosie_agent_retry_phase(RosieAgent *a);
bool rosie_agent_add_subtask(RosieAgent *a, const char *title, const char *goal);

/* Conversational Ask-Before-Saving & Voice Refinement for Semantic Markdown Skills. */
bool rosie_agent_start_skill_save(RosieAgent *a, const char *hint);
bool rosie_agent_start_skill_refine(RosieAgent *a, const char *skill_query);

/* Immediate live controls (safe to call from HUD thread, CLI IPC, D-Bus, or voice thread). */
void rosie_agent_stop(RosieAgent *a);
void rosie_agent_pause(RosieAgent *a);
void rosie_agent_resume(RosieAgent *a);
bool rosie_agent_approve(RosieAgent *a);
bool rosie_agent_deny(RosieAgent *a);

/* Answer an active ASK prompt OR inject live mid-flight steering while RUNNING/WATCHING! */
bool rosie_agent_reply(RosieAgent *a, const char *text);

/* Explicit mid-flight steering while RUNNING / WATCHING / PAUSED without stopping the mission. */
bool rosie_agent_steer(RosieAgent *a, const char *note);

/* Pointer-Aware Vision Co-Pilot: crops a crisp 640x480 ROI around the live pointer (if host
 * provides `get_cursor_pos`) and queries `look_screen` without interrupting background tasks.
 */
bool rosie_agent_look_cursor(RosieAgent *a, const char *question,
                             char *answer_out, size_t answer_cap);

/* Thread-safe copy of the latest agent HUD snapshot. */
void            rosie_agent_get_snapshot(RosieAgent *a, RosieAgentSnapshot *out);
bool            rosie_agent_get_last_perception(RosieAgent *a, char *out, size_t cap);
RosieAgentState rosie_agent_get_state(RosieAgent *a);
const char     *rosie_agent_state_name(RosieAgentState st);

/* Accessors for diagnostics & unit tests (UI-JIT graph, World Ledger, Task Queue & AAPT rules). */
const RosieUiJitGraph *rosie_agent_get_uijit(const RosieAgent *a);
const RosieCuLedger   *rosie_agent_get_ledger(const RosieAgent *a);
const RosieTaskQueue  *rosie_agent_get_queue(const RosieAgent *a);
void                   rosie_agent_copy_queue(RosieAgent *a, RosieTaskQueue *out);
bool                   rosie_agent_add_aapt_rules(RosieAgent *a, const char *spec_text);

/* Pure deterministic helpers (unit-tested directly in `tests/test_core.c`!): */
bool            rosie_agent_goal_requires_reading(const char *goal);
bool            rosie_agent_is_terminal_focus_click(const char *app_id, const char *target_desc);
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
