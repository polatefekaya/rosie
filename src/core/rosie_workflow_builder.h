/* Pure C17 Voice-Driven Workflow Builder State Machine (`src/core/rosie_workflow_builder.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux (Wayland + X11), Windows, and macOS.
 *
 * Single Responsibility (SRP):
 *   Turns natural voice commands + interactive picker captures (Wild-Rose browser semantic
 *   anchors OR native screenshot crop anchors) into clean, deterministic, self-healing
 *   `RosieWorkflow` YAML files without ever asking the user to hand-edit YAML.
 */
#ifndef ROSIE_CORE_WORKFLOW_BUILDER_H
#define ROSIE_CORE_WORKFLOW_BUILDER_H

#include "core/rosie_workflow.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_WFB_NONE = 0,
    /* Session-level & saved-workflow commands (valid when builder is idle OR active) */
    ROSIE_WFB_START,        /* Start recording a new workflow (`arg` = workflow name/goal) */
    ROSIE_WFB_RUN,          /* Run a saved workflow (`arg` = name/slug) */
    ROSIE_WFB_DRY_RUN,      /* Dry-run a saved workflow (`arg` = name/slug) */
    ROSIE_WFB_RESUME,       /* Resume a paused workflow checkpoint (`arg` = name/slug) */
    ROSIE_WFB_STOP,         /* Stop running workflow(s) (`arg` = optional name/slug) */
    ROSIE_WFB_LIST,         /* List saved workflows */
    /* Active-builder step recording commands */
    ROSIE_WFB_PICK_CLICK,   /* Launch picker and append CLICK step (`arg` = human target label) */
    ROSIE_WFB_PICK_TYPE,    /* Launch picker and append TYPE step (`arg` = text to type) */
    ROSIE_WFB_PICK_EXTRACT, /* Launch picker and append EXTRACT step (`var_name`/`arg` = var) */
    ROSIE_WFB_WAIT,         /* Append WAIT step (`arg` = literal text or "" for DOM-calm, `wait_ms`) */
    ROSIE_WFB_KEY,          /* Append KEY step (`arg` = key combo e.g. "Return", "Ctrl+V") */
    ROSIE_WFB_SCROLL,       /* Append SCROLL step (`scroll_dy` = +6 down / -6 up) */
    ROSIE_WFB_THINK,        /* Append local AI THINK step (`arg` = prompt, `var_name`, `if_contains`) */
    ROSIE_WFB_GATE,         /* Append confirmation GATE step (`arg` = confirmation prompt) */
    ROSIE_WFB_UNDO,         /* Remove the last appended step */
    ROSIE_WFB_SAVE,         /* Save workflow YAML to disk and close builder */
    ROSIE_WFB_SAVE_AND_RUN, /* Save workflow YAML and immediately execute it */
    ROSIE_WFB_CANCEL,       /* Discard draft and close builder */
    ROSIE_WFB_CHAT          /* Conversational reply inside active studio without mutating draft */
} RosieWfBuilderAction;

typedef struct {
    RosieWfBuilderAction action;
    char                 arg[256];        /* workflow name, target hint, typed text, key, prompt, or var */
    char                 var_name[48];    /* extracted/think variable name (e.g. "draft") */
    char                 if_contains[96]; /* optional branch guard for THINK steps */
    char                 say[256];        /* optional natural-language reply in user's spoken language */
    bool                 prefer_native;   /* true when user explicitly asked for screen crop / native app */
    bool                 submit;          /* true for TYPE steps when user says "and submit/enter" */
    int32_t              wait_ms;         /* for WAIT steps */
    int32_t              scroll_dy;       /* for SCROLL steps */
} RosieWfBuilderCmd;

typedef struct {
    bool          active;
    bool          awaiting_name;
    bool          last_target_is_native; /* true after native step so key/wait/scroll target native OS */
    RosieWorkflow draft;
    uint32_t      step_seq;
    char          last_tab_alias[32];
    char          last_tab_host[96];
    char          last_app_id[64];
} RosieWfBuilder;

/* Lifecycle */
void rosie_wf_builder_init(RosieWfBuilder *b);
bool rosie_wf_builder_start(RosieWfBuilder *b, const char *name_or_goal, const char *dir_opt);
bool rosie_wf_builder_rename(RosieWfBuilder *b, const char *name_or_goal, const char *dir_opt);
void rosie_wf_builder_cancel(RosieWfBuilder *b);
bool rosie_wf_builder_is_active(const RosieWfBuilder *b);

/* Parse a spoken utterance into a deterministic workflow builder / control command.
 * When `builder_active == false`, matches explicit workflow lifecycle commands (create/run/dry-run/
 * resume/stop/list) or a saved workflow voice trigger in `store_opt`.
 * When `builder_active == true`, also matches interactive step recording commands (click/type/
 * extract/wait/key/scroll/undo/save/cancel). */
bool rosie_wf_builder_parse_utterance(const char               *utterance,
                                      bool                      builder_active,
                                      const RosieWorkflowStore *store_opt,
                                      RosieWfBuilderCmd        *cmd_out);

/* Append a browser step from a Wild-Rose Element Picker result (`anchor` + `page_url`).
 * Automatically prepends a deduplicated `ROSIE_WF_STEP_TAB` step for `page_url` if needed! */
bool rosie_wf_builder_add_web_step(RosieWfBuilder            *b,
                                   RosieWorkflowStepKind      kind,
                                   const char                *page_url,
                                   const RosieSemanticAnchor *anchor,
                                   const char                *text_or_var,
                                   bool                       submit,
                                   char                      *summary_out,
                                   size_t                     summary_cap);

/* Append a native OS desktop step from a Screenshot Crop Picker result (`visual`).
 * Automatically prepends a `ROSIE_WF_STEP_APP` focus step if switching apps! */
bool rosie_wf_builder_add_native_step(RosieWfBuilder          *b,
                                      RosieWorkflowStepKind    kind,
                                      const RosieVisualAnchor *visual,
                                      const char              *text_or_var,
                                      bool                     submit,
                                      char                    *summary_out,
                                      size_t                   summary_cap);

/* Append non-picker deterministic & bounded-AI steps (`wait`, `key`, `scroll`, `think`, `gate`). */
bool rosie_wf_builder_add_wait(RosieWfBuilder *b, const char *until_text, int32_t quiet_ms);
bool rosie_wf_builder_add_key(RosieWfBuilder *b, const char *key_combo);
bool rosie_wf_builder_add_scroll(RosieWfBuilder *b, int32_t dy);
bool rosie_wf_builder_add_think(RosieWfBuilder *b, const char *prompt,
                                const char *into_var, const char *if_contains);
bool rosie_wf_builder_add_gate(RosieWfBuilder *b, const char *prompt, RosieWorkflowGateMode mode);
bool rosie_wf_builder_undo(RosieWfBuilder *b);

/* Universal Language-Agnostic LLM Studio Interpreter (backed by shared `rosie_intent` core):
 * Builds a structured studio context prompt (including all extracted `{{vars}}` and active lane)
 * and parses the Brain's single compact JSON command into `RosieWfBuilderCmd`. */
const char *rosie_wf_builder_llm_system_prompt(void);
size_t      rosie_wf_builder_build_llm_prompt(const RosieWfBuilder *b,
                                              const char           *utterance,
                                              const char           *lang,
                                              char                 *out,
                                              size_t                cap);
bool        rosie_wf_builder_parse_llm_json(const char *raw, RosieWfBuilderCmd *cmd_out);

/* Portable OS-agnostic Workflow Studio Host vtable (shared by Linux GTK4/Wayland AND Windows Win32).
 * `lock`/`unlock` are optional mutex hooks; studio core ONLY holds them around fast in-memory state
 * mutations and NEVER across blocking `llm_decide`, `pick_web`, `pick_native`, or `speak_cue` I/O! */
typedef struct {
    void     (*lock)(void *ctx);
    void     (*unlock)(void *ctx);
    bool     (*bridge_connected)(void *ctx);
    void     (*speak_cue)(void *ctx, const char *cue_text);
    bool     (*llm_decide)(void *ctx, const char *sys_prompt, const char *user_prompt,
                           char *raw_out, size_t raw_cap);
    bool     (*pick_web)(void *ctx, const char *prompt, RosieSemanticAnchor *anchor_out,
                         char *url_out, size_t url_cap);
    bool     (*pick_native)(void *ctx, const char *prompt, RosieVisualAnchor *visual_out);
    bool     (*run_workflow)(void *ctx, const char *slug, bool dry_run);
    bool     (*resume_workflow)(void *ctx, const char *slug);
    uint32_t (*stop_workflow)(void *ctx, const char *slug_or_null);
    const char *workflows_dir_opt; /* NULL -> rosie_workflow_default_dir() */
} RosieWfStudioHost;

/* Execute a single parsed workflow studio/control command via `host`, writing spoken reply to `say_out`. */
bool rosie_wf_studio_exec_cmd(RosieWfBuilder          *b,
                              const RosieWfStudioHost *host,
                              void                    *hctx,
                              const RosieWfBuilderCmd *cmd,
                              const char              *lang,
                              char                    *say_out,
                              size_t                   say_cap);

/* Portable chat turn pre-router:
 *   - Active studio awaiting name -> names draft & launches picker
 *   - Active studio recording     -> routes through unified LLM `rosie_intent` core (any language!)
 *   - Idle                        -> fast-paths exact saved workflow triggers; leaves NL to Chat Brain. */
bool rosie_wf_studio_handle_utterance(RosieWfBuilder          *b,
                                      const RosieWfStudioHost *host,
                                      void                    *hctx,
                                      const char              *utterance,
                                      const char              *lang,
                                      char                    *say_out,
                                      size_t                   say_cap);

/* Handle Chat Brain's structured `"intent":"workflow"` `workflow_op` string portably across OSes. */
bool rosie_wf_studio_handle_llm_op(RosieWfBuilder          *b,
                                   const RosieWfStudioHost *host,
                                   void                    *hctx,
                                   const char              *workflow_op,
                                   const char              *lang,
                                   char                    *say_out,
                                   size_t                   say_cap);

/* Finalize and atomically save the draft workflow YAML to `b->draft.path` (creating parent dir). */
bool rosie_wf_builder_save(RosieWfBuilder *b, char *saved_path_out, size_t path_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_BUILDER_H */
