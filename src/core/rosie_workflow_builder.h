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
    ROSIE_WFB_PICK_EXTRACT, /* Launch picker and append EXTRACT step (`arg` = var name) */
    ROSIE_WFB_WAIT,         /* Append WAIT step (`arg` = text or "", `wait_ms` = delay) */
    ROSIE_WFB_KEY,          /* Append KEY step (`arg` = key combo e.g. "Return") */
    ROSIE_WFB_SCROLL,       /* Append SCROLL step (`scroll_dy` = +6 down / -6 up) */
    ROSIE_WFB_UNDO,         /* Remove the last appended step */
    ROSIE_WFB_SAVE,         /* Save workflow YAML to disk and close builder */
    ROSIE_WFB_SAVE_AND_RUN, /* Save workflow YAML and immediately execute it */
    ROSIE_WFB_CANCEL        /* Discard draft and close builder */
} RosieWfBuilderAction;

typedef struct {
    RosieWfBuilderAction action;
    char                 arg[256];       /* workflow name, target hint, typed text, key, or var */
    bool                 prefer_native;  /* true when user explicitly asked for screen crop / native app */
    bool                 submit;         /* true for TYPE steps when user says "and submit/enter" */
    int32_t              wait_ms;        /* for WAIT steps */
    int32_t              scroll_dy;      /* for SCROLL steps */
} RosieWfBuilderCmd;

typedef struct {
    bool          active;
    bool          awaiting_name;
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

/* Append non-picker deterministic steps (`wait`, `key`, `scroll`). */
bool rosie_wf_builder_add_wait(RosieWfBuilder *b, const char *until_text, int32_t quiet_ms);
bool rosie_wf_builder_add_key(RosieWfBuilder *b, const char *key_combo);
bool rosie_wf_builder_add_scroll(RosieWfBuilder *b, int32_t dy);
bool rosie_wf_builder_undo(RosieWfBuilder *b);

/* Finalize and atomically save the draft workflow YAML to `b->draft.path` (creating parent dir). */
bool rosie_wf_builder_save(RosieWfBuilder *b, char *saved_path_out, size_t path_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_BUILDER_H */
