/* Pure C17 Stuck-Step Obstacle & Modal Recovery Policy (`src/core/rosie_workflow_recover.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 dependencies — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Single Responsibility (SRP):
 *   Owns ONLY the stateless prompt builder, hardened JSON recovery-plan parser, and hard
 *   deterministic safety gate for stuck deterministic workflow steps (popups, cookie banners,
 *   splash screens, wrong landing screens, login/2FA/CAPTCHA walls, and fatal errors).
 *
 * Never executes OS/browser I/O directly — `rosie_workflow.c` orchestrates execution via the
 * narrow `RosieWorkflowHost` vtable (Dependency Inversion).
 */
#ifndef ROSIE_CORE_WORKFLOW_RECOVER_H
#define ROSIE_CORE_WORKFLOW_RECOVER_H

#include "core/rosie_workflow_anchor.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    ROSIE_WF_OBS_NONE = 0,
    ROSIE_WF_OBS_DISMISS_MODAL,  /* Benign blocking modal/popup/splash/cookie banner -> dismiss & retry */
    ROSIE_WF_OBS_UNBLOCK_NAV,    /* Wrong screen / landing page -> 1-2 corrective hops & retry */
    ROSIE_WF_OBS_NEEDS_USER,     /* Login, 2FA, CAPTCHA, permission, or payment -> pause for human! */
    ROSIE_WF_OBS_UNRECOVERABLE   /* 404/503/offline/crash -> fail cleanly with plain-English diagnosis */
} RosieWfObstacleKind;

typedef enum {
    ROSIE_WF_RACT_NONE = 0,
    ROSIE_WF_RACT_KEY,           /* Benign dismiss/nav key (Escape, Return, Space, Alt+Left, Tab) */
    ROSIE_WF_RACT_CLICK_ANCHOR,  /* Browser DOM click via Semantic Anchor */
    ROSIE_WF_RACT_CLICK_TARGET,  /* Native click via OCR / Vision target description */
    ROSIE_WF_RACT_NAVIGATE       /* Browser background tab URL navigation recovery */
} RosieWfRecoveryActionKind;

typedef struct {
    RosieWfObstacleKind       kind;
    RosieWfRecoveryActionKind action;
    char                      diagnosis[180]; /* Human-readable explanation of what blocked the step */
    char                      key[32];        /* For ROSIE_WF_RACT_KEY */
    char                      target[160];    /* For ROSIE_WF_RACT_CLICK_TARGET or ROSIE_WF_RACT_NAVIGATE */
    RosieSemanticAnchor       anchor;         /* For ROSIE_WF_RACT_CLICK_ANCHOR */
} RosieWfRecoveryPlan;

const char *rosie_wf_obstacle_kind_name(RosieWfObstacleKind kind);
const char *rosie_wf_recovery_action_name(RosieWfRecoveryActionKind action);

/* Model-agnostic system prompt asking Vision/Brain to diagnose a stuck workflow step. */
const char *rosie_wf_recover_system_prompt(void);

/* Build a concise, bounded user prompt describing the failed step & live DOM/screen context. */
size_t rosie_wf_recover_build_prompt(const char *workflow_name,
                                     const char *step_id,
                                     const char *step_action,
                                     const char *target_intent,
                                     const char *app_or_url,
                                     const char *live_context_opt,
                                     uint32_t    attempt_num,
                                     uint32_t    max_attempts,
                                     char       *out,
                                     size_t      out_cap);

/* Parse a raw LLM/VLM response (strips `<think>`, markdown fences, handles escaped quotes)
 * into `plan_out`. Returns true if a valid obstacle classification was extracted. */
bool rosie_wf_recover_parse_plan(const char *raw_response, RosieWfRecoveryPlan *plan_out);

/* Hard Deterministic Safety Gate (cannot be overridden by any LLM output):
 * Returns true ONLY if `plan` is safe to execute autonomously (benign modal/splash dismissal
 * or safe navigation). Rejects ANY destructive, financial, auth/login, 2FA, CAPTCHA/anti-bot,
 * permission-grant, or dangerous shortcut action (writing an explanation into `reason_out`).
 * Note: `rosie_workflow_run()` automatically promotes rejected plans to `ROSIE_WF_OBS_NEEDS_USER`. */
bool rosie_wf_recover_is_safe_autonomous(const RosieWfRecoveryPlan *plan,
                                         char *reason_out,
                                         size_t reason_cap);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_WORKFLOW_RECOVER_H */
