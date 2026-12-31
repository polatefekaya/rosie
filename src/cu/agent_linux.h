/* Native Linux Live Hybrid Agent Controller (`src/cu/agent_linux.{h,c}`).
 *
 * Bridges the pure-C17 `RosieAgent` core to real Linux desktop subsystems:
 *   - Window Manager : Hyprland (`hyprctl clients -j` / `focuswindow`), Sway/Niri fallback
 *   - Accessibility  : Live `AT-SPI2` focused-window tree (`a11y_atspi.c`)
 *   - Perception     : Zero-copy Wayland Vulkan Retina (`retina_wayland.c`) + `rosie_cu_tiles`
 *                      perceptual diff loop guard + `grim` fallback
 *   - Visual Fallback: Pure-C17 `rosie_cu_ground_run()` via resident Gemma 4 vision (0 extra VRAM)
 *   - Input          : Zero-root `zwlr_virtual_pointer_v1` + `wtype` (`input_wayland.c`)
 *   - Notifications  : Native D-Bus actionable notifications (`Approve` / `Deny` / `Stop`)
 *   - Runtime IPC    : Atomic `agent_state` + `agent_status.json` for CLI & voice routing
 */
#ifndef ROSIE_CU_AGENT_LINUX_H
#define ROSIE_CU_AGENT_LINUX_H

#include "config.h"
#include "core/rosie_agent.h"
#include "core/rosie_chat.h"
#include "core/rosie_identity.h"
#include "core/rosie_remote.h"
#include "core/rosie_screen_stream.h"
#include "core/rosie_vdisplay.h"
#include "core/rosie_game_input.h"
#include "core/rosie_vwp.h"
#include "state.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct RosieLinuxAgent RosieLinuxAgent;
typedef void (*RosieLinuxAgentUiCb)(const RosieAgentSnapshot *snap, void *userdata);
typedef void (*RosieLinuxChatUiCb)(const RosieChatSnapshot *snap, void *userdata);
typedef void (*RosieLinuxChatStreamTtsCb)(const char *sentence, void *userdata);
/* Synchronous capture-veil callback: hides Rosie's own overlays before vision/OCR screenshots
 * and restores them immediately after so Rosie sees 100% unobstructed pixels behind her HUD.
 * Returns true if any Rosie overlay was visible and veiled. */
typedef bool (*RosieLinuxCaptureVeilCb)(bool veiled, void *userdata);
/* Optional output-policy callback invoked with the evaluated M64–M67 turn outcome
 * (propagates `tts_gain`, `tts_text_only`, `halo`, and `prefer_silent_display` to the UI/TTS). */
typedef void (*RosieLinuxPrivacyPolicyCb)(const RosieTurnOutcome *outcome, void *userdata);

RosieLinuxAgent *rosie_linux_agent_new(const VoxConfig *cfg,
                                       const VoxPaths  *paths,
                                       RosieLinuxAgentUiCb on_ui_snap,
                                       void *userdata);
void             rosie_linux_agent_free(RosieLinuxAgent *la);

void rosie_linux_agent_update_config(RosieLinuxAgent *la, const VoxConfig *cfg);

/* Optional Milestone 16 thin-client remote VWP1 offloading (0 MB local VRAM when connected!). */
void rosie_linux_agent_set_remote(RosieLinuxAgent *la, RosieRemoteClient *remote_cli);

/* Mission & live controls (thread-safe, callable from HUD, CLI IPC, D-Bus, or voice). */
bool            rosie_linux_agent_start(RosieLinuxAgent *la, const char *goal);
bool            rosie_linux_agent_start_managed(RosieLinuxAgent *la, const char *goal,
                                                bool force_split, bool checkpoint_mode);
bool            rosie_linux_agent_resume_queue(RosieLinuxAgent *la);
bool            rosie_linux_agent_skip_phase(RosieLinuxAgent *la);
bool            rosie_linux_agent_retry_phase(RosieLinuxAgent *la);
bool            rosie_linux_agent_add_subtask(RosieLinuxAgent *la, const char *title, const char *goal);
bool            rosie_linux_agent_skill_save(RosieLinuxAgent *la, const char *hint);
bool            rosie_linux_agent_skill_refine(RosieLinuxAgent *la, const char *query);
void            rosie_linux_agent_stop(RosieLinuxAgent *la);
void            rosie_linux_agent_pause(RosieLinuxAgent *la);
void            rosie_linux_agent_resume(RosieLinuxAgent *la);
bool            rosie_linux_agent_approve(RosieLinuxAgent *la);
bool            rosie_linux_agent_deny(RosieLinuxAgent *la);
bool            rosie_linux_agent_reply(RosieLinuxAgent *la, const char *text);
bool            rosie_linux_agent_steer(RosieLinuxAgent *la, const char *note);
bool            rosie_linux_agent_look_cursor(RosieLinuxAgent *la, const char *question,
                                              char *answer_out, size_t answer_cap);
void            rosie_linux_agent_get_snapshot(RosieLinuxAgent *la, RosieAgentSnapshot *out);
RosieAgentState rosie_linux_agent_get_state(RosieLinuxAgent *la);

/* Milestone 16: Continuous "Hey Rosie, chat" conversation + seamless background task handoff. */
void rosie_linux_agent_set_chat_cb(RosieLinuxAgent *la, RosieLinuxChatUiCb cb, void *userdata);
void rosie_linux_agent_set_stream_tts_cb(RosieLinuxAgent *la, RosieLinuxChatStreamTtsCb cb, void *userdata);
void rosie_linux_agent_set_capture_veil_cb(RosieLinuxAgent *la, RosieLinuxCaptureVeilCb cb, void *userdata);
void rosie_linux_agent_chat_start(RosieLinuxAgent *la, const char *lang);
void rosie_linux_agent_chat_end(RosieLinuxAgent *la);
void rosie_linux_agent_cancel_chat(RosieLinuxAgent *la);
bool rosie_linux_agent_is_chatting(RosieLinuxAgent *la);
bool rosie_linux_agent_expire_stale_chat(RosieLinuxAgent *la, uint32_t idle_timeout_secs);
/* Cooperatively unload idle heavy CPU ONNX models (e.g. PP-OCRv4) and trim allocator arenas. */
bool rosie_linux_agent_reclaim_idle(RosieLinuxAgent *la, uint32_t idle_secs);
void rosie_linux_agent_chat_set_phase(RosieLinuxAgent *la, RosieChatPhase phase);
void rosie_linux_agent_chat_get_snapshot(RosieLinuxAgent *la, RosieChatSnapshot *out);
void rosie_linux_agent_chat_record_greeting(RosieLinuxAgent *la, const char *greeting);
bool rosie_linux_agent_chat_turn(RosieLinuxAgent *la, const char *user_utterance, RosieChatReply *reply_out);

/* Milestone 52+54: Deterministic Hybrid Workflows (Silent Browser BG Lane + Native Visual Crop Lane). */
bool     rosie_linux_agent_run_workflow(RosieLinuxAgent *la, const char *name_or_slug,
                                        bool dry_run, bool triggered_by_schedule);
bool     rosie_linux_agent_resume_workflow(RosieLinuxAgent *la, const char *name_or_slug);
uint32_t rosie_linux_agent_stop_workflow(RosieLinuxAgent *la, const char *name_or_slug_opt);
bool     rosie_linux_agent_pick_web_anchor(RosieLinuxAgent *la, const char *prompt,
                                           const char *out_yaml_path);
bool     rosie_linux_agent_pick_native_anchor(RosieLinuxAgent *la, const char *intent,
                                              const char *out_yaml_path);

/* Milestone 60: Reusable Dynamic Brain Text Synthesis & Decoupled Meeting Voice Host. */
typedef bool (*RosieLinuxMeetingActiveFn)(void *userdata);
typedef bool (*RosieLinuxMeetingHostCb)(int intent_id, const char *arg,
                                        char *reply_out, size_t reply_cap, void *userdata);
typedef bool (*RosieLinuxMeetingSnapJsonCb)(char *json_out, size_t json_cap, void *userdata);
typedef bool (*RosieLinuxMeetingCompOpCb)(const char *op, const char *arg1, const char *arg2,
                                          char *reply_out, size_t reply_cap, void *userdata);
bool rosie_linux_agent_think_text(RosieLinuxAgent *la, const char *sys_prompt,
                                  const char *user_prompt, int max_tokens,
                                  char *out, size_t out_cap);
void rosie_linux_agent_set_meeting_host(RosieLinuxAgent *la,
                                        RosieLinuxMeetingActiveFn is_active_fn,
                                        RosieLinuxMeetingHostCb   action_cb,
                                        void                     *userdata);
void rosie_linux_agent_set_meeting_companion_cb(RosieLinuxAgent            *la,
                                                RosieLinuxMeetingSnapJsonCb snap_cb,
                                                RosieLinuxMeetingCompOpCb   op_cb,
                                                void                       *userdata);

/* Milestone 64–67: Live Identity, Biometric Verification, Idle-Lock & Output Policy Hooks. */
void rosie_linux_agent_set_privacy_policy_cb(RosieLinuxAgent *la,
                                             RosieLinuxPrivacyPolicyCb cb,
                                             void *userdata);
bool rosie_linux_agent_chat_turn_ex(RosieLinuxAgent  *la,
                                    const char       *user_utterance,
                                    const float      *pcm_opt,
                                    size_t            n_pcm,
                                    float             mic_rms,
                                    bool              echo_bleed,
                                    RosieChatReply   *reply_out,
                                    RosieTurnOutcome *outcome_out_opt);
/* Headless remote-client chat API (VWP1.2 phone/satellite): runs strictly on the server GPU
 * using an isolated `remote_chat` session and NEVER wakes the desktop Chat HUD or speakers! */
typedef void (*RosieLinuxRemoteDeltaCb)(const char *partial_say, void *userdata);

void rosie_linux_agent_remote_chat_start(RosieLinuxAgent *la, const char *lang);
void rosie_linux_agent_remote_chat_end(RosieLinuxAgent *la);
void rosie_linux_agent_remote_chat_get_snapshot(RosieLinuxAgent *la, RosieChatSnapshot *out);
bool rosie_linux_agent_chat_turn_remote(RosieLinuxAgent *la,
                                        const char      *user_utterance,
                                        const char      *lang_opt,
                                        RosieChatReply  *reply_out);
bool rosie_linux_agent_chat_turn_remote_stream(RosieLinuxAgent        *la,
                                               const char             *user_utterance,
                                               const char             *lang_opt,
                                               RosieLinuxRemoteDeltaCb on_delta,
                                               void                   *delta_ud,
                                               RosieChatReply         *reply_out);
/* Owner-authenticated Drop-Vault search & live Companion RPC (`@sync:all`, `@op:*`). */
bool rosie_linux_agent_companion_rpc(RosieLinuxAgent *la,
                                     const char      *query,
                                     char            *out,
                                     size_t           out_cap);
/* Owner-authenticated Drop-Vault binary chunked blob transfer (`VWP_MSG_VAULT_BLOB_REQ`). */
bool rosie_linux_agent_vault_blob(RosieLinuxAgent          *la,
                                  const VwpVaultBlobReqMsg *req,
                                  VwpVaultBlobRespMsg      *resp_out);
/* Slice 4: Low-latency live desktop screen capture vtable & direct normalized remote input. */
const RosieScreenCaptureBackend  *rosie_linux_agent_screen_capture_backend(RosieLinuxAgent *la);
const RosieVirtualDisplayBackend *rosie_linux_agent_virtual_display_backend(RosieLinuxAgent *la);
const RosieGameInputBackend      *rosie_linux_agent_game_input_backend(RosieLinuxAgent *la);
void                              rosie_linux_agent_set_target_output(RosieLinuxAgent *la,
                                                                      const char      *output_name);
bool rosie_linux_agent_remote_input(RosieLinuxAgent         *la,
                                    const VwpRemoteInputMsg *in,
                                    int32_t                  src_x,
                                    int32_t                  src_y,
                                    int32_t                  src_w,
                                    int32_t                  src_h);
/* Format linked Drop-Vault file excerpts for a meeting (0 if none linked). */
size_t rosie_linux_agent_meeting_vault_context(RosieLinuxAgent *la,
                                               const char      *meeting_id,
                                               char            *out,
                                               size_t           out_cap);
bool rosie_linux_agent_get_last_turn_outcome(RosieLinuxAgent *la, RosieTurnOutcome *out);
/* Identify incoming companion device PCM audio and pair it with the next remote chat turn. */
bool rosie_linux_agent_identify_remote_pcm(RosieLinuxAgent  *la,
                                           const float      *pcm_16k,
                                           size_t            n_samples,
                                           bool              is_owner_conn,
                                           bool              device_trusted_owner,
                                           bool              is_chat_session,
                                           const char       *device_name,
                                           VwpSpeakerCtxMsg *ctx_out_opt);
/* Enroll a companion device's mic into a voice profile as a confirmed multi-mic anchor. */
size_t rosie_linux_agent_enroll_speaker_pcm(RosieLinuxAgent  *la,
                                            const char       *profile_name,
                                            const float      *pcm_16k,
                                            size_t            n_samples,
                                            char             *detail_out,
                                            size_t            detail_cap,
                                            VwpSpeakerCtxMsg *ctx_out_opt);
void rosie_linux_agent_on_screen_lock(RosieLinuxAgent *la);
void rosie_linux_agent_panic_lock(RosieLinuxAgent *la);
void rosie_linux_agent_unlock_clear(RosieLinuxAgent *la);
void rosie_linux_agent_set_incognito(RosieLinuxAgent *la, bool on);
bool rosie_linux_agent_is_incognito(RosieLinuxAgent *la);
bool rosie_linux_agent_is_locked(RosieLinuxAgent *la);
bool rosie_linux_agent_list_workflows(RosieLinuxAgent *la, char *out, size_t cap);
void rosie_linux_agent_set_meeting_active(RosieLinuxAgent *la, bool active);
void rosie_linux_agent_set_playback_active(RosieLinuxAgent *la, bool active);
void rosie_linux_agent_revoke(RosieLinuxAgent *la, const char *identity_name);
bool rosie_linux_agent_start_tier2_challenge(RosieLinuxAgent *la,
                                             const char      *action_desc,
                                             char             code_out[8]);
bool rosie_linux_agent_verify_tier2_challenge(RosieLinuxAgent *la,
                                              const char      *spoken_or_typed,
                                              const char      *speaker_name_opt,
                                              bool             physical_or_mobile_confirm);

#endif /* ROSIE_CU_AGENT_LINUX_H */
