/* Pure C17 Decoupled Session-Owner + Turn-Speaker Identity, Co-Presence & 3-Tier Liveness FSM.
 *
 * ZERO GLib / GTK / Wayland / OS-only headers in public API — 100% portable C17 across
 * Linux, Windows, and macOS.
 *
 * Separates long-lived `session_owner` state from per-turn `turn_speaker` biometric matches so:
 *   - Trusted co-speakers can chime in safely without hijacking or wiping the active chat,
 *     automatically downgraded via `rosie_authz_apply_copresence_cap()`.
 *   - Transcript-only `CONTACT` speakers stay strictly isolated in `SANDBOX` (zero `everyone` access).
 *   - Echo bleed, media playback, overlap, spoof, meetings, idle TTL, screen lock, panic lock,
 *     and revocation all fail closed.
 *   - Tier-2 high-impact actions use a CSPRNG 4-digit single-use liveness challenge with
 *     45 s TTL, constant-time verification, and EN/TR spoken-digit parsing.
 */
#ifndef ROSIE_CORE_IDENTITY_H
#define ROSIE_CORE_IDENTITY_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_privacy.h"
#include "core/rosie_speaker.h"
#include "core/rosie_synth.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char              data_dir[512];
    char              session_owner[64];
    RosieRole         session_owner_role;
    char              last_turn_speaker[64];
    RosieRole         last_turn_role;
    int64_t           last_turn_ms;
    uint32_t          consecutive_other_turns;
    char              pending_switch_target[64];
    RosieRole         pending_switch_role;
    int64_t           pending_switch_ts_ms;
    int64_t           cold_voice_grace_until_ms;
    int64_t           idle_lock_ms; /* Default: 600000 ms (10 minutes) */
    bool              personal_desktop_mode;
    bool              meeting_active;
    bool              playback_active;
    bool              allow_guest_sandbox;
    /* Tier-2 dynamic 4-digit liveness challenge */
    bool              tier2_active;
    char              tier2_code[8];
    int64_t           tier2_expires_ms;
    uint8_t           tier2_attempts;
    char              tier2_desc[160];
    RosiePrivacyState privacy;
} RosieSessionAuth;

typedef struct {
    const RosieSpkIdResult *spk;            /* NULL for non-voice / typed turns */
    const char             *utterance_text; /* Optional: personal-data or switch-confirm cues */
    bool                    echo_bleed;     /* From RosieEchoGate */
    float                   mic_rms;
    int                     local_hour;
    int64_t                 now_ms;
} RosieTurnInput;

typedef struct {
    char             turn_speaker[64];
    RosieRole        turn_role;
    RosieRole        effective_role;
    RosieAuthzCtx    authz;
    bool             is_co_speaker;
    bool             should_offer_switch;
    char             switch_prompt[192];
    bool             needs_cold_voice_confirm;
    bool             prefer_silent_display;
    bool             allow_voiceprint_adapt;
    bool             bleed_or_playback_ignored;
    float            tts_gain;
    bool             tts_text_only;
    RosiePrivacyHalo halo;
    RosieSfxKind     sfx_cue;
    bool             has_sfx;
    char             preferred_lang[16];
    char             tts_voice[48];
} RosieTurnOutcome;

/* Initialize session auth state with 10 min idle lock and default privacy state. */
void rosie_identity_init(RosieSessionAuth *a, const char *data_dir, bool personal_desktop_mode);

/* Toggle active meeting state (freezes profile switching and session takeovers while active). */
void rosie_identity_set_meeting_active(RosieSessionAuth *a, bool active);

/* Toggle active media/TTS playback state (drops voice turns to sandbox while playing). */
void rosie_identity_set_playback_active(RosieSessionAuth *a, bool active);

/* Seal active session on OS screen lock: drop to sandbox and wipe cold-voice grace & Tier-2. */
void rosie_identity_on_screen_lock(RosieSessionAuth *a);

/* Engage immediate panic lock: locks privacy guard, seals active session, and wipes Tier-2. */
void rosie_identity_panic_lock(RosieSessionAuth *a);

/* Immediately seal any active session, last-turn, or pending-switch state for `identity_name`. */
void rosie_identity_revoke(RosieSessionAuth *a, const char *identity_name);

/* Evaluate one voice or typed turn against all biometric, co-presence, privacy, and liveness rules. */
void rosie_identity_eval_turn(RosieSessionAuth     *a,
                              const RosieTurnInput *in,
                              RosieTurnOutcome     *out);

/* Confirm a pending profile switch; succeeds ONLY if `confirmed_by_speaker` matches target. */
bool rosie_identity_confirm_switch(RosieSessionAuth *a,
                                   const char       *confirmed_by_speaker,
                                   int64_t           now_ms);

/* Grant a time-bounded cold/hoarse-voice grace window for `owner_name` after explicit confirm. */
void rosie_identity_grant_cold_voice_grace(RosieSessionAuth *a,
                                           const char       *owner_name,
                                           int64_t           now_ms,
                                           int64_t           duration_ms);

/* Start a CSPRNG 4-digit ("0000".."9999") Tier-2 liveness challenge with a 45 s TTL. */
bool rosie_identity_start_tier2_challenge(RosieSessionAuth *a,
                                          const char       *action_desc,
                                          int64_t           now_ms,
                                          char              code_out[8]);

/* Verify a Tier-2 challenge from spoken EN/TR digit words or ASCII digits in constant time. */
bool rosie_identity_verify_tier2_challenge(RosieSessionAuth *a,
                                           const char       *spoken_or_typed,
                                           const char       *speaker_name_opt,
                                           bool              physical_or_mobile_confirm,
                                           int64_t           now_ms);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_IDENTITY_H */
