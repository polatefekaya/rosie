/* Pure C17 Deterministic Hybrid Workflow Engine (`src/core/rosie_workflow.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS via one narrow Dependency-Inversion `RosieWorkflowHost` vtable.
 *
 * Design principles:
 *   1. Deterministic Skeleton + Bounded AI Islands:
 *      95%+ of steps execute deterministically in milliseconds (0 LLM calls, 0 VRAM); optional
 *      `think` steps invoke the local brain for a single bounded decision/transform.
 *   2. Two-Lane Execution (Never Hijacks Your PC While Gaming/Working):
 *      - `ROSIE_WF_LANE_BROWSER_BG`: runs completely silently inside background browser tabs via
 *        Browser Bridge v3 (zero focus steal, zero pointer/keyboard hijack, zero clipboard clobber).
 *      - `ROSIE_WF_LANE_NATIVE_FG` / `HYBRID`: respects `is_user_busy()` Game-Guard deferral when
 *        triggered by a schedule, and executes native UI steps via 3-tier self-healing anchors.
 *   3. 3-Tier Self-Healing Cascade:
 *      - Browser steps: Semantic Anchor (DOM/Shadow DOM) -> Tier-3 Brain heal + auto-persist `.yaml`.
 *      - Native steps : Visual Crop Anchor (dHash local template search, <2 ms, 0 VRAM) ->
 *                       Tier-2 OCR label -> Tier-3 Vision Specialist heal + auto-persist `.yaml`.
 *   4. In-Memory Variables (`{{var}}`) + Explicit Safety Gates (`auto` | `confirm` | `dry_run`).
 */
#ifndef ROSIE_CORE_WORKFLOW_H
#define ROSIE_CORE_WORKFLOW_H

#include "core/rosie_cu_scene.h"
#include "core/rosie_workflow_anchor.h"
#include "core/rosie_workflow_recover.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_WF_MAX_STEPS      32
#define ROSIE_WF_MAX_VARS       24
#define ROSIE_WF_MAX_TABS       8
#define ROSIE_WF_MAX_TRIGGERS   6
#define ROSIE_WF_STORE_MAX      64
#define ROSIE_WF_VAR_VAL_CAP    2048

typedef enum {
    ROSIE_WF_LANE_BROWSER_BG = 0, /* Silent background browser tabs (never steals focus!) */
    ROSIE_WF_LANE_NATIVE_FG,      /* Foreground native desktop (defers if gaming/active) */
    ROSIE_WF_LANE_HYBRID          /* Mixes background browser tabs + native desktop steps */
} RosieWorkflowLane;

typedef enum {
    ROSIE_WF_GATE_AUTO = 0,       /* Execute automatically without pausing */
    ROSIE_WF_GATE_CONFIRM,        /* Ask user confirmation at `gate` steps */
    ROSIE_WF_GATE_DRY_RUN         /* Simulate & log all mutating steps without clicking/sending */
} RosieWorkflowGateMode;

typedef enum {
    ROSIE_WF_STEP_NONE = 0,
    ROSIE_WF_STEP_TAB,            /* Open or reuse a background browser tab handle */
    ROSIE_WF_STEP_APP,            /* Focus or open a native OS application */
    ROSIE_WF_STEP_CLICK,          /* Click Semantic Anchor (browser) or Visual Crop Anchor (native) */
    ROSIE_WF_STEP_TYPE,           /* Type/fill `{{template}}` into anchor (optional submit) */
    ROSIE_WF_STEP_KEY,            /* Send key/combo to tab or active native window */
    ROSIE_WF_STEP_SCROLL,         /* Scroll tab or native window (`scroll_dy`) */
    ROSIE_WF_STEP_WAIT,           /* Wait for DOM calm (`quiet_ms`), text, or bounded delay */
    ROSIE_WF_STEP_EXTRACT,        /* Extract text from DOM/crop/page into `{{into_var}}` */
    ROSIE_WF_STEP_THINK,          /* Bounded single-shot local AI island + optional branch guard */
    ROSIE_WF_STEP_GATE            /* Explicit human-in-the-loop safety checkpoint */
} RosieWorkflowStepKind;

typedef enum {
    ROSIE_WF_ON_FAIL_ABORT = 0,
    ROSIE_WF_ON_FAIL_STOP_QUIETLY,
    ROSIE_WF_ON_FAIL_SKIP_NEXT,
    ROSIE_WF_ON_FAIL_CONTINUE
} RosieWorkflowBranchPolicy;

typedef enum {
    ROSIE_WF_STATUS_OK = 0,
    ROSIE_WF_STATUS_STOPPED_QUIETLY,
    ROSIE_WF_STATUS_DEFERRED,
    ROSIE_WF_STATUS_DENIED,
    ROSIE_WF_STATUS_NEEDS_USER,      /* Blocked by login/2FA/CAPTCHA/permission -> needs human action */
    ROSIE_WF_STATUS_CANCELLED,       /* Cleanly cancelled mid-run via cooperative cancellation */
    ROSIE_WF_STATUS_CIRCUIT_OPEN,    /* Scheduled run blocked by SRE circuit breaker after N failures */
    ROSIE_WF_STATUS_ALREADY_RUNNING, /* Per-workflow single-instance lock prevented overlapping run */
    ROSIE_WF_STATUS_FAILED
} RosieWorkflowStatus;

typedef struct {
    char                      id[48];
    RosieWorkflowStepKind     kind;
    char                      tab_alias[32];    /* Logical tab handle ("ig", "claude", etc.) */
    char                      url[256];         /* For `tab` step (supports `{{vars}}`) */
    bool                      reuse_tab;        /* Default true for `tab` */
    bool                      background;       /* Default true for `tab` */
    bool                      close_on_finish;  /* RAII: auto-close tab on exit (even on fail/cancel) */
    char                      app_id[64];       /* For `app` step */
    char                      app_cmd[160];     /* Optional launch command if not open */
    char                      text[512];        /* For `type` (supports `{{vars}}`) */
    char                      key[64];          /* For `key` (e.g. "Return", "Ctrl+Shift+V") */
    bool                      submit;           /* For `type` */
    int32_t                   scroll_dy;        /* For `scroll` (>0 down, <0 up) */
    char                      into_var[48];     /* For `extract` / `think` output variable name */
    char                      until_text[128];  /* For `wait`: literal text or "" for DOM calm */
    int32_t                   quiet_ms;         /* For `wait` DOM-calm duration */
    int32_t                   timeout_ms;       /* For `wait` hard timeout */
    RosieWorkflowBranchPolicy on_timeout;       /* For `wait` timeout handling */
    char                      prompt[512];      /* For `think` / `gate` (supports `{{vars}}`) */
    char                      if_contains[96];  /* Optional `think` branch guard */
    char                      if_equals[64];    /* Optional `think` exact branch guard */
    RosieWorkflowBranchPolicy on_false;         /* Policy when `think` branch guard is false */
    RosieWorkflowGateMode     gate_mode;        /* Override for `gate` step */

    char                      dedupe_on[96];    /* Idempotency key template (e.g. "{{incoming_dm}}") */
    int32_t                   retries;          /* Transient UI retries before AI escalation (default 2) */
    int32_t                   retry_delay_ms;   /* Base exponential backoff delay in ms (default 400) */

    bool                      has_semantic;     /* True when `semantic` anchor is populated */
    RosieSemanticAnchor       semantic;
    bool                      has_visual;       /* True when `visual` crop anchor is populated */
    RosieVisualAnchor         visual;
} RosieWorkflowStep;

typedef struct {
    char                  slug[64];
    char                  path[512];
    char                  name[96];
    char                  description[200];
    RosieWorkflowLane     lane;
    RosieWorkflowGateMode default_gate;
    char                  schedule[64];         /* e.g. "every 30m", "daily 09:00", "" */
    bool                  enabled;
    uint32_t              max_failures;         /* SRE circuit breaker threshold (0 -> default 3) */
    char                  triggers[ROSIE_WF_MAX_TRIGGERS][96];
    uint32_t              n_triggers;
    RosieWorkflowStep     steps[ROSIE_WF_MAX_STEPS];
    uint32_t              n_steps;
} RosieWorkflow;

typedef struct {
    RosieWorkflow items[ROSIE_WF_STORE_MAX];
    uint32_t      count;
} RosieWorkflowStore;

typedef struct {
    char key[48];
    char value[ROSIE_WF_VAR_VAL_CAP];
} RosieWorkflowVar;

typedef struct {
    RosieWorkflowVar items[ROSIE_WF_MAX_VARS];
    uint32_t         count;
} RosieWorkflowVars;

typedef struct {
    uint32_t step_index;
    char     step_id[48];
    char     tier[24];         /* "Bridge-Anchor"|"Patch-dHash"|"OCR"|"Self-Healed"|"DryRun"|"Think"|"Gate" */
    bool     ok;
    bool     healed;
    uint32_t elapsed_ms;
    char     note[160];
} RosieWorkflowStepLog;

typedef struct {
    RosieWorkflowStatus  status;
    uint32_t             steps_executed;
    uint32_t             steps_healed;
    uint32_t             steps_recovered;  /* Obstacles/modals cleared via Vision/Brain escalation */
    uint32_t             resumed_from_step;/* Non-zero when resumed from a durable step checkpoint */
    uint32_t             retries_used;     /* Total transient retries performed before AI escalation */
    uint32_t             tabs_closed;      /* Tabs cleaned up via RAII `close_on_finish` */
    bool                 dedupe_skipped;   /* True when stopped quietly by idempotency hash ring */
    uint32_t             failed_step_idx;
    uint32_t             total_ms;
    bool                 persisted_healed;
    char                 summary[256];
    RosieWorkflowStepLog log[ROSIE_WF_MAX_STEPS];
    uint32_t             log_count;
} RosieWorkflowRunReport;

/* Narrow Dependency-Inversion Platform Host Vtable (Linux | Win32 | Unit-Test Mock). */
typedef struct {
    const char *name;

    /* Presence / Game-Guard & Cooperative Cancellation checks: */
    bool (*is_user_busy)(void *ctx);
    bool (*is_cancelled)(void *ctx);

    /* Silent Background Browser Lane (Protocol v3): */
    bool (*bg_tab)(void *ctx, const char *url, bool reuse, int32_t *tab_id_out, int timeout_ms);
    bool (*browser_close_tab)(void *ctx, int32_t tab_id, int timeout_ms);
    bool (*browser_click)(void *ctx, int32_t tab_id, const RosieSemanticAnchor *anchor, int timeout_ms);
    bool (*browser_type)(void *ctx, int32_t tab_id, const RosieSemanticAnchor *anchor,
                         const char *text, bool submit, int timeout_ms);
    bool (*browser_key)(void *ctx, int32_t tab_id, const RosieSemanticAnchor *anchor_opt,
                        const char *key, int timeout_ms);
    bool (*browser_scroll)(void *ctx, int32_t tab_id, int32_t dy, int timeout_ms);
    bool (*browser_navigate)(void *ctx, int32_t tab_id, const char *url, int timeout_ms);
    bool (*browser_extract)(void *ctx, int32_t tab_id, const RosieSemanticAnchor *anchor_opt,
                            char *out, size_t out_cap, int timeout_ms);
    bool (*browser_wait_calm)(void *ctx, int32_t tab_id, const char *needle_opt,
                              int quiet_ms, int timeout_ms);
    /* Tier-3 Browser Self-Healer: given `fallback_intent`, inspect `tab_id` and return updated anchor. */
    bool (*heal_browser_anchor)(void *ctx, int32_t tab_id, const char *fallback_intent,
                                RosieSemanticAnchor *healed_out);

    /* Native OS Desktop Lane (3-Tier Visual Crop -> OCR -> Vision Specialist Self-Heal): */
    bool (*focus_or_open_app)(void *ctx, const char *app_id, const char *cmd_opt);
    /* Optional live window bounding box for window-relative visual crop anchors (survives tiling/moves). */
    bool (*get_window_rect)(void *ctx, const char *app_id_opt, RosieCuRect *rect_out);
    /* Allocate & return fresh RGB888 full-screen buffer (caller frees via free()). */
    bool (*capture_rgb)(void *ctx, uint8_t **rgb_out, int32_t *w_out, int32_t *h_out);
    bool (*ocr_find_label)(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                           const char *label, int32_t *cx_out, int32_t *cy_out);
    bool (*ocr_read_rect)(void *ctx, const uint8_t *rgb, int32_t w, int32_t h,
                          RosieCuRect rect, char *out, size_t out_cap);
    bool (*vision_ground)(void *ctx, const char *intent, int32_t *cx_out, int32_t *cy_out);
    bool (*native_click)(void *ctx, int32_t x, int32_t y);
    bool (*native_type)(void *ctx, const char *text, bool submit);
    bool (*native_key)(void *ctx, const char *combo);
    bool (*native_scroll)(void *ctx, int32_t dy);
    void (*sleep_ms)(void *ctx, uint32_t ms);

    /* Bounded Local AI Island (`think`), Stuck-Step Obstacle Diagnosis, & Confirmation Gate: */
    bool (*think_local)(void *ctx, const char *prompt, char *out, size_t out_cap);
    /* Escalated ONLY when a deterministic step genuinely fails: inspects live background tab DOM
     * (`is_browser == true`) or live veiled screenshot (`is_browser == false`) and returns a
     * JSON `RosieWfRecoveryPlan` explaining what is blocking the step and how to clear it. */
    bool (*diagnose_stuck_step)(void *ctx, bool is_browser, int32_t tab_id,
                                const char *sys_prompt, const char *user_prompt,
                                char *raw_json_out, size_t raw_cap);
    bool (*confirm_gate)(void *ctx, const char *prompt);
    void (*on_step_progress)(void *ctx, uint32_t step_idx, uint32_t total_steps,
                             const char *step_id, const char *note);
} RosieWorkflowHost;

typedef struct {
    bool        triggered_by_schedule;      /* Enables Game-Guard deferral & SRE circuit breaker */
    bool        dry_run;                    /* Forces dry-run across every mutating step */
    bool        persist_healed;             /* Auto-saves healed anchors back to `wf->path` (default true) */
    bool        disable_obstacle_recovery;  /* Opt-out of stuck-step Vision/Brain escalation */
    bool        resume_from_checkpoint;     /* Resume from durable checkpoint if valid */
    const char *state_path_opt;             /* Explicit durable state path (NULL -> auto for saved workflows) */
    uint32_t    max_step_recoveries;        /* 0 -> default 2 obstacle clearances per stuck step */
    uint32_t    max_total_recoveries;       /* 0 -> default 4 obstacle clearances per workflow run */
} RosieWorkflowRunOpts;

/* Directory & persistence helpers (~/.config/rosie/workflows or %APPDATA%\Rosie\workflows) */
char    *rosie_workflow_default_dir(void);
void     rosie_workflow_slugify(const char *name, char *slug_out, size_t cap);
uint32_t rosie_workflow_load_dir(RosieWorkflowStore *store, const char *dir);
const RosieWorkflow *rosie_workflow_find(const RosieWorkflowStore *store, const char *query);
const RosieWorkflow *rosie_workflow_match_trigger(const RosieWorkflowStore *store, const char *spoken);

/* Zero-dependency pure-C17 declarative YAML parser & atomic round-trip serializer */
bool   rosie_workflow_parse_yaml(const char *yaml_text, const char *slug_hint,
                                 const char *path_hint, RosieWorkflow *out);
size_t rosie_workflow_format_yaml(const RosieWorkflow *wf, char *out, size_t out_cap);
bool   rosie_workflow_save_file(const RosieWorkflow *wf);
bool   rosie_workflow_set_enabled(const char *path, bool enabled);
bool   rosie_workflow_delete(const char *path);

/* In-memory variable store & safe `{{var}}` interpolation (never touches OS clipboard!) */
void        rosie_wf_vars_init(RosieWorkflowVars *vars);
bool        rosie_wf_vars_set(RosieWorkflowVars *vars, const char *key, const char *value);
const char *rosie_wf_vars_get(const RosieWorkflowVars *vars, const char *key);
size_t      rosie_wf_expand_vars(const RosieWorkflowVars *vars, const char *tmpl,
                                 char *out, size_t out_cap);

/* Execute a workflow deterministically with 3-tier self-healing, in-memory vars & safety gates.
 * Note: `wf` is non-const so Tier-3 self-healing can update anchors in place (and persist to disk).
 */
RosieWorkflowStatus rosie_workflow_run(RosieWorkflow            *wf,
                                       const RosieWorkflowHost  *host,
                                       void                     *host_ctx,
                                       const RosieWorkflowRunOpts *opts_opt,
                                       RosieWorkflowVars        *vars_io,
                                       RosieWorkflowRunReport   *report_out);

/* Portable schedule normalizer: translates human-friendly intervals ("every 30m", "every 2 hours",
 * "daily 09:00", "weekdays 08:30", "hourly") OR native systemd OnCalendar specs ("*:0/15",
 * "Mon 09:00") into a validated canonical calendar expression. Returns false on invalid specs. */
bool rosie_workflow_normalize_schedule(const char *spec, char *calendar_out, size_t cap);

/* Human-readable enum name helpers */
const char *rosie_workflow_lane_name(RosieWorkflowLane lane);
const char *rosie_workflow_gate_name(RosieWorkflowGateMode gate);
const char *rosie_workflow_step_kind_name(RosieWorkflowStepKind kind);
const char *rosie_workflow_status_name(RosieWorkflowStatus status);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_H */
