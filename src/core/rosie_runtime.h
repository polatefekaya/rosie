/* Pure C17 Portable Rosie Assistant Runtime (`src/core/rosie_runtime.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO Win32 GUI headers in public API.
 * Compiles cleanly on Linux GCC, Windows MinGW (`x86_64-w64-mingw32-gcc`), and macOS.
 *
 * Single canonical cross-platform brain unifying:
 *   - Biometric Voice Identity FSM + VAD-trimmed speaker ID + <1.2s owner continuity
 *   - AES-256-GCM Encrypted Scoped ChatStore & Personal Memory (`RosieChatStore` + `RosieUserMem`)
 *   - Personal Drop-Vault Inventory (`VAULT_FILES:`) + BM25 RAG + 0-hit Overview Fallback
 *   - Simultaneous Dual Smart Home (MQTT + Home Assistant) with portable on-demand transport
 *   - Unified Action Bus (`RosieActionBus`), OS Deep-Links, Known Folders, Terminal & App Launcher
 *   - Deterministic Multilingual Personal-Fact Capture ("My name is Polat" / "Benim adım Polat")
 *   - Clean Host Vtable (`RosieRuntimeHost`) so Linux, Windows, macOS, and offline tests share
 *     100% of the same security, privacy, RBAC, vault, memory, and IoT logic.
 */
#ifndef ROSIE_CORE_RUNTIME_H
#define ROSIE_CORE_RUNTIME_H

#include "core/rosie_action_bus.h"
#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_chat.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_identity.h"
#include "core/rosie_iot.h"
#include "core/rosie_os_actions.h"
#include "core/rosie_os_control.h"
#include "core/rosie_pqc.h"
#include "core/rosie_privacy.h"
#include "core/rosie_speaker.h"
#include "core/rosie_memory.h"
#include "core/rosie_vault_rag.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void *ctx;
    /* Required for conversational LLM turns: given system + user prompt, produce model reply text. */
    bool (*llm_chat)(void *ctx,
                     const char *sys_prompt,
                     const char *user_prompt,
                     char *out,
                     size_t out_cap);
    /* Optional visual inspection callback when model chooses intent="look". */
    bool (*look_screen)(void *ctx,
                        const char *question,
                        char *out,
                        size_t out_cap);
    /* Optional active desktop window / context provider. */
    void (*desktop_ctx)(void *ctx,
                        const char *utterance,
                        char *out,
                        size_t out_cap);
    /* Optional Auto-Hush sensitive active-window check (returns true if private app focused). */
    bool (*is_sensitive_window)(void *ctx,
                                char *reason_out,
                                size_t reason_cap);
    /* Optional native OS host vtable override (NULL uses `rosie_os_actions_native_host()`). */
    const RosieOsActionsHost *os_host;
    void                     *os_host_ctx;
    /* Optional IoT transport override (NULL uses built-in portable live MQTT + HA transport). */
    const RosieIotTransport  *iot_transport;
    void                     *iot_transport_ctx;
} RosieRuntimeHost;

typedef struct {
    bool              configured;
    bool              mqtt_enabled;
    bool              ha_enabled;
    char              cfg_path[512];
    int64_t           cfg_mtime_us;
    char              mqtt_host[128];
    int               mqtt_port;
    char              mqtt_user[64];
    char              mqtt_pass[128];
    char              ha_url[256];
    char              ha_token[256];
    RosieIotTransport transport;
} RosieRuntimeIot;

typedef struct {
    bool              initialized;
    RosieMutex        mu;
    char              data_dir[512];
    char              spk_vault_path[512];
    int64_t           spk_vault_mtime_us;
    char              iot_cfg_path[512];
    char              audit_path[512];

    uint8_t           enc_key[ROSIE_AES256_KEY_BYTES];
    bool              has_enc_key;

    RosieSessionAuth  identity;
    RosieSpeakerVault spk_vault;
    RosieChatSession  chat;
    RosieChatStore    chat_store;
    RosieUserMemory   user_mem;
    RosieOsActions    os_actions;
    RosieOsControl    os_ctrl;
    RosieIotHub       iot_hub;
    RosieRuntimeIot   iot_rt;
    RosieActionBus    action_bus;

    bool              auto_hush_enabled;
    char              active_session_id[64];
    char              active_session_owner[64];
    RosieTurnOutcome  last_outcome;
    RosieSpkIdResult  pending_remote_spk;
    int64_t           pending_remote_spk_ts_ms;
    bool              pending_remote_spk_valid;

    RosieRuntimeHost  host;
} RosieRuntime;

/* Initialize portable runtime rooted at `data_dir_opt` (NULL -> default platform data dir)
 * and `iot_cfg_path_opt` (NULL -> default platform `iot.json`). */
bool rosie_runtime_init(RosieRuntime *rt,
                        const char *data_dir_opt,
                        const char *iot_cfg_path_opt,
                        const RosieRuntimeHost *host_opt);

/* Securely clear runtime state, wiping AES keys and IoT credentials in memory. */
void rosie_runtime_clear(RosieRuntime *rt);

/* O(1) mtime-gated hot reload of `speakers.json` and `iot.json`. */
void rosie_runtime_reload_configs(RosieRuntime *rt);

/* Update runtime privacy settings (Incognito, Auto-Hush, Idle Lock, Quiet Hours). */
void rosie_runtime_set_privacy(RosieRuntime *rt,
                               bool incognito,
                               bool auto_hush,
                               int idle_lock_min,
                               int quiet_start_hour,
                               int quiet_end_hour);

/* Engage Panic Lock: locks identity to SANDBOX and clears active chat session. */
void rosie_runtime_panic_lock(RosieRuntime *rt);

/* Run biometric speaker ID on incoming remote companion PCM audio (thread-safe).
 * When `is_chat_session` is true, caches the result for the immediately following chat turn;
 * otherwise updates active session identity immediately. */
bool rosie_runtime_identify_remote_pcm(RosieRuntime        *rt,
                                       RosieSpeakerEncoder *enc,
                                       const float         *pcm_16k,
                                       size_t               n_samples,
                                       bool                 is_owner_conn,
                                       bool                 device_trusted_owner,
                                       bool                 is_chat_session,
                                       RosieSpkIdResult    *spk_out_opt);

/* Enroll a companion device's mic into a voice profile as a confirmed multi-mic anchor. */
size_t rosie_runtime_enroll_speaker_pcm(RosieRuntime        *rt,
                                        RosieSpeakerEncoder *enc,
                                        const char          *profile_name,
                                        const float         *pcm_16k,
                                        size_t               n_samples,
                                        char                *detail_out,
                                        size_t               detail_cap);

/* Portable deterministic multilingual self-introduction / personal-fact extractor.
 * Detects explicit statements like "My name is Polat", "Call me Polat", "Benim adım Polat",
 * "Bana Polat de" (rejecting questions like "What is my name?").
 * Returns true and fills `key_out` (e.g. "name") and `val_out` (e.g. "Polat"). */
bool rosie_runtime_extract_personal_fact(const char *utterance,
                                         char *key_out,
                                         size_t key_cap,
                                         char *val_out,
                                         size_t val_cap);

/* Search Drop-Vault via BM25; if 0 hits (generic overview question like "what's in my vault?"),
 * fall back to authorized file inventory + safe opening summaries (always authz-gated!).
 * Returns bytes written to `out`. */
size_t rosie_runtime_vault_search_or_overview(const RosieAuthzCtx *authz,
                                              const uint8_t *enc_key_opt,
                                              const char *query,
                                              char *out,
                                              size_t out_cap);

/* Build compact ROSIE_SELF_STATE block (active_speaker, privacy, profiles, smart_home, VAULT_FILES). */
size_t rosie_runtime_build_self_state(RosieRuntime *rt,
                                      const RosieTurnOutcome *tout,
                                      const char *cur_lang,
                                      char *out,
                                      size_t out_cap);

/* Run one complete end-to-end voice/text chat turn through the portable core.
 * - `pcm_opt` / `n_samples`: optional 16 kHz mono float PCM for biometric voice ID (NULL for text).
 * - `spk_enc_opt`: optional speaker encoder (NULL skips biometric extraction).
 * - `reply_out`: receives sanitized spoken reply + structured intent fields.
 * - `outcome_out_opt`: optional turn identity/authz/policy outcome. */
bool rosie_runtime_chat_turn(RosieRuntime *rt,
                             const float *pcm_opt,
                             size_t n_samples,
                             const char *utterance,
                             const char *lang_opt,
                             RosieSpeakerEncoder *spk_enc_opt,
                             RosieChatReply *reply_out,
                             RosieTurnOutcome *outcome_out_opt);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_RUNTIME_H */
