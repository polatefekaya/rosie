/* Native Windows 10/11 Agent & Hybrid Workflow Host Adapter (`src/win32/win_agent.{h,c}`).
 *
 * Bridges Rosie's pure-C17 `RosieAgent`, `RosieWorkflow`, `RosieCuBridge` (Browser Bridge v3),
 * and `RosieWorkflowState` (dedupe ring, SRE circuit breaker, step checkpoints) to native Win32:
 *   - Accessibility : `IUIAutomation` COM (`win_uia.cpp`)
 *   - Input         : Multi-monitor `SendInput` (`win_input.c`)
 *   - Capture       : `WDA_EXCLUDEFROMCAPTURE`-veiled GDI capture + `GetWindowRect` (`win_crop.c`)
 *   - Game-Guard    : 3-layer anti-cheat-safe Windows Game Guard (`win_game_guard.c`)
 *   - Browser Lane  : Silent background tabs via `ws://127.0.0.1:7879` (`rosie_cu_bridge.c`)
 */
#ifndef ROSIE_WIN32_AGENT_H
#define ROSIE_WIN32_AGENT_H

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "core/rosie_config.h"
#include "core/rosie_remote.h"
#include "core/rosie_screen_stream.h"
#include "core/rosie_workflow.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct RosieWinAgent RosieWinAgent;

RosieWinAgent *rosie_win_agent_new(HINSTANCE hinst, const RosieConfig *cfg);
void           rosie_win_agent_free(RosieWinAgent *wa);

void rosie_win_agent_update_config(RosieWinAgent *wa, const RosieConfig *cfg);
void rosie_win_agent_set_remote(RosieWinAgent *wa, RosieRemoteClient *remote_cli);

/* Deterministic Hybrid Workflows (M52+M53+M54 — synchronous CLI or async daemon thread). */
bool     rosie_win_agent_run_workflow(RosieWinAgent *wa, const char *name_or_slug,
                                      bool dry_run, bool triggered_by_schedule);
bool     rosie_win_agent_resume_workflow(RosieWinAgent *wa, const char *name_or_slug);
uint32_t rosie_win_agent_stop_workflow(RosieWinAgent *wa, const char *name_or_slug_opt);

/* Interactive "Show Me" anchor pickers (Wild-Rose browser picker + Win32 crop overlay). */
bool rosie_win_agent_pick_web_anchor(RosieWinAgent *wa, const char *prompt,
                                     RosieSemanticAnchor *anchor_out,
                                     char *page_url_out, size_t url_cap);
bool rosie_win_agent_pick_native_anchor(RosieWinAgent *wa, const char *intent,
                                        RosieVisualAnchor *anchor_out);

/* Slice 4: Windows live desktop screen capture vtable & direct normalized remote input parity. */
const RosieScreenCaptureBackend *rosie_win_agent_screen_capture_backend(RosieWinAgent *wa);
bool rosie_win_agent_remote_input(RosieWinAgent           *wa,
                                  const VwpRemoteInputMsg *in,
                                  int32_t                  src_x,
                                  int32_t                  src_y,
                                  int32_t                  src_w,
                                  int32_t                  src_h);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_WIN32_AGENT_H */
